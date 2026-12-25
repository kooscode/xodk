// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The RC4-HMAC encryption type of Kerberos (RFC 4757) for online/kerberos/kerberos.h, on the SDK's MD5, HMAC and RC4.
// Encrypting data D under key K with usage number T (RFC 4757 section 5, without the export variant):
//     K1 = HMAC-MD5(K, T as four bytes, lowest first)
//     checksum = HMAC-MD5(K1, confounder | D)
//     K3 = HMAC-MD5(K1, checksum)
//     output = checksum | RC4(K3, confounder | D)
// The usage number goes in as the caller gives it. The keyed checksum (RFC 4757 section 4):
//     Ksign = HMAC-MD5(K, "signaturekey" with its NUL)
//     checksum = HMAC-MD5(Ksign, MD5(T as four bytes | data))

#include "online/kerberos/kerberos.h"

#include <cstring>
#include <xodk/crypto/cipher.hpp>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"

namespace xodk::online::kerberos {

namespace {

constexpr size_t CHECKSUM_BYTES = 16;

// Usage numbers of the keyed checksum that makes a key from a previous session key and from a nonce.
constexpr uint32_t USAGE_CHAINED_KEY = 1024;
constexpr uint32_t USAGE_NONCE_KEY = 1026;

// The text the checksum's signing key is made from, with its NUL.
constexpr char SIGNATURE_KEY_TEXT[] = "signaturekey";

// The key of one usage: K1 above.
crypto::hash::MD5Digest DeriveUsageKey(const Key &key, uint32_t usage)
{
    std::array<std::byte, sizeof(uint32_t)> usageBytes;
    WriteLittleEndian<uint32_t>(usageBytes, 0, usage);
    return crypto::hash::ComputeHMACMD5(key, usageBytes);
}

}  // namespace

bool EncryptMessage(const Key &key, uint32_t usage, const Confounder &confounder, std::span<const std::byte> plain, std::span<std::byte> cipher)
{
    if (cipher.size() != plain.size() + ENCRYPTION_OVERHEAD_BYTES)
        return false;
    crypto::hash::MD5Digest usageKey = DeriveUsageKey(key, usage);
    std::span<std::byte> body = cipher.subspan(CHECKSUM_BYTES);
    std::memcpy(body.data(), confounder.data(), CONFOUNDER_BYTES);
    if (!plain.empty())
        std::memcpy(body.data() + CONFOUNDER_BYTES, plain.data(), plain.size());
    crypto::hash::MD5Digest checksum = crypto::hash::ComputeHMACMD5(usageKey, body);
    crypto::hash::MD5Digest streamKey = crypto::hash::ComputeHMACMD5(usageKey, checksum);
    crypto::cipher::RC4Stream stream(streamKey);
    stream.Process(body, body);
    std::memcpy(cipher.data(), checksum.data(), CHECKSUM_BYTES);
    return true;
}

bool DecryptMessage(const Key &key, uint32_t usage, std::span<const std::byte> cipher, std::span<std::byte> work, std::span<const std::byte> *plain)
{
    *plain = {};
    if (cipher.size() < ENCRYPTION_OVERHEAD_BYTES || work.size() < cipher.size() - CHECKSUM_BYTES)
        return false;
    crypto::hash::MD5Digest usageKey = DeriveUsageKey(key, usage);
    std::span<const std::byte> checksum = cipher.first(CHECKSUM_BYTES);
    crypto::hash::MD5Digest streamKey = crypto::hash::ComputeHMACMD5(usageKey, checksum);
    std::span<std::byte> body = work.first(cipher.size() - CHECKSUM_BYTES);
    crypto::cipher::RC4Stream stream(streamKey);
    stream.Process(cipher.subspan(CHECKSUM_BYTES), body);
    if (!AreBytesEqual(crypto::hash::ComputeHMACMD5(usageKey, body), checksum))
        return false;
    *plain = body.subspan(CONFOUNDER_BYTES);
    return true;
}

bool ComputeKeyedChecksum(const Key &key, uint32_t usage, std::span<const std::byte> data, Key *checksum)
{
    *checksum = Key{};
    if (data.size() > MAX_CHECKSUM_DATA_BYTES)
        return false;
    crypto::hash::MD5Digest signingKey = crypto::hash::ComputeHMACMD5(key, std::as_bytes(std::span(SIGNATURE_KEY_TEXT)));
    std::array<std::byte, sizeof(uint32_t) + MAX_CHECKSUM_DATA_BYTES> message;
    WriteLittleEndian<uint32_t>(message, 0, usage);
    if (!data.empty())
        std::memcpy(message.data() + sizeof(uint32_t), data.data(), data.size());
    crypto::hash::MD5Digest digest = crypto::hash::HashBytesMD5(std::span(message).first(sizeof(uint32_t) + data.size()));
    *checksum = crypto::hash::ComputeHMACMD5(signingKey, digest);
    return true;
}

Key DeriveNonceKey(const Key &key, uint32_t nonce)
{
    std::array<std::byte, sizeof(uint32_t)> nonceBytes;
    WriteLittleEndian<uint32_t>(nonceBytes, 0, nonce);
    Key nonceKey;
    // Four bytes are within the checksum's limit, so this cannot fail.
    static_cast<void>(ComputeKeyedChecksum(key, USAGE_NONCE_KEY, nonceBytes, &nonceKey));
    return nonceKey;
}

Key DeriveChainedReplyKey(const Key &clientKey, const Key &previousSessionKey)
{
    Key replyKey;
    // A key is within the checksum's limit, so this cannot fail.
    static_cast<void>(ComputeKeyedChecksum(clientKey, USAGE_CHAINED_KEY, previousSessionKey, &replyKey));
    return replyKey;
}

}  // namespace xodk::online::kerberos
