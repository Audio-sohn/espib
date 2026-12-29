#include <string.h>
#include "vxi11_xdr.h"

#define READ_RESP_HDR 12    /* error, reason, data length */

bool vxi11_decode_link(xdr_reader_t *r, int32_t *lid)
{
    *lid = xdr_read_i32(r);
    return !r->error;
}

/* Attention: the order of the timeouts differs between the structures */

bool vxi11_decode_generic(xdr_reader_t *r, vxi11_generic_t *p)
{
    p->lid = xdr_read_i32(r);
    p->flags = xdr_read_u32(r);
    p->lock_timeout = xdr_read_u32(r);
    p->io_timeout = xdr_read_u32(r);
    return !r->error;
}

bool vxi11_decode_lock(xdr_reader_t *r, vxi11_generic_t *p)
{
    p->lid = xdr_read_i32(r);
    p->flags = xdr_read_u32(r);
    p->lock_timeout = xdr_read_u32(r);
    p->io_timeout = 0;
    return !r->error;
}

bool vxi11_decode_create_link(xdr_reader_t *r, vxi11_create_link_t *p)
{
    p->client_id = xdr_read_i32(r);
    p->lock_device = xdr_read_bool(r);
    p->lock_timeout = xdr_read_u32(r);
    p->device = (const char *)xdr_read_opaque(r, SIZE_MAX, &p->device_len);
    return !r->error;
}

bool vxi11_decode_write(xdr_reader_t *r, vxi11_write_t *p)
{
    p->gen.lid = xdr_read_i32(r);
    p->gen.io_timeout = xdr_read_u32(r);
    p->gen.lock_timeout = xdr_read_u32(r);
    p->gen.flags = xdr_read_u32(r);
    p->data = xdr_read_opaque(r, SIZE_MAX, &p->len);
    return !r->error;
}

bool vxi11_decode_read(xdr_reader_t *r, vxi11_read_t *p)
{
    p->gen.lid = xdr_read_i32(r);
    p->request_size = xdr_read_u32(r);
    p->gen.io_timeout = xdr_read_u32(r);
    p->gen.lock_timeout = xdr_read_u32(r);
    p->gen.flags = xdr_read_u32(r);
    p->term_char = (uint8_t)xdr_read_u32(r);    /* may be sign extended */
    return !r->error;
}

bool vxi11_decode_docmd(xdr_reader_t *r, vxi11_docmd_t *p)
{
    p->gen.lid = xdr_read_i32(r);
    p->gen.flags = xdr_read_u32(r);
    p->gen.io_timeout = xdr_read_u32(r);
    p->gen.lock_timeout = xdr_read_u32(r);
    p->cmd = xdr_read_i32(r);
    p->network_order = xdr_read_bool(r);
    p->datasize = xdr_read_i32(r);
    p->data = xdr_read_opaque(r, SIZE_MAX, &p->len);
    return !r->error;
}

bool vxi11_decode_enable_srq(xdr_reader_t *r, vxi11_enable_srq_t *p)
{
    p->lid = xdr_read_i32(r);
    p->enable = xdr_read_bool(r);
    p->handle = xdr_read_opaque(r, VXI11_MAX_SRQ_HANDLE, &p->handle_len);
    return !r->error;
}

bool vxi11_decode_remote_func(xdr_reader_t *r, vxi11_remote_func_t *p)
{
    p->host_addr = xdr_read_u32(r);
    uint32_t port = xdr_read_u32(r);
    p->host_port = (uint16_t)port;
    p->prog = xdr_read_u32(r);
    p->vers = xdr_read_u32(r);
    p->family = xdr_read_u32(r);
    return !r->error && port <= UINT16_MAX;
}

void vxi11_encode_error(xdr_writer_t *w, vxi11_error_t error)
{
    xdr_write_i32(w, error);
}

void vxi11_encode_create_link(xdr_writer_t *w, vxi11_error_t error, int32_t lid,
                              uint16_t abort_port, uint32_t max_recv_size)
{
    xdr_write_i32(w, error);
    xdr_write_i32(w, lid);
    xdr_write_u32(w, abort_port);
    xdr_write_u32(w, max_recv_size);
}

void vxi11_encode_write(xdr_writer_t *w, vxi11_error_t error, uint32_t size)
{
    xdr_write_i32(w, error);
    xdr_write_u32(w, size);
}

void vxi11_encode_readstb(xdr_writer_t *w, vxi11_error_t error, uint8_t stb)
{
    xdr_write_i32(w, error);
    xdr_write_u32(w, stb);
}

void vxi11_encode_docmd(xdr_writer_t *w, vxi11_error_t error, const void *data, size_t len)
{
    xdr_write_i32(w, error);
    xdr_write_opaque(w, data, len);
}

uint8_t *vxi11_read_buffer(const xdr_writer_t *w, size_t *cap)
{
    size_t left = w->cap - w->pos;

    *cap = 0;
    if (w->error || left < READ_RESP_HDR) {
        return NULL;
    }
    *cap = (left - READ_RESP_HDR) & ~(size_t)3;     /* leaves room for padding */
    return w->buf + w->pos + READ_RESP_HDR;
}

void vxi11_encode_read(xdr_writer_t *w, vxi11_error_t error, uint32_t reason, size_t len)
{
    static const uint8_t zero[3];
    size_t cap;

    vxi11_read_buffer(w, &cap);
    if (len > cap) {
        w->error = true;
        return;
    }
    xdr_write_i32(w, error);
    xdr_write_u32(w, reason);
    xdr_write_u32(w, (uint32_t)len);
    if (!w->error) {
        memcpy(w->buf + w->pos + len, zero, (4 - len % 4) % 4);
        w->pos += (len + 3) & ~(size_t)3;           /* the data is already there */
    }
}
