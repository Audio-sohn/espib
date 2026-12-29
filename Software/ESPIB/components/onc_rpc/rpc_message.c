#include "onc_rpc.h"
#include "rpc_message.h"

enum { MSG_CALL = 0, MSG_REPLY = 1 };
enum { REPLY_ACCEPTED = 0, REPLY_DENIED = 1 };
enum { REJECT_RPC_MISMATCH = 0, REJECT_AUTH_ERROR = 1 };
enum { AUTH_NONE = 0 };

typedef enum { AUTH_OK, AUTH_TRUNCATED, AUTH_TOO_LONG, AUTH_UNSUPPORTED } auth_result_t;

static auth_result_t read_auth(xdr_reader_t *r)
{
    uint32_t flavor = xdr_read_u32(r);
    uint32_t len    = xdr_read_u32(r);

    if (r->error) {
        return AUTH_TRUNCATED;
    }
    if (len > ONC_RPC_MAX_AUTH_LEN) {
        return AUTH_TOO_LONG;
    }
    if (!xdr_read_opaque_fixed(r, len)) {
        return AUTH_TRUNCATED;
    }
    return flavor == AUTH_NONE ? AUTH_OK : AUTH_UNSUPPORTED;
}

rpc_call_result_t rpc_call_decode(xdr_reader_t *r, rpc_call_t *call, rpc_auth_stat_t *auth)
{
    call->xid = xdr_read_u32(r);
    uint32_t type = xdr_read_u32(r);
    uint32_t rpcvers = xdr_read_u32(r);

    if (r->error || type != MSG_CALL) {
        return RPC_CALL_BAD;
    }
    if (rpcvers != ONC_RPC_VERSION) {
        return RPC_CALL_RPC_MISMATCH;   /* layout of the rest is unknown */
    }

    call->prog = xdr_read_u32(r);
    call->vers = xdr_read_u32(r);
    call->proc = xdr_read_u32(r);

    auth_result_t cred = read_auth(r);
    if (cred == AUTH_TRUNCATED) {
        return RPC_CALL_BAD;
    }
    if (cred != AUTH_OK) {
        *auth = cred == AUTH_TOO_LONG ? RPC_AUTH_BADCRED : RPC_AUTH_REJECTEDCRED;
        return RPC_CALL_AUTH_ERROR;
    }

    auth_result_t verf = read_auth(r);
    if (verf == AUTH_TRUNCATED) {
        return RPC_CALL_BAD;
    }
    if (verf != AUTH_OK) {
        *auth = verf == AUTH_TOO_LONG ? RPC_AUTH_BADVERF : RPC_AUTH_REJECTEDVERF;
        return RPC_CALL_AUTH_ERROR;
    }
    return RPC_CALL_OK;
}

void rpc_reply_accepted(xdr_writer_t *w, uint32_t xid, rpc_accept_stat_t stat)
{
    xdr_write_u32(w, xid);
    xdr_write_u32(w, MSG_REPLY);
    xdr_write_u32(w, REPLY_ACCEPTED);
    xdr_write_u32(w, AUTH_NONE);        /* verifier */
    xdr_write_opaque(w, NULL, 0);
    xdr_write_u32(w, stat);
}

void rpc_reply_prog_mismatch(xdr_writer_t *w, uint32_t xid, uint32_t low, uint32_t high)
{
    rpc_reply_accepted(w, xid, RPC_PROG_MISMATCH);
    xdr_write_u32(w, low);
    xdr_write_u32(w, high);
}

void rpc_reply_rpc_mismatch(xdr_writer_t *w, uint32_t xid)
{
    xdr_write_u32(w, xid);
    xdr_write_u32(w, MSG_REPLY);
    xdr_write_u32(w, REPLY_DENIED);
    xdr_write_u32(w, REJECT_RPC_MISMATCH);
    xdr_write_u32(w, ONC_RPC_VERSION);  /* lowest supported */
    xdr_write_u32(w, ONC_RPC_VERSION);  /* highest supported */
}

void rpc_reply_auth_error(xdr_writer_t *w, uint32_t xid, rpc_auth_stat_t stat)
{
    xdr_write_u32(w, xid);
    xdr_write_u32(w, MSG_REPLY);
    xdr_write_u32(w, REPLY_DENIED);
    xdr_write_u32(w, REJECT_AUTH_ERROR);
    xdr_write_u32(w, stat);
}
