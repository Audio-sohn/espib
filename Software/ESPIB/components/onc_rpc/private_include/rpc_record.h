/*
 * TCP record marking (RFC 5531, section 11).
 *
 * Assembles one record from any number of partial reads, without a socket
 * dependency and without an extra copy:
 *
 *   uint8_t *dst;
 *   size_t want = rpc_record_want(&rec, &dst);
 *   n = recv(fd, dst, want, 0);
 *   status = rpc_record_advance(&rec, n);
 *
 * It never asks for bytes beyond the current record, so following records
 * stay in the socket until rpc_record_reset().
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RPC_RECORD_HDR_LEN 4

typedef enum {
    RPC_RECORD_MORE,    /* call rpc_record_want() again */
    RPC_RECORD_READY,   /* buf[0..len) holds a complete record */
    RPC_RECORD_ERROR,   /* limit exceeded, the stream is unusable: close it */
} rpc_record_status_t;

typedef struct {
    uint8_t            *buf;
    size_t              cap;
    size_t              len;
    /* internal */
    uint8_t             hdr[RPC_RECORD_HDR_LEN];
    size_t              hdr_len;
    size_t              frag_left;
    bool                last;
    unsigned            fragments;
    rpc_record_status_t status;
} rpc_record_t;

void                rpc_record_init(rpc_record_t *rec, uint8_t *buf, size_t cap);
void                rpc_record_reset(rpc_record_t *rec);

/* Where to store the next bytes and how many at most; 0 unless the status is MORE. */
size_t              rpc_record_want(rpc_record_t *rec, uint8_t **dst);
rpc_record_status_t rpc_record_advance(rpc_record_t *rec, size_t n);

/* True if a record was started but is not complete (for timeouts and EOF). */
bool                rpc_record_partial(const rpc_record_t *rec);

/* Header for a record sent as one final fragment. len must be below 2^31. */
void                rpc_record_put_header(uint8_t hdr[RPC_RECORD_HDR_LEN], size_t len);
