// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages of "online/gateway/gateway.h" that the console and the gateway exchange inside the tunnel, as the data
// of packets of type 0 (the delete message, the pulses and their reply, the change of users, the port-filter test),
// and the decision table of the NAT type test. Fields are little-endian.

#include "online/gateway/gateway.h"

#include "online/gateway/bytes.h"

#include <algorithm>

namespace xodk::online::gateway {

// --- The message frame

Result ParseControlMessage(std::span<const std::byte> data, ControlMessage *message)
{
    if (data.size() < MESSAGE_HEADER_BYTES || ReadLittleEndian16(data.subspan(2)) != data.size())
        return Result::MALFORMED;
    message->type = ReadLittleEndian16(data);
    message->body = data.subspan(MESSAGE_HEADER_BYTES);
    return Result::SUCCESS;
}

namespace {

// Writes a message's header for a body of bodyBytes, after checking that output holds both.
Result BeginMessage(uint16_t type, size_t bodyBytes, std::span<std::byte> output, size_t *size)
{
    if (bodyBytes > MAXIMUM_MESSAGE_BODY_BYTES)
        return Result::INVALID_PARAMETER;
    if (output.size() < MESSAGE_HEADER_BYTES + bodyBytes)
        return Result::BUFFER_TOO_SMALL;
    WriteLittleEndian16(output, type);
    WriteLittleEndian16(output.subspan(2), static_cast<uint16_t>(MESSAGE_HEADER_BYTES + bodyBytes));
    *size = MESSAGE_HEADER_BYTES + bodyBytes;
    return Result::SUCCESS;
}

}  // namespace

Result BuildControlMessage(uint16_t type, std::span<const std::byte> body, std::span<std::byte> output, size_t *size)
{
    Result begun = BeginMessage(type, body.size(), output, size);
    if (begun != Result::SUCCESS)
        return begun;
    std::copy(body.begin(), body.end(), output.begin() + MESSAGE_HEADER_BYTES);
    return Result::SUCCESS;
}

// --- Delete and pulse

Result BuildDeleteMessage(uint32_t reason, std::span<std::byte> output, size_t *size)
{
    Result begun = BeginMessage(MESSAGE_DELETE, sizeof(reason), output, size);
    if (begun != Result::SUCCESS)
        return begun;
    WriteLittleEndian32(output.subspan(MESSAGE_HEADER_BYTES), reason);
    return Result::SUCCESS;
}

Result ParseDeleteMessage(const ControlMessage &message, uint32_t *reason)
{
    if (message.type != MESSAGE_DELETE)
        return Result::UNEXPECTED_MESSAGE;
    if (message.body.size() != sizeof(*reason))
        return Result::MALFORMED;
    *reason = ReadLittleEndian32(message.body);
    return Result::SUCCESS;
}

Result BuildPulse(std::span<std::byte> output, size_t *size)
{
    return BeginMessage(MESSAGE_PULSE, 0, output, size);
}

// --- The presence pulse

namespace {

constexpr size_t ACKNOWLEDGEMENT_BYTES = 4;
constexpr size_t USER_ID_BYTES = 8;
constexpr size_t STATE_FLAGS_BYTES = 4;
constexpr size_t SESSION_ID_BYTES = 8;
constexpr uint8_t PRESENCE_CHANGE_ALL = PRESENCE_CHANGE_STATE | PRESENCE_CHANGE_SESSION | PRESENCE_CHANGE_TITLE_DATA;

// How many bytes an update takes in a presence pulse.
size_t MeasurePresenceUpdate(const PresenceUpdate &update)
{
    size_t bytes = 1 + USER_ID_BYTES;
    if ((update.changeBits & PRESENCE_CHANGE_STATE) != 0)
        bytes += STATE_FLAGS_BYTES;
    if ((update.changeBits & PRESENCE_CHANGE_SESSION) != 0)
        bytes += SESSION_ID_BYTES;
    if ((update.changeBits & PRESENCE_CHANGE_TITLE_DATA) != 0)
        bytes += 1 + update.titleData.size();
    return bytes;
}

}  // namespace

Result BuildPresencePulse(uint32_t acknowledgedSequenceNumber, std::span<const PresenceUpdate> updates, std::span<std::byte> output, size_t *size)
{
    size_t bodyBytes = ACKNOWLEDGEMENT_BYTES;
    for (const PresenceUpdate &update : updates) {
        if ((update.changeBits & ~PRESENCE_CHANGE_ALL) != 0 || update.titleData.size() > MAXIMUM_TITLE_DATA_BYTES)
            return Result::INVALID_PARAMETER;
        bodyBytes += MeasurePresenceUpdate(update);
        if (bodyBytes > MAXIMUM_MESSAGE_BODY_BYTES)
            return Result::INVALID_PARAMETER;
    }
    Result begun = BeginMessage(MESSAGE_PRESENCE_PULSE, bodyBytes, output, size);
    if (begun != Result::SUCCESS)
        return begun;
    std::span<std::byte> rest = output.subspan(MESSAGE_HEADER_BYTES);
    WriteLittleEndian32(rest, acknowledgedSequenceNumber);
    rest = rest.subspan(ACKNOWLEDGEMENT_BYTES);
    for (const PresenceUpdate &update : updates) {
        rest[0] = static_cast<std::byte>(update.changeBits);
        WriteLittleEndian64(rest.subspan(1), update.userId);
        rest = rest.subspan(1 + USER_ID_BYTES);
        if ((update.changeBits & PRESENCE_CHANGE_STATE) != 0) {
            WriteLittleEndian32(rest, update.stateFlags);
            rest = rest.subspan(STATE_FLAGS_BYTES);
        }
        if ((update.changeBits & PRESENCE_CHANGE_SESSION) != 0) {
            std::copy(update.sessionId.begin(), update.sessionId.end(), rest.begin());
            rest = rest.subspan(SESSION_ID_BYTES);
        }
        if ((update.changeBits & PRESENCE_CHANGE_TITLE_DATA) != 0) {
            rest[0] = static_cast<std::byte>(update.titleData.size());
            std::copy(update.titleData.begin(), update.titleData.end(), rest.begin() + 1);
            rest = rest.subspan(1 + update.titleData.size());
        }
    }
    return Result::SUCCESS;
}

PresencePulseReader::PresencePulseReader(std::span<const std::byte> body) : rest(body) {}

bool PresencePulseReader::ReadAcknowledgement(uint32_t *acknowledgedSequenceNumber)
{
    if (rest.size() < ACKNOWLEDGEMENT_BYTES)
        return false;
    *acknowledgedSequenceNumber = ReadLittleEndian32(rest);
    rest = rest.subspan(ACKNOWLEDGEMENT_BYTES);
    return true;
}

ReadStep PresencePulseReader::ReadNext(PresenceUpdate *update)
{
    if (rest.empty())
        return ReadStep::END;
    if (rest.size() < 1 + USER_ID_BYTES)
        return ReadStep::MALFORMED;
    *update = PresenceUpdate{};
    update->changeBits = static_cast<uint8_t>(rest[0]);
    update->userId = ReadLittleEndian64(rest.subspan(1));
    rest = rest.subspan(1 + USER_ID_BYTES);
    if ((update->changeBits & PRESENCE_CHANGE_STATE) != 0) {
        if (rest.size() < STATE_FLAGS_BYTES)
            return ReadStep::MALFORMED;
        update->stateFlags = ReadLittleEndian32(rest);
        rest = rest.subspan(STATE_FLAGS_BYTES);
    }
    if ((update->changeBits & PRESENCE_CHANGE_SESSION) != 0) {
        if (rest.size() < SESSION_ID_BYTES)
            return ReadStep::MALFORMED;
        std::copy_n(rest.begin(), SESSION_ID_BYTES, update->sessionId.begin());
        rest = rest.subspan(SESSION_ID_BYTES);
    }
    if ((update->changeBits & PRESENCE_CHANGE_TITLE_DATA) != 0) {
        if (rest.empty())
            return ReadStep::MALFORMED;
        size_t titleDataBytes = static_cast<size_t>(rest[0]);
        if (titleDataBytes > MAXIMUM_TITLE_DATA_BYTES || rest.size() < 1 + titleDataBytes)
            return ReadStep::MALFORMED;
        update->titleData = rest.subspan(1, titleDataBytes);
        rest = rest.subspan(1 + titleDataBytes);
    }
    return ReadStep::ITEM;
}

// --- The pulse reply

namespace {

constexpr size_t WORD_BYTES = 4;
// A notification's first word: how many words follow it, its index, a flag and its version.
constexpr uint32_t NOTIFICATION_WORD_COUNT_MASK = 0x3;
constexpr uint32_t NOTIFICATION_INDEX_SHIFT = 2;
constexpr uint32_t NOTIFICATION_INDEX_MASK = 0x1F;
constexpr uint32_t NOTIFICATION_VERSION_SHIFT = 8;
constexpr uint32_t NOTIFICATION_FLAG = 0x80;

}  // namespace

PulseReplyReader::PulseReplyReader(std::span<const std::byte> body) : rest(body) {}

bool PulseReplyReader::ReadProcessedSequenceNumber(uint32_t *sequenceNumber)
{
    if (rest.size() < WORD_BYTES)
        return false;
    *sequenceNumber = ReadLittleEndian32(rest);
    rest = rest.subspan(WORD_BYTES);
    return true;
}

ReadStep PulseReplyReader::ReadUser(uint64_t *userId)
{
    if (rest.empty())
        return ReadStep::END;
    if (rest.size() < USER_ID_BYTES)
        return ReadStep::MALFORMED;
    *userId = ReadLittleEndian64(rest);
    rest = rest.subspan(USER_ID_BYTES);
    return ReadStep::ITEM;
}

ReadStep PulseReplyReader::ReadNotification(Notification *notification)
{
    // A list without its closing zero word is cut short.
    if (rest.size() < WORD_BYTES)
        return ReadStep::MALFORMED;
    uint32_t first = ReadLittleEndian32(rest);
    rest = rest.subspan(WORD_BYTES);
    if (first == 0)
        return ReadStep::END;
    uint32_t wordCount = first & NOTIFICATION_WORD_COUNT_MASK;
    uint32_t index = (first >> NOTIFICATION_INDEX_SHIFT) & NOTIFICATION_INDEX_MASK;
    if (rest.size() < wordCount * WORD_BYTES)
        return ReadStep::MALFORMED;
    *notification = Notification{};
    notification->index = static_cast<uint8_t>(index);
    notification->flag = (first & NOTIFICATION_FLAG) != 0;
    notification->version = first >> NOTIFICATION_VERSION_SHIFT;
    notification->wordCount = static_cast<uint8_t>(wordCount);
    for (uint32_t word = 0; word < wordCount; word++)
        notification->words[word] = ReadLittleEndian32(rest.subspan(word * WORD_BYTES));
    rest = rest.subspan(wordCount * WORD_BYTES);
    return ReadStep::ITEM;
}

// --- The change of users and the port-filter test

Result BuildUserChangeMessage(const UserSlots &userSlots, uint64_t requestTime, std::span<const std::byte> apRequest, std::span<std::byte> output,
                              size_t *size)
{
    if (apRequest.empty() || apRequest.size() > MAXIMUM_MESSAGE_BODY_BYTES - userSlots.size() - REQUEST_TIME_BYTES)
        return Result::INVALID_PARAMETER;
    Result begun = BeginMessage(MESSAGE_USER_CHANGE, userSlots.size() + REQUEST_TIME_BYTES + apRequest.size(), output, size);
    if (begun != Result::SUCCESS)
        return begun;
    std::span<std::byte> body = output.subspan(MESSAGE_HEADER_BYTES);
    std::copy(userSlots.begin(), userSlots.end(), body.begin());
    WriteLittleEndian64(body.subspan(userSlots.size()), requestTime);
    std::copy(apRequest.begin(), apRequest.end(), body.begin() + userSlots.size() + REQUEST_TIME_BYTES);
    return Result::SUCCESS;
}

Result ParseUserChangeReply(const ControlMessage &message, uint64_t *requestTime)
{
    if (message.type != MESSAGE_USER_CHANGE_REPLY)
        return Result::UNEXPECTED_MESSAGE;
    if (message.body.size() != REQUEST_TIME_BYTES)
        return Result::MALFORMED;
    *requestTime = ReadLittleEndian64(message.body);
    return Result::SUCCESS;
}

Result BuildPortFilterTest(std::span<std::byte> output, size_t *size)
{
    return BeginMessage(MESSAGE_PORT_FILTER_TEST, 0, output, size);
}

// --- The NAT type test

const char *DescribeNATVerdict(NATVerdict verdict)
{
    switch (verdict) {
    case NATVerdict::OPEN:
        return "open";
    case NATVerdict::MODERATE:
        return "moderate";
    case NATVerdict::STRICT:
        return "strict";
    case NATVerdict::SEND_TEST:
        return "undecided";
    }
    return "unknown";
}

NATVerdict EvaluateNATType(const NATObservations &observations)
{
    if (observations.publicAddressIsLocal || observations.portMappingActive)
        return NATVerdict::OPEN;
    if (!observations.secondGatewayAvailable || observations.secondExchangeFailed)
        return NATVerdict::OPEN;
    // A NAT that gives each destination its own port.
    if (observations.firstPublicPort != observations.secondPublicPort)
        return NATVerdict::STRICT;
    if (observations.testReplyReceived)
        return NATVerdict::OPEN;
    if (observations.testsSent >= PORT_FILTER_TEST_COUNT)
        return NATVerdict::MODERATE;
    return NATVerdict::SEND_TEST;
}

}  // namespace xodk::online::gateway
