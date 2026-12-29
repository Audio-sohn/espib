/*
 * Backend for the bus: control sequences of IEEE 488.2, section 16.2.
 *
 * Every operation on a device addresses it again, except for a read that
 * continues the previous one. Operations without an address use the bus as the
 * previous ones left it, so ATN and the role as talker or listener are not
 * reset after a successful operation.
 */
#include <stdatomic.h>
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "gpib_backend.h"
#include "gpib_hal.h"
#include "gpib_handshake.h"

/* Interface messages */
#define GTL  0x01
#define SDC  0x04
#define GET  0x08
#define LLO  0x11
#define DCL  0x14
#define SPE  0x18
#define SPD  0x19
#define LAD(addr)  (0x20 | (addr))
#define UNL  0x3F
#define TAD(addr)  (0x40 | (addr))
#define UNT  0x5F
#define SAD(addr)  (0x60 | (addr))

#define IFC_US              200         /* at least 100 us */
#define ATN_US              2           /* devices react to ATN within 200 ns */
#define RECOVER_TIMEOUT_US  100000
#define LINE_SETTLE_US      20
#define SRQ_SETTLE_US       20          /* shorter pulses are noise */

static void set(uint8_t mask, uint8_t on)
{
    ESP_ERROR_CHECK(gpib_hal_set_control_lines(mask, on));
}

/* The bridge itself as talker or listener, as other devices would see it */
static uint8_t s_own_addr = CONFIG_GPIB_OWN_ADDRESS;
static bool    s_talks, s_listens;

/* ------------------------------------------------------------------- roles */

/* Active controller: ATN asserted, ready to send commands */
static void take_control(void)
{
    /* As a listener we still hold NRFD, so the talker cannot start a byte */
    set(GPIB_CTRL_ATN, GPIB_CTRL_ATN);
    esp_rom_delay_us(ATN_US);
    ESP_ERROR_CHECK(gpib_hal_set_direction(GPIB_DIR_TALKER));
}

static void become_talker(void)
{
    ESP_ERROR_CHECK(gpib_hal_set_direction(GPIB_DIR_TALKER));
    set(GPIB_CTRL_ATN, 0);
    esp_rom_delay_us(ATN_US);
}

static void become_listener(void)
{
    const uint8_t hold = GPIB_CTRL_NRFD | GPIB_CTRL_NDAC;

    ESP_ERROR_CHECK(gpib_hal_set_direction(GPIB_DIR_LISTENER));
    set(hold, hold);        /* before the talker sees ATN go away */
    set(GPIB_CTRL_ATN, 0);
}

/* --------------------------------------------------------------- sequences */

static bool command(gpib_job_t *job, uint8_t c)
{
    if (!gpib_write_byte(job, c, false)) {
        return false;
    }
    c &= 0x7F;
    if (c >= TAD(0) && c <= UNT) {
        s_talks = c == TAD(s_own_addr);
        s_listens = s_listens && !s_talks;
    } else if (c == LAD(s_own_addr)) {
        s_listens = true;
        s_talks = false;
    } else if (c == UNL) {
        s_listens = false;
    }
    return true;
}

/* Secondary address, if there is one */
static bool secondary(gpib_job_t *job)
{
    return job->addr.sad == GPIB_NO_ADDR || command(job, SAD(job->addr.sad));
}

/* The device listens, we talk. */
static bool address_listener(gpib_job_t *job)
{
    take_control();
    return command(job, TAD(s_own_addr)) && command(job, UNL) &&
           command(job, LAD(job->addr.pad)) && secondary(job);
}

static bool has_device(const gpib_job_t *job)
{
    return job->addr.pad != GPIB_NO_ADDR;
}

static bool send(gpib_job_t *job)
{
    if (has_device(job) && !address_listener(job)) {
        return false;
    }
    become_talker();
    while (job->count < job->tx_len) {
        bool last = job->count == job->tx_len - 1;

        if (!gpib_write_byte(job, job->tx[job->count], last && job->eoi)) {
            return false;
        }
        job->count++;
        gpib_job_progress(job);
    }
    return true;
}

/*
 * Device whose message was read only in part because the buffer was full. It is
 * still addressed to talk. Some devices start their message from the beginning
 * when they are addressed again, so the next read must not do that.
 *
 * A term char counts as the end of the message: devices that send no EOI may
 * need to be addressed again to send the next one.
 */
static gpib_addr_t s_talker = { .pad = GPIB_NO_ADDR, .sad = GPIB_NO_ADDR };

static bool continues(const gpib_job_t *job, gpib_addr_t talker)
{
    return has_device(job) && job->addr.pad == talker.pad && job->addr.sad == talker.sad;
}

static bool receive(gpib_job_t *job, gpib_addr_t talker)
{
    if (has_device(job) && !continues(job, talker)) {
        take_control();
        if (!(command(job, UNL) && command(job, LAD(s_own_addr)) &&
              command(job, TAD(job->addr.pad)) && secondary(job))) {
            return false;
        }
    }
    become_listener();
    while (job->count < job->rx_cap && job->end == 0) {
        bool eoi, received;
        uint8_t b;
        bool ok = gpib_read_byte(job, &b, &eoi, &received);

        if (received) {
            job->rx[job->count++] = b;
            gpib_job_progress(job);
        }
        if (!ok) {
            return false;
        }
        if (b == job->term_char) {
            job->end |= GPIB_END_CHAR;
        }
        if (eoi) {
            job->end |= GPIB_END_EOI;
        }
    }
    if (job->end == 0) {
        s_talker = has_device(job) ? job->addr : talker;
    }
    if (job->count == job->rx_cap) {
        job->end |= GPIB_END_COUNT;
    }
    return true;
}

static bool serial_poll(gpib_job_t *job)
{
    bool eoi, received;

    take_control();
    if (!(command(job, UNL) && command(job, LAD(s_own_addr)) && command(job, SPE) &&
          command(job, TAD(job->addr.pad)) && secondary(job))) {
        return false;
    }
    become_listener();
    if (!gpib_read_byte(job, &job->stb, &eoi, &received)) {
        return false;
    }
    take_control();
    return command(job, SPD) && command(job, UNT);
}

/* Sends c to the device, or as it is without an address. */
static bool addressed_command(gpib_job_t *job, uint8_t c)
{
    if (has_device(job)) {
        return address_listener(job) && command(job, c);
    }
    take_control();
    return command(job, c);
}

static bool send_commands(gpib_job_t *job)
{
    take_control();
    while (job->count < job->tx_len) {
        if (!command(job, job->tx[job->count])) {
            return false;
        }
        job->count++;
    }
    return true;
}

static void set_atn(bool on)
{
    if (on) {
        take_control();
    } else if (s_listens) {
        become_listener();      /* the talker waits until somebody reads */
    } else {
        become_talker();
    }
}

static void pulse_ifc(void)
{
    set(GPIB_CTRL_IFC, GPIB_CTRL_IFC);
    esp_rom_delay_us(IFC_US);
    set(GPIB_CTRL_IFC, 0);
    s_talks = false;
    s_listens = false;
}

static uint32_t bus_status(uint32_t item)
{
    uint8_t lines;

    ESP_ERROR_CHECK(gpib_hal_read_control_lines(&lines));
    switch (item) {
    case GPIB_STATUS_REN:               return (lines & GPIB_CTRL_REN) != 0;
    case GPIB_STATUS_SRQ:               return (lines & GPIB_CTRL_SRQ) != 0;
    case GPIB_STATUS_NDAC:              return (lines & GPIB_CTRL_NDAC) != 0;
    case GPIB_STATUS_SYSTEM_CONTROLLER: return 1;
    case GPIB_STATUS_IN_CHARGE:         return 1;
    case GPIB_STATUS_TALKER:            return s_talks;
    case GPIB_STATUS_LISTENER:          return s_listens;
    case GPIB_STATUS_ADDRESS:           return s_own_addr;
    }
    return 0;
}

#if CONFIG_GPIB_LINE_TEST
static uint32_t drive_lines(uint32_t on)
{
    uint8_t data, control;

    ESP_ERROR_CHECK(gpib_hal_set_direction(GPIB_DIR_ALL));
    ESP_ERROR_CHECK(gpib_hal_set_data_out(on & 0xFF));
    set(GPIB_CTRL_ALL, on >> 8 & 0xFF);
    esp_rom_delay_us(LINE_SETTLE_US);
    ESP_ERROR_CHECK(gpib_hal_read_data_in(&data));
    ESP_ERROR_CHECK(gpib_hal_read_control_lines(&control));
    return (uint32_t)control << 8 | data;
}
#endif

static bool execute(gpib_job_t *job)
{
    gpib_addr_t talker = s_talker;

    if (job->op == GPIB_BUS_STATUS) {
        job->value = bus_status(job->value);
        return true;
    }

    s_talker.pad = GPIB_NO_ADDR;        /* only a partial read sets it again */
    switch (job->op) {
    case GPIB_SEND:
        return send(job);
    case GPIB_RECEIVE:
        return receive(job, talker);
    case GPIB_CLEAR:
        return addressed_command(job, has_device(job) ? SDC : DCL);
    case GPIB_TRIGGER:
        return addressed_command(job, GET);
    case GPIB_REMOTE:
        set(GPIB_CTRL_REN, GPIB_CTRL_REN);
        return addressed_command(job, LLO);
    case GPIB_LOCAL:
        return addressed_command(job, GTL);
    case GPIB_SERIAL_POLL:
        return serial_poll(job);
    case GPIB_COMMAND:
        return send_commands(job);
    case GPIB_SET_ATN:
        set_atn(job->value);
        return true;
    case GPIB_SET_REN:
        set(GPIB_CTRL_REN, job->value ? GPIB_CTRL_REN : 0);
        return true;
    case GPIB_SET_ADDRESS:
        s_own_addr = (uint8_t)job->value;
        return true;
    case GPIB_PULSE_IFC:
        pulse_ifc();
        take_control();
        return true;
    case GPIB_LINES:
#if CONFIG_GPIB_LINE_TEST
        job->value = drive_lines(job->value);
        return true;
#endif
    case GPIB_BUS_STATUS:
        break;
    }
    job->status = GPIB_ERR_NOT_SUPPORTED;
    return false;
}

/*
 * Brings the bus into a defined state after an error, with a deadline of its
 * own. No IFC, it would affect all devices.
 */
static void recover(gpib_op_t failed)
{
    gpib_job_t job = { .deadline_us = esp_timer_get_time() + RECOVER_TIMEOUT_US };

    take_control();
    if (failed == GPIB_SERIAL_POLL) {
        command(&job, SPD);
    }
    if (job.status == GPIB_OK && command(&job, UNT)) {
        command(&job, UNL);
    }
    s_talks = false;
    s_listens = false;
    become_talker();
}

/* --------------------------------------------------------------------- SRQ */

static TaskHandle_t s_srq_task;
static atomic_bool  s_srq_edge;

/* Disables itself: without a powered device the line floats and may toggle fast */
static void srq_isr(void *arg)
{
    BaseType_t woken = pdFALSE;

    gpib_hal_enable_srq_isr(false);
    atomic_store(&s_srq_edge, true);
    vTaskNotifyGiveFromISR(s_srq_task, &woken);
    portYIELD_FROM_ISR(woken);
}

bool gpib_srq(void)
{
    uint8_t lines;

    ESP_ERROR_CHECK(gpib_hal_read_control_lines(&lines));
    return lines & GPIB_CTRL_SRQ;
}

bool gpib_srq_wait(void)
{
    if (!s_srq_task) {
        s_srq_task = xTaskGetCurrentTaskHandle();
        ESP_ERROR_CHECK(gpib_hal_set_srq_isr(srq_isr, NULL));
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (!atomic_exchange(&s_srq_edge, false)) {
        return false;
    }
    esp_rom_delay_us(SRQ_SETTLE_US);
    bool srq = gpib_srq();
    vTaskDelay(1);
    ESP_ERROR_CHECK(gpib_hal_enable_srq_isr(true));
    return srq || gpib_srq();       /* may have been asserted while disabled */
}

/* ----------------------------------------------------------------- backend */

esp_err_t gpib_backend_init(void)
{
    esp_err_t err = gpib_hal_config_pins();

    if (err != ESP_OK) {
        return err;
    }
    ESP_ERROR_CHECK(gpib_hal_set_direction(GPIB_DIR_TALKER));
    pulse_ifc();
    set(GPIB_CTRL_REN, GPIB_CTRL_REN);      /* VXI-11.2 RULE B.5 */
    return ESP_OK;
}

void gpib_backend_execute(gpib_job_t *job)
{
    if (!execute(job)) {
        recover(job->op);
    }
}
