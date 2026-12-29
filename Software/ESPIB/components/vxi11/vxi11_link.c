#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "rpc_server.h"
#include "sdkconfig.h"
#include "vxi11_link.h"

#define MAX_ADDR        30
#define INDEX_BITS      8       /* link ID = generation | table index */
#define MAX_GENERATION  0x7FFFFF
#define POLL_MS         100     /* check for a lost client while waiting */

_Static_assert(CONFIG_VXI11_MAX_LINKS <= 1 << INDEX_BITS, "link index does not fit into the ID");

static vxi11_link_t      links[CONFIG_VXI11_MAX_LINKS];
static SemaphoreHandle_t mutex;
static StaticSemaphore_t mutex_buf;

/* Held only for table accesses, never while waiting */
static void enter(void) { xSemaphoreTake(mutex, portMAX_DELAY); }
static void leave(void) { xSemaphoreGive(mutex); }

/* ------------------------------------------------------------ device string */

/* Parses ",<number>" at *pos. */
static vxi11_error_t parse_addr(const char *s, size_t len, size_t *pos, int8_t *addr)
{
    size_t i = *pos;
    int v = 0;

    if (s[i++] != ',' || i == len) {
        return VXI11_ERR_SYNTAX;
    }
    for (; i < len && s[i] != ','; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return VXI11_ERR_SYNTAX;
        }
        v = v * 10 + s[i] - '0';
        if (v > MAX_ADDR) {
            return VXI11_ERR_INVALID_ADDRESS;
        }
    }
    if (i == *pos + 1) {
        return VXI11_ERR_SYNTAX;    /* no digits */
    }
    *addr = (int8_t)v;
    *pos = i;
    return VXI11_OK;
}

static vxi11_error_t parse_device(const char *s, size_t len, gpib_addr_t *addr)
{
    static const char name[] = "gpib0";
    size_t pos = sizeof(name) - 1;
    vxi11_error_t err = VXI11_OK;

    addr->pad = addr->sad = GPIB_NO_ADDR;
    if (len < pos || strncasecmp(s, name, pos) != 0 || (len > pos && s[pos] != ',')) {
        return VXI11_ERR_NOT_ACCESSIBLE;    /* another interface */
    }
    if (pos < len) {
        err = parse_addr(s, len, &pos, &addr->pad);
    }
    if (err == VXI11_OK && pos < len) {
        err = parse_addr(s, len, &pos, &addr->sad);
    }
    if (err == VXI11_OK && pos < len) {
        err = VXI11_ERR_SYNTAX;             /* too many addresses */
    }
    return err;
}

/* ------------------------------------------------- table, call with mutex held */

static vxi11_link_t *find(int32_t lid)
{
    size_t i = (uint32_t)lid & ((1 << INDEX_BITS) - 1);

    return lid != 0 && i < CONFIG_VXI11_MAX_LINKS && links[i].id == lid ? &links[i] : NULL;
}

static vxi11_link_t *find_own(const void *conn, int32_t lid)
{
    vxi11_link_t *l = find(lid);

    return l && l->conn == conn ? l : NULL;
}

static void release_link(vxi11_link_t *l)
{
    gpib_lock_remove(&l->lock);
    l->srq_enabled = false;
    l->srq_pending = false;
    l->id = 0;
    l->conn = NULL;
}

/* -------------------------------------------------------------------- links */

void vxi11_link_init(void)
{
    mutex = xSemaphoreCreateMutexStatic(&mutex_buf);
}

vxi11_error_t vxi11_link_create(const void *conn, const char *device, size_t len, int32_t *lid)
{
    gpib_addr_t addr;
    vxi11_error_t err = parse_device(device, len, &addr);

    if (err != VXI11_OK) {
        return err;
    }
    err = VXI11_ERR_OUT_OF_RESOURCES;
    enter();
    for (int i = 0; i < CONFIG_VXI11_MAX_LINKS; i++) {
        vxi11_link_t *l = &links[i];
        if (l->id != 0) {
            continue;
        }
        /* A new generation makes old IDs of this slot invalid; it is never 0 */
        l->generation = l->generation % MAX_GENERATION + 1;
        l->id = (int32_t)(l->generation << INDEX_BITS | i);
        l->lock.addr = addr;
        gpib_lock_add(&l->lock);
        l->conn = conn;
        *lid = l->id;
        err = VXI11_OK;
        break;
    }
    leave();
    return err;
}

vxi11_error_t vxi11_link_destroy(const void *conn, int32_t lid)
{
    enter();
    vxi11_link_t *l = find_own(conn, lid);
    if (l) {
        release_link(l);
    }
    leave();
    return l ? VXI11_OK : VXI11_ERR_INVALID_LINK;
}

void vxi11_link_destroy_all(const void *conn)
{
    enter();
    for (int i = 0; i < CONFIG_VXI11_MAX_LINKS; i++) {
        if (links[i].id != 0 && links[i].conn == conn) {
            release_link(&links[i]);
        }
    }
    leave();
}

vxi11_error_t vxi11_link_abort(int32_t lid)
{
    enter();
    vxi11_link_t *l = find(lid);
    if (l && l->task) {
        l->abort = true;
        xTaskNotifyGive(l->task);
    }
    leave();
    return l ? VXI11_OK : VXI11_ERR_INVALID_LINK;
}

vxi11_error_t vxi11_link_unlock(const void *conn, int32_t lid)
{
    vxi11_error_t err = VXI11_OK;

    enter();
    vxi11_link_t *l = find_own(conn, lid);
    if (!l) {
        err = VXI11_ERR_INVALID_LINK;
    } else if (!l->lock.locked) {
        err = VXI11_ERR_NO_LOCK;
    } else {
        gpib_lock_release(&l->lock);
    }
    leave();
    return err;
}

/* --------------------------------------------------------- service requests */

vxi11_error_t vxi11_link_enable_srq(const void *conn, const vxi11_enable_srq_t *p, bool srq)
{
    enter();
    vxi11_link_t *l = find_own(conn, p->lid);
    if (l) {
        l->srq_pending = p->enable && (l->srq_pending || (srq && !l->srq_enabled));
        l->srq_enabled = p->enable;
        l->srq_handle_len = (uint8_t)p->handle_len;
        memcpy(l->srq_handle, p->handle, p->handle_len);
    }
    leave();
    return l ? VXI11_OK : VXI11_ERR_INVALID_LINK;
}

void vxi11_link_srq(void)
{
    enter();
    for (int i = 0; i < CONFIG_VXI11_MAX_LINKS; i++) {
        links[i].srq_pending = links[i].srq_enabled;
    }
    leave();
}

bool vxi11_link_take_srq(const void **conn, uint8_t handle[VXI11_MAX_SRQ_HANDLE], size_t *len)
{
    bool found = false;

    enter();
    for (int i = 0; i < CONFIG_VXI11_MAX_LINKS && !found; i++) {
        vxi11_link_t *l = &links[i];
        if (l->srq_pending) {
            l->srq_pending = false;
            *conn = l->conn;
            *len = l->srq_handle_len;
            memcpy(handle, l->srq_handle, l->srq_handle_len);
            found = true;
        }
    }
    leave();
    return found;
}

/* --------------------------------------------------------------- operations */

vxi11_error_t vxi11_op_begin(void *conn, int32_t lid, vxi11_link_t **link)
{
    enter();
    vxi11_link_t *l = find_own(conn, lid);
    if (l) {
        l->abort = false;
        l->task = xTaskGetCurrentTaskHandle();
    }
    leave();
    *link = l;
    return l ? VXI11_OK : VXI11_ERR_INVALID_LINK;
}

void vxi11_op_end(vxi11_link_t *l)
{
    enter();
    l->task = NULL;
    leave();
}

bool vxi11_op_aborted(const vxi11_link_t *l)
{
    enter();
    bool abort = l->abort;
    leave();
    return abort;
}

static vxi11_error_t wait_lock(vxi11_link_t *l, bool wait, uint32_t timeout_ms, bool acquire)
{
    int64_t deadline = esp_timer_get_time() + (wait ? timeout_ms : 0) * 1000LL;

    if (acquire && l->lock.locked) {
        return VXI11_ERR_LOCKED;        /* own lock, waiting is pointless (RULE B.6.72) */
    }
    for (bool waited = false; ; waited = true) {
        int64_t left_ms = (deadline - esp_timer_get_time() + 999) / 1000;

        /* If the client is gone, nobody is left to read the reply */
        if (vxi11_op_aborted(l) || (waited && rpc_conn_lost(l->conn))) {
            gpib_lock_give_up(&l->lock);
            return VXI11_ERR_ABORT;
        }
        if (gpib_lock_try(&l->lock, acquire, left_ms > 0)) {
            return VXI11_OK;
        }
        if (left_ms <= 0) {
            return VXI11_ERR_LOCKED;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(left_ms < POLL_MS ? left_ms : POLL_MS) + 1);
    }
}

vxi11_error_t vxi11_op_wait_lock(vxi11_link_t *l, bool wait, uint32_t timeout_ms)
{
    return wait_lock(l, wait, timeout_ms, false);
}

vxi11_error_t vxi11_op_lock(vxi11_link_t *l, bool wait, uint32_t timeout_ms)
{
    return wait_lock(l, wait, timeout_ms, true);
}
