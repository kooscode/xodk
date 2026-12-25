// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The ciphers of <xodk/crypto/cipher.hpp>: DES and triple DES on Mbed TLS's (third_party/mbedtls/library/des.c), and
// RC4 as its public description gives it (the key schedule, then one swap and one output byte a step).

#include <xodk/crypto/cipher.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <mbedtls/des.h>
#include <utility>

namespace xodk::crypto::cipher {

// --- DES and triple DES

namespace {

const unsigned char *BytesOf(std::span<const std::byte> data)
{
    return reinterpret_cast<const unsigned char *>(data.data());
}

// One block (ECB) or the whole run (CBC) through Mbed TLS's context of either cipher.
template <typename Context, typename CryptBlock, typename CryptChain>
void RunBlocks(Context *context, int mode, std::span<const std::byte> start, std::span<const std::byte> input, std::byte *output,
               CryptBlock cryptBlock, CryptChain cryptChain)
{
    auto *out = reinterpret_cast<unsigned char *>(output);
    if (!start.empty()) {
        unsigned char vector[DES_BLOCK_BYTES];
        std::memcpy(vector, start.data(), sizeof(vector));
        cryptChain(context, mode, input.size(), vector, BytesOf(input), out);
        return;
    }
    for (size_t offset = 0; offset < input.size(); offset += DES_BLOCK_BYTES)
        cryptBlock(context, BytesOf(input) + offset, out + offset);
}

bool CryptBlocks(BlockCipher cipher, bool encrypt, std::span<const std::byte> key, std::span<const std::byte> start,
                 std::span<const std::byte> input, std::span<std::byte> output)
{
    size_t keyBytes = cipher == BlockCipher::DES ? DES_KEY_BYTES : TRIPLE_DES_KEY_BYTES;
    bool sized = key.size() == keyBytes && (start.empty() || start.size() == DES_BLOCK_BYTES) && input.size() % DES_BLOCK_BYTES == 0 &&
                 output.size() >= input.size();
    if (!sized)
        return false;
    int mode = encrypt ? MBEDTLS_DES_ENCRYPT : MBEDTLS_DES_DECRYPT;
    if (cipher == BlockCipher::DES) {
        mbedtls_des_context context;
        mbedtls_des_init(&context);
        if (encrypt)
            mbedtls_des_setkey_enc(&context, BytesOf(key));
        else
            mbedtls_des_setkey_dec(&context, BytesOf(key));
        RunBlocks(&context, mode, start, input, output.data(), mbedtls_des_crypt_ecb, mbedtls_des_crypt_cbc);
        mbedtls_des_free(&context);
        return true;
    }
    mbedtls_des3_context context;
    mbedtls_des3_init(&context);
    if (encrypt)
        mbedtls_des3_set3key_enc(&context, BytesOf(key));
    else
        mbedtls_des3_set3key_dec(&context, BytesOf(key));
    RunBlocks(&context, mode, start, input, output.data(), mbedtls_des3_crypt_ecb, mbedtls_des3_crypt_cbc);
    mbedtls_des3_free(&context);
    return true;
}

}  // namespace

bool EncryptBlocks(BlockCipher cipher, std::span<const std::byte> key, std::span<const std::byte> start, std::span<const std::byte> input,
                   std::span<std::byte> output)
{
    return CryptBlocks(cipher, true, key, start, input, output);
}

bool DecryptBlocks(BlockCipher cipher, std::span<const std::byte> key, std::span<const std::byte> start, std::span<const std::byte> input,
                   std::span<std::byte> output)
{
    return CryptBlocks(cipher, false, key, start, input, output);
}

void SetDESOddParity(std::span<std::byte> key)
{
    for (std::byte &item : key) {
        auto upperBits = static_cast<uint8_t>(std::to_integer<uint8_t>(item) & 0xFE);
        bool odd = std::popcount(upperBits) % 2 == 1;
        item = static_cast<std::byte>(upperBits | (odd ? 0 : 1));
    }
}

// --- RC4

RC4Stream::RC4Stream(std::span<const std::byte> key)
{
    static constexpr std::byte ZERO_KEY[1] = {};
    if (key.empty())
        key = ZERO_KEY;
    key = key.first(std::min(key.size(), permutation.size()));
    for (size_t index = 0; index < permutation.size(); index++)
        permutation[index] = static_cast<uint8_t>(index);
    uint8_t other = 0;
    for (size_t index = 0; index < permutation.size(); index++) {
        other = static_cast<uint8_t>(other + permutation[index] + std::to_integer<uint8_t>(key[index % key.size()]));
        std::swap(permutation[index], permutation[other]);
    }
}

void RC4Stream::Process(std::span<const std::byte> input, std::span<std::byte> output)
{
    for (size_t index = 0; index < input.size(); index++) {
        first = static_cast<uint8_t>(first + 1);
        second = static_cast<uint8_t>(second + permutation[first]);
        std::swap(permutation[first], permutation[second]);
        uint8_t stream = permutation[static_cast<uint8_t>(permutation[first] + permutation[second])];
        output[index] = input[index] ^ static_cast<std::byte>(stream);
    }
}

}  // namespace xodk::crypto::cipher
