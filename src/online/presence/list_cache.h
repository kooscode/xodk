// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the presence service's client keeps on the console's hard disk between runs, in the files the service's own
// clients write (the container of online/ticket_cache/ticket_cache.h), so that titles share them:
//
//     the friends list     LocalCache03.bin: for each of eight users the list as it was when a title last stopped
//                          keeping it, with its version. A sign-in names the version to the service, which sends the
//                          list only when it has changed
//     the mute list        LocalCache04.bin: the same for the users a user has muted
//     the accepted invite  LocalCache08.bin: the one invite to another title a user accepted last. The title it is for
//                          reads it when it starts, within 15 minutes, which removes it
//
// A list whose entries do not all stand for confirmed list entries (one made from presence alone, or one the user has
// removed and the service has not yet confirmed) is stored under version 0, so that the next sign-in fetches the list
// whole. The records are codecs over byte buffers; the files are read and written whole through their storage, in a
// buffer from the heap for the length of one call. Everything here reads or writes the disk and is called outside any
// lock the network's thread waits for.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include "online/keys/keys.h"
#include "online/presence/friends.h"
#include "online/presence/presence.h"
#include "online/ticket_cache/ticket_cache.h"

namespace xodk::online::presence {

// --- A friend as other titles read it

// A friend's record as the service's own client library hands it to a title: what the lists on the disk and the
// accepted invite hold of a friend.
inline constexpr size_t FRIEND_RECORD_BYTES = 86;

// The record of an entry: its id, gamertag, state, invite time, session, title and state data.
void WriteFriendRecord(const FriendEntry &entry, std::span<std::byte, FRIEND_RECORD_BYTES> record);
[[nodiscard]] FriendEntry ReadFriendRecord(std::span<const std::byte, FRIEND_RECORD_BYTES> record);

// --- The lists

// A user's friends list as a sign-in takes it from the disk: who the friends are, which requests stand, and the list
// version that last set each entry. What each friend was doing when the list was stored, the invitations that stood
// and the session of the last one are left out: the service says them anew after every sign-in.
struct CachedFriends {
    uint32_t version = 0;  // 0: no list is stored for the user, or the stored one cannot be relied on
    size_t count = 0;
    std::array<Friend, MAXIMUM_FRIENDS> friends{};
};

struct CachedMutedUsers {
    uint32_t version = 0;
    size_t count = 0;
    std::array<uint64_t, MAXIMUM_MUTED_USERS> users{};
};

// A user's friends record: the user, the list's version (0 when an entry is hidden or has no id or gamertag), and
// every entry in the list's order.
void BuildFriendsRecord(uint64_t userId, uint32_t version, std::span<const FriendEntry> entries,
                        std::span<std::byte, ticket_cache::FRIENDS_RECORD_BYTES> record);

// False for a record whose count is beyond the list's size; the list then reads as not stored. Hidden entries are
// left out.
[[nodiscard]] bool ParseFriendsRecord(std::span<const std::byte, ticket_cache::FRIENDS_RECORD_BYTES> record, CachedFriends *list);

void BuildMutedUsersRecord(uint64_t userId, uint32_t version, std::span<const uint64_t> users,
                           std::span<std::byte, ticket_cache::MUTED_USERS_RECORD_BYTES> record);
[[nodiscard]] bool ParseMutedUsersRecord(std::span<const std::byte, ticket_cache::MUTED_USERS_RECORD_BYTES> record, CachedMutedUsers *list);

// The lists the disk holds for each of these users (0: no user), each file read once. A user without an entry, a
// file that is absent or no cache, and a heap without room for a file all give version 0 and no entries.
void LoadCachedLists(ticket_cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, std::span<const uint64_t> userIds,
                     std::span<CachedFriends> friends, std::span<CachedMutedUsers> mutedUsers);

// Writes a user's list, making the file when there is none or it is no cache. The files hold eight users: a further
// one takes the place of the user written longest ago. False when the storage or the heap fails.
[[nodiscard]] bool StoreCachedFriends(ticket_cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, uint64_t userId, uint32_t version,
                                      std::span<const FriendEntry> entries);
[[nodiscard]] bool StoreCachedMutedUsers(ticket_cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, uint64_t userId,
                                         uint32_t version, std::span<const uint64_t> users);

// --- The accepted invite

// How long an accepted invite counts, in 100 ns: 15 minutes.
inline constexpr uint64_t ACCEPTED_INVITE_LIFETIME = 9'000'000'000;

struct AcceptedInvite {
    uint64_t acceptedBy = 0;   // the user who accepted
    FriendEntry inviter;       // as the user's title saw the friend at that moment: titleId is the title the invite is for
    uint64_t acceptTime = 0;   // a FILETIME
    std::array<uint64_t, logon::PORT_COUNT> userIds{};    // who was signed in on each port then; 0: nobody
    std::array<uint32_t, logon::PORT_COUNT> userFlags{};  // each one's guest number
};

void BuildAcceptedInviteRecord(const AcceptedInvite &invite, std::span<std::byte, ticket_cache::ACCEPTED_INVITE_INDEX_BYTES> record);
[[nodiscard]] AcceptedInvite ParseAcceptedInviteRecord(std::span<const std::byte, ticket_cache::ACCEPTED_INVITE_INDEX_BYTES> record);

// Writes the invite in place of the one the file holds, whatever title that one is for. False when the storage fails.
[[nodiscard]] bool StoreAcceptedInvite(ticket_cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, const AcceptedInvite &invite);

// The invite stored for the title, when it was accepted less than ACCEPTED_INVITE_LIFETIME before now (a FILETIME);
// an accept time after now counts as too old. The invite is removed from the file whether it is handed out or too
// old. False for none.
[[nodiscard]] bool TakeAcceptedInvite(ticket_cache::CacheStorage &storage, const keys::ConsoleKey &hardDiskKey, uint32_t titleId, uint64_t now,
                                      AcceptedInvite *invite);

}  // namespace xodk::online::presence
