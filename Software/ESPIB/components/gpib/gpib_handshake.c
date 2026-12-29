#include "esp_err.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gpib_backend.h"
#include "gpib_hal.h"
#include "gpib_handshake.h"

#define SETTLE_US       5       /* data valid before DAV, at least 2 us (T1) */
#define SPIN_US         1000    /* poll this long, then sleep between polls */
#define NO_LISTENER_US  1000    /* NRFD and NDAC both released for this long */
#define YIELD_US        50000   /* let other tasks run during fast transfers */

static void set(uint8_t mask, uint8_t on)
{
    ESP_ERROR_CHECK(gpib_hal_set_control_lines(mask, on));
}

static uint8_t get(void)
{
    uint8_t lines;

    ESP_ERROR_CHECK(gpib_hal_read_control_lines(&lines));
    return lines;
}

/* To be called in every pass of a loop that has been waiting since start. */
static bool keep_waiting(gpib_job_t *job, int64_t start)
{
    if (esp_timer_get_time() - start < SPIN_US) {
        return true;
    }
    vTaskDelay(1);
    return !gpib_job_stopped(job);
}

/* A fast device never makes the loops above sleep. */
static bool yield(gpib_job_t *job)
{
    static int64_t last;

    if (esp_timer_get_time() - last < YIELD_US) {
        return true;
    }
    vTaskDelay(1);
    last = esp_timer_get_time();
    return !gpib_job_stopped(job);
}

static bool wait_line(gpib_job_t *job, uint8_t line, bool asserted)
{
    int64_t start = esp_timer_get_time();

    while (((get() & line) != 0) != asserted) {
        if (!keep_waiting(job, start)) {
            return false;
        }
    }
    return true;
}

/*
 * Listeners are ready when NRFD is released while NDAC is still asserted. A
 * device that takes part in the handshake never releases both.
 */
static bool wait_ready(gpib_job_t *job)
{
    int64_t start = esp_timer_get_time();
    int64_t silent_since = 0;

    for (;;) {
        uint8_t lines = get() & (GPIB_CTRL_NRFD | GPIB_CTRL_NDAC);

        if (lines == GPIB_CTRL_NDAC) {
            return true;
        }
        if (lines != 0) {
            silent_since = 0;
        } else if (silent_since == 0) {
            silent_since = esp_timer_get_time();
        } else if (esp_timer_get_time() - silent_since > NO_LISTENER_US) {
            job->status = GPIB_ERR_NO_LISTENER;
            return false;
        }
        if (!keep_waiting(job, start)) {
            return false;
        }
    }
}

bool gpib_write_byte(gpib_job_t *job, uint8_t b, bool eoi)
{
    if (!yield(job)) {
        return false;
    }
    ESP_ERROR_CHECK(gpib_hal_set_data_out(b));
    set(GPIB_CTRL_EOI, eoi ? GPIB_CTRL_EOI : 0);
    esp_rom_delay_us(SETTLE_US);

    bool ok = wait_ready(job);
    if (ok) {
        set(GPIB_CTRL_DAV, GPIB_CTRL_DAV);
        ok = wait_line(job, GPIB_CTRL_NDAC, false);
        set(GPIB_CTRL_DAV, 0);
        esp_rom_delay_us(1);
    }
    set(GPIB_CTRL_EOI, 0);
    ESP_ERROR_CHECK(gpib_hal_set_data_out(0));
    return ok;
}

bool gpib_read_byte(gpib_job_t *job, uint8_t *b, bool *eoi, bool *received)
{
    *received = false;
    if (!yield(job)) {
        return false;
    }
    set(GPIB_CTRL_NRFD, 0);
    bool ok = wait_line(job, GPIB_CTRL_DAV, true);
    set(GPIB_CTRL_NRFD, GPIB_CTRL_NRFD);
    if (!ok) {
        return false;       /* a byte sent just now is not accepted, the talker keeps it */
    }

    ESP_ERROR_CHECK(gpib_hal_read_data_in(b));
    *eoi = get() & GPIB_CTRL_EOI;
    *received = true;
    set(GPIB_CTRL_NDAC, 0);
    ok = wait_line(job, GPIB_CTRL_DAV, false);
    set(GPIB_CTRL_NDAC, GPIB_CTRL_NDAC);
    return ok;
}
