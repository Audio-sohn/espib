/*
 * GPIB hardware abstraction layer.
 *
 * Direct GPIO connection, all lines open drain with external pull-ups.
 * The HAL hides the negative GPIB logic: "asserted" (bit = 1) always means
 * the line is pulled low. A released line is never driven high, the pull-ups
 * do that.
 *
 * No protocol and no handshake logic lives here.
 */
#ifndef GPIB_HAL_H
#define GPIB_HAL_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"

/* Pin mapping according to Hardware/espib_gpio_gpib_mapping.md */
#if CONFIG_IDF_TARGET_ESP32S3
#define GPIB_PIN_DIO1  4
#define GPIB_PIN_DIO2  5
#define GPIB_PIN_DIO3  6
#define GPIB_PIN_DIO4  7
#define GPIB_PIN_DIO5  14
#define GPIB_PIN_DIO6  13
#define GPIB_PIN_DIO7  12
#define GPIB_PIN_DIO8  11
#define GPIB_PIN_DAV   16
#define GPIB_PIN_NRFD  17
#define GPIB_PIN_NDAC  18
#define GPIB_PIN_ATN   10
#define GPIB_PIN_EOI   15
#define GPIB_PIN_SRQ   9
#define GPIB_PIN_IFC   8
#define GPIB_PIN_REN   21
#elif CONFIG_IDF_TARGET_ESP32
/* Unusable: 6-11 (flash), 34-39 (input only). Avoided: 0, 2, 12, 15 (sampled at boot) */
#define GPIB_PIN_DIO1  4
#define GPIB_PIN_DIO2  16
#define GPIB_PIN_DIO3  17
#define GPIB_PIN_DIO4  5
#define GPIB_PIN_DIO5  25
#define GPIB_PIN_DIO6  26
#define GPIB_PIN_DIO7  27
#define GPIB_PIN_DIO8  14
#define GPIB_PIN_DAV   19
#define GPIB_PIN_NRFD  21
#define GPIB_PIN_NDAC  22
#define GPIB_PIN_ATN   33
#define GPIB_PIN_EOI   18
#define GPIB_PIN_SRQ   32
#define GPIB_PIN_IFC   23
#define GPIB_PIN_REN   13
#else
#error "No pin mapping for this chip"
#endif

/* Control line bits, used as mask and as state (1 = asserted) */
#define GPIB_CTRL_DAV   (1u << 0)
#define GPIB_CTRL_NRFD  (1u << 1)
#define GPIB_CTRL_NDAC  (1u << 2)
#define GPIB_CTRL_ATN   (1u << 3)
#define GPIB_CTRL_EOI   (1u << 4)
#define GPIB_CTRL_SRQ   (1u << 5)
#define GPIB_CTRL_IFC   (1u << 6)
#define GPIB_CTRL_REN   (1u << 7)
#define GPIB_CTRL_ALL   0xFFu

typedef enum {
    GPIB_DIR_ALL,       /* every line drivable (state after config, bench/debug use) */
    GPIB_DIR_TALKER,    /* drives DIO, DAV, EOI; NRFD/NDAC input only */
    GPIB_DIR_LISTENER,  /* drives NRFD, NDAC; DIO/DAV/EOI input only */
} gpib_dir_t;

/*
 * Lines not owned by the current direction: asserting them fails with
 * ESP_ERR_INVALID_STATE, releasing them is always allowed.
 */

/*
 * Initialize the GPIOs: all lines released, open drain, readable,
 * direction GPIB_DIR_ALL. Lines are latched released before the output
 * driver is enabled, so there is no low glitch.
 */
esp_err_t gpib_hal_config_pins(void);

/* Output a data byte on DIO1-DIO8. DIO1 = bit 0, bit = 1 asserts the line. */
esp_err_t gpib_hal_set_data_out(uint8_t data);

/* Read DIO1-DIO8 from the bus. DIO1 = bit 0, bit = 1 means asserted. */
esp_err_t gpib_hal_read_data_in(uint8_t *data);

/*
 * Assert or release control lines. Only lines selected in mask are touched,
 * for those the matching bit in on decides (1 = assert, 0 = release).
 */
esp_err_t gpib_hal_set_control_lines(uint8_t mask, uint8_t on);

/* Read the state of all control lines (GPIB_CTRL_* bits, 1 = asserted). */
esp_err_t gpib_hal_read_control_lines(uint8_t *state);

/*
 * Configure GPIO directions for talker or listener operation.
 * Lines the role does not drive are released and become input only
 * (asserting them is refused). The pin mode itself stays open drain:
 * a released open-drain pin is high impedance, and switching the IDF pin
 * mode at runtime would briefly drive the line high push-pull.
 * ATN, IFC and REN (system controller) stay drivable in every role,
 * SRQ is input only except in GPIB_DIR_ALL.
 */
esp_err_t gpib_hal_set_direction(gpib_dir_t dir);

/*
 * Calls isr when SRQ is asserted, on the core of the calling task. Enabled
 * at once. While it is disabled, edges are lost.
 */
esp_err_t gpib_hal_set_srq_isr(void (*isr)(void *arg), void *arg);
esp_err_t gpib_hal_enable_srq_isr(bool enable);

#endif
