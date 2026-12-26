// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages that keep a friends list current (online/presence/friends.h), and the list itself: the user's own
// changes, each the 32-byte header of every presence message and a few fields; the request for a queue's items and
// its reply, whose items are a 4-byte field that is not read, a 16-bit length and data whose layout and exact length
// follow from the queue the reply names; and what each item does to the list, whose entries can be hidden (made from
// presence alone, or removed by the user) and then sort last, out of a title's sight. Every integer is little-endian and no field is padded.
// A reply comes from the network: each length is checked before anything is read at it.

#include "online/presence/friends.h"

#include <algorithm>
#include <cstring>
#include "online/byte_fields.h"

namespace xodk::online::presence {

namespace {

// Offsets from the start of a message.
constexpr size_t SENDER_OFFSET = 0x20;
constexpr size_t TARGET_OFFSET = 0x28;
constexpr size_t EXTRA_OFFSET = 0x30;
constexpr size_t USER_MESSAGE_BYTES = 0x30;

// The dequeue request.
constexpr size_t DEQUEUE_QUEUE_OFFSET = 0x28;
constexpr size_t DEQUEUE_MAXIMUM_ITEMS_OFFSET = 0x2E;
constexpr size_t DEQUEUE_MAXIMUM_BYTES_OFFSET = 0x30;

// The dequeue reply.
constexpr size_t REPLY_CODE_OFFSET = 0x2A;
constexpr size_t REPLY_ITEM_COUNT_OFFSET = 0x34;
constexpr size_t REPLY_WORD_COUNT_OFFSET = 0x3A;
constexpr size_t REPLY_WORDS_OFFSET = 0x3E;
constexpr size_t WORD_BYTES = 4;

// An item: a field that is not read, the data's length, the data.
constexpr size_t ITEM_HEAD_BYTES = 6;
constexpr size_t ITEM_LENGTH_OFFSET = 4;

// The data of a list change before its gamertag, of a presence item before its two blocks, of an invite and of an
// invite's answer.
constexpr size_t CHANGE_FIXED_BYTES = 0x14;
constexpr size_t PRESENCE_FIXED_BYTES = 0x1C;
constexpr size_t INVITE_BYTES = 0x1C;
constexpr size_t ANSWER_BYTES = 0x1A;
constexpr size_t MAXIMUM_FIRST_BLOCK_BYTES = 24;
constexpr size_t MAXIMUM_SECOND_BLOCK_BYTES = 8;

// The header and the sender of a message of messageBytes, the rest zero.
void BeginMessage(uint32_t type, const MessageSender &sender, size_t messageBytes, std::span<std::byte> output)
{
    std::ranges::fill(output.first(messageBytes), std::byte{0});
    MessageHeader header;
    header.type = type;
    header.bodyBytes = static_cast<uint32_t>(messageBytes - MESSAGE_HEADER_BYTES);
    header.requestNumber = sender.requestNumber;
    header.identification = sender.identification;
    WriteMessageHeader(header, output);
    WriteLittleEndian<uint64_t>(output, SENDER_OFFSET, sender.userId);
}

char ToLowerCase(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

constexpr uint32_t LOW_STATE_BITS = ~FRIEND_KEPT_BITS;
constexpr size_t WORD_NOTIFICATION_BYTES = 4;

bool IsMark(uint32_t version)
{
    return version == VERSION_HIDDEN || version == VERSION_RESERVED;
}

// True when first comes before second in the order a title shows: each test in turn decides, the later ones only
// between entries the earlier ones leave equal.
bool ComesBefore(const FriendEntry &first, const FriendEntry &second, uint32_t ownTitleId)
{
    auto rank = [ownTitleId](const FriendEntry &entry) {
        // An entry with the bit of a user who appears offline counts as offline.
        bool online = (entry.state & STATE_ONLINE) != 0 && (entry.state & STATE_ONLINE_CLEARED) == 0;
        std::array<bool, 8> tests = {entry.version != VERSION_HIDDEN,
                                     (entry.state & FRIEND_RECEIVED_INVITE) != 0,
                                     (entry.state & FRIEND_INVITE_ACCEPTED) != 0,
                                     (entry.state & FRIEND_SENT_INVITE) != 0 && (entry.state & FRIEND_INVITE_REJECTED) == 0,
                                     (entry.state & FRIEND_RECEIVED_REQUEST) != 0,
                                     (entry.state & FRIEND_SENT_REQUEST) != 0,
                                     online,
                                     (entry.state & STATE_PLAYING) != 0 && entry.titleId == ownTitleId};
        return tests;
    };
    std::array<bool, 8> firstRank = rank(first);
    std::array<bool, 8> secondRank = rank(second);
    for (size_t test = 0; test < firstRank.size(); test++) {
        if (firstRank[test] != secondRank[test])
            return firstRank[test];
    }
    return std::ranges::lexicographical_compare(first.gamertag, second.gamertag, [](char left, char right) {
        return ToLowerCase(left) < ToLowerCase(right);
    });
}

bool IsZero(const SessionId &sessionId)
{
    return std::ranges::all_of(sessionId, [](std::byte value) {
        return value == std::byte{0};
    });
}

}  // namespace

// --- The user's changes

void BuildUserMessage(uint32_t type, const MessageSender &sender, uint64_t targetId, std::span<std::byte> output, size_t *size)
{
    // A friend request ends in a zero word.
    *size = type == MESSAGE_FRIEND_REQUEST ? USER_MESSAGE_BYTES + 2 : USER_MESSAGE_BYTES;
    BeginMessage(type, sender, *size, output);
    WriteLittleEndian<uint64_t>(output, TARGET_OFFSET, targetId);
}

void BuildNameRequestMessage(const MessageSender &sender, std::string_view gamertag, std::span<std::byte> output, size_t *size)
{
    constexpr size_t GAMERTAG_OFFSET = 0x36;
    constexpr size_t GAMERTAG_FIELD_BYTES = 16;
    *size = GAMERTAG_OFFSET + GAMERTAG_FIELD_BYTES;
    BeginMessage(MESSAGE_FRIEND_REQUEST_BY_NAME, sender, *size, output);
    std::memcpy(output.data() + GAMERTAG_OFFSET, gamertag.data(), std::min(gamertag.size(), MAXIMUM_NAMED_GAMERTAG_BYTES));
}

void BuildDeclineMessage(const MessageSender &sender, uint64_t requesterId, bool block, std::span<std::byte> output, size_t *size)
{
    *size = USER_MESSAGE_BYTES + 4;
    BeginMessage(MESSAGE_FRIEND_DECLINE, sender, *size, output);
    WriteLittleEndian<uint64_t>(output, TARGET_OFFSET, requesterId);
    WriteLittleEndian<uint32_t>(output, EXTRA_OFFSET, block ? 1 : 0);
}

void BuildInviteMessage(const MessageSender &sender, uint32_t titleId, const SessionId &sessionId, std::span<const uint64_t> friendIds,
                        std::span<std::byte> output, size_t *size)
{
    *size = 0x36 + 8 * friendIds.size();
    BeginMessage(MESSAGE_INVITE, sender, *size, output);
    WriteLittleEndian<uint32_t>(output, 0x28, titleId);
    WriteField(output, 0x2C, sessionId);
    WriteLittleEndian<uint16_t>(output, 0x34, static_cast<uint16_t>(friendIds.size()));
    for (size_t index = 0; index < friendIds.size(); index++)
        WriteLittleEndian<uint64_t>(output, 0x36 + 8 * index, friendIds[index]);
}

void BuildRevokeMessage(const MessageSender &sender, const SessionId &sessionId, std::span<const uint64_t> friendIds, std::span<std::byte> output,
                        size_t *size)
{
    *size = 0x32 + 8 * friendIds.size();
    BeginMessage(MESSAGE_INVITE_REVOKE, sender, *size, output);
    WriteField(output, 0x28, sessionId);
    WriteLittleEndian<uint16_t>(output, 0x30, static_cast<uint16_t>(friendIds.size()));
    for (size_t index = 0; index < friendIds.size(); index++)
        WriteLittleEndian<uint64_t>(output, 0x32 + 8 * index, friendIds[index]);
}

void BuildInviteAnswerMessage(const MessageSender &sender, uint64_t inviterId, const SessionId &sessionId, bool accept, std::span<std::byte> output,
                              size_t *size)
{
    *size = 0x3A;
    BeginMessage(MESSAGE_INVITE_ANSWER, sender, *size, output);
    WriteLittleEndian<uint64_t>(output, TARGET_OFFSET, inviterId);
    WriteField(output, 0x30, sessionId);
    WriteLittleEndian<uint16_t>(output, 0x38, accept ? 1 : 0);
}

// --- The queues

void BuildDequeueMessage(const MessageSender &sender, uint16_t queue, std::span<std::byte> output)
{
    BeginMessage(MESSAGE_DEQUEUE, sender, DEQUEUE_MESSAGE_BYTES, output);
    WriteLittleEndian<uint16_t>(output, DEQUEUE_QUEUE_OFFSET, queue);
    WriteLittleEndian<uint16_t>(output, DEQUEUE_MAXIMUM_ITEMS_OFFSET, DEQUEUE_MAXIMUM_ITEMS);
    WriteLittleEndian<uint32_t>(output, DEQUEUE_MAXIMUM_BYTES_OFFSET, static_cast<uint32_t>(DEQUEUE_REPLY_BYTES));
}

DequeueReplyReader::DequeueReplyReader(std::span<const std::byte> reply) : rest(reply) {}

DequeueStep DequeueReplyReader::ReadHead(DequeueHead *head)
{
    MessageHeader header;
    if (rest.size() < REPLY_WORDS_OFFSET || !ReadMessageHeader(rest, &header) || header.bodyBytes != rest.size() - MESSAGE_HEADER_BYTES)
        return DequeueStep::OVERFLOWED;
    if (static_cast<int32_t>(ReadLittleEndian<uint32_t>(rest, REPLY_CODE_OFFSET)) < 0)
        return DequeueStep::REFUSED;
    head->userId = ReadLittleEndian<uint64_t>(rest, SENDER_OFFSET);
    head->queue = ReadLittleEndian<uint16_t>(rest, DEQUEUE_QUEUE_OFFSET);
    head->itemCount = ReadLittleEndian<uint16_t>(rest, REPLY_ITEM_COUNT_OFFSET);
    size_t wordCount = ReadLittleEndian<uint32_t>(rest, REPLY_WORD_COUNT_OFFSET);
    if ((rest.size() - REPLY_WORDS_OFFSET) / WORD_BYTES < wordCount)
        return DequeueStep::OVERFLOWED;
    head->words = rest.subspan(REPLY_WORDS_OFFSET, wordCount * WORD_BYTES);
    rest = rest.subspan(REPLY_WORDS_OFFSET + wordCount * WORD_BYTES);
    queue = head->queue;
    itemsLeft = head->itemCount;
    return DequeueStep::ITEM;
}

DequeueStep DequeueReplyReader::ReadItem(QueueItem *item)
{
    // An invite longer than an invite is was handed out for its first bytes; the reply is refused after it.
    if (refused)
        return DequeueStep::OVERFLOWED;
    // The items end exactly where the reply ends.
    if (itemsLeft == 0)
        return rest.empty() ? DequeueStep::END : DequeueStep::OVERFLOWED;
    if (rest.size() < ITEM_HEAD_BYTES)
        return DequeueStep::OVERFLOWED;
    size_t dataBytes = ReadLittleEndian<uint16_t>(rest, ITEM_LENGTH_OFFSET);
    if (rest.size() - ITEM_HEAD_BYTES < dataBytes)
        return DequeueStep::OVERFLOWED;
    std::span<const std::byte> data = rest.subspan(ITEM_HEAD_BYTES, dataBytes);
    *item = QueueItem{};
    switch (queue) {
    case QUEUE_NUMBER_REQUESTS:
    case QUEUE_NUMBER_CHANGES: {
        if (data.size() < CHANGE_FIXED_BYTES)
            return DequeueStep::OVERFLOWED;
        size_t gamertagBytes = ReadLittleEndian<uint16_t>(data, 0x12);
        if (data.size() != CHANGE_FIXED_BYTES + gamertagBytes)
            return DequeueStep::OVERFLOWED;
        item->listVersion = ReadLittleEndian<uint32_t>(data, 0x00);
        item->userId = ReadLittleEndian<uint64_t>(data, 0x04);
        item->operation = ReadLittleEndian<uint16_t>(data, 0x0C);
        item->code = ReadLittleEndian<uint32_t>(data, 0x0E);
        item->gamertagBytes = static_cast<uint16_t>(gamertagBytes);
        std::memcpy(item->gamertag.data(), data.data() + CHANGE_FIXED_BYTES, std::min(gamertagBytes, MAXIMUM_GAMERTAG_BYTES));
        break;
    }
    case QUEUE_NUMBER_PRESENCE: {
        if (data.size() < PRESENCE_FIXED_BYTES)
            return DequeueStep::OVERFLOWED;
        size_t firstBytes = ReadLittleEndian<uint16_t>(data, 0x18);
        size_t secondBytes = ReadLittleEndian<uint16_t>(data, 0x1A);
        if (data.size() != PRESENCE_FIXED_BYTES + firstBytes + secondBytes)
            return DequeueStep::OVERFLOWED;
        item->userId = ReadLittleEndian<uint64_t>(data, 0x00);
        item->titleId = ReadLittleEndian<uint32_t>(data, 0x08);
        item->stateFlags = ReadLittleEndian<uint32_t>(data, 0x0C);
        ReadField(data, 0x10, &item->sessionId);
        item->stateDataTooLong = firstBytes > MAXIMUM_FIRST_BLOCK_BYTES || secondBytes > MAXIMUM_SECOND_BLOCK_BYTES;
        if (!item->stateDataTooLong) {
            // The friend's state data is the second block followed by the first.
            std::memcpy(item->stateData.data(), data.data() + PRESENCE_FIXED_BYTES + firstBytes, secondBytes);
            std::memcpy(item->stateData.data() + secondBytes, data.data() + PRESENCE_FIXED_BYTES, firstBytes);
            item->stateDataBytes = static_cast<uint8_t>(firstBytes + secondBytes);
        }
        break;
    }
    case QUEUE_NUMBER_INVITES:
        if (data.size() < INVITE_BYTES)
            return DequeueStep::OVERFLOWED;
        refused = data.size() > INVITE_BYTES;
        item->userId = ReadLittleEndian<uint64_t>(data, 0x00);
        ReadField(data, 0x08, &item->sessionId);
        item->titleId = ReadLittleEndian<uint32_t>(data, 0x10);
        item->inviteTime = ReadLittleEndian<uint64_t>(data, 0x14);
        break;
    case QUEUE_NUMBER_INVITE_ANSWERS:
        if (data.size() != ANSWER_BYTES)
            return DequeueStep::OVERFLOWED;
        item->userId = ReadLittleEndian<uint64_t>(data, 0x00);
        item->accepted = ReadLittleEndian<uint16_t>(data, 0x18) != 0;
        break;
    default:
        // A queue whose items have no layout here.
        return DequeueStep::OVERFLOWED;
    }
    rest = rest.subspan(ITEM_HEAD_BYTES + dataBytes);
    itemsLeft--;
    return DequeueStep::ITEM;
}

void TakeNotificationWords(std::span<const std::byte> words, NotificationSet *store)
{
    size_t position = 0;
    while (position + WORD_NOTIFICATION_BYTES <= words.size()) {
        uint32_t first = ReadLittleEndian<uint32_t>(words, position);
        position += WORD_NOTIFICATION_BYTES;
        gateway::Notification notification;
        notification.wordCount = static_cast<uint8_t>(first & 0x3);
        notification.index = static_cast<uint8_t>((first >> 2) & 0x1F);
        notification.flag = (first & 0x80) != 0;
        notification.version = first >> 8;
        // A notification that the run cuts short ends the walk.
        if (position + notification.wordCount * WORD_NOTIFICATION_BYTES > words.size())
            return;
        for (size_t word = 0; word < notification.wordCount; word++)
            notification.words[word] = ReadLittleEndian<uint32_t>(words, position + word * WORD_NOTIFICATION_BYTES);
        position += notification.wordCount * WORD_NOTIFICATION_BYTES;
        store->Take(notification);
    }
}

// --- The list

FriendEntry MakeFriendView(const FriendEntry &entry)
{
    FriendEntry view = entry;
    if ((view.state & STATE_ONLINE_CLEARED) != 0) {
        if ((view.state & (FRIEND_RECEIVED_INVITE | FRIEND_INVITE_ACCEPTED)) == 0)
            view.state &= ~LOW_STATE_BITS;
        else
            view.state &= ~STATE_ONLINE_CLEARED;
    }
    if ((view.state & STATE_ONLINE) == 0) {
        view.state &= ~(FRIEND_RECEIVED_INVITE | LOW_STATE_BITS);
        view.inviteTime = 0;
        view.sessionId = SessionId{};
        view.titleId = 0;
        view.stateData = {};
        view.stateDataBytes = 0;
    }
    return view;
}

void FriendList::Reset(std::span<const Friend> friends, uint32_t listVersion, uint32_t ownTitleId)
{
    count = std::min(friends.size(), entries.size());
    version = listVersion;
    titleId = ownTitleId;
    for (size_t index = 0; index < count; index++) {
        FriendEntry &entry = entries[index];
        entry = FriendEntry{};
        entry.userId = friends[index].userId;
        entry.gamertag = friends[index].gamertag;
        // An entry is as old as the list it came with, or as the hard disk's record says.
        entry.version = friends[index].version != 0 ? friends[index].version : listVersion;
        if (friends[index].status == FriendStatus::REQUEST_SENT)
            entry.state = FRIEND_SENT_REQUEST;
        else if (friends[index].status == FriendStatus::REQUEST_RECEIVED)
            entry.state = FRIEND_RECEIVED_REQUEST;
    }
    Sort();
}

FriendEntry *FriendList::Find(uint64_t userId)
{
    for (size_t index = 0; index < count; index++) {
        if (entries[index].userId == userId)
            return &entries[index];
    }
    return nullptr;
}

// A new entry for a user. A full list gives up its last entry for it when that one is hidden (the hidden ones sort
// last); otherwise there is no room.
FriendEntry *FriendList::Add(uint64_t userId)
{
    if (count == entries.size()) {
        if (entries[count - 1].version != VERSION_HIDDEN)
            return nullptr;
        count--;
    }
    entries[count] = FriendEntry{};
    entries[count].userId = userId;
    count++;
    return &entries[count - 1];
}

void FriendList::Hide(uint64_t userId)
{
    FriendEntry *entry = Find(userId);
    if (entry == nullptr)
        return;
    entry->version = VERSION_HIDDEN;
    entry->state &= ~FRIEND_INVITE_BITS;
    entry->inviteSession = SessionId{};
    Sort();
}

void FriendList::ClearState(uint32_t bits)
{
    for (size_t index = 0; index < count; index++)
        entries[index].state &= ~bits;
}

void FriendList::ClearState(uint64_t userId, uint32_t bits)
{
    FriendEntry *entry = Find(userId);
    if (entry != nullptr)
        entry->state &= ~bits;
}

// A change of the list. An add is made only for a user's id and a gamertag of 1 to 16 bytes; it sets the entry when
// the entry's version is not above the change's, or is a mark, and an older change counts as made all the same. A
// removal deletes the entry unless the entry is newer than the change. A change that was made under a version that
// is no mark makes the list's version one higher.
uint32_t FriendList::ApplyChange(const QueueItem &item)
{
    if (item.operation > static_cast<uint16_t>(ListOperation::REMOVE_OTHER))
        return CODE_INVALID_ARGUMENT;
    if (static_cast<int32_t>(item.code) < 0 || item.operation == static_cast<uint16_t>(ListOperation::NONE))
        return 0;
    bool removes = item.operation == static_cast<uint16_t>(ListOperation::REMOVE) ||
                   item.operation == static_cast<uint16_t>(ListOperation::REMOVE_OTHER);
    FriendEntry *entry = Find(item.userId);
    if (removes) {
        if (IsMark(item.listVersion)) {
            Hide(item.userId);
            return 0;
        }
        if (entry == nullptr || (!IsMark(entry->version) && entry->version > item.listVersion))
            return 0;
        std::copy(entry + 1, entries.data() + count, entry);
        count--;
        version++;
        return 0;
    }
    if (item.userId == 0 || item.gamertagBytes == 0 || item.gamertagBytes > MAXIMUM_GAMERTAG_BYTES)
        return CODE_INVALID_ARGUMENT;
    if (entry == nullptr) {
        entry = Add(item.userId);
        if (entry == nullptr)
            return CODE_FAILED;
        entry->version = VERSION_HIDDEN;
    }
    if (!IsMark(entry->version) && entry->version > item.listVersion)
        return 0;
    entry->version = item.listVersion;
    entry->gamertag = item.gamertag;
    entry->state &= ~(FRIEND_SENT_REQUEST | FRIEND_RECEIVED_REQUEST);
    if (item.operation == static_cast<uint16_t>(ListOperation::ADD_REQUEST_SENT))
        entry->state |= FRIEND_SENT_REQUEST;
    else if (item.operation == static_cast<uint16_t>(ListOperation::ADD_REQUEST_RECEIVED))
        entry->state |= FRIEND_RECEIVED_REQUEST;
    if (!IsMark(item.listVersion))
        version++;
    Sort();
    return 0;
}

// A friend's presence: the title, the state, the session and the state data; the entry's version stays. The item's
// state replaces the entry's low 26 bits and adds whatever it has set of the six above them.
// A user who is not in the list gets a hidden entry, when the list has room or a hidden last entry to give up. The
// invite bits follow the session: an invite the friend sent holds while the friend is in the invite's session, and
// every invite ends when the friend is in the user's own session.
void FriendList::ApplyPresence(const QueueItem &item, const SessionId &ownSession)
{
    if (item.stateDataTooLong || item.userId == 0)
        return;
    FriendEntry *entry = Find(item.userId);
    if (entry == nullptr) {
        entry = Add(item.userId);
        if (entry == nullptr)
            return;
        entry->version = VERSION_HIDDEN;
    }
    entry->titleId = item.titleId;
    entry->state = (entry->state & FRIEND_KEPT_BITS) | item.stateFlags;
    entry->sessionId = item.sessionId;
    entry->stateData = item.stateData;
    entry->stateDataBytes = item.stateDataBytes;
    if (item.sessionId != entry->inviteSession)
        entry->state &= ~FRIEND_RECEIVED_INVITE;
    else if (!IsZero(item.sessionId))
        entry->state |= FRIEND_RECEIVED_INVITE;
    if (!IsZero(item.sessionId) && item.sessionId == ownSession)
        entry->state &= ~FRIEND_INVITE_BITS;
    Sort();
}

uint32_t FriendList::Apply(uint16_t queue, const QueueItem &item, const SessionId &ownSession)
{
    switch (queue) {
    case QUEUE_NUMBER_REQUESTS:
    case QUEUE_NUMBER_CHANGES:
        return ApplyChange(item);
    case QUEUE_NUMBER_PRESENCE:
        ApplyPresence(item, ownSession);
        break;
    case QUEUE_NUMBER_INVITES: {
        // An invite counts only from a user who is in the list.
        FriendEntry *entry = Find(item.userId);
        if (entry == nullptr)
            break;
        entry->state |= FRIEND_RECEIVED_INVITE;
        entry->inviteTime = item.inviteTime;
        entry->inviteSession = item.sessionId;
        entry->sessionId = item.sessionId;
        entry->titleId = item.titleId;
        Sort();
        break;
    }
    case QUEUE_NUMBER_INVITE_ANSWERS: {
        FriendEntry *entry = Find(item.userId);
        if (entry != nullptr)
            entry->state |= item.accepted ? FRIEND_INVITE_ACCEPTED : FRIEND_INVITE_REJECTED;
        Sort();
        break;
    }
    default:
        break;
    }
    return 0;
}

void FriendList::Sort()
{
    uint32_t ownTitleId = titleId;
    std::sort(entries.begin(), entries.begin() + count, [ownTitleId](const FriendEntry &first, const FriendEntry &second) {
        return ComesBefore(first, second, ownTitleId);
    });
}

std::span<const FriendEntry> FriendList::GetEntries() const
{
    size_t shown = count;
    while (shown > 0 && entries[shown - 1].version == VERSION_HIDDEN)
        shown--;
    return std::span(entries).first(shown);
}

std::span<const FriendEntry> FriendList::GetAllEntries() const
{
    return std::span(entries).first(count);
}

uint32_t FriendList::GetVersion() const
{
    return version;
}

}  // namespace xodk::online::presence
