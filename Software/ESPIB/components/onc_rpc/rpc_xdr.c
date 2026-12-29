#include <string.h>
#include "rpc_xdr.h"

static size_t padding(size_t len)
{
    return (4 - len % 4) % 4;
}

/* Claims len bytes plus padding, returns NULL if they do not fit. */
static const uint8_t *take(xdr_reader_t *r, size_t len)
{
    size_t left = r->len - r->pos;

    /* two comparisons, len + padding could overflow */
    if (r->error || len > left || padding(len) > left - len) {
        r->error = true;
        return NULL;
    }
    const uint8_t *p = r->buf + r->pos;
    r->pos += len + padding(len);
    return p;
}

static uint8_t *claim(xdr_writer_t *w, size_t len)
{
    size_t left = w->cap - w->pos;

    if (w->error || len > left || padding(len) > left - len) {
        w->error = true;
        return NULL;
    }
    uint8_t *p = w->buf + w->pos;
    w->pos += len + padding(len);
    return p;
}

void xdr_reader_init(xdr_reader_t *r, const void *buf, size_t len)
{
    *r = (xdr_reader_t){ .buf = buf, .len = len };
}

uint32_t xdr_read_u32(xdr_reader_t *r)
{
    const uint8_t *p = take(r, 4);
    if (!p) {
        return 0;
    }
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

int32_t xdr_read_i32(xdr_reader_t *r)
{
    return (int32_t)xdr_read_u32(r);
}

bool xdr_read_bool(xdr_reader_t *r)
{
    return xdr_read_u32(r) != 0;
}

const uint8_t *xdr_read_opaque_fixed(xdr_reader_t *r, size_t len)
{
    return take(r, len);
}

const uint8_t *xdr_read_opaque(xdr_reader_t *r, size_t max, size_t *len)
{
    size_t n = xdr_read_u32(r);

    if (n > max) {
        r->error = true;
    }
    const uint8_t *p = take(r, n);
    *len = p ? n : 0;
    return p;
}

void xdr_writer_init(xdr_writer_t *w, void *buf, size_t cap)
{
    *w = (xdr_writer_t){ .buf = buf, .cap = cap };
}

void xdr_write_u32(xdr_writer_t *w, uint32_t v)
{
    uint8_t *p = claim(w, 4);
    if (p) {
        p[0] = (uint8_t)(v >> 24);
        p[1] = (uint8_t)(v >> 16);
        p[2] = (uint8_t)(v >> 8);
        p[3] = (uint8_t)v;
    }
}

void xdr_write_i32(xdr_writer_t *w, int32_t v)
{
    xdr_write_u32(w, (uint32_t)v);
}

void xdr_write_bool(xdr_writer_t *w, bool v)
{
    xdr_write_u32(w, v ? 1 : 0);
}

void xdr_write_opaque_fixed(xdr_writer_t *w, const void *data, size_t len)
{
    uint8_t *p = claim(w, len);
    if (p && len > 0) {
        memcpy(p, data, len);
        memset(p + len, 0, padding(len));
    }
}

void xdr_write_opaque(xdr_writer_t *w, const void *data, size_t len)
{
#if SIZE_MAX > UINT32_MAX
    if (len > UINT32_MAX) {
        w->error = true;
        return;
    }
#endif
    xdr_write_u32(w, (uint32_t)len);
    xdr_write_opaque_fixed(w, data, len);
}
