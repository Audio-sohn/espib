/*
 * Executes single jobs. Called only by the GPIB task. A backend also implements
 * gpib_srq() and gpib_srq_wait().
 */
#pragma once

#include "gpib.h"

esp_err_t gpib_backend_init(void);

/*
 * Runs the job to its end and sets the results; status is preset to GPIB_OK,
 * the others to 0. While waiting, check gpib_job_stopped() at least every
 * 50 ms and return if it is true.
 */
void gpib_backend_execute(gpib_job_t *job);

void gpib_lock_init(void);

/* Call after every byte: starts the next byte timeout, if the job has one. */
void gpib_job_progress(gpib_job_t *job);

/* True after cancellation or timeout, sets the status accordingly. */
bool gpib_job_stopped(gpib_job_t *job);
