// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RSA with a public key (RFC 8017, PKCS #1 v2.2): encryption for the key's owner to decrypt, with OAEP or the older
// PKCS #1 v1.5 padding, and verification of a signature the key's owner made, PKCS #1 v1.5 or PSS, over a digest
// computed with <xodk/crypto/hash.hpp>. There are no private-key operations: no decryption, no signing and no key
// generation. Mbed TLS's RSA inside, its names private. The C API is <xodk/crypto/rsa.h>.
//
//     rsa::PublicKey key;
//     if (key.Load(serverKeyPem) != rsa::Result::SUCCESS)
//         return;
//     hash::SHA256Digest digest = hash::HashBytesSHA256(message);
//     if (key.VerifyPSS(rsa::Hash::SHA256, digest, signature) != rsa::Result::SUCCESS)
//         return;
//     std::array<std::byte, rsa::MAXIMUM_MODULUS_BYTES> sealed;
//     size_t sealedBytes = 0;
//     if (key.EncryptOAEP(rsa::Hash::SHA256, {}, sessionKey, sealed, &sealedBytes) != rsa::Result::SUCCESS)
//         return;
//
// Encryption takes its random bytes from the generator TLS uses (<xodk/network/tls.hpp>, "Randomness"), seeding it on
// first use. Built for the PC as well, for the host tests.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace xodk::crypto::rsa {

// --- Results

enum class Result : uint8_t {
    SUCCESS,
    NO_KEY,             // the key holds nothing: Load or LoadNumbers did not succeed on it
    INVALID_KEY,        // the bytes are not an RSA public key that could be read, or its modulus is too long
    INVALID_ARGUMENT,   // the digest is not the length of its hash
    MESSAGE_TOO_LONG,   // the message does not fit the key with this padding
    BUFFER_TOO_SMALL,   // the output is shorter than the key's modulus
    SIGNATURE_INVALID,  // the signature is not this key's over this digest
    NO_RANDOMNESS,      // the random generator could not be seeded
    OUT_OF_MEMORY,
    OPERATION_FAILED,   // Mbed TLS refused the operation for another reason
};

[[nodiscard]] const char *DescribeResult(Result result);

// --- Public keys

// The hash of a padding scheme: OAEP's over its label and in its mask, the one a signature's digest was computed with
// (and PSS's in its mask).
enum class Hash : uint8_t {
    SHA256,
    SHA1,  // for the protocols that name it
};

// The largest modulus, in bytes (4096 bits).
inline constexpr size_t MAXIMUM_MODULUS_BYTES = 512;

// An RSA public key and the operations on it. One thread at a time uses a key. Moves, does not copy.
class PublicKey {
public:
    PublicKey() = default;
    ~PublicKey();
    PublicKey(PublicKey &&other) noexcept;
    PublicKey &operator=(PublicKey &&other) noexcept;
    PublicKey(const PublicKey &) = delete;
    PublicKey &operator=(const PublicKey &) = delete;

    // Reads a key in any of its usual encodings: DER, as a SubjectPublicKeyInfo (X.509, what "openssl rsa -pubout"
    // writes) or as a PKCS #1 RSAPublicKey, or either of them as PEM text ("-----BEGIN PUBLIC KEY-----",
    // "-----BEGIN RSA PUBLIC KEY-----"), with or without a terminating zero. The key replaces the one held; on
    // failure the key holds nothing.
    [[nodiscard]] Result Load(std::span<const std::byte> encoded);

    // Takes a key as its two numbers, each as its bytes with the most significant first (leading zeros allowed).
    [[nodiscard]] Result LoadNumbers(std::span<const std::byte> modulus, std::span<const std::byte> exponent);

    [[nodiscard]] bool IsLoaded() const;

    // The modulus's length in bytes, which is also the length of a ciphertext and of a signature; 0 without a key.
    [[nodiscard]] size_t GetModulusBytes() const;

    // --- Encryption

    // The longest message each padding takes with this key: the modulus less 2 and twice the hash's digest for OAEP,
    // less 11 for PKCS #1 v1.5; 0 without a key or when the key is too short for the padding.
    [[nodiscard]] size_t GetMaximumOAEPMessageBytes(Hash hash) const;

    [[nodiscard]] size_t GetMaximumPKCS1MessageBytes() const;

    // Encrypts message with OAEP (RSAES-OAEP), hash over the label and in the mask (MGF1); an empty label is the usual
    // one. output gets GetModulusBytes bytes and written their count (0 on failure); output and message do not
    // overlap. Each call gives a different ciphertext.
    [[nodiscard]] Result EncryptOAEP(Hash hash, std::span<const std::byte> label, std::span<const std::byte> message, std::span<std::byte> output,
                                     size_t *written);

    // Encrypts message with PKCS #1 v1.5 padding (RSAES-PKCS1-v1_5), for the protocols that name it: OAEP for anything
    // new. output and written as for EncryptOAEP.
    [[nodiscard]] Result EncryptPKCS1(std::span<const std::byte> message, std::span<std::byte> output, size_t *written);

    // --- Signature verification

    // Whether signature is the key owner's PKCS #1 v1.5 signature (RSASSA-PKCS1-v1_5) over digest, the hash's digest
    // of the signed data: SUCCESS, or SIGNATURE_INVALID.
    [[nodiscard]] Result VerifyPKCS1(Hash hash, std::span<const std::byte> digest, std::span<const std::byte> signature);

    // The same for a PSS signature (RSASSA-PSS) with hash in its mask (MGF1) too and a salt of any length.
    [[nodiscard]] Result VerifyPSS(Hash hash, std::span<const std::byte> digest, std::span<const std::byte> signature);

private:
    // Mbed TLS's key (rsa.cpp); null without a key.
    void *context = nullptr;
};

}  // namespace xodk::crypto::rsa
