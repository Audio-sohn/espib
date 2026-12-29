/*
 * ONC RPC v2 call and reply headers (RFC 5531, sections 8 and 9).
 */
#pragma once

#include "rpc_xdr.h"

typedef enum {
    RPC_SUCCESS       = 0,
    RPC_PROG_UNAVAIL  = 1,
    RPC_PROG_MISMATCH = 2,
    RPC_PROC_UNAVAIL  = 3,
    RPC_GARBAGE_ARGS  = 4,
    RPC_SYSTEM_ERR    = 5,
} rpc_accept_stat_t;

typedef enum {
    RPC_AUTH_BADCRED      = 1,
    RPC_AUTH_REJECTEDCRED = 2,
    RPC_AUTH_BADVERF      = 3,
    RPC_AUTH_REJECTEDVERF = 4,
} rpc_auth_stat_t;

typedef struct {
    uint32_t xid;
    uint32_t prog;
    uint32_t vers;
    uint32_t proc;
} rpc_call_t;

typedef enum {
    RPC_CALL_OK,            /* reader now points to the arguments */
    RPC_CALL_BAD,           /* not a call or truncated: no reply possible */
    RPC_CALL_RPC_MISMATCH,  /* xid is valid, answer with rpc_reply_rpc_mismatch() */
    RPC_CALL_AUTH_ERROR,    /* xid is valid, answer with rpc_reply_auth_error() */
} rpc_call_result_t;

/* Only AUTH_NONE is accepted. *auth is set for RPC_CALL_AUTH_ERROR. */
rpc_call_result_t rpc_call_decode(xdr_reader_t *r, rpc_call_t *call, rpc_auth_stat_t *auth);

/* Accepted reply; with RPC_SUCCESS the results follow. Not for RPC_PROG_MISMATCH. */
void rpc_reply_accepted(xdr_writer_t *w, uint32_t xid, rpc_accept_stat_t stat);
void rpc_reply_prog_mismatch(xdr_writer_t *w, uint32_t xid, uint32_t low, uint32_t high);
void rpc_reply_rpc_mismatch(xdr_writer_t *w, uint32_t xid);
void rpc_reply_auth_error(xdr_writer_t *w, uint32_t xid, rpc_auth_stat_t stat);
