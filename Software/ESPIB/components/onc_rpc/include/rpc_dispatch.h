/*
 * Maps RPC calls to handlers. Works on complete messages, independent of the
 * transport (TCP record or UDP datagram).
 */
#pragma once

#include "rpc_message.h"

/*
 * Handles one procedure. ctx is passed through from rpc_dispatch().
 *
 * Decode all arguments and check args->error before causing any side effect;
 * return RPC_GARBAGE_ARGS if it is set. Service level errors (e.g. a VXI-11
 * error code) are part of the results and still return RPC_SUCCESS.
 * On any other return value the results written so far are discarded.
 */
typedef rpc_accept_stat_t (*rpc_handler_t)(void *ctx, xdr_reader_t *args, xdr_writer_t *results);

typedef struct {
    uint32_t      proc;
    rpc_handler_t handler;
} rpc_proc_t;

typedef struct {
    uint32_t          prog;
    uint32_t          vers;
    const rpc_proc_t *procs;    /* procedure 0 (NULL) is built in */
    size_t            n_procs;
} rpc_service_t;

/*
 * Process one call message and write the reply.
 * Returns the reply length, 0 if there is nothing to send: the message was
 * no valid call or the reply buffer is too small for a reply header.
 */
size_t rpc_dispatch(const rpc_service_t *services, size_t n_services, void *ctx,
                    const void *msg, size_t msg_len, void *reply, size_t reply_cap);
