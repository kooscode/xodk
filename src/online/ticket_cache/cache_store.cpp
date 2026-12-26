// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tickets looked up in and written to the ticket caches through their storage (online/ticket_cache/ticket_cache.h): a
// look-up reads the kind's file whole, finds the entry and judges the ticket's age; an expired ticket and one whose
// session key does not decrypt are deleted. A file that is absent or damaged reads as an empty cache and is made anew
// by the next write. The file's buffer comes from the heap for the length of one call. The users' sign-in times, in
// their one-sector file, are read and written here as well.

#include "online/ticket_cache/ticket_cache.h"

#include <algorithm>
#include <memory>
#include <new>
#include "online/byte_fields.h"

namespace xodk::online::ticket_cache {

// --- Files in memory

bool MemoryCacheStorage::ReadCacheFile(CacheKind kind, std::span<std::byte> file)
{
    const std::vector<std::byte> &stored = GetFile(kind);
    if (stored.empty() || stored.size() != file.size())
        return false;
    std::copy(stored.begin(), stored.end(), file.begin());
    return true;
}

bool MemoryCacheStorage::WriteCacheFile(CacheKind kind, std::span<const std::byte> file)
{
    GetFile(kind).assign(file.begin(), file.end());
    return true;
}

bool MemoryCacheStorage::DeleteCacheFile(CacheKind kind)
{
    GetFile(kind).clear();
    return true;
}

std::vector<std::byte> &MemoryCacheStorage::GetFile(CacheKind kind)
{
    return files[static_cast<size_t>(kind)];
}

// --- Tickets in the cache

const char *DescribeLookup(Lookup lookup)
{
    switch (lookup) {
    case Lookup::FRESH:
        return "fresh";
    case Lookup::AGEING:
        return "past the middle of its life";
    case Lookup::MISSING:
        return "missing";
    }
    return "unknown";
}

namespace {

// A kind's file in memory.
struct LoadedFile {
    std::unique_ptr<std::byte[]> bytes;
    size_t size = 0;

    [[nodiscard]] std::span<std::byte> Get() const
    {
        return std::span(bytes.get(), size);
    }
};

// Reads the kind's file. A file that is absent or no cache gives an empty cache when makeNew is set, and nothing
// (bytes null) otherwise; so does a heap without room for the file.
LoadedFile LoadFile(CacheStorage &storage, CacheKind kind, const keys::ConsoleKey &hardDiskKey, bool makeNew)
{
    LoadedFile file;
    file.size = GetCacheShape(kind).fileBytes;
    file.bytes.reset(new (std::nothrow) std::byte[file.size]);
    if (file.bytes == nullptr)
        return file;
    if (storage.ReadCacheFile(kind, file.Get()) && CheckCacheFile(kind, hardDiskKey, file.Get()) == Result::SUCCESS)
        return file;
    if (!makeNew || FormatCacheFile(kind, hardDiskKey, file.Get()) != Result::SUCCESS)
        file.bytes.reset();
    return file;
}

// Deletes the entry with this key and writes the file back.
void DropEntry(CacheStorage &storage, CacheKind kind, const keys::ConsoleKey &hardDiskKey, const LoadedFile &file, std::span<const std::byte> entryKey)
{
    if (DeleteCacheEntry(kind, hardDiskKey, file.Get(), entryKey) == Result::SUCCESS) {
        // A failed write leaves the entry, which the next look-up drops again.
        static_cast<void>(storage.WriteCacheFile(kind, file.Get()));
    }
}

// What a parsed entry's ticket is good for now; an entry that is to be deleted reads as MISSING with *drop set.
Lookup JudgeEntry(Result parsed, const kerberos::TicketGrant &grant, uint64_t now, bool *drop)
{
    *drop = parsed == Result::KEY_CHECK_FAILED;
    if (parsed != Result::SUCCESS)
        return Lookup::MISSING;
    switch (kerberos::ClassifyTicketAge(now, grant.startTime, grant.endTime)) {
    case kerberos::TicketAge::FRESH:
        return Lookup::FRESH;
    case kerberos::TicketAge::AGEING:
        return Lookup::AGEING;
    case kerberos::TicketAge::EXPIRED:
        break;
    }
    *drop = true;
    return Lookup::MISSING;
}

}  // namespace

Lookup LookUpCombinedTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                            const TicketOwners &owners, uint64_t now, CombinedTicket *ticket)
{
    *ticket = CombinedTicket{};
    LoadedFile file = LoadFile(storage, CacheKind::COMBINED_TICKET, hardDiskKey, false);
    if (file.bytes == nullptr)
        return Lookup::MISSING;
    CombinedKey key = MakeCombinedKey(owners);
    std::array<std::byte, COMBINED_INDEX_BYTES> indexData;
    std::array<std::byte, COMBINED_RECORD_BYTES> record;
    if (FindCacheEntry(CacheKind::COMBINED_TICKET, hardDiskKey, file.Get(), key, indexData, record) != Result::SUCCESS)
        return Lookup::MISSING;
    bool drop = false;
    Lookup lookup = JudgeEntry(ParseCombinedTicket(indexData, record, userKeys, hardDiskKey, ticket), ticket->grant, now, &drop);
    if (drop)
        DropEntry(storage, CacheKind::COMBINED_TICKET, hardDiskKey, file, key);
    if (lookup == Lookup::MISSING)
        *ticket = CombinedTicket{};
    return lookup;
}

Lookup LookUpServiceTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                           const ServiceTicket &wanted, uint64_t now, ServiceTicket *ticket)
{
    *ticket = ServiceTicket{};
    LoadedFile file = LoadFile(storage, CacheKind::SERVICE_TICKET, hardDiskKey, false);
    if (file.bytes == nullptr)
        return Lookup::MISSING;
    ServiceKey key = MakeServiceKey(wanted);
    std::array<std::byte, SERVICE_INDEX_BYTES> indexData;
    std::array<std::byte, SERVICE_RECORD_BYTES> record;
    if (FindCacheEntry(CacheKind::SERVICE_TICKET, hardDiskKey, file.Get(), key, indexData, record) != Result::SUCCESS)
        return Lookup::MISSING;
    bool drop = false;
    Lookup lookup = JudgeEntry(ParseServiceTicket(indexData, record, userKeys, hardDiskKey, ticket), ticket->grant, now, &drop);
    if (drop)
        DropEntry(storage, CacheKind::SERVICE_TICKET, hardDiskKey, file, key);
    if (lookup == Lookup::MISSING)
        *ticket = ServiceTicket{};
    return lookup;
}

bool StoreCombinedTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                         const CombinedTicket &ticket)
{
    std::array<std::byte, COMBINED_INDEX_BYTES> indexData;
    std::array<std::byte, COMBINED_RECORD_BYTES> record;
    if (WriteCombinedTicket(ticket, userKeys, hardDiskKey, indexData, record) != Result::SUCCESS)
        return false;
    LoadedFile file = LoadFile(storage, CacheKind::COMBINED_TICKET, hardDiskKey, true);
    if (file.bytes == nullptr || StoreCacheEntry(CacheKind::COMBINED_TICKET, hardDiskKey, file.Get(), indexData, record) != Result::SUCCESS)
        return false;
    return storage.WriteCacheFile(CacheKind::COMBINED_TICKET, file.Get());
}

bool StoreServiceTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                        const ServiceTicket &ticket)
{
    std::array<std::byte, SERVICE_INDEX_BYTES> indexData;
    std::array<std::byte, SERVICE_RECORD_BYTES> record;
    if (WriteServiceTicket(ticket, userKeys, hardDiskKey, indexData, record) != Result::SUCCESS)
        return false;
    LoadedFile file = LoadFile(storage, CacheKind::SERVICE_TICKET, hardDiskKey, true);
    if (file.bytes == nullptr || StoreCacheEntry(CacheKind::SERVICE_TICKET, hardDiskKey, file.Get(), indexData, record) != Result::SUCCESS)
        return false;
    return storage.WriteCacheFile(CacheKind::SERVICE_TICKET, file.Get());
}

// --- When users last signed in

namespace {

// An entry's index data: the user's id, the time, and eight bytes that are 0.
constexpr size_t LOGON_TIME_OFFSET = 8;

using LogonTimesFile = std::array<std::byte, CACHE_SECTOR_BYTES>;

}  // namespace

bool StoreLogonTimes(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds, uint64_t time)
{
    LogonTimesFile file;
    bool isCache = storage.ReadCacheFile(CacheKind::LOGON_TIMES, file) && CheckCacheFile(CacheKind::LOGON_TIMES, hardDiskKey, file) == Result::SUCCESS;
    if (!isCache && FormatCacheFile(CacheKind::LOGON_TIMES, hardDiskKey, file) != Result::SUCCESS)
        return false;
    for (uint64_t userId : userIds) {
        std::array<std::byte, LOGON_TIME_INDEX_BYTES> indexData{};
        WriteLittleEndian<uint64_t>(indexData, 0, userId);
        WriteLittleEndian<uint64_t>(indexData, LOGON_TIME_OFFSET, time);
        // A user whose entry cannot be written is left out; the others are written.
        static_cast<void>(StoreCacheEntry(CacheKind::LOGON_TIMES, hardDiskKey, file, indexData, {}));
    }
    return storage.WriteCacheFile(CacheKind::LOGON_TIMES, file);
}

void LookUpLogonTimes(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds, std::span<uint64_t> times)
{
    std::fill(times.begin(), times.end(), 0);
    LogonTimesFile file;
    if (!storage.ReadCacheFile(CacheKind::LOGON_TIMES, file) || CheckCacheFile(CacheKind::LOGON_TIMES, hardDiskKey, file) != Result::SUCCESS)
        return;
    for (size_t index = 0; index < userIds.size() && index < times.size(); index++) {
        std::array<std::byte, LOGON_TIME_KEY_BYTES> entryKey;
        WriteLittleEndian<uint64_t>(entryKey, 0, userIds[index]);
        std::array<std::byte, LOGON_TIME_INDEX_BYTES> indexData;
        if (FindCacheEntry(CacheKind::LOGON_TIMES, hardDiskKey, file, entryKey, indexData, {}) == Result::SUCCESS)
            times[index] = ReadLittleEndian<uint64_t>(indexData, LOGON_TIME_OFFSET);
    }
}

}  // namespace xodk::online::ticket_cache
