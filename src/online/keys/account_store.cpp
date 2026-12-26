// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The accounts on the hard disk (online/keys/keys.h): the machine account in configuration sector 1, and the users in
// sectors 4 to 11 as the index in sector 3 lists them. Reads and writes go through ConsoleAccess.

#include "online/keys/keys.h"

#include <algorithm>

namespace xodk::online::keys {

namespace {

// Reads a configuration sector and takes its payload out.
Result ReadPayload(ConsoleAccess &console, uint32_t sectorIndex, SectorPayload *payload)
{
    std::array<std::byte, SECTOR_BYTES> sector;
    if (!console.ReadSector(sectorIndex, sector)) {
        payload->fill(std::byte{0});
        return Result::READ_FAILED;
    }
    return ParseSector(sector, payload);
}

}  // namespace

Result LoadMachineAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, AccountRecord *account)
{
    *account = AccountRecord{};
    SectorPayload payload;
    Result result = ReadPayload(console, LocateSector(MACHINE_ACCOUNT_SECTOR, environmentTag), &payload);
    if (result != Result::SUCCESS)
        return result;
    return ParseAccountRecord(payload, ProtectMachineAccount(hardDiskKey), account);
}

Result SaveMachineAccount(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, const AccountRecord &account)
{
    // The rest of the payload stays as the sector has it; an absent sector gives zeros.
    SectorPayload payload;
    uint32_t sectorIndex = LocateSector(MACHINE_ACCOUNT_SECTOR, environmentTag);
    static_cast<void>(ReadPayload(console, sectorIndex, &payload));
    Result result = WriteAccountRecord(account, ProtectMachineAccount(hardDiskKey), std::span(payload).first<ACCOUNT_RECORD_BYTES>());
    if (result != Result::SUCCESS)
        return result;
    std::array<std::byte, SECTOR_BYTES> sector;
    BuildSector(payload, sector);
    return console.WriteSector(sectorIndex, sector) ? Result::SUCCESS : Result::WRITE_FAILED;
}

size_t LoadUserAccounts(ConsoleAccess &console, std::string_view environmentTag, const ConsoleKey &hardDiskKey, std::span<AccountRecord> users)
{
    SectorPayload payload;
    if (ReadPayload(console, LocateSector(USER_INDEX_SECTOR, environmentTag), &payload) != Result::SUCCESS)
        return 0;
    UserIndex index = ParseUserIndex(payload);
    size_t count = 0;
    for (uint32_t slot = 0; slot < USER_SLOT_COUNT; slot++) {
        if (index[slot].inUse == 0)
            continue;
        if (ReadPayload(console, LocateSector(FIRST_USER_SECTOR + slot, environmentTag), &payload) != Result::SUCCESS)
            continue;
        AccountRecord account;
        if (ParseAccountRecord(payload, ProtectUserAccount(hardDiskKey, index[slot].vector), &account) != Result::SUCCESS)
            continue;
        auto known = std::find_if(users.begin(), users.begin() + count, [&account](const AccountRecord &user) {
            return user.userId == account.userId;
        });
        if (known != users.begin() + count) {
            if (account.stamp > known->stamp)
                *known = account;
            continue;
        }
        if (count == users.size())
            break;
        users[count] = account;
        count++;
    }
    return count;
}

}  // namespace xodk::online::keys
