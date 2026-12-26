// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Proving a ticket to the service it is for (online/kerberos/kerberos.h): the AP-REQ a TGS request carries and the
// AP-REQ and AP-REP of the security gateway's key exchange. From RFC 4120 sections 5.5 and 5.2.9:
//     AP-REQ        ::= [APPLICATION 14] SEQUENCE { pvno [0] INTEGER, msg-type [1] INTEGER, ap-options [2] APOptions,
//                                  ticket [3] Ticket, authenticator [4] EncryptedData }
//     Authenticator ::= [APPLICATION 2] SEQUENCE { authenticator-vno [0] INTEGER, crealm [1] Realm,
//                                  cname [2] PrincipalName, cksum [3] Checksum OPTIONAL, cusec [4] Microseconds,
//                                  ctime [5] KerberosTime, subkey [6] EncryptionKey OPTIONAL,
//                                  seq-number [7] UInt32 OPTIONAL, ... }
//     Checksum      ::= SEQUENCE { cksumtype [0] Int32, checksum [1] OCTET STRING }
//     AP-REP        ::= [APPLICATION 15] SEQUENCE { pvno [0] INTEGER, msg-type [1] INTEGER, enc-part [2] EncryptedData }
//     EncAPRepPart  ::= [APPLICATION 27] SEQUENCE { ctime [0] KerberosTime, cusec [1] Microseconds,
//                                  subkey [2] EncryptionKey OPTIONAL, seq-number [3] UInt32 OPTIONAL }

#include "online/kerberos/kerberos.h"

#include <algorithm>
#include <cstring>
#include "online/kerberos/message_parts.h"

namespace xodk::online::kerberos {

namespace {

constexpr uint8_t TICKET_NUMBER = 1;
constexpr uint8_t AUTHENTICATOR_NUMBER = 2;
constexpr uint8_t AP_REQUEST_NUMBER = 14;
constexpr uint8_t AP_REPLY_NUMBER = 15;
constexpr uint8_t AP_REPLY_PART_NUMBER = 27;

// Room for an authenticator or a reply part in the clear: two names, a realm, a checksum or key and the times.
constexpr size_t MAX_PLAIN_PART_BYTES = 512;

// A FILETIME without what Kerberos does not send: the part of it below a microsecond.
uint64_t TruncateTime(uint64_t fileTime)
{
    return fileTime - fileTime % FILETIME_PER_MICROSECOND;
}

}  // namespace

// --- The authenticator

Result BuildAuthenticator(const Authenticator &authenticator, std::span<std::byte> buffer, size_t *size)
{
    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(AUTHENTICATOR_NUMBER));
    size_t sequence = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedInteger(0, PROTOCOL_VERSION);
    writer.WriteTaggedText(1, GetText(authenticator.clientRealm));
    size_t name = writer.Begin(ContextTag(2));
    WritePrincipalName(&writer, authenticator.clientName);
    writer.End(name);
    if (authenticator.hasChecksum) {
        size_t tagged = writer.Begin(ContextTag(3));
        size_t checksum = writer.Begin(TAG_SEQUENCE);
        writer.WriteTaggedInteger(0, authenticator.checksumType);
        writer.WriteTaggedOctetString(1, authenticator.checksum);
        writer.End(checksum);
        writer.End(tagged);
    }
    writer.WriteTaggedInteger(4, GetMicroseconds(authenticator.clientTime));
    writer.WriteTaggedTime(5, authenticator.clientTime);
    if (authenticator.hasSequenceNumber)
        writer.WriteTaggedInteger(7, authenticator.sequenceNumber);
    writer.End(sequence);
    writer.End(application);
    return FinishMessage(writer, size);
}

Result ParseAuthenticator(std::span<const std::byte> plain, Authenticator *authenticator)
{
    *authenticator = Authenticator{};
    bool valid = true;
    DERReader sequence = EnterMessage(plain, AUTHENTICATOR_NUMBER, &valid);
    int64_t version = sequence.ReadTaggedInteger(0);
    sequence.ReadTaggedText(1, authenticator->clientRealm);
    DERReader name = sequence.Enter(ContextTag(2));
    ReadPrincipalName(&name, &authenticator->clientName);
    name.ExpectEnd();
    authenticator->hasChecksum = sequence.HasTag(ContextTag(3));
    if (authenticator->hasChecksum) {
        DERReader tagged = sequence.Enter(ContextTag(3));
        DERReader checksum = tagged.Enter(TAG_SEQUENCE);
        tagged.ExpectEnd();
        authenticator->checksumType = checksum.ReadTaggedInt32(0);
        authenticator->checksum = checksum.ReadTaggedOctetString(1);
    }
    int64_t microseconds = sequence.ReadTaggedInteger(4);
    authenticator->clientTime = CombineTime(sequence.ReadTaggedTime(5), microseconds, &valid);
    if (sequence.HasTag(ContextTag(6)))
        sequence.Skip();
    authenticator->hasSequenceNumber = sequence.HasTag(ContextTag(7));
    if (authenticator->hasSequenceNumber)
        authenticator->sequenceNumber = sequence.ReadTaggedUInt32(7);
    if (!valid) {
        *authenticator = Authenticator{};
        return Result::MALFORMED;
    }
    if (version != PROTOCOL_VERSION) {
        *authenticator = Authenticator{};
        return Result::WRONG_MESSAGE;
    }
    return Result::SUCCESS;
}

// --- AP-REQ

Result ParseAPRequest(std::span<const std::byte> encoded, APRequest *request)
{
    *request = APRequest{};
    bool valid = true;
    DERReader message = EnterMessage(encoded, AP_REQUEST_NUMBER, &valid);
    int64_t version = message.ReadTaggedInteger(0);
    int64_t statedType = message.ReadTaggedInteger(1);
    request->options = message.ReadTaggedBitFlags(2);
    DERReader ticket = message.Enter(ContextTag(3));
    request->ticket = ticket.ReadWhole(ApplicationTag(TICKET_NUMBER));
    ticket.ExpectEnd();
    DERReader encrypted = message.Enter(ContextTag(4));
    request->authenticator = ReadEncryptedData(&encrypted);
    encrypted.ExpectEnd();
    if (!valid) {
        *request = APRequest{};
        return Result::MALFORMED;
    }
    if (version != PROTOCOL_VERSION || statedType != AP_REQUEST_NUMBER) {
        *request = APRequest{};
        return Result::WRONG_MESSAGE;
    }
    return Result::SUCCESS;
}

Result BuildAPRequest(uint32_t options, std::span<const std::byte> ticket, const Authenticator &authenticator, const Key &key, uint32_t usage,
                      const Confounder &confounder, std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    if (ticket.empty() || ticket.size() > MAX_TICKET_BYTES)
        return Result::INVALID_INPUT;
    std::array<std::byte, MAX_PLAIN_PART_BYTES> plain;
    size_t plainBytes;
    if (BuildAuthenticator(authenticator, plain, &plainBytes) != Result::SUCCESS)
        return Result::INVALID_INPUT;
    std::array<std::byte, MAX_PLAIN_PART_BYTES + ENCRYPTION_OVERHEAD_BYTES> cipher;
    std::span<std::byte> encrypted = std::span(cipher).first(plainBytes + ENCRYPTION_OVERHEAD_BYTES);
    if (!EncryptMessage(key, usage, confounder, std::span(plain).first(plainBytes), encrypted))
        return Result::INVALID_INPUT;

    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(AP_REQUEST_NUMBER));
    size_t message = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedInteger(0, PROTOCOL_VERSION);
    writer.WriteTaggedInteger(1, AP_REQUEST_NUMBER);
    writer.WriteTaggedBitFlags(2, options);
    size_t ticketTagged = writer.Begin(ContextTag(3));
    writer.WriteEncoded(ticket);
    writer.End(ticketTagged);
    size_t encryptedTagged = writer.Begin(ContextTag(4));
    WriteEncryptedData(&writer, EncryptedData{.encryptionType = ENCRYPTION_RC4_HMAC, .cipher = encrypted});
    writer.End(encryptedTagged);
    writer.End(message);
    writer.End(application);
    return FinishMessage(writer, size);
}

Result BuildGatewayRequest(const TicketGrant &serviceTicket, std::span<const std::byte> checksum, uint64_t now, const Confounder &confounder,
                           std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    if (serviceTicket.ticketBytes > MAX_TICKET_BYTES)
        return Result::INVALID_INPUT;
    Authenticator authenticator;
    authenticator.clientRealm = serviceTicket.clientRealm;
    authenticator.clientName = serviceTicket.clientName;
    authenticator.hasChecksum = true;
    authenticator.checksumType = CHECKSUM_KEY_EXCHANGE;
    authenticator.checksum = checksum;
    authenticator.clientTime = now;
    authenticator.hasSequenceNumber = true;
    authenticator.sequenceNumber = 0;
    return BuildAPRequest(OPTION_MUTUAL_AUTHENTICATION, std::span(serviceTicket.ticket).first(serviceTicket.ticketBytes), authenticator,
                          serviceTicket.sessionKey, USAGE_GATEWAY_AUTHENTICATOR, confounder, buffer, size);
}

// --- AP-REP

namespace {

Result BuildAPReplyPart(const APReplyPart &part, std::span<std::byte> buffer, size_t *size)
{
    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(AP_REPLY_PART_NUMBER));
    size_t sequence = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedTime(0, part.clientTime);
    writer.WriteTaggedInteger(1, GetMicroseconds(part.clientTime));
    if (part.hasSubkey) {
        size_t tagged = writer.Begin(ContextTag(2));
        size_t key = writer.Begin(TAG_SEQUENCE);
        writer.WriteTaggedInteger(0, part.subkeyType);
        writer.WriteTaggedOctetString(1, part.subkey);
        writer.End(key);
        writer.End(tagged);
    }
    if (part.hasSequenceNumber)
        writer.WriteTaggedInteger(3, part.sequenceNumber);
    writer.End(sequence);
    writer.End(application);
    return FinishMessage(writer, size);
}

Result ParseAPReplyPart(std::span<const std::byte> plain, APReplyPart *part)
{
    *part = APReplyPart{};
    bool valid = true;
    DERReader sequence = EnterMessage(plain, AP_REPLY_PART_NUMBER, &valid);
    uint64_t seconds = sequence.ReadTaggedTime(0);
    part->clientTime = CombineTime(seconds, sequence.ReadTaggedInteger(1), &valid);
    part->hasSubkey = sequence.HasTag(ContextTag(2));
    if (part->hasSubkey) {
        DERReader tagged = sequence.Enter(ContextTag(2));
        DERReader key = tagged.Enter(TAG_SEQUENCE);
        tagged.ExpectEnd();
        part->subkeyType = key.ReadTaggedInt32(0);
        part->subkey = key.ReadTaggedOctetString(1);
    }
    part->hasSequenceNumber = sequence.HasTag(ContextTag(3));
    if (part->hasSequenceNumber)
        part->sequenceNumber = sequence.ReadTaggedUInt32(3);
    if (!valid) {
        *part = APReplyPart{};
        return Result::MALFORMED;
    }
    return Result::SUCCESS;
}

}  // namespace

Result BuildAPReply(const APReplyPart &part, const Key &key, uint32_t usage, const Confounder &confounder, std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    std::array<std::byte, MAX_PLAIN_PART_BYTES> plain;
    size_t plainBytes;
    if (BuildAPReplyPart(part, plain, &plainBytes) != Result::SUCCESS)
        return Result::INVALID_INPUT;
    std::array<std::byte, MAX_PLAIN_PART_BYTES + ENCRYPTION_OVERHEAD_BYTES> cipher;
    std::span<std::byte> encrypted = std::span(cipher).first(plainBytes + ENCRYPTION_OVERHEAD_BYTES);
    if (!EncryptMessage(key, usage, confounder, std::span(plain).first(plainBytes), encrypted))
        return Result::INVALID_INPUT;

    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(AP_REPLY_NUMBER));
    size_t message = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedInteger(0, PROTOCOL_VERSION);
    writer.WriteTaggedInteger(1, AP_REPLY_NUMBER);
    size_t encryptedTagged = writer.Begin(ContextTag(2));
    WriteEncryptedData(&writer, EncryptedData{.encryptionType = ENCRYPTION_RC4_HMAC, .cipher = encrypted});
    writer.End(encryptedTagged);
    writer.End(message);
    writer.End(application);
    return FinishMessage(writer, size);
}

Result ReadGatewayReply(std::span<const std::byte> encoded, const Key &gatewayKey, std::span<const uint64_t> requestTimes, std::span<std::byte> subkey)
{
    bool valid = true;
    DERReader message = EnterMessage(encoded, AP_REPLY_NUMBER, &valid);
    int64_t version = message.ReadTaggedInteger(0);
    int64_t statedType = message.ReadTaggedInteger(1);
    DERReader encryptedTagged = message.Enter(ContextTag(2));
    EncryptedData encrypted = ReadEncryptedData(&encryptedTagged);
    encryptedTagged.ExpectEnd();
    if (!valid)
        return Result::MALFORMED;
    if (version != PROTOCOL_VERSION || statedType != AP_REPLY_NUMBER)
        return Result::WRONG_MESSAGE;
    if (encrypted.encryptionType != ENCRYPTION_RC4_HMAC)
        return Result::UNSUPPORTED_ENCRYPTION;
    std::array<std::byte, MAX_PLAIN_PART_BYTES> work;
    std::span<const std::byte> plain;
    if (!DecryptMessage(gatewayKey, USAGE_GATEWAY_REPLY, encrypted.cipher, work, &plain))
        return Result::INTEGRITY_FAILED;
    APReplyPart part;
    Result result = ParseAPReplyPart(plain, &part);
    if (result != Result::SUCCESS)
        return result;
    bool timeKnown = std::ranges::any_of(requestTimes, [&part](uint64_t requestTime) {
        return TruncateTime(requestTime) == part.clientTime;
    });
    if (!timeKnown)
        return Result::TIME_MISMATCH;
    if (!part.hasSubkey)
        return Result::MISSING_DATA;
    if (part.subkeyType != CHECKSUM_KEY_EXCHANGE)
        return Result::UNSUPPORTED_ENCRYPTION;
    if (part.subkey.size() != subkey.size())
        return Result::WRONG_SIZE;
    if (!subkey.empty())
        std::memcpy(subkey.data(), part.subkey.data(), subkey.size());
    return Result::SUCCESS;
}

}  // namespace xodk::online::kerberos
