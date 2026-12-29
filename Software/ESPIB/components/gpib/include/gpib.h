/*
 * GPIB controller.
 *
 * One task owns the bus and executes jobs one after another. A job and its
 * buffers belong to the caller, but must not be touched or go out of scope
 * between gpib_submit() and completion:
 *
 *   gpib_submit(&job);
 *   while (!gpib_wait(&job, 100)) {
 *       if (<no longer wanted>) {
 *           gpib_cancel(&job);     // and keep waiting
 *       }
 *   }
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define GPIB_NO_ADDR (-1)

typedef struct {
    int8_t pad;     /* GPIB_NO_ADDR = the interface itself, nothing is addressed */
    int8_t sad;     /* GPIB_NO_ADDR = no secondary address */
} gpib_addr_t;

typedef enum {
    GPIB_SEND,
    GPIB_RECEIVE,
    GPIB_CLEAR,
    GPIB_TRIGGER,
    GPIB_REMOTE,
    GPIB_LOCAL,
    GPIB_SERIAL_POLL,
    /* only without an address, for clients that control the bus themselves */
    GPIB_COMMAND,           /* send tx with ATN asserted */
    GPIB_SET_ATN,
    GPIB_SET_REN,
    GPIB_SET_ADDRESS,       /* own address, until reset */
    GPIB_PULSE_IFC,
    GPIB_BUS_STATUS,
    GPIB_LINES,             /* CONFIG_GPIB_LINE_TEST: assert exactly the lines in value, which is
                               replaced by all lines asserted on the bus. From bit 0: DIO1-8,
                               DAV, NRFD, NDAC, ATN, EOI, SRQ, IFC, REN */
} gpib_op_t;

/* What GPIB_BUS_STATUS returns (numbers of VXI-11.2, table B.2) */
typedef enum {
    GPIB_STATUS_REN = 1,
    GPIB_STATUS_SRQ,
    GPIB_STATUS_NDAC,
    GPIB_STATUS_SYSTEM_CONTROLLER,
    GPIB_STATUS_IN_CHARGE,
    GPIB_STATUS_TALKER,         /* the bridge is addressed to talk */
    GPIB_STATUS_LISTENER,
    GPIB_STATUS_ADDRESS,
} gpib_bus_status_t;

typedef enum {
    GPIB_OK,
    GPIB_ERR_TIMEOUT,
    GPIB_ERR_CANCELLED,
    GPIB_ERR_NO_LISTENER,
    GPIB_ERR_NOT_SUPPORTED,
} gpib_status_t;

/* Why GPIB_RECEIVE ended, several may apply */
#define GPIB_END_COUNT  0x01    /* buffer full */
#define GPIB_END_CHAR   0x02    /* term_char received */
#define GPIB_END_EOI    0x04

typedef struct gpib_job {
    gpib_op_t      op;
    gpib_addr_t    addr;
    int64_t        deadline_us;     /* esp_timer_get_time(), includes waiting for the bus */
    uint32_t       byte_timeout_ms; /* if not 0, every byte has this time, and deadline_us
                                       only limits waiting for the bus */

    const uint8_t *tx;              /* GPIB_SEND, GPIB_COMMAND */
    size_t         tx_len;
    bool           eoi;             /* assert EOI with the last byte */

    uint8_t       *rx;              /* GPIB_RECEIVE */
    size_t         rx_cap;
    int            term_char;       /* -1 = none */

    uint32_t       value;           /* GPIB_SET_*, GPIB_LINES: new value; GPIB_BUS_STATUS: gpib_bus_status_t,
                                       replaced by the result */

    /* results */
    gpib_status_t  status;
    size_t         count;           /* bytes sent or received, also after errors */
    uint8_t        end;             /* GPIB_END_* */
    uint8_t        stb;             /* GPIB_SERIAL_POLL */

    /* internal, protected by the job list mutex */
    uint8_t          state;
    bool             cancel;
    void            *task;
    struct gpib_job *next;
} gpib_job_t;

/* Call once before the first job. */
esp_err_t gpib_init(void);

/* The calling task is the one that waits for the job. */
void gpib_submit(gpib_job_t *job);

/*
 * Returns true if the job is finished. Returns false after ms, or earlier if
 * the task was notified for another reason.
 */
bool gpib_wait(gpib_job_t *job, uint32_t ms);

/*
 * Removes a queued job at once and stops a running one at the next
 * opportunity. The job still has to be waited for.
 */
void gpib_cancel(gpib_job_t *job);

/* True while a device requests service. */
bool gpib_srq(void);

/*
 * Waits until SRQ is asserted, then returns true. Returns false if the task
 * was notified for another reason. Always call it from the same task.
 */
bool gpib_srq_wait(void);
