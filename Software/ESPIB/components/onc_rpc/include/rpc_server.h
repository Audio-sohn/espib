/*
 * RPC server over TCP and UDP.
 *
 * One net task accepts all connections. Depending on the endpoint a
 * connection is served by its own worker task, so handlers may block, or
 * directly in the net task, where handlers must return immediately and
 * messages are limited to 1 KB (call) and 252 bytes (reply).
 *
 * Start it once after the network interface has been created; it runs until
 * reset and survives link loss and address changes.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "rpc_dispatch.h"

typedef enum {
    RPC_TCP_WORKER,     /* own task per connection, handlers may block */
    RPC_TCP_SHORT,      /* served in the net task */
    RPC_UDP_SHORT,      /* served in the net task; handlers get ctx = NULL */
} rpc_transport_t;

typedef struct {
    rpc_transport_t      transport;
    uint16_t             port;
    uint16_t             idle_timeout_s;    /* close unused connections, 0 = never */
    const rpc_service_t *services;
    size_t               n_services;
    /*
     * Optional, called once per connection before its resources are reused.
     * conn is the ctx pointer the handlers got. It identifies the connection
     * and must not be dereferenced.
     */
    void               (*on_close)(void *conn);
} rpc_endpoint_t;

/*
 * Returns ESP_OK after all endpoints are listening. The endpoint and service
 * tables must stay valid.
 */
esp_err_t rpc_server_start(const rpc_endpoint_t *endpoints, size_t n);

/*
 * True if the client has closed the connection or it is broken. For TCP
 * handlers that wait for a long time; conn is their ctx pointer.
 */
bool rpc_conn_lost(const void *conn);
