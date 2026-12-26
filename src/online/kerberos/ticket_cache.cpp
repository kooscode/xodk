// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What protects and what ages a ticket kept on the hard disk between runs (online/kerberos/kerberos.h): the session
// key's layers of triple DES, one bound to each signed-in user's account key and the outermost to the console's
// hard-disk key, the HMAC that tells a wrong key from a right one, and the rule that a ticket is used without asking
// the server only in the first half of its life. The files that hold the cached tickets are online/ticket_cache's.

#include "online/kerberos/kerberos.h"

#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"

namespace xodk::online::kerberos {

namespace {

// The cipher vector of the layer bound to the hard-disk key; the users' layers use keys::FIXED_CIPHER_VECTOR.
constexpr keys::CipherVector CONSOLE_LAYER_VECTOR = {std::byte{0x1C}, std::byte{0x25}, std::byte{0x89}, std::byte{0x09},
                                                     std::byte{0x4A}, std::byte{0x8D}, std::byte{0x25}, std::byte{0xAA}};

// The HMAC key of a stored session key's check.
constexpr std::array<uint8_t, KEY_BYTES> CHECK_KEY = {0xB9, 0x46, 0x38, 0xC6, 0x86, 0x05, 0x4E, 0xAA, 0xE5, 0xFF, 0xCA, 0xC9, 0x4F, 0x86, 0xD1, 0xD3};

// 2002-01-10 as a FILETIME: a clock that reads earlier was never set.
constexpr uint64_t EARLIEST_SET_CLOCK = 0x01C19A15F088EA60;

std::array<std::byte, SESSION_KEY_CHECK_BYTES> ComputeCheck(const Key &sessionKey)
{
    return crypto::hash::ComputeHMACSHA1(std::as_bytes(std::span(CHECK_KEY)), sessionKey);
}

}  // namespace

StoredSessionKey ProtectSessionKey(const Key &sessionKey, std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey)
{
    StoredSessionKey stored;
    stored.encrypted = sessionKey;
    for (const keys::AccountKey &userKey : userKeys)
        keys::EncryptStoredKey(userKey, keys::FIXED_CIPHER_VECTOR, stored.encrypted);
    keys::EncryptStoredKey(hardDiskKey, CONSOLE_LAYER_VECTOR, stored.encrypted);
    stored.check = ComputeCheck(sessionKey);
    return stored;
}

bool RecoverSessionKey(const StoredSessionKey &stored, std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey,
                       Key *sessionKey)
{
    Key key = stored.encrypted;
    keys::DecryptStoredKey(hardDiskKey, CONSOLE_LAYER_VECTOR, key);
    for (size_t index = userKeys.size(); index > 0; index--)
        keys::DecryptStoredKey(userKeys[index - 1], keys::FIXED_CIPHER_VECTOR, key);
    if (!AreBytesEqual(ComputeCheck(key), stored.check)) {
        *sessionKey = Key{};
        return false;
    }
    *sessionKey = key;
    return true;
}

TicketAge ClassifyTicketAge(uint64_t now, uint64_t startTime, uint64_t endTime)
{
    if (now > endTime)
        return TicketAge::EXPIRED;
    // Fresh before its start, and up to the middle of its life: twice its age is no more than its life.
    if (now <= startTime)
        return TicketAge::FRESH;
    return now - startTime <= (endTime - startTime) / 2 ? TicketAge::FRESH : TicketAge::AGEING;
}

bool IsClockSet(uint64_t now)
{
    return now > EARLIEST_SET_CLOCK;
}

std::array<std::byte, COMBINED_TICKET_CACHE_KEY_BYTES> MakeCombinedTicketCacheKey(uint64_t machineId, const std::array<uint64_t, MAX_USERS> &userIds)
{
    std::array<std::byte, COMBINED_TICKET_CACHE_KEY_BYTES> key;
    WriteLittleEndian<uint64_t>(key, 0, machineId);
    for (size_t index = 0; index < MAX_USERS; index++)
        WriteLittleEndian<uint64_t>(key, (index + 1) * sizeof(uint64_t), userIds[index]);
    return key;
}

}  // namespace xodk::online::kerberos
