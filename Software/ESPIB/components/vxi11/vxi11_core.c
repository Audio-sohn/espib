#include "esp_timer.h"
#include "gpib.h"
#include "rpc_server.h"
#include "sdkconfig.h"
#include "vxi11.h"
#include "vxi11_intr.h"
#include "vxi11_link.h"

#define MAX_RECV_SIZE      2048     /* data per device_write */
#define MIN_IO_TIMEOUT_MS  50       /* shorter timeouts, including 0, are rounded up */
#define POLL_MS            100      /* check for a lost client during I/O */
#define MAX_GPIB_ADDR      30

/* device_docmd (VXI-11.2, table B.1) */
#define CMD_SEND_COMMAND   0x020000
#define CMD_BUS_STATUS     0x020001
#define CMD_ATN_CONTROL    0x020002
#define CMD_REN_CONTROL    0x020003
#define CMD_BUS_ADDRESS    0x02000A
#define CMD_IFC_CONTROL    0x020010
#define MAX_COMMANDS       128

/* RPC header with credentials, arguments and padding need the rest */
_Static_assert(CONFIG_ONC_RPC_RECORD_SIZE >= MAX_RECV_SIZE + 900, "ONC_RPC_RECORD_SIZE is too small");

_Static_assert(GPIB_END_COUNT == VXI11_REASON_REQCNT && GPIB_END_CHAR == VXI11_REASON_CHR &&
               GPIB_END_EOI == VXI11_REASON_END,
               "constants of gpib.h and VXI-11 differ");

static uint16_t s_abort_port;

static vxi11_error_t to_error(gpib_status_t status)
{
    switch (status) {
    case GPIB_OK:                return VXI11_OK;
    case GPIB_ERR_TIMEOUT:       return VXI11_ERR_IO_TIMEOUT;
    case GPIB_ERR_CANCELLED:     return VXI11_ERR_ABORT;
    case GPIB_ERR_NOT_SUPPORTED: return VXI11_ERR_NOT_SUPPORTED;
    default:                     return VXI11_ERR_IO;
    }
}

static bool is_supported(const vxi11_link_t *link, gpib_op_t op)
{
    switch (op) {
    case GPIB_SEND:
    case GPIB_RECEIVE:
    case GPIB_CLEAR:
    case GPIB_TRIGGER:
        return true;
    case GPIB_REMOTE:           /* VXI-11.2 RULE B.4.10, B.4.12, B.4.17 */
    case GPIB_LOCAL:
    case GPIB_SERIAL_POLL:
        return link->lock.addr.pad != GPIB_NO_ADDR;
    default:                    /* device_docmd, RULE B.5.2 */
        return link->lock.addr.pad == GPIB_NO_ADDR;
    }
}

/*
 * Common sequence of all calls that use the bus. args_err is the result of
 * checking the arguments; errors of the link take precedence.
 */
static vxi11_error_t run_job(void *conn, const vxi11_generic_t *gen, gpib_job_t *job,
                             vxi11_error_t args_err)
{
    vxi11_link_t *link;
    vxi11_error_t err = vxi11_op_begin(conn, gen->lid, &link);

    if (err != VXI11_OK) {
        return err;
    }
    if (!is_supported(link, job->op)) {
        err = VXI11_ERR_NOT_SUPPORTED;
    } else if (args_err != VXI11_OK) {
        err = args_err;
    } else {
        err = vxi11_op_wait_lock(link, gen->flags & VXI11_FLAG_WAITLOCK, gen->lock_timeout);
    }
    if (err == VXI11_OK) {
        uint32_t ms = gen->io_timeout < MIN_IO_TIMEOUT_MS ? MIN_IO_TIMEOUT_MS : gen->io_timeout;

        job->addr = link->lock.addr;
        job->deadline_us = esp_timer_get_time() + ms * 1000LL;
        gpib_submit(job);
        while (!gpib_wait(job, POLL_MS)) {
            if (vxi11_op_aborted(link) || rpc_conn_lost(conn)) {
                gpib_cancel(job);
            }
        }
        err = to_error(job->status);
    }
    vxi11_op_end(link);
    return err;
}

/* -------------------------------------------------------------- procedures */

static rpc_accept_stat_t create_link(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_create_link_t p;
    int32_t lid = 0;

    if (!vxi11_decode_create_link(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_error_t err = vxi11_link_create(conn, p.device, p.device_len, &lid);
    if (err == VXI11_OK && p.lock_device) {
        vxi11_link_t *link;

        err = vxi11_op_begin(conn, lid, &link);
        if (err == VXI11_OK) {
            err = vxi11_op_lock(link, true, p.lock_timeout);
            vxi11_op_end(link);
        }
        if (err != VXI11_OK) {
            vxi11_link_destroy(conn, lid);
            lid = 0;
        }
    }
    vxi11_encode_create_link(results, err, lid, s_abort_port, MAX_RECV_SIZE);
    return RPC_SUCCESS;
}

static rpc_accept_stat_t device_write(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_write_t p;

    if (!vxi11_decode_write(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    gpib_job_t job = {
        .op     = GPIB_SEND,
        .tx     = p.data,
        .tx_len = p.len,
        .eoi    = p.gen.flags & VXI11_FLAG_END,
    };
    vxi11_error_t err = run_job(conn, &p.gen, &job,
                                p.len > MAX_RECV_SIZE ? VXI11_ERR_PARAMETER : VXI11_OK);
    vxi11_encode_write(results, err, job.count);
    return RPC_SUCCESS;
}

static rpc_accept_stat_t device_read(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_read_t p;
    size_t cap;

    if (!vxi11_decode_read(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    uint8_t *buf = vxi11_read_buffer(results, &cap);
    bool partial = p.request_size > cap;
    gpib_job_t job = {
        .op        = GPIB_RECEIVE,
        .rx        = buf,
        .rx_cap    = partial ? cap : p.request_size,
        .term_char = p.gen.flags & VXI11_FLAG_TERMCHRSET ? p.term_char : -1,
    };
    vxi11_error_t err = run_job(conn, &p.gen, &job, VXI11_OK);
    uint32_t reason = err == VXI11_OK ? job.end : 0;
    if (partial) {
        reason &= ~VXI11_REASON_REQCNT;     /* only the buffer is full, the client reads on */
    }
    vxi11_encode_read(results, err, reason, job.count);
    return RPC_SUCCESS;
}

static rpc_accept_stat_t device_readstb(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_generic_t p;
    gpib_job_t job = { .op = GPIB_SERIAL_POLL };

    if (!vxi11_decode_generic(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_error_t err = run_job(conn, &p, &job, VXI11_OK);
    vxi11_encode_readstb(results, err, job.stb);
    return RPC_SUCCESS;
}

/* Calls without data */
static rpc_accept_stat_t run_simple(void *conn, xdr_reader_t *args, xdr_writer_t *results,
                                    gpib_op_t op)
{
    vxi11_generic_t p;
    gpib_job_t job = { .op = op };

    if (!vxi11_decode_generic(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_encode_error(results, run_job(conn, &p, &job, VXI11_OK));
    return RPC_SUCCESS;
}

static rpc_accept_stat_t device_trigger(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    return run_simple(conn, args, results, GPIB_TRIGGER);
}

static rpc_accept_stat_t device_clear(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    return run_simple(conn, args, results, GPIB_CLEAR);
}

static rpc_accept_stat_t device_remote(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    return run_simple(conn, args, results, GPIB_REMOTE);
}

static rpc_accept_stat_t device_local(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    return run_simple(conn, args, results, GPIB_LOCAL);
}

static rpc_accept_stat_t device_lock(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_generic_t p;
    vxi11_link_t *link;

    if (!vxi11_decode_lock(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_error_t err = vxi11_op_begin(conn, p.lid, &link);
    if (err == VXI11_OK) {
        err = vxi11_op_lock(link, p.flags & VXI11_FLAG_WAITLOCK, p.lock_timeout);
        vxi11_op_end(link);
    }
    vxi11_encode_error(results, err);
    return RPC_SUCCESS;
}

static rpc_accept_stat_t device_unlock(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    int32_t lid;

    if (!vxi11_decode_link(args, &lid)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_encode_error(results, vxi11_link_unlock(conn, lid));
    return RPC_SUCCESS;
}

/* Unsigned integer in the byte order of the client */
static uint32_t get_uint(const vxi11_docmd_t *p)
{
    uint32_t v = 0;

    for (size_t i = 0; i < p->len; i++) {
        v = v << 8 | p->data[p->network_order ? i : p->len - 1 - i];
    }
    return v;
}

/*
 * Pass Control is missing: the bridge cannot continue as a device or take
 * control back.
 */
static vxi11_error_t docmd_to_job(const vxi11_docmd_t *p, gpib_job_t *job)
{
    size_t size = 2;    /* data and data element, except for the first and the last one */

    job->op = GPIB_BUS_STATUS;
    switch (p->cmd) {
    case CMD_SEND_COMMAND:
        job->op = GPIB_COMMAND;
        job->tx = p->data;
        job->tx_len = p->len;
        return p->len <= MAX_COMMANDS && p->datasize == 1 ? VXI11_OK : VXI11_ERR_PARAMETER;
    case CMD_IFC_CONTROL:
        job->op = GPIB_PULSE_IFC;
        return p->len == 0 ? VXI11_OK : VXI11_ERR_PARAMETER;
    case CMD_BUS_STATUS:
        break;
    case CMD_ATN_CONTROL:
        job->op = GPIB_SET_ATN;
        break;
    case CMD_REN_CONTROL:
        job->op = GPIB_SET_REN;
        break;
    case CMD_BUS_ADDRESS:
        job->op = GPIB_SET_ADDRESS;
        size = 4;
        break;
    default:
        return VXI11_ERR_NOT_SUPPORTED;
    }
    if (p->len != size || p->datasize != (int32_t)size) {
        return VXI11_ERR_PARAMETER;
    }
    job->value = get_uint(p);
    if ((job->op == GPIB_SET_ADDRESS && job->value > MAX_GPIB_ADDR) ||
        (job->op == GPIB_BUS_STATUS &&
         (job->value < GPIB_STATUS_REN || job->value > GPIB_STATUS_ADDRESS))) {
        return VXI11_ERR_PARAMETER;
    }
    return VXI11_OK;
}

static rpc_accept_stat_t device_docmd(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_docmd_t p;
    gpib_job_t job = { 0 };

    if (!vxi11_decode_docmd(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_error_t err = docmd_to_job(&p, &job);
    err = run_job(conn, &p.gen, &job, err);
    if (err != VXI11_OK) {
        vxi11_encode_docmd(results, err, NULL, 0);
    } else if (job.op == GPIB_BUS_STATUS) {
        uint8_t low = (uint8_t)job.value;       /* all values are below 256 */
        const uint8_t out[2] = { p.network_order ? 0 : low, p.network_order ? low : 0 };

        vxi11_encode_docmd(results, err, out, sizeof(out));
    } else {
        vxi11_encode_docmd(results, err, p.data, p.len);
    }
    return RPC_SUCCESS;
}

static rpc_accept_stat_t destroy_link(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    int32_t lid;

    if (!vxi11_decode_link(args, &lid)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_encode_error(results, vxi11_link_destroy(conn, lid));
    return RPC_SUCCESS;
}

static rpc_accept_stat_t device_enable_srq(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_enable_srq_t p;

    if (!vxi11_decode_enable_srq(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_encode_error(results, vxi11_intr_enable_srq(conn, &p));
    return RPC_SUCCESS;
}

static rpc_accept_stat_t create_intr_chan(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_remote_func_t p;

    if (!vxi11_decode_remote_func(args, &p)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_encode_error(results, vxi11_intr_create(conn, &p));
    return RPC_SUCCESS;
}

static rpc_accept_stat_t destroy_intr_chan(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    vxi11_encode_error(results, vxi11_intr_destroy(conn));
    return RPC_SUCCESS;
}

/*
 * Only marks the operation as aborted; its worker cancels the job and sends
 * the reply. The worker has a lower priority than the net task, so the reply to
 * the abort is sent first (RULE B.6.107).
 */
static rpc_accept_stat_t device_abort(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    int32_t lid;

    if (!vxi11_decode_link(args, &lid)) {
        return RPC_GARBAGE_ARGS;
    }
    vxi11_encode_error(results, vxi11_link_abort(lid));
    return RPC_SUCCESS;
}

static const rpc_proc_t core_procs[] = {
    { 10, create_link },
    { 11, device_write },
    { 12, device_read },
    { 13, device_readstb },
    { 14, device_trigger },
    { 15, device_clear },
    { 16, device_remote },
    { 17, device_local },
    { 18, device_lock },
    { 19, device_unlock },
    { 20, device_enable_srq },
    { 22, device_docmd },
    { 23, destroy_link },
    { 25, create_intr_chan },
    { 26, destroy_intr_chan },
};

const rpc_service_t vxi11_core_service = {
    VXI11_CORE_PROG, VXI11_CORE_VERS, core_procs, sizeof(core_procs) / sizeof(core_procs[0]),
};

static const rpc_proc_t abort_procs[] = {
    { 1, device_abort },
};

const rpc_service_t vxi11_abort_service = {
    VXI11_ABORT_PROG, VXI11_ABORT_VERS, abort_procs, sizeof(abort_procs) / sizeof(abort_procs[0]),
};

void vxi11_init(uint16_t abort_port)
{
    s_abort_port = abort_port;
    vxi11_link_init();
    vxi11_intr_init();
}

void vxi11_core_closed(void *conn)
{
    vxi11_link_destroy_all(conn);
    vxi11_intr_destroy(conn);
}
