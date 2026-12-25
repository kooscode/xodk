// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A sign-in's association with its security gateway (online/logon/logon.h), from UDP port 3074 to the gateway's port
// 3074. The key exchange: the initiator message goes out every 2 s, five times in all, each time with the same index,
// nonce and public value and a new AP-REQ and padding; a response that does not check out is dropped and the repeats
// go on; 2 s after the last send the exchange has failed, and the sign-in tries once more with a new service ticket.
// Once established: any packet the gateway sends shows that it is alive, and its silence for the loss time-out it
// named ends the sign-in; a pulse goes out when nothing was sent for the pulse period it named, which also keeps a
// NAT's mapping open; a delete message from the gateway ends the sign-in at once.
//
// The exchange's two computations in the Diffie-Hellman group (the console's public value, and the keys from a
// response) are slow work (logon.cpp): Update leaves both to RunSlowWork. A response handed over by
// HandleGatewayDatagram is checked in that call.

#include "online/logon/logon.h"

#include <algorithm>

namespace xodk::online::logon {

namespace {

constexpr Milliseconds EXCHANGE_REPEAT_PERIOD{gateway::EXCHANGE_REPEAT_PERIOD_SECONDS * 1000};
constexpr uint32_t EXCHANGE_SENDS = gateway::EXCHANGE_REPEAT_COUNT + 1;

// The service library's internal code for a gateway that could not be reached.
constexpr uint32_t DETAIL_GATEWAY_UNREACHABLE = 0x8015190E;

// The low bits of a user's flags that travel in the key exchange.
constexpr uint32_t USER_SLOT_FLAGS = 0x1F;

// A period the gateway named in seconds, or the one that holds when it named none.
Milliseconds GetPeriod(uint16_t namedSeconds, uint32_t defaultSeconds)
{
    return std::chrono::seconds(namedSeconds != 0 ? namedSeconds : defaultSeconds);
}

}  // namespace

// --- The key exchange

// Starts the key exchange with the gateway of the presence service, or of the signature service when presence was not
// granted. Without either the sign-in is established with no association: nothing is behind a gateway it must hold.
void Logon::EnterGateway()
{
    size_t group = FindGrantingGroup(SERVICE_PRESENCE);
    if (group == SERVICE_GROUPS)
        group = FindGrantingGroup(SERVICE_SIGNATURE);
    if (group == SERVICE_GROUPS) {
        phase = Phase::ESTABLISHED;
        result = Result::ESTABLISHED;
        return;
    }
    phase = Phase::GATEWAY_EXCHANGE;
    gatewayGroup = group;
    gatewayEndpoint = Endpoint{serviceTickets[group].gatewayAddress, gateway::GATEWAY_PORT};
    interfaces.environment->FillRandom(privateValue);
    work.privateValue = privateValue;
    NoteSlowWork(WORK_COMPUTE_PUBLIC_VALUE, Waiting::PUBLIC_VALUE);
}

// The console's public value is computed: the exchange's fields are made and its first message is due.
void Logon::StartGatewayExchange()
{
    if (!work.hasPublicValue) {
        Fail(Result::OUT_OF_MEMORY, 0);
        return;
    }
    initiator = gateway::InitiatorFields{};
    initiator.logonGateway = true;
    initiator.publicValue = work.publicValue;
    // The console's index: a zero byte, a 16-bit counter that is never 0, and the association's slot, which is 0.
    std::array<std::byte, 2> counter{};
    while (counter[0] == std::byte{0} && counter[1] == std::byte{0})
        interfaces.environment->FillRandom(counter);
    initiator.initiatorIndex = {std::byte{0}, counter[0], counter[1], std::byte{0}};
    interfaces.environment->FillRandom(initiator.initiatorNonce);
    for (size_t port = 0; port < PORT_COUNT; port++) {
        if (users[port].userId != 0)
            initiator.userSlots[port] = gateway::MakeUserSlot(static_cast<uint8_t>(users[port].userFlags & USER_SLOT_FLAGS), chainPositions[port]);
    }
    requestTimeCount = 0;
    exchangeSends = 0;
    nextExchangeStep = currentTime;
}

void Logon::UpdateGatewayExchange(Milliseconds now)
{
    size_t size = 0;
    Endpoint from;
    while (interfaces.transport->Receive(gateway::GATEWAY_PORT, receiveBuffer, &size, &from)) {
        if (DeferResponse(size))
            return;
        ProcessGatewayDatagram(std::span(receiveBuffer).first(size), from, now);
        if (phase != Phase::GATEWAY_EXCHANGE)
            return;
    }
    if (now < nextExchangeStep)
        return;
    if (exchangeSends < EXCHANGE_SENDS) {
        SendInitiatorMessage(now);
        return;
    }
    // No valid response to any send. The first time, new service tickets are fetched and the exchange is run again.
    privateValue.fill(std::byte{0});
    gatewayFailures++;
    if (gatewayFailures > 1) {
        Fail(Result::GATEWAY_UNREACHABLE, DETAIL_GATEWAY_UNREACHABLE);
        return;
    }
    useServiceCache = false;
    hasServiceTicket = {};
    askAgain = {};
    EnterServiceTicket(0);
}

// Builds the initiator message of an exchange under the service ticket of a group into the send buffer: the fields,
// a new AP-REQ whose time is noted among the exchange's request times, and new padding. False, with the sign-in
// failed, when the message does not fit a datagram.
bool Logon::BuildExchangeMessage(size_t group, const gateway::InitiatorFields &fields, std::array<uint64_t, REQUEST_TIMES> *times, size_t *timeCount,
                                 size_t *size)
{
    const kerberos::TicketGrant &serviceTicket = serviceTickets[group].grant;
    uint64_t time = TakeTime();
    gateway::InitiatorHead head = gateway::BuildInitiatorHead(fields);
    gateway::ExchangeChecksum checksum = gateway::ComputeExchangeChecksum(serviceTicket.sessionKey, head);
    kerberos::Confounder confounder;
    interfaces.environment->FillRandom(confounder);
    std::array<std::byte, kerberos::MAX_MESSAGE_BYTES> request;
    size_t requestBytes = 0;
    if (kerberos::BuildGatewayRequest(serviceTicket, checksum, time, confounder, request, &requestBytes) != kerberos::Result::SUCCESS)
        return false;
    // The padding is taken from the plain buffer, which nothing else uses while a message is built.
    std::span<std::byte> padding = std::span(plainBuffer).first(gateway::GetInitiatorPaddingBytes(requestBytes));
    interfaces.environment->FillRandom(padding);
    if (gateway::BuildInitiatorMessage(head, std::span(request).first(requestBytes), padding, sendBuffer, size) != gateway::Result::SUCCESS)
        return false;
    // The response names the time of one of the last requests.
    (*times)[*timeCount % REQUEST_TIMES] = time;
    (*timeCount)++;
    return true;
}

void Logon::SendInitiatorMessage(Milliseconds now)
{
    size_t size = 0;
    if (!BuildExchangeMessage(gatewayGroup, initiator, &requestTimes, &requestTimeCount, &size)) {
        Fail(Result::REQUEST_TOO_LARGE, 0);
        return;
    }
    // A send the network refuses is one more lost datagram: the repeats go on.
    static_cast<void>(interfaces.transport->Send(gateway::GATEWAY_PORT, gatewayEndpoint, std::span(sendBuffer).first(size)));
    gatewayDatagramCount++;
    exchangeSends++;
    nextExchangeStep = now + EXCHANGE_REPEAT_PERIOD;
}

// Checks a response to an exchange: it echoes the exchange's index and nonce, its AP-REP opens under the gateway key
// of the group's ticket and repeats the time of a request sent, and that AP-REP's subkey is the HMAC of the response.
// SUCCESS with the association, INTEGRITY_CHALLENGE_REFUSED for a response that passes all of it and carries a
// challenge, anything else for a response to drop.
gateway::Result Logon::CheckExchangeResponse(std::span<const std::byte> datagram, size_t group, const gateway::InitiatorFields &fields,
                                             std::span<const uint64_t> times, const gateway::PrivateValue &exchangeValue,
                                             gateway::Association *established)
{
    const kerberos::Key &gatewayKey = serviceTickets[group].grant.sessionKey;
    gateway::ResponderMessage message;
    gateway::Result parsed = gateway::ParseResponderMessage(datagram, fields.initiatorIndex, fields.initiatorNonce, fields.logonGateway, &message);
    if (parsed != gateway::Result::SUCCESS)
        return parsed;
    gateway::ExchangeChecksum subkey;
    if (kerberos::ReadGatewayReply(message.apReply, gatewayKey, times, subkey) != kerberos::Result::SUCCESS)
        return gateway::Result::AUTHENTICATION_FAILED;
    return gateway::CompleteExchange(message, gatewayKey, exchangeValue, subkey, established);
}

// True when the datagram of size bytes that Update took into the receive buffer is a gateway's response to an
// exchange under way, the sign-in's own or a NAT type decision's: its check is noted as slow work, and the step that
// took it stops until the check is done.
bool Logon::DeferResponse(size_t size)
{
    if (!IsGatewayResponse(std::span(receiveBuffer).first(size)))
        return false;
    bool isOwn = phase == Phase::GATEWAY_EXCHANGE;
    if (!isOwn && !(hasAssociation && detectionState == DetectionState::EXCHANGE))
        return false;
    work.isDetection = !isOwn;
    work.responseBytes = size;
    work.privateValue = isOwn ? privateValue : detectionValue;
    NoteSlowWork(WORK_CHECK_RESPONSE, isOwn ? Waiting::RESPONSE : Waiting::DETECTION_RESPONSE);
    return true;
}

// The check of a deferred response, as slow work: from the receive buffer into the work's own fields.
void Logon::CheckDeferredResponse()
{
    std::span<const std::byte> datagram = std::span(receiveBuffer).first(work.responseBytes);
    if (work.isDetection) {
        std::span<const uint64_t> times = std::span(detectionTimes).first(std::min(detectionTimeCount, REQUEST_TIMES));
        work.responseResult = CheckExchangeResponse(datagram, detectionGroup, detectionInitiator, times, work.privateValue, &work.established);
        return;
    }
    std::span<const uint64_t> times = std::span(requestTimes).first(std::min(requestTimeCount, REQUEST_TIMES));
    work.responseResult = CheckExchangeResponse(datagram, gatewayGroup, initiator, times, work.privateValue, &work.established);
}

void Logon::HandleGatewayResponse(std::span<const std::byte> datagram, Milliseconds now)
{
    std::span<const uint64_t> times = std::span(requestTimes).first(std::min(requestTimeCount, REQUEST_TIMES));
    gateway::Association established;
    gateway::Result completed = CheckExchangeResponse(datagram, gatewayGroup, initiator, times, privateValue, &established);
    ApplyGatewayResponse(completed, established, now);
}

// A response that checks out establishes the association; one that carries an integrity challenge ends the sign-in;
// any other is dropped.
void Logon::ApplyGatewayResponse(gateway::Result completed, const gateway::Association &established, Milliseconds now)
{
    if (phase != Phase::GATEWAY_EXCHANGE)
        return;
    if (completed == gateway::Result::INTEGRITY_CHALLENGE_REFUSED) {
        Fail(Result::INTEGRITY_CHALLENGE, 0);
        return;
    }
    if (completed != gateway::Result::SUCCESS)
        return;

    privateValue.fill(std::byte{0});
    association = established;
    hasAssociation = true;
    receiveWindow = gateway::ReplayWindow{};
    nextSequenceNumber = 1;
    lastReceived = now;
    lastSent = now;
    lastPulse = now;
    for (size_t index = 0; index < serviceCount; index++) {
        ServiceInfo &service = services[index];
        service.reachable = service.state == ServiceState::GRANTED && FindGrantingGroup(service.serviceId) == gatewayGroup;
    }
    phase = Phase::ESTABLISHED;
    result = Result::ESTABLISHED;
    // With nothing else to send, an empty pulse tells the gateway that the exchange completed.
    std::array<std::byte, gateway::MESSAGE_HEADER_BYTES> pulse;
    size_t pulseBytes = 0;
    if (gateway::BuildPulse(pulse, &pulseBytes) == gateway::Result::SUCCESS)
        SendControlMessage(std::span(pulse).first(pulseBytes));
}

// --- The established association

gateway::Result Logon::SendPacket(const gateway::PacketContent &content)
{
    if (!hasAssociation)
        return gateway::Result::INVALID_PARAMETER;
    size_t size = 0;
    gateway::Result sealed = gateway::SealPacket(association.keys.initiatorToResponder, association.cipher, association.responderIndex,
                                                 nextSequenceNumber, content, sendBuffer, &size);
    if (sealed != gateway::Result::SUCCESS)
        return sealed;
    nextSequenceNumber++;
    static_cast<void>(interfaces.transport->Send(gateway::GATEWAY_PORT, gatewayEndpoint, std::span(sendBuffer).first(size)));
    gatewayDatagramCount++;
    lastSent = currentTime;
    return gateway::Result::SUCCESS;
}

void Logon::SendControlMessage(std::span<const std::byte> message)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::INTERNAL;
    content.data = message;
    // A message that cannot be sealed is one more lost datagram.
    static_cast<void>(SendPacket(content));
}

// Tells the gateway that the console drops the association, and forgets its keys.
void Logon::DropAssociation(uint32_t reason)
{
    std::array<std::byte, gateway::MESSAGE_HEADER_BYTES + sizeof(uint32_t)> message;
    size_t size = 0;
    if (gateway::BuildDeleteMessage(reason, message, &size) == gateway::Result::SUCCESS)
        SendControlMessage(std::span(message).first(size));
    hasAssociation = false;
    association = gateway::Association{};
    for (size_t index = 0; index < serviceCount; index++)
        services[index].reachable = false;
    // The association of a NAT type decision under way ends with the sign-in's.
    CloseDetection(true);
}

void Logon::UpdateAssociation(Milliseconds now)
{
    if (!hasAssociation)
        return;
    size_t size = 0;
    Endpoint from;
    while (interfaces.transport->Receive(gateway::GATEWAY_PORT, receiveBuffer, &size, &from)) {
        if (DeferResponse(size))
            return;
        ProcessGatewayDatagram(std::span(receiveBuffer).first(size), from, now);
        if (!hasAssociation)
            return;
    }
    if (phase == Phase::ESTABLISHED)
        UpdateNATDetection(now);
    KeepAssociation(now);
}

bool Logon::IsGatewayResponse(std::span<const std::byte> datagram)
{
    if (gateway::InspectDatagram(datagram).kind != gateway::DatagramKind::KEY_EXCHANGE)
        return false;
    gateway::EntryReader entries(datagram.subspan(gateway::EXCHANGE_MARKER_BYTES));
    gateway::Entry first;
    return entries.ReadNext(&first) == gateway::ReadStep::ITEM && first.type == gateway::ENTRY_GATEWAY_RESPONDER;
}

// While the key exchange runs, only a gateway's response counts, and one that leaves the exchange where it was has
// been dropped. With the association: the sign-in's own packets first, then the association of a NAT type decision;
// what is neither's belongs to the consoles' own sessions.
void Logon::HandleGatewayDatagram(std::span<const std::byte> datagram, const Endpoint &from, Milliseconds now)
{
    ProcessGatewayDatagram(datagram, from, now);
    SettleSlowWork(now);
}

void Logon::ProcessGatewayDatagram(std::span<const std::byte> datagram, const Endpoint &from, Milliseconds now)
{
    currentTime = now;
    gateway::DatagramHeader header = gateway::InspectDatagram(datagram);
    if (phase == Phase::GATEWAY_EXCHANGE) {
        if (header.kind != gateway::DatagramKind::KEY_EXCHANGE)
            return;
        HandleGatewayResponse(datagram, now);
        if (phase == Phase::GATEWAY_EXCHANGE)
            droppedResponseCount++;
        return;
    }
    if (!hasAssociation)
        return;
    if (header.kind == gateway::DatagramKind::PROTECTED && header.index == initiator.initiatorIndex)
        HandleProtectedPacket(datagram, now);
    else if (!HandleDetectionDatagram(datagram, header, now) && datagramHandler != nullptr)
        datagramHandler->HandleDatagram(datagram, header, from, now);
}

void Logon::KeepAssociation(Milliseconds now)
{
    if (!hasAssociation)
        return;
    currentTime = now;
    const gateway::ConsoleDescription &console = association.console;
    if (now - lastReceived >= GetPeriod(console.lossTimeoutSeconds, gateway::DEFAULT_LOSS_TIMEOUT_SECONDS)) {
        DropAssociation(gateway::DELETE_REASON_CLOSED);
        LoseAssociation(Result::CONNECTION_LOST);
        return;
    }
    // A pulse is due when the last one is a period old and nothing else was sent for a period either, or state or an
    // acknowledgement waits for it; and at once when one was asked for.
    Milliseconds period = GetPeriod(console.pulsePeriodSeconds, gateway::DEFAULT_PULSE_PERIOD_SECONDS);
    bool pending = pulseSource != nullptr && pulseSource->HasPendingPulse();
    bool due = now - lastPulse >= period && (now - lastSent >= period || pending);
    if (due || pulseRequested)
        SendPulse(now);
}

// The sign-in's gateway gets the pulse that can carry presence state: the pulse source's, or without one a pulse that
// acknowledges no notification and carries no state.
void Logon::SendPulse(Milliseconds now)
{
    std::array<std::byte, gateway::MAXIMUM_PRESENCE_PULSE_BYTES> pulse;
    size_t size = 0;
    gateway::Result built = pulseSource != nullptr ? pulseSource->BuildPulse(nextSequenceNumber, pulse, &size)
                                                   : gateway::BuildPresencePulse(0, {}, pulse, &size);
    if (built == gateway::Result::SUCCESS)
        SendControlMessage(std::span(pulse).first(size));
    lastPulse = now;
    pulseRequested = false;
}

// Ends the sign-in for what the presence service answered when it was told about the users.
void Logon::EndForPresence(uint32_t presenceCode)
{
    if (phase != Phase::ESTABLISHED || !hasAssociation)
        return;
    if (presenceCode == CODE_PRESENCE_FLUSH_TICKETS) {
        DropAssociation(gateway::DELETE_REASON_CLOSED);
        Fail(Result::CONNECTION_LOST, presenceCode);
        NoteSlowWork(WORK_DELETE_SERVICE_TICKETS, Waiting::NONE);
        SettleSlowWork(currentTime);
        return;
    }
    Fail(presenceCode == CODE_PRESENCE_SERVER_BUSY ? Result::SERVERS_TOO_BUSY : Result::PRESENCE_FAILED, presenceCode);
}

// A packet that passes the replay window, its tag and its decryption shows that the gateway is alive. A delete message
// ends the sign-in; every other packet goes to the packet handler.
void Logon::HandleProtectedPacket(std::span<const std::byte> datagram, Milliseconds now)
{
    gateway::OpenedPacket packet;
    gateway::Result opened =
        gateway::OpenPacket(association.keys.responderToInitiator, association.cipher, &receiveWindow, datagram, plainBuffer, &packet);
    if (opened != gateway::Result::SUCCESS)
        return;
    lastReceived = now;
    gateway::ControlMessage message;
    uint32_t reason = 0;
    bool deleted = packet.content.transport == gateway::Transport::INTERNAL &&
                   gateway::ParseControlMessage(packet.content.data, &message) == gateway::Result::SUCCESS &&
                   message.type == gateway::MESSAGE_DELETE && gateway::ParseDeleteMessage(message, &reason) == gateway::Result::SUCCESS;
    if (!deleted) {
        if (packet.content.transport == gateway::Transport::INTERNAL && message.type == gateway::MESSAGE_PORT_FILTER_REPLY)
            NotePortFilterReply();
        if (packet.content.transport == gateway::Transport::INTERNAL && message.type == gateway::MESSAGE_FORWARD && datagramHandler != nullptr)
            datagramHandler->HandleForwardedMessage(message.body, now);
        if (packetHandler != nullptr)
            packetHandler->HandlePacket(packet);
        return;
    }
    // The gateway has dropped the association already: it gets no answer.
    hasAssociation = false;
    association = gateway::Association{};
    for (size_t index = 0; index < serviceCount; index++)
        services[index].reachable = false;
    if (reason != gateway::DELETE_REASON_DUPLICATE_LOGON) {
        LoseAssociation(Result::CONNECTION_LOST);
        return;
    }
    // The service tickets belong to a session the service has ended.
    LoseAssociation(Result::DUPLICATE_LOGON);
    NoteSlowWork(WORK_DELETE_SERVICE_TICKETS, Waiting::NONE);
}

// The association is gone: an established sign-in ends for it; one that had ended already keeps its result.
void Logon::LoseAssociation(Result reason)
{
    if (phase == Phase::ESTABLISHED)
        Fail(reason, 0);
}

}  // namespace xodk::online::logon
