#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"
#include "port.h"

#define PORT     CONFIG_ESP_CONSOLE_UART_NUM
#define RX_SIZE  4096

esp_err_t port_init(void)
{
    return uart_driver_install(PORT, RX_SIZE, 0, 0, NULL, 0);
}

size_t port_read(uint8_t *buf, size_t len, uint32_t ms)
{
    int n = uart_read_bytes(PORT, buf, 1, pdMS_TO_TICKS(ms));

    if (n == 1 && len > 1) {
        n += uart_read_bytes(PORT, buf + 1, len - 1, 0);
    }
    return n > 0 ? n : 0;
}

bool port_write(const void *data, size_t len, uint32_t ms)
{
    return uart_write_bytes(PORT, data, len) == (int)len;
}
