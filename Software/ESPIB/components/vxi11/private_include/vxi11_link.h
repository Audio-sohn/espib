/*
 * VXI-11 links. Their locks are those of gpib_lock.h.
 *
 * A link belongs to the connection that created it, conn is the ctx pointer
 * of the RPC handlers. Its calls are executed one after another by the worker
 * of this connection; only vxi11_link_abort() may come from another task.
 *
 * Every call that may wait is one operation:
 *
 *   vxi11_op_begin()      validate the link
 *   vxi11_op_wait_lock()  wait until no other link holds a conflicting lock
 *   ...                   I/O, stop early if vxi11_op_aborted()
 *   vxi11_op_end()
 */
#pragma once

#include "gpib_lock.h"
#include "vxi11_xdr.h"

typedef struct vxi11_link {
    gpib_lock_t lock;       /* with the address, GPIB_NO_ADDR = interface link */
    /* internal, protected by the table mutex */
    bool        abort;
    int32_t     id;         /* 0 = free */
    uint32_t    generation;
    const void *conn;
    void       *task;       /* executes an operation on this link */
    bool        srq_enabled;
    bool        srq_pending;    /* message not sent yet */
    uint8_t     srq_handle_len;
    uint8_t     srq_handle[VXI11_MAX_SRQ_HANDLE];
} vxi11_link_t;

/* Call once before the server starts. */
void vxi11_link_init(void);

/* device: gpib0[,<primary address>[,<secondary address>]] */
vxi11_error_t vxi11_link_create(const void *conn, const char *device, size_t len, int32_t *lid);
vxi11_error_t vxi11_link_destroy(const void *conn, int32_t lid);
void          vxi11_link_destroy_all(const void *conn);

/*
 * Aborts the operation in progress on a link, if there is one. Accepts the
 * links of all connections, because aborts have their own channel.
 */
vxi11_error_t vxi11_link_abort(int32_t lid);

/* On success, *link is valid until vxi11_op_end(). */
vxi11_error_t vxi11_op_begin(void *conn, int32_t lid, vxi11_link_t **link);
void          vxi11_op_end(vxi11_link_t *link);
bool          vxi11_op_aborted(const vxi11_link_t *link);

/*
 * Without wait, or with timeout 0, a foreign lock is reported immediately.
 * Waiting ends early on abort or if the client disconnects.
 */
vxi11_error_t vxi11_op_wait_lock(vxi11_link_t *link, bool wait, uint32_t timeout_ms);
vxi11_error_t vxi11_op_lock(vxi11_link_t *link, bool wait, uint32_t timeout_ms);

vxi11_error_t vxi11_link_unlock(const void *conn, int32_t lid);

/*
 * Service requests: messages become pending for all enabled links when SRQ is
 * asserted, and for a link that is newly enabled while SRQ is asserted.
 */
vxi11_error_t vxi11_link_enable_srq(const void *conn, const vxi11_enable_srq_t *p, bool srq);
void          vxi11_link_srq(void);

/* Takes the next pending message, false if there is none. */
bool vxi11_link_take_srq(const void **conn, uint8_t handle[VXI11_MAX_SRQ_HANDLE], size_t *len);
