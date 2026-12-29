/* Serial port of the terminal */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* The port is also a log output before this call, but not afterwards. */
esp_err_t port_init(void);

/* Waits up to ms for data, returns the number of bytes read. Call at least once per second. */
size_t port_read(uint8_t *buf, size_t len, uint32_t ms);

/* Returns false if the host did not take the data within ms. May be called from any task. */
bool port_write(const void *data, size_t len, uint32_t ms);
