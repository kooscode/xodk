// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The older ciphers that protocols and file formats of the console's time name: DES and triple DES (FIPS 46-3) over
// whole blocks, in ECB or CBC mode, and the RC4 stream cipher. All three are broken or weak by today's measure: use
// them where a protocol or a format names them, and TLS (<xodk/network/tls.hpp>) for anything new. Mbed TLS's DES
// inside, its names private. The C API is <xodk/crypto/cipher.h>.
//
//     std::array<std::byte, 24> key = ...;
//     std::array<std::byte, 8> start = ...;
//     if (!cipher::EncryptBlocks(cipher::BlockCipher::TRIPLE_DES, key, start, message, message))
//         return;
//
// Built for the PC as well, for the host tests.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace xodk::crypto::cipher {

// --- DES and triple DES

enum class BlockCipher : uint8_t {
    DES,         // a key of 8 bytes (56 bits used: each byte's lowest bit is a parity bit, which is ignored)
    TRIPLE_DES,  // a key of 24 bytes: three DES keys, encrypt-decrypt-encrypt
};

inline constexpr size_t DES_BLOCK_BYTES = 8;
inline constexpr size_t DES_KEY_BYTES = 8;
inline constexpr size_t TRIPLE_DES_KEY_BYTES = 24;

// Encrypts input into output, block by block. start empty: ECB mode (each block by itself); start of 8 bytes: CBC mode
// with it as the initialization vector. input is a whole number of 8-byte blocks (the caller pads) and output at
// least as long; they may be the same buffer. False, with output untouched, when a size is wrong.
[[nodiscard]] bool EncryptBlocks(BlockCipher cipher, std::span<const std::byte> key, std::span<const std::byte> start,
                                 std::span<const std::byte> input, std::span<std::byte> output);

// Decrypts what EncryptBlocks made with the same cipher, key and start.
[[nodiscard]] bool DecryptBlocks(BlockCipher cipher, std::span<const std::byte> key, std::span<const std::byte> start,
                                 std::span<const std::byte> input, std::span<std::byte> output);

// Sets DES odd parity on every byte of key (FIPS 46-3: the lowest bit of each byte makes its count of one bits odd), as
// protocols that derive a DES or triple DES key from a hash write it. The ciphers above ignore the parity bits.
void SetDESOddParity(std::span<std::byte> key);

// --- RC4

// An RC4 key stream from a key of 1 to 256 bytes (longer: the first 256 count; empty: as one zero byte). Process
// carries on where the last call ended, so a message may come in pieces; encrypting and decrypting are the same
// operation. Copies and moves (it holds no pointers).
class RC4Stream {
public:
    explicit RC4Stream(std::span<const std::byte> key);

    // XORs input with the next bytes of the key stream into output, which is at least as long and may be the same
    // buffer.
    void Process(std::span<const std::byte> input, std::span<std::byte> output);

private:
    std::array<uint8_t, 256> permutation;
    uint8_t first = 0;
    uint8_t second = 0;
};

}  // namespace xodk::crypto::cipher
