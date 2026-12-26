// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The replies of the Kerberos servers (online/kerberos/kerberos.h). From RFC 4120 sections 5.4.2 and 5.9.1:
//     AS-REP        ::= [APPLICATION 11] KDC-REP
//     TGS-REP       ::= [APPLICATION 13] KDC-REP
//     KDC-REP       ::= SEQUENCE { pvno [0] INTEGER, msg-type [1] INTEGER, padata [2] SEQUENCE OF PA-DATA OPTIONAL,
//                                  crealm [3] Realm, cname [4] PrincipalName, ticket [5] Ticket, enc-part [6] EncryptedData }
//     EncASRepPart  ::= [APPLICATION 25] EncKDCRepPart
//     EncTGSRepPart ::= [APPLICATION 26] EncKDCRepPart
//     EncKDCRepPart ::= SEQUENCE { key [0] EncryptionKey, last-req [1] LastReq, nonce [2] UInt32,
//                                  key-expiration [3] KerberosTime OPTIONAL, flags [4] TicketFlags, authtime [5] KerberosTime,
//                                  starttime [6] KerberosTime OPTIONAL, endtime [7] KerberosTime,
//                                  renew-till [8] KerberosTime OPTIONAL, srealm [9] Realm, sname [10] PrincipalName, ... }
//     EncryptionKey ::= SEQUENCE { keytype [0] Int32, keyvalue [1] OCTET STRING }
//     KRB-ERROR     ::= [APPLICATION 30] SEQUENCE { pvno [0], msg-type [1], ctime [2] OPTIONAL, cusec [3] OPTIONAL,
//                                  stime [4] KerberosTime, susec [5] Microseconds, error-code [6] Int32,
//                                  crealm [7] OPTIONAL, cname [8] OPTIONAL, realm [9] Realm, sname [10] PrincipalName,
//                                  e-text [11] KerberosString OPTIONAL, e-data [12] OCTET STRING OPTIONAL }
// and the two fixed records this service sends encrypted in pre-authentication entries of its replies.

#include "online/kerberos/kerberos.h"

#include <algorithm>
#include <cstring>
#include "online/byte_fields.h"
#include "online/kerberos/message_parts.h"

namespace xodk::online::kerberos {

// --- Replies as their fields

namespace {

constexpr uint8_t TICKET_NUMBER = 1;
constexpr uint8_t AS_REPLY_PART_NUMBER = 25;
constexpr uint8_t TGS_REPLY_PART_NUMBER = 26;

}  // namespace

Result ParseKDCReply(std::span<const std::byte> datagram, KDCReply *reply)
{
    *reply = KDCReply{};
    MessageType type = IdentifyMessage(datagram);
    if (type != MessageType::AS_REPLY && type != MessageType::TGS_REPLY)
        return Result::WRONG_MESSAGE;
    bool valid = true;
    DERReader message = EnterMessage(datagram, static_cast<uint8_t>(type), &valid);
    int64_t version = message.ReadTaggedInteger(0);
    int64_t statedType = message.ReadTaggedInteger(1);
    if (message.HasTag(ContextTag(2))) {
        DERReader entries = message.Enter(ContextTag(2));
        ReadPreauthentication(&entries, &reply->preauthentication);
        entries.ExpectEnd();
    }
    message.ReadTaggedText(3, reply->clientRealm);
    DERReader name = message.Enter(ContextTag(4));
    ReadPrincipalName(&name, &reply->clientName);
    name.ExpectEnd();
    DERReader ticket = message.Enter(ContextTag(5));
    reply->ticket = ticket.ReadWhole(ApplicationTag(TICKET_NUMBER));
    ticket.ExpectEnd();
    // A ticket is opaque to a client but for its frame.
    static_cast<void>(EnterMessage(reply->ticket, TICKET_NUMBER, &valid));
    DERReader encrypted = message.Enter(ContextTag(6));
    reply->encryptedPart = ReadEncryptedData(&encrypted);
    encrypted.ExpectEnd();
    reply->type = type;
    if (!valid) {
        *reply = KDCReply{};
        return Result::MALFORMED;
    }
    if (version != PROTOCOL_VERSION || statedType != static_cast<int64_t>(type)) {
        *reply = KDCReply{};
        return Result::WRONG_MESSAGE;
    }
    return Result::SUCCESS;
}

Result BuildKDCReply(const KDCReply &reply, std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    if (reply.type != MessageType::AS_REPLY && reply.type != MessageType::TGS_REPLY)
        return Result::INVALID_INPUT;
    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(static_cast<uint8_t>(reply.type)));
    size_t message = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedInteger(0, PROTOCOL_VERSION);
    writer.WriteTaggedInteger(1, static_cast<int64_t>(reply.type));
    if (reply.preauthentication.count > 0) {
        size_t entries = writer.Begin(ContextTag(2));
        WritePreauthentication(&writer, reply.preauthentication);
        writer.End(entries);
    }
    writer.WriteTaggedText(3, GetText(reply.clientRealm));
    size_t name = writer.Begin(ContextTag(4));
    WritePrincipalName(&writer, reply.clientName);
    writer.End(name);
    size_t ticket = writer.Begin(ContextTag(5));
    writer.WriteEncoded(reply.ticket);
    writer.End(ticket);
    size_t encrypted = writer.Begin(ContextTag(6));
    WriteEncryptedData(&writer, reply.encryptedPart);
    writer.End(encrypted);
    writer.End(message);
    writer.End(application);
    return FinishMessage(writer, size);
}

Result BuildReplyPart(const ReplyPart &part, MessageType replyType, std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    if (replyType != MessageType::AS_REPLY && replyType != MessageType::TGS_REPLY)
        return Result::INVALID_INPUT;
    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(replyType == MessageType::AS_REPLY ? AS_REPLY_PART_NUMBER : TGS_REPLY_PART_NUMBER));
    size_t sequence = writer.Begin(TAG_SEQUENCE);
    size_t keyTagged = writer.Begin(ContextTag(0));
    size_t key = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedInteger(0, part.keyType);
    writer.WriteTaggedOctetString(1, part.key);
    writer.End(key);
    writer.End(keyTagged);
    // No last-request entries.
    size_t lastRequests = writer.Begin(ContextTag(1));
    writer.End(writer.Begin(TAG_SEQUENCE));
    writer.End(lastRequests);
    // Signed, as the request carries it: a client reads no INTEGER of more than four bytes here.
    writer.WriteTaggedInteger(2, static_cast<int32_t>(part.nonce));
    writer.WriteTaggedBitFlags(4, part.flags);
    writer.WriteTaggedTime(5, part.authenticationTime);
    if (part.hasStartTime)
        writer.WriteTaggedTime(6, part.startTime);
    writer.WriteTaggedTime(7, part.endTime);
    writer.WriteTaggedText(9, GetText(part.serviceRealm));
    size_t name = writer.Begin(ContextTag(10));
    WritePrincipalName(&writer, part.serviceName);
    writer.End(name);
    writer.End(sequence);
    writer.End(application);
    return FinishMessage(writer, size);
}

Result ParseReplyPart(std::span<const std::byte> plain, ReplyPart *part)
{
    *part = ReplyPart{};
    bool valid = true;
    bool forTGS = !plain.empty() && static_cast<uint8_t>(plain[0]) == ApplicationTag(TGS_REPLY_PART_NUMBER);
    DERReader sequence = EnterMessage(plain, forTGS ? TGS_REPLY_PART_NUMBER : AS_REPLY_PART_NUMBER, &valid);
    DERReader keyTagged = sequence.Enter(ContextTag(0));
    DERReader key = keyTagged.Enter(TAG_SEQUENCE);
    keyTagged.ExpectEnd();
    part->keyType = key.ReadTaggedInt32(0);
    part->key = key.ReadTaggedOctetString(1);
    static_cast<void>(sequence.Enter(ContextTag(1)));
    part->nonce = static_cast<uint32_t>(sequence.ReadTaggedInt32(2));
    if (sequence.HasTag(ContextTag(3)))
        sequence.Skip();
    part->flags = sequence.ReadTaggedBitFlags(4);
    part->authenticationTime = sequence.ReadTaggedTime(5);
    part->hasStartTime = sequence.HasTag(ContextTag(6));
    if (part->hasStartTime)
        part->startTime = sequence.ReadTaggedTime(6);
    part->endTime = sequence.ReadTaggedTime(7);
    if (sequence.HasTag(ContextTag(8)))
        sequence.Skip();
    sequence.ReadTaggedText(9, part->serviceRealm);
    DERReader name = sequence.Enter(ContextTag(10));
    ReadPrincipalName(&name, &part->serviceName);
    name.ExpectEnd();
    if (!valid) {
        *part = ReplyPart{};
        return Result::MALFORMED;
    }
    return Result::SUCCESS;
}

Result ReadTicketGrant(const KDCReply &reply, const Key &replyKey, std::span<const uint32_t> nonces, TicketGrant *grant)
{
    *grant = TicketGrant{};
    if (reply.ticket.empty() || reply.ticket.size() > MAX_TICKET_BYTES)
        return Result::WRONG_SIZE;
    if (reply.encryptedPart.encryptionType != ENCRYPTION_RC4_HMAC)
        return Result::UNSUPPORTED_ENCRYPTION;
    std::array<std::byte, MAX_MESSAGE_BYTES> work;
    std::span<const std::byte> plain;
    if (!DecryptMessage(replyKey, USAGE_REPLY_PART, reply.encryptedPart.cipher, work, &plain))
        return Result::INTEGRITY_FAILED;
    ReplyPart part;
    Result result = ParseReplyPart(plain, &part);
    if (result != Result::SUCCESS)
        return result;
    if (std::ranges::find(nonces, part.nonce) == nonces.end())
        return Result::NONCE_MISMATCH;
    if (part.keyType != ENCRYPTION_RC4_HMAC || part.key.size() != KEY_BYTES)
        return Result::UNSUPPORTED_ENCRYPTION;
    std::memcpy(grant->ticket.data(), reply.ticket.data(), reply.ticket.size());
    grant->ticketBytes = reply.ticket.size();
    std::memcpy(grant->sessionKey.data(), part.key.data(), KEY_BYTES);
    grant->clientName = reply.clientName;
    grant->clientRealm = reply.clientRealm;
    grant->startTime = part.hasStartTime ? part.startTime : part.authenticationTime;
    grant->endTime = part.endTime;
    return Result::SUCCESS;
}

// --- Encrypted entries of this service

namespace {

// Opens the entry of this type in a reply: EncryptedData that holds exactly recordBytes, under the nonce key of key and
// one of nonces. *record is then the part of work that holds the record.
Result OpenEntry(const KDCReply &reply, int32_t type, size_t recordBytes, const Key &key, uint32_t usage, std::span<const uint32_t> nonces,
                 std::span<std::byte> work, std::span<const std::byte> *record)
{
    *record = {};
    const PreauthenticationEntry *entry = FindPreauthentication(reply.preauthentication, type);
    if (entry == nullptr)
        return Result::MISSING_DATA;
    EncryptedData data;
    Result result = ParseEncryptedData(entry->value, &data);
    if (result != Result::SUCCESS)
        return result;
    if (data.encryptionType != ENCRYPTION_RC4_HMAC)
        return Result::UNSUPPORTED_ENCRYPTION;
    if (data.cipher.size() != recordBytes + ENCRYPTION_OVERHEAD_BYTES)
        return Result::WRONG_SIZE;
    for (uint32_t nonce : nonces) {
        if (DecryptMessage(DeriveNonceKey(key, nonce), usage, data.cipher, work, record))
            return Result::SUCCESS;
    }
    return Result::INTEGRITY_FAILED;
}

}  // namespace

// --- A machine's new account
//
// The record, 84 bytes: machine id (8), name (16), domain (20), realm (24), key (16).

namespace {

constexpr size_t MACHINE_ID_OFFSET = 0x00;
constexpr size_t MACHINE_NAME_OFFSET = 0x08;
constexpr size_t MACHINE_DOMAIN_OFFSET = 0x18;
constexpr size_t MACHINE_REALM_OFFSET = 0x2C;
constexpr size_t MACHINE_KEY_OFFSET = 0x44;

static_assert(MACHINE_KEY_OFFSET + KEY_BYTES == ACCOUNT_CREATION_BYTES);

}  // namespace

void WriteAccountCreation(const keys::AccountRecord &account, std::span<std::byte, ACCOUNT_CREATION_BYTES> record)
{
    WriteLittleEndian<uint64_t>(record, MACHINE_ID_OFFSET, account.userId);
    WriteField(record, MACHINE_NAME_OFFSET, account.gamertag);
    WriteField(record, MACHINE_DOMAIN_OFFSET, account.domain);
    WriteField(record, MACHINE_REALM_OFFSET, account.realm);
    WriteField(record, MACHINE_KEY_OFFSET, account.key);
}

Result ParseAccountCreation(std::span<const std::byte> record, keys::AccountRecord *account)
{
    *account = keys::AccountRecord{};
    if (record.size() != ACCOUNT_CREATION_BYTES)
        return Result::WRONG_SIZE;
    keys::AccountRecord read;
    read.userId = ReadLittleEndian<uint64_t>(record, MACHINE_ID_OFFSET);
    ReadField(record, MACHINE_NAME_OFFSET, &read.gamertag);
    ReadField(record, MACHINE_DOMAIN_OFFSET, &read.domain);
    ReadField(record, MACHINE_REALM_OFFSET, &read.realm);
    ReadField(record, MACHINE_KEY_OFFSET, &read.key);
    // A text without its NUL could not be stored as an account record.
    if (read.gamertag.back() != '\0' || read.domain.back() != '\0' || read.realm.back() != '\0')
        return Result::MALFORMED;
    *account = read;
    return Result::SUCCESS;
}

Result ReadAccountCreation(const KDCReply &reply, const Key &clientKey, std::span<const uint32_t> nonces, keys::AccountRecord *account)
{
    *account = keys::AccountRecord{};
    std::array<std::byte, ACCOUNT_CREATION_BYTES + CONFOUNDER_BYTES> work;
    std::span<const std::byte> record;
    Result result = OpenEntry(reply, PREAUTHENTICATION_ACCOUNT_CREATION, ACCOUNT_CREATION_BYTES, clientKey, USAGE_ACCOUNT_CREATION, nonces, work, &record);
    if (result != Result::SUCCESS)
        return result;
    return ParseAccountCreation(record, account);
}

// --- Service addresses
//
// The record, 224 bytes, integers little-endian:
//     0x00  result of the whole request (4)
//     0x04  result of each of the four users (16)
//     0x14  flags of each of the four users (16)
//     0x24  bandwidth word (4)
//     0x28  32 bytes a client does not read
//     0x48  the security gateway's IPv4 address, network order (4)
//     0x4C  4 bytes a client does not read
//     0x50  the services, 144 bytes: twelve entries of 12 bytes (service id (4), result (4), port (2), 2 bytes unused);
//           or, answering a list in the compact form, twelve entries of 8 bytes (service id (1), 1 byte unused,
//           port (2), result (4)) and then four entries of 12 bytes

namespace {

constexpr size_t OVERALL_RESULT_OFFSET = 0x00;
constexpr size_t USER_RESULTS_OFFSET = 0x04;
constexpr size_t USER_FLAGS_OFFSET = 0x14;
constexpr size_t BANDWIDTH_OFFSET = 0x24;
constexpr size_t GATEWAY_ADDRESS_OFFSET = 0x48;
constexpr size_t SERVICES_OFFSET = 0x50;
constexpr size_t WIDE_ENTRY_BYTES = 12;
constexpr size_t WIDE_RESULT_OFFSET = 4;
constexpr size_t WIDE_PORT_OFFSET = 8;
constexpr size_t COMPACT_ENTRY_BYTES = 8;
constexpr size_t COMPACT_PORT_OFFSET = 2;
constexpr size_t COMPACT_RESULT_OFFSET = 4;

static_assert(SERVICES_OFFSET + FIRST_SERVICE_SLOTS * WIDE_ENTRY_BYTES == SERVICE_ADDRESSES_BYTES);
static_assert(SERVICES_OFFSET + FIRST_SERVICE_SLOTS * COMPACT_ENTRY_BYTES + EXTRA_SERVICE_SLOTS * WIDE_ENTRY_BYTES == SERVICE_ADDRESSES_BYTES);

// Where the entry of this slot starts in a record of either form, and whether it is a compact one.
size_t LocateServiceEntry(bool compact, size_t slot)
{
    if (!compact)
        return SERVICES_OFFSET + slot * WIDE_ENTRY_BYTES;
    if (slot < FIRST_SERVICE_SLOTS)
        return SERVICES_OFFSET + slot * COMPACT_ENTRY_BYTES;
    return SERVICES_OFFSET + FIRST_SERVICE_SLOTS * COMPACT_ENTRY_BYTES + (slot - FIRST_SERVICE_SLOTS) * WIDE_ENTRY_BYTES;
}

// How many slots a record of either form has.
size_t CountServiceEntries(bool compact)
{
    return compact ? SERVICE_SLOTS : FIRST_SERVICE_SLOTS;
}

}  // namespace

bool IsFailure(uint32_t result)
{
    return (result & 0x80000000) != 0;
}

void WriteServiceAddresses(const ServiceAddresses &addresses, bool compact, std::span<std::byte, SERVICE_ADDRESSES_BYTES> record)
{
    std::fill(record.begin(), record.end(), std::byte{0});
    WriteLittleEndian<uint32_t>(record, OVERALL_RESULT_OFFSET, addresses.result);
    for (size_t index = 0; index < MAX_USERS; index++) {
        WriteLittleEndian<uint32_t>(record, USER_RESULTS_OFFSET + index * sizeof(uint32_t), addresses.userResults[index]);
        WriteLittleEndian<uint32_t>(record, USER_FLAGS_OFFSET + index * sizeof(uint32_t), addresses.userFlags[index]);
    }
    WriteLittleEndian<uint32_t>(record, BANDWIDTH_OFFSET, addresses.bandwidth);
    WriteField(record, GATEWAY_ADDRESS_OFFSET, addresses.gatewayAddress);
    for (size_t slot = 0; slot < CountServiceEntries(compact); slot++) {
        size_t offset = LocateServiceEntry(compact, slot);
        const ServiceResult &service = addresses.services[slot];
        if (compact && slot < FIRST_SERVICE_SLOTS) {
            record[offset] = static_cast<std::byte>(service.serviceId);
            WriteLittleEndian<uint16_t>(record, offset + COMPACT_PORT_OFFSET, service.port);
            WriteLittleEndian<uint32_t>(record, offset + COMPACT_RESULT_OFFSET, service.result);
            continue;
        }
        WriteLittleEndian<uint32_t>(record, offset, service.serviceId);
        WriteLittleEndian<uint32_t>(record, offset + WIDE_RESULT_OFFSET, service.result);
        WriteLittleEndian<uint16_t>(record, offset + WIDE_PORT_OFFSET, service.port);
    }
}

Result ParseServiceAddresses(std::span<const std::byte> record, bool compact, ServiceAddresses *addresses)
{
    *addresses = ServiceAddresses{};
    if (record.size() != SERVICE_ADDRESSES_BYTES)
        return Result::WRONG_SIZE;
    addresses->result = ReadLittleEndian<uint32_t>(record, OVERALL_RESULT_OFFSET);
    // Nothing else of a failed request's record is taken over.
    if (IsFailure(addresses->result))
        return Result::SUCCESS;
    for (size_t index = 0; index < MAX_USERS; index++) {
        addresses->userResults[index] = ReadLittleEndian<uint32_t>(record, USER_RESULTS_OFFSET + index * sizeof(uint32_t));
        addresses->userFlags[index] = ReadLittleEndian<uint32_t>(record, USER_FLAGS_OFFSET + index * sizeof(uint32_t));
    }
    addresses->bandwidth = ReadLittleEndian<uint32_t>(record, BANDWIDTH_OFFSET);
    ReadField(record, GATEWAY_ADDRESS_OFFSET, &addresses->gatewayAddress);
    for (size_t slot = 0; slot < CountServiceEntries(compact); slot++) {
        size_t offset = LocateServiceEntry(compact, slot);
        ServiceResult &service = addresses->services[slot];
        if (compact && slot < FIRST_SERVICE_SLOTS) {
            service.serviceId = static_cast<uint8_t>(record[offset]);
            service.port = ReadLittleEndian<uint16_t>(record, offset + COMPACT_PORT_OFFSET);
            service.result = ReadLittleEndian<uint32_t>(record, offset + COMPACT_RESULT_OFFSET);
            continue;
        }
        service.serviceId = ReadLittleEndian<uint32_t>(record, offset);
        service.result = ReadLittleEndian<uint32_t>(record, offset + WIDE_RESULT_OFFSET);
        service.port = ReadLittleEndian<uint16_t>(record, offset + WIDE_PORT_OFFSET);
    }
    return Result::SUCCESS;
}

std::array<ServiceAnswer, SERVICE_SLOTS> MatchServiceResults(const ServiceAddresses &addresses, const ServiceList &list)
{
    std::array<ServiceAnswer, SERVICE_SLOTS> answers{};
    // A first slot's id is looked for among as many entries as ids were sent that way, or all twelve in the compact
    // form; an extra slot's among the four extra entries.
    size_t firstEntries = list.compact ? FIRST_SERVICE_SLOTS : list.firstCount;
    for (size_t slot = 0; slot < SERVICE_SLOTS; slot++) {
        bool extra = slot >= FIRST_SERVICE_SLOTS;
        bool used = extra ? slot - FIRST_SERVICE_SLOTS < list.extraCount : slot < list.firstCount;
        if (!used)
            continue;
        size_t begin = extra ? FIRST_SERVICE_SLOTS : 0;
        size_t end = extra ? SERVICE_SLOTS : firstEntries;
        for (size_t entry = begin; entry < end; entry++) {
            if (addresses.services[entry].serviceId == list.ids[slot]) {
                answers[slot] = ServiceAnswer{.answered = true, .result = addresses.services[entry].result, .port = addresses.services[entry].port};
                break;
            }
        }
    }
    return answers;
}

Result ReadServiceAddresses(const KDCReply &reply, const Key &sessionKey, std::span<const uint32_t> nonces, bool compact,
                            ServiceAddresses *addresses)
{
    *addresses = ServiceAddresses{};
    std::array<std::byte, SERVICE_ADDRESSES_BYTES + CONFOUNDER_BYTES> work;
    std::span<const std::byte> record;
    Result result = OpenEntry(reply, PREAUTHENTICATION_SERVICE_ADDRESSES, SERVICE_ADDRESSES_BYTES, sessionKey, USAGE_SERVICE_ADDRESSES, nonces, work,
                              &record);
    if (result != Result::SUCCESS)
        return result;
    return ParseServiceAddresses(record, compact, addresses);
}

// --- Errors

namespace {

constexpr uint8_t ERROR_NUMBER = 30;

}  // namespace

Result ParseKDCError(std::span<const std::byte> datagram, KDCError *error)
{
    *error = KDCError{};
    if (IdentifyMessage(datagram) != MessageType::SERVER_ERROR)
        return Result::WRONG_MESSAGE;
    bool valid = true;
    DERReader message = EnterMessage(datagram, ERROR_NUMBER, &valid);
    int64_t version = message.ReadTaggedInteger(0);
    int64_t statedType = message.ReadTaggedInteger(1);
    // The client's time and name, then the realm and the service's name, are not kept.
    for (uint8_t number : {2, 3}) {
        if (message.HasTag(ContextTag(number)))
            message.Skip();
    }
    uint64_t seconds = message.ReadTaggedTime(4);
    error->serverTime = CombineTime(seconds, message.ReadTaggedInteger(5), &valid);
    error->code = message.ReadTaggedInt32(6);
    for (uint8_t number : {7, 8}) {
        if (message.HasTag(ContextTag(number)))
            message.Skip();
    }
    static_cast<void>(message.Enter(ContextTag(9)));
    static_cast<void>(message.Enter(ContextTag(10)));
    if (message.HasTag(ContextTag(11))) {
        // Taken as bytes: a trusted error carries a nonce here, which is no text.
        DERReader text = message.Enter(ContextTag(11));
        error->text = text.ReadContent(TAG_GENERAL_STRING);
        text.ExpectEnd();
    }
    if (message.HasTag(ContextTag(12)))
        error->data = message.ReadTaggedOctetString(12);
    if (!valid) {
        *error = KDCError{};
        return Result::MALFORMED;
    }
    if (version != PROTOCOL_VERSION || statedType != ERROR_NUMBER) {
        *error = KDCError{};
        return Result::WRONG_MESSAGE;
    }
    return Result::SUCCESS;
}

Result BuildKDCError(const KDCError &error, std::string_view realm, const PrincipalName &serviceName, std::span<std::byte> buffer, size_t *size)
{
    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(ERROR_NUMBER));
    size_t message = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedInteger(0, PROTOCOL_VERSION);
    writer.WriteTaggedInteger(1, ERROR_NUMBER);
    writer.WriteTaggedTime(4, error.serverTime);
    writer.WriteTaggedInteger(5, GetMicroseconds(error.serverTime));
    writer.WriteTaggedInteger(6, error.code);
    writer.WriteTaggedText(9, realm);
    size_t name = writer.Begin(ContextTag(10));
    WritePrincipalName(&writer, serviceName);
    writer.End(name);
    if (!error.text.empty()) {
        size_t tagged = writer.Begin(ContextTag(11));
        size_t text = writer.Begin(TAG_GENERAL_STRING);
        writer.WriteEncoded(error.text);
        writer.End(text);
        writer.End(tagged);
    }
    if (!error.data.empty())
        writer.WriteTaggedOctetString(12, error.data);
    writer.End(message);
    writer.End(application);
    return FinishMessage(writer, size);
}

bool IsErrorTrusted(const KDCError &error, std::span<const uint32_t> nonces)
{
    if (error.text.size() != sizeof(uint32_t))
        return false;
    return std::ranges::find(nonces, ReadLittleEndian<uint32_t>(error.text, 0)) != nonces.end();
}

std::span<const std::byte> GetErrorEcho(const KDCError &error)
{
    if (error.data.empty() || error.data.size() > MAX_ECHO_BYTES)
        return {};
    return error.data;
}

}  // namespace xodk::online::kerberos
