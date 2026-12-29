/*
 * USB terminal: controls the bus with the commands of the Prologix GPIB-USB
 * controllers, by hand or from programs. A client like those on the network.
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

/* Call once after gpib_init(). Takes over the port and the log output. */
esp_err_t terminal_start(void);

/* Additional command of the application. All strings stay in place. */
typedef struct {
    const char *name;
    /* args is what follows the first space. Returns false if it is wrong. */
    bool      (*run)(char *args);
    const char *secret;     /* first argument whose value is not echoed, or NULL */
    const char *help;
} terminal_command_t;

void terminal_add_command(const terminal_command_t *command);

/* Prints one line. Only for commands, while they are running. */
void terminal_reply(const char *format, ...) __attribute__((format(printf, 1, 2)));
