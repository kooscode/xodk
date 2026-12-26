// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The protected packets of "online/gateway/gateway.h". A packet's UDP payload, in wire order:
//
//     flags (1)                bits 0..4 the packet type, bits 5..7 the number of pad bytes
//     index (3)                the receiver's security parameter index without its zero first byte
//     encrypted part (8 x n)   the data, zero bytes, then the first bytes of the embedded header
//     rest of the header       ports (0, 1 or 2 bytes each) and for TCP the sequence and acknowledgement numbers, the
//                              data offset, the flags and the window
//     voice                    clear, VDP only
//     block count (1)          n, only when a VDP packet has both data and voice
//     sequence number (2)      the low half, little-endian
//     tag (10)                 the first bytes of an HMAC-SHA1 (RFC 2104)
//
// The data is padded to whole cipher blocks with the start of the embedded header, and with zero bytes only where the
// header is shorter than the padding. Encryption is DES or triple DES in CBC mode, done before the tag is computed.

#include "online/gateway/gateway.h"

#include "online/gateway/bytes.h"

#include <algorithm>

namespace xodk::online::gateway {

using crypto::cipher::BlockCipher;
using crypto::cipher::DES_BLOCK_BYTES;

namespace {

constexpr size_t INDEX_BYTES = 4;
constexpr size_t SEQUENCE_BYTES = 2;
// The sequence number and the tag, which end every packet.
constexpr size_t TRAILER_BYTES = SEQUENCE_BYTES + TAG_BYTES;
static_assert(INDEX_BYTES + TRAILER_BYTES == MINIMUM_PACKET_BYTES);
// The embedded TCP fields after the ports.
constexpr size_t TCP_FIELD_BYTES = 12;
constexpr size_t MAXIMUM_HEADER_BYTES = 4 + TCP_FIELD_BYTES;
constexpr uint8_t PACKET_TYPE_COUNT = 16;
constexpr uint8_t PAD_SHIFT = 5;

// How many sequence numbers the replay window records, and how far past its base a packet may be.
constexpr uint32_t WINDOW_SIZE = 32;
constexpr uint32_t MAXIMUM_WINDOW_DISTANCE = 4096;

// What a packet type says about the packet's parts.
struct TypeShape {
    Transport transport = Transport::INTERNAL;
    size_t portBytes = 0;
    size_t headerBytes = 0;
    bool hasData = true;
    bool hasVoice = false;
    bool hasBlockCount = false;
};

// Types 1..15 come in threes, one for each port width: TCP, UDP, VDP with data and voice, with voice only, with data
// only.
TypeShape DescribePacketType(uint8_t packetType)
{
    TypeShape shape;
    if (packetType == 0)
        return shape;
    size_t group = (packetType - 1) / 3;
    shape.portBytes = (packetType - 1) % 3;
    shape.headerBytes = 2 * shape.portBytes;
    if (group == 0) {
        shape.transport = Transport::TCP;
        shape.headerBytes += TCP_FIELD_BYTES;
    } else if (group == 1) {
        shape.transport = Transport::UDP;
    } else {
        shape.transport = Transport::VDP;
        shape.hasData = group != 3;
        shape.hasVoice = group != 4;
        shape.hasBlockCount = group == 2;
    }
    return shape;
}

// The packet type for content, or PACKET_TYPE_COUNT when its ports or its parts do not fit its transport.
uint8_t ChoosePacketType(const PacketContent &content)
{
    if (content.transport != Transport::VDP && !content.voice.empty())
        return PACKET_TYPE_COUNT;
    if (content.transport == Transport::INTERNAL)
        return 0;
    uint8_t portWidth = 2;
    bool bothInByteRange = content.sourcePort >= BASE_PORT && content.sourcePort <= BASE_PORT + 0xFF && content.destinationPort >= BASE_PORT &&
                           content.destinationPort <= BASE_PORT + 0xFF;
    if (content.sourcePort == BASE_PORT && content.destinationPort == BASE_PORT)
        portWidth = 0;
    else if (bothInByteRange)
        portWidth = 1;
    if (content.transport == Transport::TCP)
        return 1 + portWidth;
    if (content.transport == Transport::UDP)
        return 4 + portWidth;
    if (!content.data.empty() && !content.voice.empty())
        return 7 + portWidth;
    if (!content.voice.empty())
        return 10 + portWidth;
    return 13 + portWidth;
}

// The embedded header of content into header; shape says how wide the ports are and whether the TCP fields follow.
void WriteEmbeddedHeader(const PacketContent &content, const TypeShape &shape, std::span<std::byte> header)
{
    if (shape.portBytes == 1) {
        header[0] = static_cast<std::byte>(content.sourcePort - BASE_PORT);
        header[1] = static_cast<std::byte>(content.destinationPort - BASE_PORT);
    } else if (shape.portBytes == 2) {
        WriteBigEndian16(header, content.sourcePort);
        WriteBigEndian16(header.subspan(2), content.destinationPort);
    }
    if (shape.transport != Transport::TCP)
        return;
    std::span<std::byte> fields = header.subspan(2 * shape.portBytes);
    WriteBigEndian32(fields, content.tcp.sequenceNumber);
    WriteBigEndian32(fields.subspan(4), content.tcp.acknowledgementNumber);
    fields[8] = static_cast<std::byte>(content.tcp.dataOffset);
    fields[9] = static_cast<std::byte>(content.tcp.flags);
    WriteBigEndian16(fields.subspan(10), content.tcp.window);
}

// The ports and TCP fields of a received header into content.
void ReadEmbeddedHeader(std::span<const std::byte> header, const TypeShape &shape, PacketContent *content)
{
    content->sourcePort = 0;
    content->destinationPort = 0;
    content->tcp = TCPFields{};
    if (shape.transport == Transport::INTERNAL)
        return;
    if (shape.portBytes == 0) {
        content->sourcePort = BASE_PORT;
        content->destinationPort = BASE_PORT;
    } else if (shape.portBytes == 1) {
        content->sourcePort = static_cast<uint16_t>(BASE_PORT + static_cast<uint8_t>(header[0]));
        content->destinationPort = static_cast<uint16_t>(BASE_PORT + static_cast<uint8_t>(header[1]));
    } else {
        content->sourcePort = ReadBigEndian16(header);
        content->destinationPort = ReadBigEndian16(header.subspan(2));
    }
    if (shape.transport != Transport::TCP)
        return;
    std::span<const std::byte> fields = header.subspan(2 * shape.portBytes);
    content->tcp.sequenceNumber = ReadBigEndian32(fields);
    content->tcp.acknowledgementNumber = ReadBigEndian32(fields.subspan(4));
    content->tcp.dataOffset = static_cast<uint8_t>(fields[8]);
    content->tcp.flags = static_cast<uint8_t>(fields[9]);
    content->tcp.window = ReadBigEndian16(fields.subspan(10));
}

// The initialization vector of the packet with this sequence number: the vector base is two little-endian 32-bit
// words; each is multiplied by the sequence number to 64 bits, and the halves of the two products are crossed.
std::array<std::byte, DES_BLOCK_BYTES> ComputePacketVector(const DirectionKeys &keys, uint32_t sequenceNumber)
{
    std::span<const std::byte> base = keys.vectorBase;
    uint64_t firstProduct = static_cast<uint64_t>(ReadLittleEndian32(base)) * sequenceNumber;
    uint64_t secondProduct = static_cast<uint64_t>(ReadLittleEndian32(base.subspan(4))) * sequenceNumber;
    std::array<std::byte, DES_BLOCK_BYTES> vector;
    std::span<std::byte> words = vector;
    WriteLittleEndian32(words, static_cast<uint32_t>(firstProduct & 0xFFFFFFFF) ^ static_cast<uint32_t>(secondProduct >> 32));
    WriteLittleEndian32(words.subspan(4), static_cast<uint32_t>(firstProduct >> 32) ^ static_cast<uint32_t>(secondProduct & 0xFFFFFFFF));
    return vector;
}

// The tag of a packet: the HMAC covers the clear bytes between the encrypted part and the sequence number, the whole
// sequence number (low half first), the packet's first four bytes, zero bytes up to a multiple of four, and last the
// encrypted part.
std::array<std::byte, TAG_BYTES> ComputeTag(const DirectionKeys &keys, std::span<const std::byte> packet, size_t encryptedBytes, uint32_t sequenceNumber)
{
    std::span<const std::byte> clear = packet.subspan(INDEX_BYTES + encryptedBytes, packet.size() - MINIMUM_PACKET_BYTES - encryptedBytes);
    // The sequence number, the first four bytes, and up to three zero bytes.
    std::array<std::byte, 11> middle{};
    WriteLittleEndian32(middle, sequenceNumber);
    std::copy_n(packet.begin(), INDEX_BYTES, middle.begin() + 4);
    size_t zeroBytes = (4 - clear.size() % 4) % 4;

    crypto::hash::HMACStream stream(crypto::hash::HMACHash::SHA1, keys.authenticationKey);
    stream.AddBytes(clear);
    stream.AddBytes(std::span(middle).first(8 + zeroBytes));
    stream.AddBytes(packet.subspan(INDEX_BYTES, encryptedBytes));
    crypto::hash::SHA1Digest digest;
    // The digest is SHA-1's size, which the stream never refuses.
    static_cast<void>(stream.FinishDigest(digest));
    std::array<std::byte, TAG_BYTES> tag;
    std::copy_n(digest.begin(), TAG_BYTES, tag.begin());
    return tag;
}

// The sizes of the packet that content makes, as MeasurePacket reads them back; false when content does not fit.
bool PlanPacket(const PacketContent &content, PacketLayout *layout, size_t *total)
{
    uint8_t packetType = ChoosePacketType(content);
    if (packetType >= PACKET_TYPE_COUNT || content.data.size() + content.voice.size() > MAXIMUM_DATA_BYTES)
        return false;
    TypeShape shape = DescribePacketType(packetType);
    size_t blocks = (content.data.size() + DES_BLOCK_BYTES - 1) / DES_BLOCK_BYTES;
    layout->packetType = packetType;
    layout->transport = shape.transport;
    layout->portBytes = shape.portBytes;
    layout->headerBytes = shape.headerBytes;
    layout->encryptedBytes = blocks * DES_BLOCK_BYTES;
    layout->padBytes = static_cast<uint8_t>(layout->encryptedBytes - content.data.size());
    layout->hiddenHeaderBytes = std::min<size_t>(layout->padBytes, shape.headerBytes);
    layout->dataBytes = content.data.size();
    layout->voiceBytes = content.voice.size();
    layout->hasBlockCount = shape.hasBlockCount;
    *total = INDEX_BYTES + layout->encryptedBytes + (shape.headerBytes - layout->hiddenHeaderBytes) + layout->voiceBytes + (shape.hasBlockCount ? 1 : 0) +
             TRAILER_BYTES;
    return true;
}

}  // namespace

// --- Building

size_t MeasureSealedPacket(const PacketContent &content)
{
    PacketLayout layout;
    size_t total = 0;
    if (!PlanPacket(content, &layout, &total))
        return 0;
    return total;
}

Result SealPacket(const DirectionKeys &keys, BlockCipher cipher, const SecurityIndex &receiverIndex, uint32_t sequenceNumber,
                  const PacketContent &content, std::span<std::byte> output, size_t *size)
{
    PacketLayout layout;
    size_t total = 0;
    if (!PlanPacket(content, &layout, &total) || receiverIndex[0] != std::byte{0})
        return Result::INVALID_PARAMETER;
    if (output.size() < total)
        return Result::BUFFER_TOO_SMALL;
    std::span<std::byte> packet = output.first(total);
    TypeShape shape = DescribePacketType(layout.packetType);
    std::array<std::byte, MAXIMUM_HEADER_BYTES> header{};
    WriteEmbeddedHeader(content, shape, header);

    packet[0] = static_cast<std::byte>(layout.packetType | (layout.padBytes << PAD_SHIFT));
    std::copy(receiverIndex.begin() + 1, receiverIndex.end(), packet.begin() + 1);
    // The encrypted part: the data, the zero bytes the header cannot replace, then the start of the header.
    std::span<std::byte> encrypted = packet.subspan(INDEX_BYTES, layout.encryptedBytes);
    std::copy(content.data.begin(), content.data.end(), encrypted.begin());
    size_t zeroBytes = layout.padBytes - layout.hiddenHeaderBytes;
    std::fill_n(encrypted.begin() + layout.dataBytes, zeroBytes, std::byte{0});
    std::copy_n(header.begin(), layout.hiddenHeaderBytes, encrypted.begin() + layout.dataBytes + zeroBytes);
    if (!encrypted.empty() && !crypto::cipher::EncryptBlocks(cipher, GetCipherKey(keys, cipher), ComputePacketVector(keys, sequenceNumber), encrypted,
                                                             encrypted))
        return Result::INVALID_PARAMETER;

    std::span<std::byte> rest = packet.subspan(INDEX_BYTES + layout.encryptedBytes);
    std::copy(header.begin() + layout.hiddenHeaderBytes, header.begin() + layout.headerBytes, rest.begin());
    rest = rest.subspan(layout.headerBytes - layout.hiddenHeaderBytes);
    std::copy(content.voice.begin(), content.voice.end(), rest.begin());
    rest = rest.subspan(layout.voiceBytes);
    if (layout.hasBlockCount) {
        rest[0] = static_cast<std::byte>(layout.encryptedBytes / DES_BLOCK_BYTES);
        rest = rest.subspan(1);
    }
    WriteLittleEndian16(rest, static_cast<uint16_t>(sequenceNumber & 0xFFFF));
    std::array<std::byte, TAG_BYTES> tag = ComputeTag(keys, packet, layout.encryptedBytes, sequenceNumber);
    std::copy(tag.begin(), tag.end(), rest.begin() + SEQUENCE_BYTES);
    *size = total;
    return Result::SUCCESS;
}

// --- Reading

Result MeasurePacket(std::span<const std::byte> datagram, PacketLayout *layout)
{
    if (datagram.size() < MINIMUM_PACKET_BYTES || datagram.size() > MAXIMUM_PACKET_BYTES)
        return Result::MALFORMED;
    DatagramHeader outer = InspectDatagram(datagram);
    if (outer.kind != DatagramKind::PROTECTED)
        return Result::UNEXPECTED_MESSAGE;
    if (outer.packetType >= PACKET_TYPE_COUNT)
        return Result::MALFORMED;
    TypeShape shape = DescribePacketType(outer.packetType);
    // Everything between the index and the sequence number.
    size_t middle = datagram.size() - MINIMUM_PACKET_BYTES;
    size_t hidden = std::min<size_t>(outer.padBytes, shape.headerBytes);
    size_t clearHeader = shape.headerBytes - hidden;
    size_t encrypted = 0;
    size_t voice = 0;
    if (shape.hasBlockCount) {
        // The byte before the sequence number counts the encrypted blocks; what remains is voice.
        if (middle < 1)
            return Result::MALFORMED;
        encrypted = static_cast<size_t>(datagram[datagram.size() - TRAILER_BYTES - 1]) * DES_BLOCK_BYTES;
        if (encrypted + clearHeader + 1 > middle)
            return Result::MALFORMED;
        voice = middle - encrypted - clearHeader - 1;
    } else if (!shape.hasData) {
        if (outer.padBytes != 0 || middle < shape.headerBytes)
            return Result::MALFORMED;
        voice = middle - shape.headerBytes;
    } else {
        if (middle < clearHeader)
            return Result::MALFORMED;
        encrypted = middle - clearHeader;
    }
    if (encrypted % DES_BLOCK_BYTES != 0 || outer.padBytes > encrypted || encrypted > MAXIMUM_DATA_BYTES || voice > MAXIMUM_DATA_BYTES)
        return Result::MALFORMED;

    layout->packetType = outer.packetType;
    layout->padBytes = outer.padBytes;
    layout->transport = shape.transport;
    layout->portBytes = shape.portBytes;
    layout->headerBytes = shape.headerBytes;
    layout->encryptedBytes = encrypted;
    layout->hiddenHeaderBytes = hidden;
    layout->dataBytes = encrypted - outer.padBytes;
    layout->voiceBytes = voice;
    layout->hasBlockCount = shape.hasBlockCount;
    layout->sequenceLow = ReadLittleEndian16(datagram.subspan(datagram.size() - TRAILER_BYTES));
    return Result::SUCCESS;
}

uint32_t ReplayWindow::RebuildSequenceNumber(uint16_t sequenceLow) const
{
    uint32_t high = base >> 16;
    if (sequenceLow < (base & 0xFFFF))
        high++;
    return (high << 16) | sequenceLow;
}

Result ReplayWindow::CheckSequenceNumber(uint32_t sequenceNumber) const
{
    uint32_t distance = sequenceNumber - base;
    if (distance > MAXIMUM_WINDOW_DISTANCE)
        return Result::OUTSIDE_WINDOW;
    if (distance < WINDOW_SIZE && (accepted & (uint32_t{1} << distance)) != 0)
        return Result::REPLAYED;
    return Result::SUCCESS;
}

void ReplayWindow::AcceptSequenceNumber(uint32_t sequenceNumber)
{
    uint32_t distance = sequenceNumber - base;
    if (distance < WINDOW_SIZE) {
        accepted |= uint32_t{1} << distance;
        return;
    }
    // The window moves so that this number is its newest entry.
    uint32_t newBase = sequenceNumber - (WINDOW_SIZE - 1);
    uint32_t shift = newBase - base;
    accepted = shift < WINDOW_SIZE ? accepted >> shift : 0;
    accepted |= uint32_t{1} << (WINDOW_SIZE - 1);
    base = newBase;
}

uint32_t ReplayWindow::GetBase() const
{
    return base;
}

Result OpenPacket(const DirectionKeys &keys, BlockCipher cipher, ReplayWindow *window, std::span<const std::byte> datagram, std::span<std::byte> plain,
                  OpenedPacket *packet)
{
    if (datagram.size() < MINIMUM_PACKET_BYTES || datagram.size() > MAXIMUM_PACKET_BYTES)
        return Result::MALFORMED;
    uint32_t sequenceNumber = window->RebuildSequenceNumber(ReadLittleEndian16(datagram.subspan(datagram.size() - TRAILER_BYTES)));
    Result inWindow = window->CheckSequenceNumber(sequenceNumber);
    if (inWindow != Result::SUCCESS)
        return inWindow;
    PacketLayout layout;
    Result measured = MeasurePacket(datagram, &layout);
    if (measured != Result::SUCCESS)
        return measured;
    if (plain.size() < layout.encryptedBytes)
        return Result::BUFFER_TOO_SMALL;

    std::array<std::byte, TAG_BYTES> tag = ComputeTag(keys, datagram, layout.encryptedBytes, sequenceNumber);
    if (!AreBytesEqual(tag, datagram.last(TAG_BYTES)))
        return Result::AUTHENTICATION_FAILED;
    std::span<std::byte> decrypted = plain.first(layout.encryptedBytes);
    if (!decrypted.empty() && !crypto::cipher::DecryptBlocks(cipher, GetCipherKey(keys, cipher), ComputePacketVector(keys, sequenceNumber),
                                                             datagram.subspan(INDEX_BYTES, layout.encryptedBytes), decrypted))
        return Result::DECRYPTION_FAILED;
    // The pad bytes the embedded header did not replace are zero.
    size_t zeroBytes = layout.padBytes - layout.hiddenHeaderBytes;
    std::span<const std::byte> zeros = decrypted.subspan(layout.dataBytes, zeroBytes);
    bool padIsZero = std::all_of(zeros.begin(), zeros.end(), [](std::byte item) {
        return item == std::byte{0};
    });
    if (!padIsZero)
        return Result::DECRYPTION_FAILED;

    // The embedded header: its start from the end of the decrypted part, its rest from the clear bytes after it.
    std::array<std::byte, MAXIMUM_HEADER_BYTES> header{};
    std::span<const std::byte> clear = datagram.subspan(INDEX_BYTES + layout.encryptedBytes);
    size_t clearHeaderBytes = layout.headerBytes - layout.hiddenHeaderBytes;
    std::copy_n(decrypted.begin() + layout.dataBytes + zeroBytes, layout.hiddenHeaderBytes, header.begin());
    std::copy_n(clear.begin(), clearHeaderBytes, header.begin() + layout.hiddenHeaderBytes);
    TypeShape shape = DescribePacketType(layout.packetType);
    packet->packetType = layout.packetType;
    packet->sequenceNumber = sequenceNumber;
    packet->content.transport = shape.transport;
    ReadEmbeddedHeader(header, shape, &packet->content);
    packet->content.data = decrypted.first(layout.dataBytes);
    packet->content.voice = clear.subspan(clearHeaderBytes, layout.voiceBytes);
    window->AcceptSequenceNumber(sequenceNumber);
    return Result::SUCCESS;
}

}  // namespace xodk::online::gateway
