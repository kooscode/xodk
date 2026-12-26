// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The second console of "simulated_console.h". Every offset here is written out from the message formats; nothing is
// taken from the SDK's session code.

#include "simulated_console.h"

#include <algorithm>
#include <cstring>
#include "online/byte_fields.h"

namespace simulated {

namespace {

using xodk::crypto::cipher::BlockCipher;

constexpr size_t MARKER = 4;  // a key-exchange datagram's four zero bytes; the offsets below count from the entry
constexpr size_t EXCHANGE_DATAGRAM = 156;

uint16_t ReadWord(std::span<const std::byte> bytes, size_t offset)
{
    return ReadLittleEndian<uint16_t>(bytes, offset);
}

Bytes Slice(std::span<const std::byte> bytes, size_t offset, size_t count)
{
    return Bytes(bytes.begin() + offset, bytes.begin() + offset + count);
}

}  // namespace

SimulatedConsole::SimulatedConsole(const logon::IPv4Address &localAddress, const logon::Endpoint &publicEndpoint,
                                   const std::array<std::byte, 6> &ethernetAddress, uint8_t identificationBase)
    : publicEndpoint(publicEndpoint)
{
    std::memcpy(address.data(), localAddress.data(), 4);
    std::memcpy(address.data() + 4, publicEndpoint.address.data(), 4);
    address[8] = static_cast<std::byte>(publicEndpoint.port >> 8);
    address[9] = static_cast<std::byte>(publicEndpoint.port & 0xFF);
    std::memcpy(address.data() + 10, ethernetAddress.data(), 6);
    for (size_t index = 0; index < 20; index++)
        address[16 + index] = static_cast<std::byte>(identificationBase + index);
}

// The session's two keys: HMAC-SHA1 under the session key over the id and the key, and again with 1 added to the id's
// first byte; 16 bytes of the first value, then its last 4 and the second value, with DES parity.
void SimulatedConsole::SetSession(std::span<const std::byte, 8> id, std::span<const std::byte, 16> key)
{
    std::copy(id.begin(), id.end(), sessionId.begin());
    Bytes message(id.begin(), id.end());
    message.insert(message.end(), key.begin(), key.end());
    xodk::crypto::hash::SHA1Digest first = xodk::crypto::hash::ComputeHMACSHA1(key, message);
    message[0] = static_cast<std::byte>(std::to_integer<uint8_t>(message[0]) + 1);
    xodk::crypto::hash::SHA1Digest second = xodk::crypto::hash::ComputeHMACSHA1(key, message);
    std::copy_n(first.begin(), 16, authenticationKey.begin());
    std::copy_n(first.begin() + 16, 4, cipherKey.begin());
    std::copy_n(second.begin(), 20, cipherKey.begin() + 4);
    xodk::crypto::cipher::SetDESOddParity(cipherKey);
}

// The first 12 bytes of HMAC-SHA1 under the session's authentication key over two runs of bytes.
Bytes SimulatedConsole::ComputeTag(std::span<const std::byte> first, std::span<const std::byte> second) const
{
    Bytes message(first.begin(), first.end());
    message.insert(message.end(), second.begin(), second.end());
    xodk::crypto::hash::SHA1Digest digest = xodk::crypto::hash::ComputeHMACSHA1(authenticationKey, message);
    return Bytes(digest.begin(), digest.begin() + 12);
}

// --- The key exchange

void SimulatedConsole::SendExchange(uint16_t type, const logon::Endpoint &to)
{
    Bytes datagram(EXCHANGE_DATAGRAM, std::byte{0});
    std::span<std::byte> entry = std::span(datagram).subspan(MARKER, 128);
    WriteLittleEndian<uint16_t>(entry, 0x00, type);
    WriteLittleEndian<uint16_t>(entry, 0x02, 128);
    std::memcpy(entry.data() + 0x08, sessionId.data(), 8);
    const gateway::SecurityIndex &initiatorIndex = isInitiator ? ownIndex : peerIndex;
    std::memcpy(entry.data() + 0x10, initiatorIndex.data(), 4);
    if (type == 0x5801)
        std::memcpy(entry.data() + 0x14, ownIndex.data(), 4);
    std::memcpy(entry.data() + 0x18, initiatorNonce.data(), 8);
    if (type == 0x5801)
        std::memcpy(entry.data() + 0x20, responderNonce.data(), 8);
    WriteLittleEndian<uint64_t>(entry, 0x28, messageTime++);
    counter++;
    for (size_t index = 0; index < 8; index++)
        entry[0x30 + index] = static_cast<std::byte>(0x90 + counter * 8 + index);
    Bytes addresses(72);
    const std::array<std::byte, 36> &first = isInitiator ? address : peerAddress;
    const std::array<std::byte, 36> &second = isInitiator ? peerAddress : address;
    std::memcpy(addresses.data(), first.data(), 36);
    std::memcpy(addresses.data() + 36, second.data(), 36);
    if (wrongPeerAddress && type == 0x5801)
        addresses[0] ^= std::byte{0x01};
    static_cast<void>(xodk::crypto::cipher::EncryptBlocks(BlockCipher::TRIPLE_DES, cipherKey, entry.subspan(0x30, 8), addresses, entry.subspan(0x38, 72)));
    std::span<std::byte> authentication = std::span(datagram).subspan(MARKER + 128);
    WriteLittleEndian<uint16_t>(authentication, 0, 0x5881);
    WriteLittleEndian<uint16_t>(authentication, 2, 24);
    xodk::crypto::hash::SHA1Digest digest = xodk::crypto::hash::ComputeHMACSHA1(authenticationKey, entry);
    std::copy(digest.begin(), digest.end(), authentication.begin() + 4);
    if (corruptTag)
        authentication[10] ^= std::byte{0x80};
    outbox.push_back(Outgoing{to, datagram});
}

void SimulatedConsole::StartExchange(std::span<const std::byte, 36> peer, const logon::Endpoint &to)
{
    std::copy(peer.begin(), peer.end(), peerAddress.begin());
    isInitiator = true;
    established = false;
    for (size_t index = 0; index < 8; index++)
        initiatorNonce[index] = static_cast<std::byte>(0x31 + index + counter);
    peerEndpoint = to;
    SendExchange(0x5800, to);
}

void SimulatedConsole::RepeatExchange()
{
    SendExchange(isInitiator ? 0x5800 : 0x5801, peerEndpoint);
}

void SimulatedConsole::AnswerWithNewNonce()
{
    for (size_t index = 0; index < 8; index++)
        responderNonce[index] = static_cast<std::byte>(0xD1 + index + counter);
    DeriveKeys();
    SendExchange(0x5801, peerEndpoint);
}

// The association's keys: five HMAC-SHA1 values under the session's authentication key over the initiator's address,
// the responder's and both nonces.
void SimulatedConsole::DeriveKeys()
{
    Bytes secret(72);
    const std::array<std::byte, 36> &first = isInitiator ? address : peerAddress;
    const std::array<std::byte, 36> &second = isInitiator ? peerAddress : address;
    std::memcpy(secret.data(), first.data(), 36);
    std::memcpy(secret.data() + 36, second.data(), 36);
    static_cast<void>(gateway::DeriveSessionKeys(authenticationKey, secret, initiatorNonce, responderNonce, &keys));
    window = gateway::ReplayWindow{};
    nextSequenceNumber = 1;
    established = true;
}

void SimulatedConsole::HandleExchange(std::span<const std::byte> datagram, const logon::Endpoint &from)
{
    if (datagram.size() != EXCHANGE_DATAGRAM) {
        refusedMessages++;
        return;
    }
    std::span<const std::byte> entry = datagram.subspan(MARKER, 128);
    std::span<const std::byte> authentication = datagram.subspan(MARKER + 128);
    uint16_t type = ReadWord(entry, 0);
    xodk::crypto::hash::SHA1Digest digest = xodk::crypto::hash::ComputeHMACSHA1(authenticationKey, entry);
    Bytes addresses(72);
    bool valid = ReadWord(entry, 2) == 128 && std::memcmp(entry.data() + 0x08, sessionId.data(), 8) == 0 && ReadWord(authentication, 0) == 0x5881 &&
                 ReadWord(authentication, 2) == 24 && std::memcmp(authentication.data() + 4, digest.data(), 20) == 0 &&
                 xodk::crypto::cipher::DecryptBlocks(BlockCipher::TRIPLE_DES, cipherKey, entry.subspan(0x30, 8), entry.subspan(0x38, 72), addresses);
    if (type == 0x5800) {
        valid = valid && std::memcmp(addresses.data() + 36, address.data(), 36) == 0;
        if (!valid) {
            refusedMessages++;
            return;
        }
        initiatorMessages++;
        messageTimes.push_back(ReadLittleEndian<uint64_t>(entry, 0x28));
        vectors.push_back(Slice(entry, 0x30, 8));
        peerEndpoint = from;
        if (silent)
            return;
        // The same nonce again: the answer once more. Another one: a new association.
        bool repeated = established && !isInitiator && std::memcmp(entry.data() + 0x18, initiatorNonce.data(), 8) == 0;
        if (!repeated) {
            isInitiator = false;
            std::memcpy(peerIndex.data(), entry.data() + 0x10, 4);
            std::memcpy(initiatorNonce.data(), entry.data() + 0x18, 8);
            std::memcpy(peerAddress.data(), addresses.data(), 36);
            for (size_t index = 0; index < 8; index++)
                responderNonce[index] = static_cast<std::byte>(0x61 + index + counter);
            DeriveKeys();
        }
        SendExchange(0x5801, from);
        return;
    }
    valid = valid && type == 0x5801 && isInitiator && std::memcmp(entry.data() + 0x10, ownIndex.data(), 4) == 0 &&
            std::memcmp(entry.data() + 0x18, initiatorNonce.data(), 8) == 0 && std::memcmp(addresses.data(), address.data(), 36) == 0;
    if (!valid) {
        refusedMessages++;
        return;
    }
    responderMessages++;
    messageTimes.push_back(ReadLittleEndian<uint64_t>(entry, 0x28));
    vectors.push_back(Slice(entry, 0x30, 8));
    std::memcpy(peerIndex.data(), entry.data() + 0x14, 4);
    std::memcpy(responderNonce.data(), entry.data() + 0x20, 8);
    std::memcpy(peerAddress.data(), addresses.data() + 36, 36);
    peerEndpoint = from;
    DeriveKeys();
    SendPulse();
}

// --- Packets

void SimulatedConsole::Seal(const gateway::PacketContent &content)
{
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> packet;
    size_t size = 0;
    const gateway::DirectionKeys &outgoing = isInitiator ? keys.initiatorToResponder : keys.responderToInitiator;
    if (gateway::SealPacket(outgoing, BlockCipher::DES, peerIndex, nextSequenceNumber, content, packet, &size) != gateway::Result::SUCCESS)
        return;
    nextSequenceNumber++;
    outbox.push_back(Outgoing{peerEndpoint, Bytes(packet.begin(), packet.begin() + size)});
}

void SimulatedConsole::SendData(uint16_t sourcePort, uint16_t destinationPort, std::span<const std::byte> data)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::UDP;
    content.sourcePort = sourcePort;
    content.destinationPort = destinationPort;
    content.data = data;
    Seal(content);
}

void SimulatedConsole::SendPulse()
{
    // A message of type 0x5301 with no body.
    const std::array<std::byte, 4> pulse = {std::byte{0x01}, std::byte{0x53}, std::byte{0x04}, std::byte{0x00}};
    gateway::PacketContent content;
    content.data = pulse;
    Seal(content);
}

void SimulatedConsole::SendDelete(uint32_t reason)
{
    // A message of type 0x5300 whose body is the reason.
    std::array<std::byte, 8> message = {std::byte{0x00}, std::byte{0x53}, std::byte{0x08}, std::byte{0x00}};
    WriteLittleEndian<uint32_t>(message, 4, reason);
    gateway::PacketContent content;
    content.data = message;
    Seal(content);
}

void SimulatedConsole::HandlePacket(std::span<const std::byte> datagram, const logon::Endpoint &from)
{
    std::array<std::byte, gateway::MAXIMUM_DATA_BYTES> plain;
    gateway::OpenedPacket packet;
    const gateway::DirectionKeys &incoming = isInitiator ? keys.responderToInitiator : keys.initiatorToResponder;
    bool isOwn = established && std::memcmp(datagram.data() + 1, ownIndex.data() + 1, 3) == 0;
    if (!isOwn || gateway::OpenPacket(incoming, BlockCipher::DES, &window, datagram, plain, &packet) != gateway::Result::SUCCESS) {
        refusedPackets++;
        return;
    }
    peerEndpoint = from;
    lastSequenceNumber = packet.sequenceNumber;
    std::span<const std::byte> data = packet.content.data;
    if (packet.content.transport != gateway::Transport::INTERNAL) {
        received.emplace_back(data.begin(), data.end());
        return;
    }
    if (data.size() >= 4 && ReadWord(data, 0) == 0x5301)
        pulses++;
    if (data.size() == 8 && ReadWord(data, 0) == 0x5300)
        deleteReasons.push_back(ReadLittleEndian<uint32_t>(data, 4));
}

// --- NAT opening

void SimulatedConsole::HandleForwardedMessage(std::span<const std::byte> body)
{
    if (body.size() < 20 + 46 || std::memcmp(body.data(), address.data() + 16, 20) != 0)
        return;
    std::span<const std::byte> entry = body.subspan(20);
    Bytes tag = ComputeTag(entry.first(0x22), entry.subspan(0x2E));
    if (ReadWord(entry, 0) != 0x5804 || std::memcmp(entry.data() + 0x08, sessionId.data(), 8) != 0 || std::memcmp(entry.data() + 0x22, tag.data(), 12) != 0)
        return;
    natRequests++;
    if (silent)
        return;
    // The entry goes back as a reply, straight to the public address it names.
    Bytes datagram(MARKER, std::byte{0});
    datagram.insert(datagram.end(), entry.begin(), entry.begin() + 46);
    std::span<std::byte> reply = std::span(datagram).subspan(MARKER);
    WriteLittleEndian<uint16_t>(reply, 0, 0x5805);
    WriteLittleEndian<uint16_t>(reply, 4, 0);
    Bytes replyTag = ComputeTag(reply.first(0x22), {});
    std::copy(replyTag.begin(), replyTag.end(), reply.begin() + 0x22);
    logon::Endpoint to;
    std::memcpy(to.address.data(), entry.data() + 0x1C, 4);
    to.port = static_cast<uint16_t>(std::to_integer<uint16_t>(entry[0x20]) << 8 | std::to_integer<uint16_t>(entry[0x21]));
    outbox.push_back(Outgoing{to, datagram});
}

// --- Quality probes

void SimulatedConsole::SendProbePacket(std::span<const std::byte, 36> targetAddress, const logon::Endpoint &to, uint8_t probeNumber, uint8_t flags)
{
    Bytes datagram(MARKER + 78, std::byte{0});
    std::span<std::byte> entry = std::span(datagram).subspan(MARKER);
    WriteLittleEndian<uint16_t>(entry, 0x00, 0x5806);
    WriteLittleEndian<uint16_t>(entry, 0x02, 78);
    std::memcpy(entry.data() + 0x06, lookupId.data(), 8);
    WriteLittleEndian<uint16_t>(entry, 0x0E, 3);
    entry[0x10] = static_cast<std::byte>(probeNumber);
    entry[0x11] = static_cast<std::byte>(flags);
    std::memcpy(entry.data() + 0x12, sessionId.data(), 8);
    Bytes target(40, std::byte{0});
    std::copy(targetAddress.begin(), targetAddress.end(), target.begin());
    static_cast<void>(xodk::crypto::cipher::EncryptBlocks(BlockCipher::TRIPLE_DES, cipherKey, lookupId, target, entry.subspan(0x1A, 40)));
    Bytes tag = ComputeTag(entry.first(0x42), {});
    std::copy(tag.begin(), tag.end(), entry.begin() + 0x42);
    outbox.push_back(Outgoing{to, datagram});
}

void SimulatedConsole::SendProbe(std::span<const std::byte, 36> targetAddress, const logon::Endpoint &to, uint8_t probeNumber, bool dataRequest)
{
    if (dataRequest) {
        SendProbePacket(targetAddress, to, probeNumber, 2);
        return;
    }
    SendProbePacket(targetAddress, to, probeNumber, 0);
    SendProbePacket(targetAddress, to, probeNumber, 1);
}

// A probe for this console's session: answered like a listener that holds each probe a fixed time.
void SimulatedConsole::HandleProbe(std::span<const std::byte> entry, const logon::Endpoint &from)
{
    if (entry.size() < 78)
        return;
    Bytes tag = ComputeTag(entry.first(0x42), entry.subspan(0x4E));
    Bytes target(40);
    bool valid = std::memcmp(entry.data() + 0x12, sessionId.data(), 8) == 0 && std::memcmp(entry.data() + 0x42, tag.data(), 12) == 0 &&
                 xodk::crypto::cipher::DecryptBlocks(BlockCipher::TRIPLE_DES, cipherKey, entry.subspan(0x06, 8), entry.subspan(0x1A, 40), target) &&
                 std::memcmp(target.data(), address.data(), 36) == 0 && std::all_of(target.begin() + 36, target.end(), [](std::byte value) {
                     return value == std::byte{0};
                 });
    if (!valid)
        return;
    probes++;
    uint8_t flags = std::to_integer<uint8_t>(entry[0x11]);
    if (!answerProbes || silent || flags == 0)
        return;
    auto sendReply = [&](uint8_t replyFlags, uint32_t held, uint32_t gap, std::span<const std::byte> data) {
        size_t padded = (data.size() + 7) / 8 * 8;
        Bytes datagram(MARKER + 39 + padded, std::byte{0});
        std::span<std::byte> reply = std::span(datagram).subspan(MARKER);
        WriteLittleEndian<uint16_t>(reply, 0x00, 0x5807);
        WriteLittleEndian<uint16_t>(reply, 0x02, static_cast<uint16_t>(39 + padded));
        std::memcpy(reply.data() + 0x06, entry.data() + 0x06, 11);  // the lookup's id, the target's number, the probe's number
        reply[0x11] = static_cast<std::byte>(replyFlags);
        WriteLittleEndian<uint32_t>(reply, 0x12, held);
        WriteLittleEndian<uint32_t>(reply, 0x16, gap);
        reply[0x1A] = static_cast<std::byte>(padded - data.size());
        std::span<std::byte> block = reply.subspan(0x27);
        std::copy(data.begin(), data.end(), block.begin());
        if (!block.empty())
            static_cast<void>(xodk::crypto::cipher::EncryptBlocks(BlockCipher::TRIPLE_DES, cipherKey, entry.subspan(0x06, 8), block, block));
        Bytes replyTag = ComputeTag(reply.first(0x1B), block);
        std::copy(replyTag.begin(), replyTag.end(), reply.begin() + 0x1B);
        outbox.push_back(Outgoing{from, datagram});
    };
    if (flags == 2 || listenerDisabled) {
        sendReply(static_cast<uint8_t>(0x04 | (listenerDisabled ? 0x10 : 0)), 0, 0, qualityData);
        return;
    }
    sendReply(0x00, 1500, 0, {});
    sendReply(static_cast<uint8_t>(0x01 | (qualityData.empty() ? 0x08 : 0)), 900, 2000, {});
}

void SimulatedConsole::HandleQualityReply(std::span<const std::byte> entry)
{
    if (entry.size() < 39)
        return;
    SeenQualityReply seen;
    seen.targetIndex = ReadWord(entry, 0x0E);
    seen.probeNumber = std::to_integer<uint8_t>(entry[0x10]);
    seen.flags = std::to_integer<uint8_t>(entry[0x11]);
    seen.heldMicroseconds = ReadLittleEndian<uint32_t>(entry, 0x12);
    seen.gapMicroseconds = ReadLittleEndian<uint32_t>(entry, 0x16);
    seen.datagramBytes = MARKER + entry.size();
    std::span<const std::byte> block = entry.subspan(0x27);
    Bytes tag = ComputeTag(entry.first(0x1B), block);
    seen.tagValid = std::memcmp(entry.data() + 0x1B, tag.data(), 12) == 0 && std::memcmp(entry.data() + 0x06, lookupId.data(), 8) == 0;
    size_t pad = std::to_integer<uint8_t>(entry[0x1A]);
    if (!block.empty() && block.size() % 8 == 0 && pad <= block.size()) {
        Bytes plain(block.size());
        static_cast<void>(xodk::crypto::cipher::DecryptBlocks(BlockCipher::TRIPLE_DES, cipherKey, lookupId, block, plain));
        seen.data.assign(plain.begin(), plain.end() - pad);
    }
    qualityReplies.push_back(seen);
}

// --- What arrives

void SimulatedConsole::HandleDatagram(std::span<const std::byte> datagram, const logon::Endpoint &from)
{
    if (datagram.size() < 8)
        return;
    bool isExchange = std::all_of(datagram.begin(), datagram.begin() + MARKER, [](std::byte value) {
        return value == std::byte{0};
    });
    if (!isExchange) {
        HandlePacket(datagram, from);
        return;
    }
    uint16_t type = ReadWord(datagram, MARKER);
    if (type == 0x5800 || type == 0x5801)
        HandleExchange(datagram, from);
    else if (type == 0x5806)
        HandleProbe(datagram.subspan(MARKER), from);
    else if (type == 0x5807)
        HandleQualityReply(datagram.subspan(MARKER));
}

}  // namespace simulated
