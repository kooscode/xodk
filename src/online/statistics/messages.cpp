// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of the statistics service's client (online/statistics/statistics.h). Requests and replies are blocks
// back to back without a header of their own. A stat travels as its id (16 bits), its type (8 bits) and its value:
// nothing, 4 bytes, 8 bytes, or for a string a length and the bytes (the nickname: one byte of length, UTF-16; the
// attachment path, in replies: two bytes of length, UTF-8). Every integer is little-endian and no field is padded. A
// reply comes from the network: each length is checked before anything is read at it.

#include "online/statistics/statistics.h"

#include <algorithm>
#include <bit>
#include "online/byte_fields.h"

namespace xodk::online::statistics {

namespace {

constexpr size_t STAT_HEAD_BYTES = 3;
constexpr size_t LONG_BYTES = 4;
constexpr size_t WIDE_BYTES = 8;

// A block of a write or a read before its stats: the title, the user, the board, the count.
constexpr size_t ENTRY_HEAD_BYTES = 20;
// A block of a read's reply before its stats: the user and the board.
constexpr size_t READ_REPLY_HEAD_BYTES = 12;

// An enumeration's request before its stat ids.
constexpr size_t ENUMERATE_USER_OFFSET = 0x08;
constexpr size_t ENUMERATE_AROUND_USER_OFFSET = 0x10;
constexpr size_t ENUMERATE_PAGE_SIZE_OFFSET = 0x11;
constexpr size_t ENUMERATE_STAT_COUNT_OFFSET = 0x15;
constexpr size_t ENUMERATE_FIXED_BYTES = 0x19;

// An enumeration's reply: its head, and an entry before its name.
constexpr size_t ENUMERATE_REPLY_HEAD_BYTES = 12;
constexpr size_t BOARD_ENTRY_FIXED_BYTES = 0x16;
constexpr uint64_t TEAM_ID_TOP_BYTE = 0xFE;

// An attachment reply's token: where its path's length is, and the longest path.
// An attachment reply: the upload's token, whose length its own fields give, then the count of attachments.
constexpr size_t TOKEN_KIND_OFFSET = 0x00;
constexpr size_t TOKEN_KIND_FIRST = 1;
constexpr size_t TOKEN_KIND_SECOND = 2;
constexpr size_t TOKEN_PATH_LENGTH_OFFSET = 0x1C;
constexpr size_t MAXIMUM_PATH_CHARACTERS = 256;
// Where the token's last block starts when its path is empty, for each kind; the block's length is the word before it.
constexpr size_t TOKEN_FIRST_TAIL_OFFSET = 0x34;
constexpr size_t TOKEN_SECOND_TAIL_OFFSET = 0x28;
constexpr size_t MAXIMUM_TOKEN_BYTES = 408;
constexpr size_t MAXIMUM_ATTACHMENTS = 20;

// What the reply buffers hold for each item.
constexpr size_t READ_REPLY_BASE_BYTES = 256;
constexpr size_t READ_REPLY_ENTRY_BYTES = 12;
constexpr size_t REPLY_NICKNAME_BYTES = 68;
constexpr size_t READ_REPLY_PATH_BYTES = 773;
constexpr size_t REPLY_STAT_BYTES = 11;
constexpr size_t ENUMERATE_REPLY_BASE_BYTES = 268;
constexpr size_t ENUMERATE_REPLY_ENTRY_BYTES = 102;
constexpr size_t ENUMERATE_REPLY_PATH_BYTES = 772;

// The bytes a stat takes in a request, or 0 for one that cannot be sent.
size_t MeasureStat(const Stat &stat)
{
    switch (stat.type) {
    case StatType::NONE:
        return STAT_HEAD_BYTES;
    case StatType::LONG:
        return STAT_HEAD_BYTES + LONG_BYTES;
    case StatType::LONG_LONG:
    case StatType::DOUBLE:
        return STAT_HEAD_BYTES + WIDE_BYTES;
    case StatType::STRING:
        if (stat.id != STAT_NICKNAME || stat.string.size() > MAXIMUM_NICKNAME_BYTES)
            return 0;
        return STAT_HEAD_BYTES + 1 + stat.string.size();
    }
    return 0;
}

size_t WriteStat(const Stat &stat, std::span<std::byte> output)
{
    WriteLittleEndian<uint16_t>(output, 0, stat.id);
    output[2] = static_cast<std::byte>(stat.type);
    switch (stat.type) {
    case StatType::LONG:
        WriteLittleEndian<uint32_t>(output, STAT_HEAD_BYTES, static_cast<uint32_t>(stat.integer));
        break;
    case StatType::LONG_LONG:
        WriteLittleEndian<uint64_t>(output, STAT_HEAD_BYTES, static_cast<uint64_t>(stat.integer));
        break;
    case StatType::DOUBLE:
        WriteLittleEndian<uint64_t>(output, STAT_HEAD_BYTES, std::bit_cast<uint64_t>(stat.real));
        break;
    case StatType::STRING:
        output[STAT_HEAD_BYTES] = static_cast<std::byte>(stat.string.size());
        std::ranges::copy(stat.string, output.begin() + STAT_HEAD_BYTES + 1);
        break;
    case StatType::NONE:
        break;
    }
    return MeasureStat(stat);
}

void WriteEntryHead(uint32_t titleId, uint64_t userId, uint32_t leaderboardId, size_t statCount, std::span<std::byte> output)
{
    WriteLittleEndian<uint32_t>(output, 0, titleId);
    WriteLittleEndian<uint64_t>(output, 4, userId);
    WriteLittleEndian<uint32_t>(output, 12, leaderboardId);
    WriteLittleEndian<uint32_t>(output, 16, static_cast<uint32_t>(statCount));
}

}  // namespace

const char *DescribeBuildResult(BuildResult result)
{
    switch (result) {
    case BuildResult::SUCCESS:
        return "built";
    case BuildResult::INVALID_STAT:
        return "a stat cannot be sent";
    case BuildResult::BUFFER_TOO_SMALL:
        return "the message does not fit its buffer";
    }
    return "unknown";
}

// --- Requests

BuildResult BuildWriteMessage(uint32_t titleId, std::span<const WriteEntry> entries, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    size_t messageBytes = 0;
    for (const WriteEntry &entry : entries) {
        messageBytes += ENTRY_HEAD_BYTES;
        for (const Stat &stat : entry.stats) {
            size_t statBytes = MeasureStat(stat);
            if (statBytes == 0)
                return BuildResult::INVALID_STAT;
            messageBytes += statBytes;
        }
    }
    if (output.size() < messageBytes)
        return BuildResult::BUFFER_TOO_SMALL;
    size_t position = 0;
    for (const WriteEntry &entry : entries) {
        WriteEntryHead(titleId, entry.userId, entry.leaderboardId, entry.stats.size(), output.subspan(position));
        position += ENTRY_HEAD_BYTES;
        for (const Stat &stat : entry.stats)
            position += WriteStat(stat, output.subspan(position));
    }
    *size = messageBytes;
    return BuildResult::SUCCESS;
}

BuildResult BuildReadMessage(uint32_t titleId, std::span<const ReadEntry> entries, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    size_t messageBytes = 0;
    for (const ReadEntry &entry : entries)
        messageBytes += ENTRY_HEAD_BYTES + entry.statIds.size() * sizeof(uint16_t);
    if (output.size() < messageBytes)
        return BuildResult::BUFFER_TOO_SMALL;
    size_t position = 0;
    for (const ReadEntry &entry : entries) {
        WriteEntryHead(titleId, entry.userId, entry.leaderboardId, entry.statIds.size(), output.subspan(position));
        position += ENTRY_HEAD_BYTES;
        for (uint16_t id : entry.statIds) {
            WriteLittleEndian<uint16_t>(output, position, id);
            position += sizeof(uint16_t);
        }
    }
    *size = messageBytes;
    return BuildResult::SUCCESS;
}

BuildResult BuildEnumerateMessage(uint32_t titleId, uint32_t leaderboardId, const PageStart &start, uint32_t pageSize, std::span<const uint16_t> statIds,
                                  std::span<std::byte> output, size_t *size)
{
    *size = 0;
    size_t messageBytes = ENUMERATE_FIXED_BYTES + statIds.size() * sizeof(uint16_t);
    if (output.size() < messageBytes)
        return BuildResult::BUFFER_TOO_SMALL;
    WriteLittleEndian<uint32_t>(output, 0, titleId);
    WriteLittleEndian<uint32_t>(output, 4, leaderboardId);
    // The user's id, or in its place the first rank and four zero bytes.
    WriteLittleEndian<uint64_t>(output, ENUMERATE_USER_OFFSET, start.aroundUser ? start.userId : start.firstRank);
    output[ENUMERATE_AROUND_USER_OFFSET] = static_cast<std::byte>(start.aroundUser ? 1 : 0);
    WriteLittleEndian<uint32_t>(output, ENUMERATE_PAGE_SIZE_OFFSET, pageSize);
    WriteLittleEndian<uint32_t>(output, ENUMERATE_STAT_COUNT_OFFSET, static_cast<uint32_t>(statIds.size()));
    size_t position = ENUMERATE_FIXED_BYTES;
    for (uint16_t id : statIds) {
        WriteLittleEndian<uint16_t>(output, position, id);
        position += sizeof(uint16_t);
    }
    *size = messageBytes;
    return BuildResult::SUCCESS;
}

void BuildResetMessage(uint32_t titleId, uint64_t userId, uint32_t leaderboardId, std::span<std::byte> output)
{
    WriteLittleEndian<uint32_t>(output, 0, titleId);
    WriteLittleEndian<uint64_t>(output, 4, userId);
    WriteLittleEndian<uint32_t>(output, 12, leaderboardId);
}

// --- Replies

size_t GetReadReplyBytes(std::span<const ReadEntry> entries)
{
    size_t bytes = READ_REPLY_BASE_BYTES;
    for (const ReadEntry &entry : entries) {
        bytes += READ_REPLY_ENTRY_BYTES;
        for (uint16_t id : entry.statIds)
            bytes += id == STAT_NICKNAME ? REPLY_NICKNAME_BYTES : id == STAT_ATTACHMENT_PATH ? READ_REPLY_PATH_BYTES : REPLY_STAT_BYTES;
    }
    return bytes;
}

size_t GetEnumerateReplyBytes(uint32_t pageSize, std::span<const uint16_t> statIds)
{
    size_t entryBytes = ENUMERATE_REPLY_ENTRY_BYTES;
    for (uint16_t id : statIds)
        entryBytes += id == STAT_ATTACHMENT_PATH ? ENUMERATE_REPLY_PATH_BYTES : REPLY_STAT_BYTES;
    return ENUMERATE_REPLY_BASE_BYTES + pageSize * entryBytes;
}

namespace {

// The word at offset of the reply; 0 where the reply has ended.
uint16_t ReadReplyWord(std::span<const std::byte> reply, size_t offset)
{
    return reply.size() >= offset + sizeof(uint16_t) ? ReadLittleEndian<uint16_t>(reply, offset) : 0;
}

}  // namespace

uint32_t CheckAttachmentReply(std::span<const std::byte> reply)
{
    // Where the count of attachments lies follows from the token before it: its kind, its path's length and the
    // length of its last block. A token of another kind is taken to fill the whole field.
    size_t kind = ReadReplyWord(reply, TOKEN_KIND_OFFSET);
    size_t pathBytes = ReadReplyWord(reply, TOKEN_PATH_LENGTH_OFFSET);
    size_t countOffset = MAXIMUM_TOKEN_BYTES;
    if (kind == TOKEN_KIND_FIRST || kind == TOKEN_KIND_SECOND) {
        size_t lastBlockOffset = (kind == TOKEN_KIND_FIRST ? TOKEN_FIRST_TAIL_OFFSET : TOKEN_SECOND_TAIL_OFFSET) + pathBytes;
        countOffset = lastBlockOffset + ReadReplyWord(reply, lastBlockOffset - sizeof(uint16_t));
    }
    // A token longer than its field has no defined reading: it is refused as an invalid token.
    if (countOffset > MAXIMUM_TOKEN_BYTES)
        return CODE_INVALID_ACCESS_TOKEN;
    if (ReadReplyWord(reply, countOffset) > MAXIMUM_ATTACHMENTS)
        return CODE_INVALID_ACCESS_TOKEN;
    return pathBytes > MAXIMUM_PATH_CHARACTERS ? CODE_INVALID_STORAGE_PATH : 0;
}

ReplyStep ReadStat(std::span<const std::byte> *bytes, Stat *stat)
{
    std::span<const std::byte> rest = *bytes;
    if (rest.size() < STAT_HEAD_BYTES)
        return ReplyStep::TRUNCATED;
    *stat = Stat{};
    stat->id = ReadLittleEndian<uint16_t>(rest, 0);
    uint8_t type = std::to_integer<uint8_t>(rest[2]);
    if (type > static_cast<uint8_t>(StatType::STRING))
        return ReplyStep::MISMATCHED;
    stat->type = static_cast<StatType>(type);
    rest = rest.subspan(STAT_HEAD_BYTES);
    size_t valueBytes = 0;
    switch (stat->type) {
    case StatType::NONE:
        break;
    case StatType::LONG:
        valueBytes = LONG_BYTES;
        if (rest.size() >= valueBytes)
            stat->integer = static_cast<int32_t>(ReadLittleEndian<uint32_t>(rest, 0));
        break;
    case StatType::LONG_LONG:
        valueBytes = WIDE_BYTES;
        if (rest.size() >= valueBytes)
            stat->integer = static_cast<int64_t>(ReadLittleEndian<uint64_t>(rest, 0));
        break;
    case StatType::DOUBLE:
        valueBytes = WIDE_BYTES;
        if (rest.size() >= valueBytes)
            stat->real = std::bit_cast<double>(ReadLittleEndian<uint64_t>(rest, 0));
        break;
    case StatType::STRING: {
        // Only the nickname and the attachment path are strings, each with a length of its own width.
        if (stat->id != STAT_NICKNAME && stat->id != STAT_ATTACHMENT_PATH)
            return ReplyStep::MISMATCHED;
        size_t lengthBytes = stat->id == STAT_NICKNAME ? 1 : 2;
        if (rest.size() < lengthBytes)
            return ReplyStep::TRUNCATED;
        size_t length = lengthBytes == 1 ? std::to_integer<size_t>(rest[0]) : ReadLittleEndian<uint16_t>(rest, 0);
        valueBytes = lengthBytes + length;
        if (rest.size() >= valueBytes)
            stat->string = rest.subspan(lengthBytes, length);
        break;
    }
    }
    if (rest.size() < valueBytes)
        return ReplyStep::TRUNCATED;
    *bytes = rest.subspan(valueBytes);
    return ReplyStep::ITEM;
}

ReadReplyReader::ReadReplyReader(std::span<const std::byte> reply, std::span<const ReadEntry> entries) : rest(reply), entries(entries) {}

ReplyStep ReadReplyReader::NextEntry(size_t *entryIndex)
{
    if (nextEntry == entries.size())
        return ReplyStep::END;
    if (rest.size() < READ_REPLY_HEAD_BYTES)
        return ReplyStep::TRUNCATED;
    const ReadEntry &asked = entries[nextEntry];
    if (ReadLittleEndian<uint64_t>(rest, 0) != asked.userId || ReadLittleEndian<uint32_t>(rest, 8) != asked.leaderboardId)
        return ReplyStep::MISMATCHED;
    rest = rest.subspan(READ_REPLY_HEAD_BYTES);
    *entryIndex = nextEntry;
    statsLeft = asked.statIds.size();
    nextEntry++;
    return ReplyStep::ITEM;
}

ReplyStep ReadReplyReader::NextStat(Stat *stat)
{
    if (statsLeft == 0 || nextEntry == 0)
        return ReplyStep::END;
    ReplyStep step = ReadStat(&rest, stat);
    if (step != ReplyStep::ITEM)
        return step;
    std::span<const uint16_t> asked = entries[nextEntry - 1].statIds;
    if (std::ranges::find(asked, stat->id) == asked.end())
        return ReplyStep::MISMATCHED;
    statsLeft--;
    return ReplyStep::ITEM;
}

EnumerateReplyReader::EnumerateReplyReader(std::span<const std::byte> reply, uint32_t pageSize, size_t statCount)
    : rest(reply), pageSize(pageSize), statCount(statCount)
{}

ReplyStep EnumerateReplyReader::ReadHead(uint32_t *boardSize, uint32_t *entryCount, uint32_t *entryStats)
{
    if (rest.size() < ENUMERATE_REPLY_HEAD_BYTES)
        return ReplyStep::TRUNCATED;
    *boardSize = ReadLittleEndian<uint32_t>(rest, 0);
    *entryCount = ReadLittleEndian<uint32_t>(rest, 4);
    *entryStats = ReadLittleEndian<uint32_t>(rest, 8);
    if (*entryCount > pageSize || *entryStats > statCount)
        return ReplyStep::EXCESSIVE;
    rest = rest.subspan(ENUMERATE_REPLY_HEAD_BYTES);
    entriesLeft = *entryCount;
    statsPerEntry = *entryStats;
    return ReplyStep::ITEM;
}

ReplyStep EnumerateReplyReader::NextEntry(BoardEntry *entry)
{
    if (entriesLeft == 0)
        return ReplyStep::END;
    if (rest.size() < BOARD_ENTRY_FIXED_BYTES)
        return ReplyStep::EXCESSIVE;
    *entry = BoardEntry{};
    entry->userId = ReadLittleEndian<uint64_t>(rest, 0);
    entry->rank = ReadLittleEndian<uint32_t>(rest, 8);
    entry->rating = static_cast<int64_t>(ReadLittleEndian<uint64_t>(rest, 0x0C));
    size_t nameBytes = std::to_integer<size_t>(rest[0x14]);
    size_t nicknameBytes = std::to_integer<size_t>(rest[0x15]);
    // A team's id has 0xFE as its top byte, and a team's name may be longer than a user's.
    size_t nameLimit = entry->userId >> 56 == TEAM_ID_TOP_BYTE ? MAXIMUM_TEAM_NAME_BYTES : MAXIMUM_USER_NAME_BYTES;
    if (nameBytes > nameLimit || nicknameBytes > MAXIMUM_ENUMERATED_NICKNAME_BYTES ||
        rest.size() - BOARD_ENTRY_FIXED_BYTES < nameBytes + nicknameBytes)
        return ReplyStep::EXCESSIVE;
    entry->name = rest.subspan(BOARD_ENTRY_FIXED_BYTES, nameBytes);
    entry->nickname = rest.subspan(BOARD_ENTRY_FIXED_BYTES + nameBytes, nicknameBytes);
    rest = rest.subspan(BOARD_ENTRY_FIXED_BYTES + nameBytes + nicknameBytes);
    entriesLeft--;
    statsLeft = statsPerEntry;
    return ReplyStep::ITEM;
}

ReplyStep EnumerateReplyReader::NextStat(Stat *stat)
{
    if (statsLeft == 0)
        return ReplyStep::END;
    ReplyStep step = ReadStat(&rest, stat);
    if (step == ReplyStep::ITEM)
        statsLeft--;
    return step;
}

}  // namespace xodk::online::statistics
