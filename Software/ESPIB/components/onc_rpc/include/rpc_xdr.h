/*
 * XDR reader and writer (RFC 4506) on caller supplied buffers.
 *
 * Errors are sticky: after the first failure every further call does nothing
 * and reads return 0 / NULL. Decode a whole structure first, then check
 * r->error once before using the values.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *buf;
    size_t         len;
    size_t         pos;
    bool           error;
} xdr_reader_t;

typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   pos;     /* bytes written so far */
    bool     error;
} xdr_writer_t;

void           xdr_reader_init(xdr_reader_t *r, const void *buf, size_t len);
uint32_t       xdr_read_u32(xdr_reader_t *r);      /* also for enums */
int32_t        xdr_read_i32(xdr_reader_t *r);
bool           xdr_read_bool(xdr_reader_t *r);     /* any non-zero value is true */

/*
 * Opaque data and strings are returned as a view into the buffer, without a
 * terminating null byte. Longer than max is an error. For empty data the
 * pointer is valid but must not be dereferenced.
 */
const uint8_t *xdr_read_opaque_fixed(xdr_reader_t *r, size_t len);
const uint8_t *xdr_read_opaque(xdr_reader_t *r, size_t max, size_t *len);

void           xdr_writer_init(xdr_writer_t *w, void *buf, size_t cap);
void           xdr_write_u32(xdr_writer_t *w, uint32_t v);
void           xdr_write_i32(xdr_writer_t *w, int32_t v);
void           xdr_write_bool(xdr_writer_t *w, bool v);
void           xdr_write_opaque_fixed(xdr_writer_t *w, const void *data, size_t len);
void           xdr_write_opaque(xdr_writer_t *w, const void *data, size_t len);
