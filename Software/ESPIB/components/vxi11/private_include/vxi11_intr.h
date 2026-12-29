/*
 * Interrupt channels: tell the clients that a device requests service.
 *
 * Here the bridge is the RPC client. Every core connection can have one
 * channel, shared by all its links. Messages are not acknowledged, so a client
 * that does not read them loses its channel instead of delaying others.
 */
#pragma once

#include "vxi11_xdr.h"

/* Call once after vxi11_link_init(). */
void vxi11_intr_init(void);

/* Connects to the client, blocks for up to 3 s. */
vxi11_error_t vxi11_intr_create(const void *conn, const vxi11_remote_func_t *client);
vxi11_error_t vxi11_intr_destroy(const void *conn);

vxi11_error_t vxi11_intr_enable_srq(const void *conn, const vxi11_enable_srq_t *p);
