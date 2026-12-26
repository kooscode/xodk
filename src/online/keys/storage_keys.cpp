// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The keys that protect what the console stores for signing in (online/keys/keys.h): the triple DES key derived from
// what a stored key is bound to, and the stored key's two blocks through triple DES in CBC mode. The fixed values are
// part of the storage format: a record the retail dashboard wrote reads only with them.

#include "online/keys/keys.h"

#include <cstring>
#include <xodk/crypto/cipher.hpp>
#include <xodk/crypto/hash.hpp>

namespace xodk::online::keys {

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::WRONG_SIZE:
        return "wrong buffer size";
    case Result::NOT_A_SECTOR:
        return "not a configuration sector";
    case Result::BAD_CHECKSUM:
        return "sector checksum mismatch";
    case Result::BAD_SIGNATURE:
        return "signature mismatch";
    case Result::INVALID_FIELD:
        return "invalid field";
    case Result::READ_FAILED:
        return "sector read failed";
    case Result::WRITE_FAILED:
        return "sector write failed";
    }
    return "unknown";
}

// --- Stored keys

const CipherVector FIXED_CIPHER_VECTOR = {std::byte{0x7B}, std::byte{0x35}, std::byte{0xA8}, std::byte{0xB7},
                                          std::byte{0x27}, std::byte{0xED}, std::byte{0x43}, std::byte{0x7A}};

namespace {

// The HMAC keys of the two halves of a storage cipher key.
constexpr std::array<uint8_t, KEY_BYTES> CIPHER_KEY_FIRST_PART = {0x2B, 0xB8, 0xD9, 0xEF, 0xD2, 0x04, 0x6D, 0x9D,
                                                                  0x1F, 0x39, 0xB1, 0x5B, 0x46, 0x58, 0x01, 0xD7};
constexpr std::array<uint8_t, KEY_BYTES> CIPHER_KEY_SECOND_PART = {0x1E, 0x05, 0xD7, 0x3A, 0xA4, 0x20, 0x6A, 0x7B,
                                                                   0xA0, 0x5B, 0xCD, 0xDF, 0xAD, 0x26, 0xD3, 0xDE};

// How many bytes of the first HMAC start the cipher key; the second HMAC fills the rest.
constexpr size_t FIRST_PART_BYTES = 4;

}  // namespace

std::array<std::byte, STORAGE_CIPHER_KEY_BYTES> DeriveStorageCipherKey(std::span<const std::byte, KEY_BYTES> boundTo)
{
    crypto::hash::SHA1Digest first = crypto::hash::ComputeHMACSHA1(std::as_bytes(std::span(CIPHER_KEY_FIRST_PART)), boundTo);
    crypto::hash::SHA1Digest second = crypto::hash::ComputeHMACSHA1(std::as_bytes(std::span(CIPHER_KEY_SECOND_PART)), boundTo);
    std::array<std::byte, STORAGE_CIPHER_KEY_BYTES> key;
    std::memcpy(key.data(), first.data(), FIRST_PART_BYTES);
    std::memcpy(key.data() + FIRST_PART_BYTES, second.data(), second.size());
    crypto::cipher::SetDESOddParity(key);
    return key;
}

void EncryptStoredKey(std::span<const std::byte, KEY_BYTES> boundTo, const CipherVector &vector, std::span<std::byte, KEY_BYTES> key)
{
    std::array<std::byte, STORAGE_CIPHER_KEY_BYTES> cipherKey = DeriveStorageCipherKey(boundTo);
    // The sizes are fixed and right, so this cannot fail.
    static_cast<void>(crypto::cipher::EncryptBlocks(crypto::cipher::BlockCipher::TRIPLE_DES, cipherKey, vector, key, key));
}

void DecryptStoredKey(std::span<const std::byte, KEY_BYTES> boundTo, const CipherVector &vector, std::span<std::byte, KEY_BYTES> key)
{
    std::array<std::byte, STORAGE_CIPHER_KEY_BYTES> cipherKey = DeriveStorageCipherKey(boundTo);
    // The sizes are fixed and right, so this cannot fail.
    static_cast<void>(crypto::cipher::DecryptBlocks(crypto::cipher::BlockCipher::TRIPLE_DES, cipherKey, vector, key, key));
}

}  // namespace xodk::online::keys
