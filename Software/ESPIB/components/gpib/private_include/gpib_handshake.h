/*
 * Three-wire handshake for single bytes.
 *
 * The functions return false if the job was cancelled, timed out or failed;
 * the reason is in job->status. No addressing and no interpretation of data.
 */
#pragma once

#include "gpib.h"

/*
 * Sends one byte, as command or data depending on ATN. Needs GPIB_DIR_TALKER.
 * Fails with GPIB_ERR_NO_LISTENER if no device takes part in the handshake.
 */
bool gpib_write_byte(gpib_job_t *job, uint8_t b, bool eoi);

/*
 * Receives one byte. Needs GPIB_DIR_LISTENER with NRFD and NDAC asserted.
 * NRFD is asserted again afterwards, so the talker cannot send the next byte
 * before the next call. *received is true if the byte was accepted, even if
 * the handshake was not completed.
 */
bool gpib_read_byte(gpib_job_t *job, uint8_t *b, bool *eoi, bool *received);
