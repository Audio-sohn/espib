/*
 * Test backend: the console takes the place of the instrument.
 *
 * Sent data appears there unchanged, between log output. Addresses are
 * ignored. The end of a line (CR, LF or CR LF) is received as LF with EOI.
 */
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "gpib_backend.h"

#define PORT     CONFIG_ESP_CONSOLE_UART_NUM
#define RX_SIZE  4096
#define POLL_MS  10

/* No service requests here */
bool gpib_srq(void)
{
    return false;
}

bool gpib_srq_wait(void)
{
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return false;
}

esp_err_t gpib_backend_init(void)
{
    return uart_driver_install(PORT, RX_SIZE, 0, 0, NULL, 0);
}

static void send(gpib_job_t *job)
{
    while (job->count < job->tx_len) {
        /* Only fills the FIFO, so that a long message can be stopped */
        int n = uart_tx_chars(PORT, (const char *)job->tx + job->count, job->tx_len - job->count);
        if (n > 0) {
            job->count += n;
            gpib_job_progress(job);
        } else if (gpib_job_stopped(job)) {
            return;
        } else {
            vTaskDelay(1);
        }
    }
    while (uart_wait_tx_done(PORT, pdMS_TO_TICKS(POLL_MS)) == ESP_ERR_TIMEOUT) {
        if (gpib_job_stopped(job)) {
            return;
        }
    }
}

/* Returns false if nothing arrived within POLL_MS. */
static bool read_byte(uint8_t *b)
{
    static bool after_cr;

    if (uart_read_bytes(PORT, b, 1, pdMS_TO_TICKS(POLL_MS)) != 1) {
        return false;
    }
    bool skip = after_cr && *b == '\n';     /* CR LF is one line end */
    after_cr = *b == '\r';
    if (after_cr) {
        *b = '\n';
    }
    return !skip;
}

static void receive(gpib_job_t *job)
{
    /* What follows the end of the message stays in the driver's buffer for the next read */
    while (job->count < job->rx_cap && job->end == 0) {
        uint8_t b;

        if (read_byte(&b)) {
            job->rx[job->count++] = b;
            gpib_job_progress(job);
            if (b == job->term_char) {
                job->end |= GPIB_END_CHAR;
            }
            if (b == '\n') {
                job->end |= GPIB_END_EOI;
            }
            if (job->count % 64 != 0) {
                continue;       /* during a fast transfer, check only now and then */
            }
        }
        if (job->end == 0 && job->count < job->rx_cap && gpib_job_stopped(job)) {
            return;
        }
    }
    if (job->count == job->rx_cap) {
        job->end |= GPIB_END_COUNT;
    }
}

void gpib_backend_execute(gpib_job_t *job)
{
    switch (job->op) {
    case GPIB_SEND:
        send(job);
        break;
    case GPIB_RECEIVE:
        receive(job);
        break;
    default:
        job->status = GPIB_ERR_NOT_SUPPORTED;
        break;
    }
}
