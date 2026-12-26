// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of RSA (<xodk/crypto/rsa.h>): each function is one call into its C++ twin (docs/cpp_style.md section 8).

#include <new>
#include <span>
#include <xodk/crypto/rsa.h>
#include <xodk/crypto/rsa.hpp>

using namespace xodk::crypto;

struct xodk_rsa_public_key : rsa::PublicKey {};

static_assert(XODK_RSA_OPERATION_FAILED == static_cast<int>(rsa::Result::OPERATION_FAILED));
static_assert(XODK_RSA_HASH_SHA1 == static_cast<int>(rsa::Hash::SHA1));
static_assert(XODK_RSA_MAXIMUM_MODULUS_BYTES == rsa::MAXIMUM_MODULUS_BYTES);

namespace {

std::span<const std::byte> BytesOf(const void *data, size_t size)
{
    return std::span(static_cast<const std::byte *>(data), size);
}

}  // namespace

extern "C" const char *xodk_rsa_describe_result(xodk_rsa_result result)
{
    return rsa::DescribeResult(static_cast<rsa::Result>(result));
}

extern "C" xodk_rsa_public_key *xodk_rsa_public_key_create(void)
{
    return new (std::nothrow) xodk_rsa_public_key;
}

extern "C" void xodk_rsa_public_key_destroy(xodk_rsa_public_key *key)
{
    delete key;
}

extern "C" xodk_rsa_result xodk_rsa_public_key_load(xodk_rsa_public_key *key, const void *encoded, size_t size)
{
    return static_cast<xodk_rsa_result>(key->Load(BytesOf(encoded, size)));
}

extern "C" xodk_rsa_result xodk_rsa_public_key_load_numbers(xodk_rsa_public_key *key, const void *modulus, size_t modulus_size,
                                                            const void *exponent, size_t exponent_size)
{
    return static_cast<xodk_rsa_result>(key->LoadNumbers(BytesOf(modulus, modulus_size), BytesOf(exponent, exponent_size)));
}

extern "C" bool xodk_rsa_public_key_is_loaded(const xodk_rsa_public_key *key)
{
    return key->IsLoaded();
}

extern "C" size_t xodk_rsa_public_key_get_modulus_bytes(const xodk_rsa_public_key *key)
{
    return key->GetModulusBytes();
}

extern "C" size_t xodk_rsa_public_key_get_maximum_oaep_message_bytes(const xodk_rsa_public_key *key, xodk_rsa_hash hash)
{
    return key->GetMaximumOAEPMessageBytes(static_cast<rsa::Hash>(hash));
}

extern "C" size_t xodk_rsa_public_key_get_maximum_pkcs1_message_bytes(const xodk_rsa_public_key *key)
{
    return key->GetMaximumPKCS1MessageBytes();
}

extern "C" xodk_rsa_result xodk_rsa_public_key_encrypt_oaep(xodk_rsa_public_key *key, xodk_rsa_hash hash, const void *label, size_t label_size,
                                                            const void *message, size_t message_size, void *output, size_t output_size,
                                                            size_t *written)
{
    return static_cast<xodk_rsa_result>(key->EncryptOAEP(static_cast<rsa::Hash>(hash), BytesOf(label, label_size), BytesOf(message, message_size),
                                                         std::span(static_cast<std::byte *>(output), output_size), written));
}

extern "C" xodk_rsa_result xodk_rsa_public_key_encrypt_pkcs1(xodk_rsa_public_key *key, const void *message, size_t message_size, void *output,
                                                             size_t output_size, size_t *written)
{
    return static_cast<xodk_rsa_result>(
        key->EncryptPKCS1(BytesOf(message, message_size), std::span(static_cast<std::byte *>(output), output_size), written));
}

extern "C" xodk_rsa_result xodk_rsa_public_key_verify_pkcs1(xodk_rsa_public_key *key, xodk_rsa_hash hash, const void *digest, size_t digest_size,
                                                            const void *signature, size_t signature_size)
{
    return static_cast<xodk_rsa_result>(
        key->VerifyPKCS1(static_cast<rsa::Hash>(hash), BytesOf(digest, digest_size), BytesOf(signature, signature_size)));
}

extern "C" xodk_rsa_result xodk_rsa_public_key_verify_pss(xodk_rsa_public_key *key, xodk_rsa_hash hash, const void *digest, size_t digest_size,
                                                          const void *signature, size_t signature_size)
{
    return static_cast<xodk_rsa_result>(
        key->VerifyPSS(static_cast<rsa::Hash>(hash), BytesOf(digest, digest_size), BytesOf(signature, signature_size)));
}
