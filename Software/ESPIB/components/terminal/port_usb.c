/*
 * USB port built into the chip.
 *
 * The driver discards received data when its buffer is full. Flow control is
 * added here: without the receive interrupt the last packet stays in the
 * hardware, and the host has to wait.
 */
#include <stdio.h>
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_select.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "hal/usb_serial_jtag_ll.h"
#include "sdkconfig.h"
#include "port.h"

#define RX_SIZE   4096
#define RX_LIMIT  (RX_SIZE / 2)     /* well above the few packets that may still arrive */
#define TX_SIZE   1024
#define TX_CHUNK  256

#if CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
#define STR_(x)  #x
#define STR(x)   STR_(x)
#define LOG_DEV  "/dev/uart/" STR(CONFIG_ESP_CONSOLE_UART_NUM)
#else
#define LOG_DEV  "/dev/null"
#endif

static void IRAM_ATTR on_event(usj_select_notif_t event, int *task_woken)
{
    if (event == USJ_SELECT_READ_NOTIF && usb_serial_jtag_get_read_bytes_available() > RX_LIMIT) {
        usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
    }
}

esp_err_t port_init(void)
{
    usb_serial_jtag_driver_config_t cfg = { .tx_buffer_size = TX_SIZE, .rx_buffer_size = RX_SIZE };

    if (!freopen(LOG_DEV, "w", stdout)) {
        return ESP_FAIL;
    }
    esp_err_t err = usb_serial_jtag_driver_install(&cfg);
    if (err == ESP_OK) {
        usb_serial_jtag_set_select_notif_callback(on_event);
        /*
         * The boot log may have left a full packet in the hardware. The host
         * waits for more until a shorter one follows, and would then receive
         * the log together with the first reply. This interrupt sends an empty
         * packet as soon as the host has fetched it.
         */
        usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
    }
    return err;
}

size_t port_read(uint8_t *buf, size_t len, uint32_t ms)
{
    /* Every time: a write at the same moment can undo it, the register is shared */
    if (usb_serial_jtag_get_read_bytes_available() <= RX_LIMIT) {
        usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
    }
    return usb_serial_jtag_read_bytes(buf, len, pdMS_TO_TICKS(ms));
}

bool port_write(const void *data, size_t len, uint32_t ms)
{
    const uint8_t *p = data;

    while (len > 0) {
        size_t n = len < TX_CHUNK ? len : TX_CHUNK;

        if (usb_serial_jtag_write_bytes(p, n, pdMS_TO_TICKS(ms)) != (int)n) {
            return false;
        }
        p += n;
        len -= n;
    }
    return true;
}
