// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The two directions between an IPv4 packet of a socket and a packet of an association
// ("online/sessions/socket_interface.h"): the IP header (RFC 791) and the UDP header (RFC 768) or TCP header
// (RFC 9293 section 3.1) read on the way out and built on the way in, with the Internet checksum of RFC 1071.

#include "online/sessions/socket_interface.h"

#include <algorithm>
#include "online/gateway/bytes.h"

namespace xodk::online::sessions {

using gateway::ReadBigEndian16;
using gateway::ReadBigEndian32;
using gateway::WriteBigEndian16;
using gateway::WriteBigEndian32;

namespace {

// The IP header's fields, by their place in it.
constexpr size_t IP_VERSION_AND_LENGTH = 0;
constexpr size_t IP_TOTAL_LENGTH = 2;
constexpr size_t IP_IDENTIFICATION = 4;
constexpr size_t IP_FRAGMENT = 6;
constexpr size_t IP_TIME_TO_LIVE = 8;
constexpr size_t IP_PROTOCOL = 9;
constexpr size_t IP_CHECKSUM = 10;
constexpr size_t IP_SOURCE = 12;
constexpr size_t IP_DESTINATION = 16;
// Version 4 and a header of five 32-bit words: one without options.
constexpr std::byte IP_PLAIN_HEADER{0x45};
// The "more fragments" bit and the fragment offset: either one set marks a fragment.
constexpr uint16_t IP_FRAGMENT_MASK = 0x3FFF;
constexpr std::byte IP_PROTOCOL_TCP{6};
constexpr std::byte IP_PROTOCOL_UDP{17};
// A packet never leaves the console as it is, so its hop count only has to outlast the stack's own handling.
constexpr std::byte TIME_TO_LIVE{64};

// The UDP header's length field, after the two ports; its checksum follows.
constexpr size_t UDP_LENGTH = 4;

// The TCP header's fields after the two ports.
constexpr size_t TCP_SEQUENCE = 4;
constexpr size_t TCP_ACKNOWLEDGEMENT = 8;
constexpr size_t TCP_DATA_OFFSET = 12;
constexpr size_t TCP_FLAGS = 13;
constexpr size_t TCP_WINDOW = 14;
constexpr size_t TCP_CHECKSUM = 16;

// The header's length that a TCP data offset byte names: its high four bits count 32-bit words.
size_t GetTCPHeaderBytes(uint8_t dataOffset)
{
    return static_cast<size_t>(dataOffset >> 4) * 4;
}

// Adds bytes to a ones' complement sum as 16-bit words in network order; an odd last byte counts as a word's high half.
uint32_t AddToSum(uint32_t sum, std::span<const std::byte> bytes)
{
    size_t position = 0;
    for (; position + 1 < bytes.size(); position += 2)
        sum += ReadBigEndian16(bytes.subspan(position));
    if (position < bytes.size())
        sum += static_cast<uint32_t>(bytes[position]) << 8;
    return sum;
}

// The Internet checksum of a sum: its carries folded back in, then every bit inverted.
uint16_t FinishChecksum(uint32_t sum)
{
    while ((sum >> 16) != 0)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<uint16_t>(~sum & 0xFFFF);
}

}  // namespace

// --- From a socket to an association

Result ReadSocketPacket(std::span<const std::byte> ipPacket, SocketPacket *packet)
{
    if (ipPacket.size() < IP_HEADER_BYTES || ipPacket[IP_VERSION_AND_LENGTH] != IP_PLAIN_HEADER)
        return Result::INVALID_ARGUMENT;
    size_t totalBytes = ReadBigEndian16(ipPacket.subspan(IP_TOTAL_LENGTH));
    if (totalBytes < IP_HEADER_BYTES || totalBytes > ipPacket.size())
        return Result::INVALID_ARGUMENT;
    if ((ReadBigEndian16(ipPacket.subspan(IP_FRAGMENT)) & IP_FRAGMENT_MASK) != 0)
        return Result::MESSAGE_TOO_LONG;
    std::span<const std::byte> payload = ipPacket.subspan(IP_HEADER_BYTES, totalBytes - IP_HEADER_BYTES);
    std::copy_n(ipPacket.begin() + IP_DESTINATION, packet->destination.size(), packet->destination.begin());
    gateway::PacketContent &content = packet->content;
    content = gateway::PacketContent{};

    if (ipPacket[IP_PROTOCOL] == IP_PROTOCOL_UDP) {
        if (payload.size() < UDP_HEADER_BYTES)
            return Result::INVALID_ARGUMENT;
        size_t datagramBytes = ReadBigEndian16(payload.subspan(UDP_LENGTH));
        if (datagramBytes < UDP_HEADER_BYTES || datagramBytes > payload.size())
            return Result::INVALID_ARGUMENT;
        content.transport = gateway::Transport::UDP;
        content.data = payload.subspan(UDP_HEADER_BYTES, datagramBytes - UDP_HEADER_BYTES);
    } else if (ipPacket[IP_PROTOCOL] == IP_PROTOCOL_TCP) {
        if (payload.size() < TCP_HEADER_BYTES)
            return Result::INVALID_ARGUMENT;
        uint8_t dataOffset = static_cast<uint8_t>(payload[TCP_DATA_OFFSET]);
        if (GetTCPHeaderBytes(dataOffset) < TCP_HEADER_BYTES || GetTCPHeaderBytes(dataOffset) > payload.size())
            return Result::INVALID_ARGUMENT;
        content.transport = gateway::Transport::TCP;
        content.tcp.sequenceNumber = ReadBigEndian32(payload.subspan(TCP_SEQUENCE));
        content.tcp.acknowledgementNumber = ReadBigEndian32(payload.subspan(TCP_ACKNOWLEDGEMENT));
        content.tcp.dataOffset = dataOffset;
        content.tcp.flags = static_cast<uint8_t>(payload[TCP_FLAGS]);
        content.tcp.window = ReadBigEndian16(payload.subspan(TCP_WINDOW));
        // The options stay where they are: the first bytes of what travels as the segment's data.
        content.data = payload.subspan(TCP_HEADER_BYTES);
    } else {
        return Result::INVALID_ARGUMENT;
    }
    content.sourcePort = ReadBigEndian16(payload);
    content.destinationPort = ReadBigEndian16(payload.subspan(2));
    if (content.data.size() > gateway::MAXIMUM_DATA_BYTES)
        return Result::MESSAGE_TOO_LONG;
    return Result::SUCCESS;
}

// --- From an association to a socket

bool BuildSocketPacket(const SecureAddress &source, const gateway::PacketContent &content, uint16_t identification, std::span<std::byte> output,
                       size_t *size)
{
    bool isTCP = content.transport == gateway::Transport::TCP;
    if ((!isTCP && content.transport != gateway::Transport::UDP) || !content.voice.empty() || content.data.size() > gateway::MAXIMUM_DATA_BYTES)
        return false;
    if (isTCP && (GetTCPHeaderBytes(content.tcp.dataOffset) < TCP_HEADER_BYTES ||
                  GetTCPHeaderBytes(content.tcp.dataOffset) - TCP_HEADER_BYTES > content.data.size()))
        return false;
    size_t headerBytes = isTCP ? TCP_HEADER_BYTES : UDP_HEADER_BYTES;
    size_t totalBytes = IP_HEADER_BYTES + headerBytes + content.data.size();
    if (output.size() < totalBytes)
        return false;

    std::span<std::byte> ip = output.first(IP_HEADER_BYTES);
    std::fill(ip.begin(), ip.end(), std::byte{0});
    ip[IP_VERSION_AND_LENGTH] = IP_PLAIN_HEADER;
    WriteBigEndian16(ip.subspan(IP_TOTAL_LENGTH), static_cast<uint16_t>(totalBytes));
    WriteBigEndian16(ip.subspan(IP_IDENTIFICATION), identification);
    ip[IP_TIME_TO_LIVE] = TIME_TO_LIVE;
    ip[IP_PROTOCOL] = isTCP ? IP_PROTOCOL_TCP : IP_PROTOCOL_UDP;
    std::copy(source.begin(), source.end(), ip.begin() + IP_SOURCE);
    std::copy(INTERFACE_ADDRESS.begin(), INTERFACE_ADDRESS.end(), ip.begin() + IP_DESTINATION);
    WriteBigEndian16(ip.subspan(IP_CHECKSUM), FinishChecksum(AddToSum(0, ip)));

    std::span<std::byte> transport = output.subspan(IP_HEADER_BYTES, headerBytes + content.data.size());
    std::fill_n(transport.begin(), headerBytes, std::byte{0});
    WriteBigEndian16(transport, content.sourcePort);
    WriteBigEndian16(transport.subspan(2), content.destinationPort);
    std::copy(content.data.begin(), content.data.end(), transport.begin() + headerBytes);
    if (!isTCP) {
        // The checksum field stays 0: no checksum, which a receiver over IPv4 accepts.
        WriteBigEndian16(transport.subspan(UDP_LENGTH), static_cast<uint16_t>(transport.size()));
        *size = totalBytes;
        return true;
    }
    WriteBigEndian32(transport.subspan(TCP_SEQUENCE), content.tcp.sequenceNumber);
    WriteBigEndian32(transport.subspan(TCP_ACKNOWLEDGEMENT), content.tcp.acknowledgementNumber);
    transport[TCP_DATA_OFFSET] = static_cast<std::byte>(content.tcp.dataOffset);
    transport[TCP_FLAGS] = static_cast<std::byte>(content.tcp.flags);
    WriteBigEndian16(transport.subspan(TCP_WINDOW), content.tcp.window);
    // No urgent pointer travels: its field, the header's last, stays 0. The checksum covers the two addresses, the
    // protocol and the segment's length before the segment itself.
    uint32_t sum = AddToSum(0, ip.subspan(IP_SOURCE, 8));
    sum += static_cast<uint32_t>(IP_PROTOCOL_TCP) + static_cast<uint32_t>(transport.size());
    WriteBigEndian16(transport.subspan(TCP_CHECKSUM), FinishChecksum(AddToSum(sum, transport)));
    *size = totalBytes;
    return true;
}

}  // namespace xodk::online::sessions
