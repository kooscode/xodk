// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The online area on the build machine (src/online): the console's stored sign-in records give the bytes their layouts
// say (known answers computed apart from this code, with Python's hmac and hashlib and OpenSSL's triple DES), every
// record and message a builder writes reads back through its parser, RC4-HMAC and its keyed checksum give known
// answers (the checksum's from MIT Kerberos's test suite), and every parser refuses cut and damaged input without
// reading outside it (the run is built with the address sanitizer, and each cut input sits in a buffer of exactly its
// size). Each check prints "online_host: PASS name" or "online_host: FAIL name" with what it got; the exit status is
// the number of failures.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <vector>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"
#include "online/kerberos/der.h"
#include "online/kerberos/kerberos.h"
#include "online/keys/keys.h"
#include "online/ticket_cache/ticket_cache.h"

using namespace xodk;
using namespace xodk::online;

namespace {

int failures = 0;
int checks = 0;

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    checks++;
    if (got == wanted) {
        std::printf("online_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("online_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

void Check(const std::string &name, keys::Result got, keys::Result wanted)
{
    Check(name, keys::DescribeResult(got), keys::DescribeResult(wanted));
}

void Check(const std::string &name, kerberos::Result got, kerberos::Result wanted)
{
    Check(name, kerberos::DescribeResult(got), kerberos::DescribeResult(wanted));
}

void Check(const std::string &name, ticket_cache::Result got, ticket_cache::Result wanted)
{
    Check(name, ticket_cache::DescribeResult(got), ticket_cache::DescribeResult(wanted));
}

std::string Hex(std::span<const std::byte> bytes)
{
    return crypto::hash::FormatDigestHex(bytes);
}

std::vector<std::byte> FromHex(std::string_view text)
{
    std::vector<std::byte> bytes;
    for (size_t index = 0; index + 1 < text.size(); index += 2)
        bytes.push_back(static_cast<std::byte>(std::stoi(std::string(text.substr(index, 2)), nullptr, 16)));
    return bytes;
}

// count bytes that start at first and step by one.
template <size_t Count>
std::array<std::byte, Count> MakeRun(uint8_t first)
{
    std::array<std::byte, Count> run;
    for (size_t index = 0; index < Count; index++)
        run[index] = static_cast<std::byte>(first + index);
    return run;
}

template <size_t Size>
std::array<char, Size> MakeText(std::string_view text)
{
    std::array<char, Size> field{};
    std::memcpy(field.data(), text.data(), std::min(text.size(), Size - 1));
    return field;
}

template <size_t Size>
std::string TextOf(const std::array<char, Size> &field)
{
    return std::string(field.data(), GetTextLength(field));
}

// Test data that is not a repeat of a short pattern: a linear congruential sequence.
class Sequence {
public:
    uint32_t Next()
    {
        value = value * 1103515245 + 12345;
        return value >> 16;
    }

private:
    uint32_t value = 12345;
};

// The keys and the account every test of stored records uses; the known answers were computed for these.
const keys::ConsoleKey HARD_DISK_KEY = MakeRun<16>(0x01);
const keys::AccountKey ACCOUNT_KEY = MakeRun<16>(0x80);

keys::AccountRecord MakeAccount()
{
    keys::AccountRecord account;
    account.userId = 0x0009000012345678;
    account.gamertag = MakeText<keys::GAMERTAG_BYTES>("Player One");
    account.userOptions = keys::OPTION_PASSCODE_REQUIRED;
    account.passcode = 0x04030201;
    account.domain = MakeText<keys::DOMAIN_BYTES>("xbox.com");
    account.realm = MakeText<keys::REALM_BYTES>("USERS.EXAMPLE");
    account.key = ACCOUNT_KEY;
    account.stamp = 77;
    return account;
}

bool AreAccountsEqual(const keys::AccountRecord &first, const keys::AccountRecord &second)
{
    return first.userId == second.userId && first.userFlags == second.userFlags && first.gamertag == second.gamertag &&
           first.userOptions == second.userOptions && first.passcode == second.passcode && first.domain == second.domain &&
           first.realm == second.realm && first.key == second.key && first.stamp == second.stamp;
}

// --- Stored keys

// The storage cipher key is the one computed from its definition, with DES parity set.
void TestStorageKeys()
{
    Check("the storage cipher key", Hex(keys::DeriveStorageCipherKey(HARD_DISK_KEY)), "a4266449f8f1583732a1adcdd04610262cecfed3da8a38c2");
    keys::AccountKey stored = ACCOUNT_KEY;
    keys::EncryptStoredKey(HARD_DISK_KEY, keys::FIXED_CIPHER_VECTOR, stored);
    Check("a stored key is triple DES in CBC mode", Hex(stored), "c88a65495324e178ddac455bbdb3aa7b");
    keys::DecryptStoredKey(HARD_DISK_KEY, keys::FIXED_CIPHER_VECTOR, stored);
    Check("a stored key decrypts", stored == ACCOUNT_KEY);
}

// --- Configuration sectors

keys::SectorPayload MakePayload()
{
    keys::SectorPayload payload;
    for (size_t index = 0; index < payload.size(); index++)
        payload[index] = static_cast<std::byte>(index * 7 + 3);
    return payload;
}

// A sector frames its payload with the magic number, the versions, the checksum and the trailer; a reader refuses a
// sector that breaks any of them and gives a zeroed payload.
void TestSectorFrame()
{
    keys::SectorPayload payload = MakePayload();
    WriteLittleEndian<uint32_t>(payload, 0x3C, 0x58425632);
    WriteLittleEndian<uint32_t>(payload, 0x1E8, 0x58424350);
    std::array<std::byte, keys::SECTOR_BYTES> sector;
    keys::BuildSector(payload, sector);
    Check("a sector's header", Hex(std::span(sector).first(12)), "682513790100000001000000");
    Check("a sector's checksum and trailer", Hex(std::span(sector).last(8)), "c4a226f1000055aa");
    Check("a sector's payload is at 0x00C", std::memcmp(sector.data() + 0x00C, payload.data(), payload.size()) == 0);

    keys::SectorPayload read;
    Check("a sector reads back", keys::ParseSector(sector, &read), keys::Result::SUCCESS);
    Check("a sector's payload reads back", read == payload);
    std::array<std::byte, keys::SECTOR_BYTES> changed = sector;
    WriteLittleEndian<uint32_t>(changed, 0x004, 2);
    WriteLittleEndian<uint32_t>(changed, 0x1F8, keys::ComputeSectorChecksum(changed));
    Check("any non-zero version is taken", keys::ParseSector(changed, &read), keys::Result::SUCCESS);

    for (size_t offset : {0x000u, 0x004u, 0x008u, 0x1FCu}) {
        changed = sector;
        WriteLittleEndian<uint32_t>(changed, offset, 0);
        WriteLittleEndian<uint32_t>(changed, 0x1F8, keys::ComputeSectorChecksum(changed));
        read = payload;
        Check("a zeroed frame field at " + std::to_string(offset), keys::ParseSector(changed, &read), keys::Result::NOT_A_SECTOR);
        Check("a refused sector gives a zeroed payload, field at " + std::to_string(offset), read == keys::SectorPayload{});
    }
    changed = sector;
    changed[0x100] ^= std::byte{0x01};
    Check("a changed payload byte", keys::ParseSector(changed, &read), keys::Result::BAD_CHECKSUM);
    Check("a short sector", keys::ParseSector(std::span(sector).first(511), &read), keys::Result::WRONG_SIZE);
    std::vector<std::byte> empty;
    Check("an empty sector", keys::ParseSector(empty, &read), keys::Result::WRONG_SIZE);

    // The sum wraps its carries back in: a sector of all ones but the frame.
    keys::SectorPayload ones;
    ones.fill(std::byte{0xFF});
    keys::BuildSector(ones, sector);
    Check("a sector whose sum carries reads back", keys::ParseSector(sector, &read), keys::Result::SUCCESS);

    Check("sector 1 is at byte 0x1200", keys::GetSectorByteOffset(1) == 0x1200);
    Check("a retail title's machine account sector", keys::LocateSector(keys::MACHINE_ACCOUNT_SECTOR, "") == 1);
    Check("another environment's sectors stay", keys::LocateSector(keys::MACHINE_ACCOUNT_SECTOR, "TEST") == 1);
    Check("the GSRV environment's sectors are 12 further", keys::LocateSector(keys::FIRST_USER_SECTOR + 7, "GSRV") == 23);
}

// The network configuration's signature covers the signed area and its first four bytes again; a reset leaves an
// empty signed configuration.
void TestNetworkConfiguration()
{
    keys::SectorPayload payload = MakePayload();
    Check("an unsigned configuration", !keys::IsNetworkConfigurationSigned(payload, HARD_DISK_KEY));
    keys::SignNetworkConfiguration(&payload, HARD_DISK_KEY);
    Check("the configuration's signature", Hex(std::span(payload).subspan(0x28, 20)), "2a0147a6f9a21a8f657d62d4237355592548ec51");
    Check("the configuration's tags", ReadLittleEndian<uint32_t>(payload, 0x3C) == 0x58425632 && ReadLittleEndian<uint32_t>(payload, 0x1E8) == 0x58424350);
    Check("a signed configuration", keys::IsNetworkConfigurationSigned(payload, HARD_DISK_KEY));
    Check("another console's configuration", !keys::IsNetworkConfigurationSigned(payload, MakeRun<16>(0x02)));
    payload[0x100] ^= std::byte{0x80};
    Check("a changed configuration", !keys::IsNetworkConfigurationSigned(payload, HARD_DISK_KEY));

    keys::ResetNetworkConfiguration(&payload, HARD_DISK_KEY);
    bool empty = std::all_of(payload.begin() + 0x40, payload.begin() + 0x1E8, [](std::byte item) {
        return item == std::byte{0};
    });
    Check("a reset zeroes the signed area between its tags", empty && ReadLittleEndian<uint32_t>(payload, 0x14) == 0);
    Check("a reset keeps the bytes before the signature", payload[0x10] == MakePayload()[0x10] && payload[0x18] == MakePayload()[0x18]);
    Check("a reset configuration is signed", keys::IsNetworkConfigurationSigned(payload, HARD_DISK_KEY));
}

// The user index is eight entries of an in-use dword and a cipher vector.
void TestUserIndex()
{
    keys::UserIndex index;
    index[0] = keys::UserSlot{.inUse = 1, .vector = MakeRun<8>(0x10)};
    index[7] = keys::UserSlot{.inUse = 0xFFFFFFFF, .vector = MakeRun<8>(0x70)};
    keys::SectorPayload payload = MakePayload();
    keys::WriteUserIndex(index, &payload);
    Check("the first index entry", Hex(std::span(payload).first(12)), "010000001011121314151617");
    Check("the last index entry", Hex(std::span(payload).subspan(84, 12)), "ffffffff7071727374757677");
    Check("the payload after the index stays", payload[96] == MakePayload()[96]);
    keys::UserIndex read = keys::ParseUserIndex(payload);
    bool same = true;
    for (size_t slot = 0; slot < keys::USER_SLOT_COUNT; slot++)
        same = same && read[slot].inUse == index[slot].inUse && read[slot].vector == index[slot].vector;
    Check("the index reads back", same);
}

// --- Account records

// The record of a hard-disk user as its layout, signature and key protection give it, computed apart from this code.
constexpr std::string_view HARD_DISK_RECORD =
    "785634120000090000000000506c61796572204f6e65000000000000010000000102030478626f782e636f6d000000000000000000000000"
    "55534552532e4558414d504c450000000000000000000000c88a65495324e178ddac455bbdb3aa7b4d0000004941844e95df2041";

// The same account as a memory unit holds it.
constexpr std::string_view MEMORY_UNIT_RECORD =
    "785634120000090000000000506c61796572204f6e65000000000000010000000102030478626f782e636f6d000000000000000000000000"
    "55534552532e4558414d504c450000000000000000000000ae1ad59621d7c9f8f03b433be6ca99c94d000000b282f1744ded9aa7";

// The hard-disk record with user flags of 1, signed as such.
constexpr std::string_view FLAGGED_RECORD =
    "785634120000090001000000506c61796572204f6e65000000000000010000000102030478626f782e636f6d000000000000000000000000"
    "55534552532e4558414d504c450000000000000000000000c88a65495324e178ddac455bbdb3aa7b4d00000024b6b2573129aafe";

// An account record is written as its layout says, signed over its plain form with its key encrypted, and read back
// only with the keys of the place it is stored in and only when no rule of the stored form is broken.
void TestAccountRecords()
{
    keys::AccountRecord account = MakeAccount();
    keys::AccountProtection machine = keys::ProtectMachineAccount(HARD_DISK_KEY);
    std::array<std::byte, keys::ACCOUNT_RECORD_BYTES> stored;
    Check("an account is written", keys::WriteAccountRecord(account, machine, stored), keys::Result::SUCCESS);
    Check("a hard-disk account record", Hex(stored), std::string(HARD_DISK_RECORD));
    Check("a memory unit's account record", keys::WriteAccountRecord(account, keys::ProtectMemoryUnitAccount(), stored), keys::Result::SUCCESS);
    Check("a memory unit's account record's bytes", Hex(stored), std::string(MEMORY_UNIT_RECORD));

    keys::AccountRecord read;
    Check("a memory unit's record reads back", keys::ParseAccountRecord(stored, keys::ProtectMemoryUnitAccount(), &read), keys::Result::SUCCESS);
    Check("a memory unit's record's fields", AreAccountsEqual(read, account));
    Check("a memory unit's record under the hard-disk key", keys::ParseAccountRecord(stored, machine, &read), keys::Result::BAD_SIGNATURE);

    std::vector<std::byte> record = FromHex(HARD_DISK_RECORD);
    Check("a hard-disk record reads back", keys::ParseAccountRecord(record, machine, &read), keys::Result::SUCCESS);
    Check("a hard-disk record's fields", AreAccountsEqual(read, account));
    // A sector's payload is longer than the record: the first 108 bytes count.
    std::vector<std::byte> longer = record;
    longer.resize(keys::SECTOR_PAYLOAD_BYTES);
    Check("a record at the start of a payload", keys::ParseAccountRecord(longer, machine, &read), keys::Result::SUCCESS);

    keys::AccountProtection user = keys::ProtectUserAccount(HARD_DISK_KEY, MakeRun<8>(0x33));
    Check("a record under another slot's vector", keys::ParseAccountRecord(record, user, &read), keys::Result::BAD_SIGNATURE);
    Check("a refused record gives an empty account", AreAccountsEqual(read, keys::AccountRecord{}));
    Check("a user's record is written", keys::WriteAccountRecord(account, user, stored), keys::Result::SUCCESS);
    Check("a user's record differs in its key field only",
          std::memcmp(stored.data(), record.data(), 0x50) == 0 && std::memcmp(stored.data() + 0x50, record.data() + 0x50, 16) != 0 &&
              std::memcmp(stored.data() + 0x60, record.data() + 0x60, 12) == 0);
    Check("a user's record reads back", keys::ParseAccountRecord(stored, user, &read) == keys::Result::SUCCESS && AreAccountsEqual(read, account));
    Check("another console's record", keys::ParseAccountRecord(record, keys::ProtectMachineAccount(MakeRun<16>(0x02)), &read),
          keys::Result::BAD_SIGNATURE);

    bool allRefused = true;
    for (size_t offset = 0; offset < record.size(); offset++) {
        std::vector<std::byte> changed = record;
        changed[offset] ^= std::byte{0x01};
        allRefused = allRefused && keys::ParseAccountRecord(changed, machine, &read) == keys::Result::BAD_SIGNATURE;
    }
    Check("a record with any one byte changed", allRefused);
    Check("a short record", keys::ParseAccountRecord(std::span(record).first(107), machine, &read), keys::Result::WRONG_SIZE);
    Check("a stored record with user flags", keys::ParseAccountRecord(FromHex(FLAGGED_RECORD), machine, &read), keys::Result::INVALID_FIELD);

    keys::AccountRecord broken = account;
    broken.userFlags = 1;
    Check("user flags are not stored", keys::WriteAccountRecord(broken, machine, stored), keys::Result::INVALID_FIELD);
    broken = account;
    broken.userOptions |= 0x80000000;
    Check("memory unit option bits are not stored", keys::WriteAccountRecord(broken, machine, stored), keys::Result::INVALID_FIELD);
    broken = account;
    broken.gamertag.fill('A');
    Check("a gamertag without its NUL is not stored", keys::WriteAccountRecord(broken, machine, stored), keys::Result::INVALID_FIELD);
    broken = account;
    broken.domain.fill('A');
    Check("a domain without its NUL is not stored", keys::WriteAccountRecord(broken, machine, stored), keys::Result::INVALID_FIELD);
    broken = account;
    broken.realm.fill('A');
    Check("a realm without its NUL is not stored", keys::WriteAccountRecord(broken, machine, stored), keys::Result::INVALID_FIELD);
}

// --- The first credentials of a machine

// A retail console signs in as its serial number with its unwrapped online key; a development kit, or a console that
// lacks any of the three inputs, as digits made from its Ethernet address with the kits' key.
void TestMachineCredentials()
{
    std::vector<std::byte> address = FromHex("0050f2aabbcc");
    std::span<const std::byte, keys::ETHERNET_ADDRESS_BYTES> ethernetAddress(address);
    keys::ConsoleIdentity identity;
    identity.hardDiskKey = HARD_DISK_KEY;
    identity.hasSerialNumber = true;
    std::memcpy(identity.serialNumber.data(), "123456789012", keys::SERIAL_NUMBER_CHARACTERS);
    identity.hasOnlineKey = true;
    identity.storedOnlineKey = MakeRun<16>(0xC0);

    Check("the online key unwraps", Hex(keys::UnwrapOnlineKey(identity.storedOnlineKey, HARD_DISK_KEY)), "46946e68b44d6f2ca33736eb538cfcf8");
    keys::MachineCredentials credentials = keys::SelectMachineCredentials(identity, ethernetAddress);
    Check("a retail console's name", TextOf(credentials.name), "123456789012");
    Check("a retail console's key", Hex(credentials.key), "46946e68b44d6f2ca33736eb538cfcf8");

    keys::ConsoleIdentity kit = identity;
    kit.developmentKit = true;
    credentials = keys::SelectMachineCredentials(kit, ethernetAddress);
    Check("a development kit's name", TextOf(credentials.name), "844220629903");
    Check("a development kit's key", Hex(credentials.key), "b274d292fe16a0175870db617b02d0ad");

    keys::ConsoleIdentity lacking = identity;
    lacking.hasSerialNumber = false;
    Check("no serial number", TextOf(keys::SelectMachineCredentials(lacking, ethernetAddress).name), "844220629903");
    lacking = identity;
    lacking.hasOnlineKey = false;
    Check("no online key", TextOf(keys::SelectMachineCredentials(lacking, ethernetAddress).name), "844220629903");
    lacking = identity;
    lacking.hardDiskKey = keys::ConsoleKey{};
    Check("no hard-disk key", TextOf(keys::SelectMachineCredentials(lacking, ethernetAddress).name), "844220629903");
}

// --- Accounts on the hard disk

// A console whose configuration sectors are in memory.
class MemoryConsole final : public keys::ConsoleAccess {
public:
    keys::ConsoleIdentity ReadIdentity() override
    {
        keys::ConsoleIdentity identity;
        identity.hardDiskKey = HARD_DISK_KEY;
        return identity;
    }

    keys::TitleIdentity ReadTitleIdentity() override
    {
        return keys::TitleIdentity{};
    }

    bool ReadSector(uint32_t sectorIndex, std::span<std::byte, keys::SECTOR_BYTES> sector) override
    {
        if (failing || sectorIndex >= keys::CONFIGURATION_SECTOR_COUNT)
            return false;
        std::memcpy(sector.data(), sectors[sectorIndex].data(), keys::SECTOR_BYTES);
        return true;
    }

    bool WriteSector(uint32_t sectorIndex, std::span<const std::byte, keys::SECTOR_BYTES> sector) override
    {
        if (failing || sectorIndex >= keys::CONFIGURATION_SECTOR_COUNT)
            return false;
        std::memcpy(sectors[sectorIndex].data(), sector.data(), keys::SECTOR_BYTES);
        return true;
    }

    // Stores a user's record in a slot's sector; the index is written apart.
    void StoreUser(uint32_t slot, const keys::AccountRecord &account, const keys::CipherVector &vector)
    {
        keys::SectorPayload payload{};
        static_cast<void>(keys::WriteAccountRecord(account, keys::ProtectUserAccount(HARD_DISK_KEY, vector),
                                                   std::span(payload).first<keys::ACCOUNT_RECORD_BYTES>()));
        keys::BuildSector(payload, sectors[keys::FIRST_USER_SECTOR + slot]);
    }

    std::array<std::array<std::byte, keys::SECTOR_BYTES>, keys::CONFIGURATION_SECTOR_COUNT> sectors{};
    bool failing = false;
};

// The machine account is saved to and loaded from its sector, and the users are those slots of the index whose
// records are whole, the newer of two records of one user.
void TestAccountStore()
{
    MemoryConsole console;
    keys::AccountRecord account;
    Check("a blank disk has no machine account", keys::LoadMachineAccount(console, "", HARD_DISK_KEY, &account), keys::Result::NOT_A_SECTOR);
    keys::AccountRecord machine = MakeAccount();
    machine.userOptions = 0;
    Check("the machine account is saved", keys::SaveMachineAccount(console, "", HARD_DISK_KEY, machine), keys::Result::SUCCESS);
    Check("the machine account is in sector 1", Hex(std::span(console.sectors[1]).subspan(12, 8)), "7856341200000900");
    Check("the machine account loads", keys::LoadMachineAccount(console, "", HARD_DISK_KEY, &account), keys::Result::SUCCESS);
    Check("the machine account's fields", AreAccountsEqual(account, machine));
    Check("another console's machine account", keys::LoadMachineAccount(console, "", MakeRun<16>(0x02), &account), keys::Result::BAD_SIGNATURE);
    Check("the GSRV environment has its own", keys::LoadMachineAccount(console, "GSRV", HARD_DISK_KEY, &account), keys::Result::NOT_A_SECTOR);
    Check("the GSRV environment's is saved", keys::SaveMachineAccount(console, "GSRV", HARD_DISK_KEY, machine), keys::Result::SUCCESS);
    Check("the GSRV environment's is in sector 13", console.sectors[13] == console.sectors[1]);
    console.failing = true;
    Check("a disk that cannot be read", keys::LoadMachineAccount(console, "", HARD_DISK_KEY, &account), keys::Result::READ_FAILED);
    Check("a disk that cannot be written", keys::SaveMachineAccount(console, "", HARD_DISK_KEY, machine), keys::Result::WRITE_FAILED);
    console.failing = false;
    keys::AccountRecord unstorable = machine;
    unstorable.userFlags = 3;
    Check("an account that cannot be stored", keys::SaveMachineAccount(console, "", HARD_DISK_KEY, unstorable), keys::Result::INVALID_FIELD);

    std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> users;
    Check("a disk without an index has no users", keys::LoadUserAccounts(console, "", HARD_DISK_KEY, users) == 0);
    keys::UserIndex index;
    for (uint32_t slot : {0u, 2u, 3u, 5u, 6u})
        index[slot] = keys::UserSlot{.inUse = 1, .vector = MakeRun<8>(static_cast<uint8_t>(0x10 * slot))};
    keys::SectorPayload payload{};
    keys::WriteUserIndex(index, &payload);
    keys::BuildSector(payload, console.sectors[keys::USER_INDEX_SECTOR]);
    keys::AccountRecord first = MakeAccount();
    keys::AccountRecord second = MakeAccount();
    second.userId = 0x0009000000000002;
    second.gamertag = MakeText<keys::GAMERTAG_BYTES>("Second");
    keys::AccountRecord newer = first;
    newer.stamp = 78;
    newer.passcode = 0;
    console.StoreUser(0, first, index[0].vector);
    console.StoreUser(1, second, index[1].vector);  // not in the index
    console.StoreUser(2, second, index[2].vector);
    console.StoreUser(3, newer, index[3].vector);
    console.StoreUser(5, second, MakeRun<8>(0xEE));  // under another vector than the index names
    // Slot 6 is in the index and its sector is blank.
    size_t count = keys::LoadUserAccounts(console, "", HARD_DISK_KEY, users);
    Check("the users with whole records", count == 2);
    Check("of two records of one user the newer", AreAccountsEqual(users[0], newer));
    Check("the second user", AreAccountsEqual(users[1], second));
    Check("room for one user", keys::LoadUserAccounts(console, "", HARD_DISK_KEY, std::span(users).first(1)) == 1);
}

// --- DER

std::string WriteWith(void (*write)(kerberos::DERWriter *writer))
{
    std::array<std::byte, 2048> buffer;
    kerberos::DERWriter writer(buffer);
    write(&writer);
    return writer.HasOverflowed() ? "overflow" : Hex(writer.GetBytes());
}

std::string WriteInteger(int64_t value)
{
    std::array<std::byte, 16> buffer;
    kerberos::DERWriter writer(buffer);
    writer.WriteInteger(value);
    return Hex(writer.GetBytes());
}

// Integers are written in the fewest bytes, lengths in the shortest form, the request's till time as its text, and all
// read back.
void TestDEREncoding()
{
    Check("DER integer 0", WriteInteger(0), "020100");
    Check("DER integer 127", WriteInteger(127), "02017f");
    Check("DER integer 128", WriteInteger(128), "02020080");
    Check("DER integer 256", WriteInteger(256), "02020100");
    Check("DER integer -1", WriteInteger(-1), "0201ff");
    Check("DER integer -128", WriteInteger(-128), "020180");
    Check("DER integer -129", WriteInteger(-129), "0202ff7f");
    Check("DER integer -131", WriteInteger(-131), "0202ff7d");
    Check("DER integer 0xFFFFFFFF", WriteInteger(0xFFFFFFFF), "020500ffffffff");
    bool same = true;
    for (int64_t value : {int64_t{0}, int64_t{1}, int64_t{-1}, int64_t{127}, int64_t{128}, int64_t{-128}, int64_t{-129}, int64_t{65535},
                          int64_t{0x7FFFFFFF}, int64_t{0xFFFFFFFF}, -int64_t{0x80000000}, INT64_MAX, INT64_MIN}) {
        std::array<std::byte, 16> buffer;
        kerberos::DERWriter writer(buffer);
        writer.WriteInteger(value);
        bool valid = true;
        kerberos::DERReader reader(writer.GetBytes(), &valid);
        same = same && reader.ReadInteger() == value && valid && reader.IsAtEnd();
    }
    Check("DER integers read back", same);

    same = true;
    for (size_t size : {0u, 1u, 127u, 128u, 255u, 256u, 1000u}) {
        std::vector<std::byte> value(size, std::byte{0x5A});
        std::array<std::byte, 1100> buffer;
        kerberos::DERWriter writer(buffer);
        writer.WriteOctetString(value);
        size_t header = size < 128 ? 2 : (size < 256 ? 3 : 4);
        bool valid = true;
        kerberos::DERReader reader(writer.GetBytes(), &valid);
        std::span<const std::byte> read = reader.ReadOctetString();
        same = same && writer.GetBytes().size() == header + size && valid && read.size() == size && std::ranges::equal(read, value);
    }
    Check("DER lengths are the shortest and read back", same);
    Check("a 128-byte length", WriteWith([](kerberos::DERWriter *writer) {
              std::array<std::byte, 128> value{};
              writer->WriteOctetString(value);
          }).substr(0, 6),
          "048180");
    Check("a 256-byte length", WriteWith([](kerberos::DERWriter *writer) {
              std::array<std::byte, 256> value{};
              writer->WriteOctetString(value);
          }).substr(0, 8),
          "04820100");
    Check("nested elements", WriteWith([](kerberos::DERWriter *writer) {
              size_t application = writer->Begin(kerberos::ApplicationTag(10));
              size_t sequence = writer->Begin(kerberos::TAG_SEQUENCE);
              writer->WriteTaggedInteger(1, 5);
              writer->WriteTaggedText(2, "AB");
              writer->End(sequence);
              writer->End(application);
          }),
          "6a0d300ba103020105a2041b024142");
    Check("the request options as a bit string", WriteWith([](kerberos::DERWriter *writer) {
              writer->WriteBitFlags(kerberos::REQUEST_OPTIONS);
          }),
          "03050000010000");
    Check("the till time", WriteWith([](kerberos::DERWriter *writer) {
              writer->WriteTime(kerberos::REQUEST_TILL_TIME);
          }),
          "180f" + Hex(std::as_bytes(std::span(std::string_view("20370913024805Z")))));
    Check("the first second of FILETIME", WriteWith([](kerberos::DERWriter *writer) {
              writer->WriteTime(0);
          }),
          "180f" + Hex(std::as_bytes(std::span(std::string_view("16010101000000Z")))));
    Check("a leap day", WriteWith([](kerberos::DERWriter *writer) {
              writer->WriteTime(uint64_t{13'353'724'799} * kerberos::FILETIME_PER_SECOND);
          }),
          "180f" + Hex(std::as_bytes(std::span(std::string_view("20240229235959Z")))));
    Check("a time past year 9999 is the last one", WriteWith([](kerberos::DERWriter *writer) {
              writer->WriteTime(UINT64_MAX);
          }),
          "180f" + Hex(std::as_bytes(std::span(std::string_view("99991231235959Z")))));

    std::array<std::byte, 32> buffer;
    kerberos::DERWriter writer(buffer);
    writer.WriteTime(kerberos::REQUEST_TILL_TIME);
    writer.WriteBitFlags(0x40810010);
    bool valid = true;
    kerberos::DERReader reader(writer.GetBytes(), &valid);
    uint64_t time = reader.ReadTime();
    Check("a time reads back in whole seconds", valid && time == kerberos::REQUEST_TILL_TIME - kerberos::REQUEST_TILL_TIME % kerberos::FILETIME_PER_SECOND);
    Check("bit flags read back", reader.ReadBitFlags() == 0x40810010 && valid && reader.IsAtEnd());
    Check("the microseconds of a FILETIME", kerberos::GetMicroseconds(0x01DB5A0000ABCDEF) == 532'081);

    std::array<std::byte, 8> small;
    kerberos::DERWriter overflowing(small);
    overflowing.WriteText("too long to fit");
    Check("a writer that runs out of room says so", overflowing.HasOverflowed());
}

// True when reading one element of this kind from the encoding is refused.
bool IsRefused(std::string_view hex, char kind)
{
    std::vector<std::byte> encoded = FromHex(hex);
    bool valid = true;
    kerberos::DERReader reader(encoded, &valid);
    std::array<char, 8> text;
    if (kind == 'i')
        static_cast<void>(reader.ReadInteger());
    else if (kind == 'o')
        static_cast<void>(reader.ReadOctetString());
    else if (kind == 'b')
        static_cast<void>(reader.ReadBitFlags());
    else if (kind == 't')
        static_cast<void>(reader.ReadTime());
    else if (kind == 's')
        reader.ReadText(text);
    else if (kind == 'k')
        reader.Skip();
    else
        static_cast<void>(reader.ReadTaggedInt32(0));
    return !valid;
}

std::string TimeElement(std::string_view text)
{
    return "180f" + Hex(std::as_bytes(std::span(text)));
}

// The reader refuses what is cut, what claims more than the buffer holds, and values outside what a field allows, and
// stays refused once it has refused.
void TestDERRefusals()
{
    Check("an empty buffer", IsRefused("", 'i'));
    Check("a tag without a length", IsRefused("02", 'i'));
    Check("an integer without content", IsRefused("0200", 'i'));
    Check("an integer cut short", IsRefused("020201", 'i'));
    Check("an integer of nine bytes", IsRefused("0209010203040506070809", 'i'));
    Check("another tag than asked for", IsRefused("040100", 'i'));
    Check("the indefinite length", IsRefused("0480000000", 'o'));
    Check("a length of five bytes", IsRefused("04850000000001aa", 'o'));
    Check("a length of four bytes past the end", IsRefused("0484ffffffffaa", 'o'));
    Check("a length whose bytes are cut", IsRefused("048201", 'o'));
    Check("a length longer than it needs to be is taken", !IsRefused("04820001aa", 'o'));
    Check("a bit string without its unused count", IsRefused("0300", 'b'));
    Check("a bit string with eight unused bits", IsRefused("03020800", 'b'));
    Check("a short bit string is taken", !IsRefused("03020040", 'b'));
    Check("a time is taken", !IsRefused(TimeElement("20370913024805Z"), 't'));
    Check("a time without its Z", IsRefused(TimeElement("203709130248050"), 't'));
    Check("a time with a letter", IsRefused(TimeElement("2037091302480AZ"), 't'));
    Check("month 13", IsRefused(TimeElement("20371313024805Z"), 't'));
    Check("February 30", IsRefused(TimeElement("20240230000000Z"), 't'));
    Check("hour 24", IsRefused(TimeElement("20370913244805Z"), 't'));
    Check("second 60", IsRefused(TimeElement("20370913024860Z"), 't'));
    Check("a time before FILETIME starts", IsRefused(TimeElement("16001231235959Z"), 't'));
    Check("a time with a fraction", IsRefused("1811" + Hex(std::as_bytes(std::span(std::string_view("20370913024805.5Z")))), 't'));
    Check("text that fits its field", !IsRefused("1b0741424344454647", 's'));
    Check("text as long as its field", IsRefused("1b084142434445464748", 's'));
    Check("text with a NUL", IsRefused("1b03410042", 's'));
    Check("a tag of more than one byte", IsRefused("1f8101020100", 'k'));
    Check("skipping a cut element", IsRefused("3005020100", 'k'));
    Check("an Int32 is taken", !IsRefused("a00602047fffffff", 'T'));
    Check("an integer outside Int32", IsRefused("a00702050080000000", 'T'));
    Check("a tagged value with more after it", IsRefused("a006020101020101", 'T'));

    std::vector<std::byte> encoded = FromHex("040100020105");
    bool valid = true;
    kerberos::DERReader reader(encoded, &valid);
    static_cast<void>(reader.ReadInteger());
    Check("a reader that refused gives nothing after", reader.ReadOctetString().empty() && reader.Enter(kerberos::TAG_SEQUENCE).IsAtEnd() && !valid);
    valid = true;
    std::vector<std::byte> negative = FromHex("a7060204ffffffff");
    kerberos::DERReader negativeReader(negative, &valid);
    Check("a UInt32 written as a negative Int32", negativeReader.ReadTaggedUInt32(7) == 0xFFFFFFFF && valid);
    std::vector<std::byte> large = FromHex("a707020500ffffffff");
    kerberos::DERReader largeReader(large, &valid);
    Check("a UInt32 above the Int32 range", largeReader.ReadTaggedUInt32(7) == 0xFFFFFFFF && valid);
    std::vector<std::byte> tooLarge = FromHex("a70702050100000000");
    kerberos::DERReader tooLargeReader(tooLarge, &valid);
    Check("an integer above UInt32", tooLargeReader.ReadTaggedUInt32(7) == 0 && !valid);
    // An Int32 is at most four bytes: a client refuses the five an unsigned 32-bit number can take.
    std::vector<std::byte> fiveBytes = FromHex("a707020500fedcba98");
    valid = true;
    kerberos::DERReader fiveReader(fiveBytes, &valid);
    Check("an Int32 of five bytes", fiveReader.ReadTaggedInt32(7) == 0 && !valid);
    std::vector<std::byte> fourBytes = FromHex("a7060204fedcba98");
    valid = true;
    kerberos::DERReader fourReader(fourBytes, &valid);
    Check("an Int32 of four bytes", static_cast<uint32_t>(fourReader.ReadTaggedInt32(7)) == 0xFEDCBA98 && valid);
}

// --- Encryption

const kerberos::Key TEST_KEY = MakeRun<16>(0x10);
const kerberos::Confounder TEST_CONFOUNDER = MakeRun<8>(0xA0);

// RC4-HMAC gives the bytes RFC 4757's definition gives, and refuses data that was changed or is read with another key
// or usage; the keyed checksum gives MIT Kerberos's known answer.
void TestEncryption()
{
    std::string_view text = "RC4-HMAC known answer";
    std::span<const std::byte> plain = std::as_bytes(std::span(text));
    std::vector<std::byte> cipher(plain.size() + kerberos::ENCRYPTION_OVERHEAD_BYTES);
    Check("a message encrypts", kerberos::EncryptMessage(TEST_KEY, 8, TEST_CONFOUNDER, plain, cipher));
    Check("RC4-HMAC's bytes", Hex(cipher), "68ac8f14dbb0c03dc60d897281322afc0a23a42a37c0cebf5c653b87034247daaef962ffb8db4531bc49052bfe");
    std::vector<std::byte> work(cipher.size() - 16);
    std::span<const std::byte> read;
    Check("a message decrypts", kerberos::DecryptMessage(TEST_KEY, 8, cipher, work, &read) && std::ranges::equal(read, plain));
    Check("another usage", !kerberos::DecryptMessage(TEST_KEY, 9, cipher, work, &read) && read.empty());
    Check("another key", !kerberos::DecryptMessage(MakeRun<16>(0x11), 8, cipher, work, &read));
    bool allRefused = true;
    for (size_t offset = 0; offset < cipher.size(); offset++) {
        std::vector<std::byte> changed = cipher;
        changed[offset] ^= std::byte{0x40};
        allRefused = allRefused && !kerberos::DecryptMessage(TEST_KEY, 8, changed, work, &read);
    }
    Check("a message with any one byte changed", allRefused);
    Check("a message shorter than its overhead", !kerberos::DecryptMessage(TEST_KEY, 8, std::span(cipher).first(23), work, &read));
    Check("a work buffer too small", !kerberos::DecryptMessage(TEST_KEY, 8, cipher, std::span(work).first(work.size() - 1), &read));
    Check("a cipher buffer of the wrong size",
          !kerberos::EncryptMessage(TEST_KEY, 8, TEST_CONFOUNDER, plain, std::span(cipher).first(cipher.size() - 1)));
    std::vector<std::byte> emptyCipher(kerberos::ENCRYPTION_OVERHEAD_BYTES);
    std::vector<std::byte> emptyWork(8);
    Check("an empty message goes both ways", kerberos::EncryptMessage(TEST_KEY, 1, TEST_CONFOUNDER, {}, emptyCipher) &&
                                                 kerberos::DecryptMessage(TEST_KEY, 1, emptyCipher, emptyWork, &read) && read.empty());

    // MIT Kerberos, src/lib/crypto/crypto_tests/t_cksums.c: the HMAC-MD5 checksum for the RC4 key type, usage 6.
    std::vector<std::byte> mitKeyBytes = FromHex("f7d3a155af5e238a0b7a871a96ba2ab2");
    kerberos::Key mitKey;
    std::memcpy(mitKey.data(), mitKeyBytes.data(), mitKey.size());
    std::string_view mitText = "seventeen eighteen nineteen twenty";
    kerberos::Key checksum;
    Check("the keyed checksum takes the text", kerberos::ComputeKeyedChecksum(mitKey, 6, std::as_bytes(std::span(mitText)), &checksum));
    Check("the keyed checksum's known answer", Hex(checksum), "eb38cc97e2230f59da4117dc5859d7ec");
    std::array<std::byte, kerberos::MAX_CHECKSUM_DATA_BYTES + 1> tooLong{};
    Check("the keyed checksum's limit", !kerberos::ComputeKeyedChecksum(mitKey, 6, tooLong, &checksum) && checksum == kerberos::Key{});
    Check("the nonce key", Hex(kerberos::DeriveNonceKey(TEST_KEY, 0x12345678)), "3cca4a0fd9adf6bd6d5bbbe1a705cd7a");
    Check("the chained reply key", Hex(kerberos::DeriveChainedReplyKey(TEST_KEY, MakeRun<16>(0x40))), "f72529f07bf713ff0e9491f1f4c82ab5");
}

// --- Names

// An account's client name joins gamertag and domain and replaces spaces; the servers' host names carry the title's
// environment tag.
// Formats a host name into memory that holds other bytes, as a caller's stack does, and tells whether every byte after
// the text is zero.
bool IsHostNamePadded()
{
    alignas(std::array<char, kerberos::HOST_NAME_BYTES>) std::array<std::byte, sizeof(std::array<char, kerberos::HOST_NAME_BYTES>)> memory;
    memory.fill(std::byte{0xA5});
    auto *hostName = new (memory.data()) std::array<char, kerberos::HOST_NAME_BYTES>(kerberos::FormatHostName(kerberos::Server::AUTHENTICATION, ""));
    return std::all_of(hostName->begin() + std::strlen(hostName->data()), hostName->end(), [](char character) {
        return character == '\0';
    });
}

void TestNames()
{
    kerberos::PrincipalName name = kerberos::MakeClientName("Player One", "xbox.com");
    Check("a client name", TextOf(name.components[0]), "Player_One@xbox.com");
    Check("a client name is one enterprise string", name.type == kerberos::NAME_TYPE_ENTERPRISE && name.componentCount == 1);
    Check("a client name without a domain", TextOf(kerberos::MakeClientName("A B C", "").components[0]), "A_B_C");
    Check("the retail machine account server", TextOf(kerberos::FormatHostName(kerberos::Server::MACHINE_ACCOUNTS, "")), "MACS.XBOXLIVE.COM");
    Check("the retail authentication server", TextOf(kerberos::FormatHostName(kerberos::Server::AUTHENTICATION, "")), "AS.XBOXLIVE.COM");
    Check("the retail ticket server", TextOf(kerberos::FormatHostName(kerberos::Server::TICKET_GRANTING, "")), "TGS.XBOXLIVE.COM");
    Check("an environment's server", TextOf(kerberos::FormatHostName(kerberos::Server::AUTHENTICATION, "TEST")), "AS.TEST.XBOXLIVE.COM");
    Check("a tag is at most four characters", TextOf(kerberos::FormatHostName(kerberos::Server::MACHINE_ACCOUNTS, "TOOLONG")),
          "MACS.TOOL.XBOXLIVE.COM");
    // A name is compared as a whole array to tell whether a server's addresses are still its own.
    Check("a host name is zero after its text", IsHostNamePadded());
}

// --- A test server

constexpr uint64_t NOW = 0x01DB5A0000ABCDEF;
constexpr uint32_t NONCE = 0x12345678;
constexpr uint32_t TITLE_ID = 0x4D530064;
constexpr uint32_t TITLE_VERSION = 3;
const kerberos::Key SESSION_KEY = MakeRun<16>(0x30);

// A ticket as a client sees one: an [APPLICATION 1] SEQUENCE around bytes it cannot read.
std::vector<std::byte> MakeTicket(size_t contentBytes, uint8_t fill)
{
    std::vector<std::byte> buffer(contentBytes + 16);
    std::vector<std::byte> content(contentBytes, static_cast<std::byte>(fill));
    kerberos::DERWriter writer(buffer);
    size_t application = writer.Begin(kerberos::ApplicationTag(1));
    size_t sequence = writer.Begin(kerberos::TAG_SEQUENCE);
    writer.WriteOctetString(content);
    writer.End(sequence);
    writer.End(application);
    buffer.resize(writer.GetBytes().size());
    return buffer;
}

kerberos::ReplyPart MakeReplyPart(const kerberos::Key &sessionKey, uint32_t nonce)
{
    kerberos::ReplyPart part;
    part.keyType = kerberos::ENCRYPTION_RC4_HMAC;
    part.key = sessionKey;
    part.nonce = nonce;
    part.flags = 0x40810000;
    part.authenticationTime = uint64_t{13'400'000'000} * kerberos::FILETIME_PER_SECOND;
    part.hasStartTime = true;
    part.startTime = uint64_t{13'400'000'100} * kerberos::FILETIME_PER_SECOND;
    part.endTime = uint64_t{13'400'086'500} * kerberos::FILETIME_PER_SECOND;
    part.serviceRealm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    part.serviceName = kerberos::MakePrincipalName(kerberos::NAME_TYPE_SERVICE_INSTANCE, "krbtgt", "XBOX.COM");
    return part;
}

// A reply as a server sends it: part encrypted under replyKey, with the given ticket and pre-authentication entries.
std::vector<std::byte> MakeReply(kerberos::MessageType type, const kerberos::ReplyPart &part, const kerberos::Key &replyKey,
                                 std::span<const std::byte> ticket, const kerberos::PreauthenticationList &entries,
                                 kerberos::MessageType partType = kerberos::MessageType::UNKNOWN)
{
    std::array<std::byte, 512> plain;
    size_t plainBytes = 0;
    if (partType == kerberos::MessageType::UNKNOWN)
        partType = type;
    static_cast<void>(kerberos::BuildReplyPart(part, partType, plain, &plainBytes));
    std::vector<std::byte> cipher(plainBytes + kerberos::ENCRYPTION_OVERHEAD_BYTES);
    static_cast<void>(kerberos::EncryptMessage(replyKey, kerberos::USAGE_REPLY_PART, TEST_CONFOUNDER, std::span(plain).first(plainBytes), cipher));
    kerberos::KDCReply reply;
    reply.type = type;
    reply.preauthentication = entries;
    reply.clientRealm = MakeText<keys::REALM_BYTES>("USERS.EXAMPLE");
    reply.clientName = kerberos::MakeClientName("Player One", "xbox.com");
    reply.ticket = ticket;
    reply.encryptedPart = kerberos::EncryptedData{.encryptionType = kerberos::ENCRYPTION_RC4_HMAC, .cipher = cipher};
    std::vector<std::byte> datagram(4096);
    size_t size = 0;
    static_cast<void>(kerberos::BuildKDCReply(reply, datagram, &size));
    datagram.resize(size);
    return datagram;
}

// Encrypted data as a pre-authentication entry's value.
std::vector<std::byte> MakeEncryptedEntry(const kerberos::Key &key, uint32_t usage, std::span<const std::byte> plain)
{
    std::vector<std::byte> value(plain.size() + 64);
    size_t size = 0;
    static_cast<void>(kerberos::BuildEncryptedData(key, usage, TEST_CONFOUNDER, plain, value, &size));
    value.resize(size);
    return value;
}

// Opens an entry's encrypted data; empty when it does not open.
std::vector<std::byte> OpenEncryptedEntry(std::span<const std::byte> value, const kerberos::Key &key, uint32_t usage)
{
    kerberos::EncryptedData data;
    if (kerberos::ParseEncryptedData(value, &data) != kerberos::Result::SUCCESS || data.encryptionType != kerberos::ENCRYPTION_RC4_HMAC)
        return {};
    std::vector<std::byte> work(data.cipher.size());
    std::span<const std::byte> plain;
    if (!kerberos::DecryptMessage(key, usage, data.cipher, work, &plain))
        return {};
    return std::vector<std::byte>(plain.begin(), plain.end());
}

std::string ListEntryTypes(const kerberos::PreauthenticationList &list)
{
    std::string types;
    for (size_t index = 0; index < list.count; index++)
        types += (index > 0 ? " " : "") + std::to_string(list.entries[index].type);
    return types;
}

// --- The AS request

kerberos::ASRequestInput MakeASInput()
{
    kerberos::ASRequestInput input;
    input.gamertag = "Player One";
    input.domain = "xbox.com";
    input.realm = "USERS.EXAMPLE";
    input.clientKey = ACCOUNT_KEY;
    input.serviceRealm = "USERS.EXAMPLE";
    input.titleId = TITLE_ID;
    input.titleVersion = TITLE_VERSION;
    input.now = NOW;
    input.nonce = NONCE;
    input.confounder = TEST_CONFOUNDER;
    return input;
}

// The time in a timestamp entry's clear text; 0 when it is not one.
uint64_t ReadTimestamp(std::span<const std::byte> plain)
{
    bool valid = true;
    kerberos::DERReader reader(plain, &valid);
    kerberos::DERReader sequence = reader.Enter(kerberos::TAG_SEQUENCE);
    uint64_t seconds = sequence.ReadTaggedTime(0);
    int64_t microseconds = sequence.ReadTaggedInteger(1);
    return valid ? seconds + static_cast<uint64_t>(microseconds) * kerberos::FILETIME_PER_MICROSECOND : 0;
}

// The client proof and the version entry are the bytes their definitions give; an AS request carries the fields and
// the entries, in their order, that the servers expect, and reads back.
void TestASRequest()
{
    Check("the client proof", Hex(kerberos::MakeClientProof(ACCOUNT_KEY, "Player One", NOW)),
          "efcdab00005adb0155a8dc0f24e1f0cf280eb69748d490ab133a247d24c13293da954197734e0f6112573e1843642bb8");
    std::array<std::byte, 128> version;
    size_t versionBytes = kerberos::WriteClientVersion(kerberos::DeriveNonceKey(ACCOUNT_KEY, NONCE), TITLE_ID, TITLE_VERSION, version);
    Check("the client version entry", Hex(std::span(version).first(versionBytes)),
          "ffce7addd0a561a2eafc628a8d3a87452db2579358626f782056657273696f6e3d312e30302e353834392e3137205469746c653d307834443533303036"
          "34205469746c6556657273696f6e3d3300");
    // An AS request's entry is keyed with nonce 0, whatever nonce the request carries.
    versionBytes = kerberos::WriteClientVersion(kerberos::DeriveNonceKey(ACCOUNT_KEY, 0), TITLE_ID, TITLE_VERSION, version);
    Check("a version buffer too small", kerberos::WriteClientVersion(TEST_KEY, TITLE_ID, TITLE_VERSION, std::span(version).first(40)) == 0);

    kerberos::ASRequestInput input = MakeASInput();
    std::array<std::byte, kerberos::MAX_MESSAGE_BYTES> datagram;
    size_t size = 0;
    Check("an AS request is built", kerberos::BuildASRequest(input, datagram, &size), kerberos::Result::SUCCESS);
    std::span<const std::byte> message = std::span(datagram).first(size);
    Check("an AS request starts with its tag", kerberos::IdentifyMessage(message) == kerberos::MessageType::AS_REQUEST);
    kerberos::KDCRequest request;
    Check("an AS request reads back", kerberos::ParseKDCRequest(message, &request), kerberos::Result::SUCCESS);
    Check("the first request's entries", ListEntryTypes(request.preauthentication), "204 206 2 131");
    Check("an AS request's PAC request entry", Hex(kerberos::FindPreauthentication(request.preauthentication, 131)->value),
          "300fa0030101ffa10830060201" "0d02010e");
    Check("the request's options and till time",
          request.options == kerberos::REQUEST_OPTIONS && !request.hasFromTime && !request.hasRenewTime &&
              request.tillTime == kerberos::REQUEST_TILL_TIME - kerberos::REQUEST_TILL_TIME % kerberos::FILETIME_PER_SECOND);
    Check("the request's client name", request.hasClientName && request.clientName.type == 10 && request.clientName.componentCount == 1 &&
                                           TextOf(request.clientName.components[0]) == "Player_One@xbox.com");
    Check("the request's realm", TextOf(request.realm), "USERS.EXAMPLE");
    Check("the request's service name", request.serviceName.type == 2 && request.serviceName.componentCount == 2 &&
                                            TextOf(request.serviceName.components[0]) == "krbtgt" &&
                                            TextOf(request.serviceName.components[1]) == "USERS.EXAMPLE");
    Check("the request's nonce and encryption type",
          request.nonce == NONCE && request.encryptionTypeCount == 1 && request.encryptionTypes[0] == kerberos::ENCRYPTION_RC4_HMAC);
    Check("the proof entry", std::ranges::equal(kerberos::FindPreauthentication(request.preauthentication, 204)->value,
                                                kerberos::MakeClientProof(ACCOUNT_KEY, "Player One", NOW)));
    Check("the version entry is keyed with nonce 0",
          std::ranges::equal(kerberos::FindPreauthentication(request.preauthentication, 206)->value, std::span(version).first(versionBytes)));
    std::vector<std::byte> timestamp =
        OpenEncryptedEntry(kerberos::FindPreauthentication(request.preauthentication, 2)->value, ACCOUNT_KEY, kerberos::USAGE_TIMESTAMP);
    Check("the timestamp opens with the client's key", ReadTimestamp(timestamp) == NOW - NOW % kerberos::FILETIME_PER_MICROSECOND);
    Check("the reply key of a first request is the client's", kerberos::SelectReplyKey(input) == ACCOUNT_KEY);

    // A nonce with its top bit set travels as a negative INTEGER of four bytes, with no zero byte in front.
    input.nonce = 0xFEDCBA98;
    Check("a request with a high nonce", kerberos::BuildASRequest(input, datagram, &size), kerberos::Result::SUCCESS);
    Check("a high nonce reads back",
          kerberos::ParseKDCRequest(std::span(datagram).first(size), &request) == kerberos::Result::SUCCESS && request.nonce == 0xFEDCBA98);
    Check("a high nonce is four bytes", Hex(request.body).find("a7060204fedcba98") != std::string::npos);
    Check("the version entry does not follow the nonce",
          std::ranges::equal(kerberos::FindPreauthentication(request.preauthentication, 206)->value, std::span(version).first(versionBytes)));
    input.nonce = 0x00000080;
    static_cast<void>(kerberos::BuildASRequest(input, datagram, &size));
    static_cast<void>(kerberos::ParseKDCRequest(std::span(datagram).first(size), &request));
    Check("a nonce of 0x80 keeps its sign byte", Hex(request.body).find("a70402020080") != std::string::npos);

    // Chained to a ticket, with an echo.
    std::vector<std::byte> ticket = MakeTicket(700, 0x77);
    std::vector<std::byte> echo = FromHex("0102030405060708090a0b0c");
    input = MakeASInput();
    input.gamertag = "123456789012";
    input.domain = "";
    input.realm = "XBOX.COM";
    input.serviceRealm = kerberos::COMBINED_TICKET_REALM;
    input.previousTicket = ticket;
    input.previousSessionKey = SESSION_KEY;
    input.echo = echo;
    Check("a chained request is built", kerberos::BuildASRequest(input, datagram, &size), kerberos::Result::SUCCESS);
    Check("a chained request reads back", kerberos::ParseKDCRequest(std::span(datagram).first(size), &request), kerberos::Result::SUCCESS);
    Check("a chained request's entries", ListEntryTypes(request.preauthentication), "205 204 206 2 130 131");
    Check("the echo entry", std::ranges::equal(kerberos::FindPreauthentication(request.preauthentication, 205)->value, echo));
    std::span<const std::byte> previous = kerberos::FindPreauthentication(request.preauthentication, 130)->value;
    bool valid = true;
    kerberos::DERReader tickets = kerberos::DERReader(previous, &valid).Enter(kerberos::TAG_SEQUENCE);
    Check("the previous ticket entry holds the ticket", valid && std::ranges::equal(tickets.GetRemaining(), ticket));
    Check("a machine's client name is its name alone", TextOf(request.clientName.components[0]), "123456789012");
    Check("the last request's service name", TextOf(request.serviceName.components[1]), "XBOX.COM");
    kerberos::Key chainedKey = kerberos::DeriveChainedReplyKey(ACCOUNT_KEY, SESSION_KEY);
    Check("the reply key of a chained request", kerberos::SelectReplyKey(input) == chainedKey);
    std::span<const std::byte> timestampValue = kerberos::FindPreauthentication(request.preauthentication, 2)->value;
    Check("a chained timestamp opens with the chained key", !OpenEncryptedEntry(timestampValue, chainedKey, kerberos::USAGE_TIMESTAMP).empty());
    Check("a chained timestamp does not open with the client's key", OpenEncryptedEntry(timestampValue, ACCOUNT_KEY, kerberos::USAGE_TIMESTAMP).empty());

    Check("a buffer too small for the request", kerberos::BuildASRequest(input, std::span(datagram).first(size - 1), &size),
          kerberos::Result::BUFFER_TOO_SMALL);
    Check("a refused build writes no size", size == 0);
    kerberos::ASRequestInput broken = MakeASInput();
    broken.gamertag = "";
    Check("a request without a gamertag", kerberos::BuildASRequest(broken, datagram, &size), kerberos::Result::INVALID_INPUT);
    broken.gamertag = "SixteenCharacter";
    Check("a gamertag of 16 characters", kerberos::BuildASRequest(broken, datagram, &size), kerberos::Result::INVALID_INPUT);
    broken = MakeASInput();
    broken.realm = "A.REALM.OF.24.CHARACTERS";
    Check("a realm of 24 characters", kerberos::BuildASRequest(broken, datagram, &size), kerberos::Result::INVALID_INPUT);
    broken = MakeASInput();
    std::vector<std::byte> longTicket = MakeTicket(1100, 0x11);
    broken.previousTicket = longTicket;
    Check("a previous ticket above the limit", kerberos::BuildASRequest(broken, datagram, &size), kerberos::Result::INVALID_INPUT);
    broken = MakeASInput();
    std::vector<std::byte> longEcho(41);
    broken.echo = longEcho;
    Check("an echo above the limit", kerberos::BuildASRequest(broken, datagram, &size), kerberos::Result::INVALID_INPUT);
}

// --- AS replies

// What a client keeps of a reply is its ticket, session key, names and times, and it refuses a reply for another
// nonce, with another key type, under another key, or with a ticket above the limit.
void TestTicketGrant()
{
    std::vector<std::byte> ticket = MakeTicket(600, 0x42);
    kerberos::ReplyPart part = MakeReplyPart(SESSION_KEY, NONCE);
    std::vector<std::byte> datagram = MakeReply(kerberos::MessageType::AS_REPLY, part, ACCOUNT_KEY, ticket, {});
    Check("an AS reply fits a datagram", datagram.size() <= kerberos::MAX_MESSAGE_BYTES);
    kerberos::KDCReply reply;
    Check("an AS reply reads back", kerberos::ParseKDCReply(datagram, &reply), kerberos::Result::SUCCESS);
    Check("the reply's type", reply.type == kerberos::MessageType::AS_REPLY && reply.preauthentication.count == 0);
    std::array<uint32_t, 3> nonces = {0x11111111, NONCE, 0x33333333};
    kerberos::TicketGrant grant;
    Check("the reply opens", kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, nonces, &grant), kerberos::Result::SUCCESS);
    Check("the ticket is kept as received", grant.ticketBytes == ticket.size() && std::memcmp(grant.ticket.data(), ticket.data(), ticket.size()) == 0);
    Check("the session key", grant.sessionKey == SESSION_KEY);
    Check("the client's name and realm", TextOf(grant.clientName.components[0]) == "Player_One@xbox.com" && TextOf(grant.clientRealm) == "USERS.EXAMPLE");
    Check("the ticket's life", grant.startTime == part.startTime && grant.endTime == part.endTime);

    std::array<uint32_t, 2> otherNonces = {0x11111111, 0x33333333};
    Check("a reply to another request", kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, otherNonces, &grant), kerberos::Result::NONCE_MISMATCH);
    Check("a refused reply leaves no ticket", grant.ticketBytes == 0 && grant.sessionKey == kerberos::Key{});
    Check("a reply under another key", kerberos::ReadTicketGrant(reply, TEST_KEY, nonces, &grant), kerberos::Result::INTEGRITY_FAILED);

    datagram = MakeReply(kerberos::MessageType::AS_REPLY, part, ACCOUNT_KEY, ticket, {}, kerberos::MessageType::TGS_REPLY);
    Check("a part tagged for the other reply is taken", kerberos::ParseKDCReply(datagram, &reply) == kerberos::Result::SUCCESS &&
                                                             kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, nonces, &grant) == kerberos::Result::SUCCESS);

    kerberos::ReplyPart changed = part;
    changed.hasStartTime = false;
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, changed, ACCOUNT_KEY, ticket, {});
    Check("a reply without a start time starts when it was made",
          kerberos::ParseKDCReply(datagram, &reply) == kerberos::Result::SUCCESS &&
              kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, nonces, &grant) == kerberos::Result::SUCCESS && grant.startTime == part.authenticationTime);
    changed = part;
    changed.keyType = 18;
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, changed, ACCOUNT_KEY, ticket, {});
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("a session key of another type", kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, nonces, &grant), kerberos::Result::UNSUPPORTED_ENCRYPTION);
    changed = part;
    changed.key = std::span(SESSION_KEY).first(8);
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, changed, ACCOUNT_KEY, ticket, {});
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("a session key of 8 bytes", kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, nonces, &grant), kerberos::Result::UNSUPPORTED_ENCRYPTION);

    std::vector<std::byte> longTicket = MakeTicket(1100, 0x42);
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, part, ACCOUNT_KEY, longTicket, {});
    Check("a reply with a long ticket still parses", kerberos::ParseKDCReply(datagram, &reply), kerberos::Result::SUCCESS);
    Check("a ticket above the limit is not kept", kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, nonces, &grant), kerberos::Result::WRONG_SIZE);

    datagram = MakeReply(kerberos::MessageType::AS_REPLY, part, ACCOUNT_KEY, ticket, {});
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    reply.encryptedPart.encryptionType = 18;
    Check("a reply encrypted with another type", kerberos::ReadTicketGrant(reply, ACCOUNT_KEY, nonces, &grant),
          kerberos::Result::UNSUPPORTED_ENCRYPTION);
    kerberos::KDCRequest request;
    Check("a reply is no request", kerberos::ParseKDCRequest(datagram, &request), kerberos::Result::WRONG_MESSAGE);
    std::vector<std::byte> notATicket = FromHex("3003020105");
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, part, ACCOUNT_KEY, notATicket, {});
    Check("a reply whose ticket is not one", kerberos::ParseKDCReply(datagram, &reply), kerberos::Result::MALFORMED);
}

// A machine's new account comes encrypted under the nonce key of its first credentials, and is refused when it is
// missing, of another size or under another nonce.
void TestAccountCreation()
{
    keys::AccountRecord created;
    created.userId = 0xFA00000000001234;
    created.gamertag = MakeText<keys::GAMERTAG_BYTES>("MACHINE.0001234");
    created.domain = MakeText<keys::DOMAIN_BYTES>("xbox.com");
    created.realm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    created.key = MakeRun<16>(0xD0);
    std::array<std::byte, kerberos::ACCOUNT_CREATION_BYTES> record;
    kerberos::WriteAccountCreation(created, record);
    Check("the account creation record's start", Hex(std::span(record).first(24)), "34120000000000fa4d414348494e452e3030303132333400");
    Check("the account creation record's key", Hex(std::span(record).last(16)), Hex(created.key));
    keys::AccountRecord account;
    Check("the record reads back", kerberos::ParseAccountCreation(record, &account) == kerberos::Result::SUCCESS && AreAccountsEqual(account, created));
    Check("a record of another size", kerberos::ParseAccountCreation(std::span(record).first(83), &account), kerberos::Result::WRONG_SIZE);
    std::array<std::byte, kerberos::ACCOUNT_CREATION_BYTES> unterminated = record;
    std::fill_n(unterminated.begin() + 0x08, 16, std::byte{'A'});
    Check("a record whose name has no NUL", kerberos::ParseAccountCreation(unterminated, &account), kerberos::Result::MALFORMED);

    kerberos::Key nonceKey = kerberos::DeriveNonceKey(TEST_KEY, NONCE);
    std::vector<std::byte> entry = MakeEncryptedEntry(nonceKey, kerberos::USAGE_ACCOUNT_CREATION, record);
    kerberos::PreauthenticationList entries;
    entries.entries[0] = kerberos::PreauthenticationEntry{.type = kerberos::PREAUTHENTICATION_ACCOUNT_CREATION, .value = entry};
    entries.count = 1;
    std::vector<std::byte> ticket = MakeTicket(300, 0x42);
    std::vector<std::byte> datagram = MakeReply(kerberos::MessageType::AS_REPLY, MakeReplyPart(SESSION_KEY, NONCE), TEST_KEY, ticket, entries);
    kerberos::KDCReply reply;
    Check("a reply with an account reads back", kerberos::ParseKDCReply(datagram, &reply), kerberos::Result::SUCCESS);
    std::array<uint32_t, 2> nonces = {0x0BADF00D, NONCE};
    Check("the new account opens", kerberos::ReadAccountCreation(reply, TEST_KEY, nonces, &account), kerberos::Result::SUCCESS);
    Check("the new account's fields", AreAccountsEqual(account, created));
    std::array<std::byte, keys::ACCOUNT_RECORD_BYTES> stored;
    Check("the new account can be stored", keys::WriteAccountRecord(account, keys::ProtectMachineAccount(HARD_DISK_KEY), stored), keys::Result::SUCCESS);
    std::array<uint32_t, 1> otherNonces = {0x0BADF00D};
    Check("an account for another request", kerberos::ReadAccountCreation(reply, TEST_KEY, otherNonces, &account), kerberos::Result::INTEGRITY_FAILED);
    Check("an account under another key", kerberos::ReadAccountCreation(reply, ACCOUNT_KEY, nonces, &account), kerberos::Result::INTEGRITY_FAILED);
    Check("a refused account is empty", AreAccountsEqual(account, keys::AccountRecord{}));

    datagram = MakeReply(kerberos::MessageType::AS_REPLY, MakeReplyPart(SESSION_KEY, NONCE), TEST_KEY, ticket, {});
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("a reply without an account", kerberos::ReadAccountCreation(reply, TEST_KEY, nonces, &account), kerberos::Result::MISSING_DATA);
    entry = MakeEncryptedEntry(nonceKey, kerberos::USAGE_ACCOUNT_CREATION, std::span(record).first(83));
    entries.entries[0].value = entry;
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, MakeReplyPart(SESSION_KEY, NONCE), TEST_KEY, ticket, entries);
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("an account entry of another size", kerberos::ReadAccountCreation(reply, TEST_KEY, nonces, &account), kerberos::Result::WRONG_SIZE);
    entry = MakeEncryptedEntry(nonceKey, kerberos::USAGE_SERVICE_ADDRESSES, record);
    entries.entries[0].value = entry;
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, MakeReplyPart(SESSION_KEY, NONCE), TEST_KEY, ticket, entries);
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("an account entry under another usage", kerberos::ReadAccountCreation(reply, TEST_KEY, nonces, &account), kerberos::Result::INTEGRITY_FAILED);
    std::vector<std::byte> notEncrypted = FromHex("0403010203");
    entries.entries[0].value = notEncrypted;
    datagram = MakeReply(kerberos::MessageType::AS_REPLY, MakeReplyPart(SESSION_KEY, NONCE), TEST_KEY, ticket, entries);
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("an account entry that is not encrypted data", kerberos::ReadAccountCreation(reply, TEST_KEY, nonces, &account), kerberos::Result::MALFORMED);
}

// --- The TGS exchange

kerberos::TicketGrant MakeCombinedTicket()
{
    kerberos::TicketGrant grant;
    std::vector<std::byte> ticket = MakeTicket(800, 0x66);
    std::memcpy(grant.ticket.data(), ticket.data(), ticket.size());
    grant.ticketBytes = ticket.size();
    grant.sessionKey = SESSION_KEY;
    grant.clientName = kerberos::MakePrincipalName(kerberos::NAME_TYPE_ENTERPRISE, "MACHINE.0001234@xbox.com");
    grant.clientRealm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    return grant;
}

kerberos::ServiceRequest MakeServiceRequest()
{
    kerberos::ServiceRequest services;
    services.titleId = TITLE_ID;
    services.titleVersion = TITLE_VERSION;
    services.gameRegion = 7;
    services.userIds = {0x0009000000000002, 0x0009000012345678, 0, 0};
    services.serviceCount = 4;
    services.serviceIds = {1, 2, 15, 18};
    return services;
}

// A TGS request names the first service, proves the combined ticket with an authenticator that carries the body's
// MD5 and the nonce, and carries the service request and the version under the nonce key of the ticket's session key.
void TestTGSRequest()
{
    kerberos::ServiceRequest services = MakeServiceRequest();
    std::array<std::byte, kerberos::SERVICE_REQUEST_BYTES> record;
    Check("the service request is written", kerberos::WriteServiceRequest(services, record));
    Check("the service request record's start", Hex(std::span(record).first(0x18)), "01006c0001000000d91611006400534d0300000007000000");
    Check("the service request record's users", Hex(std::span(record).subspan(0x18, 16)), "02000000000009007856341200000900");
    Check("the service request record's services", Hex(std::span(record).subspan(0x38, 20)), "0400000001000000020000000f00000012000000");
    kerberos::ServiceRequest readServices;
    Check("the service request reads back", kerberos::ParseServiceRequest(record, &readServices) == kerberos::Result::SUCCESS &&
                                                readServices.titleId == TITLE_ID && readServices.titleVersion == TITLE_VERSION &&
                                                readServices.gameRegion == 7 && readServices.userIds == services.userIds &&
                                                readServices.serviceCount == 4 && readServices.serviceIds == services.serviceIds);
    Check("a service request of another size", kerberos::ParseServiceRequest(std::span(record).first(107), &readServices), kerberos::Result::WRONG_SIZE);
    std::array<std::byte, kerberos::SERVICE_REQUEST_BYTES> changedRecord = record;
    changedRecord[0] = std::byte{2};
    Check("a service request of another version", kerberos::ParseServiceRequest(changedRecord, &readServices), kerberos::Result::MALFORMED);
    changedRecord = record;
    changedRecord[0x38] = std::byte{17};
    Check("a service request of 17 services", kerberos::ParseServiceRequest(changedRecord, &readServices), kerberos::Result::MALFORMED);

    // Thirteen to sixteen ids travel in the compact form: the ids below 256 as bytes, the others in four 32-bit slots.
    kerberos::ServiceRequest many = MakeServiceRequest();
    many.serviceCount = 14;
    many.serviceIds = {1, 2, 4, 6, 7, 8, 9, 12, 13, 14, 15, 16, 18, 0x4D530064};
    std::array<std::byte, kerberos::SERVICE_REQUEST_BYTES> compactRecord;
    Check("a request for 14 services is written", kerberos::WriteServiceRequest(many, compactRecord));
    Check("the compact list", Hex(std::span(compactRecord).subspan(0x38)),
          "0e000000" "010204060708090c0d0e0f10" "0000000000000000000000000000000000000000" "120000006400534d0000000000000000");
    Check("the compact list reads back", kerberos::ParseServiceRequest(compactRecord, &readServices) == kerberos::Result::SUCCESS &&
                                             readServices.serviceCount == 14 && readServices.serviceIds == many.serviceIds);
    kerberos::ServiceList list;
    Check("a compact list is arranged", kerberos::ArrangeServiceList(std::span(many.serviceIds).first(14), &list) && list.compact &&
                                            list.firstCount == 12 && list.extraCount == 2 && list.ids[12] == 18 && list.ids[13] == 0x4D530064);
    Check("a slot is found by its id", kerberos::FindServiceSlot(list, 16) == 11 && kerberos::FindServiceSlot(list, 18) == 12 &&
                                           kerberos::FindServiceSlot(list, 3) == kerberos::SERVICE_SLOTS);
    Check("the first one-byte id names the ticket", kerberos::GetNamedService(list) == 1);
    std::array<uint32_t, 13> wideIds = {0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107, 0x108, 0x109, 0x10A, 0x10B, 0x10C};
    Check("more wide ids than the compact form holds", !kerberos::ArrangeServiceList(wideIds, &list));
    std::array<uint32_t, 13> fewWideIds = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0x100, 0x101, 0x102, 0x103};
    Check("nine bytes and four wide ids", kerberos::ArrangeServiceList(fewWideIds, &list) && list.firstCount == 9 && list.extraCount == 4);
    Check("twelve ids stay in the wide form", kerberos::ArrangeServiceList(std::span(wideIds).first(12), &list) && !list.compact &&
                                                  list.firstCount == 12 && kerberos::GetNamedService(list) == 0x100);
    Check("an empty list", !kerberos::ArrangeServiceList({}, &list));

    kerberos::TicketGrant combined = MakeCombinedTicket();
    kerberos::TGSRequestInput input;
    input.combinedTicket = &combined;
    input.services = services;
    input.now = NOW;
    input.nonce = NONCE;
    input.authenticatorConfounder = TEST_CONFOUNDER;
    input.serviceRequestConfounder = MakeRun<8>(0xB0);
    std::array<std::byte, kerberos::MAX_MESSAGE_BYTES> datagram;
    size_t size = 0;
    Check("a TGS request is built", kerberos::BuildTGSRequest(input, datagram, &size), kerberos::Result::SUCCESS);
    kerberos::KDCRequest request;
    Check("a TGS request reads back", kerberos::ParseKDCRequest(std::span(datagram).first(size), &request), kerberos::Result::SUCCESS);
    Check("a TGS request's type", request.type == kerberos::MessageType::TGS_REQUEST && !request.hasClientName);
    Check("a TGS request's entries", ListEntryTypes(request.preauthentication), "201 206 1 131");
    Check("a TGS request's PAC request entry", Hex(kerberos::FindPreauthentication(request.preauthentication, 131)->value), "3005a003010100");
    Check("a TGS request's realm", TextOf(request.realm), "XBOX.COM");
    Check("a TGS request's service name", request.serviceName.type == 2 && request.serviceName.componentCount == 2 &&
                                              TextOf(request.serviceName.components[0]) == "sg" && TextOf(request.serviceName.components[1]) == "S1");
    Check("a TGS request's only time is till", !request.hasFromTime && !request.hasRenewTime && request.nonce == NONCE &&
                                                 request.tillTime / kerberos::FILETIME_PER_SECOND ==
                                                     kerberos::REQUEST_TILL_TIME / kerberos::FILETIME_PER_SECOND);

    kerberos::APRequest proof;
    Check("the ticket entry is an AP-REQ", kerberos::ParseAPRequest(kerberos::FindPreauthentication(request.preauthentication, 1)->value, &proof),
          kerberos::Result::SUCCESS);
    Check("the AP-REQ's options and ticket", proof.options == 0 && std::ranges::equal(proof.ticket, std::span(combined.ticket).first(combined.ticketBytes)));
    std::vector<std::byte> work(proof.authenticator.cipher.size());
    std::span<const std::byte> plain;
    Check("the authenticator opens with the session key",
          kerberos::DecryptMessage(SESSION_KEY, kerberos::USAGE_TICKET_AUTHENTICATOR, proof.authenticator.cipher, work, &plain));
    kerberos::Authenticator authenticator;
    Check("the authenticator reads back", kerberos::ParseAuthenticator(plain, &authenticator), kerberos::Result::SUCCESS);
    Check("the authenticator's names", TextOf(authenticator.clientRealm) == "XBOX.COM" && authenticator.clientName.type == 10 &&
                                           TextOf(authenticator.clientName.components[0]) == "MACHINE.0001234@xbox.com");
    Check("the authenticator's checksum is the body's MD5",
          authenticator.hasChecksum && authenticator.checksumType == kerberos::CHECKSUM_MD5 &&
              std::ranges::equal(authenticator.checksum, crypto::hash::HashBytesMD5(request.body)));
    Check("the authenticator's time and sequence number", authenticator.clientTime == NOW - NOW % kerberos::FILETIME_PER_MICROSECOND &&
                                                              authenticator.hasSequenceNumber && authenticator.sequenceNumber == NONCE);

    kerberos::Key nonceKey = kerberos::DeriveNonceKey(SESSION_KEY, NONCE);
    std::vector<std::byte> sent =
        OpenEncryptedEntry(kerberos::FindPreauthentication(request.preauthentication, 201)->value, nonceKey, kerberos::USAGE_SERVICE_REQUEST);
    Check("the service request entry opens with the nonce key", std::ranges::equal(sent, record));
    std::array<std::byte, 128> version;
    size_t versionBytes = kerberos::WriteClientVersion(nonceKey, TITLE_ID, TITLE_VERSION, version);
    Check("the version entry is under the nonce key",
          std::ranges::equal(kerberos::FindPreauthentication(request.preauthentication, 206)->value, std::span(version).first(versionBytes)));

    // The authenticator's sequence number is the nonce as an unsigned number: five bytes when its top bit is set,
    // where the body's nonce takes four.
    input.nonce = 0xFEDCBA98;
    Check("a TGS request with a high nonce", kerberos::BuildTGSRequest(input, datagram, &size), kerberos::Result::SUCCESS);
    static_cast<void>(kerberos::ParseKDCRequest(std::span(datagram).first(size), &request));
    Check("its nonce is four bytes", request.nonce == 0xFEDCBA98 && Hex(request.body).find("a7060204fedcba98") != std::string::npos);
    static_cast<void>(kerberos::ParseAPRequest(kerberos::FindPreauthentication(request.preauthentication, 1)->value, &proof));
    static_cast<void>(kerberos::DecryptMessage(SESSION_KEY, kerberos::USAGE_TICKET_AUTHENTICATOR, proof.authenticator.cipher, work, &plain));
    Check("its sequence number is five bytes", Hex(plain).find("a707020500fedcba98") != std::string::npos);
    input.nonce = NONCE;

    input.services = many;
    Check("a TGS request for 14 services is built", kerberos::BuildTGSRequest(input, datagram, &size), kerberos::Result::SUCCESS);
    static_cast<void>(kerberos::ParseKDCRequest(std::span(datagram).first(size), &request));
    sent = OpenEncryptedEntry(kerberos::FindPreauthentication(request.preauthentication, 201)->value, nonceKey, kerberos::USAGE_SERVICE_REQUEST);
    Check("its service request is the compact record", std::ranges::equal(sent, compactRecord));
    input.services = services;
    input.services.serviceIds[0] = 20;
    input.services.serviceCount = 1;
    static_cast<void>(kerberos::BuildTGSRequest(input, datagram, &size));
    static_cast<void>(kerberos::ParseKDCRequest(std::span(datagram).first(size), &request));
    Check("the first service names the ticket", TextOf(request.serviceName.components[1]), "S20");
    input.services = services;
    // A datagram has room for a ticket of some 800 bytes beside the rest of the request, not for the longest a client
    // keeps.
    kerberos::TicketGrant longest = MakeCombinedTicket();
    std::vector<std::byte> longestTicket = MakeTicket(1012, 0x66);
    std::memcpy(longest.ticket.data(), longestTicket.data(), longestTicket.size());
    longest.ticketBytes = longestTicket.size();
    input.combinedTicket = &longest;
    Check("the longest ticket a client keeps", longestTicket.size() == kerberos::MAX_TICKET_BYTES);
    Check("a TGS request with the longest ticket", kerberos::BuildTGSRequest(input, datagram, &size), kerberos::Result::BUFFER_TOO_SMALL);

    input.combinedTicket = nullptr;
    Check("a TGS request without a ticket", kerberos::BuildTGSRequest(input, datagram, &size), kerberos::Result::INVALID_INPUT);
    input.combinedTicket = &combined;
    input.services.serviceCount = 0;
    Check("a TGS request without services", kerberos::BuildTGSRequest(input, datagram, &size), kerberos::Result::INVALID_INPUT);
    input.services.serviceCount = 17;
    Check("a TGS request for 17 services", kerberos::BuildTGSRequest(input, datagram, &size), kerberos::Result::INVALID_INPUT);
    input.services.serviceCount = 4;
    Check("a buffer too small for a TGS request", kerberos::BuildTGSRequest(input, std::span(datagram).first(900), &size),
          kerberos::Result::BUFFER_TOO_SMALL);
}

kerberos::ServiceAddresses MakeServiceAddresses()
{
    kerberos::ServiceAddresses addresses;
    addresses.userResults = {0, 0x80151200, 0, 0};
    addresses.userFlags = {0x00010100, 0, 0, 0};
    addresses.bandwidth = 0x0001F405;
    addresses.gatewayAddress = {std::byte{192}, std::byte{0}, std::byte{2}, std::byte{17}};
    addresses.services[0] = kerberos::ServiceResult{.serviceId = 1, .result = kerberos::SERVICE_GRANTED, .port = 3072};
    addresses.services[1] = kerberos::ServiceResult{.serviceId = 15, .result = kerberos::SERVICE_ASK_AGAIN, .port = 0};
    addresses.services[11] = kerberos::ServiceResult{.serviceId = 18, .result = 0x80151100, .port = 0xABCD};
    return addresses;
}

bool AreAddressesEqual(const kerberos::ServiceAddresses &first, const kerberos::ServiceAddresses &second)
{
    bool same = first.result == second.result && first.userResults == second.userResults && first.userFlags == second.userFlags &&
                first.bandwidth == second.bandwidth && first.gatewayAddress == second.gatewayAddress;
    for (size_t index = 0; index < kerberos::SERVICE_SLOTS; index++) {
        same = same && first.services[index].serviceId == second.services[index].serviceId &&
               first.services[index].result == second.services[index].result && first.services[index].port == second.services[index].port;
    }
    return same;
}

// A TGS reply's service addresses come under the nonce key of the combined ticket's session key, and its ticket and
// gateway key open with the session key itself.
void TestTGSReply()
{
    kerberos::ServiceAddresses addresses = MakeServiceAddresses();
    std::array<std::byte, kerberos::SERVICE_ADDRESSES_BYTES> record;
    kerberos::WriteServiceAddresses(addresses, false, record);
    Check("the service addresses record's results", Hex(std::span(record).first(0x28)),
          "00000000000000000012158000000000000000000001010000000000000000000000000005f40100");
    Check("the gateway address is at 0x48", Hex(std::span(record).subspan(0x48, 4)), "c0000211");
    Check("the first service is at 0x50", Hex(std::span(record).subspan(0x50, 12)), "0100000000000000000c0000");
    Check("the last service ends the record", Hex(std::span(record).last(12)), "1200000000111580cdab0000");
    kerberos::ServiceAddresses read;
    Check("the service addresses read back",
          kerberos::ParseServiceAddresses(record, false, &read) == kerberos::Result::SUCCESS && AreAddressesEqual(read, addresses));
    Check("service addresses of another size", kerberos::ParseServiceAddresses(std::span(record).first(223), false, &read),
          kerberos::Result::WRONG_SIZE);

    // A client looks its own ids up: among as many entries as it sent ids, taking the first match, and an id without an
    // entry has no answer.
    kerberos::ServiceList serviceList;
    std::array<uint32_t, 4> asked = {1, 2, 15, 18};
    static_cast<void>(kerberos::ArrangeServiceList(asked, &serviceList));
    kerberos::ServiceAddresses shuffled;
    shuffled.services[0] = kerberos::ServiceResult{.serviceId = 15, .result = kerberos::SERVICE_ASK_AGAIN, .port = 0};
    shuffled.services[1] = kerberos::ServiceResult{.serviceId = 1, .result = kerberos::SERVICE_GRANTED, .port = 3072};
    shuffled.services[2] = kerberos::ServiceResult{.serviceId = 1, .result = 0x80151101, .port = 1};
    shuffled.services[3] = kerberos::ServiceResult{.serviceId = 99, .result = kerberos::SERVICE_GRANTED, .port = 9};
    shuffled.services[4] = kerberos::ServiceResult{.serviceId = 18, .result = kerberos::SERVICE_GRANTED, .port = 3075};
    std::array<kerberos::ServiceAnswer, kerberos::SERVICE_SLOTS> answers = kerberos::MatchServiceResults(shuffled, serviceList);
    Check("a service is matched by its id, first entry first", answers[0].answered && answers[0].result == 0 && answers[0].port == 3072);
    Check("a service answered ask again", answers[2].answered && answers[2].result == kerberos::SERVICE_ASK_AGAIN);
    Check("a service without an entry has no answer", !answers[1].answered);
    Check("an entry past the ids sent does not count", !answers[3].answered);
    Check("an unused slot has no answer", !answers[4].answered && !answers[12].answered);

    // The compact form: twelve entries of eight bytes with one-byte ids, then four of twelve bytes.
    kerberos::ServiceAddresses compact = MakeServiceAddresses();
    compact.services = {};
    compact.services[0] = kerberos::ServiceResult{.serviceId = 1, .result = kerberos::SERVICE_GRANTED, .port = 3072};
    compact.services[11] = kerberos::ServiceResult{.serviceId = 16, .result = 0x80151102, .port = 0x1234};
    compact.services[12] = kerberos::ServiceResult{.serviceId = 18, .result = kerberos::SERVICE_GRANTED, .port = 3080};
    compact.services[15] = kerberos::ServiceResult{.serviceId = 0x4D530064, .result = kerberos::SERVICE_GRANTED, .port = 0xABCD};
    kerberos::WriteServiceAddresses(compact, true, record);
    Check("a compact record's first entry", Hex(std::span(record).subspan(0x50, 8)), "0100000c00000000");
    Check("a compact record's twelfth entry", Hex(std::span(record).subspan(0x50 + 88, 8)), "1000341202111580");
    Check("a compact record's first wide entry", Hex(std::span(record).subspan(0x50 + 96, 12)), "1200000000000000080c0000");
    Check("a compact record's last entry ends the record", Hex(std::span(record).last(12)), "6400534d00000000cdab0000");
    Check("a compact record reads back",
          kerberos::ParseServiceAddresses(record, true, &read) == kerberos::Result::SUCCESS && AreAddressesEqual(read, compact));
    std::array<uint32_t, 14> manyAsked = {1, 2, 4, 6, 7, 8, 9, 12, 13, 14, 15, 16, 18, 0x4D530064};
    static_cast<void>(kerberos::ArrangeServiceList(manyAsked, &serviceList));
    answers = kerberos::MatchServiceResults(read, serviceList);
    Check("a compact record's answers", answers[0].answered && answers[0].port == 3072 && !answers[1].answered && answers[11].answered &&
                                            answers[11].result == 0x80151102 && answers[12].answered && answers[12].port == 3080 &&
                                            answers[13].answered && answers[13].port == 0xABCD);

    // A failed request's record gives its result and nothing else.
    kerberos::ServiceAddresses failed = MakeServiceAddresses();
    failed.result = 0x80151002;
    kerberos::WriteServiceAddresses(failed, false, record);
    Check("a failed request's record reads as its result alone",
          kerberos::ParseServiceAddresses(record, false, &read) == kerberos::Result::SUCCESS && read.result == 0x80151002 &&
              read.gatewayAddress == std::array<std::byte, 4>{} && read.services[0].serviceId == 0 && read.userFlags[0] == 0);
    Check("a failure has its top bit set", kerberos::IsFailure(0x80151002) && !kerberos::IsFailure(1) && !kerberos::IsFailure(0));
    kerberos::WriteServiceAddresses(addresses, false, record);

    kerberos::Key gatewayKey = MakeRun<16>(0xE0);
    kerberos::Key nonceKey = kerberos::DeriveNonceKey(SESSION_KEY, NONCE);
    std::vector<std::byte> entry = MakeEncryptedEntry(nonceKey, kerberos::USAGE_SERVICE_ADDRESSES, record);
    kerberos::PreauthenticationList entries;
    entries.entries[0] = kerberos::PreauthenticationEntry{.type = kerberos::PREAUTHENTICATION_SERVICE_ADDRESSES, .value = entry};
    entries.count = 1;
    std::vector<std::byte> ticket = MakeTicket(500, 0x99);
    std::vector<std::byte> datagram = MakeReply(kerberos::MessageType::TGS_REPLY, MakeReplyPart(gatewayKey, NONCE), SESSION_KEY, ticket, entries);
    Check("a TGS reply fits a datagram", datagram.size() <= kerberos::MAX_MESSAGE_BYTES);
    Check("a TGS reply starts with its tag", kerberos::IdentifyMessage(datagram) == kerberos::MessageType::TGS_REPLY);
    kerberos::KDCReply reply;
    Check("a TGS reply reads back", kerberos::ParseKDCReply(datagram, &reply), kerberos::Result::SUCCESS);
    std::array<uint32_t, 2> nonces = {0x0BADF00D, NONCE};
    Check("the service addresses open", kerberos::ReadServiceAddresses(reply, SESSION_KEY, nonces, false, &read), kerberos::Result::SUCCESS);
    Check("the service addresses' fields", AreAddressesEqual(read, addresses));
    kerberos::TicketGrant grant;
    Check("the service ticket opens", kerberos::ReadTicketGrant(reply, SESSION_KEY, nonces, &grant), kerberos::Result::SUCCESS);
    Check("the gateway key", grant.sessionKey == gatewayKey);

    std::array<uint32_t, 1> otherNonces = {0x0BADF00D};
    Check("addresses for another request", kerberos::ReadServiceAddresses(reply, SESSION_KEY, otherNonces, false, &read), kerberos::Result::INTEGRITY_FAILED);
    Check("addresses with no nonce to try", kerberos::ReadServiceAddresses(reply, SESSION_KEY, {}, false, &read), kerberos::Result::INTEGRITY_FAILED);
    datagram = MakeReply(kerberos::MessageType::TGS_REPLY, MakeReplyPart(gatewayKey, NONCE), SESSION_KEY, ticket, {});
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("a TGS reply without addresses", kerberos::ReadServiceAddresses(reply, SESSION_KEY, nonces, false, &read), kerberos::Result::MISSING_DATA);
    entry = MakeEncryptedEntry(nonceKey, kerberos::USAGE_SERVICE_ADDRESSES, std::span(record).first(216));
    entries.entries[0].value = entry;
    datagram = MakeReply(kerberos::MessageType::TGS_REPLY, MakeReplyPart(gatewayKey, NONCE), SESSION_KEY, ticket, entries);
    static_cast<void>(kerberos::ParseKDCReply(datagram, &reply));
    Check("an addresses entry of another size", kerberos::ReadServiceAddresses(reply, SESSION_KEY, nonces, false, &read), kerberos::Result::WRONG_SIZE);

    // More entries than a client keeps.
    entries.count = 0;
    std::vector<std::byte> value = FromHex("00");
    kerberos::KDCReply many;
    many.type = kerberos::MessageType::TGS_REPLY;
    many.clientRealm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    many.clientName = kerberos::MakePrincipalName(10, "name");
    many.ticket = ticket;
    many.encryptedPart = kerberos::EncryptedData{.encryptionType = 23, .cipher = value};
    for (size_t index = 0; index < kerberos::MAX_PREAUTHENTICATION_ENTRIES; index++)
        many.preauthentication.entries[index] = kerberos::PreauthenticationEntry{.type = static_cast<int32_t>(index), .value = value};
    many.preauthentication.count = kerberos::MAX_PREAUTHENTICATION_ENTRIES;
    std::vector<std::byte> full(2048);
    size_t size = 0;
    static_cast<void>(kerberos::BuildKDCReply(many, full, &size));
    full.resize(size);
    Check("a reply with eight entries", kerberos::ParseKDCReply(full, &reply) == kerberos::Result::SUCCESS && reply.preauthentication.count == 8);
    // The same reply with a ninth entry, put together from its parts.
    bool valid = true;
    kerberos::DERReader message = kerberos::DERReader(full, &valid).Enter(kerberos::ApplicationTag(13)).Enter(kerberos::TAG_SEQUENCE);
    std::span<const std::byte> version = message.ReadWhole(kerberos::ContextTag(0));
    std::span<const std::byte> type = message.ReadWhole(kerberos::ContextTag(1));
    std::span<const std::byte> eight = message.Enter(kerberos::ContextTag(2)).Enter(kerberos::TAG_SEQUENCE).GetRemaining();
    std::vector<std::byte> nine(2048);
    kerberos::DERWriter writer(nine);
    size_t application = writer.Begin(kerberos::ApplicationTag(13));
    size_t sequence = writer.Begin(kerberos::TAG_SEQUENCE);
    writer.WriteEncoded(version);
    writer.WriteEncoded(type);
    size_t tagged = writer.Begin(kerberos::ContextTag(2));
    size_t list = writer.Begin(kerberos::TAG_SEQUENCE);
    writer.WriteEncoded(eight);
    size_t ninth = writer.Begin(kerberos::TAG_SEQUENCE);
    writer.WriteTaggedInteger(1, 9);
    writer.WriteTaggedOctetString(2, value);
    writer.End(ninth);
    writer.End(list);
    writer.End(tagged);
    writer.WriteEncoded(message.GetRemaining());
    writer.End(sequence);
    writer.End(application);
    Check("the test's ninth entry is in place", valid && !writer.HasOverflowed() && writer.GetBytes().size() > full.size());
    Check("a reply with nine entries", kerberos::ParseKDCReply(writer.GetBytes(), &reply), kerberos::Result::MALFORMED);
}

// --- Errors

// An error is acted on only when its text is one of the request nonces; its data, when short enough, is what the next
// request echoes, and its time carries the microseconds.
void TestServerError()
{
    kerberos::KDCError error;
    error.code = kerberos::ERROR_CLOCK_SKEW;
    error.serverTime = NOW - NOW % kerberos::FILETIME_PER_MICROSECOND;
    std::array<std::byte, 4> text;
    WriteLittleEndian<uint32_t>(text, 0, NONCE);
    error.text = text;
    std::vector<std::byte> data = FromHex("00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff0011223344556677");
    error.data = data;
    std::array<std::byte, 512> datagram;
    size_t size = 0;
    kerberos::PrincipalName service = kerberos::MakePrincipalName(kerberos::NAME_TYPE_SERVICE_INSTANCE, "krbtgt", "XBOX.COM");
    Check("an error is built", kerberos::BuildKDCError(error, "XBOX.COM", service, datagram, &size), kerberos::Result::SUCCESS);
    std::span<const std::byte> message = std::span(datagram).first(size);
    Check("an error starts with its tag", kerberos::IdentifyMessage(message) == kerberos::MessageType::SERVER_ERROR);
    kerberos::KDCError read;
    Check("an error reads back", kerberos::ParseKDCError(message, &read), kerberos::Result::SUCCESS);
    Check("the error's code and time", read.code == kerberos::ERROR_CLOCK_SKEW && read.serverTime == error.serverTime);
    Check("the error's text and data", std::ranges::equal(read.text, text) && std::ranges::equal(read.data, data));
    std::array<uint32_t, 3> nonces = {1, 2, NONCE};
    Check("an error that answers a request", kerberos::IsErrorTrusted(read, nonces));
    Check("an error that answers none", !kerberos::IsErrorTrusted(read, std::span(nonces).first(2)));
    Check("an echo of 40 bytes", std::ranges::equal(kerberos::GetErrorEcho(read), data));

    data.push_back(std::byte{0x88});
    error.data = data;
    error.text = std::span(text).first(3);
    static_cast<void>(kerberos::BuildKDCError(error, "XBOX.COM", service, datagram, &size));
    Check("an error with other sizes reads back", kerberos::ParseKDCError(std::span(datagram).first(size), &read), kerberos::Result::SUCCESS);
    Check("a text of three bytes", !kerberos::IsErrorTrusted(read, nonces));
    Check("data of 41 bytes is no echo", kerberos::GetErrorEcho(read).empty());
    error.text = {};
    error.data = {};
    static_cast<void>(kerberos::BuildKDCError(error, "A.REALM.NAME.LONGER.THAN.A.CLIENT.KEEPS.EXAMPLE", service, datagram, &size));
    Check("an error without text and data, from any realm", kerberos::ParseKDCError(std::span(datagram).first(size), &read) == kerberos::Result::SUCCESS &&
                                                               !kerberos::IsErrorTrusted(read, nonces) && kerberos::GetErrorEcho(read).empty());
    kerberos::KDCReply reply;
    Check("an error is no reply", kerberos::ParseKDCReply(std::span(datagram).first(size), &reply), kerberos::Result::WRONG_MESSAGE);
    std::vector<std::byte> ticket = MakeTicket(100, 0x42);
    std::vector<std::byte> other = MakeReply(kerberos::MessageType::AS_REPLY, MakeReplyPart(SESSION_KEY, NONCE), TEST_KEY, ticket, {});
    Check("a reply is no error", kerberos::ParseKDCError(other, &read), kerberos::Result::WRONG_MESSAGE);
    Check("an unknown first byte", kerberos::IdentifyMessage(FromHex("3003020105")) == kerberos::MessageType::UNKNOWN);
    Check("an empty datagram", kerberos::IdentifyMessage({}) == kerberos::MessageType::UNKNOWN);
}

// --- The gateway's AP-REQ and AP-REP

kerberos::TicketGrant MakeServiceTicket(const kerberos::Key &gatewayKey)
{
    kerberos::TicketGrant grant = MakeCombinedTicket();
    grant.sessionKey = gatewayKey;
    return grant;
}

// The gateway's AP-REQ asks for mutual authentication and carries the key exchange's checksum; its AP-REP is taken
// only with one of the request times and a subkey of the key exchange's type and size.
void TestGatewayExchange()
{
    kerberos::Key gatewayKey = MakeRun<16>(0xE0);
    kerberos::TicketGrant serviceTicket = MakeServiceTicket(gatewayKey);
    std::array<std::byte, 20> checksum = MakeRun<20>(0x20);
    std::array<std::byte, kerberos::MAX_MESSAGE_BYTES> encoded;
    size_t size = 0;
    Check("the gateway's AP-REQ is built", kerberos::BuildGatewayRequest(serviceTicket, checksum, NOW, TEST_CONFOUNDER, encoded, &size),
          kerberos::Result::SUCCESS);
    std::span<const std::byte> message = std::span(encoded).first(size);
    Check("an AP-REQ starts with its tag", kerberos::IdentifyMessage(message) == kerberos::MessageType::AP_REQUEST);
    kerberos::APRequest request;
    Check("the AP-REQ reads back", kerberos::ParseAPRequest(message, &request), kerberos::Result::SUCCESS);
    Check("the AP-REQ asks for mutual authentication", request.options == kerberos::OPTION_MUTUAL_AUTHENTICATION);
    Check("the AP-REQ's ticket", std::ranges::equal(request.ticket, std::span(serviceTicket.ticket).first(serviceTicket.ticketBytes)));
    std::vector<std::byte> work(request.authenticator.cipher.size());
    std::span<const std::byte> plain;
    Check("the authenticator opens with the gateway key",
          request.authenticator.encryptionType == 23 &&
              kerberos::DecryptMessage(gatewayKey, kerberos::USAGE_GATEWAY_AUTHENTICATOR, request.authenticator.cipher, work, &plain));
    kerberos::Authenticator authenticator;
    Check("the gateway authenticator reads back", kerberos::ParseAuthenticator(plain, &authenticator), kerberos::Result::SUCCESS);
    Check("the authenticator's checksum is the key exchange's", authenticator.hasChecksum && authenticator.checksumType == -131 &&
                                                                    std::ranges::equal(authenticator.checksum, checksum));
    Check("the authenticator's sequence number is 0", authenticator.hasSequenceNumber && authenticator.sequenceNumber == 0);
    Check("the authenticator's time", authenticator.clientTime == NOW - NOW % kerberos::FILETIME_PER_MICROSECOND);
    Check("a buffer too small for the AP-REQ",
          kerberos::BuildGatewayRequest(serviceTicket, checksum, NOW, TEST_CONFOUNDER, std::span(encoded).first(size - 1), &size),
          kerberos::Result::BUFFER_TOO_SMALL);
    kerberos::TicketGrant noTicket = serviceTicket;
    noTicket.ticketBytes = 0;
    Check("an AP-REQ without a ticket", kerberos::BuildGatewayRequest(noTicket, checksum, NOW, TEST_CONFOUNDER, encoded, &size),
          kerberos::Result::INVALID_INPUT);
    kerberos::KDCRequest notARequest;
    Check("an AP-REQ is no request to the server", kerberos::ParseKDCRequest(message, &notARequest), kerberos::Result::WRONG_MESSAGE);

    std::array<std::byte, 20> subkey = MakeRun<20>(0x60);
    kerberos::APReplyPart part;
    part.clientTime = NOW - NOW % kerberos::FILETIME_PER_MICROSECOND;
    part.hasSubkey = true;
    part.subkeyType = kerberos::CHECKSUM_KEY_EXCHANGE;
    part.subkey = subkey;
    std::array<std::byte, 256> reply;
    Check("an AP-REP is built", kerberos::BuildAPReply(part, gatewayKey, kerberos::USAGE_GATEWAY_REPLY, TEST_CONFOUNDER, reply, &size),
          kerberos::Result::SUCCESS);
    std::span<const std::byte> replyMessage = std::span(reply).first(size);
    Check("an AP-REP starts with its tag", kerberos::IdentifyMessage(replyMessage) == kerberos::MessageType::AP_REPLY);
    std::array<uint64_t, 3> times = {NOW - 20'000'000, NOW, NOW + 20'000'000};
    std::array<std::byte, 20> readSubkey{};
    Check("the gateway's AP-REP is taken", kerberos::ReadGatewayReply(replyMessage, gatewayKey, times, readSubkey), kerberos::Result::SUCCESS);
    Check("the AP-REP's subkey", readSubkey == subkey);
    Check("an AP-REP for another time", kerberos::ReadGatewayReply(replyMessage, gatewayKey, std::span(times).first(1), readSubkey),
          kerberos::Result::TIME_MISMATCH);
    Check("an AP-REP with no time to match", kerberos::ReadGatewayReply(replyMessage, gatewayKey, {}, readSubkey), kerberos::Result::TIME_MISMATCH);
    Check("an AP-REP under another key", kerberos::ReadGatewayReply(replyMessage, SESSION_KEY, times, readSubkey), kerberos::Result::INTEGRITY_FAILED);
    std::array<std::byte, 16> shortSubkey;
    Check("a subkey of another size than expected", kerberos::ReadGatewayReply(replyMessage, gatewayKey, times, shortSubkey), kerberos::Result::WRONG_SIZE);

    static_cast<void>(kerberos::BuildAPReply(part, gatewayKey, kerberos::USAGE_GATEWAY_AUTHENTICATOR, TEST_CONFOUNDER, reply, &size));
    Check("an AP-REP under another usage", kerberos::ReadGatewayReply(std::span(reply).first(size), gatewayKey, times, readSubkey),
          kerberos::Result::INTEGRITY_FAILED);
    kerberos::APReplyPart changed = part;
    changed.hasSubkey = false;
    static_cast<void>(kerberos::BuildAPReply(changed, gatewayKey, kerberos::USAGE_GATEWAY_REPLY, TEST_CONFOUNDER, reply, &size));
    Check("an AP-REP without a subkey", kerberos::ReadGatewayReply(std::span(reply).first(size), gatewayKey, times, readSubkey),
          kerberos::Result::MISSING_DATA);
    changed = part;
    changed.subkeyType = kerberos::ENCRYPTION_RC4_HMAC;
    changed.hasSequenceNumber = true;
    changed.sequenceNumber = 0x80000001;
    static_cast<void>(kerberos::BuildAPReply(changed, gatewayKey, kerberos::USAGE_GATEWAY_REPLY, TEST_CONFOUNDER, reply, &size));
    Check("a subkey of another type", kerberos::ReadGatewayReply(std::span(reply).first(size), gatewayKey, times, readSubkey),
          kerberos::Result::UNSUPPORTED_ENCRYPTION);
    Check("an AP-REQ is no AP-REP", kerberos::ReadGatewayReply(message, gatewayKey, times, readSubkey), kerberos::Result::MALFORMED);
}

// --- Cached tickets

// A cached session key is wrapped once per user and once for the console, opens only with the same keys in the same
// order, and a ticket is fresh for the first half of its life.
void TestTicketCache()
{
    std::array<keys::AccountKey, 2> userKeys = {MakeRun<16>(0x50), MakeRun<16>(0x60)};
    kerberos::StoredSessionKey stored = kerberos::ProtectSessionKey(SESSION_KEY, userKeys, HARD_DISK_KEY);
    Check("a stored session key", Hex(stored.encrypted), "221733bf4f5ec248bd0961feb016a5bc");
    Check("a stored session key's check", Hex(stored.check), "3a38d3245c0423db0a06ab19ca924b45ca82b67a");
    kerberos::Key key;
    Check("a stored session key opens", kerberos::RecoverSessionKey(stored, userKeys, HARD_DISK_KEY, &key) && key == SESSION_KEY);
    Check("on another console", !kerberos::RecoverSessionKey(stored, userKeys, MakeRun<16>(0x02), &key) && key == kerberos::Key{});
    std::array<keys::AccountKey, 2> swapped = {userKeys[1], userKeys[0]};
    Check("with the users in another order", !kerberos::RecoverSessionKey(stored, swapped, HARD_DISK_KEY, &key));
    Check("with one user missing", !kerberos::RecoverSessionKey(stored, std::span(userKeys).first(1), HARD_DISK_KEY, &key));
    stored.check[0] ^= std::byte{1};
    Check("with a changed check", !kerberos::RecoverSessionKey(stored, userKeys, HARD_DISK_KEY, &key));
    stored = kerberos::ProtectSessionKey(SESSION_KEY, {}, HARD_DISK_KEY);
    Check("with no user signed in", kerberos::RecoverSessionKey(stored, {}, HARD_DISK_KEY, &key) && key == SESSION_KEY);

    Check("a ticket at its start", kerberos::ClassifyTicketAge(1000, 1000, 3000) == kerberos::TicketAge::FRESH);
    Check("a ticket at the middle of its life", kerberos::ClassifyTicketAge(2000, 1000, 3000) == kerberos::TicketAge::FRESH);
    Check("a ticket past the middle", kerberos::ClassifyTicketAge(2001, 1000, 3000) == kerberos::TicketAge::AGEING);
    Check("a ticket at its end", kerberos::ClassifyTicketAge(3000, 1000, 3000) == kerberos::TicketAge::AGEING);
    Check("a ticket past its end", kerberos::ClassifyTicketAge(3001, 1000, 3000) == kerberos::TicketAge::EXPIRED);
    Check("a ticket before its start", kerberos::ClassifyTicketAge(500, 1000, 3000) == kerberos::TicketAge::FRESH);
    Check("a ticket that ends before it starts", kerberos::ClassifyTicketAge(500, 3000, 1000) == kerberos::TicketAge::FRESH &&
                                                     kerberos::ClassifyTicketAge(1001, 3000, 1000) == kerberos::TicketAge::EXPIRED);
    Check("a ticket of an odd life at its middle", kerberos::ClassifyTicketAge(1001, 1000, 1003) == kerberos::TicketAge::FRESH &&
                                                       kerberos::ClassifyTicketAge(1002, 1000, 1003) == kerberos::TicketAge::AGEING);
    Check("times near the end of FILETIME", kerberos::ClassifyTicketAge(UINT64_MAX - 1, UINT64_MAX - 10, UINT64_MAX) == kerberos::TicketAge::AGEING);
    Check("a clock that was never set", !kerberos::IsClockSet(0x01C19A15F088EA60));
    Check("a clock that was set", kerberos::IsClockSet(0x01C19A15F088EA61));
    Check("the combined ticket's cache key", Hex(kerberos::MakeCombinedTicketCacheKey(0xFA00000000001234, {2, 3, 0, 0})),
          "34120000000000fa0200000000000000030000000000000000000000000000000000000000000000");
}

// --- The ticket cache files

// Where payload byte offset of a cache file is in the file: 500 bytes of payload a 512-byte sector.
size_t LocatePayload(size_t offset)
{
    return offset / 500 * 512 + offset % 500;
}

// Index data for a combined ticket's entry whose key is filled with fill.
std::array<std::byte, ticket_cache::COMBINED_INDEX_BYTES> MakeIndexData(uint8_t fill)
{
    std::array<std::byte, ticket_cache::COMBINED_INDEX_BYTES> indexData;
    indexData.fill(static_cast<std::byte>(fill));
    return indexData;
}

std::array<std::byte, ticket_cache::COMBINED_RECORD_BYTES> MakeRecord(uint8_t fill)
{
    std::array<std::byte, ticket_cache::COMBINED_RECORD_BYTES> record;
    for (size_t index = 0; index < record.size(); index++)
        record[index] = static_cast<std::byte>(fill + index);
    return record;
}

// A cache file has the sizes and offsets of its kind, every sector carries the HMAC of its payload, an entry is found
// by its key through the copy of the entry used last and through the index, and an entry whose record was not written
// whole is missing.
void TestCacheFile()
{
    using ticket_cache::CacheKind;
    const ticket_cache::CacheShape &combined = ticket_cache::GetCacheShape(CacheKind::COMBINED_TICKET);
    const ticket_cache::CacheShape &service = ticket_cache::GetCacheShape(CacheKind::SERVICE_TICKET);
    Check("the combined ticket file's shape", combined.slotCount == 20 && combined.indexDataBytes == 56 && combined.keyBytes == 40 &&
                                                  combined.recordBytes == 0x4B8 && combined.firstIndexOffset == 1294 &&
                                                  combined.recordsOffset == 3000 && combined.fileBytes == 33792);
    Check("the service ticket file's shape", service.slotCount == 40 && service.indexDataBytes == 116 && service.keyBytes == 100 &&
                                                 service.recordBytes == 0x528 && service.firstIndexOffset == 1500 && service.recordsOffset == 6500 &&
                                                 service.fileBytes == 68096);

    std::vector<std::byte> file(combined.fileBytes);
    Check("a file of another size is not formatted",
          ticket_cache::FormatCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, std::span(file).first(file.size() - 1)),
          ticket_cache::Result::WRONG_SIZE);
    Check("a file is formatted", ticket_cache::FormatCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file), ticket_cache::Result::SUCCESS);
    Check("the header", Hex(std::span(file).first(24)), "140000000100000038000000280000" "00b804000001000000");
    Check("the recent item is free", file[24] == std::byte{0x2A} && file[LocatePayload(1293)] == std::byte{0x2A});
    // The fourth index entry would cross the end of a sector's payload and starts at the next sector.
    Check("the index entries are free", file[LocatePayload(1294)] == std::byte{0x2A} && file[LocatePayload(1355)] == std::byte{0x2A} &&
                                            file[LocatePayload(1416)] == std::byte{0x2A} && file[LocatePayload(1477)] == std::byte{0} &&
                                            file[LocatePayload(1500)] == std::byte{0x2A} && file[LocatePayload(2500)] == std::byte{0x2A});
    Check("the records are free", file[LocatePayload(3000)] == std::byte{0x2A} && file[LocatePayload(4499)] == std::byte{0x2A} &&
                                      file[LocatePayload(3000 + 19 * 1500)] == std::byte{0x2A});
    crypto::hash::SHA1Digest sectorDigest = crypto::hash::ComputeHMACSHA1(HARD_DISK_KEY, std::span(file).first(500));
    Check("a sector ends with 12 bytes of its payload's HMAC", std::ranges::equal(std::span(file).subspan(500, 12), std::span(sectorDigest).first(12)));
    Check("a formatted file is a cache", ticket_cache::CheckCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file), ticket_cache::Result::SUCCESS);
    Check("under another console's key it is none", ticket_cache::CheckCacheFile(CacheKind::COMBINED_TICKET, ACCOUNT_KEY, file),
          ticket_cache::Result::NOT_A_CACHE);
    Check("as the other kind it is none", ticket_cache::CheckCacheFile(CacheKind::SERVICE_TICKET, HARD_DISK_KEY, file),
          ticket_cache::Result::NOT_A_CACHE);
    std::vector<std::byte> damaged = file;
    damaged[16] ^= std::byte{1};
    Check("a changed header", ticket_cache::CheckCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, damaged), ticket_cache::Result::NOT_A_CACHE);
    damaged = file;
    damaged[5 * 512 + 100] ^= std::byte{1};
    Check("a changed sector before the records", ticket_cache::CheckCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, damaged),
          ticket_cache::Result::NOT_A_CACHE);
    damaged = file;
    damaged[6 * 512 + 100] ^= std::byte{1};
    Check("a changed record sector leaves the file a cache", ticket_cache::CheckCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, damaged),
          ticket_cache::Result::SUCCESS);

    std::array<std::byte, ticket_cache::COMBINED_INDEX_BYTES> indexData;
    std::array<std::byte, ticket_cache::COMBINED_RECORD_BYTES> record;
    std::array<std::byte, ticket_cache::COMBINED_KEY_BYTES> firstKey;
    firstKey.fill(std::byte{0x11});
    Check("an empty cache has no entry", ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, firstKey, indexData, record),
          ticket_cache::Result::MISSING);
    Check("an entry is stored", ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x11), MakeRecord(1)),
          ticket_cache::Result::SUCCESS);
    Check("the file is still a cache", ticket_cache::CheckCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file), ticket_cache::Result::SUCCESS);
    Check("the next stamp rose", Hex(std::span(file).subspan(20, 4)), "02000000");
    Check("the recent item: mark, slot, index data, record, mark",
          file[24] == std::byte{0x2B} && Hex(std::span(file).subspan(25, 6)) == "000000001111" && file[LocatePayload(24 + 5 + 56)] == std::byte{1} &&
              file[LocatePayload(1293)] == std::byte{0x2B});
    Check("the index entry: mark, stamp, index data", file[LocatePayload(1294)] == std::byte{0x2B} &&
                                                          Hex(std::span(file).subspan(LocatePayload(1295), 6)) == "010000001111");
    Check("the record between its marks", file[LocatePayload(3000)] == std::byte{0x2B} && file[LocatePayload(3001)] == std::byte{1} &&
                                              file[LocatePayload(4499)] == std::byte{0x2B});
    Check("the entry is found", ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, firstKey, indexData, record) ==
                                        ticket_cache::Result::SUCCESS &&
                                    indexData == MakeIndexData(0x11) && record == MakeRecord(1));

    // A second entry takes the recent item: the first is then found through the index and its record.
    Check("a second entry is stored", ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x22), MakeRecord(2)),
          ticket_cache::Result::SUCCESS);
    Check("it took the second slot", file[LocatePayload(1355)] == std::byte{0x2B} && Hex(std::span(file).subspan(25, 4)) == "01000000");
    record.fill(std::byte{0});
    Check("the first entry is found through the index",
          ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, firstKey, indexData, record) == ticket_cache::Result::SUCCESS &&
              record == MakeRecord(1));
    damaged = file;
    damaged[LocatePayload(3000 + 700)] ^= std::byte{1};
    Check("a record whose sector fails its HMAC is missing",
          ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, damaged, firstKey, indexData, record), ticket_cache::Result::MISSING);
    Check("a wrong buffer size", ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, firstKey, indexData,
                                                              std::span(record).first(record.size() - 1)),
          ticket_cache::Result::WRONG_SIZE);

    // The same key again: the same slot, its mark one further.
    Check("the first entry is stored again", ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x11), MakeRecord(3)),
          ticket_cache::Result::SUCCESS);
    Check("in its slot, with the next mark and stamp", file[LocatePayload(1294)] == std::byte{0x2C} && file[LocatePayload(3000)] == std::byte{0x2C} &&
                                                           Hex(std::span(file).subspan(LocatePayload(1295), 4)) == "03000000" &&
                                                           file[LocatePayload(1416)] == std::byte{0x2A});
    Check("and its new record is found", ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, firstKey, indexData, record) ==
                                                 ticket_cache::Result::SUCCESS &&
                                             record == MakeRecord(3));

    // A mark never takes the value that says "free", however often its entry is written.
    bool marksValid = true;
    for (int write = 0; write < 300; write++) {
        marksValid = marksValid &&
                     ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x22), MakeRecord(4)) ==
                         ticket_cache::Result::SUCCESS &&
                     file[LocatePayload(1355)] != std::byte{0x2A} && file[24] != std::byte{0x2A} &&
                     file[LocatePayload(1355)] == file[LocatePayload(4500)] && file[LocatePayload(1355)] == file[LocatePayload(5999)];
    }
    Check("marks step past the free value", marksValid);

    // A full index: the entry written longest ago gives its slot up.
    for (uint8_t fill = 0x30; fill < 0x30 + 18; fill++)
        static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(fill), MakeRecord(fill)));
    Check("every slot is in use", file[LocatePayload(2500)] != std::byte{0x2A});
    Check("the oldest entry is still there", ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, firstKey, indexData, record),
          ticket_cache::Result::SUCCESS);
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x77), MakeRecord(7)));
    Check("a 21st entry replaces the oldest", ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, firstKey, indexData, record),
          ticket_cache::Result::MISSING);
    std::array<std::byte, ticket_cache::COMBINED_KEY_BYTES> newestKey;
    newestKey.fill(std::byte{0x77});
    Check("in the oldest's slot", Hex(std::span(file).subspan(25, 4)) == "00000000" &&
                                      ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, newestKey, indexData, record) ==
                                          ticket_cache::Result::SUCCESS);

    Check("an entry is deleted", ticket_cache::DeleteCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, newestKey), ticket_cache::Result::SUCCESS);
    Check("its index entry and the recent item are free", file[LocatePayload(1294)] == std::byte{0x2A} && file[24] == std::byte{0x2A});
    Check("a deleted entry is missing", ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, newestKey, indexData, record),
          ticket_cache::Result::MISSING);
    Check("deleting it again", ticket_cache::DeleteCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, newestKey), ticket_cache::Result::MISSING);
    Check("the file is a cache after all of it", ticket_cache::CheckCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file),
          ticket_cache::Result::SUCCESS);

    // A record written but not its index entry: the marks differ and the entry is missing.
    static_cast<void>(ticket_cache::FormatCacheFile(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file));
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x11), MakeRecord(1)));
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x22), MakeRecord(2)));
    std::vector<std::byte> before = file;
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, file, MakeIndexData(0x11), MakeRecord(5)));
    std::vector<std::byte> cutShort = before;
    std::copy_n(file.begin() + 6 * 512, 3 * 512, cutShort.begin() + 6 * 512);
    Check("a write cut short after the record leaves the entry missing",
          ticket_cache::FindCacheEntry(CacheKind::COMBINED_TICKET, HARD_DISK_KEY, cutShort, firstKey, indexData, record), ticket_cache::Result::MISSING);

    // The service ticket file: its first index entry starts a sector.
    std::vector<std::byte> serviceFile(service.fileBytes);
    Check("a service ticket file is formatted", ticket_cache::FormatCacheFile(CacheKind::SERVICE_TICKET, HARD_DISK_KEY, serviceFile) ==
                                                        ticket_cache::Result::SUCCESS &&
                                                    ticket_cache::CheckCacheFile(CacheKind::SERVICE_TICKET, HARD_DISK_KEY, serviceFile) ==
                                                        ticket_cache::Result::SUCCESS);
    Check("its marks", serviceFile[24] == std::byte{0x2A} && serviceFile[LocatePayload(1465)] == std::byte{0x2A} &&
                           serviceFile[LocatePayload(1500)] == std::byte{0x2A} && serviceFile[LocatePayload(1621)] == std::byte{0x2A} &&
                           serviceFile[LocatePayload(2000)] == std::byte{0x2A} && serviceFile[LocatePayload(6500)] == std::byte{0x2A} &&
                           serviceFile[LocatePayload(6500 + 39 * 1500 + 1499)] == std::byte{0x2A});
}

// --- Cached tickets as records

const ticket_cache::TicketOwners OWNERS = {.machineId = 0xFA00000000001234, .userIds = {0x0009000000000002, 0x0009000012345678, 0, 0}};
const std::array<keys::AccountKey, 2> OWNER_KEYS = {MakeRun<16>(0x40), MakeRun<16>(0x50)};

ticket_cache::CombinedTicket MakeCachedCombinedTicket()
{
    ticket_cache::CombinedTicket ticket;
    ticket.owners = OWNERS;
    ticket.grant = MakeCombinedTicket();
    ticket.grant.startTime = 1000;
    ticket.grant.endTime = 3000;
    ticket.serviceRealm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    return ticket;
}

ticket_cache::ServiceTicket MakeCachedServiceTicket(std::span<const uint32_t> serviceIds)
{
    ticket_cache::ServiceTicket ticket;
    ticket.owners = OWNERS;
    ticket.titleId = TITLE_ID;
    ticket.titleVersion = TITLE_VERSION;
    ticket.serviceCount = static_cast<uint32_t>(serviceIds.size());
    static_cast<void>(kerberos::ArrangeServiceList(serviceIds, &ticket.services));
    ticket.gatewayAddress = {std::byte{192}, std::byte{0}, std::byte{2}, std::byte{17}};
    ticket.bandwidth = 0x0001F405;
    ticket.userResults = {0, 0x001512F0, 0, 0};
    ticket.userFlags = {0x00010100, 0x00020000, 0, 0};
    for (size_t slot = 0; slot < kerberos::SERVICE_SLOTS; slot++) {
        bool used = slot < ticket.services.firstCount || (slot >= 12 && slot - 12 < ticket.services.extraCount);
        ticket.serviceResults[slot] = used && slot % 5 == 4 ? 0x80151102 : 0;
        ticket.servicePorts[slot] = used ? static_cast<uint16_t>(3000 + slot) : 0;
    }
    ticket.grant = MakeCombinedTicket();
    ticket.grant.sessionKey = MakeRun<16>(0xE0);
    ticket.grant.startTime = 1000;
    ticket.grant.endTime = 3000;
    ticket.requestRealm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    return ticket;
}

bool AreGrantsEqual(const kerberos::TicketGrant &first, const kerberos::TicketGrant &second)
{
    bool sameName = first.clientName.type == second.clientName.type && first.clientName.componentCount == second.clientName.componentCount &&
                    first.clientName.components == second.clientName.components;
    return sameName && first.ticketBytes == second.ticketBytes && first.ticket == second.ticket && first.sessionKey == second.sessionKey &&
           first.clientRealm == second.clientRealm && first.startTime == second.startTime && first.endTime == second.endTime;
}

bool AreServiceTicketsEqual(const ticket_cache::ServiceTicket &first, const ticket_cache::ServiceTicket &second)
{
    return first.owners == second.owners && first.titleId == second.titleId && first.titleVersion == second.titleVersion &&
           first.serviceCount == second.serviceCount && first.services.compact == second.services.compact &&
           first.services.firstCount == second.services.firstCount && first.services.extraCount == second.services.extraCount &&
           first.services.ids == second.services.ids && first.gatewayAddress == second.gatewayAddress && first.bandwidth == second.bandwidth &&
           first.userResults == second.userResults && first.userFlags == second.userFlags && first.serviceResults == second.serviceResults &&
           first.servicePorts == second.servicePorts && AreGrantsEqual(first.grant, second.grant) && first.requestRealm == second.requestRealm;
}

// A cached ticket's index data and record hold its fields where their layouts say, its session key encrypted for the
// users and the console, and read back; other keys do not open it.
void TestCacheRecords()
{
    ticket_cache::CombinedTicket combined = MakeCachedCombinedTicket();
    std::array<std::byte, ticket_cache::COMBINED_INDEX_BYTES> indexData;
    std::array<std::byte, ticket_cache::COMBINED_RECORD_BYTES> record;
    Check("a combined ticket is written", ticket_cache::WriteCombinedTicket(combined, OWNER_KEYS, HARD_DISK_KEY, indexData, record),
          ticket_cache::Result::SUCCESS);
    Check("its index data", Hex(indexData),
          "34120000000000fa0200000000000900785634120000090000000000000000000000000000000000" "e803000000000000" "b80b000000000000");
    Check("its key is the start of its index data",
          std::ranges::equal(ticket_cache::MakeCombinedKey(OWNERS), std::span(indexData).first(ticket_cache::COMBINED_KEY_BYTES)));
    Check("the client name as text", Hex(std::span(record).first(29)), "313000" "4d414348494e452e303030313233344078626f782e636f6d" "0000");
    Check("the realms", Hex(std::span(record).subspan(0x40, 9)) == "58424f582e434f4d00" && Hex(std::span(record).subspan(0x58, 9)) == "58424f582e434f4d00");
    kerberos::StoredSessionKey stored = kerberos::ProtectSessionKey(SESSION_KEY, OWNER_KEYS, HARD_DISK_KEY);
    Check("the protected session key and its check", std::ranges::equal(std::span(record).subspan(0x90, 16), stored.encrypted) &&
                                                         std::ranges::equal(std::span(record).subspan(0xA0, 20), stored.check));
    Check("the ticket and its length", ReadLittleEndian<uint32_t>(record, 0xB4) == combined.grant.ticketBytes &&
                                           std::ranges::equal(std::span(record).subspan(0xB8, combined.grant.ticketBytes),
                                                              std::span(combined.grant.ticket).first(combined.grant.ticketBytes)));
    ticket_cache::CombinedTicket read;
    Check("a combined ticket reads back",
          ticket_cache::ParseCombinedTicket(indexData, record, OWNER_KEYS, HARD_DISK_KEY, &read) == ticket_cache::Result::SUCCESS &&
              read.owners == OWNERS && AreGrantsEqual(read.grant, combined.grant) && read.serviceRealm == combined.serviceRealm);
    Check("with one user's key missing", ticket_cache::ParseCombinedTicket(indexData, record, std::span(OWNER_KEYS).first(1), HARD_DISK_KEY, &read),
          ticket_cache::Result::KEY_CHECK_FAILED);
    Check("on another console", ticket_cache::ParseCombinedTicket(indexData, record, OWNER_KEYS, ACCOUNT_KEY, &read),
          ticket_cache::Result::KEY_CHECK_FAILED);
    Check("a record of another size", ticket_cache::ParseCombinedTicket(indexData, std::span(record).first(record.size() - 1), OWNER_KEYS,
                                                                        HARD_DISK_KEY, &read),
          ticket_cache::Result::WRONG_SIZE);
    std::array<std::byte, ticket_cache::COMBINED_RECORD_BYTES> changed = record;
    WriteLittleEndian<uint32_t>(changed, 0xB4, 1025);
    Check("a ticket length above the field", ticket_cache::ParseCombinedTicket(indexData, changed, OWNER_KEYS, HARD_DISK_KEY, &read),
          ticket_cache::Result::MALFORMED);
    changed = record;
    changed[0] = std::byte{'x'};
    Check("a name whose type is no number", ticket_cache::ParseCombinedTicket(indexData, changed, OWNER_KEYS, HARD_DISK_KEY, &read),
          ticket_cache::Result::MALFORMED);
    changed = record;
    std::fill_n(changed.begin(), 64, std::byte{'1'});
    Check("a name that runs to the end of its field", ticket_cache::ParseCombinedTicket(indexData, changed, OWNER_KEYS, HARD_DISK_KEY, &read),
          ticket_cache::Result::MALFORMED);
    ticket_cache::CombinedTicket longName = combined;
    longName.grant.clientName = kerberos::MakePrincipalName(10, "a.name.of.thirty.characters.xx", "and.a.second.of.twenty.nine.x");
    Check("a name that leaves no room for its closing NUL", ticket_cache::WriteCombinedTicket(longName, OWNER_KEYS, HARD_DISK_KEY, indexData, changed),
          ticket_cache::Result::DOES_NOT_FIT);
    longName.grant.clientName = kerberos::MakePrincipalName(10, "a.name.of.thirty.characters.xx", "and.a.second.of.twenty.eight");
    Check("a name one shorter fits", ticket_cache::WriteCombinedTicket(longName, OWNER_KEYS, HARD_DISK_KEY, indexData, changed) ==
                                             ticket_cache::Result::SUCCESS &&
                                         ticket_cache::ParseCombinedTicket(indexData, changed, OWNER_KEYS, HARD_DISK_KEY, &read) ==
                                             ticket_cache::Result::SUCCESS &&
                                         AreGrantsEqual(read.grant, longName.grant));
    ticket_cache::CombinedTicket noTicket = combined;
    noTicket.grant.ticketBytes = 0;
    Check("a ticket of no bytes is not written", ticket_cache::WriteCombinedTicket(noTicket, OWNER_KEYS, HARD_DISK_KEY, indexData, changed),
          ticket_cache::Result::DOES_NOT_FIT);

    // A service ticket for a list of up to twelve services.
    std::array<uint32_t, 4> few = {1, 2, 15, 18};
    ticket_cache::ServiceTicket service = MakeCachedServiceTicket(few);
    std::array<std::byte, ticket_cache::SERVICE_INDEX_BYTES> serviceIndex;
    std::array<std::byte, ticket_cache::SERVICE_RECORD_BYTES> serviceRecord;
    Check("a service ticket is written", ticket_cache::WriteServiceTicket(service, OWNER_KEYS, HARD_DISK_KEY, serviceIndex, serviceRecord),
          ticket_cache::Result::SUCCESS);
    Check("its index data after the owners", Hex(std::span(serviceIndex).subspan(0x28, 28)),
          "6400534d03000000040000000100000002000000" "0f00000012000000");
    Check("its life ends the index data", Hex(std::span(serviceIndex).subspan(0x64)), "e803000000000000b80b000000000000");
    Check("its key", std::ranges::equal(ticket_cache::MakeServiceKey(service), std::span(serviceIndex).first(ticket_cache::SERVICE_KEY_BYTES)));
    Check("the gateway address and the bandwidth", Hex(std::span(serviceRecord).first(8)), "c000021105f40100");
    Check("the users' results and flags", Hex(std::span(serviceRecord).subspan(0x28, 8)) == "00000000f0121500" &&
                                              Hex(std::span(serviceRecord).subspan(0x38, 8)) == "0001010000000200");
    Check("the services' results and ports", Hex(std::span(serviceRecord).subspan(0x48, 16)) == "00000000000000000000000000000000" &&
                                                 Hex(std::span(serviceRecord).subspan(0x78, 8)) == "b80bb90bba0bbb0b");
    kerberos::StoredSessionKey storedGatewayKey = kerberos::ProtectSessionKey(service.grant.sessionKey, OWNER_KEYS, HARD_DISK_KEY);
    Check("the names, the protected gateway key and the ticket",
          Hex(std::span(serviceRecord).subspan(0x90, 3)) == "313000" && Hex(std::span(serviceRecord).subspan(0xD0, 9)) == "58424f582e434f4d00" &&
              Hex(std::span(serviceRecord).subspan(0xE8, 9)) == "58424f582e434f4d00" &&
              std::ranges::equal(std::span(serviceRecord).subspan(0x100, 16), storedGatewayKey.encrypted) &&
              std::ranges::equal(std::span(serviceRecord).subspan(0x110, 20), storedGatewayKey.check) &&
              ReadLittleEndian<uint32_t>(serviceRecord, 0x124) == service.grant.ticketBytes && serviceRecord[0x128] == service.grant.ticket[0]);
    ticket_cache::ServiceTicket readService;
    Check("a service ticket reads back", ticket_cache::ParseServiceTicket(serviceIndex, serviceRecord, OWNER_KEYS, HARD_DISK_KEY, &readService) ==
                                             ticket_cache::Result::SUCCESS &&
                                             AreServiceTicketsEqual(readService, service));
    Check("a service ticket under other keys", ticket_cache::ParseServiceTicket(serviceIndex, serviceRecord, {}, HARD_DISK_KEY, &readService),
          ticket_cache::Result::KEY_CHECK_FAILED);
    std::array<std::byte, ticket_cache::SERVICE_INDEX_BYTES> changedIndex = serviceIndex;
    WriteLittleEndian<uint32_t>(changedIndex, 0x30, 17);
    Check("an index with 17 services", ticket_cache::ParseServiceTicket(changedIndex, serviceRecord, OWNER_KEYS, HARD_DISK_KEY, &readService),
          ticket_cache::Result::MALFORMED);

    // And for a list in the compact form, whose ports and results sit elsewhere in the record.
    std::array<uint32_t, 14> many = {1, 2, 4, 6, 7, 8, 9, 12, 13, 14, 15, 16, 18, 0x4D530064};
    service = MakeCachedServiceTicket(many);
    Check("a service ticket for 14 services is written", ticket_cache::WriteServiceTicket(service, OWNER_KEYS, HARD_DISK_KEY, serviceIndex, serviceRecord),
          ticket_cache::Result::SUCCESS);
    Check("its compact list", Hex(std::span(serviceIndex).subspan(0x30, 52)),
          "0e000000" "010204060708090c0d0e0f10" "0000000000000000000000000000000000000000" "120000006400534d0000000000000000");
    Check("the compact list's ports", Hex(std::span(serviceRecord).subspan(0x08, 4)) == "b80bb90b" &&
                                          Hex(std::span(serviceRecord).subspan(0x20, 8)) == "c40bc50b00000000");
    Check("the compact list's results", Hex(std::span(serviceRecord).subspan(0x48 + 16, 4)) == "02111580" &&
                                            Hex(std::span(serviceRecord).subspan(0x78, 16)) == "00000000000000000000000000000000");
    Check("a compact service ticket reads back", ticket_cache::ParseServiceTicket(serviceIndex, serviceRecord, OWNER_KEYS, HARD_DISK_KEY, &readService) ==
                                                         ticket_cache::Result::SUCCESS &&
                                                     AreServiceTicketsEqual(readService, service));
}

// --- Cached tickets through their storage

// A ticket in the first half of its life is found fresh, later ageing, and an expired one or one that other keys do
// not open is deleted; a file that is absent or damaged reads as empty and the next write makes it anew.
void TestCachedTickets()
{
    using ticket_cache::Lookup;
    ticket_cache::MemoryCacheStorage storage;
    ticket_cache::CombinedTicket combined = MakeCachedCombinedTicket();
    ticket_cache::CombinedTicket found;
    Check("no file, no ticket", ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 1500, &found) == Lookup::MISSING);
    Check("a look-up makes no file", storage.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).empty());
    Check("a combined ticket is stored", ticket_cache::StoreCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, combined));
    Check("its file has the kind's size", storage.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).size() == 33792);
    Check("it is fresh in the first half of its life",
          ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 2000, &found) == Lookup::FRESH &&
              AreGrantsEqual(found.grant, combined.grant));
    Check("ageing in the second half", ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 2001, &found) == Lookup::AGEING &&
                                           AreGrantsEqual(found.grant, combined.grant));
    ticket_cache::TicketOwners others = OWNERS;
    others.userIds[1] = 0x0009000012345679;
    Check("other users have no ticket", ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, others, 2000, &found) == Lookup::MISSING);
    Check("past its end it is missing", ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 3001, &found) == Lookup::MISSING &&
                                            found.grant.ticketBytes == 0);
    Check("and was deleted", ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 2000, &found) == Lookup::MISSING);

    Check("the ticket is stored again", ticket_cache::StoreCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, combined));
    std::array<keys::AccountKey, 2> otherKeys = {MakeRun<16>(0x40), MakeRun<16>(0x51)};
    Check("a user with another key does not open it",
          ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, otherKeys, OWNERS, 2000, &found) == Lookup::MISSING);
    Check("and it was deleted", ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 2000, &found) == Lookup::MISSING);

    Check("stored once more", ticket_cache::StoreCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, combined));
    storage.GetFile(ticket_cache::CacheKind::COMBINED_TICKET)[100] ^= std::byte{1};
    Check("a damaged file reads as empty", ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 2000, &found) == Lookup::MISSING);
    Check("the next write makes it anew", ticket_cache::StoreCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, combined) &&
                                              ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 2000, &found) == Lookup::FRESH);
    storage.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).resize(1000);
    Check("a file of another size reads as empty",
          ticket_cache::LookUpCombinedTicket(storage, HARD_DISK_KEY, OWNER_KEYS, OWNERS, 2000, &found) == Lookup::MISSING);
    Check("a deleted file", storage.DeleteCacheFile(ticket_cache::CacheKind::COMBINED_TICKET) &&
                                storage.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).empty());

    std::array<uint32_t, 4> few = {1, 2, 15, 18};
    ticket_cache::ServiceTicket service = MakeCachedServiceTicket(few);
    ticket_cache::ServiceTicket foundService;
    Check("a service ticket is stored", ticket_cache::StoreServiceTicket(storage, HARD_DISK_KEY, OWNER_KEYS, service) &&
                                            storage.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).size() == 68096);
    ticket_cache::ServiceTicket wanted;
    wanted.owners = OWNERS;
    wanted.titleId = TITLE_ID;
    wanted.titleVersion = TITLE_VERSION;
    wanted.serviceCount = 4;
    wanted.services = service.services;
    Check("it is found by its owners, title and services",
          ticket_cache::LookUpServiceTicket(storage, HARD_DISK_KEY, OWNER_KEYS, wanted, 1500, &foundService) == Lookup::FRESH &&
              AreServiceTicketsEqual(foundService, service));
    wanted.titleVersion = TITLE_VERSION + 1;
    Check("another version of the title has none",
          ticket_cache::LookUpServiceTicket(storage, HARD_DISK_KEY, OWNER_KEYS, wanted, 1500, &foundService) == Lookup::MISSING);
    wanted.titleVersion = TITLE_VERSION;
    std::array<uint32_t, 3> fewer = {1, 2, 15};
    static_cast<void>(kerberos::ArrangeServiceList(fewer, &wanted.services));
    wanted.serviceCount = 3;
    Check("another list of services has none",
          ticket_cache::LookUpServiceTicket(storage, HARD_DISK_KEY, OWNER_KEYS, wanted, 1500, &foundService) == Lookup::MISSING);
    wanted.services = service.services;
    wanted.serviceCount = 4;
    Check("an expired service ticket", ticket_cache::LookUpServiceTicket(storage, HARD_DISK_KEY, OWNER_KEYS, wanted, 3001, &foundService) == Lookup::MISSING &&
                                           ticket_cache::LookUpServiceTicket(storage, HARD_DISK_KEY, OWNER_KEYS, wanted, 1500, &foundService) ==
                                               Lookup::MISSING);
    Check("a look-up says what it found", std::string(ticket_cache::DescribeLookup(Lookup::AGEING)) == "past the middle of its life" &&
                                              std::string(ticket_cache::DescribeResult(ticket_cache::Result::NOT_A_CACHE)) == "not a ticket cache file");
}

// --- Cut and damaged input

// Runs every parser that takes received bytes over them; true when one of them takes them.
bool IsTaken(std::span<const std::byte> bytes)
{
    kerberos::KDCRequest request;
    kerberos::KDCReply reply;
    kerberos::KDCError error;
    kerberos::APRequest proof;
    kerberos::EncryptedData data;
    kerberos::ReplyPart part;
    kerberos::Authenticator authenticator;
    std::array<std::byte, 20> subkey;
    std::array<uint64_t, 1> times = {NOW};
    std::array<uint32_t, 1> nonces = {NONCE};
    bool taken = kerberos::ParseKDCRequest(bytes, &request) == kerberos::Result::SUCCESS;
    if (kerberos::ParseKDCReply(bytes, &reply) == kerberos::Result::SUCCESS) {
        taken = true;
        // What follows a parse in a sign-in, on whatever the damaged reply now holds.
        kerberos::TicketGrant grant;
        kerberos::ServiceAddresses addresses;
        keys::AccountRecord account;
        static_cast<void>(kerberos::ReadTicketGrant(reply, SESSION_KEY, nonces, &grant));
        static_cast<void>(kerberos::ReadServiceAddresses(reply, SESSION_KEY, nonces, false, &addresses));
        static_cast<void>(kerberos::ReadAccountCreation(reply, SESSION_KEY, nonces, &account));
    }
    taken = taken || kerberos::ParseKDCError(bytes, &error) == kerberos::Result::SUCCESS;
    taken = taken || kerberos::ParseAPRequest(bytes, &proof) == kerberos::Result::SUCCESS;
    taken = taken || kerberos::ParseEncryptedData(bytes, &data) == kerberos::Result::SUCCESS;
    taken = taken || kerberos::ParseReplyPart(bytes, &part) == kerberos::Result::SUCCESS;
    taken = taken || kerberos::ParseAuthenticator(bytes, &authenticator) == kerberos::Result::SUCCESS;
    taken = taken || kerberos::ReadGatewayReply(bytes, MakeRun<16>(0xE0), times, subkey) == kerberos::Result::SUCCESS;
    return taken;
}

// One whole message of every kind a parser reads.
std::vector<std::vector<std::byte>> MakeMessages()
{
    std::vector<std::vector<std::byte>> messages;
    std::array<std::byte, kerberos::MAX_MESSAGE_BYTES> buffer;
    size_t size = 0;

    std::vector<std::byte> ticket = MakeTicket(200, 0x77);
    std::vector<std::byte> echo = FromHex("0102030405060708");
    kerberos::ASRequestInput asInput = MakeASInput();
    asInput.previousTicket = ticket;
    asInput.previousSessionKey = SESSION_KEY;
    asInput.echo = echo;
    static_cast<void>(kerberos::BuildASRequest(asInput, buffer, &size));
    messages.emplace_back(buffer.begin(), buffer.begin() + size);

    kerberos::TicketGrant combined = MakeCombinedTicket();
    kerberos::TGSRequestInput tgsInput;
    tgsInput.combinedTicket = &combined;
    tgsInput.services = MakeServiceRequest();
    tgsInput.now = NOW;
    tgsInput.nonce = NONCE;
    static_cast<void>(kerberos::BuildTGSRequest(tgsInput, buffer, &size));
    messages.emplace_back(buffer.begin(), buffer.begin() + size);

    kerberos::Key nonceKey = kerberos::DeriveNonceKey(SESSION_KEY, NONCE);
    std::array<std::byte, kerberos::SERVICE_ADDRESSES_BYTES> addresses;
    kerberos::WriteServiceAddresses(MakeServiceAddresses(), false, addresses);
    std::vector<std::byte> addressesEntry = MakeEncryptedEntry(nonceKey, kerberos::USAGE_SERVICE_ADDRESSES, addresses);
    std::array<std::byte, kerberos::ACCOUNT_CREATION_BYTES> creation;
    kerberos::WriteAccountCreation(MakeAccount(), creation);
    std::vector<std::byte> creationEntry = MakeEncryptedEntry(nonceKey, kerberos::USAGE_ACCOUNT_CREATION, creation);
    kerberos::PreauthenticationList entries;
    entries.entries[0] = kerberos::PreauthenticationEntry{.type = kerberos::PREAUTHENTICATION_SERVICE_ADDRESSES, .value = addressesEntry};
    entries.entries[1] = kerberos::PreauthenticationEntry{.type = kerberos::PREAUTHENTICATION_ACCOUNT_CREATION, .value = creationEntry};
    entries.count = 2;
    messages.push_back(MakeReply(kerberos::MessageType::TGS_REPLY, MakeReplyPart(MakeRun<16>(0xE0), NONCE), SESSION_KEY, ticket, entries));
    messages.push_back(MakeReply(kerberos::MessageType::AS_REPLY, MakeReplyPart(SESSION_KEY, NONCE), SESSION_KEY, ticket, {}));

    kerberos::KDCError error;
    error.code = kerberos::ERROR_PREAUTHENTICATION_REQUIRED;
    error.serverTime = NOW;
    error.text = std::span(echo).first(4);
    error.data = echo;
    static_cast<void>(kerberos::BuildKDCError(error, "XBOX.COM", kerberos::MakePrincipalName(2, "krbtgt", "XBOX.COM"), buffer, &size));
    messages.emplace_back(buffer.begin(), buffer.begin() + size);

    std::array<std::byte, 20> checksum = MakeRun<20>(0x20);
    kerberos::TicketGrant serviceTicket = MakeServiceTicket(MakeRun<16>(0xE0));
    static_cast<void>(kerberos::BuildGatewayRequest(serviceTicket, checksum, NOW, TEST_CONFOUNDER, buffer, &size));
    messages.emplace_back(buffer.begin(), buffer.begin() + size);

    kerberos::APReplyPart apPart;
    apPart.clientTime = NOW - NOW % kerberos::FILETIME_PER_MICROSECOND;
    apPart.hasSubkey = true;
    apPart.subkeyType = kerberos::CHECKSUM_KEY_EXCHANGE;
    apPart.subkey = checksum;
    apPart.hasSequenceNumber = true;
    apPart.sequenceNumber = 7;
    static_cast<void>(kerberos::BuildAPReply(apPart, MakeRun<16>(0xE0), kerberos::USAGE_GATEWAY_REPLY, TEST_CONFOUNDER, buffer, &size));
    messages.emplace_back(buffer.begin(), buffer.begin() + size);

    // The clear parts: a reply part, an authenticator, encrypted data.
    static_cast<void>(kerberos::BuildReplyPart(MakeReplyPart(SESSION_KEY, NONCE), kerberos::MessageType::TGS_REPLY, buffer, &size));
    messages.emplace_back(buffer.begin(), buffer.begin() + size);
    kerberos::Authenticator authenticator;
    authenticator.clientRealm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    authenticator.clientName = kerberos::MakePrincipalName(10, "name");
    authenticator.hasChecksum = true;
    authenticator.checksumType = kerberos::CHECKSUM_MD5;
    authenticator.checksum = checksum;
    authenticator.clientTime = NOW;
    authenticator.hasSequenceNumber = true;
    authenticator.sequenceNumber = NONCE;
    static_cast<void>(kerberos::BuildAuthenticator(authenticator, buffer, &size));
    messages.emplace_back(buffer.begin(), buffer.begin() + size);
    messages.push_back(addressesEntry);
    return messages;
}

// The file of the users' sign-in times: one sector without records, fifteen users, each entry the user's id, the time
// and eight zero bytes. A look-up of a user without an entry, or in a file that is absent or damaged, gives 0; a
// sixteenth user takes the place of the entry written longest ago.
void TestLogonTimes()
{
    using ticket_cache::CacheKind;
    const ticket_cache::CacheShape &shape = ticket_cache::GetCacheShape(CacheKind::LOGON_TIMES);
    Check("the sign-in times file's shape", shape.slotCount == 15 && shape.recentItemCount == 1 && shape.indexDataBytes == 24 &&
                                                shape.keyBytes == 8 && shape.recordBytes == 0 && shape.firstIndexOffset == 54 &&
                                                shape.fileBytes == 512);
    ticket_cache::MemoryCacheStorage storage;
    std::array<uint64_t, 2> users = {0x0009000000000002, 0x0009000012345678};
    std::array<uint64_t, 3> times{};
    std::array<uint64_t, 3> asked = {users[0], users[1], 0x0009000000000777};
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, asked, times);
    Check("no file, no times", times[0] == 0 && times[1] == 0 && times[2] == 0);
    Check("a look-up makes no file", storage.GetFile(CacheKind::LOGON_TIMES).empty());
    Check("the time of two users is stored", ticket_cache::StoreLogonTimes(storage, HARD_DISK_KEY, users, 0x01D0000011223344));
    const std::vector<std::byte> &file = storage.GetFile(CacheKind::LOGON_TIMES);
    Check("the file is one sector", file.size() == 512);
    Check("the header: 15 slots, 1 recent item, 24 bytes of index data, 8 of key, no record, the next stamp 3",
          Hex(std::span(file).first(24)), "0f00000001000000180000000800000000000000" "03000000");
    Check("the recent item, written twice: mark, slot 1, the second user's id, the time, eight zeros, mark",
          Hex(std::span(file).subspan(24, 30)), "2c" "01000000" "7856341200000900" "4433221100" "00d001" "0000000000000000" "2c");
    Check("the first index entry: mark, stamp 1, the first user's id, the time, eight zeros",
          Hex(std::span(file).subspan(54, 29)), "2b" "01000000" "0200000000000900" "4433221100" "00d001" "0000000000000000");
    Check("the second index entry: mark, stamp 2, the second user", Hex(std::span(file).subspan(83, 13)), "2b" "02000000" "7856341200000900");
    Check("the third index entry is free", file[112] == std::byte{0x2A});
    crypto::hash::SHA1Digest sectorDigest = crypto::hash::ComputeHMACSHA1(HARD_DISK_KEY, std::span(file).first(500));
    Check("the sector ends with 12 bytes of its payload's HMAC", std::ranges::equal(std::span(file).subspan(500, 12), std::span(sectorDigest).first(12)));
    Check("the file is a cache of its kind", ticket_cache::CheckCacheFile(CacheKind::LOGON_TIMES, HARD_DISK_KEY, file), ticket_cache::Result::SUCCESS);
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, asked, times);
    Check("both users' times are found, and none for a third", times[0] == 0x01D0000011223344 && times[1] == 0x01D0000011223344 && times[2] == 0);

    Check("a later time of the first user alone", ticket_cache::StoreLogonTimes(storage, HARD_DISK_KEY, std::span(users).first(1), 0x01D0000099999999));
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, asked, times);
    Check("replaces that user's time in its slot", times[0] == 0x01D0000099999999 && times[1] == 0x01D0000011223344 &&
                                                       storage.GetFile(CacheKind::LOGON_TIMES)[112] == std::byte{0x2A});

    // Thirteen more users fill the file; the sixteenth takes the slot written longest ago, the second user's.
    for (uint64_t user = 1; user <= 13; user++) {
        std::array<uint64_t, 1> one = {0x0009000000001000 + user};
        Check("a further user is stored", ticket_cache::StoreLogonTimes(storage, HARD_DISK_KEY, one, 0x01D00000A0000000 + user));
    }
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, asked, times);
    Check("with fifteen users every time is kept", times[0] == 0x01D0000099999999 && times[1] == 0x01D0000011223344);
    std::array<uint64_t, 1> sixteenth = {0x0009000000002000};
    Check("a sixteenth user is stored", ticket_cache::StoreLogonTimes(storage, HARD_DISK_KEY, sixteenth, 0x01D00000B0000000));
    std::array<uint64_t, 4> after = {users[0], users[1], 0x0009000000001001, sixteenth[0]};
    std::array<uint64_t, 4> afterTimes{};
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, after, afterTimes);
    Check("it took the place of the entry written longest ago", afterTimes[0] == 0x01D0000099999999 && afterTimes[1] == 0 &&
                                                                    afterTimes[2] == 0x01D00000A0000001 && afterTimes[3] == 0x01D00000B0000000);

    storage.GetFile(CacheKind::LOGON_TIMES)[60] ^= std::byte{1};
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, after, afterTimes);
    Check("a damaged file gives no times", afterTimes[0] == 0 && afterTimes[2] == 0 && afterTimes[3] == 0);
    Check("and the next store makes it anew", ticket_cache::StoreLogonTimes(storage, HARD_DISK_KEY, sixteenth, 0x01D00000C0000000));
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, after, afterTimes);
    Check("with that store's user alone", afterTimes[0] == 0 && afterTimes[3] == 0x01D00000C0000000);
    ticket_cache::LookUpLogonTimes(storage, ACCOUNT_KEY, after, afterTimes);
    Check("under another console's key the file gives no times", afterTimes[3] == 0);
}

// The first payload bytes of a sign-in times entry's index data: the user's id as it is stored.
uint64_t ReadLogonTimeUser(std::span<const std::byte> file, size_t slot)
{
    return ReadLittleEndian<uint64_t>(file, 54 + 29 * slot + 5);
}

uint32_t ReadLogonTimeStamp(std::span<const std::byte> file, size_t slot)
{
    return ReadLittleEndian<uint32_t>(file, 54 + 29 * slot + 1);
}

std::array<std::byte, ticket_cache::LOGON_TIME_INDEX_BYTES> MakeLogonTimeEntry(uint64_t userId, uint64_t time)
{
    std::array<std::byte, ticket_cache::LOGON_TIME_INDEX_BYTES> indexData{};
    WriteLittleEndian<uint64_t>(indexData, 0, userId);
    WriteLittleEndian<uint64_t>(indexData, 8, time);
    return indexData;
}

// Which entry of the sign-in times file a user's time is written to: the users of one sign-in get one time and
// consecutive stamps in the order of their ports; in a full file a new user takes the entry with the smallest stamp,
// the earlier entry of two equal stamps, also when that entry is a returning user's of the same sign-in; an entry
// whose stamp the header's next stamp has not reached goes before every other; and the copy of the entry used last
// names the slot when it holds the user.
void TestLogonTimeSlots()
{
    using ticket_cache::CacheKind;
    ticket_cache::MemoryCacheStorage storage;
    // Fifteen users fill the file, one sign-in each: user n has stamp n in slot n - 1.
    for (uint64_t user = 1; user <= 15; user++) {
        std::array<uint64_t, 1> one = {0x0009000000003000 + user};
        static_cast<void>(ticket_cache::StoreLogonTimes(storage, HARD_DISK_KEY, one, 0x01D0000000000000 + user));
    }
    // A sign-in of four users: a new one on port 0, the user with the smallest stamp on port 1, a new one on port 2
    // and the user of slot 9 on port 3.
    std::array<uint64_t, 4> players = {0x0009000000004001, 0x0009000000003001, 0x0009000000004002, 0x000900000000300A};
    Check("a sign-in of four users is stored", ticket_cache::StoreLogonTimes(storage, HARD_DISK_KEY, players, 0x01D0000000001000));
    const std::vector<std::byte> &file = storage.GetFile(CacheKind::LOGON_TIMES);
    Check("the new user on port 0 takes the entry with the smallest stamp, the returning user's",
          ReadLogonTimeUser(file, 0) == players[0] && ReadLogonTimeStamp(file, 0) == 16);
    Check("the returning user, written next, takes the entry with the next smallest stamp",
          ReadLogonTimeUser(file, 1) == players[1] && ReadLogonTimeStamp(file, 1) == 17);
    Check("the new user on port 2 the one after it", ReadLogonTimeUser(file, 2) == players[2] && ReadLogonTimeStamp(file, 2) == 18);
    Check("and the user on port 3 keeps its own entry, with the largest stamp",
          ReadLogonTimeUser(file, 9) == players[3] && ReadLogonTimeStamp(file, 9) == 19);
    Check("the header's next stamp follows the last user's", ReadLittleEndian<uint32_t>(file, 20) == 20);
    Check("the recent item names the last user written, in its slot",
          ReadLittleEndian<uint32_t>(file, 25) == 9 && ReadLittleEndian<uint64_t>(file, 29) == players[3]);
    std::array<uint64_t, 4> times{};
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, players, times);
    Check("the four have one time", times[0] == 0x01D0000000001000 && times[1] == times[0] && times[2] == times[0] && times[3] == times[0]);
    std::array<uint64_t, 2> replaced = {0x0009000000003002, 0x0009000000003003};
    std::array<uint64_t, 2> replacedTimes = {1, 1};
    ticket_cache::LookUpLogonTimes(storage, HARD_DISK_KEY, replaced, replacedTimes);
    Check("the users whose entries went have no time", replacedTimes[0] == 0 && replacedTimes[1] == 0);

    // The container's rule on a file of its own: two entries with one stamp, an entry with a stamp the file has not
    // reached, and a recent item that names a slot.
    std::array<std::byte, ticket_cache::CACHE_SECTOR_BYTES> own;
    static_cast<void>(ticket_cache::FormatCacheFile(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own));
    for (uint64_t user = 1; user <= 15; user++)
        static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, MakeLogonTimeEntry(user, 100 + user), {}));
    // Slots 3 and 7 get the smallest stamp of all, 0.
    WriteLittleEndian<uint32_t>(own, 54 + 29 * 3 + 1, 0);
    WriteLittleEndian<uint32_t>(own, 54 + 29 * 7 + 1, 0);
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, MakeLogonTimeEntry(0x51, 200), {}));
    Check("of two entries with the smallest stamp the earlier one goes", ReadLogonTimeUser(own, 3) == 0x51 && ReadLogonTimeUser(own, 7) == 8);
    // Slots 10 and 12 get stamps beyond the header's next stamp: they go before slot 7, the later of them first.
    WriteLittleEndian<uint32_t>(own, 54 + 29 * 10 + 1, 5000);
    WriteLittleEndian<uint32_t>(own, 54 + 29 * 12 + 1, 4000);
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, MakeLogonTimeEntry(0x52, 201), {}));
    Check("an entry whose stamp the file has not reached goes before the smallest stamp, the last such entry first",
          ReadLogonTimeUser(own, 12) == 0x52 && ReadLogonTimeUser(own, 10) == 11 && ReadLogonTimeUser(own, 7) == 8);
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, MakeLogonTimeEntry(0x53, 202), {}));
    Check("then the other one", ReadLogonTimeUser(own, 10) == 0x53 && ReadLogonTimeUser(own, 7) == 8);
    // The recent item holds user 0x53 in slot 10; with its slot number changed to 5, a write of that user goes there.
    WriteLittleEndian<uint32_t>(own, 25, 5);
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, MakeLogonTimeEntry(0x53, 203), {}));
    Check("the recent item names the slot of the user it holds",
          ReadLogonTimeUser(own, 5) == 0x53 && ReadLittleEndian<uint64_t>(own, 54 + 29 * 5 + 5 + 8) == 203 &&
              ReadLittleEndian<uint64_t>(own, 54 + 29 * 10 + 5 + 8) == 202);
    // A free entry is taken before any entry in use, and an entry in use under the key before a free one.
    std::array<std::byte, 8> freedKey{};
    WriteLittleEndian<uint64_t>(freedKey, 0, 2);
    static_cast<void>(ticket_cache::DeleteCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, freedKey));
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, MakeLogonTimeEntry(15, 204), {}));
    Check("a user with an entry keeps it while an earlier entry is free",
          own[54 + 29 * 1] == std::byte{0x2A} && ReadLittleEndian<uint64_t>(own, 54 + 29 * 14 + 5 + 8) == 204);
    static_cast<void>(ticket_cache::StoreCacheEntry(CacheKind::LOGON_TIMES, HARD_DISK_KEY, own, MakeLogonTimeEntry(0x54, 205), {}));
    Check("a new user takes the free entry", ReadLogonTimeUser(own, 1) == 0x54);
}

// Every whole message is taken by its parser, no message cut short at any byte is taken by any parser, and no parser
// reads outside a damaged message whatever it then holds.
void TestDamagedInput()
{
    std::vector<std::vector<std::byte>> messages = MakeMessages();
    bool wholeTaken = true;
    bool cutRefused = true;
    size_t cuts = 0;
    for (const std::vector<std::byte> &message : messages) {
        wholeTaken = wholeTaken && !message.empty() && IsTaken(message);
        for (size_t size = 0; size < message.size(); size++) {
            // A buffer of exactly the cut size, so that the address sanitizer sees any read past it.
            std::vector<std::byte> cut(message.begin(), message.begin() + size);
            cutRefused = cutRefused && !IsTaken(cut);
            cuts++;
        }
    }
    Check("every whole message is taken (" + std::to_string(messages.size()) + " kinds)", wholeTaken);
    Check("no cut message is taken (" + std::to_string(cuts) + " cuts)", cutRefused);

    Sequence sequence;
    size_t damaged = 0;
    for (const std::vector<std::byte> &message : messages) {
        // Each byte in turn set to the values that matter most to a DER reader, then random damage.
        for (size_t offset = 0; offset < message.size(); offset++) {
            for (uint8_t value : {0x00, 0x7F, 0x80, 0x81, 0x84, 0xFF}) {
                std::vector<std::byte> changed = message;
                changed[offset] = static_cast<std::byte>(value);
                static_cast<void>(IsTaken(changed));
                damaged++;
            }
        }
        for (int round = 0; round < 2000; round++) {
            std::vector<std::byte> changed = message;
            size_t count = 1 + sequence.Next() % 4;
            for (size_t index = 0; index < count; index++)
                changed[sequence.Next() % changed.size()] = static_cast<std::byte>(sequence.Next());
            changed.resize(changed.size() - sequence.Next() % 3);
            static_cast<void>(IsTaken(changed));
            damaged++;
        }
    }
    Check("damaged messages are read within their bounds (" + std::to_string(damaged) + " messages)", true);

    // Bytes that are no message at all.
    for (int round = 0; round < 5000; round++) {
        std::vector<std::byte> noise(sequence.Next() % 64);
        for (std::byte &item : noise)
            item = static_cast<std::byte>(sequence.Next());
        if (!noise.empty() && round % 2 == 0)
            noise[0] = static_cast<std::byte>(kerberos::ApplicationTag(static_cast<uint8_t>(10 + sequence.Next() % 6)));
        static_cast<void>(IsTaken(noise));
    }
    Check("noise is read within its bounds", true);

    // Nesting as deep as a datagram allows.
    std::vector<std::byte> nested;
    for (int depth = 0; depth < 700; depth++) {
        nested.push_back(std::byte{0x30});
        nested.push_back(std::byte{0x80});
    }
    Check("deep nesting is refused", !IsTaken(nested));

    // The stored records, cut at every size.
    bool recordsRefused = true;
    std::array<std::byte, keys::SECTOR_BYTES> sector;
    keys::BuildSector(MakePayload(), sector);
    std::vector<std::byte> record = FromHex(HARD_DISK_RECORD);
    for (size_t size = 0; size < keys::SECTOR_BYTES; size++) {
        std::vector<std::byte> cut(sector.begin(), sector.begin() + size);
        keys::SectorPayload payload;
        recordsRefused = recordsRefused && keys::ParseSector(cut, &payload) != keys::Result::SUCCESS;
        if (size < record.size()) {
            std::vector<std::byte> cutRecord(record.begin(), record.begin() + size);
            keys::AccountRecord account;
            kerberos::ServiceRequest services;
            kerberos::ServiceAddresses addresses;
            kerberos::Result creation = kerberos::ParseAccountCreation(cutRecord, &account);
            recordsRefused = recordsRefused && creation == (size == 84 ? kerberos::Result::MALFORMED : kerberos::Result::WRONG_SIZE) &&
                             keys::ParseAccountRecord(cutRecord, keys::ProtectMachineAccount(HARD_DISK_KEY), &account) != keys::Result::SUCCESS &&
                             kerberos::ParseServiceRequest(cutRecord, &services) != kerberos::Result::SUCCESS &&
                             kerberos::ParseServiceAddresses(cutRecord, false, &addresses) != kerberos::Result::SUCCESS;
        }
    }
    Check("no cut record is taken", recordsRefused);
}

}  // namespace

int main()
{
    TestStorageKeys();
    TestSectorFrame();
    TestNetworkConfiguration();
    TestUserIndex();
    TestAccountRecords();
    TestMachineCredentials();
    TestAccountStore();
    TestDEREncoding();
    TestDERRefusals();
    TestEncryption();
    TestNames();
    TestASRequest();
    TestTicketGrant();
    TestAccountCreation();
    TestTGSRequest();
    TestTGSReply();
    TestServerError();
    TestGatewayExchange();
    TestTicketCache();
    TestCacheFile();
    TestCacheRecords();
    TestCachedTickets();
    TestLogonTimes();
    TestLogonTimeSlots();
    TestDamagedInput();
    std::printf("online_host: done, %d passed, %d failed\n", checks - failures, failures);
    return failures;
}
