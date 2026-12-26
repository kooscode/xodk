// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The stored account record of the machine and of each user (online/keys/keys.h), 108 bytes, integers little-endian:
//     0x00  user id (8)
//     0x08  user flags (4), 0 when stored
//     0x0C  gamertag (16), NUL-terminated
//     0x1C  user options (4), the top four bits 0 when stored
//     0x20  pass code (4)
//     0x24  domain (20), NUL-terminated
//     0x38  Kerberos realm (24), NUL-terminated
//     0x50  key (16), triple DES in CBC mode
//     0x60  stamp (4)
//     0x64  signature (8): the start of the HMAC-SHA1 of bytes 0x00 to 0x63 with the key in the clear
// A hard-disk record is signed with the console's hard-disk key and its key bound to it; a memory unit's record uses
// two fixed keys, so that it reads in any console.

#include "online/keys/keys.h"

#include <cstring>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"

namespace xodk::online::keys {

namespace {

constexpr size_t USER_ID_OFFSET = 0x00;
constexpr size_t USER_FLAGS_OFFSET = 0x08;
constexpr size_t GAMERTAG_OFFSET = 0x0C;
constexpr size_t USER_OPTIONS_OFFSET = 0x1C;
constexpr size_t PASSCODE_OFFSET = 0x20;
constexpr size_t DOMAIN_OFFSET = 0x24;
constexpr size_t REALM_OFFSET = 0x38;
constexpr size_t KEY_OFFSET = 0x50;
constexpr size_t STAMP_OFFSET = 0x60;
constexpr size_t SIGNATURE_OFFSET = 0x64;
constexpr size_t SIGNATURE_BYTES = 8;
constexpr size_t SIGNED_BYTES = SIGNATURE_OFFSET;

static_assert(SIGNATURE_OFFSET + SIGNATURE_BYTES == ACCOUNT_RECORD_BYTES);

// What a memory unit's record is signed with and what its key is bound to.
constexpr std::array<uint8_t, KEY_BYTES> MEMORY_UNIT_SIGNING_KEY = {0x62, 0xBD, 0x92, 0xB6, 0x4F, 0x45, 0x84, 0x70,
                                                                    0xD3, 0xFF, 0x4F, 0x22, 0x3C, 0x6E, 0xE7, 0xEA};
constexpr std::array<uint8_t, KEY_BYTES> MEMORY_UNIT_CIPHER_KEY = {0xA7, 0x14, 0x21, 0x3D, 0x94, 0x46, 0x1E, 0x05,
                                                                   0x97, 0x6D, 0xE8, 0x35, 0x21, 0x2A, 0xE5, 0x7C};

// True when account may be stored: no flags, no memory-unit option bits, every text with its NUL.
bool IsStorable(const AccountRecord &account)
{
    return account.userFlags == 0 && (account.userOptions & OPTION_MEMORY_UNIT_MASK) == 0 && account.gamertag.back() == '\0' &&
           account.domain.back() == '\0' && account.realm.back() == '\0';
}

// The record's fields in the clear, without its signature.
void WritePlainRecord(const AccountRecord &account, std::span<std::byte, ACCOUNT_RECORD_BYTES> record)
{
    WriteLittleEndian<uint64_t>(record, USER_ID_OFFSET, account.userId);
    WriteLittleEndian<uint32_t>(record, USER_FLAGS_OFFSET, account.userFlags);
    WriteField(record, GAMERTAG_OFFSET, account.gamertag);
    WriteLittleEndian<uint32_t>(record, USER_OPTIONS_OFFSET, account.userOptions);
    WriteLittleEndian<uint32_t>(record, PASSCODE_OFFSET, account.passcode);
    WriteField(record, DOMAIN_OFFSET, account.domain);
    WriteField(record, REALM_OFFSET, account.realm);
    WriteField(record, KEY_OFFSET, account.key);
    WriteLittleEndian<uint32_t>(record, STAMP_OFFSET, account.stamp);
}

AccountRecord ReadPlainRecord(std::span<const std::byte, ACCOUNT_RECORD_BYTES> record)
{
    AccountRecord account;
    account.userId = ReadLittleEndian<uint64_t>(record, USER_ID_OFFSET);
    account.userFlags = ReadLittleEndian<uint32_t>(record, USER_FLAGS_OFFSET);
    ReadField(record, GAMERTAG_OFFSET, &account.gamertag);
    account.userOptions = ReadLittleEndian<uint32_t>(record, USER_OPTIONS_OFFSET);
    account.passcode = ReadLittleEndian<uint32_t>(record, PASSCODE_OFFSET);
    ReadField(record, DOMAIN_OFFSET, &account.domain);
    ReadField(record, REALM_OFFSET, &account.realm);
    ReadField(record, KEY_OFFSET, &account.key);
    account.stamp = ReadLittleEndian<uint32_t>(record, STAMP_OFFSET);
    return account;
}

}  // namespace

AccountProtection ProtectUserAccount(const ConsoleKey &hardDiskKey, const CipherVector &vector)
{
    return AccountProtection{.signingKey = hardDiskKey, .cipherBoundTo = hardDiskKey, .vector = vector};
}

AccountProtection ProtectMachineAccount(const ConsoleKey &hardDiskKey)
{
    return AccountProtection{.signingKey = hardDiskKey, .cipherBoundTo = hardDiskKey, .vector = FIXED_CIPHER_VECTOR};
}

AccountProtection ProtectMemoryUnitAccount()
{
    AccountProtection protection;
    std::memcpy(protection.signingKey.data(), MEMORY_UNIT_SIGNING_KEY.data(), KEY_BYTES);
    std::memcpy(protection.cipherBoundTo.data(), MEMORY_UNIT_CIPHER_KEY.data(), KEY_BYTES);
    protection.vector = FIXED_CIPHER_VECTOR;
    return protection;
}

Result ParseAccountRecord(std::span<const std::byte> stored, const AccountProtection &protection, AccountRecord *account)
{
    *account = AccountRecord{};
    if (stored.size() < ACCOUNT_RECORD_BYTES)
        return Result::WRONG_SIZE;
    std::array<std::byte, ACCOUNT_RECORD_BYTES> record;
    std::memcpy(record.data(), stored.data(), ACCOUNT_RECORD_BYTES);
    DecryptStoredKey(protection.cipherBoundTo, protection.vector, std::span(record).subspan<KEY_OFFSET, KEY_BYTES>());
    crypto::hash::SHA1Digest signature = crypto::hash::ComputeHMACSHA1(protection.signingKey, std::span(record).first(SIGNED_BYTES));
    if (!AreBytesEqual(std::span(signature).first(SIGNATURE_BYTES), std::span(record).subspan(SIGNATURE_OFFSET, SIGNATURE_BYTES)))
        return Result::BAD_SIGNATURE;
    AccountRecord read = ReadPlainRecord(record);
    if (!IsStorable(read))
        return Result::INVALID_FIELD;
    *account = read;
    return Result::SUCCESS;
}

Result WriteAccountRecord(const AccountRecord &account, const AccountProtection &protection, std::span<std::byte, ACCOUNT_RECORD_BYTES> stored)
{
    if (!IsStorable(account))
        return Result::INVALID_FIELD;
    WritePlainRecord(account, stored);
    crypto::hash::SHA1Digest signature = crypto::hash::ComputeHMACSHA1(protection.signingKey, stored.first(SIGNED_BYTES));
    std::memcpy(stored.data() + SIGNATURE_OFFSET, signature.data(), SIGNATURE_BYTES);
    EncryptStoredKey(protection.cipherBoundTo, protection.vector, stored.subspan<KEY_OFFSET, KEY_BYTES>());
    return Result::SUCCESS;
}

}  // namespace xodk::online::keys
