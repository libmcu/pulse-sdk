/*
 * SPDX-FileCopyrightText: 2026 권경환 Kyunghwan Kwon <k@libmcu.org>
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include <psa/crypto.h>

#include "libmcu/metrics_overrides.h"
#include "libmcu/metrics.h"
#include "pulse/pulse.h"
#include "pulse/pulse_internal.h"

#if !defined(PULSE_WARN)
#define PULSE_WARN(...)
#endif
#if !defined(PULSE_ERROR)
#define PULSE_ERROR(...)
#endif

#define PULSE_HTTPS_TIMEOUT_MS		60000
#define PULSE_HTTPS_BUFFER_SIZE		4096

typedef enum {
	STATE_IDLE,
	STATE_IN_PROGRESS,
} https_state_t;

typedef struct {
	uint8_t buf[PULSE_HTTPS_BUFFER_SIZE];
	size_t len;
	bool truncated;
} response_buf_t;

typedef struct {
	esp_http_client_handle_t client;
	response_buf_t response;
	uint64_t start_us;
	https_state_t state;
} https_session_t;

static https_session_t m_session;

static uint32_t get_transmit_timeout_ms(const struct pulse *conf)
{
	if (conf != NULL && conf->transmit_timeout_ms > 0u) {
		return conf->transmit_timeout_ms;
	}

	return PULSE_HTTPS_TIMEOUT_MS;
}

static esp_err_t on_http_event(esp_http_client_event_t *evt)
{
	if (evt->event_id != HTTP_EVENT_ON_DATA) {
		return ESP_OK;
	}

	response_buf_t *rb = (response_buf_t *)evt->user_data;
	size_t remaining = sizeof(rb->buf) - rb->len;
	size_t to_copy = (size_t)evt->data_len < remaining
			? (size_t)evt->data_len : remaining;

	if ((size_t)evt->data_len > remaining) {
		rb->truncated = true;
	}

	memcpy(rb->buf + rb->len, evt->data, to_copy);
	rb->len += to_copy;

	return ESP_OK;
}

static int map_esp_error(esp_err_t err)
{
	if (err == ESP_OK) {
		return 0;
	}

	if (err == ESP_ERR_TIMEOUT) {
		return -ETIMEDOUT;
	}

	if (err == ESP_ERR_HTTP_EAGAIN) {
		return -EAGAIN;
	}

	if (err == ESP_ERR_INVALID_ARG) {
		return -EINVAL;
	}

	return -EIO;
}

static esp_http_client_handle_t create_client(response_buf_t *rb,
		const struct pulse *conf, bool is_async)
{
	const esp_http_client_config_t config = {
		.url = PULSE_INGEST_URL_HTTPS,
		.timeout_ms = (int)get_transmit_timeout_ms(conf),
		.buffer_size = PULSE_HTTPS_BUFFER_SIZE,
		.buffer_size_tx = PULSE_HTTPS_BUFFER_SIZE,
		.crt_bundle_attach = esp_crt_bundle_attach,
		.event_handler = on_http_event,
		.user_data = rb,
		.is_async = is_async,
		.user_agent = "PulseSDK/1.0",
	};

	return esp_http_client_init(&config);
}

static int hash_once(const uint8_t *data, size_t len,
		uint8_t out[static PULSE_AUTH_RAW_LEN])
{
	size_t out_len = 0u;

	if (psa_crypto_init() != PSA_SUCCESS) {
		return -EIO;
	}

	if (psa_hash_compute(PSA_ALG_SHA_256, data, len, out,
				PULSE_AUTH_RAW_LEN, &out_len) != PSA_SUCCESS) {
		return -EIO;
	}

	return out_len == PULSE_AUTH_RAW_LEN ? 0 : -EIO;
}

static int hmac_sha256(uint8_t out[static PULSE_AUTH_RAW_LEN],
		const uint8_t key[static PULSE_AUTH_RAW_LEN],
		const uint8_t *data, size_t len)
{
	uint8_t inner[64u + PULSE_AUTH_PROOF_INPUT_BUFSIZE];
	uint8_t outer[64u + PULSE_AUTH_RAW_LEN];
	uint8_t digest[PULSE_AUTH_RAW_LEN];

	if (data == NULL || len > PULSE_AUTH_PROOF_INPUT_BUFSIZE) {
		return -EINVAL;
	}

	memset(inner, 0x36, 64u);
	memset(outer, 0x5c, 64u);
	for (size_t i = 0u; i < PULSE_AUTH_RAW_LEN; i++) {
		inner[i] ^= key[i];
		outer[i] ^= key[i];
	}
	memcpy(inner + 64u, data, len);

	if (hash_once(inner, 64u + len, digest) != 0) {
		return -EIO;
	}
	memcpy(outer + 64u, digest, sizeof(digest));

	return hash_once(outer, sizeof(outer), out);
}

static esp_err_t set_psk_headers(esp_http_client_handle_t client,
		const struct pulse *conf)
{
	struct pulse_auth_package package;
	uint8_t psk[PULSE_AUTH_RAW_LEN];
	uint8_t nonce[PULSE_AUTH_NONCE_RAW_LEN];
	uint8_t proof[PULSE_AUTH_RAW_LEN];
	char identity[PULSE_CREDENTIAL_IDENTITY_LEN + 1u];
	char nonce_b64[PULSE_AUTH_NONCE_B64_LEN + 3u];
	char proof_b64[PULSE_AUTH_PROOF_B64_LEN + 3u];
	char timestamp[PULSE_AUTH_TIMESTAMP_BUFSIZE];
	char proof_input[PULSE_AUTH_PROOF_INPUT_BUFSIZE];
	int proof_input_len;

	if (conf == NULL || conf->token == NULL) {
		return ESP_ERR_INVALID_ARG;
	}

	if (!pulse_auth_parse_package(conf->token, &package)
			|| pulse_auth_decode_psk(psk, &package) != 0) {
		return ESP_ERR_INVALID_ARG;
	}

	if (psa_crypto_init() != PSA_SUCCESS
			|| psa_generate_random(nonce, sizeof(nonce)) != PSA_SUCCESS) {
		return ESP_FAIL;
	}
	if (pulse_auth_base64url_encode_unpadded(nonce_b64, sizeof(nonce_b64),
				nonce, sizeof(nonce)) != (int)PULSE_AUTH_NONCE_B64_LEN) {
		return ESP_FAIL;
	}
	if (pulse_auth_format_u64(timestamp, sizeof(timestamp),
				metrics_get_unix_timestamp()) < 0) {
		return ESP_FAIL;
	}
	proof_input_len = pulse_auth_build_https_proof_input(proof_input,
			sizeof(proof_input), timestamp, nonce_b64);
	if (proof_input_len < 0 || hmac_sha256(proof, psk,
				(const uint8_t *)proof_input,
				(size_t)proof_input_len) != 0) {
		return ESP_FAIL;
	}
	if (pulse_auth_base64url_encode_unpadded(proof_b64, sizeof(proof_b64),
				proof, sizeof(proof)) != (int)PULSE_AUTH_PROOF_B64_LEN) {
		return ESP_FAIL;
	}

	memcpy(identity, package.identity, package.identity_len);
	identity[package.identity_len] = '\0';

	if (esp_http_client_set_header(client, "X-PSK-Identity", identity) != ESP_OK) {
		return ESP_FAIL;
	}
	if (esp_http_client_set_header(client, "X-PSK-Proof", proof_b64) != ESP_OK) {
		return ESP_FAIL;
	}
	if (esp_http_client_set_header(client, "X-PSK-Timestamp", timestamp)
			!= ESP_OK) {
		return ESP_FAIL;
	}
	return esp_http_client_set_header(client, "X-PSK-Nonce", nonce_b64);
}

static esp_err_t configure_request(esp_http_client_handle_t client,
		const void *data, size_t datasize, const struct pulse *conf)
{
	esp_err_t err;

	err = esp_http_client_set_method(client, HTTP_METHOD_POST);
	if (err != ESP_OK) {
		return err;
	}

	err = esp_http_client_set_header(client, "Content-Type",
			PULSE_HTTPS_CONTENT_TYPE);
	if (err != ESP_OK) {
		return err;
	}

	err = set_psk_headers(client, conf);
	if (err != ESP_OK) {
		return err;
	}

	return esp_http_client_set_post_field(client, (const char *)data,
			(int)datasize);
}

static int check_response_status(esp_http_client_handle_t client)
{
	int status_code = esp_http_client_get_status_code(client);

	if (status_code < 200 || status_code >= 300) {
		PULSE_ERROR("https status failed: status=%d", status_code);
		return -EIO;
	}

	return 0;
}

static void deliver_response(const response_buf_t *rb,
		const struct pulse_report_ctx *rctx)
{
	if (rb->len > 0 && rctx != NULL && rctx->on_response != NULL) {
		rctx->on_response(rb->buf, rb->len, rctx->response_ctx);
	}
}

static void reset_session(https_session_t *s)
{
	s->client = NULL;
	s->start_us = 0u;
	s->state = STATE_IDLE;
	memset(&s->response, 0, sizeof(s->response));
}

static int finalize_session(https_session_t *s,
		const struct pulse_report_ctx *rctx)
{
	int ret = check_response_status(s->client);

	if (ret == 0 && s->response.truncated) {
		PULSE_ERROR("https response truncated: err=%d", -EMSGSIZE);
		ret = -EMSGSIZE;
	}

	if (ret == 0) {
		deliver_response(&s->response, rctx);
	}

	esp_err_t cleanup_err = esp_http_client_cleanup(s->client);
	reset_session(s);

	if (ret == 0) {
		ret = map_esp_error(cleanup_err);
		if (ret != 0) {
			PULSE_ERROR("https cleanup failed: err=%d", ret);
		}
	}

	return ret;
}

static int start_session(https_session_t *s, const void *data, size_t datasize,
		const struct pulse_report_ctx *rctx, bool async)
{
	const struct pulse *conf = rctx ? &rctx->conf : NULL;

	s->client = create_client(&s->response, conf, async);
	if (s->client == NULL) {
		PULSE_ERROR("https client init failed: err=%d", -ENOMEM);
		return -ENOMEM;
	}

	esp_err_t err = configure_request(s->client, data, datasize, conf);
	if (err != ESP_OK) {
		esp_http_client_cleanup(s->client);
		reset_session(s);
		const int ret = map_esp_error(err);
		PULSE_ERROR("https request config failed: err=%d", ret);
		return ret;
	}

	s->start_us = async ? (uint64_t)esp_timer_get_time() : 0u;
	s->state = STATE_IN_PROGRESS;

	return 0;
}

static bool has_session_timed_out(uint64_t start_us, uint64_t timeout_us)
{
	return ((uint64_t)esp_timer_get_time() - start_us) >= timeout_us;
}

static int advance_session(https_session_t *s,
		const struct pulse_report_ctx *rctx, bool async)
{
	const struct pulse *conf = rctx ? &rctx->conf : NULL;
	const uint64_t timeout_us =
		(uint64_t)get_transmit_timeout_ms(conf) * 1000u;
	const uint64_t start_us = async
		? s->start_us : (uint64_t)esp_timer_get_time();
	esp_err_t err;

	do {
		err = esp_http_client_perform(s->client);
		if (has_session_timed_out(start_us, timeout_us)) {
			break;
		}
	} while (!async && err == ESP_ERR_HTTP_EAGAIN);

	if (err == ESP_ERR_HTTP_EAGAIN &&
			has_session_timed_out(start_us, timeout_us)) {
		esp_http_client_cleanup(s->client);
		reset_session(s);
		PULSE_ERROR("https request timed out: err=%d", -ETIMEDOUT);
		return -ETIMEDOUT;
	}

	if (err == ESP_ERR_HTTP_EAGAIN) {
		return -EINPROGRESS;
	}

	if (err != ESP_OK) {
		esp_http_client_cleanup(s->client);
		reset_session(s);
		const int ret = map_esp_error(err);
		PULSE_ERROR("https perform failed: err=%d", ret);
		return ret;
	}

	return finalize_session(s, rctx);
}

void pulse_transport_cancel(void)
{
	if (m_session.state != STATE_IDLE) {
		esp_http_client_cleanup(m_session.client);
	}
	reset_session(&m_session);
}

int pulse_transport_transmit(const void *data, size_t datasize,
		const struct pulse_report_ctx *ctx)
{
	if (data == NULL || datasize == 0u) {
		PULSE_WARN("https transmit invalid args: err=%d", -EINVAL);
		return -EINVAL;
	}

	if (datasize > (size_t)INT_MAX) {
		PULSE_ERROR("https transmit overflow: err=%d", -EOVERFLOW);
		return -EOVERFLOW;
	}

	const bool async = ctx && ctx->conf.async_transport;

	if (m_session.state == STATE_IDLE) {
		int ret = start_session(&m_session, data, datasize, ctx, async);
		if (ret != 0) {
			return ret;
		}
	}

	return advance_session(&m_session, ctx, async);
}
