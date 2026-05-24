/*
 * SPDX-FileCopyrightText: 2026 권경환 Kyunghwan Kwon <k@libmcu.org>
 *
 * SPDX-License-Identifier: MIT
 */

#include "CppUTest/TestHarness.h"

extern "C" {
#include <string.h>
#include <stdint.h>

#include "pulse/pulse.h"
#include "pulse/pulse_internal.h"
}

/*
 * Canonical test token (valid):
 *   identity: base64url(32 zero bytes) = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
 *   psk:      base64url(32 zero bytes) = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
 *
 * base64url encoding of 32 zero bytes:
 *   AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA  (43 chars, no padding)
 */
#define ZERO_B64 "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
#define VALID_TOKEN (ZERO_B64 "." ZERO_B64)

/* 43-char valid identity segment but with invalid base64url character */
#define INVALID_CHAR_IDENTITY "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="
/* One char short */
#define SHORT_IDENTITY "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
/* One char long */
#define LONG_IDENTITY "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"

/* ──────────────────────────────────────────────────────────────
 * pulse_auth_parse_package
 * ────────────────────────────────────────────────────────────── */
TEST_GROUP(PulseAuthParsePackage) {};

TEST(PulseAuthParsePackage, ShouldReturnTrueWhenPackageIsValid)
{
	struct pulse_auth_package pkg;

	CHECK_TRUE(pulse_auth_parse_package(VALID_TOKEN, &pkg));
	CHECK_EQUAL((int)PULSE_CREDENTIAL_IDENTITY_LEN, (int)pkg.identity_len);
	CHECK_EQUAL((int)PULSE_CREDENTIAL_PSK_LEN, (int)pkg.psk_len);
	STRNCMP_EQUAL(ZERO_B64, pkg.identity, PULSE_CREDENTIAL_IDENTITY_LEN);
	STRNCMP_EQUAL(ZERO_B64, pkg.psk, PULSE_CREDENTIAL_PSK_LEN);
}

TEST(PulseAuthParsePackage, ShouldReturnTrueAndSkipOutputWhenPackageIsNull)
{
	CHECK_TRUE(pulse_auth_parse_package(VALID_TOKEN, NULL));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenTokenIsNull)
{
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(NULL, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenTokenIsEmpty)
{
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package("", &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenTokenHasNoDot)
{
	/* 43+44 = 87자 도트 없음 — PULSE_TOKEN_LEN과 길이는 같지만 token[43] == 'A' ≠ '.' */
	static const char no_dot[] =
		"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
		"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
	struct pulse_auth_package pkg;

	CHECK_EQUAL((int)PULSE_TOKEN_LEN, (int)sizeof(no_dot) - 1);
	CHECK_FALSE(pulse_auth_parse_package(no_dot, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenTokenHasMultipleDots)
{
	/* Replace the expected single dot with two dots */
	static const char multi_dot[] =
		ZERO_B64 ".." "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(multi_dot, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenIdentitySegmentIsTooShort)
{
	static const char short_id[] = SHORT_IDENTITY "." ZERO_B64 "A";
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(short_id, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenIdentitySegmentIsTooLong)
{
	static const char long_id[] = LONG_IDENTITY "." ZERO_B64;
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(long_id, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenPskSegmentIsTooShort)
{
	static const char short_psk[] =
		ZERO_B64 "." SHORT_IDENTITY;
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(short_psk, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenPskSegmentIsTooLong)
{
	static const char long_psk[] =
		ZERO_B64 "." LONG_IDENTITY "A";
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(long_psk, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenIdentityHasBase64Padding)
{
	/* '=' is invalid in base64url unpadded — decode must reject it */
	static const char padded_id[] =
		INVALID_CHAR_IDENTITY "." ZERO_B64;
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(padded_id, &pkg));
}

TEST(PulseAuthParsePackage, ShouldReturnFalseWhenPskHasBase64Padding)
{
	static const char padded_psk[] =
		ZERO_B64 "." INVALID_CHAR_IDENTITY;
	struct pulse_auth_package pkg;

	CHECK_FALSE(pulse_auth_parse_package(padded_psk, &pkg));
}

/* ──────────────────────────────────────────────────────────────
 * pulse_auth_decode_psk
 * ────────────────────────────────────────────────────────────── */
TEST_GROUP(PulseAuthDecodePsk) {};

TEST(PulseAuthDecodePsk, ShouldDecodeZeroPskToThirtyTwoZeroBytes)
{
	struct pulse_auth_package pkg;
	uint8_t psk[PULSE_AUTH_RAW_LEN];
	static const uint8_t expected[PULSE_AUTH_RAW_LEN] = { 0 };

	CHECK_TRUE(pulse_auth_parse_package(VALID_TOKEN, &pkg));
	CHECK_EQUAL(0, pulse_auth_decode_psk(psk, &pkg));
	MEMCMP_EQUAL(expected, psk, PULSE_AUTH_RAW_LEN);
}

TEST(PulseAuthDecodePsk, ShouldReturnMinusOneWhenPackageIsNull)
{
	uint8_t psk[PULSE_AUTH_RAW_LEN];

	CHECK_EQUAL(-1, pulse_auth_decode_psk(psk, NULL));
}

/* ──────────────────────────────────────────────────────────────
 * pulse_auth_base64url_encode_unpadded
 * ────────────────────────────────────────────────────────────── */
TEST_GROUP(PulseAuthBase64urlEncodeUnpadded) {};

TEST(PulseAuthBase64urlEncodeUnpadded, ShouldEncode32BytesToExactly43Chars)
{
	static const uint8_t src[PULSE_AUTH_RAW_LEN] = { 0 };
	/*
	 * lm_base64url_encode는 32바이트를 44문자로 인코딩(43문자 + 1패딩)함.
	 * pulse_auth_base64url_encode_unpadded는 '=' 제거 후 43문자를 반환함.
	 * 버퍼는 인코딩 출력(44) + 널 터미네이터(1) 이상이어야 함. 알맞은 최소 크기: 45.
	 */
	char dst[PULSE_AUTH_PROOF_B64_LEN + 4u];

	int len = pulse_auth_base64url_encode_unpadded(dst, sizeof(dst),
			src, sizeof(src));

	CHECK_EQUAL((int)PULSE_AUTH_PROOF_B64_LEN, len);
	CHECK_EQUAL('\0', dst[len]);
	STRCMP_EQUAL(ZERO_B64, dst);
}

TEST(PulseAuthBase64urlEncodeUnpadded, ShouldEncode16BytesToExactly22Chars)
{
	static const uint8_t src[PULSE_AUTH_NONCE_RAW_LEN] = { 0 };
	/* 16바이트 → 24문자(2패딩 포함), 제거 후 22문자. 버퍼 최소크기 25. */
	char dst[PULSE_AUTH_NONCE_B64_LEN + 4u];

	int len = pulse_auth_base64url_encode_unpadded(dst, sizeof(dst),
			src, sizeof(src));

	CHECK_EQUAL((int)PULSE_AUTH_NONCE_B64_LEN, len);
	CHECK_EQUAL('\0', dst[len]);
}

TEST(PulseAuthBase64urlEncodeUnpadded, ShouldReturnMinusOneWhenDstIsNull)
{
	static const uint8_t src[PULSE_AUTH_RAW_LEN] = { 0 };

	CHECK_EQUAL(-1, pulse_auth_base64url_encode_unpadded(NULL, 64u,
				src, sizeof(src)));
}

TEST(PulseAuthBase64urlEncodeUnpadded, ShouldReturnMinusOneWhenBufferExactlyFitsEncodedOutput)
{
	/*
	 * lm_base64url_encode는 32바이트를 인코딩할 때 44문자를 생성함 (43 + '=').
	 * dst_size가 44일 때 len(44) >= dst_size(44) 조건 충족 → -1 반환.
	 * 이는 널 터미네이터를 작성할 공간이 없는 경우임.
	 */
	static const uint8_t src[PULSE_AUTH_RAW_LEN] = { 0 };
	char dst[PULSE_AUTH_PROOF_B64_LEN + 1u]; /* 44 bytes: 정확히 부족한 크기 */

	CHECK_EQUAL(-1, pulse_auth_base64url_encode_unpadded(dst, sizeof(dst),
				src, sizeof(src)));
}

TEST(PulseAuthBase64urlEncodeUnpadded, ShouldNotContainPaddingChar)
{
	static const uint8_t src[PULSE_AUTH_RAW_LEN] = { 0 };
	char dst[PULSE_AUTH_PROOF_B64_LEN + 4u]; /* 최소 45 필요 */

	pulse_auth_base64url_encode_unpadded(dst, sizeof(dst), src, sizeof(src));

	POINTERS_EQUAL(NULL, strchr(dst, '='));
}

TEST(PulseAuthBase64urlEncodeUnpadded, ShouldUseBase64UrlAlphabet)
{
	/*
	 * Verify '-' and '_' are used rather than '+' and '/'.
	 * src = { 0xFB, 0xFF, ... } encodes to a value that would contain
	 * '+' or '/' in standard base64.
	 */
	static const uint8_t src[PULSE_AUTH_RAW_LEN] = {
		0xFB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
		0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
		0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
		0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	};
	char dst[PULSE_AUTH_PROOF_B64_LEN + 4u]; /* 세그폴트 방지를 위한 충분한 크기 */

	pulse_auth_base64url_encode_unpadded(dst, sizeof(dst), src, sizeof(src));

	POINTERS_EQUAL(NULL, strchr(dst, '+'));
	POINTERS_EQUAL(NULL, strchr(dst, '/'));
}

/* ──────────────────────────────────────────────────────────────
 * pulse_auth_format_u64
 * ────────────────────────────────────────────────────────────── */
TEST_GROUP(PulseAuthFormatU64) {};

TEST(PulseAuthFormatU64, ShouldFormatZeroAsOneCharString)
{
	char dst[PULSE_AUTH_TIMESTAMP_BUFSIZE];

	CHECK_EQUAL(1, pulse_auth_format_u64(dst, sizeof(dst), 0u));
	STRCMP_EQUAL("0", dst);
}

TEST(PulseAuthFormatU64, ShouldFormatTypicalUnixTimestamp)
{
	char dst[PULSE_AUTH_TIMESTAMP_BUFSIZE];

	CHECK_EQUAL(10, pulse_auth_format_u64(dst, sizeof(dst), 1700000000u));
	STRCMP_EQUAL("1700000000", dst);
}

TEST(PulseAuthFormatU64, ShouldFormatUint64Max)
{
	char dst[PULSE_AUTH_TIMESTAMP_BUFSIZE];

	/* UINT64_MAX = 18446744073709551615 (20 chars) */
	int len = pulse_auth_format_u64(dst, sizeof(dst), UINT64_MAX);

	CHECK_EQUAL(20, len);
	STRCMP_EQUAL("18446744073709551615", dst);
}

TEST(PulseAuthFormatU64, ShouldReturnMinusOneWhenBufferIsTooSmall)
{
	char dst[3];

	CHECK_EQUAL(-1, pulse_auth_format_u64(dst, sizeof(dst), 1000u));
}

TEST(PulseAuthFormatU64, ShouldNotProduceLeadingZero)
{
	char dst[PULSE_AUTH_TIMESTAMP_BUFSIZE];

	pulse_auth_format_u64(dst, sizeof(dst), 42u);

	CHECK_EQUAL('4', dst[0]);
}

/* ──────────────────────────────────────────────────────────────
 * pulse_auth_build_https_proof_input
 *
 * Canonicalization (docs/device_auth.md §6):
 *   "PULSE-HTTPS-PSK-V1\n"
 *   || "POST\n"
 *   || PULSE_INGEST_HOST "\n"
 *   || PULSE_INGEST_PATH "\n"
 *   || PULSE_HTTPS_CONTENT_TYPE "\n"
 *   || timestamp "\n"
 *   || nonce
 * ────────────────────────────────────────────────────────────── */
TEST_GROUP(PulseAuthBuildHttpsProofInput) {};

TEST(PulseAuthBuildHttpsProofInput, ShouldBuildCorrectCanonicalVector)
{
	/*
	 * Fixed test vector:
	 *   timestamp = "1700000000"
	 *   nonce     = "AAAAAAAAAAAAAAAAAAAAAA"  (22-char base64url zero nonce)
	 *
	 * Expected proof_input:
	 *   "PULSE-HTTPS-PSK-V1\nPOST\nrx.pulse.libmcu.org\n/v1\n"
	 *   "application/cbor\n1700000000\nAAAAAAAAAAAAAAAAAAAAA"
	 */
	static const char timestamp[] = "1700000000";
	static const char nonce[] = "AAAAAAAAAAAAAAAAAAAAAA";
	static const char expected[] =
		"PULSE-HTTPS-PSK-V1\n"
		"POST\n"
		"rx.pulse.libmcu.org\n"
		"/v1\n"
		"application/cbor\n"
		"1700000000\n"
		"AAAAAAAAAAAAAAAAAAAAAA";
	char buf[PULSE_AUTH_PROOF_INPUT_BUFSIZE];

	int len = pulse_auth_build_https_proof_input(buf, sizeof(buf),
			timestamp, nonce);

	CHECK_EQUAL((int)(sizeof(expected) - 1u), len);
	STRCMP_EQUAL(expected, buf);
}

TEST(PulseAuthBuildHttpsProofInput, ShouldReturnLengthWithoutNullTerminator)
{
	static const char timestamp[] = "1";
	static const char nonce[] = "A";
	char buf[PULSE_AUTH_PROOF_INPUT_BUFSIZE];

	int len = pulse_auth_build_https_proof_input(buf, sizeof(buf),
			timestamp, nonce);

	CHECK_TRUE(len > 0);
	CHECK_EQUAL(len, (int)strlen(buf));
}

TEST(PulseAuthBuildHttpsProofInput, ShouldReturnMinusOneWhenDstIsNull)
{
	CHECK_EQUAL(-1, pulse_auth_build_https_proof_input(NULL, 128u,
				"1700000000", "AAAAAAAAAAAAAAAAAAAAAA"));
}

TEST(PulseAuthBuildHttpsProofInput, ShouldReturnMinusOneWhenTimestampIsNull)
{
	char buf[PULSE_AUTH_PROOF_INPUT_BUFSIZE];

	CHECK_EQUAL(-1, pulse_auth_build_https_proof_input(buf, sizeof(buf),
				NULL, "AAAAAAAAAAAAAAAAAAAAAA"));
}

TEST(PulseAuthBuildHttpsProofInput, ShouldReturnMinusOneWhenNonceIsNull)
{
	char buf[PULSE_AUTH_PROOF_INPUT_BUFSIZE];

	CHECK_EQUAL(-1, pulse_auth_build_https_proof_input(buf, sizeof(buf),
				"1700000000", NULL));
}

TEST(PulseAuthBuildHttpsProofInput, ShouldReturnMinusOneWhenBufferIsTooSmall)
{
	char buf[10];

	CHECK_EQUAL(-1, pulse_auth_build_https_proof_input(buf, sizeof(buf),
				"1700000000", "AAAAAAAAAAAAAAAAAAAAAA"));
}

TEST(PulseAuthBuildHttpsProofInput, ShouldNotContainSchemeInOutput)
{
	char buf[PULSE_AUTH_PROOF_INPUT_BUFSIZE];

	pulse_auth_build_https_proof_input(buf, sizeof(buf),
			"1700000000", "AAAAAAAAAAAAAAAAAAAAAA");

	POINTERS_EQUAL(NULL, strstr(buf, "https://"));
}

TEST(PulseAuthBuildHttpsProofInput, ShouldNotContainRequestBodyInOutput)
{
	/*
	 * docs/device_auth.md §6 계약:
	 * proof_input에는 request body를 포함하지 않음. 마지막 줄 구분자는 nonce 앞의
	 * '\n' 이고 nonce 다음에 추가 '\n'이 없음.
	 */
	static const char nonce[] = "AAAAAAAAAAAAAAAAAAAAAA";
	char buf[PULSE_AUTH_PROOF_INPUT_BUFSIZE];

	int len = pulse_auth_build_https_proof_input(buf, sizeof(buf),
			"1", nonce);

	/* 마지막 문자가 nonce 마지막 글자여야 함 — '\n'으로 끝나지 않음 */
	CHECK_TRUE(len > 0);
	CHECK_EQUAL(nonce[sizeof(nonce) - 2u], buf[len - 1]);
}

TEST(PulseAuthBuildHttpsProofInput, ShouldContainExactlyFixedPrefixComponents)
{
	char buf[PULSE_AUTH_PROOF_INPUT_BUFSIZE];

	pulse_auth_build_https_proof_input(buf, sizeof(buf),
			"1700000000", "AAAAAAAAAAAAAAAAAAAAAA");

	/* prefix 구성요소 순서 검증 */
	CHECK_TRUE(strncmp(buf, "PULSE-HTTPS-PSK-V1\n", 19u) == 0);
	CHECK_TRUE(strstr(buf, "\nPOST\n") != NULL);
	CHECK_TRUE(strstr(buf, "\n" PULSE_INGEST_HOST "\n") != NULL);
	CHECK_TRUE(strstr(buf, "\n" PULSE_INGEST_PATH "\n") != NULL);
	CHECK_TRUE(strstr(buf, "\n" PULSE_HTTPS_CONTENT_TYPE "\n") != NULL);
}
