// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Live sign-in test: the first account stored on the console's hard disk signs in to the online service the
// console's network settings lead to (or the one whose DNS server the build names, LIVE_SIGNIN_DNS), through the public
// API alone (<xodk/live/live.hpp>). It checks what a title sees: the stored users, the sign-in's states, results and
// events, the signed-in user, the services, the NAT type and the console's public address, a user's state, the
// counters while the connection stands, the sign-out, a second sign-in from the cached tickets, a sign-in with a
// guest, the refusals that need no service, and the shutdown. Each check prints PASS or FAIL to the debug output
// ("live_signin: PASS ...") and the run ends with "live_signin: done, N passed, M failed".
//
// A sign-in writes to the console as every title's does: the machine account's configuration sector, the ticket
// cache files and, when a server says the clock is off, the clock.

#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>
#include <xodk.h>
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
    char detail[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    if (good)
        passed++;
    else
        failed++;
    status::Report(good ? status::Verdict::PASS : status::Verdict::FAIL, "live_signin: %s %s (%s)\n", good ? "PASS" : "FAIL", check, detail);
}

void Info(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Info(const char *format, ...)
{
    char text[384];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    status::Report(status::Verdict::INFO, "live_signin: INFO %s\n", text);
}

// --- Frames

// How often Live is stepped: a title steps it once a frame.
constexpr std::chrono::milliseconds FRAME{16};
// How long a sign-in may take before the test gives up on it: the sign-in's own limit and a margin.
constexpr std::chrono::seconds SIGN_IN_LIMIT{100};
// How long the title stays signed in and watches the connection.
constexpr std::chrono::seconds WATCH_TIME{LIVE_SIGNIN_WATCH_SECONDS};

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

// Steps Live a frame at a time until the sign-in is no longer under way; returns its state and how long that took.
live::SignInState FinishSignIn(std::chrono::milliseconds *taken)
{
    auto start = std::chrono::steady_clock::now();
    live::SignInState state = live::GetSignInState();
    while (state == live::SignInState::SIGNING_IN && std::chrono::steady_clock::now() - start < SIGN_IN_LIMIT) {
        state = live::Update();
        std::this_thread::sleep_for(FRAME);
    }
    *taken = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    return state;
}

// Steps Live for a while; returns the state of the last step.
live::SignInState RunFrames(std::chrono::milliseconds duration)
{
    auto end = std::chrono::steady_clock::now() + duration;
    live::SignInState state = live::Update();
    while (std::chrono::steady_clock::now() < end) {
        state = live::Update();
        std::this_thread::sleep_for(FRAME);
    }
    return state;
}

// Takes every waiting event, prints each and returns how many there were; *first is the first one's.
int TakeEvents(live::Event *first)
{
    int count = 0;
    live::Event event;
    while (live::NextEvent(&event)) {
        if (count == 0)
            *first = event;
        count++;
        Info("event %d: kind %u, result \"%s\"", count, static_cast<unsigned>(event.kind), live::DescribeResult(event.result));
    }
    return count;
}

void PrintDiagnostics(const char *when)
{
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Info("%s: %u datagrams to the ticket servers, %u to the gateway (%u of them packets), %u gateway responses dropped, %u pulse replies (%u "
         "dropped), %u events dropped, service code 0x%08X, detail code 0x%08X, ticket server error %d, longest lock hold %u us, longest wait "
         "of the network's thread %u us, which has used %u bytes of its stack of %u",
         when, static_cast<unsigned>(diagnostics.ticketDatagramsSent), static_cast<unsigned>(diagnostics.gatewayDatagramsSent),
         static_cast<unsigned>(diagnostics.packetsSent), static_cast<unsigned>(diagnostics.gatewayResponsesDropped),
         static_cast<unsigned>(diagnostics.pulseRepliesReceived), static_cast<unsigned>(diagnostics.pulseRepliesDropped),
         static_cast<unsigned>(diagnostics.eventsDropped), static_cast<unsigned>(diagnostics.serviceCode),
         static_cast<unsigned>(diagnostics.detailCode), static_cast<int>(diagnostics.ticketServerError),
         static_cast<unsigned>(diagnostics.longestLockHoldMicroseconds), static_cast<unsigned>(diagnostics.longestNetworkWaitMicroseconds),
         static_cast<unsigned>(diagnostics.networkStackUsedBytes), static_cast<unsigned>(diagnostics.networkStackBytes));
}

// --- The checks

// With a DNS server named by the build, starts the network with the console's settings and that server. False when
// that fails.
bool StartNetwork()
{
    if (LIVE_SIGNIN_DNS[0] == '\0') {
        Info("the service's names are asked of the console's own DNS servers");
        return true;
    }
    status::Begin("the network");
    std::optional<network::Ipv4Address> server = network::ParseAddress(LIVE_SIGNIN_DNS);
    Check(server.has_value(), "the build's DNS server is an address", "%s", LIVE_SIGNIN_DNS);
    if (!server.has_value())
        return false;
    network::Ipv4Settings settings{};
    settings.mode = network::AddressMode::CONSOLE_SETTINGS;
    settings.primaryDns = *server;
    network::InitializeResult started = network::Initialize(&settings);
    Check(started == network::InitializeResult::SUCCESS, "the network starts with that DNS server", "%s", network::DescribeInitializeResult(started));
    return started == network::InitializeResult::SUCCESS;
}

// What needs no service: the refusals of a sign-in that cannot start.
void TestRefusals(const live::StoredUser &user)
{
    status::Begin("sign-ins that cannot start");
    live::SignInOptions nobody;
    live::Result result = live::StartSignIn(nobody);
    Check(result == live::Result::INVALID_ARGUMENT, "a sign-in without a player is refused", "%s", live::DescribeResult(result));
    live::SignInOptions twice;
    twice.players[0].user = user.id;
    twice.players[2].user = user.id;
    result = live::StartSignIn(twice);
    Check(result == live::Result::INVALID_ARGUMENT, "one user on two ports is refused", "%s", live::DescribeResult(result));
    live::SignInOptions unknown;
    unknown.players[0].user = user.id ^ 0x0000000000F00000;
    result = live::StartSignIn(unknown);
    Check(result == live::Result::NO_ACCOUNT, "a user that is not stored on the console is refused", "%s", live::DescribeResult(result));
    live::SignInOptions guestAlone;
    guestAlone.players[1].guestOfPort = 0;
    result = live::StartSignIn(guestAlone);
    Check(result == live::Result::INVALID_ARGUMENT, "a guest without its user is refused", "%s", live::DescribeResult(result));
    Check(live::GetSignInState() == live::SignInState::SIGNED_OUT && live::Update() == live::SignInState::SIGNED_OUT, "none of them starts a sign-in",
          "%s", DescribeState(live::GetSignInState()));
    live::UserState idle;
    result = live::SetUserState(0, idle);
    Check(result == live::Result::NOT_SIGNED_IN, "a user's state cannot be set before the sign-in", "%s", live::DescribeResult(result));
    Check(xodk_live_get_sign_in_state() == XODK_LIVE_SIGNED_OUT && xodk_live_get_nat_type() == XODK_LIVE_NAT_UNKNOWN,
          "the C API says the same", "state %d, NAT type %d", static_cast<int>(xodk_live_get_sign_in_state()), static_cast<int>(xodk_live_get_nat_type()));
}

// Starts a sign-in, runs it and checks that it ends signed in with one event. False when it does not.
bool SignIn(const live::SignInOptions &options, const char *what)
{
    live::Result started = live::StartSignIn(options);
    Check(started == live::Result::SUCCESS, "the sign-in starts", "%s: %s", what, live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return false;
    Check(live::GetSignInState() == live::SignInState::SIGNING_IN && live::GetSignInResult() == live::Result::RUNNING, "it is under way", "%s, \"%s\"",
          DescribeState(live::GetSignInState()), live::DescribeResult(live::GetSignInResult()));
    std::chrono::milliseconds taken{0};
    live::SignInState state = FinishSignIn(&taken);
    PrintDiagnostics(what);
    Check(state == live::SignInState::SIGNED_IN && live::GetSignInResult() == live::Result::SUCCESS, "the sign-in ends signed in",
          "%s after %lld ms, \"%s\", service code 0x%08X", DescribeState(state), static_cast<long long>(taken.count()),
          live::DescribeResult(live::GetSignInResult()), static_cast<unsigned>(live::GetServiceCode()));
    live::Event event{};
    int events = TakeEvents(&event);
    Check(events == 1 && event.kind == (state == live::SignInState::SIGNED_IN ? live::EventKind::SIGNED_IN : live::EventKind::SIGN_IN_ENDED),
          "it leaves one event", "%d events, the first of kind %u with \"%s\"", events, static_cast<unsigned>(event.kind),
          live::DescribeResult(event.result));
    return state == live::SignInState::SIGNED_IN;
}

// Signs out and checks the state and the event.
void SignOut()
{
    live::SignOut();
    live::Event event{};
    int events = TakeEvents(&event);
    Check(live::GetSignInState() == live::SignInState::SIGNED_OUT && live::GetSignInResult() == live::Result::SUCCESS, "the sign-out ends the sign-in",
          "%s, \"%s\"", DescribeState(live::GetSignInState()), live::DescribeResult(live::GetSignInResult()));
    Check(events == 1 && event.kind == live::EventKind::SIGN_IN_ENDED && event.result == live::Result::SUCCESS, "it leaves one event that says so",
          "%d events, the first of kind %u with \"%s\"", events, static_cast<unsigned>(event.kind), live::DescribeResult(event.result));
    Check(live::GetUser(0).id == 0 && live::GetNATType() == live::NATType::UNKNOWN, "no user and no NAT type are left", "user id %016llX, NAT type \"%s\"",
          static_cast<unsigned long long>(live::GetUser(0).id), live::DescribeNATType(live::GetNATType()));
    // The frames after it send what is left.
    static_cast<void>(RunFrames(std::chrono::milliseconds(500)));
}

// The first sign-in: the user, the services, the connection, a user's state, and the connection while it stands.
void TestFirstSignIn(const live::StoredUser &stored)
{
    status::Begin("the sign-in");
    live::SignInOptions options;
    options.players[0].user = stored.id;
    if (!SignIn(options, "first sign-in"))
        return;

    status::Begin("the signed-in user");
    live::SignedInUser user = live::GetUser(0);
    Check(user.id == stored.id && user.gamertag == stored.gamertag && user.guestNumber == 0, "the stored user is signed in on port 0",
          "\"%s\", id %016llX, guest number %u", user.gamertag.data(), static_cast<unsigned long long>(user.id), static_cast<unsigned>(user.guestNumber));
    Info("the user %s voice, %s purchase, %s, %s", user.mayUseVoice ? "may use" : "may not use", user.mayPurchase ? "may" : "may not",
         user.hasMessage ? "has a message" : "has no message", user.needsAccountManagement ? "needs account management" : "needs no account management");
    Check(!user.needsAccountManagement, "the service signed the user in", "needs account management: %s", user.needsAccountManagement ? "yes" : "no");
    Check(live::GetUser(1).id == 0 && live::GetUser(2).id == 0 && live::GetUser(3).id == 0, "the other ports are empty", "ids %016llX %016llX %016llX",
          static_cast<unsigned long long>(live::GetUser(1).id), static_cast<unsigned long long>(live::GetUser(2).id),
          static_cast<unsigned long long>(live::GetUser(3).id));
    live::Result matchmaking = live::GetServiceStatus(live::Service::MATCHMAKING);
    live::Result statistics = live::GetServiceStatus(live::Service::STATISTICS);
    Check(matchmaking == live::Result::SUCCESS, "the matchmaking service can be used", "%s", live::DescribeResult(matchmaking));
    Check(statistics == live::Result::SERVICE_NOT_GRANTED, "the statistics service, not asked for, cannot", "%s", live::DescribeResult(statistics));

    status::Begin("the connection");
    live::NATType type = live::GetNATType();
    Check(type != live::NATType::UNKNOWN, "the NAT type is known", "%s", live::DescribeNATType(type));
    live::ConnectionInfo connection = live::GetConnectionInfo();
    Check(connection.publicPort != 0 && connection.publicAddress != network::ANY_ADDRESS, "the service names the console's public address",
          "%s port %u, upstream limit %u bits/s", network::FormatAddress(connection.publicAddress).c_str(), static_cast<unsigned>(connection.publicPort),
          static_cast<unsigned>(connection.upstreamLimitBitsPerSecond));

    status::Begin("the user's state");
    static constexpr std::array<std::byte, 4> DATA = {std::byte{'X'}, std::byte{'O'}, std::byte{'D'}, std::byte{'K'}};
    live::UserState playing;
    playing.playing = true;
    playing.data = DATA;
    live::Result set = live::SetUserState(0, playing);
    Check(set == live::Result::SUCCESS, "the user's state is set", "%s: playing, 4 bytes of data", live::DescribeResult(set));
    static constexpr std::array<std::byte, live::MAX_STATE_DATA_BYTES + 1> TOO_MUCH{};
    playing.data = TOO_MUCH;
    set = live::SetUserState(0, playing);
    Check(set == live::Result::INVALID_ARGUMENT, "too much state data is refused", "%s", live::DescribeResult(set));
    live::UserState idle;
    set = live::SetUserState(1, idle);
    Check(set == live::Result::NOT_SIGNED_IN, "the state of an empty port is refused", "%s", live::DescribeResult(set));

    // The gateway answers the console's pulses while the connection stands.
    uint32_t repliesBefore = live::GetDiagnostics().pulseRepliesReceived;
    live::SignInState state = RunFrames(WATCH_TIME);
    PrintDiagnostics("after the watch");
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Check(state == live::SignInState::SIGNED_IN, "the sign-in stands", "%s after %lld s, \"%s\"", DescribeState(state),
          static_cast<long long>(WATCH_TIME.count()), live::DescribeResult(live::GetSignInResult()));
    Check(diagnostics.pulseRepliesReceived > repliesBefore && diagnostics.pulseRepliesDropped == 0, "the gateway answers the console's pulses",
          "%u pulse replies in the watch, %u dropped", static_cast<unsigned>(diagnostics.pulseRepliesReceived - repliesBefore),
          static_cast<unsigned>(diagnostics.pulseRepliesDropped));
    live::Event event{};
    int events = TakeEvents(&event);
    Check(events == 0, "the watch brings no event", "%d events", events);
    Info("NAT type after the watch: \"%s\"", live::DescribeNATType(live::GetNATType()));
    SignOut();
}

// A second sign-in of the same user: the machine account and the tickets of the first are on the hard disk.
void TestSecondSignIn(const live::StoredUser &stored)
{
    status::Begin("a second sign-in");
    live::SignInOptions options;
    options.players[0].user = stored.id;
    if (!SignIn(options, "second sign-in"))
        return;
    uint32_t ticketDatagrams = live::GetDiagnostics().ticketDatagramsSent;
    Check(ticketDatagrams == 0, "it uses the tickets the first one cached", "%u datagrams to the ticket servers", static_cast<unsigned>(ticketDatagrams));
    Check(live::GetUser(0).id == stored.id, "the user is signed in again", "id %016llX", static_cast<unsigned long long>(live::GetUser(0).id));
    SignOut();
}

// The user with a guest on the port beside it.
void TestGuest(const live::StoredUser &stored)
{
    status::Begin("a sign-in with a guest");
    live::SignInOptions options;
    options.players[0].user = stored.id;
    options.players[1].guestOfPort = 0;
    if (!SignIn(options, "sign-in with a guest"))
        return;
    live::SignedInUser guest = live::GetUser(1);
    Check(guest.id == stored.id && guest.guestNumber == 1 && guest.gamertag == stored.gamertag, "the guest is on port 1 as its user's first guest",
          "\"%s\", id %016llX, guest number %u", guest.gamertag.data(), static_cast<unsigned long long>(guest.id), static_cast<unsigned>(guest.guestNumber));
    Check(!guest.mayUseVoice && !guest.mayPurchase, "a guest has neither voice nor purchases", "voice %s, purchases %s", guest.mayUseVoice ? "yes" : "no",
          guest.mayPurchase ? "yes" : "no");
    Check(live::GetUser(0).id == stored.id && live::GetUser(0).guestNumber == 0, "its user is on port 0", "guest number %u",
          static_cast<unsigned>(live::GetUser(0).guestNumber));
    live::UserState idle;
    live::Result set = live::SetUserState(1, idle);
    Check(set == live::Result::GUEST_NOT_ALLOWED, "a guest's state cannot be set", "%s", live::DescribeResult(set));
    live::SignInState state = RunFrames(std::chrono::seconds(6));
    Check(state == live::SignInState::SIGNED_IN, "the sign-in stands", "%s, \"%s\"", DescribeState(state), live::DescribeResult(live::GetSignInResult()));
    SignOut();
}

// With LIVE_SIGNIN_BUSY_SECONDS: sign-ins that each stand for ten seconds with a new user's state every second, one
// after the other, so that the network has traffic for the whole time.
void KeepBusy(const live::StoredUser &stored)
{
    if (LIVE_SIGNIN_BUSY_SECONDS == 0)
        return;
    status::Begin("the busy time");
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(LIVE_SIGNIN_BUSY_SECONDS);
    int rounds = 0;
    int signedIn = 0;
    live::SignInOptions options;
    options.players[0].user = stored.id;
    while (std::chrono::steady_clock::now() < end) {
        rounds++;
        if (live::StartSignIn(options) != live::Result::SUCCESS) {
            static_cast<void>(RunFrames(std::chrono::seconds(1)));
            continue;
        }
        std::chrono::milliseconds taken{0};
        if (FinishSignIn(&taken) == live::SignInState::SIGNED_IN) {
            signedIn++;
            for (uint8_t second = 0; second < 10; second++) {
                std::array<std::byte, 2> data = {std::byte{'b'}, static_cast<std::byte>('0' + second)};
                live::UserState state;
                state.playing = (second & 1) != 0;
                state.data = data;
                static_cast<void>(live::SetUserState(0, state));
                static_cast<void>(RunFrames(std::chrono::seconds(1)));
            }
        }
        live::SignOut();
        static_cast<void>(RunFrames(std::chrono::milliseconds(500)));
        live::Event event{};
        static_cast<void>(TakeEvents(&event));
    }
    PrintDiagnostics("after the busy time");
    Check(signedIn == rounds, "every sign-in of the busy time ended signed in", "%d of %d in %d s", signedIn, rounds, LIVE_SIGNIN_BUSY_SECONDS);
}

void TestLive()
{
    live::SetLogLevel(live::LogLevel::STEPS);
    if (!StartNetwork())
        return;
    status::Begin("the stored users");
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    for (size_t index = 0; index < count; index++) {
        Info("stored user %u: \"%s\", id %016llX%s", static_cast<unsigned>(index), stored[index].gamertag.data(),
             static_cast<unsigned long long>(stored[index].id), stored[index].requiresPasscode ? ", with a pass code" : "");
    }
    Check(count > 0, "the console's hard disk holds an account", "%u accounts", static_cast<unsigned>(count));
    if (count == 0)
        return;
    const live::StoredUser &user = stored[0];
    Check(!user.requiresPasscode, "the first account has no pass code", "the test signs it in without one");
    if (user.requiresPasscode)
        return;
    static constexpr std::array<live::PasscodeInput, live::PASSCODE_INPUTS> INPUTS = {live::PasscodeInput::X, live::PasscodeInput::Y,
                                                                                       live::PasscodeInput::X, live::PasscodeInput::Y};
    Check(live::CheckPasscode(user.id, INPUTS), "an account without a pass code checks with any inputs", "four inputs");
    Check(!live::CheckPasscode(user.id ^ 0x0000000000F00000, INPUTS), "an account that is not stored does not", "four inputs");

    TestRefusals(user);
    TestFirstSignIn(user);
    TestSecondSignIn(user);
    TestGuest(user);

    status::Begin("the shutdown");
    live::Shutdown();
    Check(live::Update() == live::SignInState::SIGNED_OUT && live::GetSignInState() == live::SignInState::SIGNED_OUT, "after the shutdown Live is signed out",
          "%s", DescribeState(live::GetSignInState()));
    live::SignInOptions options;
    options.players[0].user = user.id;
    if (SignIn(options, "sign-in after the shutdown"))
        SignOut();
    KeepBusy(user);
    live::Shutdown();
}

}  // namespace

int main()
{
    status::Start("live_signin", 0);
    if (LIVE_SIGNIN_STATE_LINES > 0)
        xodk::debug::output::StartStateLines(LIVE_SIGNIN_STATE_LINES);
    TestLive();
    xodk::debug::output::PrintState();
    xodk::debug::output::StopStateLines();
    std::printf("live_signin: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
