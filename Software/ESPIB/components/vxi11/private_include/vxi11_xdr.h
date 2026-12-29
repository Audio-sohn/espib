/*
 * VXI-11 data types (VXI-11 revision 1.0, sections B.5, B.6 and C.1).
 *
 * The decode functions return false if the arguments are truncated or
 * malformed. Pointers refer to the received message.
 */
#pragma once

#include "rpc_xdr.h"

typedef enum {
    VXI11_OK                   = 0,
    VXI11_ERR_SYNTAX           = 1,
    VXI11_ERR_NOT_ACCESSIBLE   = 3,
    VXI11_ERR_INVALID_LINK     = 4,
    VXI11_ERR_PARAMETER        = 5,
    VXI11_ERR_NO_CHANNEL       = 6,
    VXI11_ERR_NOT_SUPPORTED    = 8,
    VXI11_ERR_OUT_OF_RESOURCES = 9,
    VXI11_ERR_LOCKED           = 11,
    VXI11_ERR_NO_LOCK          = 12,
    VXI11_ERR_IO_TIMEOUT       = 15,
    VXI11_ERR_IO               = 17,
    VXI11_ERR_INVALID_ADDRESS  = 21,
    VXI11_ERR_ABORT            = 23,
    VXI11_ERR_CHANNEL_EXISTS   = 29,
} vxi11_error_t;

/* Device_Flags */
#define VXI11_FLAG_WAITLOCK    0x01
#define VXI11_FLAG_END         0x08
#define VXI11_FLAG_TERMCHRSET  0x80

/* Reasons for the end of device_read */
#define VXI11_REASON_REQCNT    0x01
#define VXI11_REASON_CHR       0x02
#define VXI11_REASON_END       0x04

#define VXI11_MAX_SRQ_HANDLE   40

/* Common to all calls that may wait. Timeouts in ms. */
typedef struct {
    int32_t  lid;
    uint32_t flags;
    uint32_t io_timeout;
    uint32_t lock_timeout;
} vxi11_generic_t;

typedef struct {
    int32_t     client_id;
    bool        lock_device;
    uint32_t    lock_timeout;
    const char *device;         /* not null terminated */
    size_t      device_len;
} vxi11_create_link_t;

typedef struct {
    vxi11_generic_t gen;
    const uint8_t  *data;
    size_t          len;
} vxi11_write_t;

typedef struct {
    vxi11_generic_t gen;
    uint32_t        request_size;
    uint8_t         term_char;  /* valid with VXI11_FLAG_TERMCHRSET */
} vxi11_read_t;

typedef struct {
    vxi11_generic_t gen;
    int32_t         cmd;
    bool            network_order;
    int32_t         datasize;
    const uint8_t  *data;
    size_t          len;
} vxi11_docmd_t;

typedef struct {
    int32_t        lid;
    bool           enable;
    const uint8_t *handle;
    size_t         handle_len;
} vxi11_enable_srq_t;

typedef struct {
    uint32_t host_addr;         /* host byte order */
    uint16_t host_port;
    uint32_t prog;
    uint32_t vers;
    uint32_t family;            /* 0 = TCP, 1 = UDP */
} vxi11_remote_func_t;

bool vxi11_decode_link(xdr_reader_t *r, int32_t *lid);
bool vxi11_decode_generic(xdr_reader_t *r, vxi11_generic_t *p);
bool vxi11_decode_lock(xdr_reader_t *r, vxi11_generic_t *p);    /* io_timeout = 0 */
bool vxi11_decode_create_link(xdr_reader_t *r, vxi11_create_link_t *p);
bool vxi11_decode_write(xdr_reader_t *r, vxi11_write_t *p);
bool vxi11_decode_read(xdr_reader_t *r, vxi11_read_t *p);
bool vxi11_decode_docmd(xdr_reader_t *r, vxi11_docmd_t *p);
bool vxi11_decode_enable_srq(xdr_reader_t *r, vxi11_enable_srq_t *p);
bool vxi11_decode_remote_func(xdr_reader_t *r, vxi11_remote_func_t *p);

void vxi11_encode_error(xdr_writer_t *w, vxi11_error_t error);
void vxi11_encode_create_link(xdr_writer_t *w, vxi11_error_t error, int32_t lid,
                              uint16_t abort_port, uint32_t max_recv_size);
void vxi11_encode_write(xdr_writer_t *w, vxi11_error_t error, uint32_t size);
void vxi11_encode_readstb(xdr_writer_t *w, vxi11_error_t error, uint8_t stb);
void vxi11_encode_docmd(xdr_writer_t *w, vxi11_error_t error, const void *data, size_t len);

/*
 * device_read places the data directly into the reply: get the destination
 * with vxi11_read_buffer(), store up to cap bytes there, then encode.
 */
uint8_t *vxi11_read_buffer(const xdr_writer_t *w, size_t *cap);
void     vxi11_encode_read(xdr_writer_t *w, vxi11_error_t error, uint32_t reason, size_t len);
