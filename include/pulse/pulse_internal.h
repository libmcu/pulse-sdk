/*
 * SPDX-FileCopyrightText: 2026 권경환 Kyunghwan Kwon <k@libmcu.org>
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef PULSE_INTERNAL_H
#define PULSE_INTERNAL_H

#if defined(__cplusplus)
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pulse/pulse.h"

#define PULSE_INGEST_HOST	"rx.pulse.libmcu.org"
#define PULSE_INGEST_PATH	"/v1"
#define PULSE_INGEST_URL_HTTPS	"https://" PULSE_INGEST_HOST PULSE_INGEST_PATH
#define PULSE_INGEST_URL_COAPS	"coaps://" PULSE_INGEST_HOST PULSE_INGEST_PATH
#define PULSE_INGEST_PORT_COAPS	5684u
#define PULSE_HTTPS_CONTENT_TYPE	"application/cbor"
#define PULSE_AUTH_RAW_LEN		32u
#define PULSE_AUTH_NONCE_RAW_LEN	16u
#define PULSE_AUTH_NONCE_B64_LEN	22u
#define PULSE_AUTH_PROOF_B64_LEN	43u
#define PULSE_AUTH_TIMESTAMP_BUFSIZE	21u
#define PULSE_AUTH_PROOF_INPUT_BUFSIZE	128u

struct pulse_auth_package {
	const char *identity;
	size_t identity_len;
	const char *psk;
	size_t psk_len;
};

bool pulse_auth_parse_package(const char *token,
		struct pulse_auth_package *package);
int pulse_auth_decode_psk(uint8_t *psk,
		const struct pulse_auth_package *package);
int pulse_auth_base64url_encode_unpadded(char *dst, size_t dst_size,
		const uint8_t *src, size_t src_len);
int pulse_auth_format_u64(char *dst, size_t dst_size, uint64_t value);
int pulse_auth_build_https_proof_input(char *dst, size_t dst_size,
		const char *timestamp, const char *nonce);

struct pulse_report_ctx {
	/* Configuration */
	void *user_ctx;
	struct pulse conf;

	/* Callback hooks */
	pulse_response_handler_t on_response;
	void *response_ctx;
	pulse_prepare_handler_t on_prepare;
	void *prepare_ctx;

	/* Report timing */
	uint64_t last_report_time;

	/* In-flight payload */
	uint8_t *flight_buf;
	size_t flight_len;
	size_t flight_bufsize;
	uint64_t flight_window_start;
	uint64_t flight_window_end;
	uint8_t flight_reason;
	bool flight_from_backlog;
	bool live_presave_during_flight;
	bool in_flight;

	/* Lifecycle */
	bool initialized;
	bool periodic_initialized;
};

int pulse_transport_transmit(const void *data, size_t datasize,
		const struct pulse_report_ctx *ctx);

/**
 * @brief Abort an in-progress transport session.
 *
 * Port hook called by pulse_cancel(). Override this function to perform
 * platform-specific cleanup such as tearing down the transport session.
 * Falls back to a no-op if not overridden.
 */
void pulse_transport_cancel(void);

#if defined(__cplusplus)
}
#endif

#endif /* PULSE_INTERNAL_H */
