// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The messages two consoles of a session exchange as plain datagrams ("online/sessions/sessions.h"): the key exchange's
// two messages, built and read, the keys of the association it makes, and the NAT-opening entry in its two carriers.

#include "online/sessions/sessions.h"

#include <algorithm>
#include "online/byte_fields.h"
#include "online/gateway/bytes.h"

namespace xodk::online::sessions {

namespace {

// The exchange entry, from its start.
constexpr size_t EXCHANGE_SESSION_OFFSET = 0x08;
constexpr size_t EXCHANGE_INITIATOR_INDEX_OFFSET = 0x10;
constexpr size_t EXCHANGE_RESPONDER_INDEX_OFFSET = 0x14;
constexpr size_t EXCHANGE_INITIATOR_NONCE_OFFSET = 0x18;
constexpr size_t EXCHANGE_RESPONDER_NONCE_OFFSET = 0x20;
constexpr size_t EXCHANGE_TIME_OFFSET = 0x28;
constexpr size_t EXCHANGE_VECTOR_OFFSET = 0x30;
constexpr size_t EXCHANGE_ADDRESSES_OFFSET = 0x38;
constexpr size_t SEALED_ADDRESS_BYTES = 2 * CONSOLE_ADDRESS_BYTES;

// The NAT-opening entry, from its start.
constexpr size_t NAT_PURPOSE_OFFSET = 0x06;
constexpr size_t NAT_SESSION_OFFSET = 0x08;
constexpr size_t NAT_EXCHANGE_OFFSET = 0x10;
constexpr size_t NAT_REFERENCE_OFFSET = 0x18;
constexpr size_t NAT_ADDRESS_OFFSET = 0x1C;
constexpr size_t NAT_PORT_OFFSET = 0x20;
constexpr size_t NAT_TAG_OFFSET = 0x22;

void WriteEntryHeader(std::span<std::byte> entry, uint16_t type, size_t entryBytes)
{
    gateway::WriteLittleEndian16(entry, type);
    gateway::WriteLittleEndian16(entry.subspan(2), static_cast<uint16_t>(entryBytes));
}

}  // namespace

// --- The key exchange

gateway::Result BuildExchangeMessage(const ExchangeFields &fields, const RegistrationKeys &keys, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < PEER_EXCHANGE_DATAGRAM_BYTES)
        return gateway::Result::BUFFER_TOO_SMALL;
    std::span<std::byte> datagram = output.first(PEER_EXCHANGE_DATAGRAM_BYTES);
    std::fill(datagram.begin(), datagram.end(), std::byte{0});
    std::span<std::byte> entry = datagram.subspan(gateway::EXCHANGE_MARKER_BYTES, PEER_EXCHANGE_ENTRY_BYTES);
    WriteEntryHeader(entry, fields.isResponse ? ENTRY_PEER_RESPONDER : ENTRY_PEER_INITIATOR, PEER_EXCHANGE_ENTRY_BYTES);
    WriteField(entry, EXCHANGE_SESSION_OFFSET, fields.sessionId);
    WriteField(entry, EXCHANGE_INITIATOR_INDEX_OFFSET, fields.initiatorIndex);
    WriteField(entry, EXCHANGE_RESPONDER_INDEX_OFFSET, fields.responderIndex);
    WriteField(entry, EXCHANGE_INITIATOR_NONCE_OFFSET, fields.initiatorNonce);
    WriteField(entry, EXCHANGE_RESPONDER_NONCE_OFFSET, fields.responderNonce);
    gateway::WriteLittleEndian64(entry.subspan(EXCHANGE_TIME_OFFSET), fields.messageTime);
    WriteField(entry, EXCHANGE_VECTOR_OFFSET, fields.vector);

    // Both addresses are encrypted as one run of nine blocks.
    std::array<std::byte, SEALED_ADDRESS_BYTES> addresses;
    std::copy(fields.initiatorAddress.begin(), fields.initiatorAddress.end(), addresses.begin());
    std::copy(fields.responderAddress.begin(), fields.responderAddress.end(), addresses.begin() + CONSOLE_ADDRESS_BYTES);
    if (!crypto::cipher::EncryptBlocks(crypto::cipher::BlockCipher::TRIPLE_DES, keys.cipherKey, fields.vector, addresses,
                                       entry.subspan(EXCHANGE_ADDRESSES_OFFSET, SEALED_ADDRESS_BYTES)))
        return gateway::Result::COMPUTATION_FAILED;

    std::span<std::byte> authentication = datagram.subspan(gateway::EXCHANGE_MARKER_BYTES + PEER_EXCHANGE_ENTRY_BYTES);
    WriteEntryHeader(authentication, ENTRY_AUTHENTICATION, AUTHENTICATION_ENTRY_BYTES);
    crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(keys.authenticationKey, entry);
    std::copy(digest.begin(), digest.end(), authentication.begin() + gateway::ENTRY_HEADER_BYTES);
    *size = PEER_EXCHANGE_DATAGRAM_BYTES;
    return gateway::Result::SUCCESS;
}

gateway::Result ParseExchangeMessage(std::span<const std::byte> datagram, ExchangeMessage *message)
{
    *message = ExchangeMessage{};
    if (datagram.size() < gateway::EXCHANGE_MARKER_BYTES)
        return gateway::Result::MALFORMED;
    std::span<const std::byte> entries = datagram.subspan(gateway::EXCHANGE_MARKER_BYTES);
    if (!gateway::EntryReader::IsWellFormed(entries))
        return gateway::Result::MALFORMED;
    gateway::EntryReader reader(entries);
    gateway::Entry first;
    if (reader.ReadNext(&first) != gateway::ReadStep::ITEM)
        return gateway::Result::MALFORMED;
    if (first.type != ENTRY_PEER_INITIATOR && first.type != ENTRY_PEER_RESPONDER)
        return gateway::Result::UNEXPECTED_MESSAGE;
    if (first.whole.size() < PEER_EXCHANGE_ENTRY_BYTES)
        return gateway::Result::MALFORMED;

    std::span<const std::byte> entry = first.whole;
    ExchangeFields &fields = message->fields;
    fields.isResponse = first.type == ENTRY_PEER_RESPONDER;
    ReadField(entry, EXCHANGE_SESSION_OFFSET, &fields.sessionId);
    ReadField(entry, EXCHANGE_INITIATOR_INDEX_OFFSET, &fields.initiatorIndex);
    ReadField(entry, EXCHANGE_RESPONDER_INDEX_OFFSET, &fields.responderIndex);
    ReadField(entry, EXCHANGE_INITIATOR_NONCE_OFFSET, &fields.initiatorNonce);
    ReadField(entry, EXCHANGE_RESPONDER_NONCE_OFFSET, &fields.responderNonce);
    fields.messageTime = gateway::ReadLittleEndian64(entry.subspan(EXCHANGE_TIME_OFFSET));
    ReadField(entry, EXCHANGE_VECTOR_OFFSET, &fields.vector);
    message->sealedAddresses = entry.subspan(EXCHANGE_ADDRESSES_OFFSET, SEALED_ADDRESS_BYTES);

    // The last entry closes the message; what lies before it is what it authenticates.
    gateway::Entry last = first;
    gateway::Entry next;
    while (reader.ReadNext(&next) == gateway::ReadStep::ITEM)
        last = next;
    message->lastEntry = last.whole;
    message->authenticatedBytes = entries.first(entries.size() - last.whole.size());
    return gateway::Result::SUCCESS;
}

gateway::Result OpenExchangeMessage(const RegistrationKeys &keys, ExchangeMessage *message)
{
    std::span<const std::byte> last = message->lastEntry;
    if (last.size() != AUTHENTICATION_ENTRY_BYTES || gateway::ReadLittleEndian16(last) != ENTRY_AUTHENTICATION || message->authenticatedBytes.empty())
        return gateway::Result::AUTHENTICATION_FAILED;
    crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(keys.authenticationKey, message->authenticatedBytes);
    if (!gateway::AreBytesEqual(digest, last.subspan(gateway::ENTRY_HEADER_BYTES)))
        return gateway::Result::AUTHENTICATION_FAILED;

    std::array<std::byte, SEALED_ADDRESS_BYTES> addresses;
    if (!crypto::cipher::DecryptBlocks(crypto::cipher::BlockCipher::TRIPLE_DES, keys.cipherKey, message->fields.vector, message->sealedAddresses,
                                       addresses))
        return gateway::Result::COMPUTATION_FAILED;
    std::copy_n(addresses.begin(), CONSOLE_ADDRESS_BYTES, message->fields.initiatorAddress.begin());
    std::copy_n(addresses.begin() + CONSOLE_ADDRESS_BYTES, CONSOLE_ADDRESS_BYTES, message->fields.responderAddress.begin());
    return gateway::Result::SUCCESS;
}

bool DerivePeerKeys(const RegistrationKeys &keys, const ConsoleAddress &initiatorAddress, const ConsoleAddress &responderAddress,
                    const Nonce &initiatorNonce, const Nonce &responderNonce, gateway::SessionKeys *sessionKeys)
{
    std::array<std::byte, SEALED_ADDRESS_BYTES> secret;
    std::copy(initiatorAddress.begin(), initiatorAddress.end(), secret.begin());
    std::copy(responderAddress.begin(), responderAddress.end(), secret.begin() + CONSOLE_ADDRESS_BYTES);
    return gateway::DeriveSessionKeys(keys.authenticationKey, secret, initiatorNonce, responderNonce, sessionKeys);
}

// --- NAT opening

gateway::Result BuildNATEntry(const NATEntry &entry, const RegistrationKeys &keys, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < NAT_ENTRY_BYTES)
        return gateway::Result::BUFFER_TOO_SMALL;
    std::span<std::byte> bytes = output.first(NAT_ENTRY_BYTES);
    std::fill(bytes.begin(), bytes.end(), std::byte{0});
    WriteEntryHeader(bytes, entry.isReply ? ENTRY_NAT_REPLY : ENTRY_NAT_REQUEST, NAT_ENTRY_BYTES);
    gateway::WriteLittleEndian16(bytes.subspan(NAT_PURPOSE_OFFSET), entry.purpose);
    WriteField(bytes, NAT_SESSION_OFFSET, entry.sessionId);
    WriteField(bytes, NAT_EXCHANGE_OFFSET, entry.exchangeId);
    WriteField(bytes, NAT_REFERENCE_OFFSET, entry.reference);
    WriteField(bytes, NAT_ADDRESS_OFFSET, entry.publicAddress);
    gateway::WriteBigEndian16(bytes.subspan(NAT_PORT_OFFSET), entry.publicPort);
    ShortTag tag = ComputeShortTag(keys, bytes.first(NAT_TAG_OFFSET), {});
    std::copy(tag.begin(), tag.end(), bytes.begin() + NAT_TAG_OFFSET);
    *size = NAT_ENTRY_BYTES;
    return gateway::Result::SUCCESS;
}

gateway::Result BuildForwardMessage(const std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> &target, const NATEntry &entry,
                                    const RegistrationKeys &keys, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < FORWARD_MESSAGE_BYTES)
        return gateway::Result::BUFFER_TOO_SMALL;
    std::array<std::byte, FORWARD_BODY_BYTES> body;
    std::copy(target.begin(), target.end(), body.begin());
    size_t entryBytes = 0;
    gateway::Result built = BuildNATEntry(entry, keys, std::span(body).subspan(target.size()), &entryBytes);
    if (built != gateway::Result::SUCCESS)
        return built;
    return gateway::BuildControlMessage(gateway::MESSAGE_FORWARD, body, output, size);
}

gateway::Result BuildNATReply(const NATEntry &entry, const RegistrationKeys &keys, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < NAT_REPLY_DATAGRAM_BYTES)
        return gateway::Result::BUFFER_TOO_SMALL;
    std::fill_n(output.begin(), gateway::EXCHANGE_MARKER_BYTES, std::byte{0});
    size_t entryBytes = 0;
    gateway::Result built = BuildNATEntry(entry, keys, output.subspan(gateway::EXCHANGE_MARKER_BYTES), &entryBytes);
    if (built == gateway::Result::SUCCESS)
        *size = gateway::EXCHANGE_MARKER_BYTES + entryBytes;
    return built;
}

gateway::Result BuildNATReplyFromRequest(std::span<const std::byte> wholeRequest, const RegistrationKeys &keys, std::span<std::byte> output,
                                         size_t *size)
{
    *size = 0;
    if (wholeRequest.size() < NAT_ENTRY_BYTES)
        return gateway::Result::MALFORMED;
    if (output.size() < gateway::EXCHANGE_MARKER_BYTES + wholeRequest.size())
        return gateway::Result::BUFFER_TOO_SMALL;
    std::fill_n(output.begin(), gateway::EXCHANGE_MARKER_BYTES, std::byte{0});
    std::span<std::byte> entry = output.subspan(gateway::EXCHANGE_MARKER_BYTES, wholeRequest.size());
    std::copy(wholeRequest.begin(), wholeRequest.end(), entry.begin());
    gateway::WriteLittleEndian16(entry, ENTRY_NAT_REPLY);
    gateway::WriteLittleEndian16(entry.subspan(gateway::ENTRY_HEADER_BYTES), 0);
    ShortTag tag = ComputeShortTag(keys, entry.first(NAT_TAG_OFFSET), entry.subspan(NAT_ENTRY_BYTES));
    std::copy(tag.begin(), tag.end(), entry.begin() + NAT_TAG_OFFSET);
    *size = gateway::EXCHANGE_MARKER_BYTES + wholeRequest.size();
    return gateway::Result::SUCCESS;
}

gateway::Result ParseNATEntry(std::span<const std::byte> wholeEntry, NATEntry *entry)
{
    *entry = NATEntry{};
    if (wholeEntry.size() < NAT_ENTRY_BYTES)
        return gateway::Result::MALFORMED;
    uint16_t type = gateway::ReadLittleEndian16(wholeEntry);
    if (type != ENTRY_NAT_REQUEST && type != ENTRY_NAT_REPLY)
        return gateway::Result::UNEXPECTED_MESSAGE;
    entry->isReply = type == ENTRY_NAT_REPLY;
    entry->purpose = gateway::ReadLittleEndian16(wholeEntry.subspan(NAT_PURPOSE_OFFSET));
    ReadField(wholeEntry, NAT_SESSION_OFFSET, &entry->sessionId);
    ReadField(wholeEntry, NAT_EXCHANGE_OFFSET, &entry->exchangeId);
    ReadField(wholeEntry, NAT_REFERENCE_OFFSET, &entry->reference);
    ReadField(wholeEntry, NAT_ADDRESS_OFFSET, &entry->publicAddress);
    entry->publicPort = gateway::ReadBigEndian16(wholeEntry.subspan(NAT_PORT_OFFSET));
    return gateway::Result::SUCCESS;
}

bool IsNATEntryAuthentic(std::span<const std::byte> wholeEntry, const RegistrationKeys &keys)
{
    if (wholeEntry.size() < NAT_ENTRY_BYTES)
        return false;
    // The tag covers what lies before it and anything that follows it.
    ShortTag tag = ComputeShortTag(keys, wholeEntry.first(NAT_TAG_OFFSET), wholeEntry.subspan(NAT_ENTRY_BYTES));
    return gateway::AreBytesEqual(tag, wholeEntry.subspan(NAT_TAG_OFFSET, SHORT_TAG_BYTES));
}

}  // namespace xodk::online::sessions
