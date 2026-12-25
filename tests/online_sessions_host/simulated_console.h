// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A second console for the session stack to talk to on the build machine (tests/online_sessions_host), written from the
// message formats byte by byte with the crypto area's primitives and none of the SDK's builders for sessions, so that
// a field the SDK puts in the wrong place does not pass because both ends agree on the mistake. It keeps one session
// and one association: it answers a key exchange or starts one, exchanges packets (through the gateway layer's packet
// functions, which other suites check against a gateway), answers a request to open its NAT, answers quality probes
// like a listener and sends probes of its own. What it sends waits in an outbox for the test's network to carry; what
// it saw is noted for the test to look at; switches make it misbehave.

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>
#include "online/gateway/gateway.h"
#include "online/logon/logon.h"

namespace simulated {

using namespace xodk::online;
using Bytes = std::vector<std::byte>;

struct Outgoing {
    logon::Endpoint to;
    Bytes bytes;
};

// What a reply to a quality probe said, as the simulated console read it.
struct SeenQualityReply {
    uint16_t targetIndex = 0;
    uint8_t probeNumber = 0;
    uint8_t flags = 0;
    uint32_t heldMicroseconds = 0;
    uint32_t gapMicroseconds = 0;
    Bytes data;  // decrypted, without its padding
    bool tagValid = false;
    size_t datagramBytes = 0;
};

class SimulatedConsole {
public:
    // The console's address (36 bytes): its own IPv4 address, its public address and port, its Ethernet address and its
    // online identification.
    SimulatedConsole(const logon::IPv4Address &localAddress, const logon::Endpoint &publicEndpoint, const std::array<std::byte, 6> &ethernetAddress,
                     uint8_t identificationBase);

    // The session it is in.
    void SetSession(std::span<const std::byte, 8> sessionId, std::span<const std::byte, 16> sessionKey);

    // Takes a datagram that arrived on its port.
    void HandleDatagram(std::span<const std::byte> datagram, const logon::Endpoint &from);

    // Takes the body of a message its gateway forwards: its own identification and a request to open its NAT.
    void HandleForwardedMessage(std::span<const std::byte> body);

    // Starts a key exchange with the console at this address, reached at to.
    void StartExchange(std::span<const std::byte, 36> peerAddress, const logon::Endpoint &to);
    void RepeatExchange();

    // As the responder: answers the exchange again with a new nonce of its own, and derives its keys anew.
    void AnswerWithNewNonce();

    // Sends a UDP packet, a pulse or a delete message on the association.
    void SendData(uint16_t sourcePort, uint16_t destinationPort, std::span<const std::byte> data);
    void SendPulse();
    void SendDelete(uint32_t reason);

    // Sends a pair of quality probes, or a data request, for its session to the console at this address.
    void SendProbe(std::span<const std::byte, 36> targetAddress, const logon::Endpoint &to, uint8_t probeNumber, bool dataRequest);
    void SendProbePacket(std::span<const std::byte, 36> targetAddress, const logon::Endpoint &to, uint8_t probeNumber, uint8_t flags);

    std::array<std::byte, 36> address{};
    logon::Endpoint publicEndpoint;
    std::vector<Outgoing> outbox;

    // Switches.
    bool silent = false;            // nothing is answered
    bool corruptTag = false;        // key-exchange messages carry a wrong HMAC
    bool wrongPeerAddress = false;  // the answer names another address as the initiator's
    bool answerProbes = true;       // quality probes for the session are answered, with qualityData
    bool listenerDisabled = false;
    Bytes qualityData;
    uint64_t messageTime = 0x0100000000000000;
    std::array<std::byte, 8> lookupId = {std::byte{0xA1}, std::byte{0xA2}, std::byte{0xA3}, std::byte{0xA4},
                                         std::byte{0xA5}, std::byte{0xA6}, std::byte{0xA7}, std::byte{0xA8}};

    // What it saw.
    bool established = false;       // it holds an association's keys
    bool isInitiator = false;
    int initiatorMessages = 0;      // valid ones
    int responderMessages = 0;
    int refusedMessages = 0;        // key-exchange messages that failed a check
    int natRequests = 0;
    int pulses = 0;
    int refusedPackets = 0;
    uint32_t lastSequenceNumber = 0;  // of the last packet that opened
    std::vector<uint32_t> deleteReasons;
    std::vector<Bytes> received;    // the data of each UDP packet
    std::vector<uint64_t> messageTimes;  // of the valid key-exchange messages, in their order
    std::vector<Bytes> vectors;     // their initialization vectors
    std::vector<SeenQualityReply> qualityReplies;
    int probes = 0;                 // valid probes received
    logon::Endpoint peerEndpoint;   // where the peer's last valid key-exchange message or first packet came from

private:
    void SendExchange(uint16_t type, const logon::Endpoint &to);
    void HandleExchange(std::span<const std::byte> datagram, const logon::Endpoint &from);
    void HandlePacket(std::span<const std::byte> datagram, const logon::Endpoint &from);
    void HandleProbe(std::span<const std::byte> entry, const logon::Endpoint &from);
    void HandleQualityReply(std::span<const std::byte> entry);
    void DeriveKeys();
    void Seal(const gateway::PacketContent &content);
    [[nodiscard]] Bytes ComputeTag(std::span<const std::byte> first, std::span<const std::byte> second) const;

    std::array<std::byte, 8> sessionId{};
    std::array<std::byte, 16> authenticationKey{};
    std::array<std::byte, 24> cipherKey{};
    std::array<std::byte, 36> peerAddress{};
    gateway::SecurityIndex ownIndex = {std::byte{0}, std::byte{0x51}, std::byte{0x52}, std::byte{0x07}};
    gateway::SecurityIndex peerIndex{};
    gateway::Nonce initiatorNonce{};
    gateway::Nonce responderNonce{};
    gateway::SessionKeys keys;
    gateway::ReplayWindow window;
    uint32_t nextSequenceNumber = 1;
    uint8_t counter = 0;
};

}  // namespace simulated
