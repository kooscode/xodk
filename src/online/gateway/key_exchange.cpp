// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The key exchange of "online/gateway/gateway.h": the entry chain of a key-exchange message, the Diffie-Hellman
// values in the First Oakley Group (RFC 2409 section 6.1), the keys derived from the shared secret, and the initiator
// and responder messages, each built and parsed.

#include "online/gateway/gateway.h"

#include "online/gateway/bytes.h"

#include <algorithm>
#include <xodk/crypto/bignum.hpp>

namespace xodk::online::gateway {

using crypto::cipher::BlockCipher;

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::INVALID_PARAMETER:
        return "a value does not fit the packet format";
    case Result::BUFFER_TOO_SMALL:
        return "the output buffer is too small";
    case Result::MALFORMED:
        return "malformed packet";
    case Result::UNEXPECTED_MESSAGE:
        return "a packet of another kind";
    case Result::WRONG_SECURITY_INDEX:
        return "the response names another security parameter index";
    case Result::WRONG_NONCE:
        return "the response does not echo the nonce";
    case Result::INVALID_PUBLIC_VALUE:
        return "invalid Diffie-Hellman public value";
    case Result::UNSUPPORTED_CIPHER:
        return "the response chooses no supported cipher";
    case Result::AUTHENTICATION_FAILED:
        return "authentication failed";
    case Result::DECRYPTION_FAILED:
        return "decryption failed";
    case Result::REPLAYED:
        return "replayed packet";
    case Result::OUTSIDE_WINDOW:
        return "sequence number outside the replay window";
    case Result::COMPUTATION_FAILED:
        return "a computation had no memory";
    case Result::INTEGRITY_CHALLENGE_REFUSED:
        return "the gateway sent a console-integrity challenge, which is refused";
    }
    return "unknown result";
}

// --- The outer datagram

DatagramHeader InspectDatagram(std::span<const std::byte> datagram)
{
    DatagramHeader header;
    if (datagram.size() < EXCHANGE_MARKER_BYTES)
        return header;
    uint8_t flags = static_cast<uint8_t>(datagram[0]);
    header.packetType = flags & 0x1F;
    header.padBytes = flags >> 5;
    std::copy_n(datagram.begin() + 1, 3, header.index.begin() + 1);
    bool indexIsZero = header.index == SecurityIndex{};
    if (flags == 0 && indexIsZero) {
        header.kind = DatagramKind::KEY_EXCHANGE;
        return header;
    }
    if (datagram.size() < MINIMUM_PACKET_BYTES || (indexIsZero && header.packetType == 0))
        return header;
    header.kind = indexIsZero ? DatagramKind::BROADCAST : DatagramKind::PROTECTED;
    return header;
}

// --- Key-exchange entries

EntryReader::EntryReader(std::span<const std::byte> entries) : rest(entries) {}

bool EntryReader::IsWellFormed(std::span<const std::byte> entries)
{
    EntryReader reader(entries);
    Entry entry;
    ReadStep step = reader.ReadNext(&entry);
    while (step == ReadStep::ITEM)
        step = reader.ReadNext(&entry);
    return step == ReadStep::END;
}

ReadStep EntryReader::ReadNext(Entry *entry)
{
    if (rest.empty())
        return ReadStep::END;
    if (rest.size() < ENTRY_HEADER_BYTES)
        return ReadStep::MALFORMED;
    size_t length = ReadLittleEndian16(rest.subspan(2));
    if (length < ENTRY_HEADER_BYTES || length > rest.size())
        return ReadStep::MALFORMED;
    entry->type = ReadLittleEndian16(rest);
    entry->whole = rest.first(length);
    entry->body = entry->whole.subspan(ENTRY_HEADER_BYTES);
    rest = rest.subspan(length);
    return ReadStep::ITEM;
}

namespace {

// Writes an entry's header at the start of output, for a body of bodyBytes.
void WriteEntryHeader(std::span<std::byte> output, uint16_t type, size_t bodyBytes)
{
    WriteLittleEndian16(output, type);
    WriteLittleEndian16(output.subspan(2), static_cast<uint16_t>(ENTRY_HEADER_BYTES + bodyBytes));
}

// The entries of a key-exchange datagram: UNEXPECTED_MESSAGE when the datagram is not one, MALFORMED when its entries
// do not fill it exactly.
Result FindEntries(std::span<const std::byte> datagram, std::span<const std::byte> *entries)
{
    if (datagram.size() < EXCHANGE_MARKER_BYTES)
        return Result::MALFORMED;
    if (InspectDatagram(datagram).kind != DatagramKind::KEY_EXCHANGE)
        return Result::UNEXPECTED_MESSAGE;
    *entries = datagram.subspan(EXCHANGE_MARKER_BYTES);
    if (!EntryReader::IsWellFormed(*entries))
        return Result::MALFORMED;
    return Result::SUCCESS;
}

}  // namespace

// --- Diffie-Hellman

namespace {

// The group's prime as RFC 2409 section 6.1 prints it, most significant byte first: 2^768 - 2^704 - 1 + 2^64 x
// (floor(2^638 x pi) + 149686).
constexpr std::array<uint8_t, GROUP_BYTES> GROUP_PRIME = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC9, 0x0F, 0xDA, 0xA2, 0x21, 0x68, 0xC2, 0x34,
    0xC4, 0xC6, 0x62, 0x8B, 0x80, 0xDC, 0x1C, 0xD1, 0x29, 0x02, 0x4E, 0x08, 0x8A, 0x67, 0xCC, 0x74,
    0x02, 0x0B, 0xBE, 0xA6, 0x3B, 0x13, 0x9B, 0x22, 0x51, 0x4A, 0x08, 0x79, 0x8E, 0x34, 0x04, 0xDD,
    0xEF, 0x95, 0x19, 0xB3, 0xCD, 0x3A, 0x43, 0x1B, 0x30, 0x2B, 0x0A, 0x6D, 0xF2, 0x5F, 0x14, 0x37,
    0x4F, 0xE1, 0x35, 0x6D, 0x6D, 0x51, 0xC2, 0x45, 0xE4, 0x85, 0xB5, 0x76, 0x62, 0x5E, 0x7E, 0xC6,
    0xF4, 0x4C, 0x42, 0xE9, 0xA6, 0x3A, 0x36, 0x20, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};
// The group's generator.
constexpr std::array<std::byte, 1> GROUP_GENERATOR = {std::byte{2}};

using GroupNumber = std::array<std::byte, GROUP_BYTES>;

// A number of the group with its bytes in the other order: the wire has the least significant byte first, the
// arithmetic the most significant.
GroupNumber ReverseBytes(const GroupNumber &number)
{
    GroupNumber reversed;
    std::reverse_copy(number.begin(), number.end(), reversed.begin());
    return reversed;
}

// base to the power of exponent modulo the prime; base has the most significant byte first, exponent and power the
// least.
bool ComputeGroupPower(std::span<const std::byte> base, const GroupNumber &exponent, GroupNumber *power)
{
    GroupNumber result;
    if (!crypto::bignum::ComputeModularPower(base, ReverseBytes(exponent), std::as_bytes(std::span(GROUP_PRIME)), result))
        return false;
    *power = ReverseBytes(result);
    return true;
}

}  // namespace

bool ComputePublicValue(const PrivateValue &privateValue, PublicValue *publicValue)
{
    return ComputeGroupPower(GROUP_GENERATOR, privateValue, publicValue);
}

bool IsValidPublicValue(const PublicValue &publicValue)
{
    GroupNumber value = ReverseBytes(publicValue);
    // 0 and 1: every byte but the last is 0 and the last is 0 or 1.
    bool highBytesAreZero = std::all_of(value.begin(), value.end() - 1, [](std::byte item) {
        return item == std::byte{0};
    });
    if (highBytesAreZero && static_cast<uint8_t>(value.back()) <= 1)
        return false;
    // The prime is odd, so the prime minus 1 differs from it in the last byte only.
    GroupNumber limit;
    std::transform(GROUP_PRIME.begin(), GROUP_PRIME.end(), limit.begin(), [](uint8_t item) {
        return static_cast<std::byte>(item);
    });
    limit.back() = static_cast<std::byte>(GROUP_PRIME.back() - 1);
    return std::lexicographical_compare(value.begin(), value.end(), limit.begin(), limit.end());
}

Result ComputeSharedSecret(const PrivateValue &privateValue, const PublicValue &peerValue, SharedSecret *secret)
{
    if (!IsValidPublicValue(peerValue))
        return Result::INVALID_PUBLIC_VALUE;
    if (!ComputeGroupPower(ReverseBytes(peerValue), privateValue, secret))
        return Result::COMPUTATION_FAILED;
    return Result::SUCCESS;
}

// --- Key derivation

namespace {

// How many HMAC values the derivation takes its keys from.
constexpr size_t DERIVATION_HASH_COUNT = 5;

}  // namespace

bool DeriveSessionKeys(std::span<const std::byte> key, std::span<const std::byte> secret, const Nonce &initiatorNonce, const Nonce &responderNonce,
                       SessionKeys *keys)
{
    if (secret.empty() || secret.size() > MAXIMUM_SECRET_BYTES)
        return false;
    // The hashed message: the secret, then both nonces.
    std::array<std::byte, MAXIMUM_SECRET_BYTES + 2 * NONCE_BYTES> message;
    std::span<std::byte> used = std::span(message).first(secret.size() + 2 * NONCE_BYTES);
    std::copy(secret.begin(), secret.end(), used.begin());
    std::copy(initiatorNonce.begin(), initiatorNonce.end(), used.begin() + secret.size());
    std::copy(responderNonce.begin(), responderNonce.end(), used.begin() + secret.size() + NONCE_BYTES);

    std::array<crypto::hash::SHA1Digest, DERIVATION_HASH_COUNT> hashes;
    for (size_t number = 0; number < DERIVATION_HASH_COUNT; number++) {
        used[0] = static_cast<std::byte>((static_cast<uint8_t>(secret[0]) + number) & 0xFF);
        hashes[number] = crypto::hash::ComputeHMACSHA1(key, used);
    }

    // Each direction: the first hash gives the authentication key and the cipher key's first four bytes, the second
    // hash the other twenty.
    DirectionKeys *directions[] = {&keys->initiatorToResponder, &keys->responderToInitiator};
    for (size_t direction = 0; direction < 2; direction++) {
        const crypto::hash::SHA1Digest &first = hashes[2 * direction];
        const crypto::hash::SHA1Digest &second = hashes[2 * direction + 1];
        DirectionKeys *target = directions[direction];
        std::copy_n(first.begin(), AUTHENTICATION_KEY_BYTES, target->authenticationKey.begin());
        std::copy(first.begin() + AUTHENTICATION_KEY_BYTES, first.end(), target->cipherKey.begin());
        std::copy(second.begin(), second.end(), target->cipherKey.begin() + (first.size() - AUTHENTICATION_KEY_BYTES));
        crypto::cipher::SetDESOddParity(target->cipherKey);
        // The last hash gives both vector bases, one after the other.
        std::copy_n(hashes[4].begin() + direction * VECTOR_BASE_BYTES, VECTOR_BASE_BYTES, target->vectorBase.begin());
    }
    return true;
}

std::span<const std::byte> GetCipherKey(const DirectionKeys &keys, BlockCipher cipher)
{
    if (cipher == BlockCipher::DES)
        return std::span(keys.cipherKey).first(crypto::cipher::DES_KEY_BYTES);
    return keys.cipherKey;
}

// --- The initiator message

namespace {

// Offsets in the initiator entry, from its start.
constexpr size_t INITIATOR_ENTRY_BYTES = 24;
constexpr size_t INITIATOR_LOGON_OFFSET = 6;
constexpr size_t INITIATOR_INDEX_OFFSET = 8;
constexpr size_t INITIATOR_NONCE_OFFSET = 12;
constexpr size_t INITIATOR_SLOTS_OFFSET = 20;
constexpr size_t PUBLIC_VALUE_ENTRY_BYTES = ENTRY_HEADER_BYTES + GROUP_BYTES;
static_assert(INITIATOR_ENTRY_BYTES + PUBLIC_VALUE_ENTRY_BYTES == INITIATOR_HEAD_BYTES);

// The size of the padding entry, header included, that follows an AP-REQ of requestBytes: what is missing to
// FULL_DATAGRAM_BYTES, or 0 when that is less than an entry's header.
size_t GetPaddingEntryBytes(size_t requestBytes)
{
    size_t used = EXCHANGE_MARKER_BYTES + INITIATOR_HEAD_BYTES + ENTRY_HEADER_BYTES + requestBytes;
    if (used + ENTRY_HEADER_BYTES > FULL_DATAGRAM_BYTES)
        return 0;
    return FULL_DATAGRAM_BYTES - used;
}

}  // namespace

std::byte MakeUserSlot(uint8_t userFlags, uint8_t ticketPosition)
{
    constexpr uint8_t PORT_IN_USE = 0x20;
    return static_cast<std::byte>((userFlags & 0x1F) | PORT_IN_USE | ((ticketPosition & 3) << 6));
}

InitiatorHead BuildInitiatorHead(const InitiatorFields &fields)
{
    InitiatorHead head{};
    std::span<std::byte> entry = head;
    WriteEntryHeader(entry, ENTRY_GATEWAY_INITIATOR, INITIATOR_ENTRY_BYTES - ENTRY_HEADER_BYTES);
    WriteLittleEndian16(entry.subspan(INITIATOR_LOGON_OFFSET), fields.logonGateway ? 1 : 0);
    std::copy(fields.initiatorIndex.begin(), fields.initiatorIndex.end(), entry.begin() + INITIATOR_INDEX_OFFSET);
    std::copy(fields.initiatorNonce.begin(), fields.initiatorNonce.end(), entry.begin() + INITIATOR_NONCE_OFFSET);
    std::copy(fields.userSlots.begin(), fields.userSlots.end(), entry.begin() + INITIATOR_SLOTS_OFFSET);
    std::span<std::byte> valueEntry = entry.subspan(INITIATOR_ENTRY_BYTES);
    WriteEntryHeader(valueEntry, ENTRY_PUBLIC_VALUE, GROUP_BYTES);
    std::copy(fields.publicValue.begin(), fields.publicValue.end(), valueEntry.begin() + ENTRY_HEADER_BYTES);
    return head;
}

ExchangeChecksum ComputeExchangeChecksum(std::span<const std::byte> gatewayKey, std::span<const std::byte> authenticatedBytes)
{
    return crypto::hash::ComputeHMACSHA1(gatewayKey, authenticatedBytes);
}

size_t GetInitiatorPaddingBytes(size_t requestBytes)
{
    size_t entryBytes = GetPaddingEntryBytes(requestBytes);
    if (entryBytes == 0)
        return 0;
    return entryBytes - ENTRY_HEADER_BYTES;
}

Result BuildInitiatorMessage(const InitiatorHead &head, std::span<const std::byte> apRequest, std::span<const std::byte> padding,
                             std::span<std::byte> output, size_t *size)
{
    if (apRequest.empty() || apRequest.size() > MAXIMUM_ENTRY_BODY_BYTES)
        return Result::INVALID_PARAMETER;
    size_t paddingEntryBytes = GetPaddingEntryBytes(apRequest.size());
    size_t paddingBytes = GetInitiatorPaddingBytes(apRequest.size());
    if (padding.size() < paddingBytes)
        return Result::INVALID_PARAMETER;
    size_t total = EXCHANGE_MARKER_BYTES + INITIATOR_HEAD_BYTES + ENTRY_HEADER_BYTES + apRequest.size() + paddingEntryBytes;
    if (output.size() < total)
        return Result::BUFFER_TOO_SMALL;

    std::fill_n(output.begin(), EXCHANGE_MARKER_BYTES, std::byte{0});
    std::span<std::byte> rest = output.subspan(EXCHANGE_MARKER_BYTES);
    std::copy(head.begin(), head.end(), rest.begin());
    rest = rest.subspan(INITIATOR_HEAD_BYTES);
    WriteEntryHeader(rest, ENTRY_KERBEROS_REQUEST, apRequest.size());
    std::copy(apRequest.begin(), apRequest.end(), rest.begin() + ENTRY_HEADER_BYTES);
    rest = rest.subspan(ENTRY_HEADER_BYTES + apRequest.size());
    if (paddingEntryBytes != 0) {
        WriteEntryHeader(rest, ENTRY_PADDING, paddingBytes);
        std::copy_n(padding.begin(), paddingBytes, rest.begin() + ENTRY_HEADER_BYTES);
    }
    *size = total;
    return Result::SUCCESS;
}

Result ParseInitiatorMessage(std::span<const std::byte> datagram, InitiatorMessage *message)
{
    std::span<const std::byte> entries;
    Result found = FindEntries(datagram, &entries);
    if (found != Result::SUCCESS)
        return found;
    EntryReader reader(entries);
    Entry initiator;
    if (reader.ReadNext(&initiator) != ReadStep::ITEM)
        return Result::MALFORMED;
    if (initiator.type != ENTRY_GATEWAY_INITIATOR)
        return Result::UNEXPECTED_MESSAGE;
    if (initiator.whole.size() != INITIATOR_ENTRY_BYTES)
        return Result::MALFORMED;
    Entry value;
    if (reader.ReadNext(&value) != ReadStep::ITEM || value.type != ENTRY_PUBLIC_VALUE || value.body.size() != GROUP_BYTES)
        return Result::MALFORMED;
    Entry request;
    if (reader.ReadNext(&request) != ReadStep::ITEM || request.type != ENTRY_KERBEROS_REQUEST || request.body.empty())
        return Result::MALFORMED;
    Entry padding;
    ReadStep afterRequest = reader.ReadNext(&padding);
    if (afterRequest == ReadStep::ITEM) {
        if (padding.type != ENTRY_PADDING || reader.ReadNext(&padding) != ReadStep::END)
            return Result::MALFORMED;
    }

    InitiatorFields &fields = message->fields;
    fields.logonGateway = ReadLittleEndian16(initiator.whole.subspan(INITIATOR_LOGON_OFFSET)) == 1;
    std::copy_n(initiator.whole.begin() + INITIATOR_INDEX_OFFSET, fields.initiatorIndex.size(), fields.initiatorIndex.begin());
    std::copy_n(initiator.whole.begin() + INITIATOR_NONCE_OFFSET, fields.initiatorNonce.size(), fields.initiatorNonce.begin());
    std::copy_n(initiator.whole.begin() + INITIATOR_SLOTS_OFFSET, fields.userSlots.size(), fields.userSlots.begin());
    std::copy(value.body.begin(), value.body.end(), fields.publicValue.begin());
    if (!IsValidPublicValue(fields.publicValue))
        return Result::INVALID_PUBLIC_VALUE;
    message->authenticatedBytes = entries.first(INITIATOR_HEAD_BYTES);
    message->apRequest = request.body;
    message->paddingBytes = afterRequest == ReadStep::ITEM ? padding.body.size() : 0;
    return Result::SUCCESS;
}

// --- The responder message

namespace {

// Offsets in the responder entry, from its start.
constexpr size_t RESPONDER_CIPHER_OFFSET = 6;
constexpr size_t RESPONDER_INITIATOR_INDEX_OFFSET = 8;
constexpr size_t RESPONDER_INDEX_OFFSET = 12;
constexpr size_t RESPONDER_INITIATOR_NONCE_OFFSET = 16;
constexpr size_t RESPONDER_NONCE_OFFSET = 24;
constexpr size_t RESPONDER_DESCRIPTION_OFFSET = 32;
static_assert(RESPONDER_DESCRIPTION_OFFSET + SEALED_DESCRIPTION_BYTES == RESPONDER_ENTRY_BYTES);

// Offsets in the console's description once decrypted.
constexpr size_t DESCRIPTION_ADDRESS_OFFSET = 20;
constexpr size_t DESCRIPTION_PORT_OFFSET = 24;
constexpr size_t DESCRIPTION_LOSS_TIMEOUT_OFFSET = 26;
constexpr size_t DESCRIPTION_PULSE_PERIOD_OFFSET = 28;
constexpr size_t DESCRIPTION_ZERO_OFFSET = 30;

// The cipher a response's choice word names: DES when bit 0 is set, else triple DES when bit 1 is.
bool ReadCipherChoice(uint16_t choice, BlockCipher *cipher)
{
    if ((choice & CIPHER_CHOICE_DES) != 0) {
        *cipher = BlockCipher::DES;
        return true;
    }
    if ((choice & CIPHER_CHOICE_TRIPLE_DES) != 0) {
        *cipher = BlockCipher::TRIPLE_DES;
        return true;
    }
    return false;
}

// A valid index has a zero first byte, where a packet's flags go, and is not zero as a whole.
bool IsValidSecurityIndex(const SecurityIndex &index)
{
    return index[0] == std::byte{0} && index != SecurityIndex{};
}

}  // namespace

bool IsChallengeSize(size_t bodyBytes)
{
    return bodyBytes >= MINIMUM_CHALLENGE_BYTES && bodyBytes <= MAXIMUM_CHALLENGE_BYTES && bodyBytes % 8 == 0;
}

Result ParseResponderMessage(std::span<const std::byte> datagram, const SecurityIndex &expectedIndex, const Nonce &expectedNonce, bool logonGateway,
                             ResponderMessage *message)
{
    std::span<const std::byte> entries;
    Result found = FindEntries(datagram, &entries);
    if (found != Result::SUCCESS)
        return found;
    EntryReader reader(entries);
    Entry responder;
    if (reader.ReadNext(&responder) != ReadStep::ITEM)
        return Result::MALFORMED;
    if (responder.type != ENTRY_GATEWAY_RESPONDER)
        return Result::UNEXPECTED_MESSAGE;
    if (responder.whole.size() < RESPONDER_ENTRY_BYTES)
        return Result::MALFORMED;

    std::span<const std::byte> fields = responder.whole;
    message->cipherChoice = ReadLittleEndian16(fields.subspan(RESPONDER_CIPHER_OFFSET));
    std::copy_n(fields.begin() + RESPONDER_INITIATOR_INDEX_OFFSET, message->initiatorIndex.size(), message->initiatorIndex.begin());
    std::copy_n(fields.begin() + RESPONDER_INDEX_OFFSET, message->responderIndex.size(), message->responderIndex.begin());
    std::copy_n(fields.begin() + RESPONDER_INITIATOR_NONCE_OFFSET, NONCE_BYTES, message->initiatorNonce.begin());
    std::copy_n(fields.begin() + RESPONDER_NONCE_OFFSET, NONCE_BYTES, message->responderNonce.begin());
    std::copy_n(fields.begin() + RESPONDER_DESCRIPTION_OFFSET, SEALED_DESCRIPTION_BYTES, message->sealedDescription.begin());
    if (message->initiatorIndex != expectedIndex)
        return Result::WRONG_SECURITY_INDEX;
    if (message->initiatorNonce != expectedNonce)
        return Result::WRONG_NONCE;
    if (!IsValidSecurityIndex(message->responderIndex))
        return Result::MALFORMED;

    // The entries after the responder's: the first public value counts, a challenge may be anywhere among them (a
    // well-sized one from the sign-in's gateway; any other is skipped), and the AP-REP is the last one and the only one
    // of its type.
    bool hasPublicValue = false;
    bool hasReply = false;
    message->hasIntegrityChallenge = false;
    Entry entry;
    while (reader.ReadNext(&entry) == ReadStep::ITEM) {
        if (hasReply)
            return Result::MALFORMED;
        if (entry.type == ENTRY_PUBLIC_VALUE && !hasPublicValue) {
            if (entry.body.size() != GROUP_BYTES)
                return Result::MALFORMED;
            std::copy(entry.body.begin(), entry.body.end(), message->publicValue.begin());
            hasPublicValue = true;
        } else if (entry.type == ENTRY_INTEGRITY_CHALLENGE && logonGateway && IsChallengeSize(entry.body.size())) {
            message->hasIntegrityChallenge = true;
        } else if (entry.type == ENTRY_KERBEROS_REPLY) {
            hasReply = true;
        }
    }
    if (!hasPublicValue)
        return Result::MALFORMED;
    if (!IsValidPublicValue(message->publicValue))
        return Result::INVALID_PUBLIC_VALUE;
    if (!hasReply || entry.body.empty())
        return Result::MALFORMED;
    message->authenticatedBytes = entries.first(entries.size() - entry.whole.size());
    message->apReply = entry.body;
    return Result::SUCCESS;
}

Result CompleteExchange(const ResponderMessage &message, std::span<const std::byte> gatewayKey, const PrivateValue &privateValue,
                        const ExchangeChecksum &replySubkey, Association *association)
{
    ExchangeChecksum checksum = ComputeExchangeChecksum(gatewayKey, message.authenticatedBytes);
    if (!AreBytesEqual(checksum, replySubkey))
        return Result::AUTHENTICATION_FAILED;
    BlockCipher cipher;
    if (!ReadCipherChoice(message.cipherChoice, &cipher))
        return Result::UNSUPPORTED_CIPHER;
    SharedSecret secret;
    Result shared = ComputeSharedSecret(privateValue, message.publicValue, &secret);
    if (shared != Result::SUCCESS)
        return shared;
    SessionKeys keys;
    if (!DeriveSessionKeys(gatewayKey, secret, message.initiatorNonce, message.responderNonce, &keys))
        return Result::COMPUTATION_FAILED;

    // The description is encrypted in CBC mode with the responder's nonce as the initialization vector; its last two
    // bytes are zero when the keys are right.
    std::array<std::byte, SEALED_DESCRIPTION_BYTES> description;
    if (!crypto::cipher::DecryptBlocks(cipher, GetCipherKey(keys.responderToInitiator, cipher), message.responderNonce, message.sealedDescription,
                                       description))
        return Result::COMPUTATION_FAILED;
    std::span<const std::byte> fields = description;
    if (ReadLittleEndian16(fields.subspan(DESCRIPTION_ZERO_OFFSET)) != 0)
        return Result::DECRYPTION_FAILED;
    if (message.hasIntegrityChallenge)
        return Result::INTEGRITY_CHALLENGE_REFUSED;

    association->cipher = cipher;
    association->responderIndex = message.responderIndex;
    association->keys = keys;
    ConsoleDescription &console = association->console;
    std::copy_n(fields.begin(), console.identification.size(), console.identification.begin());
    std::copy_n(fields.begin() + DESCRIPTION_ADDRESS_OFFSET, console.publicAddress.size(), console.publicAddress.begin());
    console.publicPort = ReadBigEndian16(fields.subspan(DESCRIPTION_PORT_OFFSET));
    console.lossTimeoutSeconds = ReadLittleEndian16(fields.subspan(DESCRIPTION_LOSS_TIMEOUT_OFFSET));
    console.pulsePeriodSeconds = ReadLittleEndian16(fields.subspan(DESCRIPTION_PULSE_PERIOD_OFFSET));
    return Result::SUCCESS;
}

Result BuildResponderHead(const ResponderFields &fields, const DirectionKeys &responderKeys, std::span<std::byte> output, size_t *size)
{
    BlockCipher cipher;
    if (!ReadCipherChoice(fields.cipherChoice, &cipher) || !IsValidSecurityIndex(fields.responderIndex))
        return Result::INVALID_PARAMETER;
    size_t challengeBytes = fields.integrityChallenge.size();
    bool hasChallenge = challengeBytes != 0;
    if (challengeBytes > MAXIMUM_ENTRY_BODY_BYTES)
        return Result::INVALID_PARAMETER;
    size_t total = EXCHANGE_MARKER_BYTES + RESPONDER_ENTRY_BYTES + PUBLIC_VALUE_ENTRY_BYTES + (hasChallenge ? ENTRY_HEADER_BYTES + challengeBytes : 0);
    if (output.size() < total)
        return Result::BUFFER_TOO_SMALL;

    std::array<std::byte, SEALED_DESCRIPTION_BYTES> description{};
    std::span<std::byte> plain = description;
    const ConsoleDescription &console = fields.console;
    std::copy(console.identification.begin(), console.identification.end(), plain.begin());
    std::copy(console.publicAddress.begin(), console.publicAddress.end(), plain.begin() + DESCRIPTION_ADDRESS_OFFSET);
    WriteBigEndian16(plain.subspan(DESCRIPTION_PORT_OFFSET), console.publicPort);
    WriteLittleEndian16(plain.subspan(DESCRIPTION_LOSS_TIMEOUT_OFFSET), console.lossTimeoutSeconds);
    WriteLittleEndian16(plain.subspan(DESCRIPTION_PULSE_PERIOD_OFFSET), console.pulsePeriodSeconds);

    std::fill_n(output.begin(), EXCHANGE_MARKER_BYTES + RESPONDER_ENTRY_BYTES, std::byte{0});
    std::span<std::byte> entry = output.subspan(EXCHANGE_MARKER_BYTES);
    WriteEntryHeader(entry, ENTRY_GATEWAY_RESPONDER, RESPONDER_ENTRY_BYTES - ENTRY_HEADER_BYTES);
    WriteLittleEndian16(entry.subspan(RESPONDER_CIPHER_OFFSET), fields.cipherChoice);
    std::copy(fields.initiatorIndex.begin(), fields.initiatorIndex.end(), entry.begin() + RESPONDER_INITIATOR_INDEX_OFFSET);
    std::copy(fields.responderIndex.begin(), fields.responderIndex.end(), entry.begin() + RESPONDER_INDEX_OFFSET);
    std::copy(fields.initiatorNonce.begin(), fields.initiatorNonce.end(), entry.begin() + RESPONDER_INITIATOR_NONCE_OFFSET);
    std::copy(fields.responderNonce.begin(), fields.responderNonce.end(), entry.begin() + RESPONDER_NONCE_OFFSET);
    if (!crypto::cipher::EncryptBlocks(cipher, GetCipherKey(responderKeys, cipher), fields.responderNonce, description,
                                       entry.subspan(RESPONDER_DESCRIPTION_OFFSET, SEALED_DESCRIPTION_BYTES)))
        return Result::COMPUTATION_FAILED;

    std::span<std::byte> valueEntry = entry.subspan(RESPONDER_ENTRY_BYTES);
    WriteEntryHeader(valueEntry, ENTRY_PUBLIC_VALUE, GROUP_BYTES);
    std::copy(fields.publicValue.begin(), fields.publicValue.end(), valueEntry.begin() + ENTRY_HEADER_BYTES);
    if (hasChallenge) {
        std::span<std::byte> challengeEntry = valueEntry.subspan(PUBLIC_VALUE_ENTRY_BYTES);
        WriteEntryHeader(challengeEntry, ENTRY_INTEGRITY_CHALLENGE, challengeBytes);
        std::copy(fields.integrityChallenge.begin(), fields.integrityChallenge.end(), challengeEntry.begin() + ENTRY_HEADER_BYTES);
    }
    *size = total;
    return Result::SUCCESS;
}

Result AppendKerberosReply(std::span<const std::byte> apReply, std::span<std::byte> output, size_t *size)
{
    if (apReply.empty() || apReply.size() > MAXIMUM_ENTRY_BODY_BYTES || *size > output.size())
        return Result::INVALID_PARAMETER;
    if (output.size() - *size < ENTRY_HEADER_BYTES + apReply.size())
        return Result::BUFFER_TOO_SMALL;
    std::span<std::byte> entry = output.subspan(*size);
    WriteEntryHeader(entry, ENTRY_KERBEROS_REPLY, apReply.size());
    std::copy(apReply.begin(), apReply.end(), entry.begin() + ENTRY_HEADER_BYTES);
    *size += ENTRY_HEADER_BYTES + apReply.size();
    return Result::SUCCESS;
}

}  // namespace xodk::online::gateway
