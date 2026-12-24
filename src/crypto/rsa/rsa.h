// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/crypto/rsa.hpp>: RSA with a public key: OAEP and PKCS #1 v1.5 encryption, and verification of
// PKCS #1 v1.5 and PSS signatures over a digest of <xodk/crypto/hash.h>. There are no private-key operations. Each
// function calls its C++ twin; see the C++ header for what they do.

#pragma once

#include <stddef.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// The largest modulus, in bytes (4096 bits).
#define XODK_RSA_MAXIMUM_MODULUS_BYTES 512

typedef enum xodk_rsa_result {
    XODK_RSA_SUCCESS,
    XODK_RSA_NO_KEY,
    XODK_RSA_INVALID_KEY,
    XODK_RSA_INVALID_ARGUMENT,
    XODK_RSA_MESSAGE_TOO_LONG,
    XODK_RSA_BUFFER_TOO_SMALL,
    XODK_RSA_SIGNATURE_INVALID,
    XODK_RSA_NO_RANDOMNESS,
    XODK_RSA_OUT_OF_MEMORY,
    XODK_RSA_OPERATION_FAILED,
} xodk_rsa_result;

const char *xodk_rsa_describe_result(xodk_rsa_result result);

typedef enum xodk_rsa_hash {
    XODK_RSA_HASH_SHA256,
    XODK_RSA_HASH_SHA1,
} xodk_rsa_hash;

// --- Public keys

// An RSA public key, empty until a load succeeds; null when there is no memory. One thread at a time uses a key. Free
// it with xodk_rsa_public_key_destroy.
typedef struct xodk_rsa_public_key xodk_rsa_public_key;

xodk_rsa_public_key *xodk_rsa_public_key_create(void);
void xodk_rsa_public_key_destroy(xodk_rsa_public_key *key);
// Reads a key from DER (a SubjectPublicKeyInfo or a PKCS #1 RSAPublicKey) or from either as PEM text, with or without
// a terminating zero. On failure the key holds nothing.
xodk_rsa_result xodk_rsa_public_key_load(xodk_rsa_public_key *key, const void *encoded, size_t size);
// Takes a key as its two numbers, each most significant byte first.
xodk_rsa_result xodk_rsa_public_key_load_numbers(xodk_rsa_public_key *key, const void *modulus, size_t modulus_size, const void *exponent,
                                                 size_t exponent_size);
bool xodk_rsa_public_key_is_loaded(const xodk_rsa_public_key *key);
// The modulus's length in bytes, which is also the length of a ciphertext and of a signature; 0 without a key.
size_t xodk_rsa_public_key_get_modulus_bytes(const xodk_rsa_public_key *key);

// --- Encryption

// The longest message each padding takes with this key; 0 without a key.
size_t xodk_rsa_public_key_get_maximum_oaep_message_bytes(const xodk_rsa_public_key *key, xodk_rsa_hash hash);
size_t xodk_rsa_public_key_get_maximum_pkcs1_message_bytes(const xodk_rsa_public_key *key);
// Encrypts message with OAEP, hash over the label (label_size 0: none) and in the mask. output, which does not overlap
// message, gets the modulus's length in bytes and written their count (0 on failure).
xodk_rsa_result xodk_rsa_public_key_encrypt_oaep(xodk_rsa_public_key *key, xodk_rsa_hash hash, const void *label, size_t label_size,
                                                 const void *message, size_t message_size, void *output, size_t output_size, size_t *written);
// Encrypts message with PKCS #1 v1.5 padding, for the protocols that name it.
xodk_rsa_result xodk_rsa_public_key_encrypt_pkcs1(xodk_rsa_public_key *key, const void *message, size_t message_size, void *output,
                                                  size_t output_size, size_t *written);

// --- Signature verification

// XODK_RSA_SUCCESS when signature is the key owner's PKCS #1 v1.5 signature over digest (hash's digest of the signed
// data), XODK_RSA_SIGNATURE_INVALID when it is not.
xodk_rsa_result xodk_rsa_public_key_verify_pkcs1(xodk_rsa_public_key *key, xodk_rsa_hash hash, const void *digest, size_t digest_size,
                                                 const void *signature, size_t signature_size);
// The same for a PSS signature with hash in its mask too and a salt of any length.
xodk_rsa_result xodk_rsa_public_key_verify_pss(xodk_rsa_public_key *key, xodk_rsa_hash hash, const void *digest, size_t digest_size,
                                               const void *signature, size_t signature_size);

#ifdef __cplusplus
}
#endif
