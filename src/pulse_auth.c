/*
 * SPDX-FileCopyrightText: 2026 권경환 Kyunghwan Kwon <k@libmcu.org>
 *
 * SPDX-License-Identifier: MIT
 */

#include "pulse/pulse_internal.h"

#include <string.h>

#include "libmcu/base64.h"

static bool is_valid_base64url_segment(const char *s, size_t len)
{
	for (size_t i = 0u; i < len; i++) {
		const char c = s[i];

		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
				|| (c >= '0' && c <= '9')
				|| c == '-' || c == '_')) {
			return false;
		}
	}
	return true;
}

bool pulse_auth_parse_package(const char *token,
		struct pulse_auth_package *package)
{
	uint8_t decoded[PULSE_AUTH_RAW_LEN];
	const char *psk;

	if (token == NULL || strlen(token) != PULSE_TOKEN_LEN
			|| token[PULSE_CREDENTIAL_IDENTITY_LEN] != '.') {
		return false;
	}

	psk = token + PULSE_CREDENTIAL_IDENTITY_LEN + 1u;
	if (!is_valid_base64url_segment(token, PULSE_CREDENTIAL_IDENTITY_LEN)
			|| !is_valid_base64url_segment(psk, PULSE_CREDENTIAL_PSK_LEN)
			|| lm_base64url_decode(decoded, sizeof(decoded), token,
				PULSE_CREDENTIAL_IDENTITY_LEN) != PULSE_AUTH_RAW_LEN
			|| lm_base64url_decode(decoded, sizeof(decoded), psk,
				PULSE_CREDENTIAL_PSK_LEN) != PULSE_AUTH_RAW_LEN) {
		return false;
	}

	if (package != NULL) {
		package->identity = token;
		package->identity_len = PULSE_CREDENTIAL_IDENTITY_LEN;
		package->psk = psk;
		package->psk_len = PULSE_CREDENTIAL_PSK_LEN;
	}

	return true;
}

int pulse_auth_decode_psk(uint8_t *psk,
		const struct pulse_auth_package *package)
{
	if (package == NULL || lm_base64url_decode(psk,
				PULSE_AUTH_RAW_LEN, package->psk, package->psk_len)
			!= PULSE_AUTH_RAW_LEN) {
		return -1;
	}

	return 0;
}

int pulse_auth_base64url_encode_unpadded(char *dst, size_t dst_size,
		const uint8_t *src, size_t src_len)
{
	size_t len;

	if (dst == NULL || src == NULL || dst_size == 0u) {
		return -1;
	}

	len = lm_base64url_encode(dst, dst_size, src, src_len);

	if (len == 0u || len >= dst_size) {
		return -1;
	}

	while (len > 0u && dst[len - 1u] == '=') {
		len--;
	}
	dst[len] = '\0';

	return (int)len;
}

int pulse_auth_format_u64(char *dst, size_t dst_size, uint64_t value)
{
	char tmp[PULSE_AUTH_TIMESTAMP_BUFSIZE];
	size_t len = 0u;

	do {
		tmp[len++] = (char)('0' + (value % 10u));
		value /= 10u;
	} while (value != 0u && len < sizeof(tmp));

	if (value != 0u || len + 1u > dst_size) {
		return -1;
	}

	for (size_t i = 0u; i < len; i++) {
		dst[i] = tmp[len - 1u - i];
	}
	dst[len] = '\0';

	return (int)len;
}

int pulse_auth_build_https_proof_input(char *dst, size_t dst_size,
		const char *timestamp, const char *nonce)
{
	static const char prefix[] = "PULSE-HTTPS-PSK-V1\nPOST\n"
		PULSE_INGEST_HOST "\n" PULSE_INGEST_PATH "\n"
		PULSE_HTTPS_CONTENT_TYPE "\n";
	const size_t prefix_len = sizeof(prefix) - 1u;
	const size_t timestamp_len = timestamp != NULL ? strlen(timestamp) : 0u;
	const size_t nonce_len = nonce != NULL ? strlen(nonce) : 0u;
	const size_t total = prefix_len + timestamp_len + 1u + nonce_len;

	if (dst == NULL || timestamp == NULL || nonce == NULL
			|| total + 1u > dst_size) {
		return -1;
	}

	memcpy(dst, prefix, prefix_len);
	memcpy(dst + prefix_len, timestamp, timestamp_len);
	dst[prefix_len + timestamp_len] = '\n';
	memcpy(dst + prefix_len + timestamp_len + 1u, nonce, nonce_len);
	dst[total] = '\0';

	return (int)total;
}
