#include "rpc_dispatch.h"

/* Looks up the service. If only the version is wrong, low/high get the supported range. */
static const rpc_service_t *find_service(const rpc_service_t *services, size_t n,
                                         const rpc_call_t *call, rpc_accept_stat_t *stat,
                                         uint32_t *low, uint32_t *high)
{
    *stat = RPC_PROG_UNAVAIL;
    for (size_t i = 0; i < n; i++) {
        const rpc_service_t *s = &services[i];
        if (s->prog != call->prog) {
            continue;
        }
        if (s->vers == call->vers) {
            *stat = RPC_SUCCESS;
            return s;
        }
        if (*stat == RPC_PROG_UNAVAIL) {
            *low = *high = s->vers;
            *stat = RPC_PROG_MISMATCH;
        } else if (s->vers < *low) {
            *low = s->vers;
        } else if (s->vers > *high) {
            *high = s->vers;
        }
    }
    return NULL;
}

static rpc_handler_t find_handler(const rpc_service_t *s, uint32_t proc)
{
    for (size_t i = 0; i < s->n_procs; i++) {
        if (s->procs[i].proc == proc) {
            return s->procs[i].handler;
        }
    }
    return NULL;
}

static void run(const rpc_service_t *s, const rpc_call_t *call, void *ctx,
                xdr_reader_t *args, xdr_writer_t *w)
{
    if (call->proc == 0) {
        rpc_reply_accepted(w, call->xid, RPC_SUCCESS);
        return;
    }
    rpc_handler_t handler = find_handler(s, call->proc);
    if (!handler) {
        rpc_reply_accepted(w, call->xid, RPC_PROC_UNAVAIL);
        return;
    }

    /* A reply header must fit before the handler may cause side effects */
    rpc_reply_accepted(w, call->xid, RPC_SUCCESS);
    if (w->error) {
        return;
    }
    rpc_accept_stat_t stat = handler(ctx, args, w);
    if (stat == RPC_SUCCESS && w->error) {
        stat = RPC_SYSTEM_ERR;          /* results did not fit */
    }
    if (stat != RPC_SUCCESS) {
        xdr_writer_init(w, w->buf, w->cap);
        rpc_reply_accepted(w, call->xid, stat);
    }
}

size_t rpc_dispatch(const rpc_service_t *services, size_t n_services, void *ctx,
                    const void *msg, size_t msg_len, void *reply, size_t reply_cap)
{
    xdr_reader_t r;
    xdr_writer_t w;
    rpc_call_t call;
    rpc_auth_stat_t auth;

    xdr_reader_init(&r, msg, msg_len);
    xdr_writer_init(&w, reply, reply_cap);

    switch (rpc_call_decode(&r, &call, &auth)) {
    case RPC_CALL_BAD:
        return 0;
    case RPC_CALL_RPC_MISMATCH:
        rpc_reply_rpc_mismatch(&w, call.xid);
        break;
    case RPC_CALL_AUTH_ERROR:
        rpc_reply_auth_error(&w, call.xid, auth);
        break;
    case RPC_CALL_OK: {
        rpc_accept_stat_t stat;
        uint32_t low = 0, high = 0;
        const rpc_service_t *s = find_service(services, n_services, &call, &stat, &low, &high);
        if (s) {
            run(s, &call, ctx, &r, &w);
        } else if (stat == RPC_PROG_MISMATCH) {
            rpc_reply_prog_mismatch(&w, call.xid, low, high);
        } else {
            rpc_reply_accepted(&w, call.xid, stat);
        }
        break;
    }
    }
    return w.error ? 0 : w.pos;
}
