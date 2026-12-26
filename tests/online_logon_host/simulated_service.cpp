// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The simulated service of tests/online_logon_host (simulated_service.h), built from the online area's own builders
// and parsers for the server's side of each message.

#include "simulated_service.h"

#include <algorithm>
#include <cstring>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"
#include "online/kerberos/der.h"

namespace simulated {

namespace {

template <size_t Size>
std::string TextOf(const std::array<char, Size> &field)
{
    return std::string(field.data(), GetTextLength(field));
}

std::string ListEntryTypes(const kerberos::PreauthenticationList &list)
{
    std::string types;
    for (size_t index = 0; index < list.count; index++)
        types += (index > 0 ? " " : "") + std::to_string(list.entries[index].type);
    return types;
}

// Opens an entry's encrypted data; empty when it does not open.
Bytes OpenEncryptedEntry(std::span<const std::byte> value, const kerberos::Key &key, uint32_t usage)
{
    kerberos::EncryptedData data;
    if (kerberos::ParseEncryptedData(value, &data) != kerberos::Result::SUCCESS || data.encryptionType != kerberos::ENCRYPTION_RC4_HMAC)
        return {};
    Bytes work(data.cipher.size());
    std::span<const std::byte> plain;
    if (!kerberos::DecryptMessage(key, usage, data.cipher, work, &plain))
        return {};
    return Bytes(plain.begin(), plain.end());
}

// The time in a timestamp entry's clear text; 0 when it is not one.
uint64_t ReadTimestamp(std::span<const std::byte> plain)
{
    bool valid = true;
    kerberos::DERReader reader(plain, &valid);
    kerberos::DERReader sequence = reader.Enter(kerberos::TAG_SEQUENCE);
    uint64_t seconds = sequence.ReadTaggedTime(0);
    int64_t microseconds = sequence.ReadTaggedInteger(1);
    return valid ? seconds + static_cast<uint64_t>(microseconds) * kerberos::FILETIME_PER_MICROSECOND : 0;
}

uint64_t Distance(uint64_t first, uint64_t second)
{
    return first > second ? first - second : second - first;
}

}  // namespace

// --- The console

keys::ConsoleIdentity MemoryConsole::ReadIdentity()
{
    return identity;
}

keys::TitleIdentity MemoryConsole::ReadTitleIdentity()
{
    return title;
}

bool MemoryConsole::ReadSector(uint32_t sectorIndex, std::span<std::byte, keys::SECTOR_BYTES> sector)
{
    if (readFails || sectorIndex >= sectors.size())
        return false;
    std::copy(sectors[sectorIndex].begin(), sectors[sectorIndex].end(), sector.begin());
    return true;
}

bool MemoryConsole::WriteSector(uint32_t sectorIndex, std::span<const std::byte, keys::SECTOR_BYTES> sector)
{
    if (writeFails || sectorIndex >= sectors.size())
        return false;
    std::copy(sector.begin(), sector.end(), sectors[sectorIndex].begin());
    sectorWrites++;
    return true;
}

uint64_t ManualEnvironment::GetSystemTime()
{
    return systemTime;
}

void ManualEnvironment::SetSystemTime(uint64_t fileTime)
{
    systemTime = fileTime;
    timesSet++;
}

void ManualEnvironment::FillRandom(std::span<std::byte> bytes)
{
    for (std::byte &item : bytes) {
        randomState = randomState * 1103515245 + 12345;
        item = static_cast<std::byte>(randomState >> 16);
    }
}

uint64_t ManualEnvironment::GetMicroseconds()
{
    microseconds += microsecondStep;
    return microseconds;
}

logon::LookupState TableResolver::Resolve(const char *hostName, logon::HostAddresses *addresses)
{
    calls++;
    if (waited.find(hostName) == waited.end())
        asked.push_back(hostName);
    if (pendingForever || waited[hostName] < pendingCalls) {
        waited[hostName]++;
        return logon::LookupState::PENDING;
    }
    waited.erase(hostName);
    auto found = names.find(hostName);
    if (found == names.end())
        return failure;
    *addresses = found->second;
    return logon::LookupState::RESOLVED;
}

bool MemoryNetwork::IsNetworkReady()
{
    return ready;
}

logon::IPv4Address MemoryNetwork::GetLocalAddress()
{
    return localAddress;
}

std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> MemoryNetwork::GetEthernetAddress()
{
    return ethernetAddress;
}

bool MemoryNetwork::Send(uint16_t localPort, const logon::Endpoint &remote, std::span<const std::byte> datagram)
{
    if (sendFails)
        return false;
    Datagram item{localPort, remote, Bytes(datagram.begin(), datagram.end())};
    history.push_back(item);
    sentCount++;
    if (loseEverySent > 0 && (sentCount - 1) % loseEverySent == 0)
        return true;
    sent.push_back(item);
    if (duplicateSent)
        sent.push_back(item);
    return true;
}

bool MemoryNetwork::Receive(uint16_t localPort, std::span<std::byte> buffer, size_t *size, logon::Endpoint *from)
{
    for (auto item = waiting.begin(); item != waiting.end(); ++item) {
        if (item->localPort != localPort)
            continue;
        bool fits = item->bytes.size() <= buffer.size();
        if (fits) {
            std::copy(item->bytes.begin(), item->bytes.end(), buffer.begin());
            *size = item->bytes.size();
            *from = item->remote;
        }
        waiting.erase(item);
        // A datagram too long for the buffer is dropped.
        return fits;
    }
    return false;
}

void MemoryNetwork::Deliver(uint16_t localPort, const logon::Endpoint &from, std::span<const std::byte> bytes)
{
    deliveredCount++;
    if (loseEveryDelivered > 0 && (deliveredCount - 1) % loseEveryDelivered == 0)
        return;
    Datagram item{localPort, from, Bytes(bytes.begin(), bytes.end())};
    waiting.push_back(item);
    if (duplicateDelivered)
        waiting.push_back(item);
}

// --- The Kerberos servers

KerberosServers::KerberosServers(MemoryNetwork *network, uint64_t *clock) : network(network), clock(clock) {}

kerberos::Key KerberosServers::MakeKey()
{
    kerberos::Key key;
    counter++;
    for (size_t index = 0; index < key.size(); index++)
        key[index] = static_cast<std::byte>(counter * 37 + index * 11 + 5);
    return key;
}

kerberos::Confounder KerberosServers::MakeConfounder()
{
    kerberos::Confounder confounder;
    counter++;
    for (size_t index = 0; index < confounder.size(); index++)
        confounder[index] = static_cast<std::byte>(counter * 13 + index);
    return confounder;
}

// A ticket as a client sees one: an [APPLICATION 1] SEQUENCE around bytes it cannot read, different for each ticket.
Bytes KerberosServers::IssueTicket(const kerberos::Key &sessionKey)
{
    counter++;
    Bytes content(ticketContentBytes, static_cast<std::byte>(counter));
    WriteLittleEndian<uint32_t>(content, 0, counter);
    Bytes buffer(ticketContentBytes + 16);
    kerberos::DERWriter writer(buffer);
    size_t application = writer.Begin(kerberos::ApplicationTag(1));
    size_t sequence = writer.Begin(kerberos::TAG_SEQUENCE);
    writer.WriteOctetString(content);
    writer.End(sequence);
    writer.End(application);
    buffer.resize(writer.GetBytes().size());
    ticketKeys[buffer] = sessionKey;
    return buffer;
}

void KerberosServers::SendError(const Datagram &datagram, const kerberos::KDCRequest &request, int code, bool trusted, const Bytes &data)
{
    kerberos::KDCError error;
    error.code = code;
    error.serverTime = *clock;
    std::array<std::byte, sizeof(uint32_t)> text;
    WriteLittleEndian<uint32_t>(text, 0, trusted ? request.nonce : request.nonce + 1);
    error.text = text;
    error.data = data;
    Bytes buffer(1472);
    size_t size = 0;
    if (kerberos::BuildKDCError(error, TextOf(request.realm), request.serviceName, buffer, &size) != kerberos::Result::SUCCESS)
        return;
    network->Deliver(datagram.localPort, datagram.remote, std::span(buffer).first(size));
}

void KerberosServers::SendReply(const Datagram &datagram, kerberos::MessageType type, const kerberos::KDCRequest &request, const kerberos::Key &replyKey,
                                const kerberos::Key &sessionKey, const Bytes &ticket, const kerberos::PreauthenticationList &entries)
{
    kerberos::ReplyPart part;
    part.keyType = kerberos::ENCRYPTION_RC4_HMAC;
    part.key = sessionKey;
    part.nonce = wrongReplyNonce ? request.nonce + 1 : request.nonce;
    part.flags = 0x40810000;
    part.authenticationTime = *clock;
    part.hasStartTime = true;
    part.startTime = *clock;
    part.endTime = *clock + ticketLifetime;
    part.serviceRealm = request.realm;
    part.serviceName = request.serviceName;
    std::array<std::byte, 512> plain;
    size_t plainBytes = 0;
    if (kerberos::BuildReplyPart(part, type, plain, &plainBytes) != kerberos::Result::SUCCESS)
        return;
    Bytes cipher(plainBytes + kerberos::ENCRYPTION_OVERHEAD_BYTES);
    if (!kerberos::EncryptMessage(replyKey, kerberos::USAGE_REPLY_PART, MakeConfounder(), std::span(plain).first(plainBytes), cipher))
        return;
    kerberos::KDCReply reply;
    reply.type = type;
    reply.preauthentication = entries;
    reply.clientRealm = request.realm;
    reply.clientName = request.clientName;
    reply.ticket = ticket;
    reply.encryptedPart = kerberos::EncryptedData{.encryptionType = kerberos::ENCRYPTION_RC4_HMAC, .cipher = cipher};
    Bytes buffer(4096);
    size_t size = 0;
    if (kerberos::BuildKDCReply(reply, buffer, &size) != kerberos::Result::SUCCESS)
        return;
    network->Deliver(datagram.localPort, datagram.remote, std::span(buffer).first(size));
}

void KerberosServers::Handle(const Datagram &datagram)
{
    kerberos::KDCRequest request;
    if (kerberos::ParseKDCRequest(datagram.bytes, &request) != kerberos::Result::SUCCESS)
        return;
    SeenRequest record;
    record.server = datagram.remote;
    record.type = request.type;
    record.clientName = request.hasClientName ? TextOf(request.clientName.components[0]) : "";
    record.realm = TextOf(request.realm);
    record.serviceName = TextOf(request.serviceName.components[0]) + "/" + TextOf(request.serviceName.components[1]);
    record.entryTypes = ListEntryTypes(request.preauthentication);
    record.nonce = request.nonce;
    record.receivedAt = *clock;
    const kerberos::PreauthenticationEntry *echo = kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_ECHO);
    if (echo != nullptr)
        record.echo.assign(echo->value.begin(), echo->value.end());
    if (request.type == kerberos::MessageType::TGS_REQUEST)
        ticketGrantingRequests++;

    bool answered = !silent;
    if (answered && silentRequests > 0) {
        silentRequests--;
        answered = false;
    }
    bool errorApplies = errorCount > 0 && (errorFor == kerberos::MessageType::UNKNOWN || errorFor == request.type) &&
                        (errorForClient.empty() || errorForClient == record.clientName);
    if (answered && errorApplies) {
        errorCount--;
        SendError(datagram, request, errorCode, errorTrusted, errorData);
        answered = false;
    }
    if (answered && request.type == kerberos::MessageType::AS_REQUEST)
        HandleAuthentication(datagram, request, &record);
    else if (answered)
        HandleTicketGranting(datagram, request, &record);
    seen.push_back(record);
}

void KerberosServers::HandleAuthentication(const Datagram &datagram, const kerberos::KDCRequest &request, SeenRequest *record)
{
    auto principal = principals.find(record->clientName);
    if (principal == principals.end()) {
        SendError(datagram, request, kerberos::ERROR_CLIENT_UNKNOWN, true, {});
        return;
    }
    const kerberos::Key &clientKey = principal->second.key;

    // The reply key: the client's, or for a chained request the one derived from the previous ticket's session key.
    kerberos::Key replyKey = clientKey;
    const kerberos::PreauthenticationEntry *previous =
        kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_PREVIOUS_TICKET);
    if (previous != nullptr) {
        bool valid = true;
        kerberos::DERReader tickets = kerberos::DERReader(previous->value, &valid).Enter(kerberos::TAG_SEQUENCE);
        std::span<const std::byte> ticket = tickets.GetRemaining();
        auto issued = ticketKeys.find(Bytes(ticket.begin(), ticket.end()));
        if (!valid || issued == ticketKeys.end()) {
            SendError(datagram, request, kerberos::ERROR_INTEGRITY_CHECK_FAILED, true, {});
            return;
        }
        replyKey = kerberos::DeriveChainedReplyKey(clientKey, issued->second);
        record->chained = true;
    }

    const kerberos::PreauthenticationEntry *timestamp =
        kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_TIMESTAMP);
    Bytes timestampPlain = timestamp != nullptr ? OpenEncryptedEntry(timestamp->value, replyKey, kerberos::USAGE_TIMESTAMP) : Bytes();
    if (timestampPlain.empty()) {
        SendError(datagram, request, kerberos::ERROR_PREAUTHENTICATION_FAILED, true, {});
        return;
    }
    record->time = ReadTimestamp(timestampPlain);
    if (Distance(record->time, *clock) > allowedSkew) {
        SendError(datagram, request, kerberos::ERROR_CLOCK_SKEW, true, {});
        return;
    }

    const kerberos::PreauthenticationEntry *proof =
        kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_CLIENT_PROOF);
    if (proof != nullptr && proof->value.size() == kerberos::CLIENT_PROOF_BYTES) {
        uint64_t proofTime = ReadLittleEndian<uint64_t>(proof->value, 0);
        record->proofValid = std::ranges::equal(proof->value, kerberos::MakeClientProof(clientKey, principal->second.gamertag, proofTime));
    }
    // An AS request's version entry is keyed with nonce 0.
    const kerberos::PreauthenticationEntry *version =
        kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_CLIENT_VERSION);
    std::array<std::byte, 160> expected;
    size_t expectedBytes = kerberos::WriteClientVersion(kerberos::DeriveNonceKey(clientKey, 0), titleId, titleVersion, expected);
    record->versionValid = version != nullptr && std::ranges::equal(version->value, std::span(expected).first(expectedBytes));

    kerberos::Key sessionKey = MakeKey();
    Bytes ticket = IssueTicket(sessionKey);
    kerberos::PreauthenticationList entries;
    Bytes creation;
    if (datagram.remote.address == machineAccountAddress) {
        // The machine's new account, under the nonce key of the key it asked with.
        std::array<std::byte, kerberos::ACCOUNT_CREATION_BYTES> plain;
        kerberos::WriteAccountCreation(newAccount, plain);
        creation.resize(plain.size() + 64);
        size_t size = 0;
        if (kerberos::BuildEncryptedData(kerberos::DeriveNonceKey(clientKey, request.nonce), kerberos::USAGE_ACCOUNT_CREATION, MakeConfounder(), plain,
                                         creation, &size) != kerberos::Result::SUCCESS)
            return;
        creation.resize(size);
        entries.entries[0] = kerberos::PreauthenticationEntry{.type = kerberos::PREAUTHENTICATION_ACCOUNT_CREATION, .value = creation};
        entries.count = 1;
        std::string accountName = TextOf(newAccount.gamertag) + "@" + TextOf(newAccount.domain);
        principals[accountName] = Principal{newAccount.key, TextOf(newAccount.gamertag)};
    }
    SendReply(datagram, kerberos::MessageType::AS_REPLY, request, replyKey, sessionKey, ticket, entries);
}

void KerberosServers::HandleTicketGranting(const Datagram &datagram, const kerberos::KDCRequest &request, SeenRequest *record)
{
    // The ticket and its authenticator, which carries the body's MD5 and the nonce.
    const kerberos::PreauthenticationEntry *proof = kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_TICKET);
    kerberos::APRequest ticketProof;
    if (proof == nullptr || kerberos::ParseAPRequest(proof->value, &ticketProof) != kerberos::Result::SUCCESS)
        return;
    auto issued = ticketKeys.find(Bytes(ticketProof.ticket.begin(), ticketProof.ticket.end()));
    if (issued == ticketKeys.end()) {
        SendError(datagram, request, kerberos::ERROR_INTEGRITY_CHECK_FAILED, true, {});
        return;
    }
    kerberos::Key sessionKey = issued->second;
    Bytes work(ticketProof.authenticator.cipher.size());
    std::span<const std::byte> plain;
    kerberos::Authenticator authenticator;
    bool proven = kerberos::DecryptMessage(sessionKey, kerberos::USAGE_TICKET_AUTHENTICATOR, ticketProof.authenticator.cipher, work, &plain) &&
                  kerberos::ParseAuthenticator(plain, &authenticator) == kerberos::Result::SUCCESS && authenticator.hasChecksum &&
                  authenticator.checksumType == kerberos::CHECKSUM_MD5 &&
                  std::ranges::equal(authenticator.checksum, xodk::crypto::hash::HashBytesMD5(request.body)) && authenticator.hasSequenceNumber &&
                  authenticator.sequenceNumber == request.nonce;
    if (!proven) {
        SendError(datagram, request, kerberos::ERROR_INTEGRITY_CHECK_FAILED, true, {});
        return;
    }
    record->time = authenticator.clientTime;
    record->clientName = TextOf(authenticator.clientName.components[0]);
    if (Distance(authenticator.clientTime, *clock) > allowedSkew) {
        SendError(datagram, request, kerberos::ERROR_CLOCK_SKEW, true, {});
        return;
    }

    kerberos::Key nonceKey = kerberos::DeriveNonceKey(sessionKey, request.nonce);
    const kerberos::PreauthenticationEntry *asked =
        kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_SERVICE_REQUEST);
    Bytes askedPlain = asked != nullptr ? OpenEncryptedEntry(asked->value, nonceKey, kerberos::USAGE_SERVICE_REQUEST) : Bytes();
    if (kerberos::ParseServiceRequest(askedPlain, &record->services) != kerberos::Result::SUCCESS)
        return;
    const kerberos::PreauthenticationEntry *version =
        kerberos::FindPreauthentication(request.preauthentication, kerberos::PREAUTHENTICATION_CLIENT_VERSION);
    std::array<std::byte, 160> expected;
    size_t expectedBytes = kerberos::WriteClientVersion(nonceKey, titleId, titleVersion, expected);
    record->versionValid = version != nullptr && std::ranges::equal(version->value, std::span(expected).first(expectedBytes));

    // The answer to each service, in the slots of the request's list.
    kerberos::ServiceList list;
    if (!kerberos::ArrangeServiceList(std::span(record->services.serviceIds).first(record->services.serviceCount), &list))
        return;
    kerberos::ServiceAddresses addresses;
    addresses.result = overallResult;
    addresses.userResults = userResults;
    addresses.userFlags = userFlags;
    addresses.bandwidth = bandwidth;
    addresses.gatewayAddress = ticketGrantingRequests > 1 ? secondGatewayAddress : gatewayAddress;
    for (size_t slot = 0; slot < kerberos::SERVICE_SLOTS; slot++) {
        uint32_t serviceId = list.ids[slot];
        if (serviceId == 0)
            continue;
        ServiceRule rule = serviceRules.count(serviceId) != 0 ? serviceRules[serviceId] : ServiceRule{.port = static_cast<uint16_t>(3000 + serviceId)};
        if (rule.omitted)
            continue;
        bool askAgain = rule.askAgainFirst && ticketGrantingRequests == 1;
        addresses.services[slot].serviceId = serviceId;
        addresses.services[slot].result = askAgain ? kerberos::SERVICE_ASK_AGAIN : rule.result;
        addresses.services[slot].port = askAgain || kerberos::IsFailure(rule.result) ? 0 : rule.port;
    }
    std::array<std::byte, kerberos::SERVICE_ADDRESSES_BYTES> addressesPlain;
    kerberos::WriteServiceAddresses(addresses, list.compact, addressesPlain);
    Bytes addressesEntry(addressesPlain.size() + 64);
    size_t size = 0;
    if (kerberos::BuildEncryptedData(nonceKey, kerberos::USAGE_SERVICE_ADDRESSES, MakeConfounder(), addressesPlain, addressesEntry, &size) !=
        kerberos::Result::SUCCESS)
        return;
    addressesEntry.resize(size);
    kerberos::PreauthenticationList entries;
    entries.entries[0] = kerberos::PreauthenticationEntry{.type = kerberos::PREAUTHENTICATION_SERVICE_ADDRESSES, .value = addressesEntry};
    entries.count = 1;

    kerberos::Key gatewayKey = MakeKey();
    Bytes ticket = IssueTicket(gatewayKey);
    kerberos::KDCRequest answeredAs = request;
    answeredAs.hasClientName = true;
    answeredAs.clientName = authenticator.clientName;
    answeredAs.realm = authenticator.clientRealm;
    SendReply(datagram, kerberos::MessageType::TGS_REPLY, answeredAs, sessionKey, gatewayKey, ticket, entries);
}

// --- The gateway

Gateway::Gateway(MemoryNetwork *network, KerberosServers *servers) : network(network), servers(servers) {}

void Gateway::Handle(const Datagram &datagram)
{
    if (silent)
        return;
    gateway::DatagramHeader header = gateway::InspectDatagram(datagram.bytes);
    if (header.kind == gateway::DatagramKind::KEY_EXCHANGE)
        HandleExchange(datagram);
    else if (header.kind == gateway::DatagramKind::PROTECTED && hasAssociation && header.index == ownIndex)
        HandlePacket(datagram);
}

void Gateway::HandleExchange(const Datagram &datagram)
{
    exchangeDatagrams.push_back(datagram.bytes);
    const Bytes &kept = exchangeDatagrams.back();
    gateway::InitiatorMessage message;
    if (gateway::ParseInitiatorMessage(kept, &message) != gateway::Result::SUCCESS) {
        exchangeDatagrams.pop_back();
        return;
    }
    exchanges.push_back(message);

    // The AP-REQ: the service ticket names the gateway key, and the authenticator's checksum binds it to the message.
    kerberos::APRequest request;
    if (kerberos::ParseAPRequest(message.apRequest, &request) != kerberos::Result::SUCCESS)
        return;
    auto issued = servers->ticketKeys.find(Bytes(request.ticket.begin(), request.ticket.end()));
    if (issued == servers->ticketKeys.end())
        return;
    kerberos::Key gatewayKey = issued->second;
    Bytes work(request.authenticator.cipher.size());
    std::span<const std::byte> plain;
    kerberos::Authenticator authenticator;
    gateway::ExchangeChecksum expected = gateway::ComputeExchangeChecksum(gatewayKey, message.authenticatedBytes);
    bool proven = request.options == kerberos::OPTION_MUTUAL_AUTHENTICATION &&
                  kerberos::DecryptMessage(gatewayKey, kerberos::USAGE_GATEWAY_AUTHENTICATOR, request.authenticator.cipher, work, &plain) &&
                  kerberos::ParseAuthenticator(plain, &authenticator) == kerberos::Result::SUCCESS && authenticator.hasChecksum &&
                  authenticator.checksumType == kerberos::CHECKSUM_KEY_EXCHANGE && std::ranges::equal(authenticator.checksum, expected);
    if (!proven)
        return;
    authenticator.checksum = {};
    authenticators.push_back(authenticator);
    if (silentExchanges > 0) {
        silentExchanges--;
        return;
    }

    // A repeat of the message that was answered gets the same answer: the association's keys stay.
    uint32_t switches = (corruptSubkey ? 1 : 0) | (corruptDescription ? 2 : 0) | static_cast<uint32_t>(cipherChoice) << 2 |
                        static_cast<uint32_t>(challenge.size()) << 8;
    if (hasAssociation && !answer.empty() && answeredNonce == message.fields.initiatorNonce && answerSwitches == switches) {
        network->Deliver(datagram.localPort, datagram.remote, answer);
        return;
    }

    gateway::ResponderFields fields;
    fields.cipherChoice = cipherChoice;
    fields.initiatorIndex = message.fields.initiatorIndex;
    fields.responderIndex = ownIndex;
    fields.initiatorNonce = message.fields.initiatorNonce;
    counter++;
    for (size_t index = 0; index < fields.responderNonce.size(); index++)
        fields.responderNonce[index] = static_cast<std::byte>(counter * 29 + index * 3);
    for (size_t index = 0; index < fields.console.identification.size(); index++)
        fields.console.identification[index] = static_cast<std::byte>(identificationBase + index);
    fields.console.publicAddress = consolePublicAddress;
    fields.console.publicPort = consolePublicPort;
    fields.console.lossTimeoutSeconds = lossTimeoutSeconds;
    fields.console.pulsePeriodSeconds = pulsePeriodSeconds;
    fields.integrityChallenge = challenge;
    gateway::PrivateValue privateValue;
    for (size_t index = 0; index < privateValue.size(); index++)
        privateValue[index] = static_cast<std::byte>(counter * 7 + index * 5 + 1);
    gateway::SharedSecret secret;
    gateway::SessionKeys derived;
    bool computed = gateway::ComputePublicValue(privateValue, &fields.publicValue) &&
                    gateway::ComputeSharedSecret(privateValue, message.fields.publicValue, &secret) == gateway::Result::SUCCESS &&
                    gateway::DeriveSessionKeys(gatewayKey, secret, fields.initiatorNonce, fields.responderNonce, &derived);
    if (!computed)
        return;
    gateway::DirectionKeys descriptionKeys = derived.responderToInitiator;
    if (corruptDescription)
        descriptionKeys.cipherKey[0] ^= std::byte{0x10};
    Bytes response(4096);
    size_t size = 0;
    if (gateway::BuildResponderHead(fields, descriptionKeys, response, &size) != gateway::Result::SUCCESS)
        return;
    gateway::ExchangeChecksum subkey =
        gateway::ComputeExchangeChecksum(gatewayKey, std::span(response).subspan(gateway::EXCHANGE_MARKER_BYTES, size - gateway::EXCHANGE_MARKER_BYTES));
    if (corruptSubkey)
        subkey[0] ^= std::byte{1};
    kerberos::APReplyPart part;
    part.clientTime = authenticator.clientTime;
    part.hasSubkey = true;
    part.subkeyType = kerberos::CHECKSUM_KEY_EXCHANGE;
    part.subkey = subkey;
    kerberos::Confounder confounder{};
    confounder[0] = static_cast<std::byte>(counter);
    std::array<std::byte, 256> reply;
    size_t replyBytes = 0;
    if (kerberos::BuildAPReply(part, gatewayKey, kerberos::USAGE_GATEWAY_REPLY, confounder, reply, &replyBytes) != kerberos::Result::SUCCESS ||
        gateway::AppendKerberosReply(std::span(reply).first(replyBytes), response, &size) != gateway::Result::SUCCESS)
        return;

    keys = derived;
    cipher = (cipherChoice & gateway::CIPHER_CHOICE_DES) != 0 ? xodk::crypto::cipher::BlockCipher::DES : xodk::crypto::cipher::BlockCipher::TRIPLE_DES;
    consoleIndex = message.fields.initiatorIndex;
    console = datagram.remote;
    window = gateway::ReplayWindow{};
    nextSequenceNumber = 1;
    hasAssociation = true;
    answeredNonce = message.fields.initiatorNonce;
    answer.assign(response.begin(), response.begin() + size);
    answerSwitches = switches;
    network->Deliver(datagram.localPort, datagram.remote, answer);
}

void Gateway::HandlePacket(const Datagram &datagram)
{
    std::array<std::byte, gateway::MAXIMUM_DATA_BYTES> plain;
    gateway::OpenedPacket packet;
    if (gateway::OpenPacket(keys.initiatorToResponder, cipher, &window, datagram.bytes, plain, &packet) != gateway::Result::SUCCESS) {
        refusedPackets++;
        return;
    }
    SeenPacket record;
    record.sequenceNumber = packet.sequenceNumber;
    record.transport = packet.content.transport;
    record.data.assign(packet.content.data.begin(), packet.content.data.end());
    gateway::ControlMessage message;
    bool internal = packet.content.transport == gateway::Transport::INTERNAL &&
                    gateway::ParseControlMessage(packet.content.data, &message) == gateway::Result::SUCCESS;
    if (internal) {
        record.messageType = message.type;
        if (message.type == gateway::MESSAGE_DELETE) {
            static_cast<void>(gateway::ParseDeleteMessage(message, &record.deleteReason));
            hasAssociation = false;
        }
    }
    if (internal && message.type == gateway::MESSAGE_PRESENCE_PULSE && answerPulses)
        record.sentSequenceNumber = nextSequenceNumber;
    if (internal && message.type == gateway::MESSAGE_PORT_FILTER_TEST) {
        // The answer to a port-filter test travels in the tunnel of the gateway the test names for it.
        portFilterTests++;
        std::array<std::byte, gateway::MESSAGE_HEADER_BYTES> reply;
        size_t size = 0;
        if (portFilterAnswerer != nullptr && portFilterAnswerer->hasAssociation &&
            gateway::BuildControlMessage(gateway::MESSAGE_PORT_FILTER_REPLY, {}, reply, &size) == gateway::Result::SUCCESS) {
            gateway::PacketContent content;
            content.data = std::span(reply).first(size);
            portFilterAnswerer->Send(content);
        }
    }
    packets.push_back(record);
    if (internal && message.type == gateway::MESSAGE_FORWARD && forward)
        forward(message.body);
    if (internal && message.type == gateway::MESSAGE_PRESENCE_PULSE && answerPulses) {
        // The pulse reply: the highest sequence number processed, then the users' notifications.
        Bytes body(sizeof(uint32_t));
        uint32_t processed = namePreviousPulse ? previousPulse : packet.sequenceNumber;
        previousPulse = packet.sequenceNumber;
        WriteLittleEndian<uint32_t>(body, 0, confirmPulses ? processed + processedAhead : 0);
        body.insert(body.end(), pulseNotifications.begin(), pulseNotifications.end());
        Bytes reply(body.size() + gateway::MESSAGE_HEADER_BYTES);
        size_t size = 0;
        if (gateway::BuildControlMessage(gateway::MESSAGE_PULSE_REPLY, body, reply, &size) == gateway::Result::SUCCESS) {
            gateway::PacketContent content;
            content.data = std::span(reply).first(size);
            Send(content);
        }
    }
    if (!internal && packet.content.transport != gateway::Transport::INTERNAL && !(service && service(packet.content))) {
        // A service behind the gateway that sends back what it gets, with the ports swapped.
        gateway::PacketContent content = packet.content;
        std::swap(content.sourcePort, content.destinationPort);
        Send(content);
    }
}

void Gateway::Send(const gateway::PacketContent &content)
{
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> packet;
    size_t size = 0;
    if (gateway::SealPacket(keys.responderToInitiator, cipher, consoleIndex, nextSequenceNumber, content, packet, &size) != gateway::Result::SUCCESS)
        return;
    nextSequenceNumber++;
    network->Deliver(gateway::GATEWAY_PORT, console, std::span(packet).first(size));
}

void Gateway::SendDelete(uint32_t reason)
{
    std::array<std::byte, 8> message;
    size_t size = 0;
    if (gateway::BuildDeleteMessage(reason, message, &size) != gateway::Result::SUCCESS)
        return;
    gateway::PacketContent content;
    content.data = std::span(message).first(size);
    Send(content);
}

// --- Everything together

World::World() : servers(&network, &serviceClock), gateway(&network, &servers), secondGateway(&network, &servers) {}

logon::Interfaces World::GetInterfaces()
{
    return logon::Interfaces{&network, &resolver, &environment, &console, &tickets};
}

void World::RunService()
{
    std::vector<Datagram> taken;
    taken.swap(network.sent);
    for (const Datagram &datagram : taken) {
        if (datagram.localPort == kerberos::CLIENT_PORT && datagram.remote.port == kerberos::SERVER_PORT)
            servers.Handle(datagram);
        else if (datagram.localPort == gateway::GATEWAY_PORT && datagram.remote.port == gateway::GATEWAY_PORT)
            (datagram.remote.address == servers.secondGatewayAddress ? secondGateway : gateway).Handle(datagram);
    }
}

void World::Advance(logon::Milliseconds duration)
{
    now += duration;
    uint64_t fileTime = static_cast<uint64_t>(duration.count()) * 10'000;
    environment.systemTime += fileTime;
    environment.microseconds += static_cast<uint64_t>(duration.count()) * 1000;
    serviceClock += fileTime;
}

}  // namespace simulated
