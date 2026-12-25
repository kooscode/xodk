// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// SHA-256 (FIPS 180-4) of bytes, of a file, or of data that arrives in pieces (a download, a file read in parts), with
// its digest as hex text the way release pages and checksum files write it; SHA-1 and MD5 of bytes for the formats and
// protocols that name them; and HMAC (RFC 2104) over the three. Mbed TLS's hashes inside, its names private. The C API
// is <xodk/crypto/hash.h>.
//
//     hash::SHA256Digest expected;
//     if (!hash::ParseDigestHex("sha256:9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08", &expected))
//         return;
//     hash::SHA256Digest digest;
//     if (hash::HashFileSHA256("E:\\XODK\\update.zip", &digest) == hash::Result::SUCCESS && digest == expected)
//         std::printf("update.zip is whole\n");
//
// Built for the PC as well, for the host tests.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace xodk::crypto::hash {

// --- Results

enum class Result : uint8_t {
    SUCCESS,
    FILE_NOT_FOUND,  // the file or its folder is not there
    READ_FAILED,     // the file is there but could not be read
};

[[nodiscard]] const char *DescribeResult(Result result);

// --- SHA-256

inline constexpr size_t SHA256_DIGEST_BYTES = 32;

using SHA256Digest = std::array<std::byte, SHA256_DIGEST_BYTES>;

// A SHA-256 hash fed in pieces: AddBytes as the data arrives, then FinishDigest. After FinishDigest it starts over, ready
// for new data. Copies and moves (it holds no pointers).
class SHA256Hash {
public:
    SHA256Hash();

    // Adds data to what the hash has seen.
    void AddBytes(std::span<const std::byte> data);

    // The digest of everything added since the start (or the last FinishDigest); then starts over.
    [[nodiscard]] SHA256Digest FinishDigest();

private:
    // Mbed TLS's SHA-256 state (mbedtls_sha256_context: a 64-byte block, the counts and the SHA-224 flag), held here so
    // the header needs none of Mbed TLS's; hash.cpp checks that it fits.
    static constexpr size_t STATE_BYTES = 112;
    alignas(8) std::array<std::byte, STATE_BYTES> state;
};

// The SHA-256 digest of data.
[[nodiscard]] SHA256Digest HashBytesSHA256(std::span<const std::byte> data);

[[nodiscard]] SHA256Digest HashBytesSHA256(std::string_view text);

// The SHA-256 digest of the whole file at path, read in pieces (any size; little memory).
[[nodiscard]] Result HashFileSHA256(const char *path, SHA256Digest *digest);

// --- SHA-1 and MD5

// Collisions are known for both: use them where a format or a protocol names them, and SHA-256 for anything new.
inline constexpr size_t SHA1_DIGEST_BYTES = 20;
inline constexpr size_t MD5_DIGEST_BYTES = 16;

using SHA1Digest = std::array<std::byte, SHA1_DIGEST_BYTES>;
using MD5Digest = std::array<std::byte, MD5_DIGEST_BYTES>;

// The SHA-1 digest (FIPS 180-4) of data.
[[nodiscard]] SHA1Digest HashBytesSHA1(std::span<const std::byte> data);

// The MD5 digest (RFC 1321) of data.
[[nodiscard]] MD5Digest HashBytesMD5(std::span<const std::byte> data);

// --- HMAC

// The HMAC (RFC 2104) of data under key, over each hash: what a receiver who holds the same key computes to check that
// the data came from a holder of the key and was not changed. A key of any length.
[[nodiscard]] SHA256Digest ComputeHMACSHA256(std::span<const std::byte> key, std::span<const std::byte> data);

[[nodiscard]] SHA1Digest ComputeHMACSHA1(std::span<const std::byte> key, std::span<const std::byte> data);

[[nodiscard]] MD5Digest ComputeHMACMD5(std::span<const std::byte> key, std::span<const std::byte> data);

enum class HMACHash : uint8_t {
    SHA256,
    SHA1,
    MD5,
};

// The digest's length for each hash: 32, 20 or 16 bytes.
[[nodiscard]] size_t GetDigestBytes(HMACHash hash);

// An HMAC fed in pieces: AddBytes as the data arrives, then FinishDigest; after it the stream starts over under the
// same key. It holds its state in place and takes no memory from the heap, so one may be made for every packet. Moves
// and does not copy: it holds what the key hashes to.
class HMACStream {
public:
    HMACStream(HMACHash hash, std::span<const std::byte> key);
    ~HMACStream();
    HMACStream(HMACStream &&other) noexcept;
    HMACStream &operator=(HMACStream &&other) noexcept;
    HMACStream(const HMACStream &) = delete;
    HMACStream &operator=(const HMACStream &) = delete;

    void AddBytes(std::span<const std::byte> data);

    // Writes the HMAC of everything added since the start (or the last FinishDigest) into digest, which holds at least
    // GetDigestBytes of the stream's hash; false, writing nothing, when it is shorter.
    [[nodiscard]] bool FinishDigest(std::span<std::byte> digest);

private:
    // One of Mbed TLS's hash states (the largest is SHA-256's: a 64-byte block, the counts and the SHA-224 flag), held
    // here so the header needs none of Mbed TLS's; hash.cpp checks that each fits.
    static constexpr size_t STATE_BYTES = 112;
    // The block all three hashes work in, which the key is padded to.
    static constexpr size_t BLOCK_BYTES = 64;
    using State = std::array<std::byte, STATE_BYTES>;

    HMACHash hash;
    alignas(8) State keyedState;                   // the hash after the key's inner pad: where every message starts
    alignas(8) State runningState;                 // the hash of the inner pad and the message so far
    std::array<std::byte, BLOCK_BYTES> outerPad;   // the key's outer pad
};

// --- Digests as text

// The digest as lower-case hex: 64 characters for SHA-256.
[[nodiscard]] std::string FormatDigestHex(const SHA256Digest &digest);

// A digest or HMAC of any length as lower-case hex, two characters a byte.
[[nodiscard]] std::string FormatDigestHex(std::span<const std::byte> digest);

// Reads a digest from hex text (either case), with or without the "sha256:" in front that GitHub's release API writes;
// false when the text is not 64 hex digits.
[[nodiscard]] bool ParseDigestHex(std::string_view text, SHA256Digest *digest);

}  // namespace xodk::crypto::hash
