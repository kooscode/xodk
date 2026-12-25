// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The tickets of an online sign-in as the console keeps them on its hard disk between runs, in the files the service's
// own clients write, so that a title signs in with the tickets another title fetched: a sign-in whose tickets are in
// the first half of their life asks no server for new ones. Two files, one for the combined ticket of a machine and its
// users and one for service tickets, each a run of 512-byte sectors (500 bytes of payload and a truncated HMAC-SHA1
// under the hard-disk key) that hold a header, a copy of the entry used last, an index of entries and one record an
// entry. A ticket's session key is stored encrypted for the console and the signed-in users
// (online/kerberos/kerberos.h, ProtectSessionKey). A third file of the same build, one sector without records, holds
// when each user last started a sign-in: the order a console lists its accounts in. Three more files of that build
// belong to the presence service's client, which writes their records (online/presence/list_cache.h): each user's
// friends list, each user's mute list, and the invite to another title a user accepted last.
//
// The file and the records are codecs over byte buffers and the rules of a ticket's age take the time as a parameter,
// so all of it builds and is tested on the PC (tests/online_host). The file itself is behind CacheStorage: the
// console's is console_storage.cpp, and MemoryCacheStorage keeps the files in memory for tests and for a title that
// must not write to the disk.
//
//     ticket_cache::ConsoleCacheStorage storage(environmentTag);
//     ticket_cache::CombinedTicket ticket;
//     if (ticket_cache::LookUpCombinedTicket(storage, hardDiskKey, userKeys, owners, now, &ticket) == ticket_cache::Lookup::FRESH)
//         ... use ticket.grant without asking the authentication server ...

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>
#include "online/kerberos/kerberos.h"
#include "online/keys/keys.h"

namespace xodk::online::ticket_cache {

// --- Results

enum class Result : uint8_t {
    SUCCESS,
    WRONG_SIZE,        // a buffer is not the size of what it must hold
    NOT_A_CACHE,       // the file's size, header or a sector's HMAC is wrong: the file is made anew
    MISSING,           // no entry with this key, or its record was not written whole
    DOES_NOT_FIT,      // a name or a ticket is longer than its field of the record
    MALFORMED,         // a record's field breaks the record's form
    KEY_CHECK_FAILED,  // the stored session key does not decrypt with these keys: the entry is deleted
};

[[nodiscard]] const char *DescribeResult(Result result);

// --- The cache file

enum class CacheKind : uint8_t {
    LOGON_TIMES = 0,      // LocalCache00.bin
    COMBINED_TICKET = 1,  // LocalCache01.bin
    SERVICE_TICKET = 2,   // LocalCache02.bin
    FRIENDS_LIST = 3,     // LocalCache03.bin
    MUTED_USERS = 4,      // LocalCache04.bin
    ACCEPTED_INVITE = 8,  // LocalCache08.bin
};

// The kinds' numbers run from 0 to one below this.
inline constexpr size_t CACHE_KIND_NUMBERS = 9;

inline constexpr size_t CACHE_SECTOR_BYTES = 512;
inline constexpr size_t CACHE_PAYLOAD_BYTES = 500;

// What each kind of file holds and where. Offsets count payload bytes: byte p is byte p % 500 of sector p / 500.
struct CacheShape {
    uint32_t slotCount = 0;        // entries the file holds
    uint32_t recentItemCount = 0;  // copies of recently used entries: 1 for the tickets and the sign-in times, else 0
    uint32_t indexDataBytes = 0;   // an entry's index data, which starts with its key
    uint32_t keyBytes = 0;
    uint32_t recordBytes = 0;      // 0: the entries have no records, and the file ends with its index
    size_t firstIndexOffset = 0;   // where the first index entry starts
    size_t recordsOffset = 0;      // where the sectors of the index end, and slot 0's record starts
    size_t recordAreaBytes = 0;    // a slot's record with its two marks, in whole sectors of payload; 0 without records
    size_t fileBytes = 0;
};

[[nodiscard]] const CacheShape &GetCacheShape(CacheKind kind);

// The largest file of any kind.
inline constexpr size_t MAX_CACHE_FILE_BYTES = 98816;

// Makes file, of exactly the kind's size, an empty cache: the header, every entry free, every sector signed.
[[nodiscard]] Result FormatCacheFile(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<std::byte> file);

// SUCCESS for a whole file of this kind: its size, its header, and the HMAC of every sector of the index.
// NOT_A_CACHE otherwise; such a file is made anew.
[[nodiscard]] Result CheckCacheFile(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> file);

// Finds the entry whose index data starts with entryKey: the copy of the entry used last first, then the index in
// order. An index entry counts only with its record whole: the record's sectors signed and its marks equal to the
// entry's. Copies the index data and the record out; record is empty for a kind without records. file has passed
// CheckCacheFile.
[[nodiscard]] Result FindCacheEntry(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> file,
                                    std::span<const std::byte> entryKey, std::span<std::byte> indexData, std::span<std::byte> record);

// Writes an entry: into the slot the copy of the entry used last names when that copy holds its key, else the slot
// that holds its key, else the first free one, else the one with the smallest stamp (of two equal stamps the earlier
// slot; a stamp the header's next stamp has not reached yet goes first); the record, then the index entry under the
// header's next stamp, then the copy of the entry used last. The sectors it touches are signed again.
[[nodiscard]] Result StoreCacheEntry(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<std::byte> file,
                                     std::span<const std::byte> indexData, std::span<const std::byte> record);

// Frees the entry with this key, and the copy of the entry used last when it is that entry. MISSING when the index has
// no such entry.
[[nodiscard]] Result DeleteCacheEntry(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<std::byte> file,
                                      std::span<const std::byte> entryKey);

// --- Records

inline constexpr size_t LOGON_TIME_INDEX_BYTES = 24;
inline constexpr size_t LOGON_TIME_KEY_BYTES = 8;
inline constexpr size_t LOGON_TIME_SLOTS = 15;
inline constexpr size_t COMBINED_INDEX_BYTES = 56;
inline constexpr size_t COMBINED_KEY_BYTES = 40;
inline constexpr size_t COMBINED_RECORD_BYTES = 0x4B8;
inline constexpr size_t SERVICE_INDEX_BYTES = 116;
inline constexpr size_t SERVICE_KEY_BYTES = 100;
inline constexpr size_t SERVICE_RECORD_BYTES = 0x528;
// The two lists: eight users each, found by the user's id, which the list's version follows in the index data.
inline constexpr size_t LIST_SLOTS = 8;
inline constexpr size_t LIST_INDEX_BYTES = 12;
inline constexpr size_t LIST_KEY_BYTES = 8;
inline constexpr size_t FRIENDS_RECORD_BYTES = 0x2D80;
inline constexpr size_t MUTED_USERS_RECORD_BYTES = 0xFD0;
// The accepted invite: one entry, found by the title it is for, whose index data is the whole record.
inline constexpr size_t ACCEPTED_INVITE_INDEX_BYTES = 288;
inline constexpr size_t ACCEPTED_INVITE_KEY_BYTES = 8;

// Whose a ticket is: the machine account's id and the signed-in users' ids in ascending order, unused slots 0.
struct TicketOwners {
    uint64_t machineId = 0;
    std::array<uint64_t, kerberos::MAX_USERS> userIds{};

    [[nodiscard]] bool operator==(const TicketOwners &other) const = default;
};

// The last ticket of a sign-in's chain, which buys service tickets.
struct CombinedTicket {
    TicketOwners owners;
    kerberos::TicketGrant grant;       // the ticket, its session key in the clear, the client names and the ticket's life
    kerberos::Realm serviceRealm{};    // the realm a TGS request with this ticket is sent for
};

// A service ticket with what its reply said about the services.
struct ServiceTicket {
    TicketOwners owners;
    uint32_t titleId = 0;
    uint32_t titleVersion = 0;
    uint32_t serviceCount = 0;
    kerberos::ServiceList services;                               // the ids asked for, in their slots
    std::array<std::byte, 4> gatewayAddress{};                    // IPv4, network order
    uint32_t bandwidth = 0;
    std::array<uint32_t, kerberos::MAX_USERS> userResults{};
    std::array<uint32_t, kerberos::MAX_USERS> userFlags{};
    std::array<uint32_t, kerberos::SERVICE_SLOTS> serviceResults{};  // by slot
    std::array<uint16_t, kerberos::SERVICE_SLOTS> servicePorts{};    // by slot
    kerberos::TicketGrant grant;                                  // the ticket; its session key is the gateway's key
    kerberos::Realm requestRealm{};                               // the realm the TGS request was sent for
};

using CombinedKey = std::array<std::byte, COMBINED_KEY_BYTES>;
using ServiceKey = std::array<std::byte, SERVICE_KEY_BYTES>;

// What a combined ticket is found by: its owners.
[[nodiscard]] CombinedKey MakeCombinedKey(const TicketOwners &owners);

// What a service ticket is found by: its owners, the title and its version, and the list of services asked for.
[[nodiscard]] ServiceKey MakeServiceKey(const ServiceTicket &ticket);

// A ticket as its index data and record, its session key protected for userKeys (the signed-in users' account keys in
// the order of their ids) and the console. DOES_NOT_FIT when the client's name or the ticket is longer than its field.
[[nodiscard]] Result WriteCombinedTicket(const CombinedTicket &ticket, std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey,
                                         std::span<std::byte, COMBINED_INDEX_BYTES> indexData, std::span<std::byte, COMBINED_RECORD_BYTES> record);

[[nodiscard]] Result ParseCombinedTicket(std::span<const std::byte> indexData, std::span<const std::byte> record,
                                         std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey, CombinedTicket *ticket);

[[nodiscard]] Result WriteServiceTicket(const ServiceTicket &ticket, std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey,
                                        std::span<std::byte, SERVICE_INDEX_BYTES> indexData, std::span<std::byte, SERVICE_RECORD_BYTES> record);

[[nodiscard]] Result ParseServiceTicket(std::span<const std::byte> indexData, std::span<const std::byte> record,
                                        std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey, ServiceTicket *ticket);

// --- Where the files are kept

class CacheStorage {
public:
    virtual ~CacheStorage() = default;

    // Reads the kind's file whole into file, which is exactly its size. False when there is none or it has another
    // size.
    [[nodiscard]] virtual bool ReadCacheFile(CacheKind kind, std::span<std::byte> file) = 0;

    // Replaces the kind's file.
    [[nodiscard]] virtual bool WriteCacheFile(CacheKind kind, std::span<const std::byte> file) = 0;

    // Removes the kind's file; true when none is left.
    [[nodiscard]] virtual bool DeleteCacheFile(CacheKind kind) = 0;
};

// The files in memory, gone with the object.
class MemoryCacheStorage final : public CacheStorage {
public:
    [[nodiscard]] bool ReadCacheFile(CacheKind kind, std::span<std::byte> file) override;
    [[nodiscard]] bool WriteCacheFile(CacheKind kind, std::span<const std::byte> file) override;
    [[nodiscard]] bool DeleteCacheFile(CacheKind kind) override;

    // The kind's file as it is kept, for a test to look at or damage; empty when there is none.
    [[nodiscard]] std::vector<std::byte> &GetFile(CacheKind kind);

private:
    std::array<std::vector<std::byte>, CACHE_KIND_NUMBERS> files;
};

// The files on the console's hard disk: CACHE\LocalCache00.bin to LocalCache08.bin on partition 1, in CACHEGSRV for a
// title whose certificate carries the environment tag "GSRV". The folder is made when a file is first written. Console
// builds only.
class ConsoleCacheStorage final : public CacheStorage {
public:
    explicit ConsoleCacheStorage(std::string_view environmentTag);

    [[nodiscard]] bool ReadCacheFile(CacheKind kind, std::span<std::byte> file) override;
    [[nodiscard]] bool WriteCacheFile(CacheKind kind, std::span<const std::byte> file) override;
    [[nodiscard]] bool DeleteCacheFile(CacheKind kind) override;

private:
    bool serviceEnvironment = false;
};

// --- Tickets in the cache

// What a look-up finds, by the ticket's age at the time given (kerberos::ClassifyTicketAge).
enum class Lookup : uint8_t {
    FRESH,    // in the first half of its life: used, and no server is asked
    AGEING,   // valid but past the middle: a new one is fetched, and this one serves when that fails
    MISSING,  // none, or one that was expired or did not decrypt and has now been deleted
};

[[nodiscard]] const char *DescribeLookup(Lookup lookup);

// The combined ticket of these owners. A file that is no cache reads as empty.
[[nodiscard]] Lookup LookUpCombinedTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                                          const TicketOwners &owners, uint64_t now, CombinedTicket *ticket);

// The service ticket with wanted's owners, title, version and services; the rest of wanted is not looked at.
[[nodiscard]] Lookup LookUpServiceTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                                         const ServiceTicket &wanted, uint64_t now, ServiceTicket *ticket);

// Writes a ticket into its file, making the file when there is none or it is no cache. False when the ticket does not
// fit its record or the storage fails.
[[nodiscard]] bool StoreCombinedTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                                       const CombinedTicket &ticket);

[[nodiscard]] bool StoreServiceTicket(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const keys::AccountKey> userKeys,
                                      const ServiceTicket &ticket);

// --- When users last signed in

// Notes time (a FILETIME), one reading of the clock, as the moment each of these users last started a sign-in, in the
// order given (the controller ports'), making the file when there is none or it is no cache: the entries get
// consecutive stamps, the first user's the smallest, and the file is written once, after the last user. The file
// holds LOGON_TIME_SLOTS users: a further one takes the place of the entry with the smallest stamp, the user whose
// latest sign-in is the oldest in the order of the sign-ins, whatever the clock said. A user whose entry cannot be
// written is left out and the others are written. False when the storage fails.
[[nodiscard]] bool StoreLogonTimes(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds, uint64_t time);

// When each of these users last started a sign-in, into times (as many as userIds): 0 for a user without an entry,
// and for every user when the file is absent or no cache.
void LookUpLogonTimes(CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds, std::span<uint64_t> times);

}  // namespace xodk::online::ticket_cache
