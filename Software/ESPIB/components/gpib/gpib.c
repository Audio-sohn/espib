#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "gpib_backend.h"

#define TASK_PRIO   10
#define TASK_CORE   1
#define STACK_SIZE  4096

enum { JOB_QUEUED, JOB_RUNNING, JOB_DONE };

static gpib_job_t       *queue;         /* oldest first */
static TaskHandle_t      gpib_task;
static StaticTask_t      task_buf;
static StackType_t       stack[STACK_SIZE];
static SemaphoreHandle_t mutex;
static StaticSemaphore_t mutex_buf;

/* Held only for list accesses, never during I/O */
static void enter(void) { xSemaphoreTake(mutex, portMAX_DELAY); }
static void leave(void) { xSemaphoreGive(mutex); }

/* Call with mutex held. */
static void finish_queued(gpib_job_t *job, gpib_status_t status)
{
    gpib_job_t **p = &queue;

    while (*p != job) {
        p = &(*p)->next;
    }
    *p = job->next;
    job->status = status;
    job->state = JOB_DONE;
}

void gpib_submit(gpib_job_t *job)
{
    gpib_job_t **p = &queue;

    job->status = GPIB_OK;
    job->count = 0;
    job->end = 0;
    job->stb = 0;
    job->state = JOB_QUEUED;
    job->cancel = false;
    job->task = xTaskGetCurrentTaskHandle();
    job->next = NULL;

    enter();
    while (*p) {
        p = &(*p)->next;
    }
    *p = job;
    leave();
    xTaskNotifyGive(gpib_task);
}

bool gpib_wait(gpib_job_t *job, uint32_t ms)
{
    for (int pass = 0; ; pass++) {
        int64_t left_ms = (job->deadline_us - esp_timer_get_time() + 999) / 1000;

        enter();
        if (job->state == JOB_QUEUED && left_ms <= 0) {
            finish_queued(job, GPIB_ERR_TIMEOUT);   /* the bus was busy all the time */
        }
        bool done = job->state == JOB_DONE;
        if (job->state == JOB_QUEUED && left_ms < ms) {
            ms = (uint32_t)left_ms;
        }
        leave();

        if (done || pass > 0) {
            return done;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms) + 1);
    }
}

void gpib_cancel(gpib_job_t *job)
{
    enter();
    if (job->state == JOB_QUEUED) {
        finish_queued(job, GPIB_ERR_CANCELLED);
    }
    job->cancel = true;
    leave();
}

bool gpib_job_stopped(gpib_job_t *job)
{
    enter();
    bool cancel = job->cancel;
    leave();

    if (cancel) {
        job->status = GPIB_ERR_CANCELLED;
    } else if (esp_timer_get_time() >= job->deadline_us) {
        job->status = GPIB_ERR_TIMEOUT;
    }
    return job->status != GPIB_OK;
}

void gpib_job_progress(gpib_job_t *job)
{
    if (job->byte_timeout_ms != 0) {
        job->deadline_us = esp_timer_get_time() + job->byte_timeout_ms * 1000LL;
    }
}

static void run(void *arg)
{
    for (;;) {
        enter();
        gpib_job_t *job = queue;
        if (job) {
            queue = job->next;
            job->state = JOB_RUNNING;
        }
        leave();
        if (!job) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }

        gpib_job_progress(job);
        gpib_backend_execute(job);

        enter();
        TaskHandle_t waiting = job->task;
        job->state = JOB_DONE;      /* from here on the job belongs to the caller again */
        leave();
        xTaskNotifyGive(waiting);
    }
}

esp_err_t gpib_init(void)
{
    esp_err_t err = gpib_backend_init();

    if (err != ESP_OK) {
        return err;
    }
    mutex = xSemaphoreCreateMutexStatic(&mutex_buf);
    gpib_lock_init();
    gpib_task = xTaskCreateStaticPinnedToCore(run, "gpib", STACK_SIZE, NULL, TASK_PRIO,
                                              stack, &task_buf, TASK_CORE);
    return ESP_OK;
}
