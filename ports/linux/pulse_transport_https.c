/*
 * SPDX-FileCopyrightText: 2026 권경환 Kyunghwan Kwon <k@libmcu.org>
 *
 * SPDX-License-Identifier: MIT
 */

#include "pulse/pulse.h"
#include "pulse/pulse_internal.h"

#include <curl/curl.h>
#include <openssl/sha.h>

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include "libmcu/metrics.h"
#include "libmcu/metrics_overrides.h"

#define PULSE_HTTPS_TIMEOUT_MS		60000L
#define PULSE_HTTPS_BUFFER_SIZE		4096U
#define PULSE_HTTPS_IDENTITY_HEADER_SIZE	64U
#define PULSE_HTTPS_PROOF_HEADER_SIZE		64U
#define PULSE_HTTPS_TIMESTAMP_HEADER_SIZE	48U
#define PULSE_HTTPS_NONCE_HEADER_SIZE		48U

typedef struct {
	uint8_t data[PULSE_HTTPS_BUFFER_SIZE];
	size_t len;
	bool truncated;
} response_buffer_t;

typedef struct {
	char identity_header[PULSE_HTTPS_IDENTITY_HEADER_SIZE];
	char proof_header[PULSE_HTTPS_PROOF_HEADER_SIZE];
	char timestamp_header[PULSE_HTTPS_TIMESTAMP_HEADER_SIZE];
	char nonce_header[PULSE_HTTPS_NONCE_HEADER_SIZE];
	struct curl_slist *list;
} request_headers_t;

static int fill_random(uint8_t *buf, size_t len)
{
	int fd = open("/dev/urandom", O_RDONLY);
	size_t off = 0u;

	if (fd < 0) {
		return -EIO;
	}

	while (off < len) {
		ssize_t n = read(fd, buf + off, len - off);
		if (n <= 0) {
			(void)close(fd);
			return -EIO;
		}
		off += (size_t)n;
	}

	(void)close(fd);
	return 0;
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

	if (SHA256(inner, 64u + len, digest) == NULL) {
		return -EIO;
	}
	memcpy(outer + 64u, digest, sizeof(digest));

	return SHA256(outer, sizeof(outer), out) != NULL ? 0 : -EIO;
}

static pthread_mutex_t curl_global_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned int curl_global_refcount;

static void transport_debug(const char *message)
{
	fprintf(stderr, "[pulse/linux] %s\n", message);
}

static void transport_debugf(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "[pulse/linux] ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static long get_transmit_timeout_ms(const struct pulse *conf)
{
	if (conf != NULL && conf->transmit_timeout_ms > 0u) {
		return (long)conf->transmit_timeout_ms;
	}

	return PULSE_HTTPS_TIMEOUT_MS;
}

static int map_curl_error(CURLcode code)
{
	/* Map libcurl failure classes to errno-style return codes for callers/tests. */
	switch (code) {
	case CURLE_OK:
		return 0;
	case CURLE_OPERATION_TIMEDOUT:
		return -ETIMEDOUT;
	case CURLE_OUT_OF_MEMORY:
		return -ENOMEM;
	case CURLE_COULDNT_RESOLVE_HOST:
		return -EHOSTUNREACH;
	case CURLE_COULDNT_CONNECT:
		return -ECONNREFUSED;
	case CURLE_WRITE_ERROR:
	case CURLE_RECV_ERROR:
		return -EIO;
	default:
		return -EIO;
	}
}

static int acquire_curl_global(void)
{
	int ret = 0;

	pthread_mutex_lock(&curl_global_lock);
	if (curl_global_refcount == 0u) {
		CURLcode err = curl_global_init(CURL_GLOBAL_DEFAULT);

		if (err != CURLE_OK) {
			ret = map_curl_error(err);
		} else {
			curl_global_refcount = 1u;
		}
	} else {
		curl_global_refcount++;
	}
	pthread_mutex_unlock(&curl_global_lock);

	return ret;
}

static void release_curl_global(void)
{
	pthread_mutex_lock(&curl_global_lock);
	if (curl_global_refcount > 0u) {
		curl_global_refcount--;
		if (curl_global_refcount == 0u) {
			curl_global_cleanup();
		}
	}
	pthread_mutex_unlock(&curl_global_lock);
}

static size_t on_http_response(char *ptr, size_t size, size_t nmemb,
		void *userdata)
{
	response_buffer_t *response = (response_buffer_t *)userdata;
	const size_t bytes = size * nmemb;
	const size_t remaining = sizeof(response->data) - response->len;
	const size_t to_copy = bytes < remaining ? bytes : remaining;

	if (bytes > remaining) {
		response->truncated = true;
	}

	if (to_copy > 0u) {
		memcpy(response->data + response->len, ptr, to_copy);
		response->len += to_copy;
	}

	return bytes;
}

static int append_header(request_headers_t *headers, const char *data)
{
	struct curl_slist *next = curl_slist_append(headers->list, data);

	if (next == NULL) {
		return -ENOMEM;
	}

	headers->list = next;

	return 0;
}

static int build_auth_headers(request_headers_t *headers, const struct pulse *conf)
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
	int n;
	int ret;

	if (conf == NULL || conf->token == NULL) {
		return -EINVAL;
	}

	if (!pulse_auth_parse_package(conf->token, &package)
			|| pulse_auth_decode_psk(psk, &package) != 0) {
		return -EINVAL;
	}

	memcpy(identity, package.identity, package.identity_len);
	identity[package.identity_len] = '\0';

	ret = fill_random(nonce, sizeof(nonce));
	if (ret < 0) {
		return ret;
	}
	if (pulse_auth_base64url_encode_unpadded(nonce_b64, sizeof(nonce_b64),
				nonce, sizeof(nonce)) != (int)PULSE_AUTH_NONCE_B64_LEN) {
		return -EOVERFLOW;
	}
	if (pulse_auth_format_u64(timestamp, sizeof(timestamp),
				metrics_get_unix_timestamp()) < 0) {
		return -EOVERFLOW;
	}
	n = pulse_auth_build_https_proof_input(proof_input, sizeof(proof_input),
			timestamp, nonce_b64);
	if (n < 0) {
		return -EOVERFLOW;
	}
	ret = hmac_sha256(proof, psk, (const uint8_t *)proof_input, (size_t)n);
	if (ret < 0) {
		return ret;
	}
	if (pulse_auth_base64url_encode_unpadded(proof_b64, sizeof(proof_b64),
				proof, sizeof(proof)) != (int)PULSE_AUTH_PROOF_B64_LEN) {
		return -EOVERFLOW;
	}

	if (snprintf(headers->identity_header, sizeof(headers->identity_header),
				"X-PSK-Identity: %s", identity)
			>= (int)sizeof(headers->identity_header)) {
		return -EOVERFLOW;
	}
	if (snprintf(headers->proof_header, sizeof(headers->proof_header),
				"X-PSK-Proof: %s", proof_b64)
			>= (int)sizeof(headers->proof_header)) {
		return -EOVERFLOW;
	}
	if (snprintf(headers->timestamp_header, sizeof(headers->timestamp_header),
				"X-PSK-Timestamp: %s", timestamp)
			>= (int)sizeof(headers->timestamp_header)) {
		return -EOVERFLOW;
	}
	if (snprintf(headers->nonce_header, sizeof(headers->nonce_header),
				"X-PSK-Nonce: %s", nonce_b64)
			>= (int)sizeof(headers->nonce_header)) {
		return -EOVERFLOW;
	}

	ret = append_header(headers, headers->identity_header);
	if (ret == 0) {
		ret = append_header(headers, headers->proof_header);
	}
	if (ret == 0) {
		ret = append_header(headers, headers->timestamp_header);
	}
	if (ret == 0) {
		ret = append_header(headers, headers->nonce_header);
	}

	return ret;
}

static int build_headers(request_headers_t *headers, const struct pulse *conf)
{
	int ret;

	memset(headers, 0, sizeof(*headers));

	ret = append_header(headers, "Content-Type: " PULSE_HTTPS_CONTENT_TYPE);
	if (ret < 0) {
		return ret;
	}

	return build_auth_headers(headers, conf);
}

static void release_headers(request_headers_t *headers)
{
	if (headers->list != NULL) {
		curl_slist_free_all(headers->list);
		headers->list = NULL;
	}
}

static int configure_request(CURL *handle, request_headers_t *headers,
		response_buffer_t *response, const void *data, size_t datasize,
		const struct pulse *conf)
{
	CURLcode err;

	err = curl_easy_setopt(handle, CURLOPT_URL, PULSE_INGEST_URL_HTTPS);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers->list);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_POST, 1L);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_POSTFIELDS, data);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE,
			(curl_off_t)datasize);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS,
			get_transmit_timeout_ms(conf));
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, on_http_response);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	err = curl_easy_setopt(handle, CURLOPT_WRITEDATA, response);
	if (err != CURLE_OK) {
		return map_curl_error(err);
	}

	return 0;
}

static int check_response_status(CURL *handle)
{
	long status_code = 0;
	CURLcode err = curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE,
			&status_code);

	if (err != CURLE_OK) {
		transport_debug("failed to query HTTP response status");
		return map_curl_error(err);
	}

	transport_debugf("HTTP status=%ld", status_code);

	if (status_code < 200L || status_code >= 300L) {
		transport_debug("server returned non-success status");
		return -EIO;
	}

	return 0;
}

static void deliver_response(const response_buffer_t *response,
		const struct pulse_report_ctx *ctx)
{
	if (response->len > 0u && ctx != NULL && ctx->on_response != NULL) {
		ctx->on_response(response->data, response->len, ctx->response_ctx);
	}
}

void pulse_transport_cancel(void)
{
}

int pulse_transport_transmit(const void *data, size_t datasize,
		const struct pulse_report_ctx *ctx)
{
	const struct pulse *conf = ctx != NULL ? &ctx->conf : NULL;
	request_headers_t headers = { 0 };
	response_buffer_t response = { 0 };
	CURL *handle = NULL;
	int ret;
	bool curl_global_started = false;

	if (data == NULL || datasize == 0u) {
		transport_debug("invalid transmit arguments");
		return -EINVAL;
	}

	if (datasize > (size_t)INT64_MAX) {
		transport_debug("payload too large for curl request");
		return -EOVERFLOW;
	}

	if (conf != NULL && conf->async_transport) {
		transport_debug("async transport is not supported on linux");
		return -ENOTSUP;
	}

	ret = acquire_curl_global();
	if (ret < 0) {
		transport_debug("curl_global_init failed");
		return ret;
	}
	curl_global_started = true;

	handle = curl_easy_init();
	if (handle == NULL) {
		transport_debug("curl_easy_init failed");
		ret = -ENOMEM;
		goto out;
	}

	transport_debugf("sending report bytes=%zu timeout_ms=%ld",
			datasize, get_transmit_timeout_ms(conf));
	ret = build_headers(&headers, conf);
	if (ret < 0) {
		transport_debug("failed to build request headers");
		goto out;
	}

	ret = configure_request(handle, &headers, &response, data, datasize, conf);
	if (ret < 0) {
		transport_debug("failed to configure curl request");
		goto out;
	}
	ret = map_curl_error(curl_easy_perform(handle));
	if (ret < 0) {
		transport_debugf("curl perform failed err=%d", ret);
		goto out;
	}

	ret = check_response_status(handle);
	if (ret < 0) {
		goto out;
	}

	if (response.truncated) {
		transport_debug("response body exceeded local buffer");
		ret = -EMSGSIZE;
		goto out;
	}

	transport_debugf("report delivered response_bytes=%zu", response.len);
	deliver_response(&response, ctx);
	ret = 0;

out:
	release_headers(&headers);
	if (handle != NULL) {
		curl_easy_cleanup(handle);
	}
	if (curl_global_started) {
		release_curl_global();
	}

	return ret;
}
