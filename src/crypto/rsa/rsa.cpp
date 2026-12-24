// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The RSA public-key operations of <xodk/crypto/rsa.hpp> on Mbed TLS's (third_party/mbedtls/library/rsa.c for the
// paddings, pkparse.c for the key encodings).

#include <xodk/crypto/rsa.hpp>

#include "crypto/rsa/platform.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

#include <mbedtls/asn1.h>
#include <mbedtls/bignum.h>
#include <mbedtls/md.h>
#include <mbedtls/pem.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/threading.h>

namespace xodk::crypto::rsa {

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::NO_KEY:
        return "no key is loaded";
    case Result::INVALID_KEY:
        return "not an RSA public key that could be read";
    case Result::INVALID_ARGUMENT:
        return "the digest is not the length of its hash";
    case Result::MESSAGE_TOO_LONG:
        return "the message is too long for the key";
    case Result::BUFFER_TOO_SMALL:
        return "the output is shorter than the key's modulus";
    case Result::SIGNATURE_INVALID:
        return "the signature is not valid";
    case Result::NO_RANDOMNESS:
        return "the random generator could not be seeded";
    case Result::OUT_OF_MEMORY:
        return "out of memory";
    case Result::OPERATION_FAILED:
        return "the operation failed";
    }
    return "unknown result";
}

// --- Public keys

namespace {

// What PEM text of a key holds in front of the key, and DER does not.
constexpr std::string_view PEM_START = "-----BEGIN";
// PKCS #1 v1.5 encryption padding: 0x00, 0x02, at least eight random bytes and 0x00 in front of the message.
constexpr size_t PKCS1_PADDING_BYTES = 11;
// OAEP's bytes besides the message and two digests: the leading 0x00 and the 0x01 in front of the message.
constexpr size_t OAEP_FIXED_BYTES = 2;

mbedtls_rsa_context *ContextOf(void *context)
{
    return static_cast<mbedtls_rsa_context *>(context);
}

const unsigned char *DataOf(std::span<const std::byte> bytes)
{
    return reinterpret_cast<const unsigned char *>(bytes.data());
}

mbedtls_md_type_t TypeOf(Hash hash)
{
    return hash == Hash::SHA1 ? MBEDTLS_MD_SHA1 : MBEDTLS_MD_SHA256;
}

size_t DigestBytesOf(Hash hash)
{
    return mbedtls_md_get_size_from_type(TypeOf(hash));
}

// A new, empty Mbed TLS key; null when there is no memory.
mbedtls_rsa_context *CreateContext()
{
    // Before the first key: mbedtls_rsa_init starts the key's mutex.
    StartMutexes();
    auto *created = new (std::nothrow) mbedtls_rsa_context;
    if (created != nullptr)
        mbedtls_rsa_init(created);
    return created;
}

void DestroyContext(void *context)
{
    if (context == nullptr)
        return;
    mbedtls_rsa_free(ContextOf(context));
    delete ContextOf(context);
}

// Mbed TLS's error codes are a module's code in bits 7 to 14 plus, when a lower layer failed, that layer's code in
// bits 0 to 6 (third_party/mbedtls/include/mbedtls/error.h).
constexpr int HIGH_LEVEL_ERROR_MASK = 0x7F80;
constexpr int LOW_LEVEL_ERROR_MASK = 0x007F;

// Whether a failure of Mbed TLS was a failed allocation in one of the layers RSA and the key encodings run on.
bool IsAllocationFailure(int error)
{
    int highLevel = -(-error & HIGH_LEVEL_ERROR_MASK);
    int lowLevel = -(-error & LOW_LEVEL_ERROR_MASK);
    return lowLevel == MBEDTLS_ERR_MPI_ALLOC_FAILED || lowLevel == MBEDTLS_ERR_ASN1_ALLOC_FAILED || highLevel == MBEDTLS_ERR_PK_ALLOC_FAILED ||
           highLevel == MBEDTLS_ERR_PEM_ALLOC_FAILED || highLevel == MBEDTLS_ERR_MD_ALLOC_FAILED;
}

// The key in created when Mbed TLS accepts it as a public key of at most MAXIMUM_MODULUS_BYTES; frees it otherwise.
Result FinishLoad(mbedtls_rsa_context *created, int error, void **context)
{
    if (error == 0)
        error = mbedtls_rsa_check_pubkey(created);
    if (error == 0 && mbedtls_rsa_get_len(created) <= MAXIMUM_MODULUS_BYTES) {
        *context = created;
        return Result::SUCCESS;
    }
    DestroyContext(created);
    return IsAllocationFailure(error) ? Result::OUT_OF_MEMORY : Result::INVALID_KEY;
}

// Mbed TLS's f_rng on the SDK's generator; context is a bool that is set when the generator gave nothing.
int FillRandom(void *context, unsigned char *output, size_t length)
{
    if (FillRandomBytes(std::span(reinterpret_cast<std::byte *>(output), length)))
        return 0;
    *static_cast<bool *>(context) = true;
    return MBEDTLS_ERR_RSA_RNG_FAILED;
}

// What a failed encryption reports.
Result DescribeEncryptionFailure(int error, bool randomFailed)
{
    if (randomFailed)
        return Result::NO_RANDOMNESS;
    return IsAllocationFailure(error) ? Result::OUT_OF_MEMORY : Result::OPERATION_FAILED;
}

// What a verification reports: Mbed TLS's failures other than those of memory and of its mutexes say that the
// signature is not the key's (a number not below the modulus, wrong padding, another digest).
Result DescribeVerification(int error)
{
    if (error == 0)
        return Result::SUCCESS;
    if (IsAllocationFailure(error))
        return Result::OUT_OF_MEMORY;
    if (error == MBEDTLS_ERR_THREADING_MUTEX_ERROR || error == MBEDTLS_ERR_THREADING_BAD_INPUT_DATA)
        return Result::OPERATION_FAILED;
    return Result::SIGNATURE_INVALID;
}

}  // namespace

PublicKey::~PublicKey()
{
    DestroyContext(context);
}

PublicKey::PublicKey(PublicKey &&other) noexcept : context(std::exchange(other.context, nullptr)) {}

PublicKey &PublicKey::operator=(PublicKey &&other) noexcept
{
    if (this != &other) {
        DestroyContext(context);
        context = std::exchange(other.context, nullptr);
    }
    return *this;
}

Result PublicKey::Load(std::span<const std::byte> encoded)
{
    DestroyContext(std::exchange(context, nullptr));
    // Mbed TLS takes PEM text only with its terminating zero, counted in the length, and DER without one.
    while (!encoded.empty() && encoded.back() == std::byte{0})
        encoded = encoded.first(encoded.size() - 1);
    if (encoded.empty())
        return Result::INVALID_KEY;
    std::string_view text(reinterpret_cast<const char *>(encoded.data()), encoded.size());
    std::unique_ptr<unsigned char[]> terminated;
    const unsigned char *data = DataOf(encoded);
    size_t size = encoded.size();
    if (text.find(PEM_START) != std::string_view::npos) {
        terminated.reset(new (std::nothrow) unsigned char[size + 1]);
        if (terminated == nullptr)
            return Result::OUT_OF_MEMORY;
        std::memcpy(terminated.get(), data, size);
        terminated[size] = 0;
        data = terminated.get();
        size++;
    }
    mbedtls_rsa_context *created = CreateContext();
    if (created == nullptr)
        return Result::OUT_OF_MEMORY;
    mbedtls_pk_context parsed;
    mbedtls_pk_init(&parsed);
    int error = mbedtls_pk_parse_public_key(&parsed, data, size);
    if (error == 0 && mbedtls_pk_get_type(&parsed) != MBEDTLS_PK_RSA)
        error = MBEDTLS_ERR_PK_TYPE_MISMATCH;
    if (error == 0)
        error = mbedtls_rsa_copy(created, mbedtls_pk_rsa(parsed));
    mbedtls_pk_free(&parsed);
    return FinishLoad(created, error, &context);
}

Result PublicKey::LoadNumbers(std::span<const std::byte> modulus, std::span<const std::byte> exponent)
{
    DestroyContext(std::exchange(context, nullptr));
    mbedtls_rsa_context *created = CreateContext();
    if (created == nullptr)
        return Result::OUT_OF_MEMORY;
    int error = mbedtls_rsa_import_raw(created, DataOf(modulus), modulus.size(), nullptr, 0, nullptr, 0, nullptr, 0, DataOf(exponent),
                                       exponent.size());
    if (error == 0)
        error = mbedtls_rsa_complete(created);
    return FinishLoad(created, error, &context);
}

bool PublicKey::IsLoaded() const
{
    return context != nullptr;
}

size_t PublicKey::GetModulusBytes() const
{
    return context == nullptr ? 0 : mbedtls_rsa_get_len(ContextOf(context));
}

// --- Encryption

size_t PublicKey::GetMaximumOAEPMessageBytes(Hash hash) const
{
    size_t padding = 2 * DigestBytesOf(hash) + OAEP_FIXED_BYTES;
    size_t modulusBytes = GetModulusBytes();
    return modulusBytes > padding ? modulusBytes - padding : 0;
}

size_t PublicKey::GetMaximumPKCS1MessageBytes() const
{
    size_t modulusBytes = GetModulusBytes();
    return modulusBytes > PKCS1_PADDING_BYTES ? modulusBytes - PKCS1_PADDING_BYTES : 0;
}

Result PublicKey::EncryptOAEP(Hash hash, std::span<const std::byte> label, std::span<const std::byte> message, std::span<std::byte> output,
                              size_t *written)
{
    *written = 0;
    if (context == nullptr)
        return Result::NO_KEY;
    // An empty message fits a key that has room for the padding alone.
    if (GetModulusBytes() < 2 * DigestBytesOf(hash) + OAEP_FIXED_BYTES || message.size() > GetMaximumOAEPMessageBytes(hash))
        return Result::MESSAGE_TOO_LONG;
    if (output.size() < GetModulusBytes())
        return Result::BUFFER_TOO_SMALL;
    mbedtls_rsa_context *key = ContextOf(context);
    bool randomFailed = false;
    int error = mbedtls_rsa_set_padding(key, MBEDTLS_RSA_PKCS_V21, TypeOf(hash));
    if (error == 0) {
        error = mbedtls_rsa_rsaes_oaep_encrypt(key, FillRandom, &randomFailed, DataOf(label), label.size(), message.size(), DataOf(message),
                                               reinterpret_cast<unsigned char *>(output.data()));
    }
    if (error != 0)
        return DescribeEncryptionFailure(error, randomFailed);
    *written = GetModulusBytes();
    return Result::SUCCESS;
}

Result PublicKey::EncryptPKCS1(std::span<const std::byte> message, std::span<std::byte> output, size_t *written)
{
    *written = 0;
    if (context == nullptr)
        return Result::NO_KEY;
    if (GetModulusBytes() < PKCS1_PADDING_BYTES || message.size() > GetMaximumPKCS1MessageBytes())
        return Result::MESSAGE_TOO_LONG;
    if (output.size() < GetModulusBytes())
        return Result::BUFFER_TOO_SMALL;
    bool randomFailed = false;
    int error = mbedtls_rsa_rsaes_pkcs1_v15_encrypt(ContextOf(context), FillRandom, &randomFailed, message.size(), DataOf(message),
                                                    reinterpret_cast<unsigned char *>(output.data()));
    if (error != 0)
        return DescribeEncryptionFailure(error, randomFailed);
    *written = GetModulusBytes();
    return Result::SUCCESS;
}

// --- Signature verification

Result PublicKey::VerifyPKCS1(Hash hash, std::span<const std::byte> digest, std::span<const std::byte> signature)
{
    if (context == nullptr)
        return Result::NO_KEY;
    if (digest.size() != DigestBytesOf(hash))
        return Result::INVALID_ARGUMENT;
    if (signature.size() != GetModulusBytes())
        return Result::SIGNATURE_INVALID;
    return DescribeVerification(mbedtls_rsa_rsassa_pkcs1_v15_verify(ContextOf(context), TypeOf(hash), static_cast<unsigned int>(digest.size()),
                                                                    DataOf(digest), DataOf(signature)));
}

Result PublicKey::VerifyPSS(Hash hash, std::span<const std::byte> digest, std::span<const std::byte> signature)
{
    if (context == nullptr)
        return Result::NO_KEY;
    if (digest.size() != DigestBytesOf(hash))
        return Result::INVALID_ARGUMENT;
    if (signature.size() != GetModulusBytes())
        return Result::SIGNATURE_INVALID;
    return DescribeVerification(mbedtls_rsa_rsassa_pss_verify_ext(ContextOf(context), TypeOf(hash), static_cast<unsigned int>(digest.size()),
                                                                  DataOf(digest), TypeOf(hash), MBEDTLS_RSA_SALT_LEN_ANY, DataOf(signature)));
}

}  // namespace xodk::crypto::rsa
