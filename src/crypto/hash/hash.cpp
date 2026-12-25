// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The hashes of <xodk/crypto/hash.hpp> on Mbed TLS's (third_party/mbedtls/library/sha256.c, sha1.c and md5.c), HMAC
// (RFC 2104) built on them with its state held in place, and their digests as hex text.

#include <xodk/crypto/hash.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mbedtls/md5.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include <new>

namespace xodk::crypto::hash {

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::FILE_NOT_FOUND:
        return "the file is not there";
    case Result::READ_FAILED:
        return "the file could not be read";
    }
    return "unknown result";
}

// --- SHA-256

namespace {

// How much of a file HashFileSHA256 reads at a time.
constexpr size_t FILE_PIECE_BYTES = 16 * 1024;

// The Mbed TLS context in a SHA256Hash's state.
mbedtls_sha256_context *ContextOf(std::byte *state)
{
    return std::launder(reinterpret_cast<mbedtls_sha256_context *>(state));
}

}  // namespace

SHA256Hash::SHA256Hash()
{
    static_assert(sizeof(mbedtls_sha256_context) <= STATE_BYTES && alignof(mbedtls_sha256_context) <= 8);
    auto *context = new (state.data()) mbedtls_sha256_context;
    mbedtls_sha256_init(context);
    mbedtls_sha256_starts(context, 0);
}

void SHA256Hash::AddBytes(std::span<const std::byte> data)
{
    mbedtls_sha256_update(ContextOf(state.data()), reinterpret_cast<const unsigned char *>(data.data()), data.size());
}

SHA256Digest SHA256Hash::FinishDigest()
{
    SHA256Digest digest;
    mbedtls_sha256_finish(ContextOf(state.data()), reinterpret_cast<unsigned char *>(digest.data()));
    mbedtls_sha256_starts(ContextOf(state.data()), 0);
    return digest;
}

SHA256Digest HashBytesSHA256(std::span<const std::byte> data)
{
    SHA256Hash hash;
    hash.AddBytes(data);
    return hash.FinishDigest();
}

SHA256Digest HashBytesSHA256(std::string_view text)
{
    return HashBytesSHA256(std::as_bytes(std::span(text)));
}

Result HashFileSHA256(const char *path, SHA256Digest *digest)
{
    *digest = SHA256Digest{};
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
        return Result::FILE_NOT_FOUND;
    SHA256Hash hash;
    std::array<std::byte, FILE_PIECE_BYTES> piece;
    size_t count = 0;
    while ((count = std::fread(piece.data(), 1, piece.size(), file)) > 0)
        hash.AddBytes(std::span(piece.data(), count));
    bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed)
        return Result::READ_FAILED;
    *digest = hash.FinishDigest();
    return Result::SUCCESS;
}

// --- SHA-1 and MD5

SHA1Digest HashBytesSHA1(std::span<const std::byte> data)
{
    SHA1Digest digest;
    mbedtls_sha1(reinterpret_cast<const unsigned char *>(data.data()), data.size(), reinterpret_cast<unsigned char *>(digest.data()));
    return digest;
}

MD5Digest HashBytesMD5(std::span<const std::byte> data)
{
    MD5Digest digest;
    mbedtls_md5(reinterpret_cast<const unsigned char *>(data.data()), data.size(), reinterpret_cast<unsigned char *>(digest.data()));
    return digest;
}

// --- HMAC

namespace {

// The longest digest of the three hashes.
constexpr size_t MAXIMUM_DIGEST_BYTES = SHA256_DIGEST_BYTES;
// What a key's bytes are combined with for the inner and the outer hash (RFC 2104 section 2).
constexpr std::byte INNER_PAD{0x36};
constexpr std::byte OUTER_PAD{0x5C};

const unsigned char *BytesOf(std::span<const std::byte> data)
{
    return reinterpret_cast<const unsigned char *>(data.data());
}

// One of the three hashes in a state of an HMACStream's size: started, fed and finished through Mbed TLS's functions
// for the hash. A state is plain data, and a copy of one goes on from where the original was.
void StartState(HMACHash hash, std::byte *state)
{
    static_assert(sizeof(mbedtls_sha256_context) <= 112 && alignof(mbedtls_sha256_context) <= 8);
    static_assert(sizeof(mbedtls_sha1_context) <= 112 && alignof(mbedtls_sha1_context) <= 8);
    static_assert(sizeof(mbedtls_md5_context) <= 112 && alignof(mbedtls_md5_context) <= 8);
    switch (hash) {
    case HMACHash::SHA256:
        mbedtls_sha256_starts(new (state) mbedtls_sha256_context, 0);
        break;
    case HMACHash::SHA1:
        mbedtls_sha1_starts(new (state) mbedtls_sha1_context);
        break;
    case HMACHash::MD5:
        mbedtls_md5_starts(new (state) mbedtls_md5_context);
        break;
    }
}

void UpdateState(HMACHash hash, std::byte *state, std::span<const std::byte> data)
{
    switch (hash) {
    case HMACHash::SHA256:
        mbedtls_sha256_update(std::launder(reinterpret_cast<mbedtls_sha256_context *>(state)), BytesOf(data), data.size());
        break;
    case HMACHash::SHA1:
        mbedtls_sha1_update(std::launder(reinterpret_cast<mbedtls_sha1_context *>(state)), BytesOf(data), data.size());
        break;
    case HMACHash::MD5:
        mbedtls_md5_update(std::launder(reinterpret_cast<mbedtls_md5_context *>(state)), BytesOf(data), data.size());
        break;
    }
}

// The digest of what the state was fed, into digest (the hash's size).
void FinishState(HMACHash hash, std::byte *state, std::byte *digest)
{
    auto *output = reinterpret_cast<unsigned char *>(digest);
    switch (hash) {
    case HMACHash::SHA256:
        mbedtls_sha256_finish(std::launder(reinterpret_cast<mbedtls_sha256_context *>(state)), output);
        break;
    case HMACHash::SHA1:
        mbedtls_sha1_finish(std::launder(reinterpret_cast<mbedtls_sha1_context *>(state)), output);
        break;
    case HMACHash::MD5:
        mbedtls_md5_finish(std::launder(reinterpret_cast<mbedtls_md5_context *>(state)), output);
        break;
    }
}

// The HMAC of data under key over hash, into digest (the hash's size).
void ComputeHMAC(HMACHash hash, std::span<const std::byte> key, std::span<const std::byte> data, std::byte *digest)
{
    HMACStream stream(hash, key);
    stream.AddBytes(data);
    // The digest is the hash's size, which the stream never refuses.
    static_cast<void>(stream.FinishDigest(std::span(digest, GetDigestBytes(hash))));
}

}  // namespace

SHA256Digest ComputeHMACSHA256(std::span<const std::byte> key, std::span<const std::byte> data)
{
    SHA256Digest digest;
    ComputeHMAC(HMACHash::SHA256, key, data, digest.data());
    return digest;
}

SHA1Digest ComputeHMACSHA1(std::span<const std::byte> key, std::span<const std::byte> data)
{
    SHA1Digest digest;
    ComputeHMAC(HMACHash::SHA1, key, data, digest.data());
    return digest;
}

MD5Digest ComputeHMACMD5(std::span<const std::byte> key, std::span<const std::byte> data)
{
    MD5Digest digest;
    ComputeHMAC(HMACHash::MD5, key, data, digest.data());
    return digest;
}

size_t GetDigestBytes(HMACHash hash)
{
    return hash == HMACHash::SHA256 ? SHA256_DIGEST_BYTES : hash == HMACHash::SHA1 ? SHA1_DIGEST_BYTES : MD5_DIGEST_BYTES;
}

// A key longer than a block is hashed first; the key, padded with zero bytes to a block, is combined with the inner
// pad and hashed into the state every message starts from, and with the outer pad for the hash that ends each one.
HMACStream::HMACStream(HMACHash hash, std::span<const std::byte> key) : hash(hash)
{
    std::array<std::byte, BLOCK_BYTES> block{};
    if (key.size() > BLOCK_BYTES) {
        StartState(hash, runningState.data());
        UpdateState(hash, runningState.data(), key);
        FinishState(hash, runningState.data(), block.data());
    } else {
        std::copy(key.begin(), key.end(), block.begin());
    }
    std::array<std::byte, BLOCK_BYTES> innerPad;
    for (size_t index = 0; index < BLOCK_BYTES; index++) {
        innerPad[index] = block[index] ^ INNER_PAD;
        outerPad[index] = block[index] ^ OUTER_PAD;
    }
    StartState(hash, keyedState.data());
    UpdateState(hash, keyedState.data(), innerPad);
    runningState = keyedState;
    mbedtls_platform_zeroize(block.data(), block.size());
    mbedtls_platform_zeroize(innerPad.data(), innerPad.size());
}

// What the key hashed to does not stay in memory.
HMACStream::~HMACStream()
{
    mbedtls_platform_zeroize(keyedState.data(), keyedState.size());
    mbedtls_platform_zeroize(runningState.data(), runningState.size());
    mbedtls_platform_zeroize(outerPad.data(), outerPad.size());
}

HMACStream::HMACStream(HMACStream &&other) noexcept
    : hash(other.hash), keyedState(other.keyedState), runningState(other.runningState), outerPad(other.outerPad) {}

HMACStream &HMACStream::operator=(HMACStream &&other) noexcept
{
    hash = other.hash;
    keyedState = other.keyedState;
    runningState = other.runningState;
    outerPad = other.outerPad;
    return *this;
}

void HMACStream::AddBytes(std::span<const std::byte> data)
{
    UpdateState(hash, runningState.data(), data);
}

bool HMACStream::FinishDigest(std::span<std::byte> digest)
{
    size_t digestBytes = GetDigestBytes(hash);
    if (digest.size() < digestBytes)
        return false;
    std::array<std::byte, MAXIMUM_DIGEST_BYTES> inner;
    FinishState(hash, runningState.data(), inner.data());
    // The outer hash: the outer pad, then the inner hash's digest. The running state then starts the next message.
    StartState(hash, runningState.data());
    UpdateState(hash, runningState.data(), outerPad);
    UpdateState(hash, runningState.data(), std::span(inner).first(digestBytes));
    FinishState(hash, runningState.data(), digest.data());
    runningState = keyedState;
    return true;
}

// --- Digests as text

namespace {

constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
constexpr std::string_view SHA256_PREFIX = "sha256:";

// The value of one hex digit, or -1.
int HexDigitValue(char digit)
{
    if (digit >= '0' && digit <= '9')
        return digit - '0';
    if (digit >= 'a' && digit <= 'f')
        return digit - 'a' + 10;
    if (digit >= 'A' && digit <= 'F')
        return digit - 'A' + 10;
    return -1;
}

}  // namespace

std::string FormatDigestHex(const SHA256Digest &digest)
{
    return FormatDigestHex(std::span<const std::byte>(digest));
}

std::string FormatDigestHex(std::span<const std::byte> digest)
{
    std::string text;
    text.reserve(digest.size() * 2);
    for (std::byte value : digest) {
        text += HEX_DIGITS[std::to_integer<uint8_t>(value) >> 4];
        text += HEX_DIGITS[std::to_integer<uint8_t>(value) & 0xF];
    }
    return text;
}

bool ParseDigestHex(std::string_view text, SHA256Digest *digest)
{
    if (text.starts_with(SHA256_PREFIX))
        text.remove_prefix(SHA256_PREFIX.size());
    if (text.size() != digest->size() * 2)
        return false;
    SHA256Digest parsed;
    for (size_t index = 0; index < parsed.size(); index++) {
        int high = HexDigitValue(text[index * 2]);
        int low = HexDigitValue(text[index * 2 + 1]);
        if (high < 0 || low < 0)
            return false;
        parsed[index] = static_cast<std::byte>(high << 4 | low);
    }
    *digest = parsed;
    return true;
}

}  // namespace xodk::crypto::hash
