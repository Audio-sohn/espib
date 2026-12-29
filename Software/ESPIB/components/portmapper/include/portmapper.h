/*
 * Static port mapper, version 2 (RFC 1833, section 3).
 *
 * Tells clients on which port a program listens. Only NULL and GETPORT are
 * supported, programs cannot register themselves.
 */
#pragma once

#include "rpc_dispatch.h"

#define PORTMAPPER_PORT       111
#define PORTMAPPER_PROTO_TCP  6
#define PORTMAPPER_PROTO_UDP  17

typedef struct {
    uint32_t prog;
    uint32_t vers;
    uint32_t proto;     /* PORTMAPPER_PROTO_* */
    uint16_t port;
} portmapper_entry_t;

/* Serve it over TCP and UDP. The handlers never block. */
extern const rpc_service_t portmapper_service;

/*
 * Call before starting the server. The table must stay valid. List only
 * programs that are served by the same rpc_server_start() call: it opens all
 * ports before it answers the first request.
 */
void portmapper_init(const portmapper_entry_t *entries, size_t n);
