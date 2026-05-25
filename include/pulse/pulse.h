/*
 * SPDX-FileCopyrightText: 2026 권경환 Kyunghwan Kwon <k@libmcu.org>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef PULSE_H
#define PULSE_H

#if defined(__cplusplus)
extern "C" {
#endif

#include <stdint.h>

#include "libmcu/metrics.h"
#include "libmcu/metricfs.h"

/* Product credential package: base64url(identity32) '.' base64url(psk32). */
#define PULSE_CREDENTIAL_IDENTITY_LEN	43U
#define PULSE_CREDENTIAL_PSK_LEN		43U
#define PULSE_TOKEN_LEN			(PULSE_CREDENTIAL_IDENTITY_LEN + 1U + \
						PULSE_CREDENTIAL_PSK_LEN)
/* Buffer size required to hold the credential package including null terminator. */
#define PULSE_TOKEN_BUFSIZE		(PULSE_TOKEN_LEN + 1U)

typedef enum {
	PULSE_STATUS_OK			= 0,
	PULSE_STATUS_INVALID_ARGUMENT	= -1,
	PULSE_STATUS_BAD_FORMAT		= -2,
	PULSE_STATUS_OVERFLOW		= -3,
	PULSE_STATUS_IO			= -4,
	PULSE_STATUS_TIMEOUT		= -5,
	PULSE_STATUS_NOT_SUPPORTED	= -6,
	/* The reporting interval has not yet elapsed. No action needed;
	 * the next scheduled call will proceed normally. */
	PULSE_STATUS_TOO_SOON		= -7,
	PULSE_STATUS_EMPTY		= -8,
	/* A backlog entry was delivered and more entries remain, an
	 * in-progress transfer completed after saving elapsed live metrics
	 * to the backlog, or an in-progress transfer was cancelled and the
	 * snapshot was saved to the backlog. Call @ref pulse_report() again
	 * to continue draining. Transport errors return the matching error
	 * code instead so the caller can apply appropriate backoff. */
	PULSE_STATUS_BACKLOG_PENDING	= -9,
	/* A backlog entry's stored payload exceeds the transmit buffer size
	 * (e.g. written under a different schema or a larger payload). The
	 * entry cannot be transmitted and blocks further backlog drain. To
	 * recover, discard the entry by calling metricfs_del_first() directly
	 * on the metricfs instance, then call pulse_report() again. */
	PULSE_STATUS_BACKLOG_OVERFLOW	= -10,
	PULSE_STATUS_NO_MEMORY		= -11,
	/* Returned when an async transport is still in progress. The caller
	 * must invoke pulse_report() again to advance the transfer. If a
	 * report interval elapsed while the transfer was in progress, live
	 * metrics may have been saved to the backlog before retrying. */
	PULSE_STATUS_IN_PROGRESS	= -12,
} pulse_status_t;

/**
 * @brief Callback invoked when a response is received from the ingest server.
 *
 * @param[in] data     Response payload bytes.
 * @param[in] datasize Payload length in bytes.
 * @param[in] ctx      User context pointer supplied to
 *                     pulse_set_response_handler().
 */
typedef void (*pulse_response_handler_t)(const void *data, size_t datasize,
		void *ctx);

/**
 * @brief Callback invoked before metrics collection.
 *
 * Use this hook to refresh application-owned state before reporting.
 *
 * @param[in] ctx User context pointer supplied to
 *                pulse_set_prepare_handler().
 */
typedef void (*pulse_prepare_handler_t)(void *ctx);

struct pulse {
	/**
	 * Pointer to a null-terminated authentication credential package.
	 * The package format is "<base64url(identity32)>.<base64url(psk32)>".
	 *
	 * Ownership: the caller retains ownership. The SDK stores this pointer
	 * as-is and never copies or frees it. The pointed-to buffer MUST remain
	 * valid and unmodified while installed in the pulse module.
	 * A static or global buffer is the recommended storage class.
	 *
	 * Length: when non-NULL, must be PULSE_TOKEN_LEN characters (excluding
	 * null terminator). pulse_init() and pulse_update_token() enforce this
	 * limit and return PULSE_STATUS_INVALID_ARGUMENT on violation.
	 *
	 * Optional at init time: may be NULL and supplied later via
	 * pulse_update_token().
	 */
	const char *token;
	struct metricfs *mfs; /**< Optional. Backlog storage backend.
			NULL disables backlog. Entries are replayed oldest-first.
			Can be changed after init via pulse_update_metricfs(). */
	const char *serial_number; /**< Required device serial metadata.
			Must be non-NULL, non-empty, and null-terminated.
			The null terminator is not encoded into the payload. */
	const char *software_version; /**< Required software version metadata.
			Must be non-NULL, non-empty, and null-terminated.
			The null terminator is not encoded into the payload. */
	uint32_t transmit_timeout_ms; /**< Optional. Maximum transmit time in
			milliseconds. Set to 0 to use the platform default. */
	bool reset_metrics_on_init; /**< When true, resets all metric counters
			during pulse_init(). Set to false (default) to preserve
			accumulated metric values across re-initialisation. */
	bool async_transport; /**< When true, pulse_report() may return
			PULSE_STATUS_IN_PROGRESS if a transfer is still in
			progress; the caller must invoke pulse_report() again to
			advance it. When false (default), pulse_report() blocks
			until the transfer completes before returning. */
};

/**
 * @brief Initializes the given pulse context.
 *
 * This function sets up the internal state and resources required for the pulse
 * context to operate. Must be called before using other pulse operations.
 * The token may be NULL at init time and supplied later with
 * pulse_update_token().
 *
 * @param[in] pulse Pointer to a pulse context structure to initialize.
 * @return Status code indicating success or failure of initialization.
 */
pulse_status_t pulse_init(struct pulse *pulse);

/**
 * @brief Update the authentication credential package after initialization.
 *
 * Use this to install, rotate, or replace the credential package after
 * initialization. Each token pointer remains installed until a later successful
 * pulse_update_token() call replaces it.
 *
 * @param[in] token Non-NULL pointer to the authentication credential package.
 *                  The pointer is borrowed: the buffer must remain valid
 *                  and unmodified while installed in the pulse module.
 *                  Use a static or global buffer. Length must be
 *                  PULSE_TOKEN_LEN characters (excluding null terminator).
 * @return PULSE_STATUS_OK on success.
 * @return PULSE_STATUS_INVALID_ARGUMENT if @p token is NULL
 *                                       or exceeds PULSE_TOKEN_LEN.
 */
pulse_status_t pulse_update_token(const char *token);

/**
 * @brief Update the metricfs backlog backend after initialization.
 *
 * Replaces the metricfs instance used for backlog persistence. Pass NULL
 * to disable backlog storage at runtime (already-stored entries are not
 * discarded; they simply will not be drained until a non-NULL instance is
 * supplied again).
 *
 * @param[in] mfs Pointer to metricfs instance, or NULL to disable.
 * @return PULSE_STATUS_OK always.
 */
pulse_status_t pulse_update_metricfs(struct metricfs *mfs);

/**
 * @brief Register a handler called when the ingest server returns a response.
 *
 * Decouples the SDK transport layer from application-specific response
 * processing. Pass NULL to unregister. The supplied @p ctx is forwarded
 * to the handler on every invocation and is independent of the context
 * stored in struct pulse.
 *
 * @param[in] handler Response handler, or NULL to disable.
 * @param[in] ctx     User context pointer forwarded to @p handler.
 * @return PULSE_STATUS_OK always.
 */
pulse_status_t pulse_set_response_handler(pulse_response_handler_t handler,
		void *ctx);

/**
 * @brief Register a handler called before metrics collection.
 *
 * Pass NULL to unregister. The supplied @p ctx is forwarded to the handler on
 * every invocation and is independent of the context stored in struct pulse.
 *
 * @param[in] handler Prepare handler, or NULL to disable.
 * @param[in] ctx     User context pointer forwarded to @p handler.
 * @return PULSE_STATUS_OK always.
 */
pulse_status_t pulse_set_prepare_handler(pulse_prepare_handler_t handler,
		void *ctx);

/**
 * @brief Report the current pulse status or metrics.
 *
 * Not thread-safe. Must not be called concurrently with other pulse APIs.
 * Returns PULSE_STATUS_INVALID_ARGUMENT without collecting, transmitting, or
 * mutating report state when no token is installed yet.
 *
 * @return Status code indicating success or failure.
 */
pulse_status_t pulse_report(void);

/**
 * @brief Return seconds until the next live report may be sent.
 *
 * Not thread-safe. Must not be called concurrently with other pulse APIs.
 *
 * Returns 0 when the module is not initialized, when a live report may be
 * attempted immediately, when backlog or in-flight transfer handling can
 * proceed, when timestamp-based periodic gating is not active, or when a
 * timestamp rollback requires pulse_report() to reconcile state. A return
 * value of 0 does not imply that pulse_report() will send a live report or
 * succeed. Use this value as a delay hint before calling pulse_report(), not
 * as a state classifier.
 *
 * @return Seconds until the next live report window.
 */
uint32_t pulse_get_sec_until_next_report(void);

/**
 * @brief Cancel an in-progress async transfer.
 *
 * May only be called when pulse_report() previously returned
 * PULSE_STATUS_IN_PROGRESS. If a backlog backend is configured and the
 * in-flight payload originated from live metrics (not from the backlog),
 * the *current* metric state is re-encoded and saved to the backlog before
 * clearing state, and PULSE_STATUS_BACKLOG_PENDING is returned. The original
 * in-flight snapshot is discarded; any metric updates recorded after the
 * initial pulse_report() call are included in the saved entry.
 * Otherwise PULSE_STATUS_OK is returned. After a successful cancel,
 * pulse_report() may be called again.
 *
 * @return PULSE_STATUS_BACKLOG_PENDING if the current metric state was saved.
 * @return PULSE_STATUS_OK if cancelled without saving.
 * @return PULSE_STATUS_INVALID_ARGUMENT if no transfer is in progress.
 */
pulse_status_t pulse_cancel(void);

/**
 * @brief Convert a pulse_status_t value to a human-readable string.
 *
 * @param[in] status Status code to stringify.
 * @return Pointer to a constant string describing the status.
 */
const char *pulse_stringify_status(pulse_status_t status);

#if defined(__cplusplus)
}
#endif

#endif /* PULSE_H */
