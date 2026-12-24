// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/crypto/hash.hpp>: SHA-256 of bytes, of a file, or of data that arrives in pieces, and its digest
// as hex text; SHA-1 and MD5 of bytes; HMAC over the three. Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_HASH_SHA256_DIGEST_BYTES 32
// A digest as hex text: 64 digits and the terminating zero.
#define XODK_HASH_SHA256_HEX_CHARACTERS 65

typedef enum xodk_hash_result {
    XODK_HASH_SUCCESS,
    XODK_HASH_FILE_NOT_FOUND,
    XODK_HASH_READ_FAILED,
} xodk_hash_result;

const char *xodk_hash_describe_result(xodk_hash_result result);

// --- SHA-256

// A SHA-256 hash fed in pieces; null when there is no memory. Free it with xodk_hash_sha256_destroy.
typedef struct xodk_hash_sha256 xodk_hash_sha256;

xodk_hash_sha256 *xodk_hash_sha256_create(void);
void xodk_hash_sha256_destroy(xodk_hash_sha256 *hash);
void xodk_hash_sha256_add_bytes(xodk_hash_sha256 *hash, const void *data, size_t size);
// The digest of everything added since the start (or the last finish); then starts over.
void xodk_hash_sha256_finish_digest(xodk_hash_sha256 *hash, uint8_t digest[XODK_HASH_SHA256_DIGEST_BYTES]);

void xodk_hash_bytes_sha256(const void *data, size_t size, uint8_t digest[XODK_HASH_SHA256_DIGEST_BYTES]);
xodk_hash_result xodk_hash_file_sha256(const char *path, uint8_t digest[XODK_HASH_SHA256_DIGEST_BYTES]);

// --- SHA-1 and MD5 (collisions are known for both: for formats and protocols that name them)

#define XODK_HASH_SHA1_DIGEST_BYTES 20
#define XODK_HASH_MD5_DIGEST_BYTES 16

void xodk_hash_bytes_sha1(const void *data, size_t size, uint8_t digest[XODK_HASH_SHA1_DIGEST_BYTES]);
void xodk_hash_bytes_md5(const void *data, size_t size, uint8_t digest[XODK_HASH_MD5_DIGEST_BYTES]);

// --- HMAC (RFC 2104) of data under a key of any length

void xodk_hash_compute_hmac_sha256(const void *key, size_t key_size, const void *data, size_t size, uint8_t digest[XODK_HASH_SHA256_DIGEST_BYTES]);
void xodk_hash_compute_hmac_sha1(const void *key, size_t key_size, const void *data, size_t size, uint8_t digest[XODK_HASH_SHA1_DIGEST_BYTES]);
void xodk_hash_compute_hmac_md5(const void *key, size_t key_size, const void *data, size_t size, uint8_t digest[XODK_HASH_MD5_DIGEST_BYTES]);

typedef enum xodk_hash_hmac_hash {
    XODK_HASH_HMAC_SHA256,
    XODK_HASH_HMAC_SHA1,
    XODK_HASH_HMAC_MD5,
} xodk_hash_hmac_hash;

// An HMAC fed in pieces; null when there is no memory. Free it with xodk_hash_hmac_destroy.
typedef struct xodk_hash_hmac xodk_hash_hmac;

xodk_hash_hmac *xodk_hash_hmac_create(xodk_hash_hmac_hash hash, const void *key, size_t key_size);
void xodk_hash_hmac_destroy(xodk_hash_hmac *stream);
void xodk_hash_hmac_add_bytes(xodk_hash_hmac *stream, const void *data, size_t size);
// Writes the HMAC of everything added since the start (or the last finish) into digest (32, 20 or 16 bytes for
// SHA-256, SHA-1 or MD5), then starts over under the same key.
void xodk_hash_hmac_finish_digest(xodk_hash_hmac *stream, uint8_t *digest);

// --- Digests as text

// text gets the digest as lower-case hex, zero-terminated.
void xodk_hash_format_digest_hex(const uint8_t digest[XODK_HASH_SHA256_DIGEST_BYTES], char text[XODK_HASH_SHA256_HEX_CHARACTERS]);
// Reads 64 hex digits, with or without "sha256:" in front; false when text is anything else.
bool xodk_hash_parse_digest_hex(const char *text, uint8_t digest[XODK_HASH_SHA256_DIGEST_BYTES]);

#ifdef __cplusplus
}
#endif
