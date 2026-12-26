// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The sign-in test: a sign-in of the console, with the first user account stored on its hard disk when there is one,
// to the online service whose DNS server the build names (ONLINE_LOGON_DNS), through the console's own datagrams, name look-ups, clock and stored records
// (online/logon/logon.h). It prints a line for every step the sign-in takes, how it ended (the result, the service's
// code, the detail code and the Kerberos error), what the gateway said about the console and each packet the gateway
// sends on the association, then signs out. With a user signed in and the presence service granted it also tells the
// presence service that the user is there (online/presence/presence.h), prints the request's course and the reply, and
// publishes a state for the user in the sign-in's pulses until the gateway confirms it. Each check prints PASS or FAIL to the debug output ("online_logon: PASS
// ...") and the run ends with "online_logon: done, N passed, M failed".
//
// A sign-in writes to the console: the machine account's configuration sector, the ticket cache files and, when a
// server says the clock is off, the clock. Here all three are kept in memory, so the console is as it was afterwards
// and every run asks for a machine account again; a build with ONLINE_LOGON_REAL_WRITES=yes writes them as a title's
// sign-in does. The service must know the console: ONLINE_LOGON_PRINT_IDENTITY=yes prints what it is to be told.
//
// The other build options (the Makefile has them all): ONLINE_LOGON_SERVICES, the services asked for;
// ONLINE_LOGON_SIGN_INS, how many sign-ins follow one another, each key exchange with new random values and each after
// the first from the stored machine account and the cached tickets; ONLINE_LOGON_SKIP_CACHE, new tickets every time;
// ONLINE_LOGON_CLOCK_OFFSET, a wrong clock for the server to correct; ONLINE_LOGON_WATCHED_PACKETS, how many answered
// pulses the last sign-in waits for; ONLINE_LOGON_ROLE, one of two consoles whose users are friends; and with a role
// ONLINE_LOGON_PEER, the two consoles talking to each other through ordinary sockets and secure addresses, with the
// sessions' datagrams handled on the network's thread (online/sessions/console_stack.h).

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <charconv>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <xodk.hpp>

#include "online/byte_fields.h"
#include "online/logon/logon.h"
#include "online/matchmaking/matchmaking.h"
#include "online/presence/friends.h"
#include "online/presence/presence.h"
#include "online/services/services.h"
#include "network/stack_thread.h"
#include "online/sessions/console_stack.h"
#include "online/sessions/quality.h"
#include "online/statistics/statistics.h"
#include "test_status.hpp"

namespace status = tests::status;
namespace network = xodk::network;
namespace keys = xodk::online::keys;
namespace gateway = xodk::online::gateway;
namespace logon = xodk::online::logon;
namespace matchmaking = xodk::online::matchmaking;
namespace peering = xodk::online::sessions;
namespace presence = xodk::online::presence;
namespace services = xodk::online::services;
namespace statistics = xodk::online::statistics;
namespace ticket_cache = xodk::online::ticket_cache;

namespace {

int passed = 0;
int failed = 0;

void Check(bool good, const char *check, const char *format, ...) __attribute__((format(printf, 3, 4)));

void Check(bool good, const char *check, const char *format, ...)
{
    char detail[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    if (good)
        passed++;
    else
        failed++;
    status::Report(good ? status::Verdict::PASS : status::Verdict::FAIL, "online_logon: %s %s (%s)\n", good ? "PASS" : "FAIL", check, detail);
}

void Info(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Info(const char *format, ...)
{
    char text[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    status::Report(status::Verdict::INFO, "online_logon: INFO %s\n", text);
}

std::string FormatHex(std::span<const std::byte> bytes)
{
    static constexpr char DIGITS[] = "0123456789abcdef";
    std::string text;
    for (std::byte value : bytes) {
        text += DIGITS[std::to_integer<unsigned>(value) >> 4];
        text += DIGITS[std::to_integer<unsigned>(value) & 0xF];
    }
    return text;
}

std::string FormatAddress(const logon::IPv4Address &address)
{
    network::Ipv4Address converted;
    std::memcpy(converted.octets.data(), address.data(), address.size());
    return network::FormatAddress(converted);
}

// --- The console with its writes kept in memory

// The console's stored records, with a configuration sector that was written kept here and read back from here, so
// that the hard disk stays as it was.
class MemorySectorConsole final : public keys::ConsoleAccess {
public:
    explicit MemorySectorConsole(keys::ConsoleAccess &console) : console(console) {}

    keys::ConsoleIdentity ReadIdentity() override
    {
        return console.ReadIdentity();
    }

    keys::TitleIdentity ReadTitleIdentity() override
    {
        return console.ReadTitleIdentity();
    }

    bool ReadSector(uint32_t sectorIndex, std::span<std::byte, keys::SECTOR_BYTES> sector) override
    {
        if (sectorIndex < written.size() && written[sectorIndex].has_value()) {
            std::memcpy(sector.data(), written[sectorIndex]->data(), keys::SECTOR_BYTES);
            return true;
        }
        return console.ReadSector(sectorIndex, sector);
    }

    bool WriteSector(uint32_t sectorIndex, std::span<const std::byte, keys::SECTOR_BYTES> sector) override
    {
        if (sectorIndex >= written.size())
            return false;
        written[sectorIndex].emplace();
        std::memcpy(written[sectorIndex]->data(), sector.data(), keys::SECTOR_BYTES);
        writeCount++;
        return true;
    }

    [[nodiscard]] int GetWriteCount() const
    {
        return writeCount;
    }

private:
    keys::ConsoleAccess &console;
    std::array<std::optional<std::array<std::byte, keys::SECTOR_BYTES>>, keys::CONFIGURATION_SECTOR_COUNT> written;
    int writeCount = 0;
};

// The console's clock and random source, with a time a server sets kept as an offset from the console's clock, which
// stays as it was.
class OffsetClockEnvironment final : public logon::Environment {
public:
    // The clock starts offsetSeconds from the console's: a wrong clock, for the server to correct.
    explicit OffsetClockEnvironment(int64_t offsetSeconds) : offset(offsetSeconds * 10'000'000) {}

    uint64_t GetSystemTime() override
    {
        return console.GetSystemTime() + static_cast<uint64_t>(offset);
    }

    void SetSystemTime(uint64_t fileTime) override
    {
        offset = static_cast<int64_t>(fileTime - console.GetSystemTime());
        setCount++;
    }

    void FillRandom(std::span<std::byte> bytes) override
    {
        console.FillRandom(bytes);
    }

    uint64_t GetMicroseconds() override
    {
        return console.GetMicroseconds();
    }

    [[nodiscard]] int GetSetCount() const
    {
        return setCount;
    }

    [[nodiscard]] int64_t GetOffsetSeconds() const
    {
        return offset / 10'000'000;
    }

private:
    logon::ConsoleEnvironment console;
    int64_t offset;  // in FILETIME units
    int setCount = 0;
};

// --- The sign-in

// How long the whole sign-in may take before the test gives up on it: the sign-in's own limit and a margin.
constexpr std::chrono::seconds SIGN_IN_LIMIT{100};
// The packets from the gateway that end the watch of the association, and how long the watch waits for each.
constexpr int WATCHED_PACKETS = ONLINE_LOGON_WATCHED_PACKETS;
constexpr std::chrono::seconds WATCH_LIMIT{60 * WATCHED_PACKETS};
// How often the sign-in is stepped: a title steps it once a frame.
constexpr std::chrono::milliseconds STEP_PERIOD{10};

// The network's lock, held by the title's thread while the network's thread works on the sign-in and its clients too
// (a run with the peer option): around everything but the title's sleeps and its waits on sockets. Empty otherwise.
std::optional<network::StackLock> stepLock;

// Gives the lock up for its scope, when the title holds it: for a sleep and for a socket call that waits.
class WithoutStepLock {
public:
    WithoutStepLock() : held(stepLock.has_value())
    {
        stepLock.reset();
    }

    ~WithoutStepLock()
    {
        if (held)
            stepLock.emplace();
    }

    WithoutStepLock(const WithoutStepLock &) = delete;
    WithoutStepLock &operator=(const WithoutStepLock &) = delete;

private:
    bool held;
};

// The pause between two steps.
void SleepStep()
{
    WithoutStepLock unlocked;
    std::this_thread::sleep_for(STEP_PERIOD);
}

// The services the build names, and those of the steps the build turns on.
constexpr uint32_t SERVICE_IDS[] = {
    ONLINE_LOGON_SERVICES,
#if defined(ONLINE_LOGON_MATCHMAKING)
    logon::SERVICE_MATCHMAKING,
#endif
#if defined(ONLINE_LOGON_STATISTICS)
    logon::SERVICE_STATISTICS,
#endif
};

// True in a run of two consoles: only the packets and pulses that carry something are printed, so that the log keeps
// up with a run of minutes.
bool quietLog = false;

// What the request loops of the matchmaking and statistics steps step besides their own client: in a run of two
// consoles, the presence client and the friends list.
void (*extraStep)(logon::Milliseconds now) = nullptr;

// Counts and prints the packets the gateway sends on the association, and hands each on.
class PacketLog final : public logon::PacketHandler {
public:
    void HandlePacket(const gateway::OpenedPacket &packet) override
    {
        count++;
        const gateway::PacketContent &content = packet.content;
        bool carriesNothing = content.transport == gateway::Transport::TCP || content.data.size() <= 8;
        if (quietLog && carriesNothing) {
            if (next != nullptr)
                next->HandlePacket(packet);
            return;
        }
        if (content.transport == gateway::Transport::TCP) {
            Info("packet %d from the gateway: type %u, sequence number %u, TCP port %u to %u, flags 0x%02X, sequence %u, acknowledgement %u, "
                 "window %u, %u bytes",
                 count, static_cast<unsigned>(packet.packetType), static_cast<unsigned>(packet.sequenceNumber), static_cast<unsigned>(content.sourcePort),
                 static_cast<unsigned>(content.destinationPort), static_cast<unsigned>(content.tcp.flags), static_cast<unsigned>(content.tcp.sequenceNumber),
                 static_cast<unsigned>(content.tcp.acknowledgementNumber), static_cast<unsigned>(content.tcp.window),
                 static_cast<unsigned>(content.data.size()));
        } else {
            unsigned messageType = 0;
            if (content.data.size() >= 2)
                messageType = std::to_integer<unsigned>(content.data[0]) | std::to_integer<unsigned>(content.data[1]) << 8;
            Info("packet %d from the gateway: type %u, sequence number %u, %u bytes of data, message 0x%04X: %s", count,
                 static_cast<unsigned>(packet.packetType), static_cast<unsigned>(packet.sequenceNumber), static_cast<unsigned>(content.data.size()),
                 messageType, FormatHex(content.data.first(std::min<size_t>(content.data.size(), 96))).c_str());
            if (messageType == gateway::MESSAGE_PULSE_REPLY && content.data.size() >= 8) {
                unsigned processed = 0;
                for (size_t index = 0; index < 4; index++)
                    processed |= std::to_integer<unsigned>(content.data[4 + index]) << (8 * index);
                Info("pulse reply in the gateway's packet %u names %u as processed, %u bytes after that number",
                     static_cast<unsigned>(packet.sequenceNumber), processed, static_cast<unsigned>(content.data.size() - 8));
            }
        }
        if (next != nullptr)
            next->HandlePacket(packet);
    }

    // Who gets each packet after it was printed; null for nobody.
    void SetNext(logon::PacketHandler *handler)
    {
        next = handler;
    }

    [[nodiscard]] int GetCount() const
    {
        return count;
    }

private:
    int count = 0;
    logon::PacketHandler *next = nullptr;
};

// Prints each pulse the sign-in sends with the sequence number of the protected packet that carries it, and builds it:
// the next source's pulse, or without one a pulse that acknowledges nothing and carries no state.
class PulseLog final : public logon::PulseSource {
public:
    bool HasPendingPulse() override
    {
        return next != nullptr && next->HasPendingPulse();
    }

    gateway::Result BuildPulse(uint32_t sequenceNumber, std::span<std::byte> output, size_t *size) override
    {
        gateway::Result built = next != nullptr ? next->BuildPulse(sequenceNumber, output, size) : gateway::BuildPresencePulse(0, {}, output, size);
        if (built == gateway::Result::SUCCESS && !(quietLog && *size <= 8)) {
            Info("pulse in the console's packet %u: %s", static_cast<unsigned>(sequenceNumber),
                 FormatHex(output.first(*size).subspan(gateway::MESSAGE_HEADER_BYTES)).c_str());
        }
        return built;
    }

    void SetNext(logon::PulseSource *source)
    {
        next = source;
    }

private:
    logon::PulseSource *next = nullptr;
};

logon::Milliseconds GetStepTime()
{
    return std::chrono::duration_cast<logon::Milliseconds>(std::chrono::steady_clock::now().time_since_epoch());
}

// One line with where the sign-in is, for each change of its phase or result.
void PrintProgress(const logon::Logon &session)
{
    Info("phase \"%s\", result \"%s\", %u datagrams to the Kerberos servers, %u to the gateway", logon::DescribePhase(session.GetPhase()),
         logon::DescribeResult(session.GetResult()), static_cast<unsigned>(session.GetKerberosDatagramCount()),
         static_cast<unsigned>(session.GetGatewayDatagramCount()));
}

// What the console signs in as. The keys are printed only by a build that asks for them.
void PrintIdentity(const keys::ConsoleIdentity &identity, const keys::TitleIdentity &title, logon::Transport &transport)
{
    Info("console: %s, serial number %s, online key %s", identity.developmentKit ? "development kit" : "retail",
         identity.hasSerialNumber ? "readable" : "unreadable", identity.hasOnlineKey ? "readable" : "unreadable");
    Info("title: id 0x%08X, version %u, region 0x%08X, environment \"%s\"", static_cast<unsigned>(title.titleId),
         static_cast<unsigned>(title.titleVersion), static_cast<unsigned>(title.gameRegion), title.environmentTag.data());
#if defined(ONLINE_LOGON_PRINT_IDENTITY)
    std::string serialNumber(identity.serialNumber.data(), identity.serialNumber.size());
    keys::AccountKey onlineKey = keys::UnwrapOnlineKey(identity.storedOnlineKey, identity.hardDiskKey);
    Info("identity: serial number %s", serialNumber.c_str());
    Info("identity: hard-disk key %s", FormatHex(identity.hardDiskKey).c_str());
    Info("identity: online key as stored %s", FormatHex(identity.storedOnlineKey).c_str());
    Info("identity: online key in the clear %s", FormatHex(onlineKey).c_str());
    Info("identity: Ethernet address %s", FormatHex(transport.GetEthernetAddress()).c_str());
#else
    static_cast<void>(transport);
#endif
}

const char *DescribeServiceState(logon::ServiceState state)
{
    switch (state) {
    case logon::ServiceState::NOT_REQUESTED:
        return "not requested";
    case logon::ServiceState::GRANTED:
        return "granted";
    case logon::ServiceState::REFUSED:
        return "refused";
    case logon::ServiceState::NOT_ANSWERED:
        return "not answered";
    }
    return "unknown";
}

void PrintOutcome(const logon::Logon &session)
{
    Info("result \"%s\", service code 0x%08X, detail code 0x%08X, Kerberos error %d", logon::DescribeResult(session.GetResult()),
         static_cast<unsigned>(session.GetServiceCode()), static_cast<unsigned>(session.GetDetailCode()), static_cast<int>(session.GetServerErrorCode()));
    for (const logon::ServiceInfo &service : session.GetServices()) {
        Info("service %u: %s, code 0x%08X, port %u, gateway %s%s", static_cast<unsigned>(service.serviceId), DescribeServiceState(service.state),
             static_cast<unsigned>(service.code), static_cast<unsigned>(service.port), FormatAddress(service.gatewayAddress).c_str(),
             service.reachable ? ", reachable" : "");
    }
}

// Steps the sign-in until it is established or has ended, printing each change.
logon::Result RunSignIn(logon::Logon *session)
{
    logon::Phase phase = session->GetPhase();
    logon::Result result = session->GetResult();
    uint32_t datagrams = 0;
    PrintProgress(*session);
    auto limit = std::chrono::steady_clock::now() + SIGN_IN_LIMIT;
    while (result == logon::Result::RUNNING && std::chrono::steady_clock::now() < limit) {
        result = session->Update(GetStepTime());
        uint32_t sent = session->GetKerberosDatagramCount() + session->GetGatewayDatagramCount();
        if (session->GetPhase() != phase || sent != datagrams) {
            phase = session->GetPhase();
            datagrams = sent;
            PrintProgress(*session);
        }
        SleepStep();
    }
    return result;
}

// Keeps the established sign-in alive until the gateway has sent WATCHED_PACKETS packets, which it does in answer to
// the console's pulses, or the association ends.
void WatchAssociation(logon::Logon *session, const PacketLog &packets)
{
    const gateway::ConsoleDescription &console = session->GetConsoleDescription();
    Info("the gateway sees the console at %s port %u, pulse period %u s, loss time-out %u s, identification %s",
         FormatAddress(console.publicAddress).c_str(), static_cast<unsigned>(console.publicPort), static_cast<unsigned>(console.pulsePeriodSeconds),
         static_cast<unsigned>(console.lossTimeoutSeconds), FormatHex(console.identification).c_str());
    Info("secure address %s, NAT type \"%s\", bandwidth word 0x%08X", FormatHex(session->GetSecureAddress()).c_str(),
         logon::DescribeNATType(session->GetNATType()), static_cast<unsigned>(session->GetBandwidthLimit()));
    uint32_t sent = session->GetGatewayDatagramCount();
    int seen = packets.GetCount();
    logon::Result result = logon::Result::ESTABLISHED;
    auto limit = std::chrono::steady_clock::now() + WATCH_LIMIT;
    while (result == logon::Result::ESTABLISHED && packets.GetCount() - seen < WATCHED_PACKETS && std::chrono::steady_clock::now() < limit) {
        result = session->Update(GetStepTime());
        if (session->GetGatewayDatagramCount() != sent) {
            sent = session->GetGatewayDatagramCount();
            Info("datagram %u to the gateway", static_cast<unsigned>(sent));
        }
        SleepStep();
    }
    Check(result == logon::Result::ESTABLISHED, "the association stays established", "%s", logon::DescribeResult(result));
    Check(packets.GetCount() - seen >= WATCHED_PACKETS, "the gateway answers the console's pulses", "%d packets opened, %u datagrams sent",
          packets.GetCount() - seen, static_cast<unsigned>(sent));
}

// --- The presence service

// How long the alive request may take: the request's own limit and a margin.
constexpr std::chrono::seconds ALIVE_LIMIT{40};
// How long the gateway may take to confirm a user's state: a few pulse periods.
constexpr std::chrono::seconds STATE_LIMIT{30};

// The lines of bytes a reply's body is printed in.
constexpr size_t DUMP_LINE_BYTES = 64;
constexpr size_t DUMP_LIMIT_BYTES = 1024;

void PrintBytes(const char *what, std::span<const std::byte> bytes)
{
    size_t shown = std::min(bytes.size(), DUMP_LIMIT_BYTES);
    for (size_t offset = 0; offset < shown; offset += DUMP_LINE_BYTES)
        Info("%s at 0x%03X: %s", what, static_cast<unsigned>(offset), FormatHex(bytes.subspan(offset, std::min(DUMP_LINE_BYTES, shown - offset))).c_str());
    if (shown < bytes.size())
        Info("%s: %u more bytes not shown", what, static_cast<unsigned>(bytes.size() - shown));
}

// One frame of the sign-in and the services on it.
void StepServices(logon::Logon *session, services::ServiceTransport *transport, presence::Presence *client)
{
    logon::Milliseconds now = GetStepTime();
    transport->Update(now);
    static_cast<void>(session->Update(now));
    static_cast<void>(client->Update(now));
    SleepStep();
}

// How the alive request ended: the connection, the reply's status, headers and body.
void PrintAliveCall(const presence::Presence &client)
{
    const services::Call &call = client.GetCall();
    const services::Connection &connection = call.GetConnection();
    const services::ReplyHead &head = call.GetReplyHead();
    Info("alive request: \"%s\", connection \"%s\", %u segments sent, %u of them repeats", services::DescribeCallResult(call.GetResult()),
         services::DescribeConnectionState(connection.GetState()), static_cast<unsigned>(connection.GetSegmentCount()),
         static_cast<unsigned>(connection.GetRetransmissionCount()));
    if (call.GetResult() != services::CallResult::COMPLETE)
        return;
    Info("alive reply: status %u, content length %s%u, X-Err %s%08X, X-Delay %s%u, X-DelayFlags %s%X, %u bytes of body",
         static_cast<unsigned>(head.status), head.hasContentLength ? "" : "absent ", static_cast<unsigned>(head.contentLength),
         head.hasServiceCode ? "" : "absent ", static_cast<unsigned>(head.serviceCode), head.hasDelay ? "" : "absent ",
         static_cast<unsigned>(head.delayMilliseconds), head.hasDelayFlags ? "" : "absent ", static_cast<unsigned>(head.delayFlags),
         static_cast<unsigned>(call.GetReplyBody().size()));
    PrintBytes("alive reply body", call.GetReplyBody());
}

#if defined(ONLINE_LOGON_FRIENDS)

// --- The friends list

// How long the list is watched before and after the user's changes: a few pulses of the sign-in.
constexpr std::chrono::seconds FRIENDS_WATCH{12};
constexpr std::chrono::seconds FRIENDS_CHANGE_LIMIT{40};
// A user id no service has given out.
constexpr uint64_t INVENTED_USER = 0x0009FFFFFFFFFFF0;

void PrintFriends(const presence::Friends &friends)
{
    Info("friends list: version %u, %u entries, %u muted users; %u dequeues sent, %u failed (last code 0x%08X), %u items applied",
         static_cast<unsigned>(friends.GetListVersion()), static_cast<unsigned>(friends.GetFriends().size()),
         static_cast<unsigned>(friends.GetMutedUsers().size()), static_cast<unsigned>(friends.GetDequeueCount()),
         static_cast<unsigned>(friends.GetFailedDequeueCount()), static_cast<unsigned>(friends.GetLastDequeueCode()),
         static_cast<unsigned>(friends.GetAppliedItemCount()));
    for (const presence::FriendEntry &entry : friends.GetFriends()) {
        Info("friend: \"%s\", id %016llX, state 0x%08X, title 0x%08X, session %s", entry.gamertag.data(), static_cast<unsigned long long>(entry.userId),
             static_cast<unsigned>(entry.state), static_cast<unsigned>(entry.titleId), FormatHex(entry.sessionId).c_str());
    }
    if (friends.GetFailedDequeueCount() > 0)
        PrintBytes("last dequeue reply", friends.GetDequeueCall().GetReplyBody());
}

void StepFriends(logon::Logon *session, services::ServiceTransport *transport, presence::Presence *client, presence::Friends *friends)
{
    logon::Milliseconds now = GetStepTime();
    transport->Update(now);
    static_cast<void>(session->Update(now));
    static_cast<void>(client->Update(now));
    friends->Update(now);
    SleepStep();
}

void WatchFriends(logon::Logon *session, services::ServiceTransport *transport, presence::Presence *client, presence::Friends *friends)
{
    uint32_t dequeues = friends->GetDequeueCount();
    auto limit = std::chrono::steady_clock::now() + FRIENDS_WATCH;
    while (std::chrono::steady_clock::now() < limit && session->GetResult() == logon::Result::ESTABLISHED) {
        StepFriends(session, transport, client, friends);
        if (friends->GetDequeueCount() != dequeues) {
            dequeues = friends->GetDequeueCount();
            Info("dequeue %u sent, queue word 0x%08X", static_cast<unsigned>(dequeues), static_cast<unsigned>(client->GetNotifications(0).GetQueueFlags()));
        }
    }
}

// Steps until a change has ended and prints how the service answered it.
presence::ChangeResult FinishFriendsChange(const char *what, logon::Logon *session, services::ServiceTransport *transport, presence::Presence *client,
                                           presence::Friends *friends)
{
    auto limit = std::chrono::steady_clock::now() + FRIENDS_CHANGE_LIMIT;
    while (friends->GetChangeResult() == presence::ChangeResult::RUNNING && std::chrono::steady_clock::now() < limit)
        StepFriends(session, transport, client, friends);
    const services::Call &call = friends->GetChangeCall();
    const services::ReplyHead &head = call.GetReplyHead();
    Info("%s: \"%s\", code 0x%08X, request \"%s\", status %u, X-Err %s%08X, %u bytes of body", what,
         presence::DescribeChangeResult(friends->GetChangeResult()), static_cast<unsigned>(friends->GetChangeCode()),
         services::DescribeCallResult(call.GetResult()), static_cast<unsigned>(head.status), head.hasServiceCode ? "" : "absent ",
         static_cast<unsigned>(head.serviceCode), static_cast<unsigned>(call.GetReplyBody().size()));
    PrintBytes(what, call.GetReplyBody());
    return friends->GetChangeResult();
}

// Keeps the user's friends list for a while, mutes and unmutes an invented user, sends that user a friend request and
// watches what the service queues for it.
void TestFriends(logon::Logon *session, services::ServiceTransport *transport, presence::Presence *client)
{
    status::Begin("the friends list");
    presence::Friends friends(session, transport, client, 0);
    bool kept = friends.Start();
    Check(kept, "the friends list is kept", "from the alive reply: %u entries", static_cast<unsigned>(friends.GetFriends().size()));
    if (!kept)
        return;
    WatchFriends(session, transport, client, &friends);
    PrintFriends(friends);

    presence::ChangeResult started = friends.MuteUser(INVENTED_USER, GetStepTime());
    presence::ChangeResult ended = started == presence::ChangeResult::RUNNING ? FinishFriendsChange("mute", session, transport, client, &friends) : started;
    Check(ended == presence::ChangeResult::DONE, "the service takes a mute", "%s, code 0x%08X", presence::DescribeChangeResult(ended),
          static_cast<unsigned>(friends.GetChangeCode()));
    started = friends.UnmuteUser(INVENTED_USER, GetStepTime());
    ended = started == presence::ChangeResult::RUNNING ? FinishFriendsChange("unmute", session, transport, client, &friends) : started;
    Check(ended == presence::ChangeResult::DONE, "the service takes the end of the mute", "%s, code 0x%08X", presence::DescribeChangeResult(ended),
          static_cast<unsigned>(friends.GetChangeCode()));
    started = friends.RequestFriend(INVENTED_USER, GetStepTime());
    ended = started == presence::ChangeResult::RUNNING ? FinishFriendsChange("friend request", session, transport, client, &friends) : started;
    Check(ended == presence::ChangeResult::DONE, "the service takes a friend request", "%s, code 0x%08X", presence::DescribeChangeResult(ended),
          static_cast<unsigned>(friends.GetChangeCode()));

    WatchFriends(session, transport, client, &friends);
    PrintFriends(friends);
    Check(friends.GetFailedDequeueCount() == 0, "no dequeue failed", "%u sent, %u failed, last code 0x%08X", static_cast<unsigned>(friends.GetDequeueCount()),
          static_cast<unsigned>(friends.GetFailedDequeueCount()), static_cast<unsigned>(friends.GetLastDequeueCode()));
    started = friends.RemoveFriend(INVENTED_USER, GetStepTime());
    ended = started == presence::ChangeResult::RUNNING ? FinishFriendsChange("removal", session, transport, client, &friends) : started;
    Check(ended == presence::ChangeResult::DONE, "the service takes the request's withdrawal", "%s, code 0x%08X", presence::DescribeChangeResult(ended),
          static_cast<unsigned>(friends.GetChangeCode()));
    friends.Stop();
}

#endif

// Tells the presence service that the user on port 0 is there, prints what comes back, publishes a state for the user
// and waits for the gateway to confirm it, then stops the client. The sign-in is left established when the service
// took the user.
[[maybe_unused]] void TestPresence(logon::Logon *session, logon::Environment *environment, services::ServiceTransport *transportPointer,
                                   PulseLog *pulses)
{
    status::Begin("the presence service");
    logon::ServiceInfo service = session->GetService(logon::SERVICE_PRESENCE);
    Check(service.state == logon::ServiceState::GRANTED && service.reachable, "the presence service is behind the sign-in's gateway", "%s, port %u",
          DescribeServiceState(service.state), static_cast<unsigned>(service.port));
    if (service.state != logon::ServiceState::GRANTED || !service.reachable)
        return;
    services::ServiceTransport &transport = *transportPointer;
    presence::Presence client(session, &transport, environment);
    // The pulses are the client's, and each is printed with the number of its packet.
    pulses->SetNext(&client);
    session->SetPulseSource(pulses);

    Info("the console's session for this sign-in: id %s", FormatHex(client.GetConsoleSessionId()).c_str());
    presence::Result started = client.Start(GetStepTime());
    Check(started == presence::Result::RUNNING, "the alive request starts", "%s", presence::DescribeResult(started));
    uint32_t segments = 0;
    services::ConnectionState state = services::ConnectionState::IDLE;
    auto limit = std::chrono::steady_clock::now() + ALIVE_LIMIT;
    while (client.GetResult() == presence::Result::RUNNING && std::chrono::steady_clock::now() < limit) {
        StepServices(session, &transport, &client);
        const services::Connection &connection = client.GetCall().GetConnection();
        if (connection.GetSegmentCount() != segments || connection.GetState() != state) {
            segments = connection.GetSegmentCount();
            state = connection.GetState();
            Info("alive request: connection \"%s\", %u segments sent, %u datagrams to the gateway, %u of them protected packets",
                 services::DescribeConnectionState(state), static_cast<unsigned>(segments), static_cast<unsigned>(session->GetGatewayDatagramCount()),
                 static_cast<unsigned>(session->GetSentPacketCount()));
        }
    }
    PrintAliveCall(client);
    Check(client.GetCallResult() == services::CallResult::COMPLETE, "the presence service replies to the alive request", "%s",
          services::DescribeCallResult(client.GetCallResult()));
    Check(client.GetResult() == presence::Result::ALIVE, "the presence service knows the user", "%s, code 0x%08X, sign-in code 0x%08X",
          presence::DescribeResult(client.GetResult()), static_cast<unsigned>(client.GetCode()), static_cast<unsigned>(session->GetServiceCode()));
    const presence::UserPresence &user = client.GetUser(0);
    Check(user.answered && static_cast<int32_t>(user.code) >= 0, "the reply has the user's record", "id %016llX, %s, code 0x%08X",
          static_cast<unsigned long long>(user.userId), user.answered ? "answered" : "not answered", static_cast<unsigned>(user.code));
    Info("user: friends list version %u with %u entries, mute list version %u with %u entries", static_cast<unsigned>(user.friendsVersion),
         static_cast<unsigned>(user.friendCount), static_cast<unsigned>(user.muteVersion), static_cast<unsigned>(user.mutedUserCount));
    for (const presence::Friend &entry : client.GetFriends(0)) {
        Info("friend: \"%s\", id %016llX, status %u", entry.gamertag.data(), static_cast<unsigned long long>(entry.userId),
             static_cast<unsigned>(entry.status));
    }
    for (uint64_t muted : client.GetMutedUsers(0))
        Info("muted user: id %016llX", static_cast<unsigned long long>(muted));

    // A state for the user travels in the sign-in's pulses until the gateway's reply confirms it.
    if (session->GetResult() == logon::Result::ESTABLISHED) {
        static constexpr std::array<std::byte, 4> TITLE_DATA = {std::byte{'X'}, std::byte{'O'}, std::byte{'D'}, std::byte{'K'}};
        uint32_t replies = client.GetPulseReplyCount();
        bool set = client.SetUserState(0, presence::STATE_ONLINE | presence::STATE_PLAYING, presence::SessionId{}, TITLE_DATA);
        Check(set, "the user's state is set", "online and playing, 4 bytes of title data");
        limit = std::chrono::steady_clock::now() + STATE_LIMIT;
        while (set && client.IsStatePending(0) && session->GetResult() == logon::Result::ESTABLISHED && std::chrono::steady_clock::now() < limit)
            StepServices(session, &transport, &client);
        Check(set && !client.IsStatePending(0), "the gateway confirms the user's state",
              "%u pulse replies read, %u dropped as malformed, the last state pulse in packet %u",
              static_cast<unsigned>(client.GetPulseReplyCount() - replies), static_cast<unsigned>(client.GetMalformedPulseReplyCount()),
              static_cast<unsigned>(client.GetStateSequenceNumber()));
        presence::NotificationSet &notifications = client.GetNotifications(0);
        Info("notifications: queue word 0x%08X, invite %s (counter %u)", static_cast<unsigned>(notifications.GetQueueFlags()),
             notifications.HasInvite() ? "waiting" : "none", static_cast<unsigned>(notifications.GetInviteCount()));
    }

#if defined(ONLINE_LOGON_FRIENDS)
    if (client.GetResult() == presence::Result::ALIVE && session->GetResult() == logon::Result::ESTABLISHED)
        TestFriends(session, &transport, &client);
#endif

    client.Stop();
    Check(client.GetResult() == presence::Result::IDLE && !client.HasPendingPulse(), "the presence client stops", "%s",
          presence::DescribeResult(client.GetResult()));
    // The client ends here: the pulses go to their log alone again.
    pulses->SetNext(nullptr);
}

#if defined(ONLINE_LOGON_MATCHMAKING)

// --- The matchmaking service

// How long one request may take: the request's own limit and a margin.
constexpr std::chrono::seconds MATCH_LIMIT{40};

constexpr uint32_t MATCH_ATTRIBUTE_MAP = matchmaking::ATTRIBUTE_STRING | 1;
constexpr uint32_t MATCH_ATTRIBUTE_SKILL = matchmaking::ATTRIBUTE_INTEGER | 2;
constexpr uint32_t MATCH_ATTRIBUTE_RULES = matchmaking::ATTRIBUTE_BLOB | 3;
// The number of the title's query the searches run. The test title has no queries installed on any service.
constexpr uint32_t MATCH_QUERY = 1;
constexpr size_t MATCH_MAXIMUM_RESULTS = 10;

// Steps the sign-in and the request until the request has ended, then prints how: the result, the code, the reply's
// status and size, and the reply's body.
matchmaking::Result FinishMatchRequest(const char *what, logon::Logon *session, services::ServiceTransport *transport, matchmaking::Matchmaking *client)
{
    auto limit = std::chrono::steady_clock::now() + MATCH_LIMIT;
    while (client->GetResult() == matchmaking::Result::RUNNING && std::chrono::steady_clock::now() < limit) {
        logon::Milliseconds now = GetStepTime();
        transport->Update(now);
        static_cast<void>(session->Update(now));
        static_cast<void>(client->Update(now));
        if (extraStep != nullptr)
            extraStep(now);
        SleepStep();
    }
    const services::Call &call = client->GetCall();
    const services::ReplyHead &head = call.GetReplyHead();
    Info("%s: \"%s\", code 0x%08X, request \"%s\", status %u, X-Err %s%08X, %u bytes of body", what, matchmaking::DescribeResult(client->GetResult()),
         static_cast<unsigned>(client->GetCode()), services::DescribeCallResult(call.GetResult()), static_cast<unsigned>(head.status),
         head.hasServiceCode ? "" : "absent ", static_cast<unsigned>(head.serviceCode), static_cast<unsigned>(call.GetReplyBody().size()));
    PrintBytes(what, call.GetReplyBody());
    return client->GetResult();
}

// Prints a search's results and says whether the session with this id is among them; *skill takes that session's
// integer attribute when it has one.
bool PrintMatchResults(const char *what, matchmaking::Matchmaking *client, const matchmaking::SessionId &wanted, uint64_t *skill,
                       matchmaking::Slots *slots = nullptr, matchmaking::SearchResult *wantedResult = nullptr)
{
    bool found = false;
    int count = 0;
    matchmaking::SearchResultReader results = client->GetResults();
    matchmaking::SearchResult result;
    while (results.ReadNext(&result)) {
        count++;
        Info("%s: result %d: session %s, key %s, host %s, slots %u/%u open, %u/%u filled (public/private), %u attributes, %u bytes", what, count,
             FormatHex(result.sessionId).c_str(), FormatHex(result.key).c_str(), FormatHex(result.hostAddress).c_str(),
             static_cast<unsigned>(result.slots.publicOpen), static_cast<unsigned>(result.slots.privateOpen),
             static_cast<unsigned>(result.slots.publicFilled), static_cast<unsigned>(result.slots.privateFilled),
             static_cast<unsigned>(result.attributeCount), static_cast<unsigned>(result.record.size()));
        std::span<const std::byte> address = result.hostAddress;
        Info("%s: result %d: host address: own %u.%u.%u.%u, public %u.%u.%u.%u port %u, Ethernet %s, identification %s", what, count,
             std::to_integer<unsigned>(address[0]), std::to_integer<unsigned>(address[1]), std::to_integer<unsigned>(address[2]),
             std::to_integer<unsigned>(address[3]), std::to_integer<unsigned>(address[4]), std::to_integer<unsigned>(address[5]),
             std::to_integer<unsigned>(address[6]), std::to_integer<unsigned>(address[7]),
             std::to_integer<unsigned>(address[8]) << 8 | std::to_integer<unsigned>(address[9]), FormatHex(address.subspan(10, 6)).c_str(),
             FormatHex(address.subspan(16, 20)).c_str());
        bool isWanted = result.sessionId == wanted;
        found = found || isWanted;
        if (isWanted && slots != nullptr)
            *slots = result.slots;
        if (isWanted && wantedResult != nullptr)
            *wantedResult = result;
        for (size_t index = 0; index < result.attributeCount; index++) {
            matchmaking::ResultAttribute attribute;
            if (!matchmaking::ReadResultAttribute(result, index, &attribute)) {
                // The record's table of attribute offsets follows its 84 fixed bytes.
                size_t entry = 84 + index * 4;
                size_t offset = entry + 4 <= result.record.size() ? xodk::online::ReadLittleEndian<uint32_t>(result.record, entry) : result.record.size();
                std::span<const std::byte> bytes = offset <= result.record.size() ? result.record.subspan(offset) : std::span<const std::byte>();
                Info("%s: result %d: attribute %u cannot be read: at offset %u of the record, first bytes %s", what, count, static_cast<unsigned>(index),
                     static_cast<unsigned>(offset), FormatHex(bytes.first(std::min<size_t>(bytes.size(), 16))).c_str());
                continue;
            }
            if (attribute.type == matchmaking::ATTRIBUTE_INTEGER) {
                Info("%s: result %d: attribute %u: integer %llu", what, count, static_cast<unsigned>(index),
                     static_cast<unsigned long long>(attribute.integer));
                if (isWanted)
                    *skill = attribute.integer;
            } else if (attribute.type == matchmaking::ATTRIBUTE_STRING) {
                Info("%s: result %d: attribute %u: string of %u bytes %s", what, count, static_cast<unsigned>(index),
                     static_cast<unsigned>(attribute.text.size()),
                     FormatHex(std::as_bytes(std::span(attribute.text.data(), attribute.text.size()))).c_str());
            } else if (attribute.type == matchmaking::ATTRIBUTE_BLOB) {
                Info("%s: result %d: attribute %u: blob %s", what, count, static_cast<unsigned>(index), FormatHex(attribute.blob).c_str());
            } else {
                Info("%s: result %d: attribute %u: null", what, count, static_cast<unsigned>(index));
            }
        }
    }
    Info("%s: %d results", what, count);
    return found;
}

// Advertises a session, searches for it, updates it, searches again, deletes it and searches once more.
[[maybe_unused]] void TestMatchmaking(logon::Logon *session, services::ServiceTransport *transport)
{
    status::Begin("the matchmaking service");
    logon::ServiceInfo service = session->GetService(logon::SERVICE_MATCHMAKING);
    Check(service.state == logon::ServiceState::GRANTED && service.reachable, "the matchmaking service is behind the sign-in's gateway", "%s, port %u",
          DescribeServiceState(service.state), static_cast<unsigned>(service.port));
    if (service.state != logon::ServiceState::GRANTED || !service.reachable)
        return;
    static std::array<std::byte, 2048> requestBuffer;
    static std::array<std::byte, 4096> searchReply;
    matchmaking::Matchmaking client(session, transport, requestBuffer);
    Info("NAT type \"%s\"%s", logon::DescribeNATType(session->GetNATType()), session->IsDecidingNATType() ? ", still being decided" : "");

    static constexpr std::array<std::byte, 4> RULES = {std::byte{0xA1}, std::byte{0xA2}, std::byte{0xA3}, std::byte{0xA4}};
    std::array<matchmaking::Attribute, 3> attributes;
    attributes[0].id = MATCH_ATTRIBUTE_MAP;
    attributes[0].text = "XODK test map";
    attributes[1].id = MATCH_ATTRIBUTE_SKILL;
    attributes[1].integer = 40;
    attributes[2].id = MATCH_ATTRIBUTE_RULES;
    attributes[2].blob = RULES;
    matchmaking::Slots slots = {.publicOpen = 7, .privateOpen = 2, .publicFilled = 1, .privateFilled = 0};

    matchmaking::Result started = client.StartCreate(slots, attributes, GetStepTime());
    Check(started == matchmaking::Result::RUNNING, "the session's create starts", "%s", matchmaking::DescribeResult(started));
    matchmaking::Result ended = FinishMatchRequest("create", session, transport, &client);
    matchmaking::SessionInfo created = client.GetSession();
    Check(ended == matchmaking::Result::DONE && created.hasSession, "the service creates the session", "%s, code 0x%08X, session %s, key %s",
          matchmaking::DescribeResult(ended), static_cast<unsigned>(client.GetCode()), FormatHex(created.sessionId).c_str(),
          FormatHex(created.key).c_str());
    if (ended != matchmaking::Result::DONE || !created.hasSession)
        return;

    uint64_t skill = 0;
    started = client.StartSearch(MATCH_QUERY, {}, MATCH_MAXIMUM_RESULTS, searchReply, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("search after create", session, transport, &client) : started;
    bool found = ended == matchmaking::Result::DONE && PrintMatchResults("search after create", &client, created.sessionId, &skill);
    Check(found, "a search finds the session", "%s, code 0x%08X", matchmaking::DescribeResult(ended), static_cast<unsigned>(client.GetCode()));

    started = client.StartFind(created.sessionId, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("search by id", session, transport, &client) : started;
    found = ended == matchmaking::Result::DONE && PrintMatchResults("search by id", &client, created.sessionId, &skill);
    Check(found, "a search by its id finds the session", "%s, code 0x%08X", matchmaking::DescribeResult(ended), static_cast<unsigned>(client.GetCode()));

    attributes[0].changed = false;
    attributes[1].integer = 55;
    attributes[2].changed = false;
    slots.publicOpen = 5;
    slots.publicFilled = 3;
    started = client.StartUpdate(created.sessionId, slots, attributes, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("update", session, transport, &client) : started;
    Check(ended == matchmaking::Result::DONE, "the service updates the session", "%s, code 0x%08X, reply names %s", matchmaking::DescribeResult(ended),
          static_cast<unsigned>(client.GetCode()), client.GetSession().hasSession ? FormatHex(client.GetSession().sessionId).c_str() : "no session");

    skill = 0;
    started = client.StartSearch(MATCH_QUERY, {}, MATCH_MAXIMUM_RESULTS, searchReply, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("search after update", session, transport, &client) : started;
    found = ended == matchmaking::Result::DONE && PrintMatchResults("search after update", &client, created.sessionId, &skill);
    Check(found && skill == 55, "a search finds the session with its changed attribute", "%s, code 0x%08X, integer attribute %llu",
          matchmaking::DescribeResult(ended), static_cast<unsigned>(client.GetCode()), static_cast<unsigned long long>(skill));

    started = client.StartDelete(created.sessionId, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("delete", session, transport, &client) : started;
    Check(ended == matchmaking::Result::DONE, "the service deletes the session", "%s, code 0x%08X", matchmaking::DescribeResult(ended),
          static_cast<unsigned>(client.GetCode()));

    started = client.StartSearch(MATCH_QUERY, {}, MATCH_MAXIMUM_RESULTS, searchReply, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("search after delete", session, transport, &client) : started;
    found = ended == matchmaking::Result::DONE && PrintMatchResults("search after delete", &client, created.sessionId, &skill);
    Check(ended == matchmaking::Result::DONE && !found, "a search no longer finds the session", "%s, code 0x%08X", matchmaking::DescribeResult(ended),
          static_cast<unsigned>(client.GetCode()));
}

#endif

#if defined(ONLINE_LOGON_STATISTICS)

// --- The statistics service

constexpr std::chrono::seconds STATISTICS_LIMIT{40};
// The test title's leaderboard and stats. The test title has no boards installed on any service.
constexpr uint32_t STATISTICS_BOARD = 1;
constexpr uint16_t STATISTICS_KILLS = 1;
constexpr uint16_t STATISTICS_ACCURACY = 2;

// Steps the sign-in and the request until the request has ended, then prints how.
statistics::Result FinishStatisticsRequest(const char *what, logon::Logon *session, services::ServiceTransport *transport, statistics::Statistics *client)
{
    auto limit = std::chrono::steady_clock::now() + STATISTICS_LIMIT;
    while (client->GetResult() == statistics::Result::RUNNING && std::chrono::steady_clock::now() < limit) {
        logon::Milliseconds now = GetStepTime();
        transport->Update(now);
        static_cast<void>(session->Update(now));
        static_cast<void>(client->Update(now));
        if (extraStep != nullptr)
            extraStep(now);
        SleepStep();
    }
    const services::Call &call = client->GetCall();
    const services::ReplyHead &head = call.GetReplyHead();
    Info("%s: \"%s\", code 0x%08X, request \"%s\", status %u, X-Err %s%08X, %u bytes of body%s", what, statistics::DescribeResult(client->GetResult()),
         static_cast<unsigned>(client->GetCode()), services::DescribeCallResult(call.GetResult()), static_cast<unsigned>(head.status),
         head.hasServiceCode ? "" : "absent ", static_cast<unsigned>(head.serviceCode), static_cast<unsigned>(call.GetReplyBody().size()),
         call.IsReplyCut() ? " (cut at the buffer's size)" : "");
    PrintBytes(what, call.GetReplyBody());
    return client->GetResult();
}

void PrintStat(const char *what, const statistics::Stat &stat)
{
    switch (stat.type) {
    case statistics::StatType::NONE:
        Info("%s: stat 0x%04X: none", what, static_cast<unsigned>(stat.id));
        break;
    case statistics::StatType::LONG:
    case statistics::StatType::LONG_LONG:
        Info("%s: stat 0x%04X: %s %lld", what, static_cast<unsigned>(stat.id), stat.type == statistics::StatType::LONG ? "long" : "long long",
             static_cast<long long>(stat.integer));
        break;
    case statistics::StatType::DOUBLE:
        Info("%s: stat 0x%04X: double %f", what, static_cast<unsigned>(stat.id), stat.real);
        break;
    case statistics::StatType::STRING:
        Info("%s: stat 0x%04X: string %s", what, static_cast<unsigned>(stat.id), FormatHex(stat.string).c_str());
        break;
    }
}

// Reads the user's stats and prints them; *kills and *rating take the two the test wrote, when the entry has them.
statistics::Result ReadUserStats(const char *what, logon::Logon *session, services::ServiceTransport *transport, statistics::Statistics *client,
                                 uint64_t userId, bool *hasKills, int64_t *kills, int64_t *rating)
{
    static constexpr std::array<uint16_t, 4> IDS = {STATISTICS_KILLS, STATISTICS_ACCURACY, statistics::STAT_RATING, statistics::STAT_RANK};
    static std::array<statistics::ReadEntry, 1> entries;
    static std::array<std::byte, 1024> reply;
    entries[0] = statistics::ReadEntry{userId, STATISTICS_BOARD, IDS};
    *hasKills = false;
    statistics::Result started = client->StartRead(entries, reply, GetStepTime());
    statistics::Result ended = started == statistics::Result::RUNNING ? FinishStatisticsRequest(what, session, transport, client) : started;
    if (ended != statistics::Result::DONE)
        return ended;
    statistics::ReadReplyReader results = client->GetReadResults();
    size_t index = 0;
    statistics::Stat stat;
    while (results.NextEntry(&index) == statistics::ReplyStep::ITEM) {
        while (results.NextStat(&stat) == statistics::ReplyStep::ITEM) {
            PrintStat(what, stat);
            if (stat.id == STATISTICS_KILLS && stat.type != statistics::StatType::NONE) {
                *hasKills = true;
                *kills = stat.integer;
            }
            if (stat.id == statistics::STAT_RATING && stat.type != statistics::StatType::NONE)
                *rating = stat.integer;
        }
    }
    return ended;
}

// What a read of a board's first page gave.
struct BoardPage {
    statistics::Result ended = statistics::Result::IDLE;
    bool hasUser = false;
    uint32_t boardSize = 0;
    uint32_t entryCount = 0;
    uint32_t statsPerEntry = 0;
    size_t replyBytes = 0;
};

// Reads the first ten entries of the test's board and prints them.
BoardPage ReadBoardPage(const char *what, logon::Logon *session, services::ServiceTransport *transport, statistics::Statistics *client,
                        uint64_t userId)
{
    static constexpr std::array<uint16_t, 2> BOARD_IDS = {STATISTICS_KILLS, statistics::STAT_RANK};
    static std::array<std::byte, 4096> boardReply;
    BoardPage page;
    statistics::PageStart fromTop;
    fromTop.firstRank = 1;
    statistics::Result started = client->StartEnumerate(STATISTICS_BOARD, fromTop, 10, BOARD_IDS, boardReply, GetStepTime());
    page.ended = started == statistics::Result::RUNNING ? FinishStatisticsRequest(what, session, transport, client) : started;
    page.replyBytes = client->GetCall().GetReplyBody().size();
    if (page.ended != statistics::Result::DONE)
        return page;
    statistics::EnumerateReplyReader board = client->GetEnumerateResults();
    if (board.ReadHead(&page.boardSize, &page.entryCount, &page.statsPerEntry) != statistics::ReplyStep::ITEM)
        return page;
    statistics::BoardEntry entry;
    while (board.NextEntry(&entry) == statistics::ReplyStep::ITEM) {
        Info("%s: rank %u, user %016llX, rating %lld, name %s, nickname %s", what, static_cast<unsigned>(entry.rank),
             static_cast<unsigned long long>(entry.userId), static_cast<long long>(entry.rating), FormatHex(entry.name).c_str(),
             FormatHex(entry.nickname).c_str());
        page.hasUser = page.hasUser || entry.userId == userId;
        statistics::Stat stat;
        while (board.NextStat(&stat) == statistics::ReplyStep::ITEM)
            PrintStat(what, stat);
    }
    return page;
}

// Writes stats for the user, reads them back, reads the board's first page, resets the user's entry (and tries
// another user's) and reads both once more.
[[maybe_unused]] void TestStatistics(logon::Logon *session, services::ServiceTransport *transport, uint64_t userId)
{
    status::Begin("the statistics service");
    logon::ServiceInfo service = session->GetService(logon::SERVICE_STATISTICS);
    Check(service.state == logon::ServiceState::GRANTED && service.reachable, "the statistics service is behind the sign-in's gateway", "%s, port %u",
          DescribeServiceState(service.state), static_cast<unsigned>(service.port));
    if (service.state != logon::ServiceState::GRANTED || !service.reachable)
        return;
    static std::array<std::byte, 1024> requestBuffer;
    statistics::Statistics client(session, transport, requestBuffer);

    std::array<statistics::Stat, 3> stats;
    stats[0].id = statistics::STAT_RATING;
    stats[0].type = statistics::StatType::LONG_LONG;
    stats[0].integer = 1500;
    stats[1].id = STATISTICS_KILLS;
    stats[1].type = statistics::StatType::LONG;
    stats[1].integer = 42;
    stats[2].id = STATISTICS_ACCURACY;
    stats[2].type = statistics::StatType::DOUBLE;
    stats[2].real = 0.75;
    std::array<statistics::WriteEntry, 1> entries = {statistics::WriteEntry{userId, STATISTICS_BOARD, stats}};
    statistics::Result started = client.StartWrite(entries, GetStepTime());
    Check(started == statistics::Result::RUNNING, "the write starts", "%s", statistics::DescribeResult(started));
    statistics::Result ended = FinishStatisticsRequest("write", session, transport, &client);
    Check(ended == statistics::Result::DONE, "the service takes the stats", "%s, code 0x%08X", statistics::DescribeResult(ended),
          static_cast<unsigned>(client.GetCode()));

    bool hasKills = false;
    int64_t kills = 0;
    int64_t rating = 0;
    ended = ReadUserStats("read after write", session, transport, &client, userId, &hasKills, &kills, &rating);
    Check(ended == statistics::Result::DONE && hasKills && kills == 42 && rating == 1500, "a read gives the stats back",
          "%s, code 0x%08X, stat 1 %s %lld, rating %lld", statistics::DescribeResult(ended), static_cast<unsigned>(client.GetCode()),
          hasKills ? "is" : "absent,", static_cast<long long>(kills), static_cast<long long>(rating));

    BoardPage page = ReadBoardPage("enumerate", session, transport, &client, userId);
    Check(page.ended == statistics::Result::DONE && page.hasUser, "the board's first page has the user's entry",
          "%s, code 0x%08X, %u bytes of reply, %u entries on the board, %u in the page, %u stats an entry", statistics::DescribeResult(page.ended),
          static_cast<unsigned>(client.GetCode()), static_cast<unsigned>(page.replyBytes), static_cast<unsigned>(page.boardSize),
          static_cast<unsigned>(page.entryCount), static_cast<unsigned>(page.statsPerEntry));

    // Another user's entry is not this user's to reset.
    uint64_t otherId = userId ^ 0x0E;  // the id two above an id that ends in 7
    started = client.StartReset(otherId, STATISTICS_BOARD, GetStepTime());
    ended = started == statistics::Result::RUNNING ? FinishStatisticsRequest("reset of another user", session, transport, &client) : started;
    Check(ended != statistics::Result::DONE && client.GetCode() == 0x80070005, "the service refuses the reset of another user's entry",
          "%s, code 0x%08X, user %016llX", statistics::DescribeResult(ended), static_cast<unsigned>(client.GetCode()),
          static_cast<unsigned long long>(otherId));

    started = client.StartReset(userId, STATISTICS_BOARD, GetStepTime());
    ended = started == statistics::Result::RUNNING ? FinishStatisticsRequest("reset", session, transport, &client) : started;
    Check(ended == statistics::Result::DONE, "the service resets the user's entry", "%s, code 0x%08X%s", statistics::DescribeResult(ended),
          static_cast<unsigned>(client.GetCode()), client.GetCall().IsReplyCut() ? ", the reply cut at the buffer's size" : "");

    kills = 0;
    rating = 0;
    ended = ReadUserStats("read after reset", session, transport, &client, userId, &hasKills, &kills, &rating);
    Check(ended == statistics::Result::DONE && (!hasKills || kills == 0) && rating == 0, "a read after the reset has the stats absent or 0",
          "%s, code 0x%08X, stat 1 %s %lld, rating %lld", statistics::DescribeResult(ended), static_cast<unsigned>(client.GetCode()),
          hasKills ? "is" : "absent,", static_cast<long long>(kills), static_cast<long long>(rating));
    page = ReadBoardPage("enumerate after reset", session, transport, &client, userId);
    Check(page.ended == statistics::Result::DONE && !page.hasUser, "the board's first page no longer has the user's entry",
          "%s, code 0x%08X, %u bytes of reply, %u entries on the board, %u in the page", statistics::DescribeResult(page.ended),
          static_cast<unsigned>(client.GetCode()), static_cast<unsigned>(page.replyBytes), static_cast<unsigned>(page.boardSize),
          static_cast<unsigned>(page.entryCount));
}

#endif

#if defined(ONLINE_LOGON_PAIR)

// --- Two consoles side by side

// How long a console waits for something the other console does, and how often the guest searches again.
constexpr std::chrono::seconds PAIR_WAIT{150};
// How long the guest waits for the host's invite, which the service queues at once: short of PAIR_WAIT, so that the
// guest goes on while the host still waits for its answer.
constexpr std::chrono::seconds PAIR_INVITE_WAIT{45};
// How long the host waits for the guest's answer before it goes on to the update: longer than the guest's wait for the
// invite, and short enough for the update to come while a service still lists a session nobody joined.
constexpr std::chrono::seconds PAIR_ANSWER_WAIT{75};
// The session the guest says it is in once it has seen the host's update: a mark the host waits for, no session of
// the matchmaking service's.
constexpr presence::SessionId PAIR_SEEN_MARK = {std::byte{'G'}, std::byte{'U'}, std::byte{'E'}, std::byte{'S'},
                                                std::byte{'T'}, std::byte{'S'}, std::byte{'A'}, std::byte{'W'}};
constexpr std::chrono::seconds PAIR_SEARCH_PERIOD{5};
constexpr uint32_t PAIR_BOARD = 1;
constexpr uint16_t PAIR_STAT_KILLS = 1;
// A user id no service has given out, for a friend request that reaches nobody.
constexpr uint64_t PAIR_INVENTED_USER = 0x0009FFFFFFFFFFF0;

// One console of the two: its sign-in and every service client on it.
#if defined(ONLINE_LOGON_PEER)

// The ports the two consoles' sockets use: datagrams on the first, connections on the second.
constexpr uint16_t PEER_PORT = 3000;
constexpr uint16_t PEER_STREAM_PORT = 3001;
// The datagrams the guest sends before the key exchange has run, which wait for it; the ones it then times one by
// one; and the bytes it sends over a connection, which the host sends back.
constexpr int PEER_QUEUED_DATAGRAMS = 3;
constexpr int PEER_TIMED_DATAGRAMS = 20;
constexpr size_t PEER_STREAM_BYTES = 20000;
// The most data a datagram to a secure address carries.
constexpr size_t PEER_LARGEST_DATAGRAM = gateway::MAXIMUM_DATA_BYTES;

network::Ipv4Address ToSocketAddress(const peering::SecureAddress &address)
{
    network::Ipv4Address converted;
    std::memcpy(converted.octets.data(), address.data(), address.size());
    return converted;
}

peering::SecureAddress ToSecureAddress(const network::Ipv4Address &address)
{
    peering::SecureAddress converted;
    std::memcpy(converted.data(), address.octets.data(), converted.size());
    return converted;
}

// The host's sockets, served on a thread of their own while the title goes about its session: a datagram that starts
// with "ping" is answered with the same bytes as "pong", and what arrives on a connection is sent back. The thread
// writes the counts; the title reads them once the thread has ended.
struct PeerServer {
    network::UdpSocket datagrams;
    network::TcpListener listener;
    std::thread worker;
    std::atomic<bool> stop{false};
    int datagramsReceived = 0;
    int datagramsAnswered = 0;
    size_t largestDatagram = 0;
    network::Endpoint lastSender{};
    bool senderKnown = false;        // the sender's secure address translated to a console address in the session
    peering::SessionId senderSession{};
    int connectionsAccepted = 0;
    network::Endpoint lastPeer{};
    size_t bytesEchoed = 0;
    int connectionsClosed = 0;       // ended by the other console's close
    int connectionsReset = 0;        // ended by a reset
};

#endif

struct Pair {
    Pair(logon::Logon *session, logon::Environment *environment, services::ServiceTransport *transport, logon::ConsoleTransport *datagrams)
        : session(session), transport(transport), client(session, transport, environment), friends(session, transport, &client, 0),
          sessions(session, transport, matchRequest), boards(session, transport, boardRequest)
#if defined(ONLINE_LOGON_PEER)
          ,
          peers({session, datagrams, environment}), quality(&peers, {session, datagrams, environment}), stack({session, datagrams, &peers, &quality})
#endif
    {
        static_cast<void>(datagrams);
    }

    logon::Logon *session;
    services::ServiceTransport *transport;
    presence::Presence client;
    presence::Friends friends;
    std::array<std::byte, 2048> matchRequest{};
    std::array<std::byte, 1024> boardRequest{};
    matchmaking::Matchmaking sessions;
    statistics::Statistics boards;
    uint32_t dequeuesSeen = 0;
    uint32_t failedDequeuesSeen = 0;
    bool dequeueReplyPending = false;
#if defined(ONLINE_LOGON_PEER)
    peering::Peers peers;
    peering::Quality quality;
    peering::ConsoleStack stack;
    PeerServer server;
    uint32_t exchangesSeen = 0;
    uint32_t natAnswersSeen = 0;
    uint32_t qualityDropsSeen = 0;
#endif
};

Pair *activePair = nullptr;

#if defined(ONLINE_LOGON_PEER)

// A line for each key-exchange message that arrived since the last call, dropped or not: what it was, who sent it,
// what became of it, and beside the address it names as this console's the console's own address at that moment, so
// that a run that fails says why. The first twenty are printed, and each request to open this console's NAT that it
// answered.
void PrintExchangeTrace(Pair *pair)
{
    const peering::ExchangeTrace &trace = pair->peers.GetExchangeTrace();
    if (trace.count != pair->exchangesSeen) {
        pair->exchangesSeen = trace.count;
        if (trace.count <= 20) {
            Info("peer: key-exchange message %u arrived: %s from %s port %u: %s", static_cast<unsigned>(trace.count),
                 trace.isResponse ? "an answer" : "an initiator's message", FormatAddress(trace.from.address).c_str(),
                 static_cast<unsigned>(trace.from.port), peering::DescribeExchangeOutcome(trace.outcome));
            Info("peer: key-exchange message %u: this console's own address now %s", static_cast<unsigned>(trace.count),
                 FormatHex(trace.ownAddress).c_str());
            if (trace.hasAddresses) {
                Info("peer: key-exchange message %u: the address it names as this console's %s%s", static_cast<unsigned>(trace.count),
                     FormatHex(trace.namedAddress).c_str(), trace.namedAddress == trace.ownAddress ? " (equal)" : " (DIFFERENT)");
                Info("peer: key-exchange message %u: the sender's own address %s", static_cast<unsigned>(trace.count),
                     FormatHex(trace.senderAddress).c_str());
            }
        }
    }
    if (pair->peers.GetAnsweredNATRequestCount() != pair->natAnswersSeen) {
        pair->natAnswersSeen = pair->peers.GetAnsweredNATRequestCount();
        Info("peer: answered request %u to open this console's NAT", static_cast<unsigned>(pair->natAnswersSeen));
    }
    if (pair->quality.GetDroppedCount() != pair->qualityDropsSeen) {
        pair->qualityDropsSeen = pair->quality.GetDroppedCount();
        if (pair->qualityDropsSeen <= 20) {
            Info("peer: quality probe or reply %u dropped: no listener or lookup for it, a wrong tag, a repeat, or an address inside it that is "
                 "not this console's own (%s)",
                 static_cast<unsigned>(pair->qualityDropsSeen), FormatHex(pair->peers.GetOwnAddress()).c_str());
        }
    }
}

#endif

void PrintPairFriends(const Pair &pair)
{
    Info("friends list: version %u, %u entries; %u dequeues sent, %u failed, %u items applied; queue word 0x%08X",
         static_cast<unsigned>(pair.friends.GetListVersion()), static_cast<unsigned>(pair.friends.GetFriends().size()),
         static_cast<unsigned>(pair.friends.GetDequeueCount()), static_cast<unsigned>(pair.friends.GetFailedDequeueCount()),
         static_cast<unsigned>(pair.friends.GetAppliedItemCount()), static_cast<unsigned>(activePair->client.GetNotifications(0).GetQueueFlags()));
    for (const presence::FriendEntry &entry : pair.friends.GetFriends()) {
        Info("friend: \"%s\", id %016llX, version %u, state 0x%08X, title 0x%08X, session %s, state data %s, invite session %s, invite time %016llX",
             entry.gamertag.data(), static_cast<unsigned long long>(entry.userId), static_cast<unsigned>(entry.version),
             static_cast<unsigned>(entry.state),
             static_cast<unsigned>(entry.titleId), FormatHex(entry.sessionId).c_str(),
             FormatHex(std::span(entry.stateData).first(entry.stateDataBytes)).c_str(), FormatHex(entry.inviteSession).c_str(),
             static_cast<unsigned long long>(entry.inviteTime));
    }
}

// What a frame of the pair steps besides the sign-in: the presence client and the friends list, with a line for each
// dequeue and its reply, and the list whenever it changed.
void StepPairClients(logon::Milliseconds now)
{
    Pair &pair = *activePair;
    static_cast<void>(pair.client.Update(now));
    pair.friends.Update(now);
#if defined(ONLINE_LOGON_PEER)
    pair.peers.Update(now);
    pair.quality.Update(now);
    PrintExchangeTrace(&pair);
#endif
    if (pair.friends.GetDequeueCount() != pair.dequeuesSeen) {
        pair.dequeuesSeen = pair.friends.GetDequeueCount();
        pair.dequeueReplyPending = true;
        Info("dequeue %u sent, queue word 0x%08X", static_cast<unsigned>(pair.dequeuesSeen),
             static_cast<unsigned>(pair.client.GetNotifications(0).GetQueueFlags()));
    } else if (pair.dequeueReplyPending && pair.friends.GetDequeueCall().GetResult() != services::CallResult::RUNNING) {
        const services::Call &call = pair.friends.GetDequeueCall();
        pair.dequeueReplyPending = false;
        Info("dequeue %u: request \"%s\", status %u, %u bytes of body%s, %u items applied so far", static_cast<unsigned>(pair.dequeuesSeen),
             services::DescribeCallResult(call.GetResult()), static_cast<unsigned>(call.GetReplyHead().status),
             static_cast<unsigned>(call.GetReplyBody().size()), call.IsReplyCut() ? " (cut at the buffer's size)" : "",
             static_cast<unsigned>(pair.friends.GetAppliedItemCount()));
        if (call.GetResult() == services::CallResult::COMPLETE)
            PrintBytes("dequeue reply", call.GetReplyBody());
    }
    if (pair.friends.GetFailedDequeueCount() != pair.failedDequeuesSeen) {
        pair.failedDequeuesSeen = pair.friends.GetFailedDequeueCount();
        const services::Call &call = pair.friends.GetDequeueCall();
        Info("dequeue failed: code 0x%08X, request \"%s\", status %u, %u bytes of body", static_cast<unsigned>(pair.friends.GetLastDequeueCode()),
             services::DescribeCallResult(call.GetResult()), static_cast<unsigned>(call.GetReplyHead().status),
             static_cast<unsigned>(call.GetReplyBody().size()));
    }
    if (pair.friends.TakeChanged())
        PrintPairFriends(pair);
}

void StepPair(Pair *pair)
{
    logon::Milliseconds now = GetStepTime();
    pair->transport->Update(now);
    static_cast<void>(pair->session->Update(now));
    StepPairClients(now);
    SleepStep();
}

// Steps the console until the condition holds, PAIR_WAIT at most.
template <typename Condition>
bool WaitForPair(Pair *pair, std::chrono::seconds limit, Condition condition)
{
    auto end = std::chrono::steady_clock::now() + limit;
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= end || pair->session->GetResult() != logon::Result::ESTABLISHED)
            return false;
        StepPair(pair);
    }
    return true;
}

// The other console's user: the first friend of the list, or null.
const presence::FriendEntry *FindPairFriend(const Pair &pair)
{
    std::span<const presence::FriendEntry> entries = pair.friends.GetFriends();
    return entries.empty() ? nullptr : &entries[0];
}

presence::ChangeResult FinishPairChange(const char *what, Pair *pair)
{
    static_cast<void>(WaitForPair(pair, std::chrono::seconds(40), [pair] {
        return pair->friends.GetChangeResult() != presence::ChangeResult::RUNNING;
    }));
    const services::Call &call = pair->friends.GetChangeCall();
    Info("%s: \"%s\", code 0x%08X, request \"%s\", status %u, %u bytes of body", what, presence::DescribeChangeResult(pair->friends.GetChangeResult()),
         static_cast<unsigned>(pair->friends.GetChangeCode()), services::DescribeCallResult(call.GetResult()),
         static_cast<unsigned>(call.GetReplyHead().status), static_cast<unsigned>(call.GetReplyBody().size()));
    return pair->friends.GetChangeResult();
}

// Tells the presence service about the user, starts the friends list and says the user is online. False when the
// service did not take the user.
bool BeginPair(Pair *pair)
{
    status::Begin("presence between friends");
    presence::Result started = pair->client.Start(GetStepTime());
    Check(started == presence::Result::RUNNING, "the alive request starts", "%s", presence::DescribeResult(started));
    static_cast<void>(WaitForPair(pair, std::chrono::seconds(40), [pair] {
        return pair->client.GetResult() != presence::Result::RUNNING;
    }));
    PrintAliveCall(pair->client);
    const presence::UserPresence &user = pair->client.GetUser(0);
    Check(pair->client.GetResult() == presence::Result::ALIVE && user.answered, "the presence service knows the user", "%s, code 0x%08X",
          presence::DescribeResult(pair->client.GetResult()), static_cast<unsigned>(pair->client.GetCode()));
    if (pair->client.GetResult() != presence::Result::ALIVE)
        return false;
    Info("alive reply: friends list version %u with %u entries, mute list version %u with %u entries", static_cast<unsigned>(user.friendsVersion),
         static_cast<unsigned>(user.friendCount), static_cast<unsigned>(user.muteVersion), static_cast<unsigned>(user.mutedUserCount));
    for (const presence::Friend &entry : pair->client.GetFriends(0)) {
        Info("alive reply: friend \"%s\", id %016llX, status %u", entry.gamertag.data(), static_cast<unsigned long long>(entry.userId),
             static_cast<unsigned>(entry.status));
    }
    Check(user.friendCount >= 1, "the alive reply lists the other console's user as a friend", "%u entries", static_cast<unsigned>(user.friendCount));
    bool kept = pair->friends.Start();
    Check(kept, "the friends list is kept", "%u entries", static_cast<unsigned>(pair->friends.GetFriends().size()));
    bool set = pair->client.SetUserState(0, presence::STATE_ONLINE, presence::SessionId{}, {});
    Check(set, "the user's state is set to online", "flags 0x%08X", static_cast<unsigned>(presence::STATE_ONLINE));
    return kept;
}

// Writes the user's rating and one stat on the pair's board.
void WritePairStats(Pair *pair, uint64_t userId, int64_t rating, int32_t kills)
{
    status::Begin("two users on one board");
    std::array<statistics::Stat, 2> stats;
    stats[0].id = statistics::STAT_RATING;
    stats[0].type = statistics::StatType::LONG_LONG;
    stats[0].integer = rating;
    stats[1].id = PAIR_STAT_KILLS;
    stats[1].type = statistics::StatType::LONG;
    stats[1].integer = kills;
    std::array<statistics::WriteEntry, 1> entries = {statistics::WriteEntry{userId, PAIR_BOARD, stats}};
    statistics::Result started = pair->boards.StartWrite(entries, GetStepTime());
    statistics::Result ended = started == statistics::Result::RUNNING ? FinishStatisticsRequest("write", pair->session, pair->transport, &pair->boards)
                                                                      : started;
    Check(ended == statistics::Result::DONE, "the service takes the user's stats", "%s, code 0x%08X, rating %lld, stat 1 %d",
          statistics::DescribeResult(ended), static_cast<unsigned>(pair->boards.GetCode()), static_cast<long long>(rating), static_cast<int>(kills));
}

// Reads the board's first page and says whether both users have entries on it.
void EnumeratePairBoard(Pair *pair, uint64_t ownId, uint64_t otherId)
{
    static constexpr std::array<uint16_t, 2> IDS = {PAIR_STAT_KILLS, statistics::STAT_RANK};
    static std::array<std::byte, 4096> reply;
    statistics::PageStart fromTop;
    fromTop.firstRank = 1;
    statistics::Result started = pair->boards.StartEnumerate(PAIR_BOARD, fromTop, 10, IDS, reply, GetStepTime());
    statistics::Result ended = started == statistics::Result::RUNNING ? FinishStatisticsRequest("enumerate", pair->session, pair->transport, &pair->boards)
                                                                      : started;
    bool hasOwn = false;
    bool hasOther = false;
    uint32_t boardSize = 0;
    uint32_t entryCount = 0;
    uint32_t statsPerEntry = 0;
    // A reply the client refused is listed all the same, by its format alone, to show what the service sent.
    bool isRefused = ended != statistics::Result::DONE && pair->boards.GetCall().GetResult() == services::CallResult::COMPLETE;
    statistics::EnumerateReplyReader board = isRefused ? statistics::EnumerateReplyReader(pair->boards.GetCall().GetReplyBody(), 10, IDS.size())
                                                       : pair->boards.GetEnumerateResults();
    const char *what = isRefused ? "enumerate (the refused reply by its format)" : "enumerate";
    if (board.ReadHead(&boardSize, &entryCount, &statsPerEntry) == statistics::ReplyStep::ITEM) {
        statistics::BoardEntry entry;
        while (board.NextEntry(&entry) == statistics::ReplyStep::ITEM) {
            Info("%s: rank %u, user %016llX, rating %lld, name %s, nickname %s", what, static_cast<unsigned>(entry.rank),
                 static_cast<unsigned long long>(entry.userId), static_cast<long long>(entry.rating), FormatHex(entry.name).c_str(),
                 FormatHex(entry.nickname).c_str());
            hasOwn = hasOwn || entry.userId == ownId;
            hasOther = hasOther || entry.userId == otherId;
            statistics::Stat stat;
            while (board.NextStat(&stat) == statistics::ReplyStep::ITEM)
                PrintStat(what, stat);
        }
    }
    Check(ended == statistics::Result::DONE && hasOwn && hasOther, "the board's first page has both users' entries",
          "%s, code 0x%08X, %u entries on the board, %u in the page, %u stats an entry, own entry %s, the other's %s", statistics::DescribeResult(ended),
          static_cast<unsigned>(pair->boards.GetCode()), static_cast<unsigned>(boardSize), static_cast<unsigned>(entryCount),
          static_cast<unsigned>(statsPerEntry), hasOwn ? "found" : "not found", hasOther ? "found" : "not found");
}

#if defined(ONLINE_LOGON_ROLE_HOST)

#if defined(ONLINE_LOGON_PEER)

// What the host's thread does with its sockets until it is told to stop. It holds no lock while it waits on them, and
// takes the network's lock for the one look it has at the associations.
void ServePeers(Pair *pair)
{
    PeerServer &server = pair->server;
    std::array<network::TcpConnection, 2> connections;
    std::array<std::byte, 2048> buffer;
    while (!server.stop.load()) {
        std::array<network::SocketWait, 4> waits = {network::SocketWait{&server.datagrams, false}, network::SocketWait{&server.listener, false},
                                                    network::SocketWait{&connections[0], false}, network::SocketWait{&connections[1], false}};
        size_t waitCount = 2;
        for (const network::TcpConnection &connection : connections) {
            if (connection.IsOpen())
                waits[waitCount++] = network::SocketWait{&connection, false};
        }
        if (network::WaitForSockets(std::span(waits).first(waitCount), std::chrono::milliseconds(100)) != network::Result::SUCCESS)
            continue;
        size_t size = 0;
        if (waits[0].ready && network::ReceiveFrom(server.datagrams, buffer, &size, &server.lastSender, std::chrono::milliseconds(0)) ==
                                  network::Result::SUCCESS) {
            server.datagramsReceived++;
            server.largestDatagram = std::max(server.largestDatagram, size);
            if (server.datagramsReceived == 1) {
                Info("peer: the host's socket got its first datagram, %u bytes from %s port %u", static_cast<unsigned>(size),
                     network::FormatAddress(server.lastSender.address).c_str(), static_cast<unsigned>(server.lastSender.port));
                network::StackLock lock;
                peering::ConsoleAddress console{};
                server.senderKnown = pair->peers.GetPeerAddress(ToSecureAddress(server.lastSender.address), &console, &server.senderSession) ==
                                     peering::Result::SUCCESS;
                Info("peer: that address stands for the console %s", server.senderKnown ? FormatHex(console).c_str() : "of no association");
            }
            if (size >= 4 && std::memcmp(buffer.data(), "ping", 4) == 0) {
                std::memcpy(buffer.data(), "pong", 4);
                if (network::SendTo(server.datagrams, server.lastSender, std::span(buffer).first(size)) == network::Result::SUCCESS)
                    server.datagramsAnswered++;
            }
        }
        if (waits[1].ready) {
            network::TcpConnection &free = connections[0].IsOpen() ? connections[1] : connections[0];
            if (network::Accept(server.listener, free, &server.lastPeer, std::chrono::milliseconds(0)) == network::Result::SUCCESS) {
                server.connectionsAccepted++;
                Info("peer: the host accepted connection %d from %s port %u", server.connectionsAccepted,
                     network::FormatAddress(server.lastPeer.address).c_str(), static_cast<unsigned>(server.lastPeer.port));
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
                    server.bytesEchoed += size;
                continue;
            }
            if (received == network::Result::TIMED_OUT)
                continue;
            if (received == network::Result::CLOSED)
                server.connectionsClosed++;
            else if (received == network::Result::CONNECTION_RESET)
                server.connectionsReset++;
            Info("peer: a connection to the host ended: %s", network::DescribeResult(received));
            network::Close(connection);
        }
    }
}

// The host registers the session's key, so that it answers the guest's key exchange by itself, listens for quality
// probes with a block of data, and opens its sockets: a datagram socket and a listener, as for any other network.
void BeginPeerHost(Pair *pair, const matchmaking::SessionInfo &created)
{
    status::Begin("the guest's sockets to the host");
    peering::ConsoleAddress own = pair->peers.GetOwnAddress();
    Info("peer: host's own console address when it registers the key %s", FormatHex(own).c_str());
    peering::Result registered = pair->peers.RegisterKey(created.sessionId, created.key);
    Check(registered == peering::Result::SUCCESS, "the host registers the session's key", "%s, session %s", peering::DescribeResult(registered),
          FormatHex(created.sessionId).c_str());
    static constexpr char DATA[] = "XODK host";
    peering::Result listening = pair->quality.Listen(created.sessionId, std::as_bytes(std::span(DATA, sizeof(DATA) - 1)), 64000,
                                                     peering::LISTEN_ENABLE | peering::LISTEN_SET_DATA | peering::LISTEN_SET_RATE);
    Check(listening == peering::Result::SUCCESS, "the host listens for quality probes", "%s, %u bytes of data", peering::DescribeResult(listening),
          static_cast<unsigned>(sizeof(DATA) - 1));
    network::Result bound = network::Bind(pair->server.datagrams, PEER_PORT);
    network::Result opened = network::Listen(pair->server.listener, PEER_STREAM_PORT);
    Check(bound == network::Result::SUCCESS && opened == network::Result::SUCCESS, "the host opens a datagram socket and a listener", "%s, %s; ports %u and %u",
          network::DescribeResult(bound), network::DescribeResult(opened), static_cast<unsigned>(PEER_PORT), static_cast<unsigned>(PEER_STREAM_PORT));
    pair->server.worker = std::thread(ServePeers, pair);
    Info("pair: host listens");
}

// What the guest did with the host while the host went about its session, then the end of the host's sockets.
void EndPeerHost(Pair *pair, const matchmaking::SessionInfo &created)
{
    status::Begin("the guest's sockets to the host");
    PeerServer &server = pair->server;
    server.stop.store(true);
    {
        WithoutStepLock unlocked;
        server.worker.join();
        network::Close(server.datagrams);
        network::Close(server.listener);
    }
    Info("peer: host sent %u key-exchange messages and %u quality replies, dropped %u messages, %u packets, %u probes",
         static_cast<unsigned>(pair->peers.GetSentExchangeCount()), static_cast<unsigned>(pair->quality.GetSentReplyCount()),
         static_cast<unsigned>(pair->peers.GetDroppedMessageCount()), static_cast<unsigned>(pair->peers.GetDroppedPacketCount()),
         static_cast<unsigned>(pair->quality.GetDroppedCount()));
    Check(pair->quality.GetSentReplyCount() > 0, "the host answered the guest's quality probes", "%u replies sent",
          static_cast<unsigned>(pair->quality.GetSentReplyCount()));
    Check(pair->peers.GetSentExchangeCount() > 0, "the host answered the guest's key exchange", "%u answers sent",
          static_cast<unsigned>(pair->peers.GetSentExchangeCount()));
    int expected = PEER_QUEUED_DATAGRAMS + PEER_TIMED_DATAGRAMS + 1;
    Check(server.datagramsReceived >= expected && server.datagramsAnswered == expected, "the guest's datagrams reached the host's socket and were answered",
          "%d received, %d answered, the largest %u bytes", server.datagramsReceived, server.datagramsAnswered, static_cast<unsigned>(server.largestDatagram));
    Check(server.lastSender.address.octets[0] == 0 && server.lastSender.port == PEER_PORT && server.senderKnown && server.senderSession == created.sessionId,
          "from the guest's secure address, which stands for a console of the session", "%s port %u, session %s",
          network::FormatAddress(server.lastSender.address).c_str(), static_cast<unsigned>(server.lastSender.port),
          FormatHex(server.senderSession).c_str());
    Check(server.connectionsAccepted == 2 && server.lastPeer.address == server.lastSender.address, "the host accepted the guest's two connections",
          "%d accepted, the last from %s port %u", server.connectionsAccepted, network::FormatAddress(server.lastPeer.address).c_str(),
          static_cast<unsigned>(server.lastPeer.port));
    Check(server.bytesEchoed == PEER_STREAM_BYTES + 4, "and sent back what arrived on them", "%u bytes", static_cast<unsigned>(server.bytesEchoed));
    Check(server.connectionsClosed == 1 && server.connectionsReset == 1,
          "one ended with the guest's close, the other was reset when the guest's delete message ended the association", "%d closed, %d reset",
          server.connectionsClosed, server.connectionsReset);
    peering::ConnectStatus status = pair->peers.GetConnectStatus(ToSecureAddress(server.lastSender.address));
    Check(server.datagramsReceived > 0 && status == peering::ConnectStatus::LOST, "the guest's delete message ended the association", "%s",
          peering::DescribeConnectStatus(status));
    const peering::SocketInterface &sockets = pair->stack.GetSockets();
    network::StackThreadUse use = network::GetStackThreadUse();
    Info("peer: host's interface: %u packets sent on associations, %u refused, %u handed to the stack, %u dropped; %u datagrams handled on the network's "
         "thread, %u left for the title, %u steps there, %u connections reset; that thread went %u bytes deep into a stack of %u",
         static_cast<unsigned>(sockets.GetSentPacketCount()), static_cast<unsigned>(sockets.GetRefusedPacketCount()),
         static_cast<unsigned>(sockets.GetDeliveredPacketCount()), static_cast<unsigned>(sockets.GetDroppedPacketCount()),
         static_cast<unsigned>(pair->stack.GetHandledDatagramCount()), static_cast<unsigned>(pair->stack.GetLeftDatagramCount()),
         static_cast<unsigned>(pair->stack.GetStepCount()), static_cast<unsigned>(pair->stack.GetResetConnectionCount()),
         static_cast<unsigned>(use.deepestBytes), static_cast<unsigned>(use.stackBytes));
    peering::Result released = pair->quality.Listen(created.sessionId, {}, 0, peering::LISTEN_RELEASE);
    Check(released == peering::Result::SUCCESS, "the host releases its listener", "%s; %u requests to open its NAT answered",
          peering::DescribeResult(released), static_cast<unsigned>(pair->peers.GetAnsweredNATRequestCount()));
}

// After the session's delete the host gives its key back.
void UnregisterPeerHost(Pair *pair, const matchmaking::SessionInfo &created)
{
    peering::Result unregistered = pair->peers.UnregisterKey(created.sessionId);
    Check(unregistered == peering::Result::SUCCESS, "the host unregisters the session's key", "%s", peering::DescribeResult(unregistered));
}

#endif

// The host: advertises a session, invites the guest, updates the session after the guest's answer, deletes it and
// watches the guest leave.
void RunPairRole(Pair *pair, uint64_t userId)
{
    WritePairStats(pair, userId, 1500, 42);

    // The guest starts when the host is ready; the session comes once the guest is there to look for it.
#if defined(ONLINE_LOGON_PEER)
    Info("pair: host console address %s", FormatHex(pair->peers.GetOwnAddress()).c_str());
#endif
    Info("pair: host ready");
    status::Begin("the guest's presence");
    bool online = WaitForPair(pair, PAIR_WAIT, [pair] {
        const presence::FriendEntry *guest = FindPairFriend(*pair);
        return guest != nullptr && (guest->state & presence::STATE_ONLINE) != 0;
    });
    const presence::FriendEntry *guest = FindPairFriend(*pair);
    Check(online, "the guest shows as online in the host's friends list", "state 0x%08X, %u dequeues, %u items applied",
          guest != nullptr ? static_cast<unsigned>(guest->state) : 0, static_cast<unsigned>(pair->friends.GetDequeueCount()),
          static_cast<unsigned>(pair->friends.GetAppliedItemCount()));
    uint64_t guestId = guest != nullptr ? guest->userId : 0;

    status::Begin("a session for the guest to find");
    static constexpr std::array<std::byte, 4> RULES = {std::byte{0xA1}, std::byte{0xA2}, std::byte{0xA3}, std::byte{0xA4}};
    std::array<matchmaking::Attribute, 3> attributes;
    attributes[0].id = MATCH_ATTRIBUTE_MAP;
    attributes[0].text = "XODK test map";
    attributes[1].id = MATCH_ATTRIBUTE_SKILL;
    attributes[1].integer = 40;
    attributes[2].id = MATCH_ATTRIBUTE_RULES;
    attributes[2].blob = RULES;
    matchmaking::Slots slots = {.publicOpen = 7, .privateOpen = 2, .publicFilled = 1, .privateFilled = 0};
    Info("NAT type \"%s\"", logon::DescribeNATType(pair->session->GetNATType()));
    matchmaking::Result started = pair->sessions.StartCreate(slots, attributes, GetStepTime());
    matchmaking::Result ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("create", pair->session, pair->transport, &pair->sessions)
                                                                        : started;
    matchmaking::SessionInfo created = pair->sessions.GetSession();
    Check(ended == matchmaking::Result::DONE && created.hasSession, "the service creates the session", "%s, code 0x%08X, session %s, key %s",
          matchmaking::DescribeResult(ended), static_cast<unsigned>(pair->sessions.GetCode()), FormatHex(created.sessionId).c_str(),
          FormatHex(created.key).c_str());
    static constexpr std::array<std::byte, 4> TITLE_DATA = {std::byte{'H'}, std::byte{'O'}, std::byte{'S'}, std::byte{'T'}};
    bool set = pair->client.SetUserState(0, presence::STATE_ONLINE | presence::STATE_PLAYING | presence::STATE_JOINABLE, created.sessionId, TITLE_DATA);
    Check(set, "the host's state is set to online, playing, joinable, in the session", "4 bytes of title data");
    Info("pair: host advertised session %s", FormatHex(created.sessionId).c_str());
#if defined(ONLINE_LOGON_PEER)
    BeginPeerHost(pair, created);
#endif

    status::Begin("an invite to the session");
    std::array<uint64_t, 1> invited = {guestId};
    presence::ChangeResult change = pair->friends.InviteFriends(created.sessionId, invited, GetStepTime());
    change = change == presence::ChangeResult::RUNNING ? FinishPairChange("invite", pair) : change;
    Check(change == presence::ChangeResult::DONE, "the service takes the invite", "%s, code 0x%08X, to %016llX", presence::DescribeChangeResult(change),
          static_cast<unsigned>(pair->friends.GetChangeCode()), static_cast<unsigned long long>(guestId));
    bool answered = WaitForPair(pair, PAIR_ANSWER_WAIT, [pair] {
        const presence::FriendEntry *entry = FindPairFriend(*pair);
        return entry != nullptr && (entry->state & (presence::FRIEND_INVITE_ACCEPTED | presence::FRIEND_INVITE_REJECTED)) != 0;
    });
    guest = FindPairFriend(*pair);
    Check(answered && guest != nullptr && (guest->state & presence::FRIEND_INVITE_ACCEPTED) != 0, "the guest's acceptance reaches the host",
          "state 0x%08X", guest != nullptr ? static_cast<unsigned>(guest->state) : 0);

    status::Begin("the session's update and delete");
    attributes[0].changed = false;
    attributes[1].integer = 55;
    attributes[2].changed = false;
    slots.publicOpen = 5;
    slots.publicFilled = 3;
    started = pair->sessions.StartUpdate(created.sessionId, slots, attributes, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("update", pair->session, pair->transport, &pair->sessions) : started;
    Check(ended == matchmaking::Result::DONE, "the service updates the session", "%s, code 0x%08X", matchmaking::DescribeResult(ended),
          static_cast<unsigned>(pair->sessions.GetCode()));
    Info("pair: host updated the session");
    // The guest says that it has seen the update by naming a mark as its session.
    bool seen = WaitForPair(pair, PAIR_WAIT, [pair] {
        const presence::FriendEntry *entry = FindPairFriend(*pair);
        return entry != nullptr && entry->sessionId == PAIR_SEEN_MARK;
    });
    guest = FindPairFriend(*pair);
    Check(seen, "the guest's change of session reaches the host", "state 0x%08X, session %s", guest != nullptr ? static_cast<unsigned>(guest->state) : 0,
          guest != nullptr ? FormatHex(guest->sessionId).c_str() : "");
#if defined(ONLINE_LOGON_PEER)
    EndPeerHost(pair, created);
#endif
    started = pair->sessions.StartDelete(created.sessionId, GetStepTime());
    ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest("delete", pair->session, pair->transport, &pair->sessions) : started;
    Check(ended == matchmaking::Result::DONE, "the service deletes the session", "%s, code 0x%08X", matchmaking::DescribeResult(ended),
          static_cast<unsigned>(pair->sessions.GetCode()));
#if defined(ONLINE_LOGON_PEER)
    UnregisterPeerHost(pair, created);
#endif
    static_cast<void>(pair->client.SetUserState(0, presence::STATE_ONLINE, presence::SessionId{}, {}));
    Info("pair: host deleted the session");

    status::Begin("the guest's sign-out");
    bool offline = WaitForPair(pair, PAIR_WAIT, [pair] {
        const presence::FriendEntry *entry = FindPairFriend(*pair);
        return entry != nullptr && (entry->state & presence::STATE_ONLINE) == 0;
    });
    guest = FindPairFriend(*pair);
    Check(offline, "the guest shows as offline after it signed out", "state 0x%08X", guest != nullptr ? static_cast<unsigned>(guest->state) : 0);

    status::Begin("two users on one board");
    EnumeratePairBoard(pair, userId, guestId);
}

#else

// Runs the search (by the title's query, or by the session's id) and prints its results; true when the session with
// this id is among them.
bool SearchPairSession(const char *what, Pair *pair, bool byId, const matchmaking::SessionId &wanted, uint64_t *skill,
                       matchmaking::Slots *slots = nullptr, matchmaking::SearchResult *wantedResult = nullptr)
{
    static std::array<std::byte, 4096> reply;
    matchmaking::Result started = byId ? pair->sessions.StartFind(wanted, GetStepTime())
                                       : pair->sessions.StartSearch(MATCH_QUERY, {}, MATCH_MAXIMUM_RESULTS, reply, GetStepTime());
    matchmaking::Result ended = started == matchmaking::Result::RUNNING ? FinishMatchRequest(what, pair->session, pair->transport, &pair->sessions)
                                                                        : started;
    return ended == matchmaking::Result::DONE && PrintMatchResults(what, &pair->sessions, wanted, skill, slots, wantedResult);
}

#if defined(ONLINE_LOGON_PEER)

// A console address as 72 hexadecimal digits; false when the text is no address.
bool ParseConsoleAddress(std::string_view text, peering::ConsoleAddress *address)
{
    if (text.size() != 2 * address->size())
        return false;
    for (size_t index = 0; index < address->size(); index++) {
        unsigned value = 0;
        std::from_chars_result parsed = std::from_chars(text.data() + 2 * index, text.data() + 2 * index + 2, value, 16);
        if (parsed.ec != std::errc() || parsed.ptr != text.data() + 2 * index + 2)
            return false;
        (*address)[index] = static_cast<std::byte>(value);
    }
    return true;
}

// The file beside the title in which a test run names the host's console address (run_pair.py writes it from the
// host's own line), for a service under test that hands out its own address as every host's.
constexpr char HOST_ADDRESS_FILE[] = "D:\\host_address.txt";

// A console address to use in place of the search result's: the one in HOST_ADDRESS_FILE, else the one the build
// names. False when there is neither.
bool ReadHostAddressOption(peering::ConsoleAddress *address, const char **source)
{
    char text[2 * sizeof(peering::ConsoleAddress) + 1] = {};
    std::FILE *file = std::fopen(HOST_ADDRESS_FILE, "rb");
    if (file != nullptr) {
        size_t count = std::fread(text, 1, sizeof(text) - 1, file);
        std::fclose(file);
        *source = "the test run's file";
        if (ParseConsoleAddress(std::string_view(text, count), address))
            return true;
    }
    *source = "the build";
    return ParseConsoleAddress(ONLINE_LOGON_PEER_HOST_ADDRESS, address);
}

// One datagram to the host's socket and its answer: the microseconds from the send to the answer, or nothing when the
// send failed or no answer with these bytes as "pong" came within the limit. Called without the network's lock.
std::optional<long long> ExchangeDatagram(network::UdpSocket &socket, network::Endpoint host, std::span<const std::byte> ping,
                                          std::chrono::milliseconds limit)
{
    std::array<std::byte, 2048> buffer;
    auto start = std::chrono::steady_clock::now();
    if (network::SendTo(socket, host, ping) != network::Result::SUCCESS)
        return std::nullopt;
    size_t size = 0;
    network::Endpoint from{};
    if (network::ReceiveFrom(socket, buffer, &size, &from, limit) != network::Result::SUCCESS)
        return std::nullopt;
    long long elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
    bool answers = size == ping.size() && size >= 4 && std::memcmp(buffer.data(), "pong", 4) == 0 &&
                   std::equal(ping.begin() + 4, ping.end(), buffer.begin() + 4) && from.address == host.address && from.port == host.port;
    return answers ? std::optional<long long>(elapsed) : std::nullopt;
}

// The guest with the search's result in hand: measures the connection to the host, registers the session's key, gets
// the host's secure address and then uses sockets as on any other network: datagrams (the first ones wait for the key
// exchange they start), the size one datagram may have, a connection that carries a stream both ways, and what the
// sockets see when the key is given back, which ends the association with a delete message.
void RunPeerGuest(Pair *pair, const matchmaking::SearchResult &result)
{
    status::Begin("the guest's sockets to the host");
    peering::ConsoleAddress hostAddress = result.hostAddress;
    Info("peer: guest's own console address %s", FormatHex(pair->peers.GetOwnAddress()).c_str());
    Info("peer: host's console address from the search %s", FormatHex(hostAddress).c_str());
    const char *source = "";
    if (ReadHostAddressOption(&hostAddress, &source))
        Info("peer: %s names the host's console address instead: %s", source, FormatHex(hostAddress).c_str());
    Info("peer: the address the guest sends as the host's, in its probes and its key-exchange messages %s", FormatHex(hostAddress).c_str());

    // The connection's quality first: it needs nothing but the result's address, id and key.
    std::array<peering::LookupTarget, 1> targets;
    targets[0].address = hostAddress;
    targets[0].sessionId = result.sessionId;
    targets[0].sessionKey = result.key;
    peering::LookupHandle lookup = peering::NO_LOOKUP;
    peering::Result started = pair->quality.StartLookup(targets, 4, 0, &lookup);
    Check(started == peering::Result::SUCCESS, "a quality lookup of the host starts", "%s, 4 probes", peering::DescribeResult(started));
    static_cast<void>(WaitForPair(pair, std::chrono::seconds(15), [pair, lookup] {
        return pair->quality.GetPendingCount(lookup) == 0;
    }));
    const peering::QualityInfo *info = pair->quality.GetInfo(lookup, 0);
    if (info != nullptr) {
        Info("peer: quality: flags 0x%02X, %u probes sent, %u answered, round trip %u ms least, %u ms median, %u bits/s up, %u bits/s down, %u bytes "
             "of data \"%.*s\"; %u probe datagrams and %u NAT requests sent, %u replies dropped",
             static_cast<unsigned>(info->flags), static_cast<unsigned>(info->probesSent), static_cast<unsigned>(info->probesReceived),
             static_cast<unsigned>(info->minimumRoundTripMilliseconds), static_cast<unsigned>(info->medianRoundTripMilliseconds),
             static_cast<unsigned>(info->upstreamBitsPerSecond), static_cast<unsigned>(info->downstreamBitsPerSecond),
             static_cast<unsigned>(info->dataBytes), static_cast<int>(info->dataBytes), reinterpret_cast<const char *>(info->data.data()),
             static_cast<unsigned>(pair->quality.GetSentProbeCount()), static_cast<unsigned>(pair->quality.GetSentNATRequestCount()),
             static_cast<unsigned>(pair->quality.GetDroppedCount()));
    }
    bool contacted = info != nullptr && (info->flags & peering::INFO_COMPLETE) != 0 && (info->flags & peering::INFO_TARGET_CONTACTED) != 0;
    Check(contacted, "the host answered the quality probes", "flags 0x%02X, %u of %u probes answered", info != nullptr ? static_cast<unsigned>(info->flags) : 0,
          info != nullptr ? static_cast<unsigned>(info->probesReceived) : 0, info != nullptr ? static_cast<unsigned>(info->probesSent) : 0);
    Check(contacted && (info->flags & peering::INFO_DATA_RECEIVED) != 0 && info->dataBytes == 9 && std::memcmp(info->data.data(), "XODK host", 9) == 0,
          "and sent its listener's data", "%u bytes", info != nullptr ? static_cast<unsigned>(info->dataBytes) : 0);
    pair->quality.ReleaseLookup(lookup);

    // The host's secure address, and sockets to it.
    peering::Result registered = pair->peers.RegisterKey(result.sessionId, result.key);
    peering::SecureAddress host{};
    peering::Result translated = pair->peers.TranslateAddress(hostAddress, result.sessionId, &host);
    Check(registered == peering::Result::SUCCESS && translated == peering::Result::SUCCESS, "the guest registers the key and gets the host's secure address",
          "%s, %s, %u.%u.%u.%u", peering::DescribeResult(registered), peering::DescribeResult(translated), std::to_integer<unsigned>(host[0]),
          std::to_integer<unsigned>(host[1]), std::to_integer<unsigned>(host[2]), std::to_integer<unsigned>(host[3]));
    network::Endpoint hostSocket{ToSocketAddress(host), PEER_PORT};
    network::UdpSocket socket;
    network::Result bound = network::Bind(socket, PEER_PORT);
    Check(bound == network::Result::SUCCESS, "the guest opens a datagram socket", "%s, port %u", network::DescribeResult(bound),
          static_cast<unsigned>(PEER_PORT));

    // Datagrams sent before any key exchange: the first starts it, and all of them wait for it.
    auto exchangeStart = std::chrono::steady_clock::now();
    int sent = 0;
    {
        WithoutStepLock unlocked;
        for (int number = 0; number < PEER_QUEUED_DATAGRAMS; number++) {
            char text[16];
            int length = std::snprintf(text, sizeof(text), "ping %d", number);
            network::Result taken = network::SendTo(socket, hostSocket, std::as_bytes(std::span(text, static_cast<size_t>(length))));
            sent += taken == network::Result::SUCCESS ? 1 : 0;
        }
    }
    peering::ConnectStatus pending = pair->peers.GetConnectStatus(host);
    Check(sent == PEER_QUEUED_DATAGRAMS && pending != peering::ConnectStatus::IDLE && pending != peering::ConnectStatus::LOST,
          "datagrams sent to the secure address before any exchange are taken and start it", "%d of %d taken, the association is %s, %u messages sent", sent,
          PEER_QUEUED_DATAGRAMS, peering::DescribeConnectStatus(pending), static_cast<unsigned>(pair->peers.GetSentExchangeCount()));
    int answered = 0;
    bool inOrder = true;
    long long firstAnswer = 0;
    {
        WithoutStepLock unlocked;
        std::array<std::byte, 64> buffer;
        for (int number = 0; number < PEER_QUEUED_DATAGRAMS; number++) {
            size_t size = 0;
            network::Endpoint from{};
            if (network::ReceiveFrom(socket, buffer, &size, &from, std::chrono::seconds(12)) != network::Result::SUCCESS)
                break;
            if (number == 0)
                firstAnswer = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - exchangeStart).count();
            char wanted[16];
            int length = std::snprintf(wanted, sizeof(wanted), "pong %d", number);
            inOrder = inOrder && size == static_cast<size_t>(length) && std::memcmp(buffer.data(), wanted, size) == 0 && from.address == hostSocket.address &&
                      from.port == PEER_PORT;
            answered++;
        }
    }
    peering::ConnectStatus status = pair->peers.GetConnectStatus(host);
    Check(status == peering::ConnectStatus::CONNECTED, "the key exchange with the host completes",
          "%s, %u messages and %u NAT requests sent, %u answers dropped", peering::DescribeConnectStatus(status),
          static_cast<unsigned>(pair->peers.GetSentExchangeCount()), static_cast<unsigned>(pair->peers.GetSentNATRequestCount()),
          static_cast<unsigned>(pair->peers.GetDroppedMessageCount()));
    Check(answered == PEER_QUEUED_DATAGRAMS && inOrder, "the host's socket answers the datagrams that waited, in their order, from its secure address",
          "%d answers, the first %lld ms after the first send", answered, firstAnswer);

    // Datagrams over the association that stands, one at a time.
    std::vector<long long> roundTrips;
    std::optional<long long> full;
    std::array<std::byte, PEER_LARGEST_DATAGRAM + 1> large;
    for (size_t index = 0; index < large.size(); index++)
        large[index] = static_cast<std::byte>(index * 7 + 3);
    std::memcpy(large.data(), "ping", 4);
    network::Result tooLong = network::Result::SUCCESS;
    ssize_t standardFull = 0;
    ssize_t standardTooLong = 0;
    int standardError = 0;
    {
        WithoutStepLock unlocked;
        for (int number = 0; number < PEER_TIMED_DATAGRAMS; number++) {
            char text[16];
            int length = std::snprintf(text, sizeof(text), "ping t%d", number);
            std::optional<long long> elapsed = ExchangeDatagram(socket, hostSocket, std::as_bytes(std::span(text, static_cast<size_t>(length))),
                                                                std::chrono::seconds(2));
            if (elapsed.has_value())
                roundTrips.push_back(*elapsed);
        }
        // The size of one datagram: 1304 bytes travel, one more is refused, by this API and by the standard one.
        full = ExchangeDatagram(socket, hostSocket, std::span(large).first(PEER_LARGEST_DATAGRAM), std::chrono::seconds(2));
        tooLong = network::SendTo(socket, hostSocket, large);
        int standard = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(PEER_STREAM_PORT);
        std::memcpy(&address.sin_addr, host.data(), host.size());
        standardFull = sendto(standard, large.data(), PEER_LARGEST_DATAGRAM, 0, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
        standardTooLong = sendto(standard, large.data(), large.size(), 0, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
        standardError = errno;
        close(standard);
    }
    std::sort(roundTrips.begin(), roundTrips.end());
    Check(roundTrips.size() == static_cast<size_t>(PEER_TIMED_DATAGRAMS), "each datagram over the association is answered", "%u of %d",
          static_cast<unsigned>(roundTrips.size()), PEER_TIMED_DATAGRAMS);
    if (!roundTrips.empty()) {
        Info("peer: datagram round trip between the two sockets: %lld us least, %lld us median, %lld us most, of %u", roundTrips.front(),
             roundTrips[roundTrips.size() / 2], roundTrips.back(), static_cast<unsigned>(roundTrips.size()));
    }
    Check(full.has_value(), "a datagram of 1304 bytes travels and comes back whole", "%lld us", full.has_value() ? *full : -1);
    Check(tooLong == network::Result::INVALID_ARGUMENT, "one of 1305 bytes is refused", "%s", network::DescribeResult(tooLong));
    Check(standardFull == static_cast<ssize_t>(PEER_LARGEST_DATAGRAM) && standardTooLong == -1 && standardError == EMSGSIZE,
          "the standard sendto takes 1304 bytes and refuses 1305 as too long for a message", "%d, then %d with error %d", static_cast<int>(standardFull),
          static_cast<int>(standardTooLong), standardError);

    // A connection: a stream to the host and back.
    network::Endpoint hostListener{ToSocketAddress(host), PEER_STREAM_PORT};
    network::TcpConnection stream;
    network::TcpConnection held;
    network::Result connected = network::Result::FAILED;
    network::Result written = network::Result::FAILED;
    network::Result heldConnected = network::Result::FAILED;
    network::Endpoint peer{};
    size_t echoed = 0;
    bool same = true;
    size_t heldEchoed = 0;
    long long connectTime = 0;
    long long streamTime = 0;
    static std::array<std::byte, PEER_STREAM_BYTES> outgoing;
    static std::array<std::byte, PEER_STREAM_BYTES> incoming;
    for (size_t index = 0; index < outgoing.size(); index++)
        outgoing[index] = static_cast<std::byte>(index * 31 + index / 256);
    {
        WithoutStepLock unlocked;
        auto start = std::chrono::steady_clock::now();
        connected = network::Connect(stream, hostListener, std::chrono::seconds(10));
        connectTime = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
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
            same = std::equal(incoming.begin(), incoming.begin() + echoed, outgoing.begin());
            network::Close(stream);
        }
        // A second connection stays open until the association ends.
        heldConnected = network::Connect(held, hostListener, std::chrono::seconds(10));
        if (heldConnected == network::Result::SUCCESS && network::Send(held, "hold") == network::Result::SUCCESS) {
            std::array<std::byte, 16> answer;
            static_cast<void>(network::Receive(held, answer, &heldEchoed, std::chrono::seconds(5)));
        }
    }
    Check(connected == network::Result::SUCCESS && peer.address == hostListener.address && peer.port == PEER_STREAM_PORT,
          "a connection to the host's listener at its secure address opens", "%s after %lld us, peer %s port %u", network::DescribeResult(connected),
          connectTime, network::FormatAddress(peer.address).c_str(), static_cast<unsigned>(peer.port));
    Check(written == network::Result::SUCCESS && echoed == PEER_STREAM_BYTES && same, "a stream of 20 000 bytes reaches the host and comes back unchanged",
          "%s, %u bytes back after %lld ms", network::DescribeResult(written), static_cast<unsigned>(echoed), streamTime);
    Check(heldConnected == network::Result::SUCCESS && heldEchoed == 4, "a second connection opens and carries data", "%s, %u bytes back",
          network::DescribeResult(heldConnected), static_cast<unsigned>(heldEchoed));

    // The end: the key given back ends the association, which the host is told; the sockets see it.
    peering::Result unregistered = pair->peers.UnregisterKey(result.sessionId);
    Check(unregistered == peering::Result::SUCCESS && pair->peers.GetAssociationCount() == 0, "the guest unregisters the key, which ends the association",
          "%s, %u associations left", peering::DescribeResult(unregistered), static_cast<unsigned>(pair->peers.GetAssociationCount()));
    network::Result late = network::Result::SUCCESS;
    network::Result heldEnd = network::Result::SUCCESS;
    network::Result again = network::Result::SUCCESS;
    long long againTime = 0;
    {
        WithoutStepLock unlocked;
        late = network::SendTo(socket, hostSocket, std::as_bytes(std::span("late", 4)));
        std::array<std::byte, 16> answer;
        size_t count = 0;
        heldEnd = network::Receive(held, answer, &count, std::chrono::seconds(3));
        network::TcpConnection another;
        auto start = std::chrono::steady_clock::now();
        again = network::Connect(another, hostListener, std::chrono::seconds(5));
        againTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        network::Close(held);
        network::Close(socket);
    }
    Check(late == network::Result::UNREACHABLE, "a datagram to the address of the ended association has no route", "%s", network::DescribeResult(late));
    Check(heldEnd == network::Result::CONNECTION_RESET, "the connection that was open through it is reset", "%s", network::DescribeResult(heldEnd));
    Check(again != network::Result::SUCCESS && again != network::Result::TIMED_OUT && againTime < 2000,
          "a new connection to that address fails at once rather than after its time-out", "%s after %lld ms", network::DescribeResult(again), againTime);
    const peering::SocketInterface &sockets = pair->stack.GetSockets();
    network::StackThreadUse use = network::GetStackThreadUse();
    Info("peer: guest's interface: %u packets sent on associations, %u refused, %u handed to the stack, %u dropped; %u datagrams handled on the network's "
         "thread, %u left for the title, %u steps there, %u connections reset; that thread went %u bytes deep into a stack of %u",
         static_cast<unsigned>(sockets.GetSentPacketCount()), static_cast<unsigned>(sockets.GetRefusedPacketCount()),
         static_cast<unsigned>(sockets.GetDeliveredPacketCount()), static_cast<unsigned>(sockets.GetDroppedPacketCount()),
         static_cast<unsigned>(pair->stack.GetHandledDatagramCount()), static_cast<unsigned>(pair->stack.GetLeftDatagramCount()),
         static_cast<unsigned>(pair->stack.GetStepCount()), static_cast<unsigned>(pair->stack.GetResetConnectionCount()),
         static_cast<unsigned>(use.deepestBytes), static_cast<unsigned>(use.stackBytes));
    // The delete message goes out with the frames that follow.
    static_cast<void>(WaitForPair(pair, std::chrono::seconds(1), [] {
        return false;
    }));
}

#endif

// Sends the acceptance of an invite as a message of the test's own, for an invite the friends list did not take: what
// the service does with a well-formed answer shows on the host.
void SendPairAnswer(Pair *pair, uint64_t inviterId, const presence::SessionId &inviteSession)
{
    static std::array<std::byte, presence::MAXIMUM_CHANGE_MESSAGE_BYTES> message;
    static std::array<std::byte, presence::CHANGE_REPLY_BYTES> reply;
    static services::Call call;
    presence::MessageSender sender;
    sender.requestNumber = pair->client.TakeRequestNumber();
    sender.identification = pair->session->GetConsoleDescription().identification;
    sender.userId = pair->client.GetUser(0).userId;
    size_t size = 0;
    presence::BuildInviteAnswerMessage(sender, inviterId, inviteSession, true, message, &size);
    services::CallResult started = pair->transport->StartCall(&call, logon::SERVICE_PRESENCE, presence::PRESENCE_PATH, std::span(message).first(size),
                                                              reply, GetStepTime());
    if (started == services::CallResult::RUNNING) {
        static_cast<void>(WaitForPair(pair, std::chrono::seconds(40), [] {
            return call.GetResult() != services::CallResult::RUNNING;
        }));
    }
    Info("the test's own answer message for session %s: request \"%s\", status %u, X-Err %s0x%08X, %u bytes of body", FormatHex(inviteSession).c_str(),
         services::DescribeCallResult(call.GetResult()), static_cast<unsigned>(call.GetReplyHead().status),
         call.GetReplyHead().hasServiceCode ? "" : "absent ", static_cast<unsigned>(call.GetReplyHead().serviceCode),
         static_cast<unsigned>(call.GetReplyBody().size()));
    pair->transport->Release(&call);
}

// Searches every few seconds until the condition holds for what the search found, PAIR_WAIT at most.
template <typename Condition>
bool SearchPairUntil(const char *what, Pair *pair, const matchmaking::SessionId &wanted, Condition condition)
{
    auto end = std::chrono::steady_clock::now() + PAIR_WAIT;
    for (;;) {
        uint64_t skill = 0;
        matchmaking::Slots slots;
        bool found = SearchPairSession(what, pair, false, wanted, &skill, &slots);
        if (condition(found, skill, slots))
            return true;
        if (std::chrono::steady_clock::now() >= end || pair->session->GetResult() != logon::Result::ESTABLISHED)
            return false;
        auto next = std::chrono::steady_clock::now() + PAIR_SEARCH_PERIOD;
        while (std::chrono::steady_clock::now() < next)
            StepPair(pair);
    }
}

// The guest: waits for the host's presence, finds its session, answers its invite, watches the update and the delete.
void RunPairRole(Pair *pair, uint64_t userId)
{
    status::Begin("the host's presence");
    bool playing = WaitForPair(pair, PAIR_WAIT, [pair] {
        const presence::FriendEntry *host = FindPairFriend(*pair);
        return host != nullptr && (host->state & presence::STATE_PLAYING) != 0 && host->sessionId != presence::SessionId{};
    });
    const presence::FriendEntry *host = FindPairFriend(*pair);
    Check(playing, "the host shows as playing in a session in the guest's friends list", "state 0x%08X, %u dequeues, %u items applied",
          host != nullptr ? static_cast<unsigned>(host->state) : 0, static_cast<unsigned>(pair->friends.GetDequeueCount()),
          static_cast<unsigned>(pair->friends.GetAppliedItemCount()));
    uint64_t hostId = host != nullptr ? host->userId : 0;
    matchmaking::SessionId hostSession = host != nullptr ? host->sessionId : matchmaking::SessionId{};
    Check(host != nullptr && (host->state & presence::STATE_JOINABLE) != 0, "with the joinable flag and the host's session", "state 0x%08X, session %s",
          host != nullptr ? static_cast<unsigned>(host->state) : 0, FormatHex(hostSession).c_str());
    // The host published the four bytes "HOST"; a friend's state data starts with the title's part.
    Check(host != nullptr && host->stateDataBytes >= 4 && std::memcmp(host->stateData.data(), "HOST", 4) == 0, "and the host's title data",
          "%u bytes: %s", host != nullptr ? static_cast<unsigned>(host->stateDataBytes) : 0,
          host != nullptr ? FormatHex(std::span(host->stateData).first(host->stateDataBytes)).c_str() : "");

    status::Begin("the host's session");
    Info("NAT type \"%s\"", logon::DescribeNATType(pair->session->GetNATType()));
    uint64_t skill = 0;
    bool found = SearchPairSession("search by query", pair, false, hostSession, &skill);
    Check(found, "a search by another console finds the host's session", "the session of the host's presence, %s, integer attribute %llu",
          FormatHex(hostSession).c_str(), static_cast<unsigned long long>(skill));
    Check(found && skill == 40, "the result has the session's integer attribute", "%llu", static_cast<unsigned long long>(skill));
    matchmaking::SearchResult hostResult;
    found = SearchPairSession("search by id", pair, true, hostSession, &skill, nullptr, &hostResult);
    Check(found, "a search by its id finds the session", "%s", FormatHex(hostSession).c_str());
#if defined(ONLINE_LOGON_PEER)
    if (found)
        RunPeerGuest(pair, hostResult);
#endif

    status::Begin("a friend request that reaches nobody");
    presence::ChangeResult change = pair->friends.RequestFriend(PAIR_INVENTED_USER, GetStepTime());
    change = change == presence::ChangeResult::RUNNING ? FinishPairChange("friend request", pair) : change;
    Check(change == presence::ChangeResult::DONE, "the service takes a friend request to a made-up user", "%s, code 0x%08X",
          presence::DescribeChangeResult(change), static_cast<unsigned>(pair->friends.GetChangeCode()));

    status::Begin("the host's invite");
    bool invited = WaitForPair(pair, PAIR_INVITE_WAIT, [pair, hostId] {
        for (const presence::FriendEntry &entry : pair->friends.GetFriends()) {
            if (entry.userId == hostId && (entry.state & presence::FRIEND_RECEIVED_INVITE) != 0)
                return true;
        }
        return false;
    });
    host = nullptr;
    for (const presence::FriendEntry &entry : pair->friends.GetFriends()) {
        if (entry.userId == hostId)
            host = &entry;
    }
    Check(invited, "the host's invite reaches the guest", "state 0x%08X, invite session %s, invite time %016llX",
          host != nullptr ? static_cast<unsigned>(host->state) : 0, host != nullptr ? FormatHex(host->inviteSession).c_str() : "",
          host != nullptr ? static_cast<unsigned long long>(host->inviteTime) : 0);
    Check(invited && host != nullptr && host->inviteSession == hostSession, "the invite names the host's session", "%s",
          host != nullptr ? FormatHex(host->inviteSession).c_str() : "");
    change = pair->friends.AnswerInvite(hostId, true, GetStepTime());
    bool sent = change == presence::ChangeResult::RUNNING;
    change = sent ? FinishPairChange("invite answer", pair) : change;
    Check(change == presence::ChangeResult::DONE && sent, "the service takes the guest's acceptance", "%s, code 0x%08X, %s",
          presence::DescribeChangeResult(change), static_cast<unsigned>(pair->friends.GetChangeCode()),
          sent ? "an answer message was sent" : "no message was sent: the list holds no invite to answer");
    if (!sent)
        SendPairAnswer(pair, hostId, hostSession);

    status::Begin("the session's update and delete");
    matchmaking::Slots seen;
    uint64_t seenSkill = 0;
    bool updated = SearchPairUntil("search after update", pair, hostSession,
                                   [&seen, &seenSkill](bool isFound, uint64_t foundSkill, const matchmaking::Slots &slots) {
                                       seen = slots;
                                       seenSkill = foundSkill;
                                       return isFound && slots.publicOpen == 5 && slots.publicFilled == 3;
                                   });
    Check(updated, "a later search shows the host's update in the slot counts", "%u public open, %u public filled",
          static_cast<unsigned>(seen.publicOpen), static_cast<unsigned>(seen.publicFilled));
    Check(updated && seenSkill == 55, "and in the integer attribute", "%llu", static_cast<unsigned long long>(seenSkill));
    bool set = pair->client.SetUserState(0, presence::STATE_ONLINE | presence::STATE_PLAYING, PAIR_SEEN_MARK, {});
    Check(set, "the guest's state is set to playing, in a session whose id is a mark for the host", "flags 0x%08X, session %s",
          static_cast<unsigned>(presence::STATE_ONLINE | presence::STATE_PLAYING), FormatHex(PAIR_SEEN_MARK).c_str());
    WritePairStats(pair, userId, 1200, 7);
    bool gone = SearchPairUntil("search after delete", pair, hostSession, [](bool isFound, uint64_t, const matchmaking::Slots &) {
        return !isFound;
    });
    Check(gone, "after the host's delete a search no longer finds the session", "%s", FormatHex(hostSession).c_str());
    uint32_t hostState = 0;
    bool left = WaitForPair(pair, PAIR_WAIT, [pair, hostId, &hostState] {
        for (const presence::FriendEntry &entry : pair->friends.GetFriends()) {
            if (entry.userId == hostId) {
                hostState = entry.state;
                return entry.sessionId == presence::SessionId{};
            }
        }
        return false;
    });
    Check(left, "the host's leaving of the session reaches the guest", "state 0x%08X, %u dequeues, %u items applied", static_cast<unsigned>(hostState),
          static_cast<unsigned>(pair->friends.GetDequeueCount()), static_cast<unsigned>(pair->friends.GetAppliedItemCount()));

    status::Begin("two users on one board");
    EnumeratePairBoard(pair, userId, hostId);
}

#endif

// One console of two: everything a role does between its sign-in and its sign-out.
void TestPair(logon::Logon *session, logon::Environment *environment, services::ServiceTransport *transport, logon::ConsoleTransport *datagrams,
              PulseLog *pulses, uint64_t userId)
{
    quietLog = true;
    static Pair pair(session, environment, transport, datagrams);
    activePair = &pair;
    extraStep = StepPairClients;
    pulses->SetNext(&pair.client);
    session->SetPulseSource(pulses);
#if defined(ONLINE_LOGON_PEER)
    // From here on the network's thread handles the gateway port's datagrams and steps the sessions, and the title
    // holds the network's lock around everything it does with the sign-in and its clients.
    bool stackStarted = pair.stack.Start();
    Check(stackStarted, "the interface for secure addresses is added and the network's thread takes the sessions' datagrams", "%s",
          stackStarted ? "started" : "not started");
    stepLock.emplace();
#endif
    if (BeginPair(&pair))
        RunPairRole(&pair, userId);
    PrintPairFriends(pair);
    Check(pair.friends.GetFailedDequeueCount() == 0, "no dequeue failed", "%u sent, %u failed, last code 0x%08X, %u items applied",
          static_cast<unsigned>(pair.friends.GetDequeueCount()), static_cast<unsigned>(pair.friends.GetFailedDequeueCount()),
          static_cast<unsigned>(pair.friends.GetLastDequeueCode()), static_cast<unsigned>(pair.friends.GetAppliedItemCount()));
    pair.friends.Stop();
    pair.sessions.Cancel();
    pair.boards.Cancel();
    pair.client.Stop();
    extraStep = nullptr;
    pulses->SetNext(nullptr);
#if defined(ONLINE_LOGON_PEER)
    stepLock.reset();
    pair.stack.Stop();
#endif
}

#endif

#if defined(ONLINE_LOGON_DUMP_ACCOUNTS)

// --- What the console's configuration sectors hold of accounts
//
// Nothing here prints a key or a signature: only whether each check holds.

// A text field of a stored record as far as its first NUL, with a mark when it has none.
std::string FormatTextField(std::span<const std::byte> field)
{
    std::string text;
    for (std::byte value : field) {
        char character = std::to_integer<char>(value);
        if (character == '\0')
            return text;
        text += character >= 0x20 && character < 0x7F ? character : '?';
    }
    return text + " (NO NUL)";
}

// A sector's frame and its checks; true when its payload was taken out.
bool DumpSector(keys::ConsoleAccess &console, uint32_t sectorIndex, const char *what, keys::SectorPayload *payload)
{
    std::array<std::byte, keys::SECTOR_BYTES> sector{};
    payload->fill(std::byte{0});
    if (!console.ReadSector(sectorIndex, sector)) {
        Info("accounts: sector %u (%s) at byte %llu of partition 0: READ FAILED", static_cast<unsigned>(sectorIndex), what,
             static_cast<unsigned long long>(keys::GetSectorByteOffset(sectorIndex)));
        return false;
    }
    std::span<const std::byte> bytes = sector;
    bool isZero = std::all_of(sector.begin(), sector.end(), [](std::byte value) {
        return value == std::byte{0};
    });
    uint32_t storedChecksum = xodk::online::ReadLittleEndian<uint32_t>(bytes, 0x1F8);
    uint32_t computedChecksum = keys::ComputeSectorChecksum(sector);
    keys::Result parsed = keys::ParseSector(sector, payload);
    Info("accounts: sector %u (%s) at byte %llu of partition 0: %s; magic 0x%08X (0x79132568 expected), version words %u and %u (not 0 expected), "
         "trailer 0x%08X (0xAA550000 expected), checksum stored 0x%08X computed 0x%08X (%s)%s",
         static_cast<unsigned>(sectorIndex), what, static_cast<unsigned long long>(keys::GetSectorByteOffset(sectorIndex)), keys::DescribeResult(parsed),
         static_cast<unsigned>(xodk::online::ReadLittleEndian<uint32_t>(bytes, 0x000)),
         static_cast<unsigned>(xodk::online::ReadLittleEndian<uint32_t>(bytes, 0x004)),
         static_cast<unsigned>(xodk::online::ReadLittleEndian<uint32_t>(bytes, 0x008)),
         static_cast<unsigned>(xodk::online::ReadLittleEndian<uint32_t>(bytes, 0x1FC)), static_cast<unsigned>(storedChecksum),
         static_cast<unsigned>(computedChecksum), storedChecksum == computedChecksum ? "equal" : "DIFFERENT", isZero ? "; every byte is 0" : "");
    return parsed == keys::Result::SUCCESS;
}

// The fields of a stored record that are not encrypted, and each rule of the stored form by itself.
void DumpRecordFields(const char *what, const keys::SectorPayload &payload)
{
    std::span<const std::byte> record = payload;
    bool isZero = std::all_of(record.begin(), record.begin() + keys::ACCOUNT_RECORD_BYTES, [](std::byte value) {
        return value == std::byte{0};
    });
    uint32_t flags = xodk::online::ReadLittleEndian<uint32_t>(record, 0x08);
    uint32_t options = xodk::online::ReadLittleEndian<uint32_t>(record, 0x1C);
    Info("accounts: %s: record as stored: user id %016llX, flags 0x%08X (%s), gamertag \"%s\", options 0x%08X (%s), domain \"%s\", realm \"%s\", "
         "stamp 0x%08X%s",
         what, static_cast<unsigned long long>(xodk::online::ReadLittleEndian<uint64_t>(record, 0x00)), static_cast<unsigned>(flags),
         flags == 0 ? "0 as a stored record must have" : "NOT 0: refused", FormatTextField(record.subspan(0x0C, 16)).c_str(),
         static_cast<unsigned>(options), (options & keys::OPTION_MEMORY_UNIT_MASK) == 0 ? "top four bits clear" : "TOP BITS SET: refused",
         FormatTextField(record.subspan(0x24, 20)).c_str(), FormatTextField(record.subspan(0x38, 24)).c_str(),
         static_cast<unsigned>(xodk::online::ReadLittleEndian<uint32_t>(record, 0x60)), isZero ? "; all 108 bytes are 0" : "");
}

// The sectors of one environment's set: the machine account, the sector no code reads, the user index and the eight
// user slots, each slot's record parsed with its own vector of the index whether the index marks it in use or not;
// a record whose signature fails is tried with the other vectors there are, to show a record that sits under
// another slot's vector.
void DumpAccountSet(keys::ConsoleAccess &console, const keys::ConsoleIdentity &identity, std::string_view tag, bool isRead)
{
    Info("accounts: --- the sectors of the %s environment (%s)", tag.empty() ? "retail" : "\"GSRV\"",
         isRead ? "the set this title's sign-in reads" : "not read by this title's sign-in");
    keys::SectorPayload payload;
    keys::AccountRecord account;
    if (DumpSector(console, keys::LocateSector(keys::MACHINE_ACCOUNT_SECTOR, tag), "machine account", &payload)) {
        keys::Result parsed = keys::ParseAccountRecord(payload, keys::ProtectMachineAccount(identity.hardDiskKey), &account);
        DumpRecordFields("machine account", payload);
        Info("accounts: machine account: %s", keys::DescribeResult(parsed));
    }
    keys::SectorPayload indexPayload;
    bool hasIndex = DumpSector(console, keys::LocateSector(keys::USER_INDEX_SECTOR, tag), "user index", &indexPayload);
    keys::UserIndex index = keys::ParseUserIndex(indexPayload);
    if (!hasIndex)
        Info("accounts: user index: its sector fails its checks, so no user account is loaded; the entries below are those of an all-zero index");
    for (uint32_t slot = 0; slot < keys::USER_SLOT_COUNT; slot++) {
        bool isVectorZero = index[slot].vector == keys::CipherVector{};
        Info("accounts: user index entry %u: in-use word 0x%08X (%s), vector %s%s", static_cast<unsigned>(slot),
             static_cast<unsigned>(index[slot].inUse), index[slot].inUse != 0 ? "in use" : "free: the slot is not read",
             FormatHex(index[slot].vector).c_str(), isVectorZero ? " (all 0)" : "");
    }
    std::span<const std::byte> rest = std::span(indexPayload).subspan(keys::USER_SLOT_COUNT * 12);
    bool isRestZero = std::all_of(rest.begin(), rest.end(), [](std::byte value) {
        return value == std::byte{0};
    });
    Info("accounts: user index: the %u payload bytes after the eight entries are %s", static_cast<unsigned>(rest.size()),
         isRestZero ? "all 0" : "NOT all 0");
    // The sector between the machine account and the index, which the sign-in never reads: shown as if it held a
    // record, to tell whether another program keeps an account there.
    if (DumpSector(console, keys::LocateSector(2, tag), "read by no code of the sign-in", &payload)) {
        size_t used = static_cast<size_t>(std::count_if(payload.begin(), payload.end(), [](std::byte value) {
            return value != std::byte{0};
        }));
        Info("accounts: sector 2 of the set: %u of its 492 payload bytes are not 0", static_cast<unsigned>(used));
        DumpRecordFields("sector 2 of the set, read as a record", payload);
        bool holds = keys::ParseAccountRecord(payload, keys::ProtectMachineAccount(identity.hardDiskKey), &account) != keys::Result::BAD_SIGNATURE;
        for (uint32_t slot = 0; slot < keys::USER_SLOT_COUNT; slot++)
            holds = holds || keys::ParseAccountRecord(payload, keys::ProtectUserAccount(identity.hardDiskKey, index[slot].vector), &account) !=
                                 keys::Result::BAD_SIGNATURE;
        Info("accounts: sector 2 of the set: %s", holds ? "a record's signature holds there" : "no record's signature holds there under any vector");
    }
    for (uint32_t slot = 0; slot < keys::USER_SLOT_COUNT; slot++) {
        char what[32];
        std::snprintf(what, sizeof(what), "user slot %u", static_cast<unsigned>(slot));
        if (!DumpSector(console, keys::LocateSector(keys::FIRST_USER_SECTOR + slot, tag), what, &payload))
            continue;
        DumpRecordFields(what, payload);
        keys::Result parsed = keys::ParseAccountRecord(payload, keys::ProtectUserAccount(identity.hardDiskKey, index[slot].vector), &account);
        Info("accounts: %s: with the vector of index entry %u: %s%s", what, static_cast<unsigned>(slot), keys::DescribeResult(parsed),
             parsed == keys::Result::SUCCESS && index[slot].inUse == 0 ? " (but the index marks the slot free, so it is not loaded)" : "");
        if (parsed != keys::Result::BAD_SIGNATURE)
            continue;
        // Which vector, if any, the record's signature holds under.
        for (uint32_t other = 0; other < keys::USER_SLOT_COUNT; other++) {
            if (other != slot &&
                keys::ParseAccountRecord(payload, keys::ProtectUserAccount(identity.hardDiskKey, index[other].vector), &account) != keys::Result::BAD_SIGNATURE)
                Info("accounts: %s: its signature holds with the vector of index entry %u", what, static_cast<unsigned>(other));
        }
        if (keys::ParseAccountRecord(payload, keys::ProtectMachineAccount(identity.hardDiskKey), &account) != keys::Result::BAD_SIGNATURE)
            Info("accounts: %s: its signature holds with the machine account's fixed vector", what);
        if (keys::ParseAccountRecord(payload, keys::ProtectMemoryUnitAccount(), &account) != keys::Result::BAD_SIGNATURE)
            Info("accounts: %s: its signature holds with a memory unit's keys", what);
    }
    std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> users;
    size_t count = keys::LoadUserAccounts(console, tag, identity.hardDiskKey, users);
    Info("accounts: the loader finds %u user accounts in this set", static_cast<unsigned>(count));
    for (size_t user = 0; user < count; user++) {
        Info("accounts: loaded user %u: id %016llX, gamertag \"%s\", stamp 0x%08X", static_cast<unsigned>(user),
             static_cast<unsigned long long>(users[user].userId), users[user].gamertag.data(), static_cast<unsigned>(users[user].stamp));
    }
}

void DumpAccounts(keys::ConsoleAccess &console, const keys::ConsoleIdentity &identity, const keys::TitleIdentity &title)
{
    std::string_view ownTag = title.environmentTag.data();
    bool isHardDiskKeyZero = identity.hardDiskKey == keys::ConsoleKey{};
    Info("accounts: the title's environment tag is \"%s\"; the hard-disk key the records are checked with is %s", title.environmentTag.data(),
         isHardDiskKeyZero ? "ALL ZERO" : "not zero");
    DumpAccountSet(console, identity, ownTag, true);
    DumpAccountSet(console, identity, ownTag.empty() ? std::string_view("GSRV") : std::string_view(), false);
    Info("accounts: memory units are not read: an account that is only on a memory unit is not found by this title");
}

#endif

void TestSignIn()
{
    status::Begin("the network");
    network::InitializeResult started = network::Initialize(nullptr);
    Check(started == network::InitializeResult::SUCCESS, "the network starts", "%s", network::DescribeInitializeResult(started));
    if (started != network::InitializeResult::SUCCESS)
        return;
    // With no DNS server named by the build the sign-in's names go to the console's own servers: those of its stored
    // network settings, else DHCP's.
    bool ownDns = ONLINE_LOGON_DNS[0] == '\0';
    std::optional<network::Ipv4Address> serviceDns = ownDns ? std::optional<network::Ipv4Address>{} : network::ParseAddress(ONLINE_LOGON_DNS);
    Check(ownDns || serviceDns.has_value(), "the service's DNS address is an address", "%s", ownDns ? "the console's own servers" : ONLINE_LOGON_DNS);
    if (!ownDns && !serviceDns.has_value())
        return;
    logon::IPv4Address dnsServer{};
    if (serviceDns.has_value())
        std::memcpy(dnsServer.data(), serviceDns->octets.data(), dnsServer.size());
    network::InterfaceAddresses addresses = network::GetAddresses();
    Info("console address %s, DNS servers %s and %s, sign-in names asked of %s", network::FormatAddress(addresses.address).c_str(),
         network::FormatAddress(addresses.primaryDns).c_str(), network::FormatAddress(addresses.secondaryDns).c_str(),
         ownDns ? "the console's own servers" : ONLINE_LOGON_DNS);

    status::Begin("the sign-in");
    logon::ConsoleTransport transport;
    logon::ConsoleResolver consoleResolver;
    logon::ConsoleResolver serviceResolver(dnsServer);
    logon::Resolver &resolver = ownDns ? static_cast<logon::Resolver &>(consoleResolver) : serviceResolver;
    keys::ConsoleAccess &console = keys::GetConsoleAccess();
    keys::ConsoleIdentity identity = console.ReadIdentity();
    keys::TitleIdentity title = console.ReadTitleIdentity();
    PrintIdentity(identity, title, transport);
#if defined(ONLINE_LOGON_DUMP_ACCOUNTS)
    DumpAccounts(console, identity, title);
#endif
    Check(keys::HasRetailCredentials(identity) || title.environmentTag[0] != '\0', "the console has credentials to sign in with", "%s",
          keys::HasRetailCredentials(identity) ? "its own" : "none of its own");
#if defined(ONLINE_LOGON_REAL_WRITES)
    logon::ConsoleEnvironment environment;
    ticket_cache::ConsoleCacheStorage tickets(title.environmentTag.data());
    keys::ConsoleAccess &records = console;
    Info("the sign-in writes the machine account, the ticket cache files and the clock");
#else
    OffsetClockEnvironment environment(ONLINE_LOGON_CLOCK_OFFSET);
    ticket_cache::MemoryCacheStorage tickets;
    MemorySectorConsole records(console);
    Info("the machine account, the ticket cache files and the clock are kept in memory");
#endif
    keys::AccountRecord storedAccount;
    keys::Result loaded = keys::LoadMachineAccount(records, title.environmentTag.data(), identity.hardDiskKey, &storedAccount);
    Info("stored machine account: %s", keys::DescribeResult(loaded));

    logon::Logon session({&transport, &resolver, &environment, &records, &tickets});
    PacketLog packets;
    session.SetPacketHandler(&packets);
    PulseLog pulseLog;
    session.SetPulseSource(&pulseLog);
    logon::Request request;
    request.serviceIds = SERVICE_IDS;
    // The first user account stored on the console signs in on the first port; with none stored the console signs in
    // alone.
    std::array<keys::AccountRecord, keys::USER_SLOT_COUNT> storedUsers{};
    size_t storedUserCount = keys::LoadUserAccounts(records, title.environmentTag.data(), identity.hardDiskKey, storedUsers);
    Info("%u user accounts stored on the console", static_cast<unsigned>(storedUserCount));
    for (size_t index = 0; index < storedUserCount; index++) {
        Info("stored user %u: \"%s\", id %016llX, domain \"%s\", realm \"%s\"", static_cast<unsigned>(index), storedUsers[index].gamertag.data(),
             static_cast<unsigned long long>(storedUsers[index].userId), storedUsers[index].domain.data(), storedUsers[index].realm.data());
    }
    if (storedUserCount > 0)
        request.users[0] = storedUsers[0];
#if defined(ONLINE_LOGON_SKIP_CACHE)
    request.useTicketCache = false;
#endif
    // Every sign-in after the first finds the machine account the first one stored and, unless the build says
    // otherwise, its tickets in the cache, so that it goes to the gateway at once.
    uint32_t droppedResponses = 0;
    int signInsWithDroppedResponses = 0;
    for (int signIn = 1; signIn <= ONLINE_LOGON_SIGN_INS; signIn++) {
        Info("sign-in %d of %d", signIn, ONLINE_LOGON_SIGN_INS);
        logon::Result result = session.Start(request, GetStepTime());
        Check(result == logon::Result::RUNNING, "the sign-in starts", "%s", logon::DescribeResult(result));
        auto began = std::chrono::steady_clock::now();
        if (result == logon::Result::RUNNING)
            result = RunSignIn(&session);
        PrintOutcome(session);
        // A response of the gateway that the sign-in dropped means a key exchange that did not check out.
        droppedResponses += session.GetDroppedResponseCount();
        if (session.GetDroppedResponseCount() > 0)
            signInsWithDroppedResponses++;
        Info("sign-in %d took %lld ms, %u datagrams to the Kerberos servers, %u to the gateway, %u responses of the gateway dropped; so far %u dropped "
             "in %d of %d sign-ins",
             signIn, static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()),
             static_cast<unsigned>(session.GetKerberosDatagramCount()), static_cast<unsigned>(session.GetGatewayDatagramCount()),
             static_cast<unsigned>(session.GetDroppedResponseCount()), static_cast<unsigned>(droppedResponses), signInsWithDroppedResponses, signIn);
#if !defined(ONLINE_LOGON_REAL_WRITES)
        Info("%d configuration sectors written, the clock set %d times (%lld s from the console's)", records.GetWriteCount(), environment.GetSetCount(),
             static_cast<long long>(environment.GetOffsetSeconds()));
#endif
        Check(result == logon::Result::ESTABLISHED, "the sign-in is established", "%s, service code 0x%08X, detail code 0x%08X",
              logon::DescribeResult(result), static_cast<unsigned>(session.GetServiceCode()), static_cast<unsigned>(session.GetDetailCode()));
        if (result != logon::Result::ESTABLISHED)
            return;
        Check(session.HasAssociation(), "the sign-in holds an association with the gateway", "%u datagrams to the gateway",
              static_cast<unsigned>(session.GetGatewayDatagramCount()));
        if (!session.HasAssociation())
            return;
        if (storedUserCount > 0) {
            const logon::UserInfo &user = session.GetUsers()[0];
            Check(user.userId == storedUsers[0].userId && user.code == 0, "the stored user is signed in", "\"%s\", id %016llX, code 0x%08X, flags 0x%08X",
                  storedUsers[0].gamertag.data(), static_cast<unsigned long long>(user.userId), static_cast<unsigned>(user.code),
                  static_cast<unsigned>(user.userFlags));
        }
        if (signIn < ONLINE_LOGON_SIGN_INS)
            session.SignOut();
    }

    if (storedUserCount > 0) {
        // The packets are printed first and then go to the services' calls and clients.
        logon::ConsoleTransport *datagrams = &transport;
        services::ServiceTransport transport(&session, &environment);
        packets.SetNext(&transport);
        session.SetPacketHandler(&packets);
#if defined(ONLINE_LOGON_PAIR)
        TestPair(&session, &environment, &transport, datagrams, &pulseLog, storedUsers[0].userId);
        session.SetPulseSource(&pulseLog);
        packets.SetNext(nullptr);
        session.SetPacketHandler(&packets);
        session.SignOut();
        Check(session.GetResult() == logon::Result::SIGNED_OUT && !session.HasAssociation(), "the sign-out ends the association", "%s",
              logon::DescribeResult(session.GetResult()));
        return;
#else
        TestPresence(&session, &environment, &transport, &pulseLog);
        session.SetPulseSource(&pulseLog);
#endif
#if defined(ONLINE_LOGON_MATCHMAKING)
        if (session.GetResult() == logon::Result::ESTABLISHED)
            TestMatchmaking(&session, &transport);
#endif
#if defined(ONLINE_LOGON_STATISTICS)
        if (session.GetResult() == logon::Result::ESTABLISHED)
            TestStatistics(&session, &transport, storedUsers[0].userId);
#endif
        packets.SetNext(nullptr);
    }
    session.SetPacketHandler(&packets);
    session.SetPulseSource(&pulseLog);

    status::Begin("the association");
    if (session.GetResult() != logon::Result::ESTABLISHED) {
        Check(false, "the sign-in is still established after the presence service", "%s", logon::DescribeResult(session.GetResult()));
        return;
    }
    WatchAssociation(&session, packets);
    session.SignOut();
    Check(session.GetResult() == logon::Result::SIGNED_OUT && !session.HasAssociation(), "the sign-out ends the association", "%s",
          logon::DescribeResult(session.GetResult()));
}

}  // namespace

int main()
{
    status::Start("online_logon", 4);
    TestSignIn();
    std::printf("online_logon: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
