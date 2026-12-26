// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// How an established sign-in decides the console's NAT type (online/logon/logon.h), with the gateway of the NAT
// detection service as a second gateway beside its own. No NAT (the first gateway saw the console's own address), no
// second gateway, the same gateway for both, or a second gateway that does not answer: open, and nothing is kept.
// Otherwise the ordinary key exchange with the second gateway, under the detection service's ticket, shows the public
// port that gateway sees: another port than the first gateway saw is a strict NAT. With the same port a port-filter
// test goes to the second gateway inside its tunnel, up to four times more than two seconds apart; its answer comes
// through any gateway's tunnel when the NAT lets packets from other senders in (open), and not at all otherwise
// (moderate). A decision is kept, and the second association is closed once it is made.

#include "online/logon/logon.h"

#include <algorithm>

namespace xodk::online::logon {

namespace {

constexpr Milliseconds EXCHANGE_REPEAT_PERIOD{gateway::EXCHANGE_REPEAT_PERIOD_SECONDS * 1000};
constexpr uint32_t EXCHANGE_SENDS = gateway::EXCHANGE_REPEAT_COUNT + 1;
constexpr Milliseconds TEST_PERIOD{gateway::PORT_FILTER_TEST_PERIOD_SECONDS * 1000};

// The slot of the second association in the console's index, whose last byte it is; the sign-in's own is 0.
constexpr std::byte DETECTION_SLOT{1};

}  // namespace

// Sends a message to the second gateway inside its tunnel.
void Logon::SendDetectionMessage(std::span<const std::byte> message)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::INTERNAL;
    content.data = message;
    size_t size = 0;
    gateway::Result sealed = gateway::SealPacket(detectionAssociation.keys.initiatorToResponder, detectionAssociation.cipher,
                                                 detectionAssociation.responderIndex, detectionSequenceNumber, content, sendBuffer, &size);
    if (sealed != gateway::Result::SUCCESS)
        return;
    detectionSequenceNumber++;
    static_cast<void>(interfaces.transport->Send(gateway::GATEWAY_PORT, detectionEndpoint, std::span(sendBuffer).first(size)));
    gatewayDatagramCount++;
}

// Ends the second association; an established one is told with a delete message.
void Logon::CloseDetection(bool tellGateway)
{
    if (detectionState == DetectionState::TESTING && tellGateway) {
        std::array<std::byte, gateway::MESSAGE_HEADER_BYTES + sizeof(uint32_t)> message;
        size_t size = 0;
        if (gateway::BuildDeleteMessage(gateway::DELETE_REASON_CLOSED, message, &size) == gateway::Result::SUCCESS)
            SendDetectionMessage(std::span(message).first(size));
    }
    if (detectionState != DetectionState::IDLE)
        detectionState = DetectionState::CLOSED;
    detectionAssociation = gateway::Association{};
    detectionValue.fill(std::byte{0});
}

// One step of the decision, each frame of an established sign-in.
void Logon::UpdateNATDetection(Milliseconds now)
{
    if (decidedNATType != NATType::UNKNOWN || detectionState == DetectionState::CLOSED)
        return;
    if (detectionState == DetectionState::IDLE) {
        // Without a NAT, or without a second gateway to compare with, there is nothing to decide.
        size_t group = FindGrantingGroup(SERVICE_NAT_DETECTION);
        if (association.console.publicAddress == interfaces.transport->GetLocalAddress() || group == SERVICE_GROUPS ||
            serviceTickets[group].gatewayAddress == serviceTickets[gatewayGroup].gatewayAddress)
            return;
        detectionGroup = group;
        detectionEndpoint = Endpoint{serviceTickets[group].gatewayAddress, gateway::GATEWAY_PORT};
        interfaces.environment->FillRandom(detectionValue);
        work.privateValue = detectionValue;
        NoteSlowWork(WORK_COMPUTE_PUBLIC_VALUE, Waiting::DETECTION_PUBLIC_VALUE);
        return;
    }
    if (now < detectionStep)
        return;
    if (detectionState == DetectionState::EXCHANGE) {
        // The initiator message, repeated like the sign-in's own; a gateway that never answers leaves the type open.
        size_t size = 0;
        if (detectionSends >= EXCHANGE_SENDS || !BuildExchangeMessage(detectionGroup, detectionInitiator, &detectionTimes, &detectionTimeCount, &size)) {
            CloseDetection(false);
            return;
        }
        static_cast<void>(interfaces.transport->Send(gateway::GATEWAY_PORT, detectionEndpoint, std::span(sendBuffer).first(size)));
        gatewayDatagramCount++;
        detectionSends++;
        detectionStep = now + EXCHANGE_REPEAT_PERIOD;
        return;
    }
    // A test, when the one before is more than a period old; after the last one's period without an answer the NAT
    // filters by sender.
    if (detectionSends >= gateway::PORT_FILTER_TEST_COUNT) {
        decidedNATType = NATType::MODERATE;
        CloseDetection(true);
        return;
    }
    std::array<std::byte, gateway::MESSAGE_HEADER_BYTES> test;
    size_t size = 0;
    if (gateway::BuildPortFilterTest(test, &size) == gateway::Result::SUCCESS)
        SendDetectionMessage(std::span(test).first(size));
    detectionSends++;
    detectionStep = now + TEST_PERIOD + Milliseconds{1};
}

// The console's public value for the exchange with the second gateway is computed: the exchange's fields are made
// and its first message goes out. Without the value the type stays open for this sign-in.
void Logon::StartDetectionExchange(Milliseconds now)
{
    if (phase != Phase::ESTABLISHED || !hasAssociation || detectionState != DetectionState::IDLE)
        return;
    if (!work.hasPublicValue) {
        detectionState = DetectionState::CLOSED;
        detectionValue.fill(std::byte{0});
        return;
    }
    detectionInitiator = gateway::InitiatorFields{};
    detectionInitiator.publicValue = work.publicValue;
    std::array<std::byte, 2> counter{};
    while (counter[0] == std::byte{0} && counter[1] == std::byte{0})
        interfaces.environment->FillRandom(counter);
    detectionInitiator.initiatorIndex = {std::byte{0}, counter[0], counter[1], DETECTION_SLOT};
    interfaces.environment->FillRandom(detectionInitiator.initiatorNonce);
    detectionInitiator.userSlots = initiator.userSlots;
    detectionTimeCount = 0;
    detectionSends = 0;
    detectionStep = now;
    detectionWindow = gateway::ReplayWindow{};
    detectionSequenceNumber = 1;
    detectionState = DetectionState::EXCHANGE;
    UpdateNATDetection(now);
}

// The second gateway's response, checked: one that checks out shows the public port that gateway sees the console at.
void Logon::ApplyDetectionResponse(gateway::Result completed, const gateway::Association &established, Milliseconds now)
{
    if (!hasAssociation || detectionState != DetectionState::EXCHANGE || completed != gateway::Result::SUCCESS)
        return;
    detectionValue.fill(std::byte{0});
    detectionAssociation = established;
    detectionState = DetectionState::TESTING;
    detectionSends = 0;
    detectionStep = now;
    // Two gateways that see the console at different ports: the NAT maps by destination.
    if (established.console.publicPort != association.console.publicPort) {
        decidedNATType = NATType::STRICT;
        CloseDetection(true);
    }
}

// A datagram that is not a packet of the sign-in's own association: true when it is the second gateway's (a response
// to the exchange with it, or a packet on its association), whatever became of it; false for one that is neither
// gateway's.
bool Logon::HandleDetectionDatagram(std::span<const std::byte> datagram, const gateway::DatagramHeader &header, Milliseconds now)
{
    if (header.kind == gateway::DatagramKind::KEY_EXCHANGE) {
        if (!IsGatewayResponse(datagram))
            return false;
        if (detectionState != DetectionState::EXCHANGE)
            return true;
        std::span<const uint64_t> times = std::span(detectionTimes).first(std::min(detectionTimeCount, REQUEST_TIMES));
        gateway::Association established;
        gateway::Result completed = CheckExchangeResponse(datagram, detectionGroup, detectionInitiator, times, detectionValue, &established);
        ApplyDetectionResponse(completed, established, now);
        return true;
    }
    if (detectionState != DetectionState::TESTING || header.kind != gateway::DatagramKind::PROTECTED ||
        header.index != detectionInitiator.initiatorIndex)
        return false;
    gateway::OpenedPacket packet;
    gateway::ControlMessage message;
    if (gateway::OpenPacket(detectionAssociation.keys.responderToInitiator, detectionAssociation.cipher, &detectionWindow, datagram, plainBuffer,
                            &packet) != gateway::Result::SUCCESS ||
        packet.content.transport != gateway::Transport::INTERNAL ||
        gateway::ParseControlMessage(packet.content.data, &message) != gateway::Result::SUCCESS)
        return true;
    if (message.type == gateway::MESSAGE_PORT_FILTER_REPLY) {
        NotePortFilterReply();
    } else if (message.type == gateway::MESSAGE_DELETE) {
        // The second gateway dropped the association while the test ran.
        decidedNATType = NATType::OPEN;
        CloseDetection(false);
    }
    return true;
}

// A port-filter reply came through a gateway's tunnel: while the test runs it shows a NAT that lets other senders in.
void Logon::NotePortFilterReply()
{
    if (detectionState != DetectionState::TESTING)
        return;
    decidedNATType = NATType::OPEN;
    CloseDetection(true);
}

}  // namespace xodk::online::logon
