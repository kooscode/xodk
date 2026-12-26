// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The services behind the simulated gateway (simulated_presence.h).

#include "simulated_presence.h"

#include <algorithm>
#include <cstring>
#include "online/byte_fields.h"

namespace simulated {

namespace {

using namespace xodk::online::services;

std::string ToText(std::span<const std::byte> bytes)
{
    return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
}

void Append(Bytes *bytes, std::string_view text)
{
    for (char character : text)
        bytes->push_back(static_cast<std::byte>(character));
}

bool IsZero(std::span<const std::byte> bytes)
{
    return std::ranges::all_of(bytes, [](std::byte value) {
        return value == std::byte{0};
    });
}

template <typename Value>
void AppendLittleEndian(Bytes *bytes, Value value)
{
    size_t offset = bytes->size();
    bytes->resize(offset + sizeof(Value));
    WriteLittleEndian<Value>(*bytes, offset, value);
}

}  // namespace

// --- The connections' other end

void TunnelServer::SendSegment(const Connection &connection, uint32_t sequenceNumber, uint8_t flags, std::span<const std::byte> data, bool withOption)
{
    Bytes carried;
    if (withOption) {
        carried = {std::byte{2}, std::byte{4}, static_cast<std::byte>(segmentSize >> 8), static_cast<std::byte>(segmentSize & 0xFF)};
    }
    carried.insert(carried.end(), data.begin(), data.end());
    gateway::PacketContent content;
    content.transport = gateway::Transport::TCP;
    content.sourcePort = connection.servicePort;
    content.destinationPort = connection.consolePort;
    content.tcp.sequenceNumber = sequenceNumber;
    content.tcp.acknowledgementNumber = connection.receiveNext;
    content.tcp.dataOffset = withOption ? TCP_OFFSET_WITH_SEGMENT_SIZE : TCP_OFFSET_PLAIN;
    content.tcp.flags = flags;
    content.tcp.window = window;
    content.data = carried;
    send(content);
}

// The request is whole when its head has ended and its Content-Length of body has come.
bool TunnelServer::TakeRequest(Connection *connection)
{
    std::string text = ToText(connection->received);
    size_t headEnd = text.find("\r\n\r\n");
    if (headEnd == std::string::npos)
        return false;
    SeenCall request;
    request.port = connection->servicePort;
    size_t position = 0;
    size_t contentLength = 0;
    while (position < headEnd) {
        size_t lineEnd = text.find("\r\n", position);
        std::string line = text.substr(position, lineEnd - position);
        if (position == 0)
            request.requestLine = line;
        else
            request.headers.push_back(line);
        if (line.starts_with("Content-Length: "))
            contentLength = std::stoul(line.substr(16));
        position = lineEnd + 2;
    }
    if (connection->received.size() < headEnd + 4 + contentLength)
        return false;
    request.body.assign(connection->received.begin() + static_cast<ptrdiff_t>(headEnd + 4), connection->received.end());
    requests.push_back(request);
    if (answer)
        connection->reply = answer(request);
    return true;
}

// Sends the reply from a sequence number on, in segments, the last with the FIN when the service closes.
void TunnelServer::SendReply(Connection *connection, uint32_t fromSequenceNumber, bool first)
{
    struct Piece {
        uint32_t sequenceNumber;
        uint8_t flags;
        size_t offset;
        size_t count;
    };
    std::vector<Piece> pieces;
    size_t offset = fromSequenceNumber - connection->sendBase;
    while (offset < connection->reply.size()) {
        size_t count = std::min<size_t>(segmentSize, connection->reply.size() - offset);
        bool last = offset + count == connection->reply.size();
        uint8_t flags = TCP_FLAG_ACK;
        if (last)
            flags |= TCP_FLAG_PSH;
        if (last && closeAfterReply) {
            flags |= TCP_FLAG_FIN;
            connection->finSent = true;
        }
        pieces.push_back({connection->sendBase + static_cast<uint32_t>(offset), flags, offset, count});
        offset += count;
    }
    if (pieces.empty() && closeAfterReply && fromSequenceNumber == connection->sendBase + connection->reply.size()) {
        pieces.push_back({fromSequenceNumber, static_cast<uint8_t>(TCP_FLAG_ACK | TCP_FLAG_FIN), connection->reply.size(), 0});
        connection->finSent = true;
    }
    if (reverseReplySegments && first)
        std::reverse(pieces.begin(), pieces.end());
    int number = 0;
    for (const Piece &piece : pieces) {
        number++;
        if (first && number == lostReplySegment && !connection->lostOnce) {
            connection->lostOnce = true;
            continue;
        }
        SendSegment(*connection, piece.sequenceNumber, piece.flags, std::span(connection->reply).subspan(piece.offset, piece.count));
    }
}

bool TunnelServer::Handle(const gateway::PacketContent &segment)
{
    if (segment.transport != gateway::Transport::TCP)
        return false;
    SeenSegment record;
    record.sourcePort = segment.sourcePort;
    record.destinationPort = segment.destinationPort;
    record.sequenceNumber = segment.tcp.sequenceNumber;
    record.acknowledgementNumber = segment.tcp.acknowledgementNumber;
    record.dataOffset = segment.tcp.dataOffset;
    record.flags = segment.tcp.flags;
    record.window = segment.tcp.window;
    record.data.assign(segment.data.begin(), segment.data.end());
    bool carriesData = (segment.tcp.flags & TCP_FLAG_SYN) == 0 && !segment.data.empty();
    if (carriesData && ignoredDataSegments > 0) {
        ignoredDataSegments--;
        return true;
    }
    if ((segment.tcp.flags & TCP_FLAG_FIN) != 0 && ignoreCloses)
        return true;
    segments.push_back(record);
    if (silent)
        return true;

    uint8_t flags = segment.tcp.flags;
    if ((flags & TCP_FLAG_SYN) != 0) {
        if (ignoredSynchronizes > 0) {
            ignoredSynchronizes--;
            return true;
        }
        Connection &connection = connections[segment.sourcePort];
        if (connection.consolePort == 0 || connection.initialSequenceNumber != segment.tcp.sequenceNumber) {
            connection = Connection{};
            connection.consolePort = segment.sourcePort;
            connection.servicePort = segment.destinationPort;
            connection.initialSequenceNumber = segment.tcp.sequenceNumber;
            connection.receiveNext = segment.tcp.sequenceNumber + 1;
            connection.sendBase = nextInitialSequenceNumber + 1;
            connection.acknowledged = connection.sendBase;
            nextInitialSequenceNumber += 0x01000000;
        }
        if (refuseConnections) {
            SendSegment(connection, 0, TCP_FLAG_RST | TCP_FLAG_ACK, {});
            connections.erase(segment.sourcePort);
            return true;
        }
        SendSegment(connection, connection.sendBase - 1, TCP_FLAG_SYN | TCP_FLAG_ACK, {}, nameSegmentSize);
        return true;
    }
    auto found = connections.find(segment.sourcePort);
    if (found == connections.end())
        return true;
    Connection &connection = found->second;
    if ((flags & TCP_FLAG_RST) != 0) {
        resetsSeen++;
        connections.erase(found);
        return true;
    }
    if ((flags & TCP_FLAG_ACK) != 0 && static_cast<int32_t>(segment.tcp.acknowledgementNumber - connection.acknowledged) > 0)
        connection.acknowledged = segment.tcp.acknowledgementNumber;

    bool closes = (flags & TCP_FLAG_FIN) != 0;
    bool inOrder = segment.tcp.sequenceNumber == connection.receiveNext;
    if (inOrder && !segment.data.empty()) {
        connection.received.insert(connection.received.end(), segment.data.begin(), segment.data.end());
        connection.receiveNext += static_cast<uint32_t>(segment.data.size());
    }
    if (inOrder && closes && !connection.consoleClosed) {
        connection.receiveNext++;
        connection.consoleClosed = true;
    }
    if (!connection.answered && TakeRequest(&connection)) {
        connection.answered = true;
        if (resetAfterRequest) {
            SendSegment(connection, connection.sendBase, TCP_FLAG_RST | TCP_FLAG_ACK, {});
            connections.erase(found);
            return true;
        }
        if (closeWithoutReply) {
            connection.reply.clear();
            connection.finSent = true;
            SendSegment(connection, connection.sendBase, TCP_FLAG_ACK | TCP_FLAG_FIN, {});
            return true;
        }
        SendReply(&connection, connection.sendBase, true);
        return true;
    }
    if (!segment.data.empty() || closes) {
        // The console's close is answered with the service's own when that has not gone out.
        uint32_t end = connection.sendBase + static_cast<uint32_t>(connection.reply.size());
        if (closes && connection.answered && !connection.finSent) {
            connection.finSent = true;
            SendSegment(connection, end, TCP_FLAG_ACK | TCP_FLAG_FIN, {});
        } else {
            SendSegment(connection, end + (connection.finSent ? 1 : 0), TCP_FLAG_ACK, {});
        }
        return true;
    }
    // An acknowledgement that stops short of what was sent asks for the rest again.
    uint32_t end = connection.sendBase + static_cast<uint32_t>(connection.reply.size());
    if (connection.answered && static_cast<int32_t>(end - segment.tcp.acknowledgementNumber) > 0)
        SendReply(&connection, segment.tcp.acknowledgementNumber, false);
    return true;
}

void TunnelServer::Retransmit()
{
    for (auto &[port, connection] : connections) {
        if (connection.answered)
            SendReply(&connection, connection.acknowledged, false);
    }
}

// --- HTTP replies

Bytes MakeReply(uint32_t status, const Bytes &body, const std::vector<std::string> &extraHeaders, bool withContentLength)
{
    Bytes reply;
    Append(&reply, "HTTP/1.0 " + std::to_string(status) + (status == 200 ? " OK" : " Error") + "\r\n");
    if (withContentLength)
        Append(&reply, "Content-Length: " + std::to_string(body.size()) + "\r\n");
    for (const std::string &header : extraHeaders)
        Append(&reply, header + "\r\n");
    Append(&reply, "\r\n");
    reply.insert(reply.end(), body.begin(), body.end());
    return reply;
}

// --- The presence service

Bytes PresenceService::MakeRecord(uint32_t requestNumber, const ServiceUser &user, bool withFriends, bool withMutedUsers, uint32_t type,
                                  size_t padding)
{
    Bytes body;
    AppendLittleEndian<uint32_t>(&body, user.code);
    AppendLittleEndian<uint32_t>(&body, user.friendsVersion);
    AppendLittleEndian<uint16_t>(&body, static_cast<uint16_t>(user.friends.size()));
    AppendLittleEndian<uint32_t>(&body, user.muteVersion);
    AppendLittleEndian<uint16_t>(&body, static_cast<uint16_t>(user.mutedUsers.size()));
    if (withFriends) {
        for (const presence::Friend &entry : user.friends) {
            size_t gamertagBytes = std::strlen(entry.gamertag.data());
            AppendLittleEndian<uint64_t>(&body, entry.userId);
            AppendLittleEndian<uint16_t>(&body, static_cast<uint16_t>(gamertagBytes));
            body.push_back(static_cast<std::byte>(entry.status));
            Append(&body, std::string_view(entry.gamertag.data(), gamertagBytes));
        }
    }
    if (withMutedUsers) {
        for (uint64_t muted : user.mutedUsers)
            AppendLittleEndian<uint64_t>(&body, muted);
    }
    body.resize(body.size() + padding, std::byte{0});
    Bytes record(presence::MESSAGE_HEADER_BYTES);
    presence::MessageHeader header;
    header.type = type;
    header.bodyBytes = static_cast<uint32_t>(body.size());
    header.requestNumber = requestNumber;
    presence::WriteMessageHeader(header, record);
    record.insert(record.end(), body.begin(), body.end());
    return record;
}

// Answers a message that is no alive record: a dequeue with the items of its queue, anything else with a status.
Bytes PresenceService::AnswerMessage(const SeenCall &request, const presence::MessageHeader &header)
{
    SeenMessage message;
    message.path = request.requestLine.substr(5, request.requestLine.find(' ', 5) - 5);
    message.header = header;
    message.whole = request.body;
    messages.push_back(message);
    if (header.type != 8 || request.body.size() < 0x34)
        return MakeReply(changeStatus, {}, changeHeaders);
    uint64_t userId = ReadLittleEndian<uint64_t>(request.body, 0x20);
    uint16_t queue = ReadLittleEndian<uint16_t>(request.body, 0x28);
    std::vector<Bytes> items;
    items.swap(queues[{userId, queue}]);
    const Bytes &words = notificationWords[userId];
    Bytes body;
    AppendLittleEndian<uint64_t>(&body, userId);
    AppendLittleEndian<uint16_t>(&body, queue);
    AppendLittleEndian<uint32_t>(&body, dequeueCode);
    body.resize(body.size() + 6, std::byte{0xEE});
    AppendLittleEndian<uint16_t>(&body, static_cast<uint16_t>(items.size()));
    body.resize(body.size() + 4, std::byte{0xEE});
    AppendLittleEndian<uint32_t>(&body, static_cast<uint32_t>(words.size() / 4));
    body.insert(body.end(), words.begin(), words.end());
    uint32_t itemId = 0x1000;
    for (const Bytes &item : items) {
        AppendLittleEndian<uint32_t>(&body, itemId++);
        AppendLittleEndian<uint16_t>(&body, static_cast<uint16_t>(item.size()));
        body.insert(body.end(), item.begin(), item.end());
    }
    Bytes reply(presence::MESSAGE_HEADER_BYTES);
    presence::MessageHeader replyHeader;
    replyHeader.type = 0x80000008;
    replyHeader.bodyBytes = static_cast<uint32_t>(body.size());
    replyHeader.requestNumber = header.requestNumber;
    presence::WriteMessageHeader(replyHeader, reply);
    reply.insert(reply.end(), body.begin(), body.end());
    if (alterDequeue)
        alterDequeue(&reply);
    return MakeReply(status, reply, extraHeaders);
}

Bytes PresenceService::Answer(const SeenCall &request)
{
    requestCount++;
    std::vector<Bytes> records;
    std::span<const std::byte> rest = request.body;
    presence::MessageHeader header;
    if (presence::ReadMessageHeader(rest, &header) && header.type != presence::MESSAGE_ALIVE)
        return AnswerMessage(request, header);
    while (presence::ReadMessageHeader(rest, &header) && header.bodyBytes <= rest.size() - presence::MESSAGE_HEADER_BYTES) {
        std::span<const std::byte> message = rest.first(presence::MESSAGE_HEADER_BYTES + header.bodyBytes);
        rest = rest.subspan(message.size());
        if (header.type != presence::MESSAGE_ALIVE || message.size() < presence::ALIVE_FIXED_BYTES)
            continue;
        SeenAlive alive;
        alive.header = header;
        alive.userId = ReadLittleEndian<uint64_t>(message, 0x20);
        alive.gamertagBytes = ReadLittleEndian<uint16_t>(message, 0x28);
        alive.consoleAddress.assign(message.begin() + 0x2A, message.begin() + 0x4E);
        alive.sessionId.assign(message.begin() + 0x4E, message.begin() + 0x56);
        alive.sessionKey.assign(message.begin() + 0x56, message.begin() + 0x66);
        alive.friendsVersion = ReadLittleEndian<uint32_t>(message, 0x66);
        alive.muteVersion = ReadLittleEndian<uint32_t>(message, 0x6A);
        alive.titleId = ReadLittleEndian<uint32_t>(message, 0x76);
        alive.gamertag = ToText(message.subspan(presence::ALIVE_FIXED_BYTES));
        alive.zeroesAreZero = IsZero(message.subspan(0x6E, 8)) && IsZero(message.subspan(0x7A, 30));
        alive.whole.assign(message.begin(), message.end());
        seen.push_back(alive);
        auto known = users.find(alive.userId);
        ServiceUser unknown;
        unknown.code = 0x80151006;
        ServiceUser user = known != users.end() ? known->second : unknown;
        records.push_back(MakeRecord(header.requestNumber, user, user.friendsVersion != alive.friendsVersion, user.muteVersion != alive.muteVersion, recordType,
                                     recordPadding));
    }
    if (reverseRecords)
        std::reverse(records.begin(), records.end());
    Bytes body;
    for (const Bytes &record : records)
        body.insert(body.end(), record.begin(), record.end());
    if (alterBody)
        alterBody(&body);
    return MakeReply(status, body, extraHeaders, withContentLength);
}

}  // namespace simulated
