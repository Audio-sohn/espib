#include <stdbool.h>
#include "driver/gpio.h"
#include "gpib_hal.h"

/* Index = bit number in the data byte / control mask */
static const gpio_num_t data_pins[8] = {
    GPIB_PIN_DIO1, GPIB_PIN_DIO2, GPIB_PIN_DIO3, GPIB_PIN_DIO4,
    GPIB_PIN_DIO5, GPIB_PIN_DIO6, GPIB_PIN_DIO7, GPIB_PIN_DIO8,
};

static const gpio_num_t ctrl_pins[8] = {
    GPIB_PIN_DAV, GPIB_PIN_NRFD, GPIB_PIN_NDAC, GPIB_PIN_ATN,
    GPIB_PIN_EOI, GPIB_PIN_SRQ,  GPIB_PIN_IFC,  GPIB_PIN_REN,
};

#define CTRL_SYSCTL  (GPIB_CTRL_ATN | GPIB_CTRL_IFC | GPIB_CTRL_REN)

static bool    configured;
static uint8_t data_owned;   /* DIO lines we may assert */
static uint8_t ctrl_owned;   /* control lines we may assert */

/* Open drain: level 0 pulls the line low (asserted), level 1 releases it */
static inline void drive(gpio_num_t pin, bool asserted)
{
    gpio_set_level(pin, asserted ? 0 : 1);
}

static inline bool asserted(gpio_num_t pin)
{
    return gpio_get_level(pin) == 0;
}

esp_err_t gpib_hal_config_pins(void)
{
    uint64_t mask = 0;

    /* Latch "released" before the output driver is enabled -> no low glitch */
    for (int i = 0; i < 8; i++) {
        drive(data_pins[i], false);
        drive(ctrl_pins[i], false);
        mask |= (1ULL << data_pins[i]) | (1ULL << ctrl_pins[i]);
    }

    const gpio_config_t cfg = {
        .pin_bit_mask = mask,
        .mode         = GPIO_MODE_INPUT_OUTPUT_OD,  /* open drain, input stays readable */
        .pull_up_en   = GPIO_PULLUP_DISABLE,        /* external pull-ups */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        return err;
    }

    data_owned = 0xFF;
    ctrl_owned = GPIB_CTRL_ALL;
    configured = true;
    return ESP_OK;
}

esp_err_t gpib_hal_set_data_out(uint8_t data)
{
    if (!configured) {
        return ESP_ERR_INVALID_STATE;
    }

    if (data & ~data_owned) {
        // trying to write to forbidden DIO lines
        return ESP_ERR_INVALID_STATE;
    }
    for (int i = 0; i < 8; i++) {
        drive(data_pins[i], (data >> i) & 1);
    }
    return ESP_OK;
}

esp_err_t gpib_hal_read_data_in(uint8_t *data)
{
    if (!configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!data) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) {
        v |= (uint8_t)asserted(data_pins[i]) << i;
    }
    *data = v;
    return ESP_OK;
}

esp_err_t gpib_hal_set_control_lines(uint8_t mask, uint8_t controldata)
{
    if (!configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (mask & controldata & ~ctrl_owned) {
        return ESP_ERR_INVALID_STATE;
    }
    for (int i = 0; i < 8; i++) {
        if (mask & (1u << i)) {
            drive(ctrl_pins[i], (controldata >> i) & 1);
        }
    }
    return ESP_OK;
}

esp_err_t gpib_hal_read_control_lines(uint8_t *state)
{
    if (!configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!state) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) {
        v |= (uint8_t)asserted(ctrl_pins[i]) << i;
    }
    *state = v;
    return ESP_OK;
}

esp_err_t gpib_hal_set_direction(gpib_dir_t dir)
{
    uint8_t d_own, c_own;

    if (!configured) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (dir) {
    case GPIB_DIR_ALL:
        d_own = 0xFF;
        c_own = GPIB_CTRL_ALL;
        break;
    case GPIB_DIR_TALKER:
        d_own = 0xFF;
        c_own = CTRL_SYSCTL | GPIB_CTRL_DAV | GPIB_CTRL_EOI;
        break;
    case GPIB_DIR_LISTENER:
        d_own = 0x00;
        c_own = CTRL_SYSCTL | GPIB_CTRL_NRFD | GPIB_CTRL_NDAC;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    /* Release everything the new role must not drive */
    for (int i = 0; i < 8; i++) {
        if (!(d_own & (1u << i))) {
            drive(data_pins[i], false);
        }
        if (!(c_own & (1u << i))) {
            drive(ctrl_pins[i], false);
        }
    }
    data_owned = d_own;
    ctrl_owned = c_own;
    return ESP_OK;
}

esp_err_t gpib_hal_set_srq_isr(void (*isr)(void *arg), void *arg)
{
    if (!configured) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {    /* already installed */
        return err;
    }
    err = gpio_set_intr_type(GPIB_PIN_SRQ, GPIO_INTR_NEGEDGE);
    if (err != ESP_OK) {
        return err;
    }
    return gpio_isr_handler_add(GPIB_PIN_SRQ, isr, arg);
}

esp_err_t gpib_hal_enable_srq_isr(bool enable)
{
    return enable ? gpio_intr_enable(GPIB_PIN_SRQ) : gpio_intr_disable(GPIB_PIN_SRQ);
}
