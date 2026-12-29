#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gpib_backend.h"
#include "gpib_lock.h"

static gpib_lock_t      *list;
static uint32_t          last_ticket;
static SemaphoreHandle_t mutex;
static StaticSemaphore_t mutex_buf;

/* Held only for list accesses, never while waiting */
static void enter(void) { xSemaphoreTake(mutex, portMAX_DELAY); }
static void leave(void) { xSemaphoreGive(mutex); }

/* ------------------------------------------------------- call with mutex held */

static bool conflict(const gpib_lock_t *a, const gpib_lock_t *b)
{
    return a != b && (a->addr.pad == GPIB_NO_ADDR || b->addr.pad == GPIB_NO_ADDR ||
                      (a->addr.pad == b->addr.pad && a->addr.sad == b->addr.sad));
}

static bool is_locked_by_other(const gpib_lock_t *l)
{
    for (const gpib_lock_t *o = list; o; o = o->next) {
        if (o->locked && conflict(o, l)) {
            return true;
        }
    }
    return false;
}

/*
 * True if an entry that has waited longer could go ahead now. Entries that
 * are still blocked by another lock do not count: a client that locks two
 * devices one after the other would otherwise wait for one that waits for it.
 */
static bool is_other_first(const gpib_lock_t *l)
{
    for (const gpib_lock_t *o = list; o; o = o->next) {
        if (o->ticket != 0 && conflict(o, l) &&
            (l->ticket == 0 || (int32_t)(o->ticket - l->ticket) < 0) &&
            !is_locked_by_other(o)) {
            return true;
        }
    }
    return false;
}

static void wake_waiting(void)
{
    for (gpib_lock_t *o = list; o; o = o->next) {
        if (o->ticket != 0) {
            xTaskNotifyGive(o->task);       /* tries again */
        }
    }
}

static void leave_queue(gpib_lock_t *l)
{
    if (l->ticket != 0) {
        l->ticket = 0;
        wake_waiting();         /* the next one in the queue may go ahead */
    }
}

static void release(gpib_lock_t *l)
{
    if (l->locked) {
        l->locked = false;
        wake_waiting();
    }
}

/* -------------------------------------------------------------------- public */

void gpib_lock_init(void)
{
    mutex = xSemaphoreCreateMutexStatic(&mutex_buf);
}

void gpib_lock_add(gpib_lock_t *l)
{
    l->locked = false;
    l->ticket = 0;
    enter();
    l->next = list;
    list = l;
    leave();
}

void gpib_lock_remove(gpib_lock_t *l)
{
    enter();
    for (gpib_lock_t **p = &list; *p; p = &(*p)->next) {
        if (*p == l) {
            *p = l->next;
            break;
        }
    }
    leave_queue(l);
    release(l);
    leave();
}

bool gpib_lock_try(gpib_lock_t *l, bool acquire, bool queue)
{
    enter();
    bool ok = !is_locked_by_other(l) && !(acquire && is_other_first(l));
    if (ok && acquire) {
        l->locked = true;
    }
    if (ok || !queue) {
        leave_queue(l);
    } else if (l->ticket == 0) {
        last_ticket += last_ticket == UINT32_MAX ? 2 : 1;       /* never 0 */
        l->ticket = last_ticket;
        l->task = xTaskGetCurrentTaskHandle();
    }
    leave();
    return ok;
}

void gpib_lock_give_up(gpib_lock_t *l)
{
    enter();
    leave_queue(l);
    leave();
}

void gpib_lock_release(gpib_lock_t *l)
{
    enter();
    release(l);
    leave();
}
