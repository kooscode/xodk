// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// An online service for the sign-in to run against on the build machine (tests/online_logon_host): a console whose
// stored records are in memory, a clock and a random source the test owns, a resolver that answers from a table, a
// network that carries datagrams between the sign-in and the service and can lose or repeat them, the three Kerberos
// servers (machine accounts, authentication, ticket granting) and a security gateway. The servers check what a real
// one would (the timestamp under the right key, the chain's previous ticket, the authenticator's checksum, the gateway
// exchange's HMAC) and note what they saw for the test to look at; each has switches for the ways it can fail.

#pragma once

#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "online/logon/logon.h"

namespace simulated {

using namespace xodk::online;
using Bytes = std::vector<std::byte>;

// --- The console

// A console whose configuration sectors, identity and title are in memory.
class MemoryConsole final : public keys::ConsoleAccess {
public:
    [[nodiscard]] keys::ConsoleIdentity ReadIdentity() override;
    [[nodiscard]] keys::TitleIdentity ReadTitleIdentity() override;
    [[nodiscard]] bool ReadSector(uint32_t sectorIndex, std::span<std::byte, keys::SECTOR_BYTES> sector) override;
    [[nodiscard]] bool WriteSector(uint32_t sectorIndex, std::span<const std::byte, keys::SECTOR_BYTES> sector) override;

    keys::ConsoleIdentity identity;
    keys::TitleIdentity title;
    std::array<std::array<std::byte, keys::SECTOR_BYTES>, keys::CONFIGURATION_SECTOR_COUNT> sectors{};
    bool readFails = false;
    bool writeFails = false;
    int sectorWrites = 0;
};

// The clock and random numbers of a test: a time that moves only when the test moves it, and a fixed sequence.
class ManualEnvironment final : public logon::Environment {
public:
    [[nodiscard]] uint64_t GetSystemTime() override;
    void SetSystemTime(uint64_t fileTime) override;
    void FillRandom(std::span<std::byte> bytes) override;
    [[nodiscard]] uint64_t GetMicroseconds() override;

    uint64_t systemTime = 0;
    uint64_t microseconds = 5'000'000;
    uint64_t microsecondStep = 0;  // how far each reading of the microsecond clock moves it on
    int timesSet = 0;
    uint32_t randomState = 0x2545F491;
};

// Name look-ups from a table.
class TableResolver final : public logon::Resolver {
public:
    [[nodiscard]] logon::LookupState Resolve(const char *hostName, logon::HostAddresses *addresses) override;

    std::map<std::string, logon::HostAddresses> names;
    logon::LookupState failure = logon::LookupState::FAILED;  // what a name outside the table gets
    int pendingCalls = 0;                                     // how many calls answer PENDING before the answer
    bool pendingForever = false;
    int calls = 0;
    std::vector<std::string> asked;

private:
    std::map<std::string, int> waited;
};

struct Datagram {
    uint16_t localPort = 0;  // the console's port
    logon::Endpoint remote;  // the service's address and port
    Bytes bytes;
};

// The network between the console and the service.
class MemoryNetwork final : public logon::Transport {
public:
    [[nodiscard]] bool IsNetworkReady() override;
    [[nodiscard]] logon::IPv4Address GetLocalAddress() override;
    [[nodiscard]] std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> GetEthernetAddress() override;
    [[nodiscard]] bool Send(uint16_t localPort, const logon::Endpoint &remote, std::span<const std::byte> datagram) override;
    [[nodiscard]] bool Receive(uint16_t localPort, std::span<std::byte> buffer, size_t *size, logon::Endpoint *from) override;

    // Puts a datagram from the service on its way to the console.
    void Deliver(uint16_t localPort, const logon::Endpoint &from, std::span<const std::byte> bytes);

    bool ready = true;
    bool sendFails = false;
    logon::IPv4Address localAddress = {std::byte{192}, std::byte{168}, std::byte{1}, std::byte{50}};
    std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> ethernetAddress = {std::byte{0x00}, std::byte{0x50}, std::byte{0xF2},
                                                                           std::byte{0x12}, std::byte{0x34}, std::byte{0x56}};
    std::vector<Datagram> sent;      // what the console sent and the service has not taken yet
    std::vector<Datagram> history;   // everything the console ever sent
    int loseEverySent = 0;           // n: of the console's datagrams the first and every n-th after it are lost
    int loseEveryDelivered = 0;      // the same for the datagrams to the console
    bool duplicateSent = false;      // every datagram from the console arrives twice
    bool duplicateDelivered = false;  // every datagram to the console arrives twice

private:
    std::deque<Datagram> waiting;
    int sentCount = 0;
    int deliveredCount = 0;
};

// --- The Kerberos servers

struct Principal {
    kerberos::Key key{};
    std::string gamertag;  // as the account record holds it
};

// What a server saw in one request.
struct SeenRequest {
    logon::Endpoint server;
    kerberos::MessageType type = kerberos::MessageType::UNKNOWN;
    std::string clientName;
    std::string realm;
    std::string serviceName;  // "krbtgt/REALM" or "sg/S1"
    std::string entryTypes;   // "204 206 2 131"
    uint32_t nonce = 0;
    uint64_t receivedAt = 0;  // the server's clock when the request came
    uint64_t time = 0;        // of the timestamp or the authenticator, when the server got as far as reading it
    Bytes echo;
    bool chained = false;
    bool proofValid = false;
    bool versionValid = false;
    kerberos::ServiceRequest services;
};

struct ServiceRule {
    uint32_t result = kerberos::SERVICE_GRANTED;
    uint16_t port = 0;
    bool omitted = false;        // the reply has no entry for the service
    bool askAgainFirst = false;  // the first reply says "ask again"; a later one grants it
};

class KerberosServers {
public:
    KerberosServers(MemoryNetwork *network, uint64_t *clock);

    // Takes one datagram the console sent to UDP port 88 and answers it.
    void Handle(const Datagram &datagram);

    logon::IPv4Address machineAccountAddress = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{1}};
    logon::IPv4Address authenticationAddress = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{2}};
    logon::IPv4Address ticketGrantingAddress = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{3}};
    logon::IPv4Address gatewayAddress = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{9}};
    logon::IPv4Address secondGatewayAddress = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{10}};

    std::map<std::string, Principal> principals;  // by client name as a request carries it
    std::map<Bytes, kerberos::Key> ticketKeys;    // the session key of each ticket issued
    keys::AccountRecord newAccount;               // what a machine that asks for an account gets
    uint32_t titleId = 0;
    uint32_t titleVersion = 0;
    uint64_t ticketLifetime = uint64_t{24} * 3600 * 10'000'000;
    uint64_t allowedSkew = uint64_t{5} * 60 * 10'000'000;
    size_t ticketContentBytes = 600;

    // Switches.
    int silentRequests = 0;       // the next requests that get no answer
    bool silent = false;          // no request gets an answer
    int errorCode = 0;            // answer the next errorCount requests with this error
    int errorCount = 0;
    bool errorTrusted = true;     // the error's text is the request's nonce
    Bytes errorData;
    kerberos::MessageType errorFor = kerberos::MessageType::UNKNOWN;  // only requests of this type; UNKNOWN: any
    std::string errorForClient;   // only requests of this client; empty: any
    uint32_t overallResult = 0;
    std::map<uint32_t, ServiceRule> serviceRules;
    std::array<uint32_t, kerberos::MAX_USERS> userResults{};
    std::array<uint32_t, kerberos::MAX_USERS> userFlags{};
    uint32_t bandwidth = 0;
    bool wrongReplyNonce = false;  // replies carry a nonce no request had

    std::vector<SeenRequest> seen;
    int ticketGrantingRequests = 0;

private:
    void HandleAuthentication(const Datagram &datagram, const kerberos::KDCRequest &request, SeenRequest *record);
    void HandleTicketGranting(const Datagram &datagram, const kerberos::KDCRequest &request, SeenRequest *record);
    void SendError(const Datagram &datagram, const kerberos::KDCRequest &request, int code, bool trusted, const Bytes &data);
    void SendReply(const Datagram &datagram, kerberos::MessageType type, const kerberos::KDCRequest &request, const kerberos::Key &replyKey,
                   const kerberos::Key &sessionKey, const Bytes &ticket, const kerberos::PreauthenticationList &entries);
    [[nodiscard]] Bytes IssueTicket(const kerberos::Key &sessionKey);
    [[nodiscard]] kerberos::Key MakeKey();
    [[nodiscard]] kerberos::Confounder MakeConfounder();

    MemoryNetwork *network;
    uint64_t *clock;
    uint32_t counter = 0;
};

// --- The gateway

// What the gateway saw in one protected packet.
struct SeenPacket {
    uint32_t sequenceNumber = 0;
    gateway::Transport transport = gateway::Transport::INTERNAL;
    uint16_t messageType = 0;  // of an INTERNAL packet
    uint32_t deleteReason = 0;
    Bytes data;
    uint32_t sentSequenceNumber = 0;  // of the gateway's answer to a pulse, or 0
};

class Gateway {
public:
    Gateway(MemoryNetwork *network, KerberosServers *servers);

    // Takes one datagram the console sent to UDP port 3074 and answers it.
    void Handle(const Datagram &datagram);

    // Sends a packet on the association.
    void Send(const gateway::PacketContent &content);
    void SendDelete(uint32_t reason);

    // Switches.
    bool silent = false;             // nothing is answered
    int silentExchanges = 0;         // the next initiator messages that get no answer
    bool corruptSubkey = false;      // the AP-REP's subkey is not the response's HMAC
    bool corruptDescription = false;  // the description is encrypted under other keys
    Bytes challenge;                 // an integrity challenge entry's body, of any size
    uint16_t cipherChoice = gateway::CIPHER_CHOICE_TRIPLE_DES;
    uint16_t lossTimeoutSeconds = 15;
    uint16_t pulsePeriodSeconds = 5;
    logon::IPv4Address consolePublicAddress = {std::byte{203}, std::byte{0}, std::byte{113}, std::byte{9}};
    uint16_t consolePublicPort = 40123;
    bool answerPulses = true;
    Gateway *portFilterAnswerer = nullptr;  // the gateway whose tunnel carries the answer to a port-filter test; null: none
    bool confirmPulses = true;       // a pulse reply names the pulse's sequence number as processed; else 0
    bool namePreviousPulse = false;  // or the sequence number of the pulse before it (0 for the first)
    uint32_t processedAhead = 0;     // added to the number a pulse reply names
    Bytes pulseNotifications;        // what a pulse reply holds after the processed sequence number: users and notifications

    uint8_t identificationBase = 0xC0;  // the first byte of the console's online identification; the others count up from it
    // Takes the body of a message the console asks to have forwarded to another console; without one such a message
    // is noted and dropped.
    std::function<void(std::span<const std::byte>)> forward;

    // The services behind the gateway: takes a packet that is not the gateway's own and returns true, or returns false
    // for the packet to be sent back with its ports swapped. Without one every such packet is sent back.
    std::function<bool(const gateway::PacketContent &)> service;

    std::vector<gateway::InitiatorMessage> exchanges;  // spans point into exchangeDatagrams
    std::vector<Bytes> exchangeDatagrams;
    std::vector<kerberos::Authenticator> authenticators;
    std::vector<SeenPacket> packets;
    int portFilterTests = 0;
    int refusedPackets = 0;  // protected packets that did not open (replayed, or a wrong tag)
    bool hasAssociation = false;

private:
    void HandleExchange(const Datagram &datagram);
    void HandlePacket(const Datagram &datagram);

    MemoryNetwork *network;
    KerberosServers *servers;
    logon::Endpoint console;  // as an address for replies: the port the console sent from
    gateway::SessionKeys keys;
    xodk::crypto::cipher::BlockCipher cipher = xodk::crypto::cipher::BlockCipher::TRIPLE_DES;
    gateway::SecurityIndex consoleIndex{};
    gateway::SecurityIndex ownIndex = {std::byte{0}, std::byte{0xAB}, std::byte{0xCD}, std::byte{0xEF}};
    gateway::ReplayWindow window;
    uint32_t nextSequenceNumber = 1;
    uint32_t counter = 0;
    uint32_t previousPulse = 0;  // the sequence number of the pulse before the one being answered

    // The response to the exchange that made the association, sent again when its initiator message is repeated while
    // the switches stay as they were.
    gateway::Nonce answeredNonce{};
    Bytes answer;
    uint32_t answerSwitches = 0;
};

// --- Everything together

// A console, the network and the service, with the time a test moves.
struct World {
    World();

    // The interfaces a Logon runs on.
    [[nodiscard]] logon::Interfaces GetInterfaces();

    // Hands the service what the console sent since the last call.
    void RunService();

    // Moves the frame time and the console's and the service's clocks.
    void Advance(logon::Milliseconds duration);

    MemoryConsole console;
    ManualEnvironment environment;
    TableResolver resolver;
    MemoryNetwork network;
    ticket_cache::MemoryCacheStorage tickets;
    uint64_t serviceClock = 0;
    KerberosServers servers;
    Gateway gateway;
    Gateway secondGateway;  // at the Kerberos servers' second gateway address
    logon::Milliseconds now{1000};
};

}  // namespace simulated
