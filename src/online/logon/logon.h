// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Signing a console and its users in to an online service: the machine's account (asked for when the console has
// none), a chain of Kerberos tickets for each user and then the machine (RFC 4120, online/kerberos/kerberos.h), a
// service ticket that comes with the security gateway's address and each service's port, and the key exchange with the
// gateway (online/gateway/gateway.h); then pulses that keep the association and the NAT mapping alive until the title
// signs out or the gateway falls silent. Tickets that are still fresh in the hard disk's cache
// (online/ticket_cache/ticket_cache.h) are used instead of asking for new ones: such a sign-in looks no name up and
// sends nothing to the Kerberos servers. The first step of every sign-in notes its time for each user beside those
// tickets, whatever becomes of the sign-in.
//
// A Logon has no thread and never waits: the title calls Update once a frame with the time, and each call sends what is
// due and takes what has arrived. Everything outside it comes through interfaces the title hands over (datagrams, name
// look-ups, the clock and random bytes, the console's stored records, the ticket cache files), so the whole sign-in
// runs on the PC against a simulated service (tests/online_logon_host). The console's implementations of the first
// three are in console_services.cpp.
//
// A caller may also hand the gateway port's datagrams over one by one as they arrive (HandleGatewayDatagram) and keep
// the association alive from a timer of its own (KeepAssociation), as the console does on the network's thread
// (online/sessions/console_stack.h): a packet is then answered when it arrives, not a frame later, and the
// association outlives frames that take long. Every call of a Logon is then made under the one lock that guards it,
// but the sign-in's slow work, which such a caller runs with the lock released (DeferSlowWork).
//
//     logon::ConsoleTransport transport;
//     logon::ConsoleResolver resolver;
//     logon::ConsoleEnvironment environment;
//     ticket_cache::ConsoleCacheStorage tickets(environmentTag);
//     logon::Logon logon({&transport, &resolver, &environment, &keys::GetConsoleAccess(), &tickets});
//     logon::Request request = {.users = {user}, .serviceIds = wanted};
//     logon::Result result = logon.Start(request, now);
//     while (result == logon::Result::RUNNING)
//         result = logon.Update(now);      // once a frame
//     // ESTABLISHED: keep calling Update every frame; anything else is why the sign-in ended.

#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include "online/gateway/gateway.h"
#include "online/kerberos/kerberos.h"
#include "online/keys/keys.h"
#include "online/ticket_cache/ticket_cache.h"

namespace xodk::online::logon {

// --- Results

enum class Result : uint8_t {
    RUNNING,                    // the sign-in is under way: keep calling Update
    ESTABLISHED,                // signed in: keep calling Update, which keeps the association alive
    SIGNED_OUT,                 // the title signed out, or no sign-in was started
    INVALID_REQUEST,            // no usable request: more than sixteen services, or the same user on two ports
    NO_NETWORK,                 // the network is not up
    NO_GUEST_ACCESS,            // a guest without the user it is a guest of
    STORAGE_FAILED,             // the console's stored records could not be read or written
    NAME_LOOKUP_TIMED_OUT,      // a server's name got no answer
    NAME_LOOKUP_FAILED,         // a server's name has no address
    MACHINE_REFUSED,            // the service refuses this console, or the console has no credentials to ask with
    MACHINE_ACCOUNT_FAILED,     // the machine account request failed in another way
    MACHINE_ACCOUNT_TIMED_OUT,  // the machine account server did not answer
    INVALID_USER,               // the service does not know a user or refuses the user's key
    AUTHENTICATION_FAILED,      // the authentication server refused a request, or one could not be sent
    AUTHENTICATION_TIMED_OUT,   // the authentication server did not answer
    SERVICE_TICKET_FAILED,      // the ticket-granting server refused the request
    SERVICE_TICKET_TIMED_OUT,   // the ticket-granting server did not answer
    SERVICE_REFUSED,            // the service answered the whole request with a failure: GetServiceCode has it
    REQUEST_TOO_LARGE,          // a request does not fit a datagram: the tickets are too long
    GATEWAY_UNREACHABLE,        // the key exchange with the gateway got no valid response, twice
    INTEGRITY_CHALLENGE,        // the gateway demands a console-integrity answer, which XODK never gives
    OUT_OF_MEMORY,              // a key computation had no memory to run in
    TIMED_OUT,                  // the sign-in as a whole took longer than 90 seconds
    CONNECTION_LOST,            // the gateway fell silent or dropped the association
    DUPLICATE_LOGON,            // the gateway dropped the association because a user signed in elsewhere
    SERVERS_TOO_BUSY,           // the presence service is busy: try again later
    PRESENCE_FAILED,            // the presence service did not take the users: GetDetailCode has its code
};

[[nodiscard]] const char *DescribeResult(Result result);

// The codes the service's own client library gives a title, for a title or a port that reports them.
inline constexpr uint32_t CODE_SUCCESS = 0;
inline constexpr uint32_t CODE_RUNNING = 0;
inline constexpr uint32_t CODE_CONNECTION_ESTABLISHED = 0x001510F0;
inline constexpr uint32_t CODE_NO_GUEST_ACCESS = 0x80150004;
inline constexpr uint32_t CODE_OUT_OF_MEMORY = 0x80150008;
inline constexpr uint32_t CODE_NO_NETWORK_CONNECTION = 0x80151000;
inline constexpr uint32_t CODE_CANNOT_ACCESS_SERVICE = 0x80151001;
inline constexpr uint32_t CODE_SERVERS_TOO_BUSY = 0x80151003;
inline constexpr uint32_t CODE_CONNECTION_LOST = 0x80151004;
inline constexpr uint32_t CODE_KICKED_BY_DUPLICATE_LOGON = 0x80151005;
inline constexpr uint32_t CODE_INVALID_USER = 0x80151006;
inline constexpr uint32_t CODE_SERVICE_NOT_REQUESTED = 0x80151100;
inline constexpr uint32_t CODE_SERVICE_TEMPORARILY_UNAVAILABLE = 0x80151102;
inline constexpr uint32_t CODE_PRESENCE_SERVER_BUSY = 0x80152001;
inline constexpr uint32_t CODE_PRESENCE_FLUSH_TICKETS = 0x80152005;
inline constexpr uint32_t CODE_INVALID_ARGUMENT = 0x80070057;
inline constexpr uint32_t CODE_FAILED = 0x80004005;

// --- What a sign-in runs on

using Milliseconds = std::chrono::milliseconds;

// An IPv4 address in network order.
using IPv4Address = std::array<std::byte, 4>;

struct Endpoint {
    IPv4Address address{};
    uint16_t port = 0;

    [[nodiscard]] bool operator==(const Endpoint &other) const = default;
};

// Datagrams. The sign-in sends from two local UDP ports: kerberos::CLIENT_PORT to the Kerberos servers and
// gateway::GATEWAY_PORT to the gateway.
class Transport {
public:
    virtual ~Transport() = default;

    // True when the network is up: a cable, an address, and a way to look names up.
    [[nodiscard]] virtual bool IsNetworkReady() = 0;

    // The console's own address, and its Ethernet address.
    [[nodiscard]] virtual IPv4Address GetLocalAddress() = 0;
    [[nodiscard]] virtual std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> GetEthernetAddress() = 0;

    // Sends one datagram from localPort; false when it could not be handed to the network.
    [[nodiscard]] virtual bool Send(uint16_t localPort, const Endpoint &remote, std::span<const std::byte> datagram) = 0;

    // Takes one datagram that arrived on localPort, without waiting: false when none has. A datagram longer than
    // buffer is dropped or cut, and a cut one is refused by what reads it.
    [[nodiscard]] virtual bool Receive(uint16_t localPort, std::span<std::byte> buffer, size_t *size, Endpoint *from) = 0;
};

enum class LookupState : uint8_t {
    PENDING,    // no answer yet: ask again next frame
    RESOLVED,
    TIMED_OUT,  // no server answered
    FAILED,     // the name has no address, or the look-up could not start
};

inline constexpr size_t MAX_HOST_ADDRESSES = 8;

struct HostAddresses {
    std::array<IPv4Address, MAX_HOST_ADDRESSES> addresses{};
    size_t count = 0;
};

// Name look-ups that do not wait.
class Resolver {
public:
    virtual ~Resolver() = default;

    // The state of the look-up of hostName, which the first call with a name starts. After a state other than PENDING
    // the next call with the name starts a new look-up.
    [[nodiscard]] virtual LookupState Resolve(const char *hostName, HostAddresses *addresses) = 0;
};

// The clock and the random source.
class Environment {
public:
    virtual ~Environment() = default;

    // The date and time, UTC, as a FILETIME (100 ns units since 1601): what tickets and requests are stamped with.
    [[nodiscard]] virtual uint64_t GetSystemTime() = 0;

    // Sets the date and time, when a Kerberos server says the console's clock is too far off.
    virtual void SetSystemTime(uint64_t fileTime) = 0;

    // Fills bytes with random values fit for keys.
    virtual void FillRandom(std::span<std::byte> bytes) = 0;

    // Microseconds since some fixed moment, from a clock that never goes back: what the time a packet was held, and
    // the gap between two packets, are measured with.
    [[nodiscard]] virtual uint64_t GetMicroseconds() = 0;
};

// What takes the packets that arrive on the established association, after Logon has acted on the ones that are its
// own (a delete message ends the sign-in and is not passed on).
class PacketHandler {
public:
    virtual ~PacketHandler() = default;

    // packet's data and voice point into buffers that are valid during the call only.
    virtual void HandlePacket(const gateway::OpenedPacket &packet) = 0;
};

// What takes what arrives for the consoles' own sessions: the datagrams on the gateway's port that belong to none of
// the sign-in's associations with gateways (key-exchange messages between consoles, quality probes and their replies,
// packets of an association with another console), and the messages a gateway forwards from another console.
class DatagramHandler {
public:
    virtual ~DatagramHandler() = default;

    // datagram is valid during the call only; header is what InspectDatagram says about it.
    virtual void HandleDatagram(std::span<const std::byte> datagram, const gateway::DatagramHeader &header, const Endpoint &from, Milliseconds now) = 0;

    // The body of a MESSAGE_FORWARD that came through the sign-in's association: the receiver's online identification
    // and one key-exchange entry.
    virtual void HandleForwardedMessage(std::span<const std::byte> body, Milliseconds now) = 0;
};

// What fills the pulses of the sign-in's gateway: the client of the presence service, whose users' state and whose
// acknowledgement of the gateway's notifications travel in them. Without one a pulse acknowledges nothing and carries
// no state.
class PulseSource {
public:
    virtual ~PulseSource() = default;

    // True while state the gateway has not confirmed, or a notification it has not seen acknowledged, waits for a
    // pulse: the pulse then goes out a pulse period after the last one, whatever else was sent since.
    [[nodiscard]] virtual bool HasPendingPulse() = 0;

    // The pulse message that travels in the packet with this sequence number, into output.
    [[nodiscard]] virtual gateway::Result BuildPulse(uint32_t sequenceNumber, std::span<std::byte> output, size_t *size) = 0;
};

struct Interfaces {
    Transport *transport = nullptr;
    Resolver *resolver = nullptr;
    Environment *environment = nullptr;
    keys::ConsoleAccess *console = nullptr;
    ticket_cache::CacheStorage *ticketCache = nullptr;
};

// --- A sign-in's request and what it yields

inline constexpr size_t PORT_COUNT = 4;

// The services with numbers of their own in a sign-in.
inline constexpr uint32_t SERVICE_PRESENCE = 1;
inline constexpr uint32_t SERVICE_STRING = 2;
inline constexpr uint32_t SERVICE_MATCHMAKING = 6;
inline constexpr uint32_t SERVICE_STATISTICS = 7;
inline constexpr uint32_t SERVICE_SIGNATURE = 12;
inline constexpr uint32_t SERVICE_STORAGE_BASE = 14;
inline constexpr uint32_t SERVICE_STORAGE = 15;
inline constexpr uint32_t SERVICE_MESSAGING = 18;
inline constexpr uint32_t SERVICE_TEAMS = 19;
inline constexpr uint32_t SERVICE_NAT_DETECTION = 20;

// userFlags of a user in a request: bits 0..1 are the guest number, 0 for the account's own user.
inline constexpr uint32_t USER_FLAG_GUEST_MASK = 0x00000003;
// What a guest's flags are given: no voice and no purchases.
inline constexpr uint32_t USER_FLAGS_OF_GUEST = 0x00030000;

struct Request {
    // The users by controller port, as stored accounts with their keys in the clear; a userId of 0 is an empty port. A
    // guest is a copy of its sponsor's account with a guest number in userFlags, and the sponsor is in the list too.
    std::array<keys::AccountRecord, PORT_COUNT> users{};

    // The services the title wants. The ones a sign-in implies are added: presence and messaging with any user, and
    // what messaging, teams, storage and matchmaking need.
    std::span<const uint32_t> serviceIds;

    // False: fetch new tickets whatever the cache holds, and do not fall back on an older cached ticket.
    bool useTicketCache = true;
};

enum class ServiceState : uint8_t {
    NOT_REQUESTED,
    GRANTED,       // usable at its port behind the gateway
    REFUSED,       // the service's code says why
    NOT_ANSWERED,  // the reply has no answer for it, or still said "ask again" after it was asked again
};

struct ServiceInfo {
    uint32_t serviceId = 0;
    ServiceState state = ServiceState::NOT_REQUESTED;
    uint32_t code = CODE_SERVICE_NOT_REQUESTED;  // the service's own result
    uint16_t port = 0;                           // behind the gateway
    IPv4Address gatewayAddress{};                // the gateway it is behind
    bool reachable = false;                      // granted, and behind the gateway this sign-in holds an association with
};

struct UserInfo {
    uint64_t userId = 0;     // 0: an empty port
    uint32_t userFlags = 0;  // the request's, with what the service added
    uint32_t code = 0;       // the service's result for the user
};

enum class NATType : uint8_t {
    UNKNOWN,  // not signed in
    OPEN,     // also while the type is not decided yet
    MODERATE,
    STRICT,
};

[[nodiscard]] const char *DescribeNATType(NATType type);

// The last byte of a console's security parameter index is the slot of its association. The sign-in's own
// associations take the first slots (its gateway's, and the one of a NAT type decision); associations with other
// consoles take the slots from this one on.
inline constexpr uint8_t FIRST_FREE_INDEX_SLOT = 2;

// --- Timing

// Each request to a Kerberos server is sent again with a new nonce after this long, this many times in all.
inline constexpr Milliseconds MACHINE_ACCOUNT_TIMEOUT{4000};
inline constexpr Milliseconds TICKET_TIMEOUT{2000};
inline constexpr uint32_t REQUEST_ATTEMPTS = 6;
// A request the server answers with "clock skew" or "pre-authentication required" is sent again at once, this often.
inline constexpr uint32_t IMMEDIATE_RESENDS = 2;
// A new machine account takes this long to reach the other servers.
inline constexpr Milliseconds MACHINE_ACCOUNT_SETTLE_TIME{2000};
// From Start to ESTABLISHED. What a layer above waits for after it before it calls the title signed in (the presence
// service's answer, the NAT type's decision) falls under the same limit (GetOverallDeadline).
inline constexpr Milliseconds OVERALL_TIMEOUT{90000};

// --- Where a sign-in is

enum class Phase : uint8_t {
    IDLE,
    STARTING,                  // Start has run; the first Update takes the first step
    MACHINE_ACCOUNT,           // asking for a machine account
    MACHINE_ACCOUNT_SETTLING,  // waiting for the new account to reach the other servers
    COMBINED_TICKET,           // the chain of AS exchanges
    SERVICE_TICKET,            // a TGS exchange
    GATEWAY_EXCHANGE,
    ESTABLISHED,
    FINISHED,
};

[[nodiscard]] const char *DescribePhase(Phase phase);

// --- The sign-in

class Logon {
public:
    // The interfaces outlive the Logon.
    explicit Logon(const Interfaces &interfaces);

    // Starts a sign-in: takes the request and arms the 90-second limit. RUNNING, or why it cannot start. A sign-in
    // that is under way or established is signed out first. Nothing is read from the hard disk or sent before the
    // first Update.
    [[nodiscard]] Result Start(const Request &request, Milliseconds now);

    // One step: sends what is due at now and takes the datagrams that have arrived. Returns GetResult.
    [[nodiscard]] Result Update(Milliseconds now);

    // Takes one datagram that arrived on the gateway's port, as Update does with each one its transport holds: a
    // gateway's response while the key exchange runs, and with the association its packets, the packets of a NAT type
    // decision and what belongs to the consoles' own sessions. Anything else, and anything in another phase, is
    // dropped.
    void HandleGatewayDatagram(std::span<const std::byte> datagram, const Endpoint &from, Milliseconds now);

    // True for a gateway's response to a key exchange. Checking one takes a Diffie-Hellman computation and reads a
    // Kerberos reply: a caller that takes the port's datagrams on the network's thread leaves these to Update.
    [[nodiscard]] static bool IsGatewayResponse(std::span<const std::byte> datagram);

    // What Update does for an association's life: the association is lost when the gateway was silent for its loss
    // time-out, and a pulse goes out when one is due or was asked for. Nothing without an association.
    void KeepAssociation(Milliseconds now);

    // Ends the sign-in: an established association is told so with a delete message.
    void SignOut();

    // A sign-in's slow work: reading and writing the hard disk (the machine's account, the ticket cache, the users'
    // sign-in times) and the arithmetic of a key exchange with a gateway, each milliseconds long. No step does such
    // work where it comes up: the step notes it and the sign-in waits for its outcome. As a Logon is made, the call
    // that noted the work also does it before it returns. A caller that shares the Logon with another thread under a
    // lock has the work wait instead (DeferSlowWork) and does it after each Update with the lock released:
    //
    //     bool hasWork = logon.BeginSlowWork();           // under the lock
    //     while (hasWork) {
    //         logon.RunSlowWork();                         // without the lock
    //         // under the lock again:
    //         logon.FinishSlowWork(now);
    //         hasWork = logon.BeginSlowWork();
    //     }
    //
    // The three are called on the thread that calls Start, Update and SignOut, which makes no other call of the Logon
    // between BeginSlowWork and FinishSlowWork. Under the lock, another thread may meanwhile hand datagrams over, keep
    // the association, send packets and read what the sign-in yields. The console's stored records and the ticket
    // cache's storage are called without the lock.
    void DeferSlowWork(bool defer);

    // True when slow work waits: it is taken, and the caller runs and finishes it.
    [[nodiscard]] bool BeginSlowWork();

    // Does the work BeginSlowWork took. It reads and writes only what the sign-in's own steps touch, never what a
    // datagram, a packet or the association's upkeep does.
    void RunSlowWork();

    // Takes the outcome of the work that ran: the step that waited for it goes on, as far as the next wait. Nothing
    // goes on when the sign-in ended meanwhile.
    void FinishSlowWork(Milliseconds now);

    [[nodiscard]] Result GetResult() const;

    // The step the sign-in is at, for a log or a progress display.
    [[nodiscard]] Phase GetPhase() const;

    // The code the service's own library would report for the result: SERVICE_REFUSED's is the service's own.
    [[nodiscard]] uint32_t GetServiceCode() const;

    // More about a failure, for a log: the service library's internal code (0x801519xx), or 0.
    [[nodiscard]] uint32_t GetDetailCode() const;

    // The Kerberos error code that ended the sign-in, or 0.
    [[nodiscard]] int32_t GetServerErrorCode() const;

    // After ESTABLISHED: the user of each controller port, and each requested service (with the implied ones) in
    // ascending order of id.
    [[nodiscard]] const std::array<UserInfo, PORT_COUNT> &GetUsers() const;
    [[nodiscard]] std::span<const ServiceInfo> GetServices() const;

    // The service with this id; a default ServiceInfo (NOT_REQUESTED) when it was not asked for.
    [[nodiscard]] ServiceInfo GetService(uint32_t serviceId) const;

    // The bandwidth word of the service ticket's reply: with its low byte cleared a limit in bits per second on what a
    // title sends to other consoles, and in its low byte the seconds of the longest burst
    // (online/sessions/bandwidth_limit.h).
    [[nodiscard]] uint32_t GetBandwidthLimit() const;

    // How many replies have set the bandwidth word, over the life of the Logon: a new count is a new limit, whose
    // whole burst is available, even when the word is the same.
    [[nodiscard]] uint32_t GetBandwidthLimitCount() const;

    // True while the association with the gateway is established.
    [[nodiscard]] bool HasAssociation() const;

    // The established association: what the gateway said about the console (its public address and port, its online
    // identification, the pulse period and loss time-out) and the console's own index, which doubles as the secure
    // address 0.x.y.z of every service behind this gateway.
    [[nodiscard]] const gateway::ConsoleDescription &GetConsoleDescription() const;
    [[nodiscard]] gateway::SecurityIndex GetSecureAddress() const;

    // The console's NAT type: open, also while the sign-in has not decided it; UNKNOWN without an association. The
    // sign-in decides it once established, when the NAT detection service is behind another gateway than its own: by
    // a key exchange with that gateway (another public port than the first gateway saw: strict) and then up to four
    // port-filter tests two seconds apart (an answer through any gateway: open; none: moderate). A decision is kept
    // for the life of the Logon, across sign-ins.
    [[nodiscard]] NATType GetNATType() const;

    // True while the decision is under way.
    [[nodiscard]] bool IsDecidingNATType() const;

    // Sends content to the gateway as the association's next packet. INVALID_PARAMETER without an association.
    [[nodiscard]] gateway::Result SendPacket(const gateway::PacketContent &content);

    // Who gets the packets that arrive on the association; null for nobody.
    void SetPacketHandler(PacketHandler *handler);

    // Who gets the datagrams on the gateway's port that are not the sign-in's own, while the sign-in holds its
    // association; null for nobody.
    void SetDatagramHandler(DatagramHandler *handler);

    // What fills the association's pulses; null for pulses that carry nothing.
    void SetPulseSource(PulseSource *source);

    // Makes the next Update send a pulse, whatever the pulse period: for state other users must see at once.
    void RequestPulse();

    // Ends an established sign-in whose users the presence service did not take, with the service's code (a failure)
    // as the detail code. For tickets the service wants flushed (CODE_PRESENCE_FLUSH_TICKETS) the gateway is told, the
    // cached service tickets are deleted so that the next sign-in fetches new ones, and the result is CONNECTION_LOST.
    // For a busy service (CODE_PRESENCE_SERVER_BUSY) the result is SERVERS_TOO_BUSY, and for any other code
    // PRESENCE_FAILED; the association then stays, with its pulses, until SignOut, and Update keeps it alive without
    // reporting its later loss.
    void EndForPresence(uint32_t presenceCode);

    // When the sign-in's 90 seconds are over, counted from Start.
    [[nodiscard]] Milliseconds GetOverallDeadline() const;

    // How many protected packets this sign-in has sent on its association: the sequence number of the last one.
    [[nodiscard]] uint32_t GetSentPacketCount() const;

    // The account signed in on a controller port (a guest's is its sponsor's); its userId is 0 for an empty port.
    [[nodiscard]] const keys::AccountRecord &GetAccount(size_t port) const;

    // What the title's certificate says about the title, as the sign-in read it.
    [[nodiscard]] const keys::TitleIdentity &GetTitleIdentity() const;

    // The console's own address and Ethernet address, as the transport gives them.
    [[nodiscard]] IPv4Address GetLocalAddress() const;
    [[nodiscard]] std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> GetEthernetAddress() const;

    // How many datagrams this sign-in sent from each local port, for a log or a test.
    [[nodiscard]] uint32_t GetKerberosDatagramCount() const;
    [[nodiscard]] uint32_t GetGatewayDatagramCount() const;

    // How many key-exchange messages from the gateway this sign-in dropped because they did not check out (a response
    // to another exchange, or one whose AP-REP, HMAC or encrypted description is not as it must be), for a log or a
    // test.
    [[nodiscard]] uint32_t GetDroppedResponseCount() const;

private:
    // The state of one request to a Kerberos server over its repeats.
    struct Exchange {
        kerberos::Server server = kerberos::Server::AUTHENTICATION;
        Milliseconds timeout{0};
        uint32_t attempts = 0;          // sends that count against REQUEST_ATTEMPTS
        uint32_t immediateResends = 0;
        uint32_t sends = 0;             // every send: picks the server's address
        bool sendNow = false;
        Milliseconds resendAt{0};
        std::array<uint32_t, REQUEST_ATTEMPTS + IMMEDIATE_RESENDS> nonces{};
        size_t nonceCount = 0;
    };

    // One server's name and what it resolved to.
    struct Host {
        std::array<char, kerberos::HOST_NAME_BYTES> name{};
        bool resolved = false;
        HostAddresses addresses;
    };

    // The slow work, each a bit of a set. RunSlowWork does the ones that wait in this order.
    static constexpr uint32_t WORK_DELETE_SERVICE_TICKETS = 1U << 0;
    static constexpr uint32_t WORK_SAVE_MACHINE_ACCOUNT = 1U << 1;
    static constexpr uint32_t WORK_NOTE_LOGON_TIMES = 1U << 2;
    static constexpr uint32_t WORK_LOAD_MACHINE_ACCOUNT = 1U << 3;
    static constexpr uint32_t WORK_STORE_COMBINED_TICKET = 1U << 4;
    static constexpr uint32_t WORK_STORE_SERVICE_TICKET = 1U << 5;
    static constexpr uint32_t WORK_LOOK_UP_COMBINED_TICKET = 1U << 6;
    static constexpr uint32_t WORK_LOOK_UP_SERVICE_TICKET = 1U << 7;
    static constexpr uint32_t WORK_COMPUTE_PUBLIC_VALUE = 1U << 8;
    static constexpr uint32_t WORK_CHECK_RESPONSE = 1U << 9;
    // The work whose outcome nothing waits for: it is done whatever becomes of the sign-in.
    static constexpr uint32_t WORK_WITHOUT_OUTCOME = WORK_DELETE_SERVICE_TICKETS | WORK_STORE_COMBINED_TICKET | WORK_STORE_SERVICE_TICKET;

    // The step that waits for slow work's outcome.
    enum class Waiting : uint8_t {
        NONE,
        FIRST_STEP,              // the sign-in times noted and the machine account read
        MACHINE_ACCOUNT_SAVED,
        COMBINED_TICKET_LOOKUP,
        SERVICE_TICKET_LOOKUP,
        PUBLIC_VALUE,            // of the key exchange with the sign-in's gateway
        RESPONSE,                // that gateway's response, checked
        DETECTION_PUBLIC_VALUE,  // the same two for the gateway of a NAT type decision
        DETECTION_RESPONSE,
    };

    // The slow work that waits or runs, with what it needs beside the sign-in's own state and what it found.
    struct SlowWork {
        uint32_t waiting = 0;                      // the work noted and not yet taken
        uint32_t running = 0;                      // the work BeginSlowWork took
        Waiting step = Waiting::NONE;
        uint32_t serviceGroupsToStore = 0;         // a bit a group of service tickets
        std::array<uint64_t, PORT_COUNT> logonUserIds{};
        size_t logonUserCount = 0;
        uint64_t systemTime = 0;                   // the console's time when the work was noted
        gateway::PrivateValue privateValue{};      // of the exchange whose public value or response is worked on
        bool isDetection = false;                  // that exchange is a NAT type decision's
        size_t responseBytes = 0;                  // of the response, which lies in the receive buffer
        keys::Result machineAccountResult = keys::Result::SUCCESS;
        ticket_cache::Lookup lookup = ticket_cache::Lookup::MISSING;
        bool hasPublicValue = false;
        gateway::PublicValue publicValue{};
        gateway::Result responseResult = gateway::Result::SUCCESS;
        gateway::Association established;
    };

    // What a datagram from a Kerberos server did to the exchange.
    enum class Reply : uint8_t {
        IGNORED,   // not an answer to this exchange: go on waiting
        ACCEPTED,  // the exchange is over and the sign-in moved on
        RESEND,    // send the request again at once
        FAILED,    // the sign-in failed or took another path
    };

    // logon.cpp
    void Reset();
    void Fail(Result reason, uint32_t detail);
    void FailStep(Result reason, uint32_t detail);
    [[nodiscard]] bool PrepareUsers(const Request &request, Result *refusal);
    [[nodiscard]] bool PrepareServices(const Request &request);
    [[nodiscard]] uint64_t TakeTime();
    [[nodiscard]] uint32_t DrawNonce();
    void NoteSlowWork(uint32_t actions, Waiting step);
    void DropAwaitedWork();
    void SettleSlowWork(Milliseconds now);
    void TakeStep(Milliseconds now);
    void TakeFirstStep();
    void FinishFirstStep();
    void EnterMachineAccount();
    void EnterCombinedTicket();
    void FinishCombinedLookup();
    void FetchCombinedTicket();
    void EnterServiceTicket(size_t group);
    void FinishServiceLookup();
    void FetchServiceTicket();
    void FinishCombinedTicket(bool fromCache);
    void FinishServiceTicket(bool fromCache);
    void AdoptServiceTicket(size_t group, const ticket_cache::ServiceTicket &ticket);
    [[nodiscard]] bool MakeServiceTicketKey(size_t group, ticket_cache::ServiceTicket *wanted) const;
    [[nodiscard]] size_t FindGrantingGroup(uint32_t serviceId) const;
    [[nodiscard]] ServiceInfo *FindService(uint32_t serviceId);

    // kerberos_exchanges.cpp
    void BeginExchange(kerberos::Server server, Milliseconds timeout);
    void UpdateExchange(Milliseconds now);
    [[nodiscard]] bool ResolveServer(Host *host);
    [[nodiscard]] kerberos::Result BuildRequest(uint32_t nonce, std::span<std::byte> datagram, size_t *size);
    [[nodiscard]] kerberos::ASRequestInput MakeAuthenticationInput() const;
    [[nodiscard]] Reply HandleServerDatagram(std::span<const std::byte> datagram);
    [[nodiscard]] Reply HandleServerError(const kerberos::KDCError &error);
    [[nodiscard]] Reply HandleAccountReply(const kerberos::KDCReply &reply);
    void FinishAccountSave();
    [[nodiscard]] Reply HandleChainReply(const kerberos::KDCReply &reply);
    [[nodiscard]] Reply HandleServiceReply(const kerberos::KDCReply &reply);
    void FailExchange(bool timedOut, int32_t errorCode);

    // gateway_association.cpp
    void EnterGateway();
    void StartGatewayExchange();
    void UpdateGatewayExchange(Milliseconds now);
    void SendInitiatorMessage(Milliseconds now);
    [[nodiscard]] bool DeferResponse(size_t size);
    void CheckDeferredResponse();
    void HandleGatewayResponse(std::span<const std::byte> datagram, Milliseconds now);
    void ApplyGatewayResponse(gateway::Result completed, const gateway::Association &established, Milliseconds now);
    void ProcessGatewayDatagram(std::span<const std::byte> datagram, const Endpoint &from, Milliseconds now);
    void UpdateAssociation(Milliseconds now);
    void HandleProtectedPacket(std::span<const std::byte> datagram, Milliseconds now);
    void SendControlMessage(std::span<const std::byte> message);
    void SendPulse(Milliseconds now);
    void LoseAssociation(Result reason);
    [[nodiscard]] bool BuildExchangeMessage(size_t group, const gateway::InitiatorFields &fields, std::array<uint64_t, 8> *times, size_t *timeCount,
                                            size_t *size);
    [[nodiscard]] gateway::Result CheckExchangeResponse(std::span<const std::byte> datagram, size_t group, const gateway::InitiatorFields &fields,
                                                        std::span<const uint64_t> times, const gateway::PrivateValue &exchangeValue,
                                                        gateway::Association *established);

    // nat_detection.cpp
    void UpdateNATDetection(Milliseconds now);
    void StartDetectionExchange(Milliseconds now);
    void ApplyDetectionResponse(gateway::Result completed, const gateway::Association &established, Milliseconds now);
    [[nodiscard]] bool HandleDetectionDatagram(std::span<const std::byte> datagram, const gateway::DatagramHeader &header, Milliseconds now);
    void NotePortFilterReply();
    void SendDetectionMessage(std::span<const std::byte> message);
    void CloseDetection(bool tellGateway);
    void DropAssociation(uint32_t reason);

    Interfaces interfaces;
    PacketHandler *packetHandler = nullptr;
    DatagramHandler *datagramHandler = nullptr;
    PulseSource *pulseSource = nullptr;
    bool pulseRequested = false;
    bool deferSlowWork = false;
    SlowWork work;

    // Where the sign-in is, and how it ended.
    Phase phase = Phase::IDLE;
    Result result = Result::SIGNED_OUT;
    uint32_t serviceCode = 0;
    uint32_t detailCode = 0;
    int32_t serverErrorCode = 0;
    Milliseconds currentTime{0};
    Milliseconds overallDeadline{0};
    Milliseconds settledAt{0};
    uint64_t lastSystemTime = 0;  // the last time stamped on a request, so that no two requests carry the same
    uint32_t kerberosDatagramCount = 0;
    uint32_t gatewayDatagramCount = 0;
    uint32_t droppedResponseCount = 0;

    // The console, the title and the machine account.
    keys::ConsoleIdentity identity;
    keys::TitleIdentity title;
    keys::AccountRecord machineAccount;
    bool hasMachineAccount = false;
    bool trustMachineAccount = true;  // false once the stored account was refused or a new one was made
    keys::MachineCredentials firstCredentials;

    // The request: the ports' users, the distinct accounts in ascending order of their ids (the order of the chain and
    // of every record's user slots), and the services in ascending order.
    std::array<UserInfo, PORT_COUNT> users{};
    std::array<uint8_t, PORT_COUNT> chainPositions{};
    std::array<keys::AccountRecord, kerberos::MAX_USERS> chainUsers{};
    std::array<keys::AccountKey, kerberos::MAX_USERS> userKeys{};
    size_t chainUserCount = 0;
    std::array<ServiceInfo, kerberos::MAX_REQUESTED_SERVICES> services{};
    std::array<bool, kerberos::MAX_REQUESTED_SERVICES> askAgain{};  // the first reply said to ask for the service again
    size_t serviceCount = 0;

    // Which caches may be used, and whether an older cached ticket may serve when a new one cannot be fetched.
    bool useCombinedCache = true;
    bool useServiceCache = true;
    bool allowCachedFallback = true;

    // The Kerberos servers and the exchange under way.
    std::array<Host, 3> hosts{};
    Exchange exchange;
    std::array<std::byte, kerberos::MAX_ECHO_BYTES> echo{};
    size_t echoBytes = 0;

    // The chain: the exchange it is at (the users, then the machine) and the ticket of the exchange before.
    size_t chainIndex = 0;
    kerberos::TicketGrant previousGrant;

    // The combined ticket, and an older cached one that serves when a new one cannot be fetched.
    ticket_cache::CombinedTicket combinedTicket;
    bool hasCombinedTicket = false;
    bool combinedFromCache = false;
    ticket_cache::CombinedTicket combinedFallback;
    bool hasCombinedFallback = false;

    // The service tickets: the first for every service, the second for the services the first reply said to ask for
    // again, which may be behind another gateway.
    static constexpr size_t SERVICE_GROUPS = 2;
    std::array<ticket_cache::ServiceTicket, SERVICE_GROUPS> serviceTickets{};
    std::array<bool, SERVICE_GROUPS> hasServiceTicket{};
    size_t serviceGroup = 0;
    ticket_cache::ServiceTicket serviceFallback;
    bool hasServiceFallback = false;
    uint32_t bandwidthLimit = 0;
    uint32_t bandwidthLimitCount = 0;  // kept across sign-ins

    // The key exchange with the sign-in's gateway.
    static constexpr size_t REQUEST_TIMES = 8;
    size_t gatewayGroup = 0;
    Endpoint gatewayEndpoint;
    gateway::PrivateValue privateValue{};
    gateway::InitiatorFields initiator;
    std::array<uint64_t, REQUEST_TIMES> requestTimes{};
    size_t requestTimeCount = 0;
    uint32_t exchangeSends = 0;
    Milliseconds nextExchangeStep{0};
    uint32_t gatewayFailures = 0;

    // The established association.
    bool hasAssociation = false;
    gateway::Association association;
    gateway::ReplayWindow receiveWindow;
    uint32_t nextSequenceNumber = 1;
    Milliseconds lastReceived{0};
    Milliseconds lastSent{0};
    Milliseconds lastPulse{0};

    // The NAT type's decision: the kept result, and the association with the NAT detection service's gateway that
    // lives while the decision runs.
    enum class DetectionState : uint8_t {
        IDLE,         // no second association
        EXCHANGE,     // its key exchange is under way
        TESTING,      // established with the same public port: port-filter tests go out
        CLOSED,       // it failed or was closed without a result to keep: the type reads as open for this sign-in
    };
    NATType decidedNATType = NATType::UNKNOWN;
    DetectionState detectionState = DetectionState::IDLE;
    Endpoint detectionEndpoint;
    size_t detectionGroup = 0;
    gateway::PrivateValue detectionValue{};
    gateway::InitiatorFields detectionInitiator;
    std::array<uint64_t, REQUEST_TIMES> detectionTimes{};
    size_t detectionTimeCount = 0;
    uint32_t detectionSends = 0;  // of the initiator message, then of the port-filter test
    Milliseconds detectionStep{0};  // when the next send is due
    gateway::Association detectionAssociation;
    gateway::ReplayWindow detectionWindow;
    uint32_t detectionSequenceNumber = 1;

    // Datagrams in and out, kept here so that a frame takes little stack.
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> receiveBuffer{};
    std::array<std::byte, gateway::MAXIMUM_DATA_BYTES> plainBuffer{};
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> sendBuffer{};
};

// --- The console's own services (console builds only)

// What takes the gateway port's datagrams of a ConsoleTransport as they arrive.
class ArrivalHandler {
public:
    virtual ~ArrivalHandler() = default;

    // A datagram that arrived on the gateway's port, on the network's thread with the network's lock held; datagram
    // is valid during the call only. False leaves the datagram for Transport::Receive.
    [[nodiscard]] virtual bool HandleArrival(std::span<const std::byte> datagram, const Endpoint &from) = 0;
};

// Datagrams on two UDP ports of the network's stack (network/stack_thread.h), opened on first use and closed with the
// object. A send and a receive take the network's lock for themselves. With an arrival handler the gateway port's
// datagrams are handed over on the network's thread as they arrive, and whatever shares state with the handler is
// called under that lock (a network::StackLock) as well. Destroyed without the lock held.
class ConsoleTransport final : public Transport {
public:
    ConsoleTransport();
    ~ConsoleTransport() override;

    [[nodiscard]] bool IsNetworkReady() override;
    [[nodiscard]] IPv4Address GetLocalAddress() override;
    [[nodiscard]] std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> GetEthernetAddress() override;
    [[nodiscard]] bool Send(uint16_t localPort, const Endpoint &remote, std::span<const std::byte> datagram) override;
    [[nodiscard]] bool Receive(uint16_t localPort, std::span<std::byte> buffer, size_t *size, Endpoint *from) override;

    // Who gets the gateway port's datagrams as they arrive; null, as at first, has every one wait for Receive.
    void SetArrivalHandler(ArrivalHandler *handler);

private:
    struct Ports;
    Ports *ports;
};

// Name look-ups through the network area's resolver, each on a thread of its own so that a frame never waits for one.
// With a server address the names are asked of that DNS server alone, whatever servers the network is set to: for a
// title that signs in to a service which answers the sign-in's names itself. Destroying the object waits for a look-up
// that is still running (5 s at most).
class ConsoleResolver final : public Resolver {
public:
    ConsoleResolver();
    explicit ConsoleResolver(IPv4Address dnsServer);
    ~ConsoleResolver() override;

    [[nodiscard]] LookupState Resolve(const char *hostName, HostAddresses *addresses) override;

private:
    struct Lookup;
    Lookup *lookup;
    IPv4Address dnsServer{};
};

// The kernel's clock and the random generator of the network area's TLS.
class ConsoleEnvironment final : public Environment {
public:
    [[nodiscard]] uint64_t GetSystemTime() override;
    void SetSystemTime(uint64_t fileTime) override;
    void FillRandom(std::span<std::byte> bytes) override;
    [[nodiscard]] uint64_t GetMicroseconds() override;
};

}  // namespace xodk::online::logon
