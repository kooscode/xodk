// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of the matchmaking service's client (online/matchmaking/matchmaking.h). A request is its own length,
// its fixed fields, a table of 32-bit offsets from the message's start, one for each attribute, and the attributes:
// an id, then eight bytes for an integer, or a 16-bit length and the bytes for a string (UTF-8 with its NUL, which the
// length counts) or a blob, or nothing for a null. A search reply's records have the same shape, with offsets from
// the record's start and strings without a rule for a NUL. Every integer is little-endian and no field is padded. A
// reply comes from the network: each offset and length is checked before anything is read at it.

#include "online/matchmaking/matchmaking.h"

#include <algorithm>
#include <cstring>
#include "online/byte_fields.h"

namespace xodk::online::matchmaking {

namespace {

constexpr size_t OFFSET_BYTES = 4;
constexpr size_t ATTRIBUTE_ID_BYTES = 4;
constexpr size_t INTEGER_BYTES = 8;
constexpr size_t LENGTH_BYTES = 2;

// The create and update message.
constexpr size_t SESSION_ID_OFFSET = 0x04;
constexpr size_t SESSION_TITLE_ID_OFFSET = 0x0C;
constexpr size_t SESSION_HOST_ADDRESS_OFFSET = 0x10;
constexpr size_t SESSION_PUBLIC_OPEN_OFFSET = 0x34;
constexpr size_t SESSION_PRIVATE_OPEN_OFFSET = 0x38;
constexpr size_t SESSION_PUBLIC_FILLED_OFFSET = 0x3C;
constexpr size_t SESSION_PRIVATE_FILLED_OFFSET = 0x40;
constexpr size_t SESSION_ATTRIBUTE_COUNT_OFFSET = 0x44;
constexpr size_t SESSION_FIXED_BYTES = 0x48;

// The delete message.
constexpr size_t DELETE_SESSION_ID_OFFSET = 0x04;
constexpr size_t DELETE_TITLE_ID_OFFSET = 0x0C;

// The search message.
constexpr size_t SEARCH_TITLE_ID_OFFSET = 0x04;
constexpr size_t SEARCH_PROCEDURE_OFFSET = 0x08;
constexpr size_t SEARCH_ADDRESS_OFFSET = 0x0C;
constexpr size_t SEARCH_USER_COUNT_OFFSET = 0x30;
constexpr size_t SEARCH_NAT_TYPE_OFFSET = 0x32;
constexpr size_t SEARCH_PARAMETER_COUNT_OFFSET = 0x34;
constexpr size_t SEARCH_FIXED_BYTES = 0x38;

// The reply of a create or an update.
constexpr size_t REPLY_SESSION_ID_OFFSET = 0;
constexpr size_t REPLY_KEY_OFFSET = 8;
constexpr size_t REPLY_SESSION_BYTES = 24;

// A search result's record.
constexpr size_t RESULT_SESSION_ID_OFFSET = 0x04;
constexpr size_t RESULT_HOST_ADDRESS_OFFSET = 0x0C;
constexpr size_t RESULT_KEY_OFFSET = 0x30;
constexpr size_t RESULT_PUBLIC_OPEN_OFFSET = 0x40;
constexpr size_t RESULT_PRIVATE_OPEN_OFFSET = 0x44;
constexpr size_t RESULT_PUBLIC_FILLED_OFFSET = 0x48;
constexpr size_t RESULT_PRIVATE_FILLED_OFFSET = 0x4C;
constexpr size_t RESULT_ATTRIBUTE_COUNT_OFFSET = 0x50;

// What a search's reply buffer holds besides its records' fixed parts and columns.
constexpr size_t SEARCH_REPLY_OVERHEAD_BYTES = 92;
constexpr size_t COLUMN_INTEGER_BYTES = 16;
constexpr size_t COLUMN_HEAD_BYTES = 10;

// Checks an attribute and says how many bytes it takes after its offset.
BuildResult MeasureAttribute(const Attribute &attribute, size_t *size)
{
    switch (attribute.id & ATTRIBUTE_TYPE_MASK) {
    case ATTRIBUTE_INTEGER:
        *size = ATTRIBUTE_ID_BYTES + INTEGER_BYTES;
        return BuildResult::SUCCESS;
    case ATTRIBUTE_STRING:
        if (attribute.text.size() + 1 > MAXIMUM_VALUE_BYTES)
            return BuildResult::STRING_TOO_LONG;
        *size = ATTRIBUTE_ID_BYTES + LENGTH_BYTES + attribute.text.size() + 1;
        return BuildResult::SUCCESS;
    case ATTRIBUTE_BLOB:
        if (attribute.blob.size() > MAXIMUM_VALUE_BYTES)
            return BuildResult::BLOB_TOO_LONG;
        *size = ATTRIBUTE_ID_BYTES + LENGTH_BYTES + attribute.blob.size();
        return BuildResult::SUCCESS;
    case ATTRIBUTE_NULL:
        *size = ATTRIBUTE_ID_BYTES;
        return BuildResult::SUCCESS;
    default:
        return BuildResult::INVALID_DATA_TYPE;
    }
}

// Writes the attributes that travel behind a message's fixed part: the offsets, then the values. *size is the whole
// message's length, which also goes into its first word.
BuildResult WriteAttributes(std::span<const Attribute> attributes, bool changedOnly, size_t fixedBytes, size_t countOffset, std::span<std::byte> output,
                            size_t *size)
{
    size_t count = 0;
    size_t valueBytes = 0;
    for (const Attribute &attribute : attributes) {
        if (changedOnly && !attribute.changed)
            continue;
        size_t attributeBytes = 0;
        BuildResult measured = MeasureAttribute(attribute, &attributeBytes);
        if (measured != BuildResult::SUCCESS)
            return measured;
        count++;
        valueBytes += attributeBytes;
    }
    size_t messageBytes = fixedBytes + count * OFFSET_BYTES + valueBytes;
    if (output.size() < messageBytes)
        return BuildResult::BUFFER_TOO_SMALL;
    WriteLittleEndian<uint32_t>(output, 0, static_cast<uint32_t>(messageBytes));
    WriteLittleEndian<uint32_t>(output, countOffset, static_cast<uint32_t>(count));
    size_t offsetPosition = fixedBytes;
    size_t position = fixedBytes + count * OFFSET_BYTES;
    for (const Attribute &attribute : attributes) {
        if (changedOnly && !attribute.changed)
            continue;
        WriteLittleEndian<uint32_t>(output, offsetPosition, static_cast<uint32_t>(position));
        offsetPosition += OFFSET_BYTES;
        WriteLittleEndian<uint32_t>(output, position, attribute.id);
        position += ATTRIBUTE_ID_BYTES;
        switch (attribute.id & ATTRIBUTE_TYPE_MASK) {
        case ATTRIBUTE_INTEGER:
            WriteLittleEndian<uint64_t>(output, position, attribute.integer);
            position += INTEGER_BYTES;
            break;
        case ATTRIBUTE_STRING:
            WriteLittleEndian<uint16_t>(output, position, static_cast<uint16_t>(attribute.text.size() + 1));
            std::memcpy(output.data() + position + LENGTH_BYTES, attribute.text.data(), attribute.text.size());
            output[position + LENGTH_BYTES + attribute.text.size()] = std::byte{0};
            position += LENGTH_BYTES + attribute.text.size() + 1;
            break;
        case ATTRIBUTE_BLOB:
            WriteLittleEndian<uint16_t>(output, position, static_cast<uint16_t>(attribute.blob.size()));
            std::ranges::copy(attribute.blob, output.begin() + static_cast<ptrdiff_t>(position + LENGTH_BYTES));
            position += LENGTH_BYTES + attribute.blob.size();
            break;
        default:
            break;
        }
    }
    *size = messageBytes;
    return BuildResult::SUCCESS;
}

}  // namespace

const char *DescribeBuildResult(BuildResult result)
{
    switch (result) {
    case BuildResult::SUCCESS:
        return "built";
    case BuildResult::INVALID_DATA_TYPE:
        return "an attribute's id names no type";
    case BuildResult::STRING_TOO_LONG:
        return "a string attribute is too long";
    case BuildResult::BLOB_TOO_LONG:
        return "a blob attribute is too long";
    case BuildResult::BUFFER_TOO_SMALL:
        return "the message does not fit its buffer";
    }
    return "unknown";
}

// --- Requests

SessionId MakeNewSessionId(uint8_t natType)
{
    SessionId sessionId{};
    sessionId[0] = static_cast<std::byte>(natType << 4);
    return sessionId;
}

BuildResult BuildSessionMessage(const SessionMessage &message, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < SESSION_FIXED_BYTES)
        return BuildResult::BUFFER_TOO_SMALL;
    WriteField(output, SESSION_ID_OFFSET, message.sessionId);
    WriteLittleEndian<uint32_t>(output, SESSION_TITLE_ID_OFFSET, message.titleId);
    WriteField(output, SESSION_HOST_ADDRESS_OFFSET, message.hostAddress);
    WriteLittleEndian<uint32_t>(output, SESSION_PUBLIC_OPEN_OFFSET, message.slots.publicOpen);
    WriteLittleEndian<uint32_t>(output, SESSION_PRIVATE_OPEN_OFFSET, message.slots.privateOpen);
    WriteLittleEndian<uint32_t>(output, SESSION_PUBLIC_FILLED_OFFSET, message.slots.publicFilled);
    WriteLittleEndian<uint32_t>(output, SESSION_PRIVATE_FILLED_OFFSET, message.slots.privateFilled);
    return WriteAttributes(message.attributes, message.changedOnly, SESSION_FIXED_BYTES, SESSION_ATTRIBUTE_COUNT_OFFSET, output, size);
}

void BuildDeleteMessage(const SessionId &sessionId, uint32_t titleId, std::span<std::byte> output)
{
    WriteLittleEndian<uint32_t>(output, 0, static_cast<uint32_t>(DELETE_MESSAGE_BYTES));
    WriteField(output, DELETE_SESSION_ID_OFFSET, sessionId);
    WriteLittleEndian<uint32_t>(output, DELETE_TITLE_ID_OFFSET, titleId);
}

BuildResult BuildSearchMessage(const SearchMessage &message, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < SEARCH_FIXED_BYTES)
        return BuildResult::BUFFER_TOO_SMALL;
    WriteLittleEndian<uint32_t>(output, SEARCH_TITLE_ID_OFFSET, message.titleId);
    WriteLittleEndian<uint32_t>(output, SEARCH_PROCEDURE_OFFSET, message.procedureIndex);
    WriteField(output, SEARCH_ADDRESS_OFFSET, message.consoleAddress);
    WriteLittleEndian<uint16_t>(output, SEARCH_USER_COUNT_OFFSET, message.userCount);
    WriteLittleEndian<uint16_t>(output, SEARCH_NAT_TYPE_OFFSET, message.natType);
    return WriteAttributes(message.parameters, false, SEARCH_FIXED_BYTES, SEARCH_PARAMETER_COUNT_OFFSET, output, size);
}

// --- Replies

bool ParseSessionReply(std::span<const std::byte> reply, SessionInfo *info)
{
    *info = SessionInfo{};
    if (reply.empty())
        return true;
    if (reply.size() < REPLY_SESSION_BYTES)
        return false;
    info->hasSession = true;
    ReadField(reply, REPLY_SESSION_ID_OFFSET, &info->sessionId);
    ReadField(reply, REPLY_KEY_OFFSET, &info->key);
    return true;
}

size_t GetSearchReplyBytes(size_t maximumResults, std::span<const ResultColumn> columns)
{
    size_t recordBytes = RESULT_FIXED_BYTES;
    for (const ResultColumn &column : columns) {
        if (column.type == ATTRIBUTE_STRING)
            recordBytes += COLUMN_HEAD_BYTES + 2 * column.maximumLength;
        else if (column.type == ATTRIBUTE_BLOB)
            recordBytes += COLUMN_HEAD_BYTES + column.maximumLength;
        else
            recordBytes += COLUMN_INTEGER_BYTES;
    }
    return SEARCH_REPLY_OVERHEAD_BYTES + maximumResults * recordBytes;
}

SearchResultReader::SearchResultReader(std::span<const std::byte> reply, size_t maximumResults)
    : rest(reply.size() > SEARCH_REPLY_HEAD_BYTES ? reply.subspan(SEARCH_REPLY_HEAD_BYTES) : std::span<const std::byte>{}),
      resultsLeft(maximumResults)
{}

bool SearchResultReader::ReadNext(SearchResult *result)
{
    if (resultsLeft == 0 || rest.size() < RESULT_FIXED_BYTES)
        return false;
    size_t recordBytes = ReadLittleEndian<uint32_t>(rest, 0);
    if (recordBytes > rest.size())
        return false;
    *result = SearchResult{};
    // The fixed part is read whatever the record says its length is; attributes are read inside the longer of the two.
    result->record = rest.first(std::max(recordBytes, RESULT_FIXED_BYTES));
    ReadField(rest, RESULT_SESSION_ID_OFFSET, &result->sessionId);
    ReadField(rest, RESULT_HOST_ADDRESS_OFFSET, &result->hostAddress);
    ReadField(rest, RESULT_KEY_OFFSET, &result->key);
    result->slots.publicOpen = ReadLittleEndian<uint32_t>(rest, RESULT_PUBLIC_OPEN_OFFSET);
    result->slots.privateOpen = ReadLittleEndian<uint32_t>(rest, RESULT_PRIVATE_OPEN_OFFSET);
    result->slots.publicFilled = ReadLittleEndian<uint32_t>(rest, RESULT_PUBLIC_FILLED_OFFSET);
    result->slots.privateFilled = ReadLittleEndian<uint32_t>(rest, RESULT_PRIVATE_FILLED_OFFSET);
    result->attributeCount = ReadLittleEndian<uint32_t>(rest, RESULT_ATTRIBUTE_COUNT_OFFSET);
    rest = rest.subspan(recordBytes);
    resultsLeft--;
    return true;
}

bool ReadResultAttribute(const SearchResult &result, size_t index, ResultAttribute *attribute)
{
    *attribute = ResultAttribute{};
    std::span<const std::byte> record = result.record;
    if (index >= result.attributeCount || (record.size() - RESULT_FIXED_BYTES) / OFFSET_BYTES <= index)
        return false;
    size_t offset = ReadLittleEndian<uint32_t>(record, RESULT_FIXED_BYTES + index * OFFSET_BYTES);
    if (offset > record.size() || record.size() - offset < ATTRIBUTE_ID_BYTES)
        return false;
    // The id is one of the four types and nothing else.
    attribute->type = ReadLittleEndian<uint32_t>(record, offset);
    std::span<const std::byte> value = record.subspan(offset + ATTRIBUTE_ID_BYTES);
    if (attribute->type == ATTRIBUTE_NULL)
        return true;
    if (attribute->type == ATTRIBUTE_INTEGER) {
        if (value.size() < INTEGER_BYTES)
            return false;
        attribute->integer = ReadLittleEndian<uint64_t>(value, 0);
        return true;
    }
    if (attribute->type != ATTRIBUTE_STRING && attribute->type != ATTRIBUTE_BLOB) {
        attribute->type = ATTRIBUTE_NULL;
        return false;
    }
    if (value.size() < LENGTH_BYTES)
        return false;
    size_t length = ReadLittleEndian<uint16_t>(value, 0);
    if (value.size() - LENGTH_BYTES < length)
        return false;
    std::span<const std::byte> bytes = value.subspan(LENGTH_BYTES, length);
    if (attribute->type == ATTRIBUTE_BLOB)
        attribute->blob = bytes;
    else
        attribute->text = std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    return true;
}

}  // namespace xodk::online::matchmaking
