// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What a console keeps between runs for signing in to an online service, as the retail dashboard stores it, so that
// accounts made there are read here: the configuration sectors of the hard disk (a checksummed 512-byte frame around
// 492 bytes of payload), the network configuration's signature, the index of user accounts, the 108-byte account record
// of the machine and of each user with its signature and its encrypted key, and the credentials a console has before a
// machine account exists. Everything here works on byte buffers and takes the console's keys as parameters, so it
// builds and is tested on the PC (tests/online_host); the console itself is behind ConsoleAccess, whose kernel
// implementation is console_access.cpp.
//
//     keys::ConsoleAccess &console = keys::GetConsoleAccess();
//     keys::ConsoleIdentity identity = console.ReadIdentity();
//     keys::AccountRecord machine;
//     if (keys::LoadMachineAccount(console, "", identity.hardDiskKey, &machine) != keys::Result::SUCCESS)
//         credentials = keys::SelectMachineCredentials(identity, ethernetAddress);

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace xodk::online::keys {

// --- Results

enum class Result : uint8_t {
    SUCCESS,
    WRONG_SIZE,     // the buffer is not the size of the record
    NOT_A_SECTOR,   // the magic number, a version field or the trailer is wrong
    BAD_CHECKSUM,   // the sector's checksum does not match its contents
    BAD_SIGNATURE,  // the record was not signed with these keys, or was changed
    INVALID_FIELD,  // a field breaks a rule of the stored form
    READ_FAILED,    // the console could not read the sector
    WRITE_FAILED,   // the console could not write the sector
};

[[nodiscard]] const char *DescribeResult(Result result);

// --- Keys

inline constexpr size_t KEY_BYTES = 16;
inline constexpr size_t CIPHER_VECTOR_BYTES = 8;
inline constexpr size_t STORAGE_CIPHER_KEY_BYTES = 24;

// The console's hard-disk key (the kernel's XboxHDKey).
using ConsoleKey = std::array<std::byte, KEY_BYTES>;

// An account's long-term key, which is its Kerberos key as it is.
using AccountKey = std::array<std::byte, KEY_BYTES>;

// A CBC initialization vector.
using CipherVector = std::array<std::byte, CIPHER_VECTOR_BYTES>;

// The vector of every stored key that has none of its own: the machine account's and a memory unit's.
extern const CipherVector FIXED_CIPHER_VECTOR;

// The triple DES key that protects a stored key, from the 16 bytes it is bound to (the hard-disk key, a memory unit's
// fixed key or an account's key): two HMAC-SHA1 of them under two fixed keys, 4 bytes of the first then all 20 of the
// second, with DES parity set.
[[nodiscard]] std::array<std::byte, STORAGE_CIPHER_KEY_BYTES> DeriveStorageCipherKey(std::span<const std::byte, KEY_BYTES> boundTo);

// Encrypts or decrypts a stored 16-byte key in place: triple DES in CBC mode over its two blocks, with the key
// DeriveStorageCipherKey gives for boundTo.
void EncryptStoredKey(std::span<const std::byte, KEY_BYTES> boundTo, const CipherVector &vector, std::span<std::byte, KEY_BYTES> key);

void DecryptStoredKey(std::span<const std::byte, KEY_BYTES> boundTo, const CipherVector &vector, std::span<std::byte, KEY_BYTES> key);

// --- Configuration sectors

inline constexpr size_t SECTOR_BYTES = 512;
inline constexpr size_t SECTOR_PAYLOAD_BYTES = 492;

// The configuration sectors by what their payload holds. A title built for the "GSRV" environment uses a second set
// (LocateSector).
inline constexpr uint32_t NETWORK_CONFIGURATION_SECTOR = 0;
inline constexpr uint32_t MACHINE_ACCOUNT_SECTOR = 1;
inline constexpr uint32_t USER_INDEX_SECTOR = 3;
inline constexpr uint32_t FIRST_USER_SECTOR = 4;
inline constexpr uint32_t USER_SLOT_COUNT = 8;
inline constexpr uint32_t CONFIGURATION_SECTOR_COUNT = 24;

using SectorPayload = std::array<std::byte, SECTOR_PAYLOAD_BYTES>;

// The index of a configuration sector for a title whose certificate carries environmentTag (empty for retail): the
// sector itself, or 12 further for the tag "GSRV".
[[nodiscard]] uint32_t LocateSector(uint32_t sector, std::string_view environmentTag);

// Where configuration sector sectorIndex starts on the hard disk's partition 0, in bytes.
[[nodiscard]] uint64_t GetSectorByteOffset(uint32_t sectorIndex);

// The checksum a sector stores: the inverse of the one's-complement sum (carries added back in) of its 128 dwords, with
// the checksum field itself counted as 0.
[[nodiscard]] uint32_t ComputeSectorChecksum(std::span<const std::byte, SECTOR_BYTES> sector);

// Takes the payload out of a sector read from the disk. On any failure payload is all zeros, which is what an absent
// sector reads as.
[[nodiscard]] Result ParseSector(std::span<const std::byte> sector, SectorPayload *payload);

// Frames payload as a sector to write.
void BuildSector(const SectorPayload &payload, std::span<std::byte, SECTOR_BYTES> sector);

// --- Network configuration (sector 0)

// True when the payload's signature (an HMAC-SHA1 under the hard-disk key) matches its signed area.
[[nodiscard]] bool IsNetworkConfigurationSigned(const SectorPayload &payload, const ConsoleKey &hardDiskKey);

// Writes the two tags and the signature, as before saving a changed configuration.
void SignNetworkConfiguration(SectorPayload *payload, const ConsoleKey &hardDiskKey);

// Makes payload the empty, signed configuration a console with no valid one ends with (automatic addresses): the signed
// area and the dword at 0x14 zeroed, the tags and the signature written.
void ResetNetworkConfiguration(SectorPayload *payload, const ConsoleKey &hardDiskKey);

// --- User account index (sector 3)

struct UserSlot {
    uint32_t inUse = 0;     // non-zero: the slot's sector holds an account
    CipherVector vector{};  // the CBC vector of that account's key
};

using UserIndex = std::array<UserSlot, USER_SLOT_COUNT>;

[[nodiscard]] UserIndex ParseUserIndex(const SectorPayload &payload);

// Writes the index over the start of payload; the rest of payload stays.
void WriteUserIndex(const UserIndex &index, SectorPayload *payload);

// --- Account records

inline constexpr size_t ACCOUNT_RECORD_BYTES = 108;
inline constexpr size_t GAMERTAG_BYTES = 16;
inline constexpr size_t DOMAIN_BYTES = 20;
inline constexpr size_t REALM_BYTES = 24;

// Where a memory unit's metadata holds its account record.
inline constexpr size_t MEMORY_UNIT_RECORD_OFFSET = 0x50;

// userOptions: the user must enter the pass code before signing in.
inline constexpr uint32_t OPTION_PASSCODE_REQUIRED = 0x00000001;

// userOptions bits that say which memory unit a record came from; set in memory only, never stored.
inline constexpr uint32_t OPTION_MEMORY_UNIT_MASK = 0xF0000000;

// An account as the code uses it: the stored record with its key decrypted and its signature checked.
struct AccountRecord {
    uint64_t userId = 0;     // the user's id; the machine's id in the machine account
    uint32_t userFlags = 0;  // 0 in a stored record

    // NUL-terminated; the machine's principal name in the machine account.
    std::array<char, GAMERTAG_BYTES> gamertag{};

    uint32_t userOptions = 0;
    uint32_t passcode = 0;  // four controller inputs, one a byte

    // The domain and the Kerberos realm, each NUL-terminated.
    std::array<char, DOMAIN_BYTES> domain{};
    std::array<char, REALM_BYTES> realm{};

    AccountKey key{};
    uint32_t stamp = 0;  // of two records of one user the larger is the newer
};

// The keys a stored record is signed and its key field encrypted with, which depend on where the record is kept.
struct AccountProtection {
    std::array<std::byte, KEY_BYTES> signingKey{};
    std::array<std::byte, KEY_BYTES> cipherBoundTo{};
    CipherVector vector{};
};

// A user's record in a hard-disk slot; vector is that slot's in the user index.
[[nodiscard]] AccountProtection ProtectUserAccount(const ConsoleKey &hardDiskKey, const CipherVector &vector);

// The machine account in its sector.
[[nodiscard]] AccountProtection ProtectMachineAccount(const ConsoleKey &hardDiskKey);

// A record in a memory unit's metadata: fixed keys, so that the unit works in any console.
[[nodiscard]] AccountProtection ProtectMemoryUnitAccount();

// Reads a stored record (the first 108 bytes of stored): decrypts its key, checks its signature, then the rules of the
// stored form (flags 0, the memory-unit option bits clear, every text terminated). account is all zeros on failure.
[[nodiscard]] Result ParseAccountRecord(std::span<const std::byte> stored, const AccountProtection &protection, AccountRecord *account);

// Writes account as a stored record: signed over its plain form, then its key encrypted. INVALID_FIELD, with stored
// untouched, when account breaks a rule of the stored form.
[[nodiscard]] Result WriteAccountRecord(const AccountRecord &account, const AccountProtection &protection,
                                        std::span<std::byte, ACCOUNT_RECORD_BYTES> stored);

// --- The first credentials of a machine

inline constexpr size_t SERIAL_NUMBER_CHARACTERS = 12;
inline constexpr size_t ETHERNET_ADDRESS_BYTES = 6;

// What the console itself knows; ConsoleAccess::ReadIdentity fills it.
struct ConsoleIdentity {
    ConsoleKey hardDiskKey{};
    bool developmentKit = false;  // the kernel's hardware flags say so

    // The serial number: ASCII digits.
    bool hasSerialNumber = false;
    std::array<char, SERIAL_NUMBER_CHARACTERS> serialNumber{};

    // The online key as the EEPROM holds it, still encrypted.
    bool hasOnlineKey = false;
    std::array<std::byte, KEY_BYTES> storedOnlineKey{};
};

// The name and key a machine asks for its account with.
struct MachineCredentials {
    std::array<char, GAMERTAG_BYTES> name{};  // 12 characters, NUL-terminated
    AccountKey key{};
};

// The EEPROM's online key in the clear: RC4 under an HMAC-SHA1 of the hard-disk key.
[[nodiscard]] AccountKey UnwrapOnlineKey(std::span<const std::byte, KEY_BYTES> storedOnlineKey, const ConsoleKey &hardDiskKey);

// True for a console that has credentials of its own: not a development kit, with a serial number, an online key and a
// hard-disk key that is not all zeros.
[[nodiscard]] bool HasRetailCredentials(const ConsoleIdentity &identity);

// A retail console's credentials: its serial number and its online key. A development kit, or a console whose serial
// number or online key could not be read or whose hard-disk key is all zeros, gets twelve digits made from its Ethernet
// address and a fixed key instead.
[[nodiscard]] MachineCredentials SelectMachineCredentials(const ConsoleIdentity &identity,
                                                          std::span<const std::byte, ETHERNET_ADDRESS_BYTES> ethernetAddress);

// --- The running title

inline constexpr size_t ENVIRONMENT_TAG_CHARACTERS = 4;

// What the title's certificate says about it; it goes into the sign-in requests.
struct TitleIdentity {
    uint32_t titleId = 0;
    uint32_t titleVersion = 0;
    uint32_t gameRegion = 0;
    std::array<char, ENVIRONMENT_TAG_CHARACTERS + 1> environmentTag{};  // NUL-terminated; empty for the retail service
};

// --- The console

// The console as this folder needs it. One implementation asks the kernel (GetConsoleAccess); tests give their own.
class ConsoleAccess {
public:
    virtual ~ConsoleAccess() = default;

    [[nodiscard]] virtual ConsoleIdentity ReadIdentity() = 0;

    [[nodiscard]] virtual TitleIdentity ReadTitleIdentity() = 0;

    // Reads or writes configuration sector sectorIndex (0 to 23) whole; false when the disk refuses.
    [[nodiscard]] virtual bool ReadSector(uint32_t sectorIndex, std::span<std::byte, SECTOR_BYTES> sector) = 0;

    [[nodiscard]] virtual bool WriteSector(uint32_t sectorIndex, std::span<const std::byte, SECTOR_BYTES> sector) = 0;
};

// The console the title runs on. Console builds only.
[[nodiscard]] ConsoleAccess &GetConsoleAccess();

// --- Accounts on the hard disk

// The machine account from its sector: READ_FAILED, NOT_A_SECTOR, BAD_CHECKSUM or BAD_SIGNATURE all mean the console
// has none it can use, and a new one is to be asked for.
[[nodiscard]] Result LoadMachineAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey,
                                        AccountRecord *account);

// Signs account and writes it as the machine account.
[[nodiscard]] Result SaveMachineAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey,
                                        const AccountRecord &account);

// The user accounts in the hard disk's slots whose records are whole, into users; returns how many. Of two slots with
// one user id the record with the larger stamp is kept. users takes at most USER_SLOT_COUNT.
[[nodiscard]] size_t LoadUserAccounts(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey,
                                      std::span<AccountRecord> users);

}  // namespace xodk::online::keys
