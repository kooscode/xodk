// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The requests a sign-in sends to the Kerberos servers (online/kerberos/kerberos.h). From RFC 4120 section 5.4.1:
//     AS-REQ       ::= [APPLICATION 10] KDC-REQ
//     TGS-REQ      ::= [APPLICATION 12] KDC-REQ
//     KDC-REQ      ::= SEQUENCE { pvno [1] INTEGER, msg-type [2] INTEGER, padata [3] SEQUENCE OF PA-DATA OPTIONAL,
//                                 req-body [4] KDC-REQ-BODY }
//     KDC-REQ-BODY ::= SEQUENCE { kdc-options [0] KDCOptions, cname [1] PrincipalName OPTIONAL, realm [2] Realm,
//                                 sname [3] PrincipalName OPTIONAL, from [4] KerberosTime OPTIONAL, till [5] KerberosTime,
//                                 rtime [6] KerberosTime OPTIONAL, nonce [7] UInt32, etype [8] SEQUENCE OF Int32, ... }
// and the pre-authentication entries of this service, in the order the servers are sent them.

#include "online/kerberos/kerberos.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"
#include "online/kerberos/message_parts.h"

namespace xodk::online::kerberos {

// --- Requests as their fields

namespace {

void WriteRequestBody(DERWriter *writer, const KDCRequest &request)
{
    size_t body = writer->Begin(TAG_SEQUENCE);
    writer->WriteTaggedBitFlags(0, request.options);
    if (request.hasClientName) {
        size_t name = writer->Begin(ContextTag(1));
        WritePrincipalName(writer, request.clientName);
        writer->End(name);
    }
    writer->WriteTaggedText(2, GetText(request.realm));
    if (request.serviceName.componentCount > 0) {
        size_t name = writer->Begin(ContextTag(3));
        WritePrincipalName(writer, request.serviceName);
        writer->End(name);
    }
    if (request.hasFromTime)
        writer->WriteTaggedTime(4, request.fromTime);
    writer->WriteTaggedTime(5, request.tillTime);
    if (request.hasRenewTime)
        writer->WriteTaggedTime(6, request.renewTime);
    // The nonce goes out as a signed 32-bit number: one with its top bit set is a negative INTEGER of four bytes, not
    // the five an unsigned number takes, because that is what the service's clients send and its servers read.
    writer->WriteTaggedInteger(7, static_cast<int32_t>(request.nonce));
    size_t tagged = writer->Begin(ContextTag(8));
    size_t types = writer->Begin(TAG_SEQUENCE);
    for (size_t index = 0; index < request.encryptionTypeCount && index < MAX_ENCRYPTION_TYPES; index++)
        writer->WriteInteger(request.encryptionTypes[index]);
    writer->End(types);
    writer->End(tagged);
    writer->End(body);
}

void ReadRequestBody(DERReader *reader, KDCRequest *request)
{
    DERReader body = reader->Enter(TAG_SEQUENCE);
    request->options = body.ReadTaggedBitFlags(0);
    request->hasClientName = body.HasTag(ContextTag(1));
    if (request->hasClientName) {
        DERReader name = body.Enter(ContextTag(1));
        ReadPrincipalName(&name, &request->clientName);
    }
    body.ReadTaggedText(2, request->realm);
    if (body.HasTag(ContextTag(3))) {
        DERReader name = body.Enter(ContextTag(3));
        ReadPrincipalName(&name, &request->serviceName);
    }
    request->hasFromTime = body.HasTag(ContextTag(4));
    if (request->hasFromTime)
        request->fromTime = body.ReadTaggedTime(4);
    request->tillTime = body.ReadTaggedTime(5);
    request->hasRenewTime = body.HasTag(ContextTag(6));
    if (request->hasRenewTime)
        request->renewTime = body.ReadTaggedTime(6);
    request->nonce = body.ReadTaggedUInt32(7);
    DERReader tagged = body.Enter(ContextTag(8));
    DERReader types = tagged.Enter(TAG_SEQUENCE);
    while (!types.IsAtEnd() && request->encryptionTypeCount < MAX_ENCRYPTION_TYPES) {
        request->encryptionTypes[request->encryptionTypeCount] = types.ReadInt32();
        request->encryptionTypeCount++;
    }
    // A list longer than this code keeps is refused.
    types.ExpectEnd();
}

}  // namespace

Result BuildRequestBody(const KDCRequest &request, std::span<std::byte> buffer, size_t *size)
{
    DERWriter writer(buffer);
    WriteRequestBody(&writer, request);
    return FinishMessage(writer, size);
}

Result BuildKDCRequest(const KDCRequest &request, std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    if (request.type != MessageType::AS_REQUEST && request.type != MessageType::TGS_REQUEST)
        return Result::INVALID_INPUT;
    DERWriter writer(buffer);
    size_t application = writer.Begin(ApplicationTag(static_cast<uint8_t>(request.type)));
    size_t message = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedInteger(1, PROTOCOL_VERSION);
    writer.WriteTaggedInteger(2, static_cast<int64_t>(request.type));
    if (request.preauthentication.count > 0) {
        size_t entries = writer.Begin(ContextTag(3));
        WritePreauthentication(&writer, request.preauthentication);
        writer.End(entries);
    }
    size_t body = writer.Begin(ContextTag(4));
    if (request.body.empty())
        WriteRequestBody(&writer, request);
    else
        writer.WriteEncoded(request.body);
    writer.End(body);
    writer.End(message);
    writer.End(application);
    return FinishMessage(writer, size);
}

Result ParseKDCRequest(std::span<const std::byte> datagram, KDCRequest *request)
{
    *request = KDCRequest{};
    MessageType type = IdentifyMessage(datagram);
    if (type != MessageType::AS_REQUEST && type != MessageType::TGS_REQUEST)
        return Result::WRONG_MESSAGE;
    bool valid = true;
    DERReader message = EnterMessage(datagram, static_cast<uint8_t>(type), &valid);
    int64_t version = message.ReadTaggedInteger(1);
    int64_t statedType = message.ReadTaggedInteger(2);
    if (message.HasTag(ContextTag(3))) {
        DERReader entries = message.Enter(ContextTag(3));
        ReadPreauthentication(&entries, &request->preauthentication);
        entries.ExpectEnd();
    }
    DERReader body = message.Enter(ContextTag(4));
    request->body = body.GetRemaining();
    ReadRequestBody(&body, request);
    body.ExpectEnd();
    request->type = type;
    if (!valid) {
        *request = KDCRequest{};
        return Result::MALFORMED;
    }
    if (version != PROTOCOL_VERSION || statedType != static_cast<int64_t>(type)) {
        *request = KDCRequest{};
        return Result::WRONG_MESSAGE;
    }
    return Result::SUCCESS;
}

// --- Pre-authentication entries of both requests

namespace {

// The client library version the servers are told, as text with the title's id and version and as four words.
constexpr char CLIENT_VERSION_FORMAT[] = "Xbox Version=1.00.5849.17 Title=0x%08X TitleVersion=%d";
constexpr std::array<uint16_t, 4> CLIENT_LIBRARY_VERSION = {1, 0, 5849, 17};

constexpr size_t MAX_CLIENT_VERSION_TEXT = 96;
constexpr size_t MAX_CLIENT_VERSION_BYTES = crypto::hash::SHA1_DIGEST_BYTES + MAX_CLIENT_VERSION_TEXT;

// The value of the entry of type 131, which is fixed for each kind of request: SEQUENCE { [0] BOOLEAN, [1] SEQUENCE OF
// INTEGER OPTIONAL }. An AS request says TRUE and lists 13 and 14; a TGS request says FALSE and has no list.
constexpr std::array<uint8_t, 17> AS_PAC_REQUEST = {0x30, 0x0F, 0xA0, 0x03, 0x01, 0x01, 0xFF, 0xA1, 0x08, 0x30, 0x06, 0x02, 0x01, 0x0D, 0x02, 0x01, 0x0E};
constexpr std::array<uint8_t, 7> TGS_PAC_REQUEST = {0x30, 0x05, 0xA0, 0x03, 0x01, 0x01, 0x00};

// Adds an entry to a list a builder fills; a list this code fills never runs out of room.
void AddEntry(PreauthenticationList *list, int32_t type, std::span<const std::byte> value)
{
    list->entries[list->count] = PreauthenticationEntry{.type = type, .value = value};
    list->count++;
}

}  // namespace

size_t WriteClientVersion(const Key &nonceKey, uint32_t titleId, uint32_t titleVersion, std::span<std::byte> buffer)
{
    char text[MAX_CLIENT_VERSION_TEXT];
    int length = std::snprintf(text, sizeof(text), CLIENT_VERSION_FORMAT, static_cast<unsigned>(titleId), static_cast<int>(titleVersion));
    // The text goes with its NUL, into the HMAC as onto the wire.
    std::span<const std::byte> textBytes = std::as_bytes(std::span(text, static_cast<size_t>(length) + 1));
    crypto::hash::SHA1Digest signature = crypto::hash::ComputeHMACSHA1(nonceKey, textBytes);
    if (buffer.size() < signature.size() + textBytes.size())
        return 0;
    std::memcpy(buffer.data(), signature.data(), signature.size());
    std::memcpy(buffer.data() + signature.size(), textBytes.data(), textBytes.size());
    return signature.size() + textBytes.size();
}

// --- The AS request

namespace {

// The client proof: time (8), HMAC-SHA1 of the name (20), SHA-1 of the start of a second HMAC and the time (20).
constexpr size_t PROOF_TIME_OFFSET = 0;
constexpr size_t PROOF_NAME_OFFSET = 8;
constexpr size_t PROOF_BINDING_OFFSET = 28;
constexpr size_t PROOF_BOUND_BYTES = 8;

constexpr size_t MAX_GAMERTAG_CHARACTERS = keys::GAMERTAG_BYTES - 1;

// Writes the timestamp entry: EncryptedData of PA-ENC-TS-ENC ::= SEQUENCE { patimestamp [0] KerberosTime,
// pausec [1] Microseconds OPTIONAL } (RFC 4120 section 5.2.7.2).
Result BuildTimestamp(const Key &key, const Confounder &confounder, uint64_t now, std::span<std::byte> buffer, size_t *size)
{
    std::array<std::byte, 48> plain;
    DERWriter writer(plain);
    size_t sequence = writer.Begin(TAG_SEQUENCE);
    writer.WriteTaggedTime(0, now);
    writer.WriteTaggedInteger(1, GetMicroseconds(now));
    writer.End(sequence);
    return BuildEncryptedData(key, USAGE_TIMESTAMP, confounder, writer.GetBytes(), buffer, size);
}

}  // namespace

Key SelectReplyKey(const ASRequestInput &input)
{
    if (input.previousTicket.empty())
        return input.clientKey;
    return DeriveChainedReplyKey(input.clientKey, input.previousSessionKey);
}

std::array<std::byte, CLIENT_PROOF_BYTES> MakeClientProof(const Key &clientKey, std::string_view gamertag, uint64_t now)
{
    // The gamertag in upper case, zero-padded to its field, once and twice over.
    std::array<std::byte, 2 * keys::GAMERTAG_BYTES> name{};
    for (size_t index = 0; index < gamertag.size() && index < keys::GAMERTAG_BYTES; index++) {
        char character = gamertag[index];
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
        name[index] = static_cast<std::byte>(character);
        name[keys::GAMERTAG_BYTES + index] = static_cast<std::byte>(character);
    }
    std::array<std::byte, CLIENT_PROOF_BYTES> proof;
    WriteLittleEndian<uint64_t>(proof, PROOF_TIME_OFFSET, now);
    WriteField(proof, PROOF_NAME_OFFSET, crypto::hash::ComputeHMACSHA1(clientKey, std::span(name).first(keys::GAMERTAG_BYTES)));
    crypto::hash::SHA1Digest second = crypto::hash::ComputeHMACSHA1(clientKey, name);
    std::array<std::byte, PROOF_BOUND_BYTES + sizeof(uint64_t)> bound;
    std::memcpy(bound.data(), second.data(), PROOF_BOUND_BYTES);
    WriteLittleEndian<uint64_t>(bound, PROOF_BOUND_BYTES, now);
    WriteField(proof, PROOF_BINDING_OFFSET, crypto::hash::HashBytesSHA1(bound));
    return proof;
}

Result BuildASRequest(const ASRequestInput &input, std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    bool sized = !input.gamertag.empty() && input.gamertag.size() <= MAX_GAMERTAG_CHARACTERS && input.domain.size() < keys::DOMAIN_BYTES &&
                 !input.realm.empty() && input.realm.size() < keys::REALM_BYTES && !input.serviceRealm.empty() &&
                 input.serviceRealm.size() < NAME_COMPONENT_BYTES && input.previousTicket.size() <= MAX_TICKET_BYTES &&
                 input.echo.size() <= MAX_ECHO_BYTES;
    if (!sized)
        return Result::INVALID_INPUT;

    KDCRequest request;
    request.type = MessageType::AS_REQUEST;
    request.options = REQUEST_OPTIONS;
    request.hasClientName = true;
    request.clientName = MakeClientName(input.gamertag, input.domain);
    SetText(request.realm, input.realm);
    request.serviceName = MakePrincipalName(NAME_TYPE_SERVICE_INSTANCE, "krbtgt", input.serviceRealm);
    request.tillTime = REQUEST_TILL_TIME;
    request.nonce = input.nonce;
    request.encryptionTypes[0] = ENCRYPTION_RC4_HMAC;
    request.encryptionTypeCount = 1;

    // The entries go out in this order: echo, proof, version, timestamp, previous ticket, PAC request.
    if (!input.echo.empty())
        AddEntry(&request.preauthentication, PREAUTHENTICATION_ECHO, input.echo);
    std::array<std::byte, CLIENT_PROOF_BYTES> proof = MakeClientProof(input.clientKey, input.gamertag, input.now);
    AddEntry(&request.preauthentication, PREAUTHENTICATION_CLIENT_PROOF, proof);
    // The version entry's key is the nonce key of nonce 0, not of this request's nonce.
    std::array<std::byte, MAX_CLIENT_VERSION_BYTES> version;
    size_t versionBytes = WriteClientVersion(DeriveNonceKey(input.clientKey, 0), input.titleId, input.titleVersion, version);
    AddEntry(&request.preauthentication, PREAUTHENTICATION_CLIENT_VERSION, std::span(version).first(versionBytes));
    std::array<std::byte, 128> timestamp;
    size_t timestampBytes;
    Result result = BuildTimestamp(SelectReplyKey(input), input.confounder, input.now, timestamp, &timestampBytes);
    if (result != Result::SUCCESS)
        return result;
    AddEntry(&request.preauthentication, PREAUTHENTICATION_TIMESTAMP, std::span(timestamp).first(timestampBytes));
    std::array<std::byte, MAX_TICKET_BYTES + 8> tickets;
    if (!input.previousTicket.empty()) {
        // A SEQUENCE OF Ticket with the one ticket.
        DERWriter writer(tickets);
        size_t sequence = writer.Begin(TAG_SEQUENCE);
        writer.WriteEncoded(input.previousTicket);
        writer.End(sequence);
        AddEntry(&request.preauthentication, PREAUTHENTICATION_PREVIOUS_TICKET, writer.GetBytes());
    }
    AddEntry(&request.preauthentication, PREAUTHENTICATION_PAC_REQUEST, std::as_bytes(std::span(AS_PAC_REQUEST)));
    return BuildKDCRequest(request, buffer, size);
}

// --- Lists of service ids

namespace {

// The largest id a one-byte slot of the compact form holds.
constexpr uint32_t MAX_BYTE_SERVICE_ID = 0xFF;

// Where the compact form's extra slots start in the 48 bytes.
constexpr size_t COMPACT_EXTRA_OFFSET = 32;

static_assert(FIRST_SERVICE_SLOTS * sizeof(uint32_t) == SERVICE_LIST_BYTES);
static_assert(COMPACT_EXTRA_OFFSET + EXTRA_SERVICE_SLOTS * sizeof(uint32_t) == SERVICE_LIST_BYTES);

}  // namespace

bool ArrangeServiceList(std::span<const uint32_t> serviceIds, ServiceList *list)
{
    *list = ServiceList{};
    if (serviceIds.empty() || serviceIds.size() > MAX_REQUESTED_SERVICES)
        return false;
    if (serviceIds.size() <= FIRST_SERVICE_SLOTS) {
        std::copy(serviceIds.begin(), serviceIds.end(), list->ids.begin());
        list->firstCount = serviceIds.size();
        return true;
    }
    ServiceList arranged;
    arranged.compact = true;
    for (uint32_t serviceId : serviceIds) {
        if (serviceId <= MAX_BYTE_SERVICE_ID && arranged.firstCount < FIRST_SERVICE_SLOTS) {
            arranged.ids[arranged.firstCount] = serviceId;
            arranged.firstCount++;
            continue;
        }
        if (arranged.extraCount == EXTRA_SERVICE_SLOTS)
            return false;
        arranged.ids[FIRST_SERVICE_SLOTS + arranged.extraCount] = serviceId;
        arranged.extraCount++;
    }
    *list = arranged;
    return true;
}

size_t FindServiceSlot(const ServiceList &list, uint32_t serviceId)
{
    for (size_t slot = 0; slot < list.firstCount; slot++) {
        if (list.ids[slot] == serviceId)
            return slot;
    }
    for (size_t slot = FIRST_SERVICE_SLOTS; slot < FIRST_SERVICE_SLOTS + list.extraCount; slot++) {
        if (list.ids[slot] == serviceId)
            return slot;
    }
    return SERVICE_SLOTS;
}

uint32_t GetNamedService(const ServiceList &list)
{
    return list.firstCount > 0 ? list.ids[0] : list.ids[FIRST_SERVICE_SLOTS];
}

void WriteServiceList(const ServiceList &list, std::span<std::byte, SERVICE_LIST_BYTES> bytes)
{
    std::fill(bytes.begin(), bytes.end(), std::byte{0});
    if (!list.compact) {
        for (size_t slot = 0; slot < FIRST_SERVICE_SLOTS; slot++)
            WriteLittleEndian<uint32_t>(bytes, slot * sizeof(uint32_t), list.ids[slot]);
        return;
    }
    for (size_t slot = 0; slot < FIRST_SERVICE_SLOTS; slot++)
        bytes[slot] = static_cast<std::byte>(list.ids[slot]);
    for (size_t slot = 0; slot < EXTRA_SERVICE_SLOTS; slot++)
        WriteLittleEndian<uint32_t>(bytes, COMPACT_EXTRA_OFFSET + slot * sizeof(uint32_t), list.ids[FIRST_SERVICE_SLOTS + slot]);
}

bool ParseServiceList(std::span<const std::byte, SERVICE_LIST_BYTES> bytes, uint32_t serviceCount, ServiceList *list)
{
    *list = ServiceList{};
    if (serviceCount == 0 || serviceCount > MAX_REQUESTED_SERVICES)
        return false;
    ServiceList read;
    if (serviceCount <= FIRST_SERVICE_SLOTS) {
        read.firstCount = serviceCount;
        for (size_t slot = 0; slot < serviceCount; slot++)
            read.ids[slot] = ReadLittleEndian<uint32_t>(bytes, slot * sizeof(uint32_t));
        *list = read;
        return true;
    }
    read.compact = true;
    for (size_t slot = 0; slot < EXTRA_SERVICE_SLOTS; slot++) {
        uint32_t serviceId = ReadLittleEndian<uint32_t>(bytes, COMPACT_EXTRA_OFFSET + slot * sizeof(uint32_t));
        if (serviceId == 0)
            break;
        read.ids[FIRST_SERVICE_SLOTS + slot] = serviceId;
        read.extraCount++;
    }
    if (serviceCount < read.extraCount || serviceCount - read.extraCount > FIRST_SERVICE_SLOTS)
        return false;
    read.firstCount = serviceCount - read.extraCount;
    for (size_t slot = 0; slot < read.firstCount; slot++)
        read.ids[slot] = std::to_integer<uint8_t>(bytes[slot]);
    *list = read;
    return true;
}

// --- The service ticket request

namespace {

// The service request record, 108 bytes, integers little-endian.
constexpr size_t RECORD_VERSION_OFFSET = 0x00;
constexpr size_t RECORD_SIZE_OFFSET = 0x02;
constexpr size_t LIBRARY_VERSION_OFFSET = 0x04;
constexpr size_t TITLE_ID_OFFSET = 0x0C;
constexpr size_t TITLE_VERSION_OFFSET = 0x10;
constexpr size_t GAME_REGION_OFFSET = 0x14;
constexpr size_t USER_IDS_OFFSET = 0x18;
constexpr size_t SERVICE_COUNT_OFFSET = 0x38;
constexpr size_t SERVICE_IDS_OFFSET = 0x3C;
constexpr uint16_t RECORD_VERSION = 1;

static_assert(SERVICE_IDS_OFFSET + SERVICE_LIST_BYTES == SERVICE_REQUEST_BYTES);

}  // namespace

bool WriteServiceRequest(const ServiceRequest &request, std::span<std::byte, SERVICE_REQUEST_BYTES> record)
{
    ServiceList list;
    if (request.serviceCount > MAX_REQUESTED_SERVICES || !ArrangeServiceList(std::span(request.serviceIds).first(request.serviceCount), &list))
        return false;
    WriteLittleEndian<uint16_t>(record, RECORD_VERSION_OFFSET, RECORD_VERSION);
    WriteLittleEndian<uint16_t>(record, RECORD_SIZE_OFFSET, SERVICE_REQUEST_BYTES);
    for (size_t index = 0; index < CLIENT_LIBRARY_VERSION.size(); index++)
        WriteLittleEndian<uint16_t>(record, LIBRARY_VERSION_OFFSET + index * sizeof(uint16_t), CLIENT_LIBRARY_VERSION[index]);
    WriteLittleEndian<uint32_t>(record, TITLE_ID_OFFSET, request.titleId);
    WriteLittleEndian<uint32_t>(record, TITLE_VERSION_OFFSET, request.titleVersion);
    WriteLittleEndian<uint32_t>(record, GAME_REGION_OFFSET, request.gameRegion);
    for (size_t index = 0; index < MAX_USERS; index++)
        WriteLittleEndian<uint64_t>(record, USER_IDS_OFFSET + index * sizeof(uint64_t), request.userIds[index]);
    WriteLittleEndian<uint32_t>(record, SERVICE_COUNT_OFFSET, request.serviceCount);
    WriteServiceList(list, record.subspan<SERVICE_IDS_OFFSET, SERVICE_LIST_BYTES>());
    return true;
}

Result ParseServiceRequest(std::span<const std::byte> record, ServiceRequest *request)
{
    *request = ServiceRequest{};
    if (record.size() != SERVICE_REQUEST_BYTES)
        return Result::WRONG_SIZE;
    bool known = ReadLittleEndian<uint16_t>(record, RECORD_VERSION_OFFSET) == RECORD_VERSION &&
                 ReadLittleEndian<uint16_t>(record, RECORD_SIZE_OFFSET) == SERVICE_REQUEST_BYTES &&
                 ReadLittleEndian<uint32_t>(record, SERVICE_COUNT_OFFSET) <= MAX_REQUESTED_SERVICES;
    if (!known)
        return Result::MALFORMED;
    uint32_t serviceCount = ReadLittleEndian<uint32_t>(record, SERVICE_COUNT_OFFSET);
    ServiceList list;
    if (!ParseServiceList(record.subspan(SERVICE_IDS_OFFSET).first<SERVICE_LIST_BYTES>(), serviceCount, &list))
        return Result::MALFORMED;
    std::copy_n(list.ids.begin(), list.firstCount, request->serviceIds.begin());
    std::copy_n(list.ids.begin() + FIRST_SERVICE_SLOTS, list.extraCount, request->serviceIds.begin() + list.firstCount);
    request->titleId = ReadLittleEndian<uint32_t>(record, TITLE_ID_OFFSET);
    request->titleVersion = ReadLittleEndian<uint32_t>(record, TITLE_VERSION_OFFSET);
    request->gameRegion = ReadLittleEndian<uint32_t>(record, GAME_REGION_OFFSET);
    for (size_t index = 0; index < MAX_USERS; index++)
        request->userIds[index] = ReadLittleEndian<uint64_t>(record, USER_IDS_OFFSET + index * sizeof(uint64_t));
    request->serviceCount = serviceCount;
    return Result::SUCCESS;
}

Result BuildTGSRequest(const TGSRequestInput &input, std::span<std::byte> buffer, size_t *size)
{
    *size = 0;
    const TicketGrant *ticket = input.combinedTicket;
    bool sized = ticket != nullptr && ticket->ticketBytes > 0 && ticket->ticketBytes <= MAX_TICKET_BYTES && !input.realm.empty() &&
                 input.realm.size() < keys::REALM_BYTES && input.services.serviceCount > 0 && input.services.serviceCount <= MAX_REQUESTED_SERVICES;
    if (!sized)
        return Result::INVALID_INPUT;
    ServiceList list;
    std::array<std::byte, SERVICE_REQUEST_BYTES> record;
    if (!ArrangeServiceList(std::span(input.services.serviceIds).first(input.services.serviceCount), &list) ||
        !WriteServiceRequest(input.services, record))
        return Result::INVALID_INPUT;

    // The body first: the authenticator carries its MD5 (RFC 4120 section 5.5.1, with the rsa-md5 checksum type). Its
    // only time is till: it has no from and no rtime.
    KDCRequest request;
    request.type = MessageType::TGS_REQUEST;
    request.options = REQUEST_OPTIONS;
    SetText(request.realm, input.realm);
    char serviceText[16];
    std::snprintf(serviceText, sizeof(serviceText), "S%u", static_cast<unsigned>(GetNamedService(list)));
    request.serviceName = MakePrincipalName(NAME_TYPE_SERVICE_INSTANCE, "sg", serviceText);
    request.tillTime = REQUEST_TILL_TIME;
    request.nonce = input.nonce;
    request.encryptionTypes[0] = ENCRYPTION_RC4_HMAC;
    request.encryptionTypeCount = 1;
    std::array<std::byte, 256> body;
    size_t bodyBytes;
    Result result = BuildRequestBody(request, body, &bodyBytes);
    if (result != Result::SUCCESS)
        return result;
    request.body = std::span(body).first(bodyBytes);

    crypto::hash::MD5Digest bodyDigest = crypto::hash::HashBytesMD5(request.body);
    Authenticator authenticator;
    authenticator.clientRealm = ticket->clientRealm;
    authenticator.clientName = ticket->clientName;
    authenticator.hasChecksum = true;
    authenticator.checksumType = CHECKSUM_MD5;
    authenticator.checksum = bodyDigest;
    authenticator.clientTime = input.now;
    authenticator.hasSequenceNumber = true;
    authenticator.sequenceNumber = input.nonce;
    std::array<std::byte, MAX_MESSAGE_BYTES> ticketProof;
    size_t ticketProofBytes;
    result = BuildAPRequest(0, std::span(ticket->ticket).first(ticket->ticketBytes), authenticator, ticket->sessionKey, USAGE_TICKET_AUTHENTICATOR,
                            input.authenticatorConfounder, ticketProof, &ticketProofBytes);
    if (result != Result::SUCCESS)
        return result;

    Key nonceKey = DeriveNonceKey(ticket->sessionKey, input.nonce);
    std::array<std::byte, SERVICE_REQUEST_BYTES + 64> services;
    size_t servicesBytes;
    result = BuildEncryptedData(nonceKey, USAGE_SERVICE_REQUEST, input.serviceRequestConfounder, record, services, &servicesBytes);
    if (result != Result::SUCCESS)
        return result;
    std::array<std::byte, MAX_CLIENT_VERSION_BYTES> version;
    size_t versionBytes = WriteClientVersion(nonceKey, input.services.titleId, input.services.titleVersion, version);

    // The entries go out in this order: service request, version, ticket, PAC request.
    AddEntry(&request.preauthentication, PREAUTHENTICATION_SERVICE_REQUEST, std::span(services).first(servicesBytes));
    AddEntry(&request.preauthentication, PREAUTHENTICATION_CLIENT_VERSION, std::span(version).first(versionBytes));
    AddEntry(&request.preauthentication, PREAUTHENTICATION_TICKET, std::span(ticketProof).first(ticketProofBytes));
    AddEntry(&request.preauthentication, PREAUTHENTICATION_PAC_REQUEST, std::as_bytes(std::span(TGS_PAC_REQUEST)));
    return BuildKDCRequest(request, buffer, size);
}

}  // namespace xodk::online::kerberos
