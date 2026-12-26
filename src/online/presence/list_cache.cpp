// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The presence client's records on the hard disk (online/presence/list_cache.h), integers little-endian.
//
// A friends record (0x2D80 bytes) and a mute record (0xFD0 bytes) start alike, and their first 12 bytes are also the
// entry's index data:
//     0x00  the user's id (8)             0x08  the list's version (4)
//     0x0C  the number of entries (2)     0x0E  34 bytes of 0
//     0x30  the entries: 100 of 116 bytes for friends, 250 of 16 bytes (an id and 8 bytes of 0) for muted users
// A friends entry is the friend's record (86 bytes), 18 bytes of 0, the session of the last invite received from the
// friend (8, at 0x68) and the list version that last set the entry, or the mark of a hidden entry (4, at 0x70).
//
// A friend's record:
//     0x00  id (8)            0x08  user flags, 0 (4)   0x0C  gamertag (16; no NUL when it has 16 characters)
//     0x1C  state (4)         0x20  invite time (8)     0x28  session (8)
//     0x30  title (4)         0x34  bytes of state data (1), then the data (32), then a byte of 0
//
// The accepted invite (288 bytes, all of it index data, the first 8 its key):
//     0x00  the title the invite is for (4), 0 (4)      0x08  the user who accepted (8)
//     0x10  the inviting friend's record (86), 0 (2)    0x68  the accept time (8)
//     0x70  four users of 12 bytes: id (8), flags (4)   0xA0  128 bytes of 0

#include "online/presence/list_cache.h"

#include <algorithm>
#include <memory>
#include <new>
#include "online/byte_fields.h"

namespace xodk::online::presence {

namespace cache = ticket_cache;

namespace {

// --- Layouts

constexpr size_t FRIEND_GAMERTAG_OFFSET = 0x0C;
constexpr size_t FRIEND_GAMERTAG_BYTES = 16;
constexpr size_t FRIEND_STATE_OFFSET = 0x1C;
constexpr size_t FRIEND_INVITE_TIME_OFFSET = 0x20;
constexpr size_t FRIEND_SESSION_OFFSET = 0x28;
constexpr size_t FRIEND_TITLE_OFFSET = 0x30;
constexpr size_t FRIEND_STATE_DATA_BYTES_OFFSET = 0x34;
constexpr size_t FRIEND_STATE_DATA_OFFSET = 0x35;

constexpr size_t LIST_VERSION_OFFSET = 0x08;
constexpr size_t LIST_COUNT_OFFSET = 0x0C;
constexpr size_t LIST_ENTRIES_OFFSET = 0x30;
constexpr size_t FRIENDS_ENTRY_BYTES = 116;
constexpr size_t FRIENDS_ENTRY_INVITE_SESSION_OFFSET = 0x68;
constexpr size_t FRIENDS_ENTRY_VERSION_OFFSET = 0x70;
constexpr size_t MUTED_USERS_ENTRY_BYTES = 16;

constexpr size_t INVITE_ACCEPTED_BY_OFFSET = 0x08;
constexpr size_t INVITE_FRIEND_OFFSET = 0x10;
constexpr size_t INVITE_ACCEPT_TIME_OFFSET = 0x68;
constexpr size_t INVITE_USERS_OFFSET = 0x70;
constexpr size_t INVITE_USER_BYTES = 12;

static_assert(FRIEND_STATE_DATA_OFFSET + gateway::MAXIMUM_TITLE_DATA_BYTES + 1 == FRIEND_RECORD_BYTES);
static_assert(LIST_ENTRIES_OFFSET + MAXIMUM_FRIENDS * FRIENDS_ENTRY_BYTES == cache::FRIENDS_RECORD_BYTES);
static_assert(LIST_ENTRIES_OFFSET + MAXIMUM_MUTED_USERS * MUTED_USERS_ENTRY_BYTES == cache::MUTED_USERS_RECORD_BYTES);
static_assert(INVITE_USERS_OFFSET + logon::PORT_COUNT * INVITE_USER_BYTES + 128 == cache::ACCEPTED_INVITE_INDEX_BYTES);
static_assert(MAXIMUM_GAMERTAG_BYTES == FRIEND_GAMERTAG_BYTES);

bool IsMark(uint32_t version)
{
    return version == VERSION_HIDDEN || version == VERSION_RESERVED;
}

// True for a list every entry of which stands for an entry of the service's list: none hidden, none without an id or
// a gamertag, none with both requests.
bool IsListWhole(std::span<const FriendEntry> entries)
{
    for (const FriendEntry &entry : entries) {
        bool bothRequests = (entry.state & FRIEND_SENT_REQUEST) != 0 && (entry.state & FRIEND_RECEIVED_REQUEST) != 0;
        if (entry.userId == 0 || IsMark(entry.version) || entry.gamertag[0] == '\0' || bothRequests)
            return false;
    }
    return entries.size() <= MAXIMUM_FRIENDS;
}

// --- Files

// A kind's file in memory, from the heap.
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
LoadedFile LoadFile(cache::CacheStorage &storage, cache::CacheKind kind, const keys::ConsoleKey &hardDiskKey, bool makeNew)
{
    LoadedFile file;
    file.size = cache::GetCacheShape(kind).fileBytes;
    file.bytes.reset(new (std::nothrow) std::byte[file.size]);
    if (file.bytes == nullptr)
        return file;
    if (storage.ReadCacheFile(kind, file.Get()) && cache::CheckCacheFile(kind, hardDiskKey, file.Get()) == cache::Result::SUCCESS)
        return file;
    if (!makeNew || cache::FormatCacheFile(kind, hardDiskKey, file.Get()) != cache::Result::SUCCESS)
        file.bytes.reset();
    return file;
}

// Writes a list's record under its first bytes as the index data.
bool StoreListRecord(cache::CacheStorage &storage, cache::CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> record)
{
    LoadedFile file = LoadFile(storage, kind, hardDiskKey, true);
    if (file.bytes == nullptr)
        return false;
    if (cache::StoreCacheEntry(kind, hardDiskKey, file.Get(), record.first(cache::LIST_INDEX_BYTES), record) != cache::Result::SUCCESS)
        return false;
    return storage.WriteCacheFile(kind, file.Get());
}

// A user's record of a list's file; false when the file has none that is whole.
bool FindListRecord(cache::CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> file, uint64_t userId,
                    std::span<std::byte> record)
{
    std::array<std::byte, cache::LIST_KEY_BYTES> entryKey;
    WriteLittleEndian<uint64_t>(entryKey, 0, userId);
    std::array<std::byte, cache::LIST_INDEX_BYTES> indexData;
    return cache::FindCacheEntry(kind, hardDiskKey, file, entryKey, indexData, record) == cache::Result::SUCCESS;
}

}  // namespace

// --- A friend as other titles read it

void WriteFriendRecord(const FriendEntry &entry, std::span<std::byte, FRIEND_RECORD_BYTES> record)
{
    std::fill(record.begin(), record.end(), std::byte{0});
    WriteLittleEndian<uint64_t>(record, 0, entry.userId);
    std::memcpy(record.data() + FRIEND_GAMERTAG_OFFSET, entry.gamertag.data(), FRIEND_GAMERTAG_BYTES);
    WriteLittleEndian<uint32_t>(record, FRIEND_STATE_OFFSET, entry.state);
    WriteLittleEndian<uint64_t>(record, FRIEND_INVITE_TIME_OFFSET, entry.inviteTime);
    WriteField(record, FRIEND_SESSION_OFFSET, entry.sessionId);
    WriteLittleEndian<uint32_t>(record, FRIEND_TITLE_OFFSET, entry.titleId);
    record[FRIEND_STATE_DATA_BYTES_OFFSET] = static_cast<std::byte>(entry.stateDataBytes);
    WriteField(record, FRIEND_STATE_DATA_OFFSET, entry.stateData);
}

FriendEntry ReadFriendRecord(std::span<const std::byte, FRIEND_RECORD_BYTES> record)
{
    FriendEntry entry;
    entry.userId = ReadLittleEndian<uint64_t>(record, 0);
    std::memcpy(entry.gamertag.data(), record.data() + FRIEND_GAMERTAG_OFFSET, FRIEND_GAMERTAG_BYTES);
    entry.state = ReadLittleEndian<uint32_t>(record, FRIEND_STATE_OFFSET);
    entry.inviteTime = ReadLittleEndian<uint64_t>(record, FRIEND_INVITE_TIME_OFFSET);
    ReadField(record, FRIEND_SESSION_OFFSET, &entry.sessionId);
    entry.titleId = ReadLittleEndian<uint32_t>(record, FRIEND_TITLE_OFFSET);
    entry.stateDataBytes = std::min<uint8_t>(std::to_integer<uint8_t>(record[FRIEND_STATE_DATA_BYTES_OFFSET]), gateway::MAXIMUM_TITLE_DATA_BYTES);
    ReadField(record, FRIEND_STATE_DATA_OFFSET, &entry.stateData);
    return entry;
}

// --- The lists

void BuildFriendsRecord(uint64_t userId, uint32_t version, std::span<const FriendEntry> entries,
                        std::span<std::byte, cache::FRIENDS_RECORD_BYTES> record)
{
    std::fill(record.begin(), record.end(), std::byte{0});
    size_t count = std::min(entries.size(), MAXIMUM_FRIENDS);
    WriteLittleEndian<uint64_t>(record, 0, userId);
    WriteLittleEndian<uint32_t>(record, LIST_VERSION_OFFSET, IsListWhole(entries) ? version : 0);
    WriteLittleEndian<uint16_t>(record, LIST_COUNT_OFFSET, static_cast<uint16_t>(count));
    for (size_t index = 0; index < count; index++) {
        std::span<std::byte> stored = record.subspan(LIST_ENTRIES_OFFSET + index * FRIENDS_ENTRY_BYTES, FRIENDS_ENTRY_BYTES);
        WriteFriendRecord(entries[index], stored.first<FRIEND_RECORD_BYTES>());
        WriteField(stored, FRIENDS_ENTRY_INVITE_SESSION_OFFSET, entries[index].inviteSession);
        WriteLittleEndian<uint32_t>(stored, FRIENDS_ENTRY_VERSION_OFFSET, entries[index].version);
    }
}

bool ParseFriendsRecord(std::span<const std::byte, cache::FRIENDS_RECORD_BYTES> record, CachedFriends *list)
{
    *list = CachedFriends{};
    size_t count = ReadLittleEndian<uint16_t>(record, LIST_COUNT_OFFSET);
    if (count > MAXIMUM_FRIENDS)
        return false;
    list->version = ReadLittleEndian<uint32_t>(record, LIST_VERSION_OFFSET);
    for (size_t index = 0; index < count; index++) {
        std::span<const std::byte> stored = record.subspan(LIST_ENTRIES_OFFSET + index * FRIENDS_ENTRY_BYTES, FRIENDS_ENTRY_BYTES);
        uint32_t entryVersion = ReadLittleEndian<uint32_t>(stored, FRIENDS_ENTRY_VERSION_OFFSET);
        if (IsMark(entryVersion))
            continue;
        FriendEntry entry = ReadFriendRecord(stored.first<FRIEND_RECORD_BYTES>());
        Friend &target = list->friends[list->count];
        target.userId = entry.userId;
        target.gamertag = entry.gamertag;
        target.version = entryVersion;
        target.status = FriendStatus::FRIEND;
        if ((entry.state & FRIEND_SENT_REQUEST) != 0)
            target.status = FriendStatus::REQUEST_SENT;
        else if ((entry.state & FRIEND_RECEIVED_REQUEST) != 0)
            target.status = FriendStatus::REQUEST_RECEIVED;
        list->count++;
    }
    return true;
}

void BuildMutedUsersRecord(uint64_t userId, uint32_t version, std::span<const uint64_t> users,
                           std::span<std::byte, cache::MUTED_USERS_RECORD_BYTES> record)
{
    std::fill(record.begin(), record.end(), std::byte{0});
    size_t count = std::min(users.size(), MAXIMUM_MUTED_USERS);
    WriteLittleEndian<uint64_t>(record, 0, userId);
    WriteLittleEndian<uint32_t>(record, LIST_VERSION_OFFSET, version);
    WriteLittleEndian<uint16_t>(record, LIST_COUNT_OFFSET, static_cast<uint16_t>(count));
    for (size_t index = 0; index < count; index++)
        WriteLittleEndian<uint64_t>(record, LIST_ENTRIES_OFFSET + index * MUTED_USERS_ENTRY_BYTES, users[index]);
}

bool ParseMutedUsersRecord(std::span<const std::byte, cache::MUTED_USERS_RECORD_BYTES> record, CachedMutedUsers *list)
{
    *list = CachedMutedUsers{};
    size_t count = ReadLittleEndian<uint16_t>(record, LIST_COUNT_OFFSET);
    if (count > MAXIMUM_MUTED_USERS)
        return false;
    list->version = ReadLittleEndian<uint32_t>(record, LIST_VERSION_OFFSET);
    list->count = count;
    for (size_t index = 0; index < count; index++)
        list->users[index] = ReadLittleEndian<uint64_t>(record, LIST_ENTRIES_OFFSET + index * MUTED_USERS_ENTRY_BYTES);
    return true;
}

void LoadCachedLists(cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds,
                     std::span<CachedFriends> friends, std::span<CachedMutedUsers> mutedUsers)
{
    for (CachedFriends &list : friends)
        list = CachedFriends{};
    for (CachedMutedUsers &list : mutedUsers)
        list = CachedMutedUsers{};
    size_t count = std::min({userIds.size(), friends.size(), mutedUsers.size()});
    std::unique_ptr<std::byte[]> record(new (std::nothrow) std::byte[cache::FRIENDS_RECORD_BYTES]);
    if (record == nullptr)
        return;
    LoadedFile file = LoadFile(storage, cache::CacheKind::FRIENDS_LIST, hardDiskKey, false);
    std::span<std::byte, cache::FRIENDS_RECORD_BYTES> friendsRecord(record.get(), cache::FRIENDS_RECORD_BYTES);
    for (size_t index = 0; index < count && file.bytes != nullptr; index++) {
        bool found = userIds[index] != 0 && FindListRecord(cache::CacheKind::FRIENDS_LIST, hardDiskKey, file.Get(), userIds[index], friendsRecord);
        if (found && !ParseFriendsRecord(friendsRecord, &friends[index]))
            friends[index] = CachedFriends{};
    }
    file = LoadFile(storage, cache::CacheKind::MUTED_USERS, hardDiskKey, false);
    std::span<std::byte, cache::MUTED_USERS_RECORD_BYTES> mutedRecord(record.get(), cache::MUTED_USERS_RECORD_BYTES);
    for (size_t index = 0; index < count && file.bytes != nullptr; index++) {
        bool found = userIds[index] != 0 && FindListRecord(cache::CacheKind::MUTED_USERS, hardDiskKey, file.Get(), userIds[index], mutedRecord);
        if (found && !ParseMutedUsersRecord(mutedRecord, &mutedUsers[index]))
            mutedUsers[index] = CachedMutedUsers{};
    }
}

bool StoreCachedFriends(cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, uint64_t userId, uint32_t version,
                        std::span<const FriendEntry> entries)
{
    std::unique_ptr<std::byte[]> record(new (std::nothrow) std::byte[cache::FRIENDS_RECORD_BYTES]);
    if (record == nullptr)
        return false;
    std::span<std::byte, cache::FRIENDS_RECORD_BYTES> bytes(record.get(), cache::FRIENDS_RECORD_BYTES);
    BuildFriendsRecord(userId, version, entries, bytes);
    return StoreListRecord(storage, cache::CacheKind::FRIENDS_LIST, hardDiskKey, bytes);
}

bool StoreCachedMutedUsers(cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, uint64_t userId, uint32_t version,
                           std::span<const uint64_t> users)
{
    std::unique_ptr<std::byte[]> record(new (std::nothrow) std::byte[cache::MUTED_USERS_RECORD_BYTES]);
    if (record == nullptr)
        return false;
    std::span<std::byte, cache::MUTED_USERS_RECORD_BYTES> bytes(record.get(), cache::MUTED_USERS_RECORD_BYTES);
    BuildMutedUsersRecord(userId, version, users, bytes);
    return StoreListRecord(storage, cache::CacheKind::MUTED_USERS, hardDiskKey, bytes);
}

// --- The accepted invite

void BuildAcceptedInviteRecord(const AcceptedInvite &invite, std::span<std::byte, cache::ACCEPTED_INVITE_INDEX_BYTES> record)
{
    std::fill(record.begin(), record.end(), std::byte{0});
    WriteLittleEndian<uint32_t>(record, 0, invite.inviter.titleId);
    WriteLittleEndian<uint64_t>(record, INVITE_ACCEPTED_BY_OFFSET, invite.acceptedBy);
    WriteFriendRecord(invite.inviter, record.subspan<INVITE_FRIEND_OFFSET, FRIEND_RECORD_BYTES>());
    WriteLittleEndian<uint64_t>(record, INVITE_ACCEPT_TIME_OFFSET, invite.acceptTime);
    for (size_t port = 0; port < invite.userIds.size(); port++) {
        WriteLittleEndian<uint64_t>(record, INVITE_USERS_OFFSET + port * INVITE_USER_BYTES, invite.userIds[port]);
        WriteLittleEndian<uint32_t>(record, INVITE_USERS_OFFSET + port * INVITE_USER_BYTES + sizeof(uint64_t), invite.userFlags[port]);
    }
}

AcceptedInvite ParseAcceptedInviteRecord(std::span<const std::byte, cache::ACCEPTED_INVITE_INDEX_BYTES> record)
{
    AcceptedInvite invite;
    invite.acceptedBy = ReadLittleEndian<uint64_t>(record, INVITE_ACCEPTED_BY_OFFSET);
    invite.inviter = ReadFriendRecord(record.subspan<INVITE_FRIEND_OFFSET, FRIEND_RECORD_BYTES>());
    invite.acceptTime = ReadLittleEndian<uint64_t>(record, INVITE_ACCEPT_TIME_OFFSET);
    for (size_t port = 0; port < invite.userIds.size(); port++) {
        invite.userIds[port] = ReadLittleEndian<uint64_t>(record, INVITE_USERS_OFFSET + port * INVITE_USER_BYTES);
        invite.userFlags[port] = ReadLittleEndian<uint32_t>(record, INVITE_USERS_OFFSET + port * INVITE_USER_BYTES + sizeof(uint64_t));
    }
    return invite;
}

bool StoreAcceptedInvite(cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, const AcceptedInvite &invite)
{
    std::array<std::byte, cache::CACHE_SECTOR_BYTES> file;
    // The file has one entry, which any accepted invite replaces: it is made anew.
    if (cache::FormatCacheFile(cache::CacheKind::ACCEPTED_INVITE, hardDiskKey, file) != cache::Result::SUCCESS)
        return false;
    std::array<std::byte, cache::ACCEPTED_INVITE_INDEX_BYTES> record;
    BuildAcceptedInviteRecord(invite, record);
    if (cache::StoreCacheEntry(cache::CacheKind::ACCEPTED_INVITE, hardDiskKey, file, record, {}) != cache::Result::SUCCESS)
        return false;
    return storage.WriteCacheFile(cache::CacheKind::ACCEPTED_INVITE, file);
}

bool TakeAcceptedInvite(cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, uint32_t titleId, uint64_t now, AcceptedInvite *invite)
{
    std::array<std::byte, cache::CACHE_SECTOR_BYTES> file;
    if (!storage.ReadCacheFile(cache::CacheKind::ACCEPTED_INVITE, file) ||
        cache::CheckCacheFile(cache::CacheKind::ACCEPTED_INVITE, hardDiskKey, file) != cache::Result::SUCCESS)
        return false;
    std::array<std::byte, cache::ACCEPTED_INVITE_KEY_BYTES> entryKey{};
    WriteLittleEndian<uint32_t>(entryKey, 0, titleId);
    std::array<std::byte, cache::ACCEPTED_INVITE_INDEX_BYTES> record;
    if (cache::FindCacheEntry(cache::CacheKind::ACCEPTED_INVITE, hardDiskKey, file, entryKey, record, {}) != cache::Result::SUCCESS)
        return false;
    AcceptedInvite stored = ParseAcceptedInviteRecord(record);
    // Unsigned: an accept time after now gives an age no invite has.
    bool isFresh = stored.inviter.titleId == titleId && now - stored.acceptTime < ACCEPTED_INVITE_LIFETIME;
    // The invite is handed out once: a failed write leaves it for the next call.
    if (cache::DeleteCacheEntry(cache::CacheKind::ACCEPTED_INVITE, hardDiskKey, file, entryKey) == cache::Result::SUCCESS)
        static_cast<void>(storage.WriteCacheFile(cache::CacheKind::ACCEPTED_INVITE, file));
    if (isFresh)
        *invite = stored;
    return isFresh;
}

}  // namespace xodk::online::presence
