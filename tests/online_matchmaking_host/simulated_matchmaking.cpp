// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The simulated matchmaking service (simulated_matchmaking.h).

#include "simulated_matchmaking.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace simulated {

namespace {

using namespace xodk::online::matchmaking;

template <typename Value>
void AppendLittleEndian(Bytes *bytes, Value value)
{
    size_t offset = bytes->size();
    bytes->resize(offset + sizeof(Value));
    WriteLittleEndian<Value>(*bytes, offset, value);
}

Bytes Slice(std::span<const std::byte> bytes, size_t offset, size_t count)
{
    return Bytes(bytes.begin() + static_cast<ptrdiff_t>(offset), bytes.begin() + static_cast<ptrdiff_t>(offset + count));
}

// Reads the offsets at tableOffset and the attributes they point at.
void ReadAttributes(std::span<const std::byte> message, size_t tableOffset, size_t count, SeenMatchMessage *seen)
{
    for (size_t index = 0; index < count && tableOffset + 4 * (index + 1) <= message.size(); index++) {
        uint32_t offset = ReadLittleEndian<uint32_t>(message, tableOffset + 4 * index);
        seen->offsets.push_back(offset);
        if (offset + 4 > message.size())
            continue;
        StoredAttribute attribute;
        attribute.id = ReadLittleEndian<uint32_t>(message, offset);
        uint32_t type = attribute.id & ATTRIBUTE_TYPE_MASK;
        if (type == ATTRIBUTE_INTEGER && offset + 12 <= message.size())
            attribute.integer = ReadLittleEndian<uint64_t>(message, offset + 4);
        if ((type == ATTRIBUTE_STRING || type == ATTRIBUTE_BLOB) && offset + 6 <= message.size()) {
            size_t length = ReadLittleEndian<uint16_t>(message, offset + 4);
            if (offset + 6 + length <= message.size())
                attribute.bytes = Slice(message, offset + 6, length);
        }
        seen->attributes.push_back(attribute);
    }
}

}  // namespace

Bytes MatchService::MakeRecord(const StoredSession &session)
{
    Bytes values;
    std::vector<uint32_t> offsets;
    size_t valuesStart = RESULT_FIXED_BYTES + 4 * session.attributes.size();
    for (const StoredAttribute &attribute : session.attributes) {
        offsets.push_back(static_cast<uint32_t>(valuesStart + values.size()));
        uint32_t type = attribute.id & ATTRIBUTE_TYPE_MASK;
        AppendLittleEndian<uint32_t>(&values, type);
        if (type == ATTRIBUTE_INTEGER)
            AppendLittleEndian<uint64_t>(&values, attribute.integer);
        if (type == ATTRIBUTE_STRING || type == ATTRIBUTE_BLOB) {
            AppendLittleEndian<uint16_t>(&values, static_cast<uint16_t>(attribute.bytes.size()));
            values.insert(values.end(), attribute.bytes.begin(), attribute.bytes.end());
        }
    }
    Bytes record;
    AppendLittleEndian<uint32_t>(&record, static_cast<uint32_t>(valuesStart + values.size()));
    record.insert(record.end(), session.sessionId.begin(), session.sessionId.end());
    record.insert(record.end(), session.hostAddress.begin(), session.hostAddress.end());
    record.insert(record.end(), session.key.begin(), session.key.end());
    AppendLittleEndian<uint32_t>(&record, session.slots.publicOpen);
    AppendLittleEndian<uint32_t>(&record, session.slots.privateOpen);
    AppendLittleEndian<uint32_t>(&record, session.slots.publicFilled);
    AppendLittleEndian<uint32_t>(&record, session.slots.privateFilled);
    AppendLittleEndian<uint32_t>(&record, static_cast<uint32_t>(session.attributes.size()));
    for (uint32_t offset : offsets)
        AppendLittleEndian<uint32_t>(&record, offset);
    record.insert(record.end(), values.begin(), values.end());
    return record;
}

Bytes MatchService::Answer(const SeenCall &request)
{
    SeenMatchMessage message;
    std::span<const std::byte> body = request.body;
    message.path = request.requestLine.substr(5, request.requestLine.find(' ', 5) - 5);
    message.whole = request.body;
    Bytes reply;
    std::vector<std::string> headers = extraHeaders;
    uint32_t replyStatus = status;
    if (body.size() >= 4)
        message.length = ReadLittleEndian<uint32_t>(body, 0);
    if (message.path == HOST_PATH && body.size() >= 0x48) {
        message.sessionId = Slice(body, 0x04, 8);
        message.titleId = ReadLittleEndian<uint32_t>(body, 0x0C);
        message.consoleAddress = Slice(body, 0x10, 36);
        message.slots.publicOpen = ReadLittleEndian<uint32_t>(body, 0x34);
        message.slots.privateOpen = ReadLittleEndian<uint32_t>(body, 0x38);
        message.slots.publicFilled = ReadLittleEndian<uint32_t>(body, 0x3C);
        message.slots.privateFilled = ReadLittleEndian<uint32_t>(body, 0x40);
        ReadAttributes(body, 0x48, ReadLittleEndian<uint32_t>(body, 0x44), &message);
        // A new session's id field holds the NAT type in its first byte's top four bits and nothing else.
        bool isNew = (message.sessionId[0] & std::byte{0x0F}) == std::byte{0} &&
                     std::all_of(message.sessionId.begin() + 1, message.sessionId.end(), [](std::byte value) {
                         return value == std::byte{0};
                     });
        auto stored = std::find_if(sessions.begin(), sessions.end(), [&](const StoredSession &session) {
            return session.sessionId == message.sessionId;
        });
        if (isNew) {
            counter++;
            StoredSession session;
            session.sessionId = {std::byte{0x8A}, std::byte{0x01}, std::byte{0x02}, std::byte{0x03}, std::byte{0x04}, std::byte{0x05}, std::byte{0x06},
                                 static_cast<std::byte>(counter)};
            for (size_t index = 0; index < 16; index++)
                session.key.push_back(static_cast<std::byte>(0x40 + counter * 16 + index));
            sessions.push_back(session);
            stored = sessions.end() - 1;
        }
        if (stored == sessions.end()) {
            headers.push_back("X-Err: 80155100");
            replyStatus = 500;
        } else {
            stored->titleId = message.titleId;
            stored->hostAddress = message.consoleAddress;
            stored->slots = message.slots;
            for (const StoredAttribute &attribute : message.attributes) {
                auto known = std::find_if(stored->attributes.begin(), stored->attributes.end(), [&](const StoredAttribute &other) {
                    return other.id == attribute.id;
                });
                if (known == stored->attributes.end())
                    stored->attributes.push_back(attribute);
                else
                    *known = attribute;
            }
            if (!emptyHostReply) {
                reply = stored->sessionId;
                reply.insert(reply.end(), stored->key.begin(), stored->key.end());
            }
        }
    } else if (message.path == DELETE_PATH && body.size() >= 16) {
        message.sessionId = Slice(body, 0x04, 8);
        message.titleId = ReadLittleEndian<uint32_t>(body, 0x0C);
        std::erase_if(sessions, [&](const StoredSession &session) {
            return session.sessionId == message.sessionId;
        });
    } else if (message.path == SEARCH_PATH && body.size() >= 0x38) {
        message.titleId = ReadLittleEndian<uint32_t>(body, 0x04);
        message.procedureIndex = ReadLittleEndian<uint32_t>(body, 0x08);
        message.consoleAddress = Slice(body, 0x0C, 36);
        message.userCount = ReadLittleEndian<uint16_t>(body, 0x30);
        message.natType = ReadLittleEndian<uint16_t>(body, 0x32);
        ReadAttributes(body, 0x38, ReadLittleEndian<uint32_t>(body, 0x34), &message);
        reply.assign(SEARCH_REPLY_HEAD_BYTES, std::byte{0xEE});
        for (const StoredSession &session : sessions) {
            bool wanted = session.titleId == message.titleId;
            StoredSession shown = session;
            if (message.procedureIndex == PROCEDURE_FIND_FROM_ID) {
                wanted = wanted && !message.attributes.empty() && ReadLittleEndian<uint64_t>(session.sessionId, 0) == message.attributes[0].integer;
                shown.attributes.clear();
            }
            if (!wanted)
                continue;
            Bytes record = MakeRecord(shown);
            reply.insert(reply.end(), record.begin(), record.end());
        }
    }
    seen.push_back(message);
    if (alterBody)
        alterBody(&reply);
    return MakeReply(replyStatus, reply, headers);
}

}  // namespace simulated
