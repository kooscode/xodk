// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of the presence service's client (online/presence/presence.h): the 32-byte header every message
// starts with, the alive request's record of one user, and the reply's records with their friends and mute lists.
// Every integer is little-endian and no field is padded. A reply comes from the network: each length is checked
// before anything is read at it.

#include "online/presence/presence.h"

#include <algorithm>
#include <cstring>
#include "online/byte_fields.h"

namespace xodk::online::presence {

namespace {

// The header.
constexpr size_t HEADER_TYPE_OFFSET = 0x00;
constexpr size_t HEADER_BODY_BYTES_OFFSET = 0x04;
constexpr size_t HEADER_REQUEST_NUMBER_OFFSET = 0x08;
constexpr size_t HEADER_IDENTIFICATION_OFFSET = 0x0C;

// The alive request's record, from the start of its message.
constexpr size_t ALIVE_USER_ID_OFFSET = 0x20;
constexpr size_t ALIVE_GAMERTAG_BYTES_OFFSET = 0x28;
constexpr size_t ALIVE_CONSOLE_ADDRESS_OFFSET = 0x2A;
constexpr size_t ALIVE_SESSION_ID_OFFSET = 0x4E;
constexpr size_t ALIVE_SESSION_KEY_OFFSET = 0x56;
constexpr size_t ALIVE_FRIENDS_VERSION_OFFSET = 0x66;
constexpr size_t ALIVE_MUTE_VERSION_OFFSET = 0x6A;
constexpr size_t ALIVE_TITLE_ID_OFFSET = 0x76;

// The reply's record, from the start of its message.
constexpr size_t REPLY_CODE_OFFSET = 0x20;
constexpr size_t REPLY_FRIENDS_VERSION_OFFSET = 0x24;
constexpr size_t REPLY_FRIEND_COUNT_OFFSET = 0x28;
constexpr size_t REPLY_MUTE_VERSION_OFFSET = 0x2A;
constexpr size_t REPLY_MUTED_USER_COUNT_OFFSET = 0x2E;
constexpr size_t REPLY_ENTRIES_OFFSET = 0x30;
constexpr size_t REPLY_MINIMUM_BODY_BYTES = REPLY_ENTRIES_OFFSET - MESSAGE_HEADER_BYTES;

// A friends entry: the user's id, the gamertag's length, the status, then the gamertag without a NUL.
constexpr size_t FRIEND_GAMERTAG_BYTES_OFFSET = 8;
constexpr size_t FRIEND_STATUS_OFFSET = 10;
constexpr size_t FRIEND_GAMERTAG_OFFSET = 11;
constexpr size_t MUTED_USER_BYTES = 8;

// The console address.
constexpr size_t ADDRESS_LOCAL_OFFSET = 0;
constexpr size_t ADDRESS_PUBLIC_OFFSET = 4;
constexpr size_t ADDRESS_PUBLIC_PORT_OFFSET = 8;
constexpr size_t ADDRESS_ETHERNET_OFFSET = 10;
constexpr size_t ADDRESS_IDENTIFICATION_OFFSET = 16;

// The bits of a notification's first word.
constexpr uint32_t NOTIFICATION_WORD_COUNT_MASK = 0x3;
constexpr uint32_t NOTIFICATION_INDEX_SHIFT = 2;
constexpr uint32_t NOTIFICATION_INDEX_MASK = 0x1F;
constexpr uint32_t NOTIFICATION_FLAG = 0x80;
constexpr uint32_t NOTIFICATION_VERSION_SHIFT = 8;

// The friends-list versions that stand for no list: a reply that names one of them has no entries.
constexpr uint32_t FIRST_RESERVED_VERSION = 0xFFFFFFFE;

// Checks count friends entries at the start of entries: first each one's lengths and status, then that the list
// makes sense (every entry with a user's id and a gamertag, and none under a version that stands for no list). *size
// is what they take.
ReplyStep MeasureFriendEntries(std::span<const std::byte> entries, size_t count, uint32_t version, size_t *size)
{
    size_t position = 0;
    bool sensible = count == 0 || version < FIRST_RESERVED_VERSION;
    for (size_t index = 0; index < count; index++) {
        if (entries.size() - position < FRIEND_GAMERTAG_OFFSET)
            return ReplyStep::OVERFLOWED;
        size_t gamertagBytes = ReadLittleEndian<uint16_t>(entries, position + FRIEND_GAMERTAG_BYTES_OFFSET);
        uint8_t status = std::to_integer<uint8_t>(entries[position + FRIEND_STATUS_OFFSET]);
        if (gamertagBytes > MAXIMUM_GAMERTAG_BYTES || entries.size() - position - FRIEND_GAMERTAG_OFFSET < gamertagBytes)
            return ReplyStep::OVERFLOWED;
        if (status > static_cast<uint8_t>(FriendStatus::REQUEST_RECEIVED))
            return ReplyStep::MALFORMED;
        bool named = gamertagBytes > 0 && entries[position + FRIEND_GAMERTAG_OFFSET] != std::byte{0};
        sensible = sensible && named && ReadLittleEndian<uint64_t>(entries, position) != 0;
        position += FRIEND_GAMERTAG_OFFSET + gamertagBytes;
    }
    if (!sensible)
        return ReplyStep::MALFORMED;
    *size = position;
    return ReplyStep::RECORD;
}

}  // namespace

// --- The header and the console address

void WriteMessageHeader(const MessageHeader &header, std::span<std::byte> output)
{
    WriteLittleEndian<uint32_t>(output, HEADER_TYPE_OFFSET, header.type);
    WriteLittleEndian<uint32_t>(output, HEADER_BODY_BYTES_OFFSET, header.bodyBytes);
    WriteLittleEndian<uint32_t>(output, HEADER_REQUEST_NUMBER_OFFSET, header.requestNumber);
    WriteField(output, HEADER_IDENTIFICATION_OFFSET, header.identification);
}

bool ReadMessageHeader(std::span<const std::byte> bytes, MessageHeader *header)
{
    if (bytes.size() < MESSAGE_HEADER_BYTES)
        return false;
    header->type = ReadLittleEndian<uint32_t>(bytes, HEADER_TYPE_OFFSET);
    header->bodyBytes = ReadLittleEndian<uint32_t>(bytes, HEADER_BODY_BYTES_OFFSET);
    header->requestNumber = ReadLittleEndian<uint32_t>(bytes, HEADER_REQUEST_NUMBER_OFFSET);
    ReadField(bytes, HEADER_IDENTIFICATION_OFFSET, &header->identification);
    return true;
}

ConsoleAddress MakeConsoleAddress(const logon::IPv4Address &localAddress, const gateway::ConsoleDescription &console,
                                  const std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> &ethernetAddress)
{
    ConsoleAddress address{};
    WriteField(address, ADDRESS_LOCAL_OFFSET, localAddress);
    WriteField(address, ADDRESS_PUBLIC_OFFSET, console.publicAddress);
    address[ADDRESS_PUBLIC_PORT_OFFSET] = static_cast<std::byte>(console.publicPort >> 8);
    address[ADDRESS_PUBLIC_PORT_OFFSET + 1] = static_cast<std::byte>(console.publicPort & 0xFF);
    WriteField(address, ADDRESS_ETHERNET_OFFSET, ethernetAddress);
    WriteField(address, ADDRESS_IDENTIFICATION_OFFSET, console.identification);
    return address;
}

// --- The alive request

bool BuildAliveMessage(uint32_t requestNumber, const std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> &identification,
                       const AliveUser &user, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    size_t gamertagBytes = user.gamertag.size() + 1;
    size_t messageBytes = ALIVE_FIXED_BYTES + gamertagBytes;
    if (user.gamertag.empty() || user.gamertag.size() > MAXIMUM_GAMERTAG_BYTES || output.size() < messageBytes)
        return false;
    std::span<std::byte> message = output.first(messageBytes);
    std::ranges::fill(message, std::byte{0});
    MessageHeader header;
    header.type = MESSAGE_ALIVE;
    header.bodyBytes = static_cast<uint32_t>(messageBytes - MESSAGE_HEADER_BYTES);
    header.requestNumber = requestNumber;
    header.identification = identification;
    WriteMessageHeader(header, message);
    WriteLittleEndian<uint64_t>(message, ALIVE_USER_ID_OFFSET, user.userId);
    WriteLittleEndian<uint16_t>(message, ALIVE_GAMERTAG_BYTES_OFFSET, static_cast<uint16_t>(gamertagBytes));
    WriteField(message, ALIVE_CONSOLE_ADDRESS_OFFSET, user.consoleAddress);
    WriteField(message, ALIVE_SESSION_ID_OFFSET, user.sessionId);
    WriteField(message, ALIVE_SESSION_KEY_OFFSET, user.sessionKey);
    WriteLittleEndian<uint32_t>(message, ALIVE_FRIENDS_VERSION_OFFSET, user.friendsVersion);
    WriteLittleEndian<uint32_t>(message, ALIVE_MUTE_VERSION_OFFSET, user.muteVersion);
    WriteLittleEndian<uint32_t>(message, ALIVE_TITLE_ID_OFFSET, user.titleId);
    std::memcpy(message.data() + ALIVE_FIXED_BYTES, user.gamertag.data(), user.gamertag.size());
    *size = messageBytes;
    return true;
}

// --- The alive reply

AliveReplyReader::AliveReplyReader(std::span<const std::byte> reply, std::span<const AliveRequestRecord> requests)
    : rest(reply), requests(requests), recordsLeft(requests.size())
{}

ReplyStep AliveReplyReader::ReadNext(AliveReplyRecord *record)
{
    if (recordsLeft == 0)
        return ReplyStep::END;
    MessageHeader header;
    if (!ReadMessageHeader(rest, &header) || header.bodyBytes < REPLY_MINIMUM_BODY_BYTES || header.bodyBytes > rest.size() - MESSAGE_HEADER_BYTES)
        return ReplyStep::OVERFLOWED;
    std::span<const std::byte> message = rest.first(MESSAGE_HEADER_BYTES + header.bodyBytes);
    auto asked = std::ranges::find(requests, header.requestNumber, &AliveRequestRecord::requestNumber);
    if (asked == requests.end())
        return ReplyStep::OVERFLOWED;

    *record = AliveReplyRecord{};
    record->requestIndex = static_cast<size_t>(asked - requests.begin());
    record->code = ReadLittleEndian<uint32_t>(message, REPLY_CODE_OFFSET);
    record->friendsVersion = ReadLittleEndian<uint32_t>(message, REPLY_FRIENDS_VERSION_OFFSET);
    record->muteVersion = ReadLittleEndian<uint32_t>(message, REPLY_MUTE_VERSION_OFFSET);
    // A list travels, and its count is read, only when its version is not the one the request named.
    record->hasFriends = record->friendsVersion != asked->friendsVersion;
    record->hasMutedUsers = record->muteVersion != asked->muteVersion;
    std::span<const std::byte> entries = message.subspan(REPLY_ENTRIES_OFFSET);
    if (record->hasFriends) {
        record->friendCount = ReadLittleEndian<uint16_t>(message, REPLY_FRIEND_COUNT_OFFSET);
        if (record->friendCount > MAXIMUM_FRIENDS)
            return ReplyStep::OVERFLOWED;
        size_t friendBytes = 0;
        ReplyStep measured = MeasureFriendEntries(entries, record->friendCount, record->friendsVersion, &friendBytes);
        if (measured != ReplyStep::RECORD)
            return measured;
        record->friendEntries = entries.first(friendBytes);
        entries = entries.subspan(friendBytes);
    }
    if (record->hasMutedUsers) {
        record->mutedUserCount = ReadLittleEndian<uint16_t>(message, REPLY_MUTED_USER_COUNT_OFFSET);
        // Only after a mute list must the record end where its entries end.
        if (record->mutedUserCount > MAXIMUM_MUTED_USERS || entries.size() != record->mutedUserCount * MUTED_USER_BYTES)
            return ReplyStep::OVERFLOWED;
        record->mutedUserEntries = entries;
    }
    rest = rest.subspan(message.size());
    recordsLeft--;
    return ReplyStep::RECORD;
}

void ReadFriendEntry(std::span<const std::byte> *entries, Friend *entry)
{
    size_t gamertagBytes = ReadLittleEndian<uint16_t>(*entries, FRIEND_GAMERTAG_BYTES_OFFSET);
    *entry = Friend{};
    entry->userId = ReadLittleEndian<uint64_t>(*entries, 0);
    entry->status = static_cast<FriendStatus>(std::to_integer<uint8_t>((*entries)[FRIEND_STATUS_OFFSET]));
    std::memcpy(entry->gamertag.data(), entries->data() + FRIEND_GAMERTAG_OFFSET, gamertagBytes);
    *entries = entries->subspan(FRIEND_GAMERTAG_OFFSET + gamertagBytes);
}

uint64_t ReadMutedUser(std::span<const std::byte> entries, size_t index)
{
    return ReadLittleEndian<uint64_t>(entries, index * MUTED_USER_BYTES);
}

// --- State and notifications

uint32_t MakeStateFlags(uint32_t titleFlags, uint32_t guestCount)
{
    uint32_t flags = titleFlags & ~STATE_GUESTS_MASK;
    if ((flags & STATE_ONLINE) == 0)
        flags |= STATE_ONLINE | STATE_ONLINE_CLEARED;
    return flags | ((guestCount << STATE_GUESTS_SHIFT) & STATE_GUESTS_MASK);
}

bool NotificationSet::Take(const gateway::Notification &notification)
{
    size_t index = notification.index;
    size_t wordCount = notification.wordCount;
    if (index + wordCount + 1 >= NOTIFICATION_STORE_WORDS + 1)
        return false;
    if (notification.version == 0 || notification.version <= words[index] >> NOTIFICATION_VERSION_SHIFT)
        return false;
    words[index] = static_cast<uint32_t>(wordCount) | static_cast<uint32_t>(index) << NOTIFICATION_INDEX_SHIFT |
                   (notification.flag ? NOTIFICATION_FLAG : 0) | notification.version << NOTIFICATION_VERSION_SHIFT;
    std::copy_n(notification.words.begin(), wordCount, words.begin() + index + 1);
    return true;
}

bool NotificationSet::Get(uint8_t index, uint8_t wordCount, gateway::Notification *notification) const
{
    *notification = gateway::Notification{};
    notification->index = index;
    if (index + size_t{wordCount} >= NOTIFICATION_STORE_WORDS || wordCount > gateway::MAXIMUM_NOTIFICATION_WORDS)
        return false;
    uint32_t first = words[index];
    if (first == 0 || ((first >> NOTIFICATION_INDEX_SHIFT) & NOTIFICATION_INDEX_MASK) != index ||
        (first & NOTIFICATION_WORD_COUNT_MASK) != wordCount)
        return false;
    notification->flag = (first & NOTIFICATION_FLAG) != 0;
    notification->version = first >> NOTIFICATION_VERSION_SHIFT;
    notification->wordCount = wordCount;
    std::copy_n(words.begin() + index + 1, wordCount, notification->words.begin());
    return true;
}

uint32_t NotificationSet::GetQueueFlags() const
{
    gateway::Notification queues;
    return Get(NOTIFICATION_QUEUES, 1, &queues) ? queues.words[0] : 0;
}

bool NotificationSet::HasInvite() const
{
    gateway::Notification invite;
    return Get(NOTIFICATION_INVITE, 0, &invite) && invite.flag;
}

uint32_t NotificationSet::GetInviteCount() const
{
    gateway::Notification invite;
    return Get(NOTIFICATION_INVITE, 0, &invite) ? invite.version : 0;
}

bool NotificationSet::TakeNewInvite()
{
    uint32_t count = GetInviteCount();
    if (count <= seenInviteCount)
        return false;
    seenInviteCount = count;
    return true;
}

}  // namespace xodk::online::presence
