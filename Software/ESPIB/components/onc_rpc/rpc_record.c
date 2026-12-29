#include "onc_rpc.h"
#include "rpc_record.h"

#define LAST_FRAGMENT 0x80000000u

void rpc_record_init(rpc_record_t *rec, uint8_t *buf, size_t cap)
{
    *rec = (rpc_record_t){ .buf = buf, .cap = cap, .status = RPC_RECORD_MORE };
}

void rpc_record_reset(rpc_record_t *rec)
{
    rpc_record_init(rec, rec->buf, rec->cap);
}

size_t rpc_record_want(rpc_record_t *rec, uint8_t **dst)
{
    if (rec->status != RPC_RECORD_MORE) {
        *dst = NULL;
        return 0;
    }
    if (rec->hdr_len < RPC_RECORD_HDR_LEN) {
        *dst = rec->hdr + rec->hdr_len;
        return RPC_RECORD_HDR_LEN - rec->hdr_len;
    }
    *dst = rec->buf + rec->len;
    return rec->frag_left;
}

/* All limits are checked here, before any payload byte is stored. */
static rpc_record_status_t parse_header(rpc_record_t *rec)
{
    uint32_t h = (uint32_t)rec->hdr[0] << 24 | (uint32_t)rec->hdr[1] << 16 |
                 (uint32_t)rec->hdr[2] << 8  | rec->hdr[3];

    rec->last = (h & LAST_FRAGMENT) != 0;
    rec->frag_left = h & ~LAST_FRAGMENT;
    if (++rec->fragments > CONFIG_ONC_RPC_MAX_FRAGMENTS ||
        rec->frag_left > rec->cap - rec->len) {
        return RPC_RECORD_ERROR;
    }
    return RPC_RECORD_MORE;
}

rpc_record_status_t rpc_record_advance(rpc_record_t *rec, size_t n)
{
    uint8_t *dst;

    if (rec->status != RPC_RECORD_MORE) {
        return rec->status;
    }
    if (n > rpc_record_want(rec, &dst)) {
        return rec->status = RPC_RECORD_ERROR;
    }

    if (rec->hdr_len < RPC_RECORD_HDR_LEN) {
        rec->hdr_len += n;
        if (rec->hdr_len < RPC_RECORD_HDR_LEN) {
            return RPC_RECORD_MORE;
        }
        rec->status = parse_header(rec);
        if (rec->status != RPC_RECORD_MORE) {
            return rec->status;
        }
    } else {
        rec->len += n;
        rec->frag_left -= n;
    }

    if (rec->frag_left == 0) {          /* fragment complete, possibly empty */
        if (rec->last) {
            rec->status = RPC_RECORD_READY;
        } else {
            rec->hdr_len = 0;
        }
    }
    return rec->status;
}

bool rpc_record_partial(const rpc_record_t *rec)
{
    return rec->status == RPC_RECORD_MORE && (rec->hdr_len > 0 || rec->fragments > 0);
}

void rpc_record_put_header(uint8_t hdr[RPC_RECORD_HDR_LEN], size_t len)
{
    uint32_t h = LAST_FRAGMENT | (uint32_t)len;

    hdr[0] = (uint8_t)(h >> 24);
    hdr[1] = (uint8_t)(h >> 16);
    hdr[2] = (uint8_t)(h >> 8);
    hdr[3] = (uint8_t)h;
}
