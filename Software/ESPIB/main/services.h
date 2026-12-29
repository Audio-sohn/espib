#pragma once

#include "esp_err.h"

/* Starts GPIB, VXI-11 and the port mapper. The network must be initialized. */
esp_err_t services_start(void);
