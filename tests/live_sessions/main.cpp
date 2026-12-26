// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Live sessions test: one of two consoles that meet in a session of an online service, through the public API
// alone (<xodk/live/live.hpp>, <xodk/live/sessions.hpp>) and ordinary sockets (<xodk/network/sockets.hpp>,
// <sys/socket.h>). The build picks the role (LIVE_SESSIONS_ROLE); tests/live_sessions/run_pair.py runs the two side
// by side.
//
//     host     signs in, creates a session, signs out and in again and is told that Live advertised the session at the
//              console's new address, registers the session's key, listens for quality probes and opens a datagram
//              socket and a listener. It then serves the guest: it answers its datagrams, sends back what arrives on
//              its connections, and on the guest's word updates the session, deletes it and at last unregisters the
//              key, which ends the guest's connection
//     guest    signs in, searches until it finds the host's session, finds it again by its id, measures the connection
//              to the host, registers the key, gets the host's secure address and uses sockets to it: datagrams that
//              wait for the key exchange they start, datagrams timed one by one, the largest datagram and one too
//              long, a stream over a connection and back. It then asks the host for the update and the delete and sees
//              both in its searches, and when the host leaves it sees the console lost, on its sockets too
//
// Each check prints PASS or FAIL to the debug output ("live_sessions: PASS ...") and the run ends with
// "live_sessions: done, N passed, M failed". A sign-in writes to the console as every title's does: the machine
// account's configuration sector, the ticket cache files and, when a server says the clock is off, the clock.

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
namespace live = xodk::live;
namespace network = xodk::network;

namespace {

int passed = 0;
int failed = 0;

void Check(bool good, const char *check, const char *format, ...) __attribute__((format(printf, 3, 4)));

void Check(bool good, const char *check, const char *format, ...)
{
    char detail[320];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    if (good)
        passed++;
    else
        failed++;
    status::Report(good ? status::Verdict::PASS : status::Verdict::FAIL, "live_sessions: %s %s (%s)\n", good ? "PASS" : "FAIL", check, detail);
}

void Info(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Info(const char *format, ...)
{
    char text[384];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    status::Report(status::Verdict::INFO, "live_sessions: INFO %s\n", text);
}

template <size_t Count>
std::string FormatHex(const std::array<uint8_t, Count> &bytes)
{
    static constexpr char DIGITS[] = "0123456789abcdef";
    std::string text;
    for (uint8_t value : bytes) {
        text += DIGITS[value >> 4];
        text += DIGITS[value & 0xF];
    }
    return text;
}

// --- What the two roles share

// How often Live is stepped: a title steps it once a frame.
constexpr std::chrono::milliseconds FRAME{16};
// How long a sign-in may take: the sign-in's own limit and a margin.
constexpr std::chrono::seconds SIGN_IN_LIMIT{100};
// How long a request to the matchmaking service may take: the request's own limit and a margin.
constexpr std::chrono::seconds REQUEST_LIMIT{40};
// How long a console waits for something the other console does.
constexpr std::chrono::seconds PAIR_WAIT{240};

// The ports the two consoles' sockets use: datagrams on the first, connections on the second. The host also listens
// on a port whose connections it never accepts, so that what a guest sends there is never read, and no socket of the
// host's has the last two.
constexpr uint16_t TITLE_PORT = 3000;
constexpr uint16_t STREAM_PORT = 3001;
constexpr uint16_t UNREAD_PORT = 3002;
constexpr uint16_t CLOSED_STREAM_PORT = 3003;
constexpr uint16_t CLOSED_DATAGRAM_PORT = 3004;
// The guest's own ports for what it sends to itself.
constexpr uint16_t LOOP_DATAGRAM_PORT = 3010;
constexpr uint16_t LOOP_STREAM_PORT = 3011;
// The connections the guest makes to the host's listener, and the datagrams the host sends after its answer to the
// leave, which the guest reads only once the host is lost.
constexpr int GUEST_CONNECTIONS = 3;
constexpr int KEPT_DATAGRAMS = 3;

// The session's attributes, as the title defines them, and the query the guest runs. The title has no attributes or
// queries installed on any service: a service under test takes the attributes as they come and answers any query with
// the title's sessions.
constexpr uint32_t ATTRIBUTE_MAP = live::MakeAttributeId(live::AttributeKind::TEXT, 1);
constexpr uint32_t ATTRIBUTE_SKILL = live::MakeAttributeId(live::AttributeKind::INTEGER, 2);
constexpr uint32_t ATTRIBUTE_RULES = live::MakeAttributeId(live::AttributeKind::BLOB, 3);
constexpr uint32_t SEARCH_QUERY = 1;
// The session as the host creates it and as it updates it.
constexpr live::SessionSlots CREATED_SLOTS = {.publicOpen = 3, .publicFilled = 1, .privateOpen = 0, .privateFilled = 0};
constexpr live::SessionSlots UPDATED_SLOTS = {.publicOpen = 2, .publicFilled = 2, .privateOpen = 0, .privateFilled = 0};
constexpr uint64_t CREATED_SKILL = 7;
constexpr uint64_t UPDATED_SKILL = 9;
// What the host's listener hands a searching console.
constexpr std::string_view LISTENER_DATA = "XODK host";

// What the guest asks of the host, each as a datagram of this text, which the host answers with the same text.
constexpr std::string_view COMMAND_UPDATE = "do update";
constexpr std::string_view COMMAND_DELETE = "do delete";
constexpr std::string_view COMMAND_LEAVE = "do leave";

const char *DescribeState(live::SignInState state)
{
    switch (state) {
    case live::SignInState::SIGNED_OUT:
        return "signed out";
    case live::SignInState::SIGNING_IN:
        return "signing in";
    case live::SignInState::SIGNED_IN:
        return "signed in";
    case live::SignInState::FAILED:
        return "failed";
    }
    return "unknown";
}

// The events Live has left since the test last looked, oldest first.
std::vector<live::Event> events;

// One frame of the title: Live takes its step, and its events are printed and kept.
live::SignInState StepFrame()
{
    live::SignInState state = live::Update();
    live::Event event;
    while (live::NextEvent(&event)) {
        Info("event: kind %u, result \"%s\", lookup %u, console %s, session %s", static_cast<unsigned>(event.kind), live::DescribeResult(event.result),
             static_cast<unsigned>(event.lookup), network::FormatAddress(event.console).c_str(), FormatHex(event.session.bytes).c_str());
        events.push_back(event);
    }
    std::this_thread::sleep_for(FRAME);
    return state;
}

void RunFrames(std::chrono::milliseconds duration)
{
    auto end = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < end)
        static_cast<void>(StepFrame());
}

// Steps frames until the condition holds or the limit has passed; returns whether it holds.
template <typename Condition>
bool WaitFor(std::chrono::milliseconds limit, Condition condition)
{
    auto end = std::chrono::steady_clock::now() + limit;
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= end)
            return false;
        static_cast<void>(StepFrame());
    }
    return true;
}

// Takes the oldest kept event of a kind; false when there is none.
bool TakeEvent(live::EventKind kind, live::Event *taken)
{
    auto found = std::find_if(events.begin(), events.end(), [kind](const live::Event &event) {
        return event.kind == kind;
    });
    if (found == events.end())
        return false;
    *taken = *found;
    events.erase(found);
    return true;
}

// Steps frames until an event of a kind has come, and takes it; false when none came within the limit.
bool WaitForEvent(live::EventKind kind, std::chrono::milliseconds limit, live::Event *taken)
{
    bool came = WaitFor(limit, [kind] {
        return std::any_of(events.begin(), events.end(), [kind](const live::Event &event) {
            return event.kind == kind;
        });
    });
    return came && TakeEvent(kind, taken);
}

size_t CountEvents(live::EventKind kind)
{
    return static_cast<size_t>(std::count_if(events.begin(), events.end(), [kind](const live::Event &event) {
        return event.kind == kind;
    }));
}

// With a DNS server named by the build, starts the network with the console's settings and that server. False when
// that fails.
bool StartNetwork()
{
    if (LIVE_SESSIONS_DNS[0] == '\0') {
        Info("the service's names are asked of the console's own DNS servers");
        return true;
    }
    std::optional<network::Ipv4Address> server = network::ParseAddress(LIVE_SESSIONS_DNS);
    Check(server.has_value(), "the build's DNS server is an address", "%s", LIVE_SESSIONS_DNS);
    if (!server.has_value())
        return false;
    network::Ipv4Settings settings{};
    settings.mode = network::AddressMode::CONSOLE_SETTINGS;
    settings.primaryDns = *server;
    network::InitializeResult started = network::Initialize(&settings);
    Check(started == network::InitializeResult::SUCCESS, "the network starts with that DNS server", "%s", network::DescribeInitializeResult(started));
    return started == network::InitializeResult::SUCCESS;
}

// Signs the user in and checks that the matchmaking service can be used. False when it cannot.
bool SignIn(live::UserId user, const char *what)
{
    live::SignInOptions options;
    options.players[0].user = user;
    live::Result started = live::StartSignIn(options);
    Check(started == live::Result::SUCCESS, "the sign-in starts", "%s: %s", what, live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return false;
    auto start = std::chrono::steady_clock::now();
    static_cast<void>(WaitFor(SIGN_IN_LIMIT, [] {
        return live::GetSignInState() != live::SignInState::SIGNING_IN;
    }));
    long long taken = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    live::SignInState state = live::GetSignInState();
    Check(state == live::SignInState::SIGNED_IN, "the user is signed in", "%s: %s after %lld ms, \"%s\", service code 0x%08X", what, DescribeState(state),
          taken, live::DescribeResult(live::GetSignInResult()), static_cast<unsigned>(live::GetDiagnostics().serviceCode));
    live::Result matchmaking = live::GetServiceStatus(live::Service::MATCHMAKING);
    Check(matchmaking == live::Result::SUCCESS, "the matchmaking service can be used", "%s", live::DescribeResult(matchmaking));
    live::ConsoleAddress own = live::GetOwnConsoleAddress();
    Info("%s: the console's own address %s", what, FormatHex(own.bytes).c_str());
    return state == live::SignInState::SIGNED_IN && matchmaking == live::Result::SUCCESS;
}

void PrintKeyExchanges(const char *when)
{
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Info("%s: %u key-exchange messages arrived, %u dropped, the last one \"%s\"", when, static_cast<unsigned>(diagnostics.keyExchangesReceived),
         static_cast<unsigned>(diagnostics.keyExchangesDropped), live::DescribeKeyExchangeOutcome(diagnostics.lastKeyExchange));
    Info("%s: the network's thread has used %u bytes of its stack of %u", when, static_cast<unsigned>(diagnostics.networkStackUsedBytes),
         static_cast<unsigned>(diagnostics.networkStackBytes));
}

// The key-exchange messages a console has seen when the run ends: the one exchange between the two consoles, which
// may have repeated its message up to 9 times, and what the guest's two consoles that do not exist leave behind
// (CheckSilentConsole). Their addresses are the host's with another port, Ethernet address and identification:
//   - Where the two consoles have different public addresses, the guest's messages go to a port nothing answers at,
//     and the service drops the guest's requests to open a NAT, which name an identification no console has: no
//     console sees any of them.
//   - Where the two share a public address, the guest sends to the address's local part, which is the host's: the
//     host sees the guest's message for each of the two 10 times in 10 seconds, 20 in all, and drops each for naming
//     an address that is not its own. No request to open a NAT is sent, so no answer adds to them.
// The guest sees none in either case.
void CheckKeyExchangesAtEnd(const char *when)
{
    constexpr uint32_t MOST_OWN_MESSAGES = 10;
#if defined(LIVE_SESSIONS_ROLE_HOST)
    constexpr uint32_t MOST_MESSAGES = MOST_OWN_MESSAGES + 20;
    constexpr bool MAY_NAME_ANOTHER_ADDRESS = true;
#else
    constexpr uint32_t MOST_MESSAGES = MOST_OWN_MESSAGES;
    constexpr bool MAY_NAME_ANOTHER_ADDRESS = false;
#endif
    PrintKeyExchanges(when);
    live::Diagnostics diagnostics = live::GetDiagnostics();
    bool isExpected = diagnostics.lastKeyExchange != live::KeyExchangeOutcome::OWN_ADDRESS_DIFFERS || MAY_NAME_ANOTHER_ADDRESS;
    Check(diagnostics.keyExchangesReceived >= 1 && diagnostics.keyExchangesReceived <= MOST_MESSAGES && isExpected,
          "the key-exchange messages that arrived are the two consoles' exchange and, at the host, those for the consoles that do not exist",
          "%u messages, at most %u; the last \"%s\"", static_cast<unsigned>(diagnostics.keyExchangesReceived), static_cast<unsigned>(MOST_MESSAGES),
          live::DescribeKeyExchangeOutcome(diagnostics.lastKeyExchange));
}

#if defined(LIVE_SESSIONS_ROLE_HOST)

// --- The host

// The host's sockets, served on a thread of their own while the title steps Live: a datagram that starts with "ping"
// is answered with the same bytes as "pong", one of the guest's commands is answered with its own text and noted for
// the title, and what arrives on a connection is sent back. The thread writes the counts; the title reads the atomic
// ones while the thread runs and the others once it has ended.
struct SocketServer {
    network::UdpSocket datagrams;
    network::TcpListener listener;
    network::TcpListener unreadListener;  // never accepted from
    std::thread worker;
    std::atomic<bool> stop{false};
    std::atomic<int> datagramsReceived{0};
    std::atomic<uint32_t> firstSender{0};  // the first datagram's sender, its four octets as one number
    std::atomic<bool> updateAsked{false};
    std::atomic<bool> deleteAsked{false};
    std::atomic<bool> leaveAsked{false};
    int datagramsAnswered = 0;
    size_t largestDatagram = 0;
    int connectionsAccepted = 0;
    size_t bytesEchoed = 0;
    int connectionsClosed = 0;  // ended by the other console's close
    int connectionsReset = 0;   // ended by a reset
};

uint32_t PackAddress(network::Ipv4Address address)
{
    uint32_t packed = 0;
    std::memcpy(&packed, address.octets.data(), sizeof(packed));
    return packed;
}

network::Ipv4Address UnpackAddress(uint32_t packed)
{
    network::Ipv4Address address{};
    std::memcpy(address.octets.data(), &packed, sizeof(packed));
    return address;
}

// Takes a datagram: counts it, answers a ping and a command, and notes a command for the title.
void ServeDatagram(SocketServer *server, std::span<std::byte> datagram, network::Endpoint from)
{
    if (server->datagramsReceived.fetch_add(1) == 0)
        server->firstSender.store(PackAddress(from.address));
    server->largestDatagram = std::max(server->largestDatagram, datagram.size());
    std::string_view text(reinterpret_cast<const char *>(datagram.data()), datagram.size());
    bool isCommand = text == COMMAND_UPDATE || text == COMMAND_DELETE || text == COMMAND_LEAVE;
    bool isPing = text.starts_with("ping");
    bool isLeave = text == COMMAND_LEAVE;
    if (text == COMMAND_UPDATE)
        server->updateAsked.store(true);
    if (text == COMMAND_DELETE)
        server->deleteAsked.store(true);
    if (isPing)
        std::memcpy(datagram.data(), "pong", 4);
    if ((isCommand || isPing) && network::SendTo(server->datagrams, from, datagram) == network::Result::SUCCESS)
        server->datagramsAnswered++;
    // The leave is noted once its answer is on its way, with datagrams behind it that the guest leaves unread until
    // the host is gone: the title then ends the connection.
    if (isLeave) {
        for (int number = 0; number < KEPT_DATAGRAMS && !server->leaveAsked.load(); number++) {
            char text[16];
            int length = std::snprintf(text, sizeof(text), "kept %d", number);
            static_cast<void>(network::SendTo(server->datagrams, from, std::as_bytes(std::span(text, static_cast<size_t>(length)))));
        }
        server->leaveAsked.store(true);
    }
}

// What the host's thread does with its sockets until it is told to stop.
void ServeSockets(SocketServer *server)
{
    std::array<network::TcpConnection, 2> connections;
    static std::array<std::byte, 2048> buffer;
    while (!server->stop.load()) {
        std::array<network::SocketWait, 4> waits = {network::SocketWait{&server->datagrams, false}, network::SocketWait{&server->listener, false},
                                                    network::SocketWait{&connections[0], false}, network::SocketWait{&connections[1], false}};
        size_t waitCount = 2;
        for (const network::TcpConnection &connection : connections) {
            if (connection.IsOpen())
                waits[waitCount++] = network::SocketWait{&connection, false};
        }
        if (network::WaitForSockets(std::span(waits).first(waitCount), std::chrono::milliseconds(100)) != network::Result::SUCCESS)
            continue;
        size_t size = 0;
        network::Endpoint from{};
        if (waits[0].ready && network::ReceiveFrom(server->datagrams, buffer, &size, &from, std::chrono::milliseconds(0)) == network::Result::SUCCESS)
            ServeDatagram(server, std::span(buffer).first(size), from);
        if (waits[1].ready) {
            network::TcpConnection &free = connections[0].IsOpen() ? connections[1] : connections[0];
            network::Endpoint peer{};
            if (network::Accept(server->listener, free, &peer, std::chrono::milliseconds(0)) == network::Result::SUCCESS) {
                server->connectionsAccepted++;
                Info("the host accepted connection %d from %s port %u", server->connectionsAccepted, network::FormatAddress(peer.address).c_str(),
                     static_cast<unsigned>(peer.port));
            }
        }
        for (network::TcpConnection &connection : connections) {
            bool ready = false;
            for (size_t index = 2; index < waitCount; index++)
                ready = ready || (waits[index].socket == &connection && waits[index].ready);
            if (!ready || !connection.IsOpen())
                continue;
            network::Result received = network::Receive(connection, buffer, &size, std::chrono::milliseconds(0));
            if (received == network::Result::SUCCESS) {
                if (network::Send(connection, std::span(buffer).first(size), nullptr, std::chrono::seconds(5)) == network::Result::SUCCESS)
                    server->bytesEchoed += size;
                continue;
            }
            if (received == network::Result::TIMED_OUT)
                continue;
            if (received == network::Result::CLOSED)
                server->connectionsClosed++;
            else if (received == network::Result::CONNECTION_RESET)
                server->connectionsReset++;
            Info("a connection to the host ended: %s", network::DescribeResult(received));
            network::Close(connection);
        }
    }
}

// Starts a create, an update or a delete's wait: steps frames until its event has come and checks that it succeeded.
bool FinishSessionRequest(const char *what, live::Result started, live::Event *done)
{
    Check(started == live::Result::SUCCESS, what, "starts: %s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return false;
    bool came = WaitForEvent(live::EventKind::SESSION_REQUEST_DONE, REQUEST_LIMIT, done);
    live::Result ended = live::GetSessionRequestResult();
    Check(came && done->result == live::Result::SUCCESS && ended == live::Result::SUCCESS, "the service takes it",
          "%s: event %s with \"%s\", result \"%s\", service code 0x%08X", what, came ? "came" : "did not come",
          came ? live::DescribeResult(done->result) : "", live::DescribeResult(ended), static_cast<unsigned>(live::GetServiceCode()));
    return came && ended == live::Result::SUCCESS;
}

// The host creates its session, and after a new sign-in is told that Live advertised it again.
bool HostSession(live::UserId user, live::Session *session)
{
    status::Begin("the host's session");
    static constexpr std::array<std::byte, 4> RULES = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    std::array<live::Attribute, 3> attributes;
    attributes[0].id = ATTRIBUTE_MAP;
    attributes[0].kind = live::AttributeKind::TEXT;
    attributes[0].text = "canyon";
    attributes[1].id = ATTRIBUTE_SKILL;
    attributes[1].kind = live::AttributeKind::INTEGER;
    attributes[1].integer = CREATED_SKILL;
    attributes[2].id = ATTRIBUTE_RULES;
    attributes[2].kind = live::AttributeKind::BLOB;
    attributes[2].blob = RULES;
    live::SessionOptions options;
    options.slots = CREATED_SLOTS;
    options.attributes = attributes;
    live::Event done{};
    if (!FinishSessionRequest("the session's creation", live::StartCreateSession(options), &done))
        return false;
    bool hosted = live::GetHostedSession(session);
    Check(hosted && session->id == done.session && (session->id.bytes[0] & 0xE0) == 0x80, "the console hosts the session the service made",
          "id %s, the event names %s", hosted ? FormatHex(session->id.bytes).c_str() : "none", FormatHex(done.session.bytes).c_str());
    if (!hosted)
        return false;

    // A new sign-in gives the console another address: Live advertises the session again by itself.
    status::Begin("the session after a new sign-in");
    live::ConsoleAddress before = live::GetOwnConsoleAddress();
    live::SignOut();
    RunFrames(std::chrono::milliseconds(500));
    events.clear();
    if (!SignIn(user, "the host's second sign-in"))
        return false;
    live::ConsoleAddress after = live::GetOwnConsoleAddress();
    Info("the console's address %s with the second sign-in", after == before ? "is the same" : "has changed");
    bool told = WaitFor(REQUEST_LIMIT, [] {
        return CountEvents(live::EventKind::HOSTED_SESSION_ADVERTISED) + CountEvents(live::EventKind::HOSTED_SESSION_LOST) > 0;
    });
    live::Event advertised{};
    bool again = told && TakeEvent(live::EventKind::HOSTED_SESSION_ADVERTISED, &advertised);
    live::Event lost{};
    bool isLost = TakeEvent(live::EventKind::HOSTED_SESSION_LOST, &lost);
    Check(again && advertised.session == session->id && !isLost, "Live advertised the hosted session again and said so",
          "%s%s%s, service code 0x%08X", again ? "advertised" : told ? "not advertised" : "no event", isLost ? ", lost: " : "",
          isLost ? live::DescribeResult(lost.result) : "", static_cast<unsigned>(live::GetServiceCode()));
    live::Session still{};
    Check(live::GetHostedSession(&still) && still.id == session->id, "the console still hosts it", "id %s", FormatHex(still.id.bytes).c_str());
    return again;
}

// The host opens the session to other consoles: its key, the listener for quality probes, the two sockets.
bool OpenSession(const live::Session &session, SocketServer *server)
{
    status::Begin("the host's sockets");
    live::Result registered = live::RegisterSessionKey(session.id, session.key);
    Check(registered == live::Result::SUCCESS, "the host registers the session's key", "%s", live::DescribeResult(registered));
    live::ListenOptions listen;
    listen.data = std::as_bytes(std::span(LISTENER_DATA));
    listen.bitsPerSecond = 64000;
    live::Result listening = live::StartListening(session.id, listen);
    Check(listening == live::Result::SUCCESS, "the host listens for quality probes", "%s, %u bytes of data", live::DescribeResult(listening),
          static_cast<unsigned>(LISTENER_DATA.size()));
    network::Result bound = network::Bind(server->datagrams, TITLE_PORT);
    network::Result opened = network::Listen(server->listener, STREAM_PORT);
    network::Result unread = network::Listen(server->unreadListener, UNREAD_PORT);
    Check(bound == network::Result::SUCCESS && opened == network::Result::SUCCESS && unread == network::Result::SUCCESS,
          "the host opens a datagram socket and two listeners", "%s, %s, %s; ports %u, %u and %u", network::DescribeResult(bound),
          network::DescribeResult(opened), network::DescribeResult(unread), static_cast<unsigned>(TITLE_PORT), static_cast<unsigned>(STREAM_PORT),
          static_cast<unsigned>(UNREAD_PORT));
    if (registered != live::Result::SUCCESS || bound != network::Result::SUCCESS || opened != network::Result::SUCCESS)
        return false;
    server->worker = std::thread(ServeSockets, server);
    return true;
}

// The update and the delete the guest asks for, each when its command has come; false when the guest never asked.
bool ServeGuest(const live::Session &session, SocketServer *server)
{
    status::Begin("the guest in the host's session");
    bool joined = WaitFor(PAIR_WAIT, [server] {
        return server->datagramsReceived.load() > 0 && CountEvents(live::EventKind::CONSOLE_CONNECTED) > 0;
    });
    live::Event connected{};
    bool told = TakeEvent(live::EventKind::CONSOLE_CONNECTED, &connected);
    network::Ipv4Address sender = UnpackAddress(server->firstSender.load());
    Check(joined && told, "a console joins: Live says that it is connected, and its datagrams arrive", "%d datagrams, the event names %s",
          server->datagramsReceived.load(), told ? network::FormatAddress(connected.console).c_str() : "nothing");
    if (!joined)
        return false;
    Check(sender == connected.console && sender.octets[0] == 0, "the first datagram's sender is that console's secure address", "%s",
          network::FormatAddress(sender).c_str());
    live::ConsoleAddress console{};
    live::SessionId joinedSession{};
    live::Result known = live::GetConsoleAddress(sender, &console, &joinedSession);
    Check(known == live::Result::SUCCESS && joinedSession == session.id, "the address stands for a console in the host's session", "%s, console %s",
          live::DescribeResult(known), FormatHex(console.bytes).c_str());
    live::ConnectStatus connection = live::GetConnectStatus(sender);
    Check(connection == live::ConnectStatus::CONNECTED, "which is connected", "%s", live::DescribeConnectStatus(connection));
    PrintKeyExchanges("the host, with the guest connected");

    status::Begin("the session's update and delete");
    bool asked = WaitFor(PAIR_WAIT, [server] {
        return server->updateAsked.load();
    });
    Check(asked, "the guest asks for the session's update", "%d datagrams so far", server->datagramsReceived.load());
    if (!asked)
        return false;
    std::array<live::Attribute, 1> changed;
    changed[0].id = ATTRIBUTE_SKILL;
    changed[0].kind = live::AttributeKind::INTEGER;
    changed[0].integer = UPDATED_SKILL;
    live::SessionOptions options;
    options.slots = UPDATED_SLOTS;
    options.attributes = changed;
    live::Event done{};
    static_cast<void>(FinishSessionRequest("the session's update", live::StartUpdateSession(session.id, options), &done));

    asked = WaitFor(PAIR_WAIT, [server] {
        return server->deleteAsked.load();
    });
    Check(asked, "the guest asks for the session's delete", "%d datagrams so far", server->datagramsReceived.load());
    if (!asked)
        return false;
    bool deleted = FinishSessionRequest("the session's delete", live::StartDeleteSession(session.id), &done);
    live::Session still{};
    Check(deleted && !live::GetHostedSession(&still), "the console hosts no session after it", "%s",
          live::GetHostedSession(&still) ? FormatHex(still.id.bytes).c_str() : "none");
    live::ConnectStatus afterDelete = live::GetConnectStatus(sender);
    Check(afterDelete == live::ConnectStatus::CONNECTED, "the guest stays connected after the delete", "%s", live::DescribeConnectStatus(afterDelete));

    status::Begin("the host leaves");
    asked = WaitFor(PAIR_WAIT, [server] {
        return server->leaveAsked.load();
    });
    Check(asked, "the guest asks the host to leave", "%d datagrams so far", server->datagramsReceived.load());
    // The answer to the guest's last datagram leaves before the connection ends.
    RunFrames(std::chrono::milliseconds(500));
    events.clear();
    live::StopListening(session.id);
    live::Result unregistered = live::UnregisterSessionKey(session.id);
    Check(unregistered == live::Result::SUCCESS, "the host unregisters the session's key", "%s", live::DescribeResult(unregistered));
    RunFrames(std::chrono::seconds(2));
    live::ConnectStatus afterLeave = live::GetConnectStatus(sender);
    Check(afterLeave == live::ConnectStatus::LOST && CountEvents(live::EventKind::CONSOLE_LOST) == 0,
          "which ends the guest's connection without an event for what the title did itself", "%s, %u console-lost events",
          live::DescribeConnectStatus(afterLeave), static_cast<unsigned>(CountEvents(live::EventKind::CONSOLE_LOST)));
    return asked;
}

void RunRole(live::UserId user)
{
    live::Session session{};
    if (!HostSession(user, &session))
        return;
    SocketServer server;
    if (!OpenSession(session, &server))
        return;
    live::ConsoleAddress own = live::GetOwnConsoleAddress();
    // What the test's runner hands the guest, for a service that does not give the host's own address back.
    Info("pair: host console address %s", FormatHex(own.bytes).c_str());
    Info("pair: host session %s", FormatHex(session.id.bytes).c_str());
    Info("pair: host ready");
    static_cast<void>(ServeGuest(session, &server));
    server.stop.store(true);
    server.worker.join();
    network::Close(server.datagrams);
    network::Close(server.listener);
    network::Close(server.unreadListener);
    status::Begin("what the host's sockets saw");
    Check(server.datagramsAnswered >= 20 && server.largestDatagram == live::MAX_DATAGRAM_BYTES, "the host's socket answered the guest's datagrams",
          "%d received, %d answered, the largest of %u bytes", server.datagramsReceived.load(), server.datagramsAnswered,
          static_cast<unsigned>(server.largestDatagram));
    Check(server.connectionsAccepted == GUEST_CONNECTIONS && server.bytesEchoed >= 20000,
          "its listener accepted the guest's connections and sent their bytes back", "%d connections, %u bytes", server.connectionsAccepted,
          static_cast<unsigned>(server.bytesEchoed));
    Check(server.connectionsClosed + server.connectionsReset == GUEST_CONNECTIONS, "every connection ended", "%d closed by the guest, %d reset",
          server.connectionsClosed, server.connectionsReset);
    CheckKeyExchangesAtEnd("the host at its end");
    xodk::debug::output::PrintState();
}

#else

// --- The guest

// How often the guest searches again while it waits for what the host does.
constexpr std::chrono::seconds SEARCH_PERIOD{4};
// The datagrams the guest sends before the key exchange has run, which wait for it; the ones it then times one by
// one; and the bytes it sends over a connection, which the host sends back.
constexpr int QUEUED_DATAGRAMS = 3;
constexpr int TIMED_DATAGRAMS = 20;
constexpr size_t STREAM_BYTES = 20000;

// The reply buffer of the guest's searches: ten sessions with the three attributes.
constexpr size_t REPLY_BYTES = 32768;
std::array<std::byte, REPLY_BYTES> reply;

template <size_t Count>
bool ParseHex(std::string_view text, std::array<uint8_t, Count> *bytes)
{
    if (text.size() != 2 * Count)
        return false;
    for (size_t index = 0; index < Count; index++) {
        unsigned value = 0;
        std::from_chars_result parsed = std::from_chars(text.data() + 2 * index, text.data() + 2 * index + 2, value, 16);
        if (parsed.ec != std::errc() || parsed.ptr != text.data() + 2 * index + 2)
            return false;
        (*bytes)[index] = static_cast<uint8_t>(value);
    }
    return true;
}

// What a test run names of the host, in a file beside the title: the host's console address, for a service under
// test that hands out its own address as every host's, and the host's session, to tell it from sessions other runs
// left behind. Read only in a build made for such a run (LIVE_SESSIONS_HOST_FILE); false otherwise and without the
// file.
bool ReadHostFile(live::ConsoleAddress *host, live::SessionId *session)
{
#if defined(LIVE_SESSIONS_HOST_FILE)
    char text[160] = {};
    std::FILE *file = std::fopen("D:\\host_address.txt", "rb");
    if (file == nullptr)
        return false;
    size_t count = std::fread(text, 1, sizeof(text) - 1, file);
    std::fclose(file);
    std::string_view whole(text, count);
    size_t space = whole.find(' ');
    if (space == std::string_view::npos)
        return false;
    std::string_view second = whole.substr(space + 1);
    while (!second.empty() && (second.back() == '\n' || second.back() == '\r' || second.back() == ' '))
        second.remove_suffix(1);
    return ParseHex(whole.substr(0, space), &host->bytes) && ParseHex(second, &session->bytes);
#else
    static_cast<void>(host);
    static_cast<void>(session);
    return false;
#endif
}

// Runs a search to its end; false when it could not start or did not end in success.
bool RunSearch(const char *what, live::Result started)
{
    if (started != live::Result::SUCCESS) {
        Info("%s: the search did not start: %s", what, live::DescribeResult(started));
        return false;
    }
    live::Event done{};
    bool came = WaitForEvent(live::EventKind::SEARCH_DONE, REQUEST_LIMIT, &done);
    live::Result ended = live::GetSearchRequestResult();
    if (!came || ended != live::Result::SUCCESS)
        Info("%s: the search ended with \"%s\", service code 0x%08X", what, live::DescribeResult(ended), static_cast<unsigned>(live::GetServiceCode()));
    return came && ended == live::Result::SUCCESS;
}

live::Result StartQuery()
{
    live::SearchOptions search;
    search.query = SEARCH_QUERY;
    search.maximumResults = 10;
    search.replyBuffer = reply;
    return live::StartSearch(search);
}

// The integer attribute of a found session; nothing when it has none.
std::optional<uint64_t> ReadSkill(size_t index, const live::SearchResult &result)
{
    for (size_t place = 0; place < result.attributeCount; place++) {
        live::Attribute attribute;
        if (live::GetSearchResultAttribute(index, place, &attribute) && attribute.kind == live::AttributeKind::INTEGER)
            return attribute.integer;
    }
    return std::nullopt;
}

void PrintResult(const char *what, size_t index, const live::SearchResult &result)
{
    Info("%s: result %u: session %s, host %s, slots %u open and %u filled public, %u open and %u filled private, %u attributes", what,
         static_cast<unsigned>(index), FormatHex(result.session.bytes).c_str(), FormatHex(result.host.bytes).c_str(),
         static_cast<unsigned>(result.slots.publicOpen), static_cast<unsigned>(result.slots.publicFilled), static_cast<unsigned>(result.slots.privateOpen),
         static_cast<unsigned>(result.slots.privateFilled), static_cast<unsigned>(result.attributeCount));
    for (size_t place = 0; place < result.attributeCount; place++) {
        live::Attribute attribute;
        if (!live::GetSearchResultAttribute(index, place, &attribute)) {
            Info("%s: result %u: attribute %u cannot be read", what, static_cast<unsigned>(index), static_cast<unsigned>(place));
        } else if (attribute.kind == live::AttributeKind::INTEGER) {
            Info("%s: result %u: attribute %u: integer %llu", what, static_cast<unsigned>(index), static_cast<unsigned>(place),
                 static_cast<unsigned long long>(attribute.integer));
        } else if (attribute.kind == live::AttributeKind::TEXT) {
            Info("%s: result %u: attribute %u: text \"%.*s\"", what, static_cast<unsigned>(index), static_cast<unsigned>(place),
                 static_cast<int>(attribute.text.size()), attribute.text.data());
        } else {
            Info("%s: result %u: attribute %u: %s of %u bytes", what, static_cast<unsigned>(index), static_cast<unsigned>(place),
                 attribute.kind == live::AttributeKind::BLOB ? "a blob" : "none", static_cast<unsigned>(attribute.blob.size()));
        }
    }
}

// Runs the query and looks for a session among its results: the wanted one, or with no wanted one the first. *index
// is its place.
bool FindInQuery(const char *what, const std::optional<live::SessionId> &wanted, live::SearchResult *found, size_t *index)
{
    if (!RunSearch(what, StartQuery()))
        return false;
    size_t count = live::GetSearchResultCount();
    for (size_t place = 0; place < count; place++) {
        live::SearchResult result{};
        if (!live::GetSearchResult(place, &result) || (wanted.has_value() && result.session != *wanted))
            continue;
        *found = result;
        *index = place;
        return true;
    }
    return false;
}

// Runs the query again and again, a few seconds apart, until the condition holds for the wanted session.
template <typename Condition>
bool SearchUntil(const char *what, const std::optional<live::SessionId> &wanted, live::SearchResult *found, size_t *index, Condition condition)
{
    auto end = std::chrono::steady_clock::now() + PAIR_WAIT;
    for (;;) {
        bool isFound = FindInQuery(what, wanted, found, index);
        if (condition(isFound))
            return true;
        if (std::chrono::steady_clock::now() >= end || live::GetSignInState() != live::SignInState::SIGNED_IN)
            return false;
        RunFrames(SEARCH_PERIOD);
    }
}

// One datagram to the host's socket and its answer: the microseconds from the send to the answer, or nothing when the
// send failed or the answer did not come within the limit. answer is what the answer must start with.
std::optional<long long> ExchangeDatagram(network::UdpSocket &socket, network::Endpoint host, std::span<const std::byte> datagram,
                                          std::string_view answer, std::chrono::milliseconds limit)
{
    static std::array<std::byte, 2048> buffer;
    auto start = std::chrono::steady_clock::now();
    if (network::SendTo(socket, host, datagram) != network::Result::SUCCESS)
        return std::nullopt;
    size_t size = 0;
    network::Endpoint from{};
    if (network::ReceiveFrom(socket, buffer, &size, &from, limit) != network::Result::SUCCESS)
        return std::nullopt;
    long long elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    bool answers = size == datagram.size() && size >= answer.size() && std::memcmp(buffer.data(), answer.data(), answer.size()) == 0 &&
                   std::equal(datagram.begin() + static_cast<ptrdiff_t>(answer.size()), datagram.end(), buffer.begin() + answer.size()) &&
                   from.address == host.address && from.port == host.port;
    return answers ? std::optional<long long>(elapsed) : std::nullopt;
}

// Sends the host one of the guest's commands; true when the host answered it.
bool SendCommand(network::UdpSocket &socket, network::Endpoint host, std::string_view command)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        if (ExchangeDatagram(socket, host, std::as_bytes(std::span(command)), command, std::chrono::seconds(3)).has_value())
            return true;
    }
    return false;
}

// The guest finds the host's session, by the query and by its id; false when it does not.
bool FindSession(live::SearchResult *found, live::ConsoleAddress *hostAddress)
{
    status::Begin("the guest's search");
    live::ConsoleAddress namedHost{};
    live::SessionId namedSession{};
    bool isNamed = ReadHostFile(&namedHost, &namedSession);
    std::optional<live::SessionId> wanted = isNamed ? std::optional<live::SessionId>(namedSession) : std::nullopt;
    Check(live::GetSearchReplyBytes(10, std::array{live::AttributeKind::TEXT, live::AttributeKind::INTEGER, live::AttributeKind::BLOB}) <= reply.size(),
          "the reply buffer holds ten sessions with the title's three attributes", "%u bytes needed, %u there",
          static_cast<unsigned>(live::GetSearchReplyBytes(10, std::array{live::AttributeKind::TEXT, live::AttributeKind::INTEGER, live::AttributeKind::BLOB})),
          static_cast<unsigned>(reply.size()));
    size_t index = 0;
    bool isFound = SearchUntil("the first search", wanted, found, &index, [](bool sessionFound) {
        return sessionFound;
    });
    Check(isFound, "a search finds the host's session", "%u results, session %s", static_cast<unsigned>(live::GetSearchResultCount()),
          isFound ? FormatHex(found->session.bytes).c_str() : "not among them");
    if (!isFound)
        return false;
    PrintResult("the first search", index, *found);
    std::optional<uint64_t> skill = ReadSkill(index, *found);
    Check(found->slots.publicOpen == CREATED_SLOTS.publicOpen && found->slots.publicFilled == CREATED_SLOTS.publicFilled && skill == CREATED_SKILL,
          "with the slots and the attribute the host gave it", "%u open and %u filled public slots, skill %lld",
          static_cast<unsigned>(found->slots.publicOpen), static_cast<unsigned>(found->slots.publicFilled),
          skill.has_value() ? static_cast<long long>(*skill) : -1LL);
    Check(found->key.bytes != std::array<uint8_t, 16>{} && (found->session.bytes[0] & 0xE0) == 0x80, "an online session's id, and a key", "id %s",
          FormatHex(found->session.bytes).c_str());

    bool searched = RunSearch("the find by id", live::StartFindSession(found->session, std::span(reply).first(live::MIN_SEARCH_REPLY_BYTES)));
    live::SearchResult byId{};
    bool same = searched && live::GetSearchResultCount() == 1 && live::GetSearchResult(0, &byId) && byId.session == found->session &&
                byId.key.bytes == found->key.bytes;
    Check(same, "a search by the session's id finds it alone, with the same key", "%u results", static_cast<unsigned>(live::GetSearchResultCount()));
    // An id of the same kind that no session has.
    live::SessionId unknown = found->session;
    for (size_t place = 1; place < unknown.bytes.size(); place++)
        unknown.bytes[place] = static_cast<uint8_t>(~unknown.bytes[place]);
    bool asked = RunSearch("the find by an unknown id", live::StartFindSession(unknown, std::span(reply).first(live::MIN_SEARCH_REPLY_BYTES)));
    Check(asked && live::GetSearchResultCount() == 0, "a search by an id no session has succeeds and finds nothing", "%s, service code 0x%08X, %u results",
          live::DescribeResult(live::GetSearchRequestResult()), static_cast<unsigned>(live::GetServiceCode()),
          static_cast<unsigned>(live::GetSearchResultCount()));

    *hostAddress = found->host;
    Info("the host's console address in the search's result %s", FormatHex(found->host.bytes).c_str());
    if (isNamed) {
        *hostAddress = namedHost;
        Info("the test run names the host's console address instead: %s", FormatHex(namedHost.bytes).c_str());
    }
    return true;
}

// The connection's quality: it needs nothing but the result's address, id and key.
void MeasureHost(const live::SearchResult &found, const live::ConsoleAddress &hostAddress)
{
    status::Begin("the connection's quality");
    live::QualityTarget target{hostAddress, found.session, found.key};
    live::QualityOptions options;
    options.probes = 4;
    uint32_t lookup = 0;
    live::Result started = live::StartQualityLookup({&target, 1}, options, &lookup);
    Check(started == live::Result::SUCCESS && lookup != 0, "a quality lookup of the host starts", "%s, 4 probes, lookup %u", live::DescribeResult(started),
          static_cast<unsigned>(lookup));
    if (started != live::Result::SUCCESS)
        return;
    live::Event done{};
    bool came = WaitForEvent(live::EventKind::QUALITY_LOOKUP_DONE, std::chrono::seconds(20), &done);
    live::QualityInfo info{};
    bool known = live::GetQualityInfo(lookup, 0, &info);
    Check(came && done.lookup == lookup && live::GetQualityPendingCount(lookup) == 0, "Live says when the lookup is done", "event %s, %u hosts pending",
          came ? "came" : "did not come", static_cast<unsigned>(live::GetQualityPendingCount(lookup)));
    // Four pairs and the request for the host's data go out when nothing is lost; a pair that is lost costs one more.
    Check(known && info.done && info.contacted && !info.disabled && info.probesAnswered == options.probes && info.probesSent >= options.probes + 1,
          "the host answered the quality probes",
          "%u pairs answered of %u probes sent (pairs and the data request), round trip %u ms least and %u ms median, %u bits/s up, %u bits/s down",
          static_cast<unsigned>(info.probesAnswered),
          static_cast<unsigned>(info.probesSent), static_cast<unsigned>(info.minimumRoundTripMilliseconds),
          static_cast<unsigned>(info.medianRoundTripMilliseconds), static_cast<unsigned>(info.upstreamBitsPerSecond),
          static_cast<unsigned>(info.downstreamBitsPerSecond));
    std::string_view data(reinterpret_cast<const char *>(info.data.data()), info.data.size());
    Check(known && data == LISTENER_DATA, "and sent its listener's data", "%u bytes \"%.*s\"", static_cast<unsigned>(data.size()),
          static_cast<int>(data.size()), data.data());
    live::ReleaseQualityLookup(lookup);
    Check(!live::GetQualityInfo(lookup, 0, &info), "a released lookup is gone", "lookup %u", static_cast<unsigned>(lookup));
}

// Datagrams to the host's secure address: the ones that start the key exchange and wait for it, then one at a time,
// then the largest and one too long.
bool ExchangeDatagrams(network::UdpSocket &socket, network::Endpoint hostSocket)
{
    status::Begin("datagrams to the host");
    auto exchangeStart = std::chrono::steady_clock::now();
    int sent = 0;
    for (int number = 0; number < QUEUED_DATAGRAMS; number++) {
        char text[16];
        int length = std::snprintf(text, sizeof(text), "ping %d", number);
        network::Result taken = network::SendTo(socket, hostSocket, std::as_bytes(std::span(text, static_cast<size_t>(length))));
        sent += taken == network::Result::SUCCESS ? 1 : 0;
    }
    live::ConnectStatus pending = live::GetConnectStatus(hostSocket.address);
    Check(sent == QUEUED_DATAGRAMS && pending != live::ConnectStatus::IDLE && pending != live::ConnectStatus::LOST,
          "datagrams sent to the secure address before any exchange are taken and start it", "%d of %d taken, the console is %s", sent, QUEUED_DATAGRAMS,
          live::DescribeConnectStatus(pending));
    int answered = 0;
    bool inOrder = true;
    long long firstAnswer = 0;
    std::array<std::byte, 64> buffer;
    for (int number = 0; number < QUEUED_DATAGRAMS; number++) {
        size_t size = 0;
        network::Endpoint from{};
        if (network::ReceiveFrom(socket, buffer, &size, &from, std::chrono::seconds(12)) != network::Result::SUCCESS)
            break;
        if (number == 0)
            firstAnswer = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - exchangeStart).count();
        char wanted[16];
        int length = std::snprintf(wanted, sizeof(wanted), "pong %d", number);
        inOrder = inOrder && size == static_cast<size_t>(length) && std::memcmp(buffer.data(), wanted, size) == 0 && from.address == hostSocket.address &&
                  from.port == TITLE_PORT;
        answered++;
    }
    Check(answered == QUEUED_DATAGRAMS && inOrder, "the host's socket answers the datagrams that waited, in their order, from its secure address",
          "%d answers, the first %lld ms after the first send", answered, firstAnswer);
    live::Event connected{};
    bool told = WaitForEvent(live::EventKind::CONSOLE_CONNECTED, std::chrono::seconds(2), &connected);
    live::ConnectStatus connection = live::GetConnectStatus(hostSocket.address);
    Check(connection == live::ConnectStatus::CONNECTED && told && connected.console == hostSocket.address,
          "the key exchange with the host completes, and Live says that the console is connected", "%s, the event names %s",
          live::DescribeConnectStatus(connection), told ? network::FormatAddress(connected.console).c_str() : "nothing");
    PrintKeyExchanges("the guest, connected");
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Check(diagnostics.lastKeyExchange == live::KeyExchangeOutcome::ACCEPTED && diagnostics.keyExchangesReceived >= 1,
          "the diagnostics name the host's answer as accepted", "%u messages, the last \"%s\"", static_cast<unsigned>(diagnostics.keyExchangesReceived),
          live::DescribeKeyExchangeOutcome(diagnostics.lastKeyExchange));
    if (connection != live::ConnectStatus::CONNECTED)
        return false;

    std::vector<long long> roundTrips;
    for (int number = 0; number < TIMED_DATAGRAMS; number++) {
        char text[16];
        int length = std::snprintf(text, sizeof(text), "ping t%d", number);
        std::optional<long long> elapsed =
            ExchangeDatagram(socket, hostSocket, std::as_bytes(std::span(text, static_cast<size_t>(length))), "pong", std::chrono::seconds(2));
        if (elapsed.has_value())
            roundTrips.push_back(*elapsed);
    }
    std::sort(roundTrips.begin(), roundTrips.end());
    Check(roundTrips.size() == static_cast<size_t>(TIMED_DATAGRAMS), "each datagram over the connection is answered", "%u of %d",
          static_cast<unsigned>(roundTrips.size()), TIMED_DATAGRAMS);
    if (!roundTrips.empty()) {
        Info("datagram round trip between the two sockets: %lld us least, %lld us median, %lld us most, of %u", roundTrips.front(),
             roundTrips[roundTrips.size() / 2], roundTrips.back(), static_cast<unsigned>(roundTrips.size()));
    }

    // The size of one datagram: 1304 bytes travel, one more is refused, by this API and by the standard one.
    static std::array<std::byte, live::MAX_DATAGRAM_BYTES + 1> large;
    for (size_t index = 0; index < large.size(); index++)
        large[index] = static_cast<std::byte>(index * 7 + 3);
    std::memcpy(large.data(), "ping", 4);
    std::optional<long long> full = ExchangeDatagram(socket, hostSocket, std::span(large).first(live::MAX_DATAGRAM_BYTES), "pong", std::chrono::seconds(2));
    network::Result tooLong = network::SendTo(socket, hostSocket, large);
    int standard = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(STREAM_PORT);
    std::memcpy(&address.sin_addr, hostSocket.address.octets.data(), hostSocket.address.octets.size());
    ssize_t standardFull = sendto(standard, large.data(), live::MAX_DATAGRAM_BYTES, 0, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
    ssize_t standardTooLong = sendto(standard, large.data(), large.size(), 0, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
    int standardError = errno;
    close(standard);
    Check(full.has_value(), "a datagram of 1304 bytes travels and comes back whole", "%lld us", full.has_value() ? *full : -1);
    Check(tooLong == network::Result::INVALID_ARGUMENT, "one of 1305 bytes is refused", "%s", network::DescribeResult(tooLong));
    Check(standardFull == static_cast<ssize_t>(live::MAX_DATAGRAM_BYTES) && standardTooLong == -1 && standardError == EMSGSIZE,
          "the standard sendto takes 1304 bytes and refuses 1305 as too long for a message", "%d, then %d with error %d", static_cast<int>(standardFull),
          static_cast<int>(standardTooLong), standardError);
    return true;
}

// A connection to the host's listener: a stream there and back; a second one stays open in held.
void ExchangeStream(network::Endpoint hostListener, network::TcpConnection *held)
{
    status::Begin("a connection to the host");
    static std::array<std::byte, STREAM_BYTES> outgoing;
    static std::array<std::byte, STREAM_BYTES> incoming;
    for (size_t index = 0; index < outgoing.size(); index++)
        outgoing[index] = static_cast<std::byte>(index * 31 + index / 256);
    network::TcpConnection stream;
    network::Endpoint peer{};
    network::Result written = network::Result::FAILED;
    size_t echoed = 0;
    auto start = std::chrono::steady_clock::now();
    network::Result connected = network::Connect(stream, hostListener, std::chrono::seconds(10));
    long long connectTime = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    long long streamTime = 0;
    if (connected == network::Result::SUCCESS) {
        static_cast<void>(network::GetPeer(stream, &peer));
        start = std::chrono::steady_clock::now();
        written = network::Send(stream, outgoing, nullptr, std::chrono::seconds(10));
        while (written == network::Result::SUCCESS && echoed < incoming.size()) {
            size_t count = 0;
            if (network::Receive(stream, std::span(incoming).subspan(echoed), &count, std::chrono::seconds(10)) != network::Result::SUCCESS)
                break;
            echoed += count;
        }
        streamTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        network::Close(stream);
    }
    bool same = std::equal(incoming.begin(), incoming.begin() + static_cast<ptrdiff_t>(echoed), outgoing.begin());
    Check(connected == network::Result::SUCCESS && peer.address == hostListener.address && peer.port == STREAM_PORT,
          "a connection to the host's listener at its secure address opens", "%s after %lld us, peer %s port %u", network::DescribeResult(connected),
          connectTime, network::FormatAddress(peer.address).c_str(), static_cast<unsigned>(peer.port));
    Check(written == network::Result::SUCCESS && echoed == STREAM_BYTES && same, "a stream of 20 000 bytes reaches the host and comes back unchanged",
          "%s, %u bytes back after %lld ms", network::DescribeResult(written), static_cast<unsigned>(echoed), streamTime);
    size_t heldEchoed = 0;
    network::Result heldConnected = network::Connect(*held, hostListener, std::chrono::seconds(10));
    if (heldConnected == network::Result::SUCCESS && network::Send(*held, "hold") == network::Result::SUCCESS) {
        std::array<std::byte, 16> answer;
        static_cast<void>(network::Receive(*held, answer, &heldEchoed, std::chrono::seconds(5)));
    }
    Check(heldConnected == network::Result::SUCCESS && heldEchoed == 4, "a second connection opens and carries data", "%s, %u bytes back",
          network::DescribeResult(heldConnected), static_cast<unsigned>(heldEchoed));
}

// --- What the standard socket functions answer over a secure address

sockaddr_in MakeSocketAddress(network::Ipv4Address address, uint16_t port)
{
    sockaddr_in socketAddress{};
    socketAddress.sin_family = AF_INET;
    socketAddress.sin_port = htons(port);
    std::memcpy(&socketAddress.sin_addr, address.octets.data(), address.octets.size());
    return socketAddress;
}

int ConnectSocket(int socket, network::Ipv4Address address, uint16_t port)
{
    sockaddr_in socketAddress = MakeSocketAddress(address, port);
    return connect(socket, reinterpret_cast<const sockaddr *>(&socketAddress), sizeof(socketAddress));
}

long long CountMilliseconds(std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since).count();
}

// A socket's own name: its address as one number and its port, or the error of getsockname.
struct SocketName {
    int error = 0;
    uint32_t address = 0;
    uint16_t port = 0;
    int family = 0;
};

SocketName ReadSocketName(int socket)
{
    SocketName name;
    sockaddr_in own{};
    socklen_t length = sizeof(own);
    if (getsockname(socket, reinterpret_cast<sockaddr *>(&own), &length) != 0) {
        name.error = errno;
        return name;
    }
    name.address = own.sin_addr.s_addr;
    name.port = ntohs(own.sin_port);
    name.family = own.sin_family;
    return name;
}

// The host's ports that nothing listens on, and a socket's own name.
void CheckClosedPorts(network::Ipv4Address host)
{
    status::Begin("ports of the host without a socket");
    int stream = ::socket(AF_INET, SOCK_STREAM, 0);
    auto start = std::chrono::steady_clock::now();
    int refused = ConnectSocket(stream, host, CLOSED_STREAM_PORT);
    int refusedError = errno;
    long long refusedTime = CountMilliseconds(start);
    close(stream);
    Check(refused == -1 && refusedError == ECONNREFUSED && refusedTime < 3000, "a connection to a port without a listener is refused by the host's reset",
          "%d, error %d after %lld ms", refused, refusedError, refusedTime);

    int datagrams = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in closedPort = MakeSocketAddress(host, CLOSED_DATAGRAM_PORT);
    ssize_t first = sendto(datagrams, "nobody", 6, 0, reinterpret_cast<const sockaddr *>(&closedPort), sizeof(closedPort));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    ssize_t second = sendto(datagrams, "nobody", 6, 0, reinterpret_cast<const sockaddr *>(&closedPort), sizeof(closedPort));
    int pending = -1;
    socklen_t pendingLength = sizeof(pending);
    static_cast<void>(getsockopt(datagrams, SOL_SOCKET, SO_ERROR, &pending, &pendingLength));
    char answer[16];
    ssize_t answered = recv(datagrams, answer, sizeof(answer), MSG_DONTWAIT);
    close(datagrams);
    Check(first == 6 && second == 6 && pending == 0 && answered == -1, "datagrams to a port without a socket are dropped without an answer or an error",
          "sends %d and %d, pending error %d, received %d", static_cast<int>(first), static_cast<int>(second), pending, static_cast<int>(answered));

    status::Begin("a socket's own name");
    int unbound = ::socket(AF_INET, SOCK_STREAM, 0);
    SocketName unboundName = ReadSocketName(unbound);
    close(unbound);
    // The console's own stack answers this with an invalid-argument error; here the standard function's answer stands.
    Check(unboundName.error == 0 && unboundName.address == 0 && unboundName.port == 0, "a socket that was never bound has no address and no port",
          "error %d, address %08X, port %u", unboundName.error, static_cast<unsigned>(unboundName.address), static_cast<unsigned>(unboundName.port));
    int bound = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in any = MakeSocketAddress(network::Ipv4Address{}, LOOP_DATAGRAM_PORT);
    int bindResult = bind(bound, reinterpret_cast<const sockaddr *>(&any), sizeof(any));
    SocketName boundName = ReadSocketName(bound);
    close(bound);
    Check(bindResult == 0 && boundName.error == 0 && boundName.family == AF_INET && boundName.address == 0 && boundName.port == LOOP_DATAGRAM_PORT,
          "a bound socket's name is its port, at no particular address", "error %d, address %08X, port %u", boundName.error,
          static_cast<unsigned>(boundName.address), static_cast<unsigned>(boundName.port));
    int connected = ::socket(AF_INET, SOCK_STREAM, 0);
    int connectResult = ConnectSocket(connected, host, STREAM_PORT);
    SocketName connectedName = ReadSocketName(connected);
    close(connected);
    Check(connectResult == 0 && connectedName.error == 0 && connectedName.address == 0 && connectedName.port != 0,
          "a socket connected to a secure address has a port of its own, at no particular address", "connect %d, error %d, address %08X, port %u",
          connectResult, connectedName.error, static_cast<unsigned>(connectedName.address), static_cast<unsigned>(connectedName.port));
}

// A stream whose other end never reads: the send buffer fills, and a send that waits its whole time-out for room ends
// as timed out. The connection is returned open, with its buffer full.
int FillUnreadStream(network::Ipv4Address host)
{
    status::Begin("a send that finds no room");
    int stream = ::socket(AF_INET, SOCK_STREAM, 0);
    int connected = ConnectSocket(stream, host, UNREAD_PORT);
    timeval timeout{};
    timeout.tv_sec = 1;
    int timeoutSet = setsockopt(stream, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    static std::array<char, 4096> block{};
    size_t queued = 0;
    ssize_t last = 0;
    int lastError = 0;
    long long lastTime = 0;
    auto filling = std::chrono::steady_clock::now();
    while (connected == 0 && CountMilliseconds(filling) < 60000) {
        auto start = std::chrono::steady_clock::now();
        last = send(stream, block.data(), block.size(), 0);
        lastError = errno;
        lastTime = CountMilliseconds(start);
        if (last < 0)
            break;
        queued += static_cast<size_t>(last);
    }
    Check(connected == 0 && timeoutSet == 0 && queued > 0, "a connection to a listener that never accepts opens and takes data until its buffers are full",
          "connect %d, %u bytes taken in %lld ms", connected, static_cast<unsigned>(queued), CountMilliseconds(filling));
    Check(last == -1 && lastError == ETIMEDOUT && lastTime >= 900 && lastTime < 3000,
          "a waiting send whose buffer stays full for the send time-out ends as timed out", "%d, error %d after %lld ms", static_cast<int>(last),
          lastError, lastTime);
    ssize_t unwaited = send(stream, block.data(), block.size(), MSG_DONTWAIT);
    int unwaitedError = errno;
    Check(unwaited == -1 && unwaitedError == EWOULDBLOCK, "a send that does not wait would block", "%d, error %d", static_cast<int>(unwaited),
          unwaitedError);

    // A waiting receive whose time-out runs out is timed out on a socket connected to a secure address, a stream or a
    // datagram socket, and leaves the socket as it was; a datagram socket that is connected to nothing would block.
    int receiveTimeoutSet = setsockopt(stream, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    char byte = 0;
    auto waiting = std::chrono::steady_clock::now();
    ssize_t received = recv(stream, &byte, 1, 0);
    int receivedError = errno;
    long long receivedTime = CountMilliseconds(waiting);
    Check(receiveTimeoutSet == 0 && received == -1 && receivedError == ETIMEDOUT && receivedTime >= 900 && receivedTime < 3000,
          "a waiting receive on a stream that gets nothing for the receive time-out ends as timed out", "%d, error %d after %lld ms",
          static_cast<int>(received), receivedError, receivedTime);
    int streamError = -1;
    socklen_t errorLength = sizeof(streamError);
    int errorRead = getsockopt(stream, SOL_SOCKET, SO_ERROR, &streamError, &errorLength);
    ssize_t afterTimeout = send(stream, block.data(), block.size(), MSG_DONTWAIT);
    int afterTimeoutError = errno;
    Check(errorRead == 0 && streamError == 0 && afterTimeout == -1 && afterTimeoutError == EWOULDBLOCK,
          "the stream is as it was after the time-out: no error is stored, and a send that does not wait would block",
          "SO_ERROR %d, send %d with error %d", streamError, static_cast<int>(afterTimeout), afterTimeoutError);
    int datagrams = ::socket(AF_INET, SOCK_DGRAM, 0);
    int datagramsConnected = ConnectSocket(datagrams, host, UNREAD_PORT);
    static_cast<void>(setsockopt(datagrams, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    waiting = std::chrono::steady_clock::now();
    received = recv(datagrams, &byte, 1, 0);
    receivedError = errno;
    receivedTime = CountMilliseconds(waiting);
    close(datagrams);
    Check(datagramsConnected == 0 && received == -1 && receivedError == ETIMEDOUT && receivedTime >= 900 && receivedTime < 3000,
          "a waiting receive on a datagram socket connected to a secure address ends as timed out", "connect %d, %d, error %d after %lld ms",
          datagramsConnected, static_cast<int>(received), receivedError, receivedTime);
    int unconnected = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in any = MakeSocketAddress(network::Ipv4Address{}, 0);
    int bound = bind(unconnected, reinterpret_cast<const sockaddr *>(&any), sizeof(any));
    static_cast<void>(setsockopt(unconnected, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)));
    received = recv(unconnected, &byte, 1, 0);
    receivedError = errno;
    close(unconnected);
    Check(bound == 0 && received == -1 && receivedError == EWOULDBLOCK, "a waiting receive on a datagram socket connected to nothing would block",
          "bind %d, %d, error %d", bound, static_cast<int>(received), receivedError);
    return stream;
}

// What a console sends to itself stays on the console: to 127.0.0.1, which is also the console's own address in a
// session, and to its own network address.
void CheckOwnAddresses(const live::SearchResult &found)
{
    status::Begin("the console's own addresses");
    constexpr network::Ipv4Address LOOPBACK{{127, 0, 0, 1}};
    network::Ipv4Address own{};
    live::Result translated = live::GetSecureAddress(live::GetOwnConsoleAddress(), found.session, &own);
    Check(translated == live::Result::SUCCESS && own == LOOPBACK, "the console's own address in a session is 127.0.0.1", "%s, %s",
          live::DescribeResult(translated), network::FormatAddress(own).c_str());
    network::Ipv4Address local = network::GetAddresses().address;
    int receiver = ::socket(AF_INET, SOCK_DGRAM, 0);
    int sender = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in any = MakeSocketAddress(network::Ipv4Address{}, LOOP_DATAGRAM_PORT);
    int bound = bind(receiver, reinterpret_cast<const sockaddr *>(&any), sizeof(any));
    timeval wait{};
    wait.tv_sec = 2;
    static_cast<void>(setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait)));
    for (network::Ipv4Address target : {LOOPBACK, local}) {
        sockaddr_in to = MakeSocketAddress(target, LOOP_DATAGRAM_PORT);
        ssize_t sent = sendto(sender, "to myself", 9, 0, reinterpret_cast<const sockaddr *>(&to), sizeof(to));
        char text[16] = {};
        sockaddr_in from{};
        socklen_t fromLength = sizeof(from);
        ssize_t received = recvfrom(receiver, text, sizeof(text), 0, reinterpret_cast<sockaddr *>(&from), &fromLength);
        network::Ipv4Address source{};
        std::memcpy(source.octets.data(), &from.sin_addr, source.octets.size());
        Check(bound == 0 && sent == 9 && received == 9 && std::memcmp(text, "to myself", 9) == 0 && source == target,
              target == LOOPBACK ? "a datagram to 127.0.0.1 arrives on the console itself, from 127.0.0.1"
                                 : "a datagram to the console's own network address arrives on the console itself, from that address",
              "to %s: sent %d, received %d from %s", network::FormatAddress(target).c_str(), static_cast<int>(sent), static_cast<int>(received),
              network::FormatAddress(source).c_str());
    }
    close(sender);
    close(receiver);

    network::TcpListener listener;
    network::Result listening = network::Listen(listener, LOOP_STREAM_PORT);
    for (network::Ipv4Address target : {LOOPBACK, local}) {
        network::TcpConnection outgoing;
        network::TcpConnection incoming;
        network::Endpoint peer{};
        network::Result connected = network::Connect(outgoing, network::Endpoint{target, LOOP_STREAM_PORT}, std::chrono::seconds(5));
        network::Result accepted = network::Accept(listener, incoming, &peer, std::chrono::seconds(5));
        std::array<std::byte, 16> text{};
        size_t received = 0;
        network::Result sent = connected == network::Result::SUCCESS ? network::Send(outgoing, "loop") : network::Result::FAILED;
        if (accepted == network::Result::SUCCESS)
            static_cast<void>(network::Receive(incoming, text, &received, std::chrono::seconds(5)));
        Check(listening == network::Result::SUCCESS && connected == network::Result::SUCCESS && accepted == network::Result::SUCCESS &&
                  sent == network::Result::SUCCESS && received == 4 && peer.address == target,
              target == LOOPBACK ? "a connection to 127.0.0.1 reaches the console's own listener, from 127.0.0.1"
                                 : "a connection to the console's own network address reaches its own listener, from that address",
              "to %s: %s, %s, %u bytes from %s", network::FormatAddress(target).c_str(), network::DescribeResult(connected),
              network::DescribeResult(accepted), static_cast<unsigned>(received), network::FormatAddress(peer.address).c_str());
    }
}

// A console address that no console has: the host's, with another Ethernet address and a public port nothing answers
// at. Its key exchange gets no answer.
live::ConsoleAddress MakeSilentConsole(const live::ConsoleAddress &hostAddress, uint8_t number)
{
    // A console address: its own IPv4 address, its public address and port, its Ethernet address, its identification.
    constexpr size_t PUBLIC_PORT_OFFSET = 8;
    constexpr size_t ETHERNET_OFFSET = 10;
    constexpr size_t IDENTIFICATION_OFFSET = 16;
    live::ConsoleAddress silent = hostAddress;
    silent.bytes[PUBLIC_PORT_OFFSET] = 0;
    silent.bytes[PUBLIC_PORT_OFFSET + 1] = number;
    silent.bytes[ETHERNET_OFFSET + 5] ^= number;
    silent.bytes[IDENTIFICATION_OFFSET] ^= number;
    return silent;
}

// Connections to a console that never answers the key exchange: the exchange is given up after ten seconds, which
// refuses the connection that waited for it; from then on the address has no route, and a connect says so at once.
void CheckSilentConsole(const live::SearchResult &found, const live::ConsoleAddress &hostAddress)
{
    status::Begin("a console that does not answer");
    network::Ipv4Address first{};
    network::Ipv4Address second{};
    live::Result firstTranslated = live::GetSecureAddress(MakeSilentConsole(hostAddress, 1), found.session, &first);
    live::Result secondTranslated = live::GetSecureAddress(MakeSilentConsole(hostAddress, 2), found.session, &second);
    Check(firstTranslated == live::Result::SUCCESS && secondTranslated == live::Result::SUCCESS && first != second,
          "two consoles that do not exist get secure addresses", "%s, %s", network::FormatAddress(first).c_str(),
          network::FormatAddress(second).c_str());
    events.clear();

    // A connect that does not wait, to the second; then one that waits, to the first, on a thread of its own while
    // the title steps Live.
    int unwaited = ::socket(AF_INET, SOCK_STREAM, 0);
    static_cast<void>(fcntl(unwaited, F_SETFL, O_NONBLOCK));
    auto start = std::chrono::steady_clock::now();
    int started = ConnectSocket(unwaited, second, STREAM_PORT);
    int startedError = errno;
    Check(started == -1 && startedError == EINPROGRESS, "a connect that does not wait is under way at once", "%d, error %d", started, startedError);
    int waited = ::socket(AF_INET, SOCK_STREAM, 0);
    std::atomic<bool> isDone{false};
    int refused = 0;
    int refusedError = 0;
    long long refusedTime = 0;
    std::thread connector([&]() {
        refused = ConnectSocket(waited, first, STREAM_PORT);
        refusedError = errno;
        refusedTime = CountMilliseconds(start);
        isDone.store(true);
    });
    static_cast<void>(WaitFor(std::chrono::seconds(30), [&isDone] {
        return isDone.load();
    }));
    connector.join();
    Check(refused == -1 && refusedError == ECONNREFUSED && refusedTime >= 9000 && refusedTime < 13000,
          "a waiting connect is refused when the key exchange is given up, ten seconds after it began", "%d, error %d after %lld ms", refused,
          refusedError, refusedTime);
    pollfd waiting{unwaited, POLLOUT, 0};
    int polled = poll(&waiting, 1, 5000);
    int pending = 0;
    socklen_t pendingLength = sizeof(pending);
    static_cast<void>(getsockopt(unwaited, SOL_SOCKET, SO_ERROR, &pending, &pendingLength));
    Check(polled == 1 && pending == ECONNREFUSED, "the connect that did not wait ends as refused as well", "poll %d, pending error %d after %lld ms",
          polled, pending, CountMilliseconds(start));
    close(unwaited);
    RunFrames(std::chrono::milliseconds(500));
    Check(live::GetConnectStatus(first) == live::ConnectStatus::LOST && CountEvents(live::EventKind::CONSOLE_LOST) == 2,
          "Live says that both consoles are lost", "%s, %u events", live::DescribeConnectStatus(live::GetConnectStatus(first)),
          static_cast<unsigned>(CountEvents(live::EventKind::CONSOLE_LOST)));

    // The address is lost now: there is no route to it.
    start = std::chrono::steady_clock::now();
    int again = ConnectSocket(waited, first, STREAM_PORT);
    int againError = errno;
    long long againTime = CountMilliseconds(start);
    close(waited);
    Check(again == -1 && againError == EHOSTUNREACH && againTime < 500, "a stream socket's connect to a lost address has no route, at once",
          "%d, error %d after %lld ms", again, againError, againTime);
    int datagrams = ::socket(AF_INET, SOCK_DGRAM, 0);
    start = std::chrono::steady_clock::now();
    int datagramConnect = ConnectSocket(datagrams, first, TITLE_PORT);
    int datagramError = errno;
    long long datagramTime = CountMilliseconds(start);
    sockaddr_in lost = MakeSocketAddress(first, TITLE_PORT);
    ssize_t sent = sendto(datagrams, "late", 4, 0, reinterpret_cast<const sockaddr *>(&lost), sizeof(lost));
    int sentError = errno;
    close(datagrams);
    Check(datagramConnect == -1 && datagramError == EHOSTUNREACH && datagramTime < 500, "and so has a datagram socket's", "%d, error %d after %lld ms",
          datagramConnect, datagramError, datagramTime);
    Check(sent == -1 && sentError == EHOSTUNREACH, "a datagram sent to it has no route", "%d, error %d", static_cast<int>(sent), sentError);
    network::TcpConnection connection;
    network::Result unreachable = network::Connect(connection, network::Endpoint{first, STREAM_PORT}, std::chrono::seconds(5));
    Check(unreachable == network::Result::UNREACHABLE, "XODK's own Connect answers the same", "%s", network::DescribeResult(unreachable));
    live::Result released = live::ReleaseSecureAddress(first);
    live::Result releasedSecond = live::ReleaseSecureAddress(second);
    Check(released == live::Result::SUCCESS && releasedSecond == live::Result::SUCCESS, "the guest gives both addresses back", "%s, %s",
          live::DescribeResult(released), live::DescribeResult(releasedSecond));
    events.clear();
}

// The host's update and delete, each asked for by a datagram and seen in a search.
void WatchSession(network::UdpSocket &socket, network::Endpoint hostSocket, const live::SearchResult &found)
{
    status::Begin("the session's update and delete");
    Check(SendCommand(socket, hostSocket, COMMAND_UPDATE), "the guest asks the host to update its session", "a datagram the host answers");
    live::SearchResult updated{};
    size_t index = 0;
    bool seen = SearchUntil("the search after the update", found.session, &updated, &index, [&updated, &index](bool sessionFound) {
        return sessionFound && updated.slots.publicOpen == UPDATED_SLOTS.publicOpen && ReadSkill(index, updated) == UPDATED_SKILL;
    });
    std::optional<uint64_t> skill = ReadSkill(index, updated);
    Check(seen && updated.slots.publicFilled == UPDATED_SLOTS.publicFilled, "a search shows the session's new slots and its changed attribute",
          "%u open and %u filled public slots, skill %lld", static_cast<unsigned>(updated.slots.publicOpen), static_cast<unsigned>(updated.slots.publicFilled),
          skill.has_value() ? static_cast<long long>(*skill) : -1LL);
    if (seen)
        PrintResult("the search after the update", index, updated);

    Check(SendCommand(socket, hostSocket, COMMAND_DELETE), "the guest asks the host to delete its session", "a datagram the host answers");
    bool gone = SearchUntil("the search after the delete", found.session, &updated, &index, [](bool sessionFound) {
        return !sessionFound && live::GetSearchRequestResult() == live::Result::SUCCESS;
    });
    Check(gone, "after the delete a search no longer finds the session", "%u results", static_cast<unsigned>(live::GetSearchResultCount()));
    live::ConnectStatus connection = live::GetConnectStatus(hostSocket.address);
    Check(connection == live::ConnectStatus::CONNECTED, "the guest stays connected to the host of a deleted session", "%s",
          live::DescribeConnectStatus(connection));
}

// The host leaves: Live says that the console is lost, and the sockets see it. unread is the stream whose buffer is
// full.
void WatchHostLeave(network::UdpSocket &socket, network::Endpoint hostSocket, network::Endpoint hostListener, network::TcpConnection *held, int unread)
{
    status::Begin("the host leaves");
    events.clear();
    // Bytes the host sends back on the open connection stay unread until the host is gone.
    network::Result unreadSent = network::Send(*held, "unread");
    std::this_thread::sleep_for(std::chrono::seconds(1));
    Check(unreadSent == network::Result::SUCCESS, "the guest leaves six bytes of the open connection unread", "%s", network::DescribeResult(unreadSent));
    Check(SendCommand(socket, hostSocket, COMMAND_LEAVE), "the guest asks the host to leave", "a datagram the host answers");
    live::Event lost{};
    bool told = WaitForEvent(live::EventKind::CONSOLE_LOST, std::chrono::seconds(30), &lost);
    live::ConnectStatus connection = live::GetConnectStatus(hostSocket.address);
    Check(told && lost.console == hostSocket.address && connection == live::ConnectStatus::LOST, "Live says that the host's console is lost",
          "event %s for %s, the console is %s", told ? "came" : "did not come", told ? network::FormatAddress(lost.console).c_str() : "nothing",
          live::DescribeConnectStatus(connection));
    // The datagrams the host sent before it left are still the socket's, from the address that is lost now.
    int kept = 0;
    bool keptRight = true;
    for (int number = 0; number < KEPT_DATAGRAMS; number++) {
        std::array<std::byte, 16> datagram;
        size_t size = 0;
        network::Endpoint from{};
        if (network::ReceiveFrom(socket, datagram, &size, &from, std::chrono::seconds(2)) != network::Result::SUCCESS)
            break;
        char wanted[16];
        int length = std::snprintf(wanted, sizeof(wanted), "kept %d", number);
        keptRight = keptRight && size == static_cast<size_t>(length) && std::memcmp(datagram.data(), wanted, size) == 0 &&
                    from.address == hostSocket.address;
        kept++;
    }
    Check(kept == KEPT_DATAGRAMS && keptRight, "the datagrams that arrived before the console was lost are still read, from its address",
          "%d of %d", kept, KEPT_DATAGRAMS);

    // The stream with the full buffer was reset with the console: its sends say so, each of them.
    char byte = 'x';
    ssize_t resetSend = send(unread, &byte, 1, 0);
    int resetError = errno;
    ssize_t secondSend = send(unread, &byte, 1, 0);
    int secondError = errno;
    close(unread);
    Check(resetSend == -1 && resetError == ECONNRESET && secondSend == -1 && secondError == ECONNRESET,
          "each send on a stream that the lost console reset ends as reset", "%d, error %d; then %d, error %d", static_cast<int>(resetSend),
          resetError, static_cast<int>(secondSend), secondError);

    network::Result late = network::SendTo(socket, hostSocket, std::as_bytes(std::span("late", 4)));
    std::array<std::byte, 16> answer;
    size_t count = 0;
    network::Result heldEnd = network::Receive(*held, answer, &count, std::chrono::seconds(3));
    Info("the first receive on the open connection after the reset: %s, %u bytes", network::DescribeResult(heldEnd), static_cast<unsigned>(count));
    if (heldEnd == network::Result::SUCCESS)
        heldEnd = network::Receive(*held, answer, &count, std::chrono::seconds(3));
    network::TcpConnection another;
    auto start = std::chrono::steady_clock::now();
    network::Result again = network::Connect(another, hostListener, std::chrono::seconds(5));
    long long againTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    network::Close(*held);
    Check(late == network::Result::UNREACHABLE, "a datagram to the lost console's address has no route", "%s", network::DescribeResult(late));
    Check(heldEnd == network::Result::CONNECTION_RESET, "the connection that was open to it is reset", "%s", network::DescribeResult(heldEnd));
    Check(again == network::Result::UNREACHABLE && againTime < 500, "a new connection to that address has no route, at once", "%s after %lld ms",
          network::DescribeResult(again), againTime);
    live::ConsoleAddress console{};
    live::SessionId session{};
    live::Result behind = live::GetConsoleAddress(hostSocket.address, &console, &session);
    Check(behind == live::Result::INVALID_ARGUMENT, "the lost address stands for no console any more", "%s", live::DescribeResult(behind));
    live::Result released = live::ReleaseSecureAddress(hostSocket.address);
    Check(released == live::Result::SUCCESS, "the guest gives the address back", "%s", live::DescribeResult(released));
}

void RunRole(live::UserId user)
{
    static_cast<void>(user);
    live::SearchResult found{};
    live::ConsoleAddress hostAddress{};
    if (!FindSession(&found, &hostAddress))
        return;
#if defined(LIVE_SESSIONS_NO_LOOKUP)
    Info("no quality lookup in this build: the key exchange is the first thing the consoles send each other");
#else
    MeasureHost(found, hostAddress);
#endif

    status::Begin("the host's secure address");
    live::Result registered = live::RegisterSessionKey(found.session, found.key);
    network::Ipv4Address host{};
    live::Result translated = live::GetSecureAddress(hostAddress, found.session, &host);
    Check(registered == live::Result::SUCCESS && translated == live::Result::SUCCESS && host.octets[0] == 0,
          "the guest registers the key and gets the host's secure address", "%s, %s, %s", live::DescribeResult(registered),
          live::DescribeResult(translated), network::FormatAddress(host).c_str());
    live::ConnectStatus idle = live::GetConnectStatus(host);
    Check(idle == live::ConnectStatus::IDLE, "nothing was sent for it", "%s", live::DescribeConnectStatus(idle));
    live::ConsoleAddress behind{};
    live::SessionId behindSession{};
    live::Result known = live::GetConsoleAddress(host, &behind, &behindSession);
    Check(known == live::Result::SUCCESS && behind == hostAddress && behindSession == found.session, "the address stands for the host in its session",
          "%s", live::DescribeResult(known));
    if (translated != live::Result::SUCCESS)
        return;
    network::Endpoint hostSocket{host, TITLE_PORT};
    network::Endpoint hostListener{host, STREAM_PORT};
    network::UdpSocket socket;
    network::Result bound = network::Bind(socket, TITLE_PORT);
    Check(bound == network::Result::SUCCESS, "the guest opens a datagram socket", "%s, port %u", network::DescribeResult(bound),
          static_cast<unsigned>(TITLE_PORT));
    events.clear();
    if (bound != network::Result::SUCCESS || !ExchangeDatagrams(socket, hostSocket))
        return;
    network::TcpConnection held;
    ExchangeStream(hostListener, &held);
    CheckClosedPorts(host);
    int unread = FillUnreadStream(host);
    CheckOwnAddresses(found);
    CheckSilentConsole(found, hostAddress);
    WatchSession(socket, hostSocket, found);
    WatchHostLeave(socket, hostSocket, hostListener, &held, unread);
    network::Close(socket);
    live::Result unregistered = live::UnregisterSessionKey(found.session);
    Check(unregistered == live::Result::SUCCESS, "the guest unregisters the session's key", "%s", live::DescribeResult(unregistered));
    CheckKeyExchangesAtEnd("the guest at its end");
    xodk::debug::output::PrintState();
}

#endif

void TestSessions()
{
    live::SetLogLevel(live::LogLevel::STATES);
    if (!StartNetwork())
        return;
    status::Begin("the sign-in");
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    Check(count > 0 && !stored[0].requiresPasscode, "the console's hard disk holds an account without a pass code", "%u accounts",
          static_cast<unsigned>(count));
    if (count == 0 || stored[0].requiresPasscode)
        return;
    if (!SignIn(stored[0].id, "the first sign-in"))
        return;
    events.clear();
    RunRole(stored[0].id);

    status::Begin("the end");
    live::SignOut();
    RunFrames(std::chrono::milliseconds(500));
    live::Shutdown();
    Check(live::Update() == live::SignInState::SIGNED_OUT, "after the shutdown Live is signed out", "%s", DescribeState(live::GetSignInState()));
}

}  // namespace

int main()
{
    status::Start("live_sessions", 0);
    if (LIVE_SESSIONS_STATE_LINES > 0)
        xodk::debug::output::StartStateLines(LIVE_SESSIONS_STATE_LINES);
    TestSessions();
    xodk::debug::output::StopStateLines();
    std::printf("live_sessions: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
