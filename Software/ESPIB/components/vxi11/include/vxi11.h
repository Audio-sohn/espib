/*
 * VXI-11 server for the GPIB interface "gpib0" (VXI-11.2).
 */
#pragma once

#include "rpc_dispatch.h"

#define VXI11_CORE_PROG  395183
#define VXI11_CORE_VERS  1
#define VXI11_ABORT_PROG 395184
#define VXI11_ABORT_VERS 1

/* Core channel. The handlers block, so every connection needs its own task. */
extern const rpc_service_t vxi11_core_service;

/* Abort channel. The handler returns immediately, so it can run in the net task. */
extern const rpc_service_t vxi11_abort_service;

/*
 * Call once before the server starts, after gpib_init(). Clients get
 * abort_port, the TCP port of the abort channel, when they create a link.
 */
void vxi11_init(uint16_t abort_port);

/* on_close callback for connections of the core channel */
void vxi11_core_closed(void *conn);
