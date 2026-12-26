// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Live friends test: one of two consoles whose users become friends at an online service, through the public API
// alone (<xodk/live/friends.hpp>, <xodk/live/statistics.hpp>, <xodk/live/sessions.hpp>). The build picks the role
// (LIVE_FRIENDS_ROLE); tests/live_friends/run_pair.py runs the two side by side.
//
//     first    signs in and watches its friends list. When the list holds a friend, it sees that friend leave it as
//              the second console removes the friendship. It sees the second user's request and declines it at once,
//              declines the next one 25 s after it showed, sees a third one and accepts it. It sees the friend's
//              state, hosts a session, names it in its own state and invites the friend: the first invitation is
//              declined, taken back and sent again, the second accepted. It writes its leaderboard entry, reads the
//              friend's values and the board's first page with both users on it, mutes the friend and ends the mute.
//              At last it removes the friend, waits for the second user's new request and accepts it, which leaves
//              the two friends
//     second   signs in and removes the first user (whose id and gamertag the runner hands it in a file beside the
//              title) from its list when it is there. It asks for a gamertag no user has, then asks the first user
//              by gamertag twice (the first user declines one at once and one after the second user has fetched the
//              service's verdict), asks again by id and sees that request accepted, and is refused a request by
//              gamertag at once. It publishes a state with title data, sees the first user's, is told
//              of the invitation, declines it, accepts the next one and finds the session it names. It writes its
//              leaderboard entry and reads the first user's values and the board. At last it sees the friend gone,
//              asks again and sees the request accepted
//
// The two keep in step through the service alone: each waits for what the other's calls make of its own list and of
// the board. Each check prints PASS or FAIL to the debug output ("live_friends: PASS ...") and the run ends with
// "live_friends: done, N passed, M failed". A sign-in writes to the console as every title's does: the machine
// account's configuration sector, the ticket cache and list files (whose sizes the run checks at its end) and, when
// a server says the clock is off, the clock. At the service the users' friends lists, mute lists and leaderboard
// entries change.

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <xodk.hpp>
#include <xodk/console/kernel.h>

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
    status::Report(good ? status::Verdict::PASS : status::Verdict::FAIL, "live_friends: %s %s (%s)\n", good ? "PASS" : "FAIL", check, detail);
}

void Info(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Info(const char *format, ...)
{
    char text[384];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    status::Report(status::Verdict::INFO, "live_friends: INFO %s\n", text);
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
// How long a request to a service may take: the request's own limit and a margin.
constexpr std::chrono::seconds REQUEST_LIMIT{40};
// How long a change of a user's friends may take: a request by gamertag waits a minute for the service's verdict.
constexpr std::chrono::seconds CHANGE_LIMIT{70};
// How long the first console waits for the second, which starts after it, to end a friendship that stands.
constexpr std::chrono::seconds REMOVAL_WAIT{90};
// How long a console waits for something the other console does.
constexpr std::chrono::seconds PAIR_WAIT{180};
// The controller port each console signs its user in on.
constexpr int PORT = 0;

// The board both users write to and one neither does, the further value each writes beside its rating, and what
// each writes: the second user ranks first.
constexpr uint32_t LEADERBOARD = 1;
constexpr uint32_t UNWRITTEN_LEADERBOARD = 2;
constexpr uint16_t STATISTIC_WINS = 1;
constexpr int64_t FIRST_RATING = 1500;
constexpr int32_t FIRST_WINS = 12;
constexpr int64_t SECOND_RATING = 2100;
constexpr int32_t SECOND_WINS = 40;
// The title data each user publishes with its state.
constexpr std::string_view FIRST_STATE_DATA = "hosting";
constexpr std::string_view SECOND_STATE_DATA = "lobby";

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
        Info("event: kind %u, result \"%s\", port %d, session %s", static_cast<unsigned>(event.kind), live::DescribeResult(event.result), event.port,
             FormatHex(event.session.bytes).c_str());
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
    if (LIVE_FRIENDS_DNS[0] == '\0') {
        Info("the service's names are asked of the console's own DNS servers");
        return true;
    }
    std::optional<network::Ipv4Address> server = network::ParseAddress(LIVE_FRIENDS_DNS);
    Check(server.has_value(), "the build's DNS server is an address", "%s", LIVE_FRIENDS_DNS);
    if (!server.has_value())
        return false;
    network::Ipv4Settings settings{};
    settings.mode = network::AddressMode::CONSOLE_SETTINGS;
    settings.primaryDns = *server;
    network::InitializeResult started = network::Initialize(&settings);
    Check(started == network::InitializeResult::SUCCESS, "the network starts with that DNS server", "%s", network::DescribeInitializeResult(started));
    return started == network::InitializeResult::SUCCESS;
}

// Signs the user in with the matchmaking and the statistics service. False when the sign-in does not stand.
bool SignIn(live::UserId user)
{
    live::SignInOptions options;
    options.players[PORT].user = user;
    options.statistics = true;
    live::Result started = live::StartSignIn(options);
    Check(started == live::Result::SUCCESS, "the sign-in starts", "%s", live::DescribeResult(started));
    if (started != live::Result::SUCCESS)
        return false;
    static_cast<void>(WaitFor(SIGN_IN_LIMIT, [] {
        return live::GetSignInState() != live::SignInState::SIGNING_IN;
    }));
    live::SignInState state = live::GetSignInState();
    Check(state == live::SignInState::SIGNED_IN, "the user is signed in", "%s, \"%s\", service code 0x%08X", DescribeState(state),
          live::DescribeResult(live::GetSignInResult()), static_cast<unsigned>(live::GetDiagnostics().serviceCode));
    live::Result presence = live::GetServiceStatus(live::Service::PRESENCE);
    live::Result statistics = live::GetServiceStatus(live::Service::STATISTICS);
    Check(presence == live::Result::SUCCESS, "the presence service can be used", "%s", live::DescribeResult(presence));
    Check(statistics == live::Result::SUCCESS, "the statistics service can be used", "%s", live::DescribeResult(statistics));
    return state == live::SignInState::SIGNED_IN;
}

// The user's friends list as it stands.
std::array<live::Friend, live::MAX_FRIENDS> friends;
size_t friendCount = 0;

// Reads the list; the entry of a user, or null.
const live::Friend *FindFriend(live::UserId user)
{
    friendCount = live::GetFriends(PORT, friends);
    for (size_t index = 0; index < friendCount; index++) {
        if (friends[index].id == user)
            return &friends[index];
    }
    return nullptr;
}

// A friend's entry as text, for a check's detail.
std::string DescribeFriend(const live::Friend *entry)
{
    if (entry == nullptr)
        return "not in the list";
    char text[256];
    std::snprintf(text, sizeof(text), "%s:%s%s%s%s%s%s%s%s%s title %08X session %s data %u bytes \"%.*s\"", entry->gamertag.data(),
                  entry->online ? " online" : "", entry->playing ? " playing" : "", entry->joinable ? " joinable" : "",
                  entry->requestSent ? " request-sent" : "", entry->requestReceived ? " request-received" : "", entry->inviteSent ? " invite-sent" : "",
                  entry->inviteReceived ? " invite-received" : "", entry->inviteAccepted ? " invite-accepted" : "",
                  entry->inviteRejected ? " invite-rejected" : "", static_cast<unsigned>(entry->titleId), FormatHex(entry->session.bytes).c_str(),
                  static_cast<unsigned>(entry->stateDataBytes), static_cast<int>(entry->stateDataBytes),
                  reinterpret_cast<const char *>(entry->stateData.data()));
    return text;
}

// Steps frames until the list's entry of a user meets the condition (null: the user is not in the list); returns
// whether it does within the limit.
template <typename Condition>
bool WaitForFriend(live::UserId user, std::chrono::milliseconds limit, Condition condition)
{
    return WaitFor(limit, [user, &condition] {
        return condition(FindFriend(user));
    });
}

// Runs a change of the user's that has started to its end; returns its result.
// The result of a request by gamertag, once the service's verdict has come or its minute has passed.
live::Result FinishGamertagRequest(live::Result started)
{
    if (started != live::Result::SUCCESS)
        return started;
    static_cast<void>(WaitFor(CHANGE_LIMIT, [] {
        return live::GetGamertagRequestResult(PORT) != live::Result::RUNNING;
    }));
    return live::GetGamertagRequestResult(PORT);
}

live::Result FinishChange(live::Result started)
{
    if (started != live::Result::SUCCESS)
        return started;
    static_cast<void>(WaitFor(CHANGE_LIMIT, [] {
        return live::GetFriendsRequestResult(PORT) != live::Result::RUNNING;
    }));
    return live::GetFriendsRequestResult(PORT);
}

// Runs a statistics request that has started to its end; returns its result.
live::Result FinishStatistics(live::Result started)
{
    if (started != live::Result::SUCCESS)
        return started;
    static_cast<void>(WaitFor(REQUEST_LIMIT, [] {
        return live::GetStatisticsRequestResult() != live::Result::RUNNING;
    }));
    return live::GetStatisticsRequestResult();
}

// The reply buffer of a read and of a page.
std::array<std::byte, 2048> statisticsReply;

// Reads the user's own values on a board nobody writes to: the service holds none.
void ReadUnwrittenStatistics(live::UserId user)
{
    std::array<live::Statistic, 2> numbers = {live::Statistic{live::STATISTIC_RATING}, live::Statistic{STATISTIC_WINS}};
    live::StatisticEntry entry{user, UNWRITTEN_LEADERBOARD, numbers};
    live::Result read = FinishStatistics(live::StartReadStatistics(std::span(&entry, 1), statisticsReply));
    live::Statistic rating;
    live::Statistic wins;
    bool readBoth = read == live::Result::SUCCESS && live::GetReadStatistic(0, 0, &rating) && live::GetReadStatistic(0, 1, &wins);
    // A service answers a value nobody wrote without a type or as a typed zero: Live passes on what it sent.
    bool areAbsent = rating.kind == live::StatisticKind::NONE && wins.kind == live::StatisticKind::NONE;
    bool areZero = rating.kind != live::StatisticKind::NONE && rating.integer == 0 && wins.kind != live::StatisticKind::NONE && wins.integer == 0;
    Check(readBoth && (areAbsent || areZero), "a read of an entry nobody wrote gives no values, or values of 0",
          "%s: the service sent %s (rating kind %u value %" PRId64 ", wins kind %u value %" PRId64 ")", live::DescribeResult(read),
          areAbsent ? "no values" : "typed zeros", static_cast<unsigned>(rating.kind), rating.integer, static_cast<unsigned>(wins.kind), wins.integer);
}

// Writes the user's rating and wins to the board.
void WriteOwnStatistics(live::UserId user, int64_t rating, int32_t wins)
{
    status::Begin("the user's leaderboard entry");
    std::array<live::Statistic, 2> values = {live::Statistic{live::STATISTIC_RATING, live::StatisticKind::INTEGER_64, rating, 0},
                                             live::Statistic{STATISTIC_WINS, live::StatisticKind::INTEGER_32, wins, 0}};
    live::StatisticEntry entry{user, LEADERBOARD, values};
    live::Result written = FinishStatistics(live::StartWriteStatistics(std::span(&entry, 1)));
    Check(written == live::Result::SUCCESS, "the user's rating and wins are written to the board", "%s, service code 0x%08X", live::DescribeResult(written),
          static_cast<unsigned>(live::GetServiceCode()));
    live::Event done{};
    Check(TakeEvent(live::EventKind::STATISTICS_DONE, &done) && done.result == written, "the write's end is told as an event", "result \"%s\"",
          live::DescribeResult(done.result));
    ReadUnwrittenStatistics(user);
}

// Reads a user's rating and wins until the service holds the rating wanted, or the limit has passed.
void ReadStatisticsOf(live::UserId user, int64_t wantedRating, int32_t wantedWins, const char *whose)
{
    std::array<live::Statistic, 2> numbers = {live::Statistic{live::STATISTIC_RATING}, live::Statistic{STATISTIC_WINS}};
    live::StatisticEntry entry{user, LEADERBOARD, numbers};
    size_t needed = live::GetStatisticsReplyBytes(std::span(&entry, 1));
    live::Statistic rating;
    live::Statistic wins;
    live::Result read = live::Result::FAILED;
    bool readBoth = false;
    auto end = std::chrono::steady_clock::now() + PAIR_WAIT;
    do {
        read = FinishStatistics(live::StartReadStatistics(std::span(&entry, 1), statisticsReply));
        readBoth = read == live::Result::SUCCESS && live::GetReadStatistic(0, 0, &rating) && live::GetReadStatistic(0, 1, &wins);
        if (readBoth && rating.kind != live::StatisticKind::NONE && rating.integer == wantedRating)
            break;
        RunFrames(std::chrono::seconds(2));
    } while (std::chrono::steady_clock::now() < end);
    Check(needed <= statisticsReply.size() && readBoth && rating.kind == live::StatisticKind::INTEGER_64 && rating.integer == wantedRating &&
              wins.kind == live::StatisticKind::INTEGER_32 && wins.integer == wantedWins,
          whose, "%s: rating kind %u value %" PRId64 ", wins kind %u value %" PRId64 ", reply of %u bytes", live::DescribeResult(read),
          static_cast<unsigned>(rating.kind), rating.integer, static_cast<unsigned>(wins.kind), wins.integer, static_cast<unsigned>(needed));
}

// Reads the board's first page until it holds both users, or the limit has passed: the second user first.
void ReadLeaderboard(live::UserId firstUser, live::UserId secondUser)
{
    status::Begin("the board's first page");
    std::array<uint16_t, 1> numbers = {STATISTIC_WINS};
    live::LeaderboardOptions options;
    options.leaderboard = LEADERBOARD;
    options.maximumRows = 10;
    options.statisticNumbers = numbers;
    options.replyBuffer = statisticsReply;
    size_t needed = live::GetLeaderboardReplyBytes(options.maximumRows, numbers.size());
    live::Result read = live::Result::FAILED;
    auto end = std::chrono::steady_clock::now() + PAIR_WAIT;
    do {
        read = FinishStatistics(live::StartReadLeaderboard(options));
        if (read != live::Result::SUCCESS || live::GetLeaderboardRowCount() >= 2)
            break;
        RunFrames(std::chrono::seconds(2));
    } while (std::chrono::steady_clock::now() < end);
    Check(read == live::Result::SUCCESS && needed <= statisticsReply.size(), "a page of the board is read", "%s, service code 0x%08X, %u bytes needed",
          live::DescribeResult(read), static_cast<unsigned>(live::GetServiceCode()), static_cast<unsigned>(needed));
    size_t rowCount = live::GetLeaderboardRowCount();
    Check(rowCount == 2 && live::GetLeaderboardSize() == 2, "the board has both users", "%u rows of a board of %u", static_cast<unsigned>(rowCount),
          static_cast<unsigned>(live::GetLeaderboardSize()));
    live::LeaderboardRow top{};
    live::LeaderboardRow next{};
    bool hasRows = live::GetLeaderboardRow(0, &top) && live::GetLeaderboardRow(1, &next);
    Check(hasRows && top.user == secondUser && top.rank == 1 && top.rating == SECOND_RATING && next.user == firstUser && next.rank == 2 &&
              next.rating == FIRST_RATING,
          "the rows come in the order of the ratings, with user, rank and rating",
          "%016" PRIX64 " rank %u rating %" PRId64 ", %016" PRIX64 " rank %u rating %" PRId64, top.user, static_cast<unsigned>(top.rank), top.rating,
          next.user, static_cast<unsigned>(next.rank), next.rating);
    Check(hasRows && top.gamertag[0] != '\0' && next.gamertag[0] != '\0', "each row has its user's gamertag", "\"%s\", \"%s\"", top.gamertag.data(),
          next.gamertag.data());
    live::Statistic topWins;
    live::Statistic nextWins;
    bool hasValues = live::GetLeaderboardStatistic(0, 0, &topWins) && live::GetLeaderboardStatistic(1, 0, &nextWins);
    Check(hasValues && topWins.number == STATISTIC_WINS && topWins.integer == SECOND_WINS && nextWins.integer == FIRST_WINS,
          "each row has the further value asked for", "number %u: %" PRId64 " and %" PRId64, static_cast<unsigned>(topWins.number), topWins.integer,
          nextWins.integer);
}

#if defined(LIVE_FRIENDS_ROLE_FIRST)

// --- The first console

// The console's free memory in KB, as the kernel counts its free pages.
unsigned GetFreeKilobytes()
{
    MM_STATISTICS statistics{};
    statistics.Length = sizeof(statistics);
    MmQueryStatistics(&statistics);
    return static_cast<unsigned>(statistics.AvailablePages * 4);
}

// The blocks TakeMemory keeps, the newest first.
void *volatile keptBlocks = nullptr;

// With LIVE_FRIENDS_FREE_KB set, allocates the console's memory down to that much and keeps it: blocks of 256 KB,
// then of 4 KB, each written to so that it is the title's for good. The list is fetched first, so that the run starts
// as every run does.
void TakeMemory()
{
    constexpr unsigned WANTED_FREE_KB = LIVE_FRIENDS_FREE_KB;
    if (WANTED_FREE_KB == 0)
        return;
    RunFrames(std::chrono::seconds(6));
    unsigned before = GetFreeKilobytes();
    std::printf("live_friends: low memory: %u KB free, taking all but %u\n", before, WANTED_FREE_KB);
    size_t taken = 0;
    for (size_t blockBytes : {size_t{256} * 1024, size_t{4} * 1024}) {
        while (GetFreeKilobytes() > WANTED_FREE_KB + blockBytes / 1024) {
            void *block = std::malloc(blockBytes);
            if (block == nullptr)
                break;
            std::memset(block, 0x5A, blockBytes);
            // Each block holds the one before it: a block nothing refers to is one the compiler need not allocate.
            *static_cast<void **>(block) = keptBlocks;
            keptBlocks = block;
            taken += blockBytes;
        }
        std::printf("live_friends: low memory: %u KB taken in blocks of %u bytes, %u KB free\n", static_cast<unsigned>(taken / 1024),
                    static_cast<unsigned>(blockBytes), GetFreeKilobytes());
    }
    Info("low memory: %u KB were free, %u KB taken and kept, %u KB free now (%u KB wanted)", before, static_cast<unsigned>(taken / 1024),
         GetFreeKilobytes(), WANTED_FREE_KB);
}

// Hosts a session and names it in the user's state. False when the service made none.
bool HostSession(live::Session *session)
{
    status::Begin("the first user's session");
    live::SessionOptions options;
    options.slots.publicOpen = 3;
    options.slots.publicFilled = 1;
    live::Result started = live::StartCreateSession(options);
    live::Event done{};
    bool created = started == live::Result::SUCCESS && WaitForEvent(live::EventKind::SESSION_REQUEST_DONE, REQUEST_LIMIT, &done) &&
                   done.result == live::Result::SUCCESS && live::GetHostedSession(session);
    Check(created, "the first user hosts a session", "%s, then \"%s\"", live::DescribeResult(started), live::DescribeResult(done.result));
    if (!created)
        return false;
    live::UserState state;
    state.playing = true;
    state.joinable = true;
    state.session = session->id;
    state.data = std::as_bytes(std::span(FIRST_STATE_DATA));
    live::Result set = live::SetUserState(PORT, state);
    Check(set == live::Result::SUCCESS, "its state names the session", "%s, session %s", live::DescribeResult(set), FormatHex(session->id.bytes).c_str());
    return set == live::Result::SUCCESS;
}

// Invites the friend to the session; returns whether the invitation was taken by the service.
bool Invite(const live::Session &session, live::UserId friendId, const char *what)
{
    live::Result invited = FinishChange(live::InviteFriends(PORT, session.id, std::span(&friendId, 1)));
    const live::Friend *entry = FindFriend(friendId);
    Check(invited == live::Result::SUCCESS && entry != nullptr && entry->inviteSent, what, "%s; %s", live::DescribeResult(invited),
          DescribeFriend(entry).c_str());
    return invited == live::Result::SUCCESS;
}

// Waits for a request another user sent to show in the list; returns that user's id, 0 when none came.
live::UserId WaitForRequest()
{
    live::UserId asker = 0;
    static_cast<void>(WaitFor(PAIR_WAIT, [&asker] {
        friendCount = live::GetFriends(PORT, friends);
        for (size_t index = 0; index < friendCount && asker == 0; index++) {
            if (friends[index].requestReceived && !friends[index].requestSent)
                asker = friends[index].id;
        }
        return asker != 0;
    }));
    return asker;
}

// Accepts the request the list shows from a user and waits for the service to confirm the friend; returns whether
// it did.
bool AcceptRequest(live::UserId friendId)
{
    uint32_t notifications = live::GetNotifications(PORT);
    Check((notifications & live::NOTIFICATION_FRIEND_REQUEST) != 0, "the request is a notification", "notifications 0x%X",
          static_cast<unsigned>(notifications));
    live::Result accepted = FinishChange(live::AnswerFriendRequest(PORT, friendId, live::RequestAnswer::ACCEPT));
    Check(accepted == live::Result::SUCCESS, "the first user accepts the request", "%s, service code 0x%08X; %s", live::DescribeResult(accepted),
          static_cast<unsigned>(live::GetServiceCode()), DescribeFriend(FindFriend(friendId)).c_str());
    bool isFriend = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry != nullptr && !entry->requestReceived && !entry->requestSent;
    });
    Check(isFriend, "the service confirms the second user as a friend", "%s", DescribeFriend(FindFriend(friendId)).c_str());
    return isFriend;
}

void RunRole(live::UserId user)
{
    status::Begin("the first user's list");
    live::Result watching = live::WatchFriends(PORT);
    Check(watching == live::Result::SUCCESS, "the first user's list is watched", "%s", live::DescribeResult(watching));
    TakeMemory();
    // What the runner hands the second console.
    Info("pair: first user %016" PRIX64, user);
    Info("pair: first gamertag %s", live::GetUser(PORT).gamertag.data());
    Info("pair: first ready");
    // A friendship an earlier run or the service's data left standing is ended by the second console.
    if (live::GetFriends(PORT, friends) > 0) {
        bool isRemoved = WaitFor(REMOVAL_WAIT, [] {
            friendCount = live::GetFriends(PORT, friends);
            return friendCount == 0;
        });
        Check(isRemoved, "the friend the second user removed leaves the first user's list, without a new sign-in", "%u entries; %s",
              static_cast<unsigned>(friendCount), friendCount > 0 ? DescribeFriend(&friends[0]).c_str() : "none");
    }

    status::Begin("the second user's requests");
    live::UserId friendId = WaitForRequest();
    Check(friendId != 0, "the second user's request by gamertag shows in the first user's list", "%u entries; %s", static_cast<unsigned>(friendCount),
          DescribeFriend(FindFriend(friendId)).c_str());
    if (friendId == 0)
        return;
    // Declined at once: the second console may fetch the service's verdict on its request and the decline together.
    live::Result declined = FinishChange(live::AnswerFriendRequest(PORT, friendId, live::RequestAnswer::DECLINE));
    Check(declined == live::Result::SUCCESS && FindFriend(friendId) == nullptr, "the first user declines it at once, and the entry leaves the list",
          "%s; %s", live::DescribeResult(declined), DescribeFriend(FindFriend(friendId)).c_str());
    live::UserId askedSecond = WaitForRequest();
    Check(askedSecond == friendId, "the second user's second request by gamertag shows in the first user's list", "%s",
          DescribeFriend(FindFriend(friendId)).c_str());
    if (askedSecond != friendId)
        return;
    // Declined late: the second console has fetched the service's verdict on its request before the decline.
    RunFrames(std::chrono::seconds(25));
    declined = FinishChange(live::AnswerFriendRequest(PORT, friendId, live::RequestAnswer::DECLINE));
    Check(declined == live::Result::SUCCESS && FindFriend(friendId) == nullptr, "the first user declines that one later, and the entry leaves the list",
          "%s; %s", live::DescribeResult(declined), DescribeFriend(FindFriend(friendId)).c_str());
    live::UserId askedAgain = WaitForRequest();
    Check(askedAgain == friendId, "the second user's request by id shows in the first user's list", "%s", DescribeFriend(FindFriend(friendId)).c_str());
    if (askedAgain != friendId || !AcceptRequest(friendId))
        return;

    status::Begin("the friend's state");
    bool isSeen = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry != nullptr && entry->online && entry->playing;
    });
    const live::Friend *seen = FindFriend(friendId);
    Check(isSeen, "the first user sees the friend online and playing", "%s", DescribeFriend(seen).c_str());
    Check(isSeen && seen->titleId == xodk::title::GetTitleId(), "in this title", "title %08X", seen != nullptr ? static_cast<unsigned>(seen->titleId) : 0);
    bool hasData = isSeen && seen->stateDataBytes >= SECOND_STATE_DATA.size() &&
                   std::memcmp(seen->stateData.data(), SECOND_STATE_DATA.data(), SECOND_STATE_DATA.size()) == 0;
    Check(hasData, "with the title data the friend published", "%s", DescribeFriend(seen).c_str());

    live::Session session{};
    if (HostSession(&session)) {
        status::Begin("the invitations");
        events.clear();
        if (Invite(session, friendId, "the first user invites the friend, who shows as invited at once")) {
            bool rejected = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
                return entry != nullptr && entry->inviteRejected;
            });
            Check(rejected, "the friend's decline shows in the list", "%s", DescribeFriend(FindFriend(friendId)).c_str());
            live::Result revoked = FinishChange(live::RevokeInvites(PORT, session.id, {}));
            const live::Friend *afterRevoke = FindFriend(friendId);
            Check(revoked == live::Result::SUCCESS && afterRevoke != nullptr && !afterRevoke->inviteSent && !afterRevoke->inviteRejected,
                  "the first user takes its invitations back, which clears the friend's marks", "%s; %s", live::DescribeResult(revoked),
                  DescribeFriend(afterRevoke).c_str());
            // The friend's console needs a moment to take the end of the first invitation before the next one comes.
            RunFrames(std::chrono::seconds(8));
            if (Invite(session, friendId, "the first user invites the friend again")) {
                bool accepted2 = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
                    return entry != nullptr && entry->inviteAccepted;
                });
                Check(accepted2, "the friend's acceptance shows in the list", "%s", DescribeFriend(FindFriend(friendId)).c_str());
                // The friend then names the session in its state: seen in the user's own session, a friend has no
                // invitation marks, the acceptance included.
                live::SessionId ownSession = session.id;
                bool joined = WaitForFriend(friendId, PAIR_WAIT, [ownSession](const live::Friend *entry) {
                    return entry != nullptr && entry->session == ownSession && !entry->inviteSent && !entry->inviteAccepted && !entry->inviteRejected;
                });
                Check(joined, "the friend who joined is seen in the user's session, which ends the invitation's marks", "%s",
                      DescribeFriend(FindFriend(friendId)).c_str());
            }
        }
    }

    WriteOwnStatistics(user, FIRST_RATING, FIRST_WINS);
    ReadStatisticsOf(friendId, SECOND_RATING, SECOND_WINS, "the first user reads the friend's rating and wins");
    ReadLeaderboard(user, friendId);

    status::Begin("the mute list");
    std::array<live::UserId, live::MAX_MUTED_USERS> muted;
    size_t mutedBefore = live::GetMutedUsers(PORT, muted);
    // A mute of the friend that an earlier run or the service's data left standing is ended first.
    if (std::find(muted.begin(), muted.begin() + mutedBefore, friendId) != muted.begin() + mutedBefore) {
        live::Result cleared = FinishChange(live::UnmuteUser(PORT, friendId));
        size_t mutedLeft = live::GetMutedUsers(PORT, muted);
        Check(cleared == live::Result::SUCCESS && mutedLeft + 1 == mutedBefore, "a mute of the friend that stood before the run is ended", "%s, %u muted users",
              live::DescribeResult(cleared), static_cast<unsigned>(mutedLeft));
        mutedBefore = mutedLeft;
    }
    live::Result mutedResult = FinishChange(live::MuteUser(PORT, friendId));
    size_t mutedCount = live::GetMutedUsers(PORT, muted);
    bool isMuted = std::find(muted.begin(), muted.begin() + mutedCount, friendId) != muted.begin() + mutedCount;
    Check(mutedResult == live::Result::SUCCESS && isMuted && mutedCount == mutedBefore + 1, "the first user mutes the friend", "%s, %u muted users",
          live::DescribeResult(mutedResult), static_cast<unsigned>(mutedCount));
    live::Result unmuted = FinishChange(live::UnmuteUser(PORT, friendId));
    mutedCount = live::GetMutedUsers(PORT, muted);
    Check(unmuted == live::Result::SUCCESS && mutedCount == mutedBefore, "and ends the mute", "%s, %u muted users", live::DescribeResult(unmuted),
          static_cast<unsigned>(mutedCount));

    status::Begin("the friendship ended and made anew");
    // The second console reads the first user's board entry before the friendship ends.
    RunFrames(std::chrono::seconds(20));
    live::Result removed = FinishChange(live::RemoveFriend(PORT, friendId));
    Check(removed == live::Result::SUCCESS && FindFriend(friendId) == nullptr, "the first user removes the friend, who leaves the list at once", "%s; %s",
          live::DescribeResult(removed), DescribeFriend(FindFriend(friendId)).c_str());
    bool isAskedAgain = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry != nullptr && entry->requestReceived && !entry->requestSent;
    });
    Check(isAskedAgain, "the second user's new request shows in the first user's list", "%s", DescribeFriend(FindFriend(friendId)).c_str());
    if (isAskedAgain)
        static_cast<void>(AcceptRequest(friendId));
    live::Result deleted = live::StartDeleteSession(session.id);
    live::Event done{};
    bool isDeleted = deleted == live::Result::SUCCESS && WaitForEvent(live::EventKind::SESSION_REQUEST_DONE, REQUEST_LIMIT, &done);
    Info("the session's delete: %s, then \"%s\"", live::DescribeResult(deleted), isDeleted ? live::DescribeResult(done.result) : "no event");
    // The service passes the acceptance on to the second console.
    RunFrames(std::chrono::seconds(15));
    live::StopWatchingFriends(PORT);
}

#else

// --- The second console

// The first user's id and gamertag, which a test run names in a file beside the title, a line each; id 0 without
// the file.
struct Peer {
    live::UserId user = 0;
    std::string gamertag;
};

Peer ReadPeerFile()
{
    Peer peer;
    char text[96] = {};
    std::FILE *file = std::fopen("D:\\peer_user.txt", "rb");
    if (file == nullptr)
        return peer;
    size_t count = std::fread(text, 1, sizeof(text) - 1, file);
    std::fclose(file);
    std::string_view whole(text, count);
    size_t lineEnd = whole.find('\n');
    if (lineEnd == std::string_view::npos)
        return peer;
    std::string_view id = whole.substr(0, lineEnd);
    std::string_view name = whole.substr(lineEnd + 1);
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r' || name.back() == ' '))
        name.remove_suffix(1);
    live::UserId user = 0;
    std::from_chars_result parsed = std::from_chars(id.data(), id.data() + id.size(), user, 16);
    if (parsed.ec != std::errc() || parsed.ptr != id.data() + id.size())
        return peer;
    peer.user = user;
    peer.gamertag = name;
    return peer;
}

// The reply buffer of the search for the invitation's session.
std::array<std::byte, 4096> searchReply;

// Waits for an invitation from the friend that the list did not show before; returns whether one came, with its
// session.
bool WaitForInvite(live::UserId friendId, live::SessionId *session, uint64_t *inviteTime)
{
    uint64_t before = *inviteTime;
    bool invited = WaitForFriend(friendId, PAIR_WAIT, [before](const live::Friend *entry) {
        return entry != nullptr && entry->inviteReceived && entry->inviteTime != before;
    });
    const live::Friend *entry = FindFriend(friendId);
    if (invited) {
        *session = entry->session;
        *inviteTime = entry->inviteTime;
    }
    return invited;
}

// Asks the first user to be a friend and waits until that user has accepted; returns whether it did.
bool AskFirstUser(live::UserId friendId)
{
    events.clear();
    live::Result asked = FinishChange(live::RequestFriend(PORT, friendId));
    Check(asked == live::Result::SUCCESS, "the second user asks the first to be a friend", "%s, service code 0x%08X", live::DescribeResult(asked),
          static_cast<unsigned>(live::GetServiceCode()));
    live::Event done{};
    Check(TakeEvent(live::EventKind::FRIENDS_REQUEST_DONE, &done) && done.port == PORT && done.result == asked, "the request's end is told as an event",
          "port %d, result \"%s\"", done.port, live::DescribeResult(done.result));
    // The first user accepts at once: the request and its acceptance may reach this list together, so the entry
    // shows either as a request sent or as a friend already.
    bool isShown = WaitForFriend(friendId, REQUEST_LIMIT, [](const live::Friend *entry) {
        return entry != nullptr && !entry->requestReceived;
    });
    const live::Friend *shown = FindFriend(friendId);
    Check(isShown, "the request shows in the second user's list, as sent or as accepted already", "%s; %s", DescribeFriend(shown).c_str(),
          shown != nullptr && shown->requestSent ? "shown as sent" : "the acceptance came with the request");
    bool isFriend = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry != nullptr && !entry->requestSent && !entry->requestReceived;
    });
    Check(isFriend, "once the first user has accepted, it is a friend", "%s", DescribeFriend(FindFriend(friendId)).c_str());
    return isFriend;
}

void RunRole(live::UserId user)
{
    status::Begin("the second user's list");
    Peer peer = ReadPeerFile();
    live::UserId friendId = peer.user;
    Check(friendId != 0 && friendId != user && !peer.gamertag.empty(), "the run names the first user", "%016" PRIX64 " \"%s\"", friendId,
          peer.gamertag.c_str());
    if (friendId == 0)
        return;
    live::Result watching = live::WatchFriends(PORT);
    Check(watching == live::Result::SUCCESS, "the second user's list is watched", "%s", live::DescribeResult(watching));
    // The run starts from two users who are not friends: a friendship that stands is ended first.
    RunFrames(std::chrono::seconds(3));
    if (FindFriend(friendId) != nullptr) {
        live::Result removed = FinishChange(live::RemoveFriend(PORT, friendId));
        Check(removed == live::Result::SUCCESS && FindFriend(friendId) == nullptr, "the second user removes the first, who leaves the list at once",
              "%s; %s", live::DescribeResult(removed), DescribeFriend(FindFriend(friendId)).c_str());
        RunFrames(std::chrono::seconds(10));
    }

    status::Begin("requests by gamertag");
    live::Result unknown = FinishGamertagRequest(live::RequestFriendByGamertag(PORT, "NoSuchGamertag"));
    Check(unknown == live::Result::NOT_IN_LIST, "a request for a gamertag no user has ends as a user who is not there", "%s, service code 0x%08X",
          live::DescribeResult(unknown), static_cast<unsigned>(live::GetServiceCode()));
    Check(FindFriend(friendId) == nullptr && friendCount == 0, "and leaves the list empty", "%u entries", static_cast<unsigned>(friendCount));
    // The first user declines this request at once: its verdict and the decline may come together, so the entry
    // either shows as asked or has left the list already.
    live::Result early = FinishGamertagRequest(live::RequestFriendByGamertag(PORT, peer.gamertag));
    const live::Friend *earlyEntry = FindFriend(friendId);
    Check(early == live::Result::SUCCESS && (earlyEntry == nullptr || (earlyEntry->requestSent && !earlyEntry->requestReceived)),
          "a request by the first user's gamertag that is declined at once ends in success", "%s; %s", live::DescribeResult(early),
          earlyEntry != nullptr ? DescribeFriend(earlyEntry).c_str() : "the decline came with the verdict");
    bool isDeclinedEarly = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry == nullptr;
    });
    Check(isDeclinedEarly, "and leaves the second user's list without a new sign-in", "%s", DescribeFriend(FindFriend(friendId)).c_str());
    RunFrames(std::chrono::seconds(5));
    events.clear();
    live::Result named = FinishGamertagRequest(live::RequestFriendByGamertag(PORT, peer.gamertag));
    const live::Friend *asked = FindFriend(friendId);
    Check(named == live::Result::SUCCESS && asked != nullptr && asked->requestSent && !asked->requestReceived,
          "a second request by the first user's gamertag ends in success, with the user in the list as asked", "%s; %s", live::DescribeResult(named),
          DescribeFriend(asked).c_str());
    // The service may hand the request's list change out again while the request stands: it is told once.
    RunFrames(std::chrono::seconds(15));
    size_t doneCount = CountEvents(live::EventKind::GAMERTAG_REQUEST_DONE);
    size_t changedCount = CountEvents(live::EventKind::FRIENDS_CHANGED);
    Check(doneCount == 1 && changedCount <= 2 && live::GetGamertagRequestResult(PORT) == live::Result::SUCCESS,
          "the request's end is told once, and the list's change is not told over and over", "%u ends and %u list changes in 15 s, result \"%s\"",
          static_cast<unsigned>(doneCount), static_cast<unsigned>(changedCount), live::DescribeResult(live::GetGamertagRequestResult(PORT)));
    bool isDeclined = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry == nullptr;
    });
    Check(isDeclined, "once the first user has declined, the request leaves the second user's list without a new sign-in", "%s",
          DescribeFriend(FindFriend(friendId)).c_str());
    if (!AskFirstUser(friendId))
        return;
    live::Result again = live::RequestFriendByGamertag(PORT, peer.gamertag);
    Check(again == live::Result::ALREADY_IN_LIST, "a request by a friend's gamertag is refused at once", "%s", live::DescribeResult(again));

    status::Begin("the users' states");
    live::UserState state;
    state.playing = true;
    state.data = std::as_bytes(std::span(SECOND_STATE_DATA));
    live::Result set = live::SetUserState(PORT, state);
    Check(set == live::Result::SUCCESS, "the second user publishes its state", "%s", live::DescribeResult(set));
    bool isSeen = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry != nullptr && entry->online && entry->joinable;
    });
    const live::Friend *seen = FindFriend(friendId);
    Check(isSeen, "the second user sees the friend online, with a session friends can join", "%s", DescribeFriend(seen).c_str());
    live::SessionId friendSession = seen != nullptr ? seen->session : live::SessionId{};

    status::Begin("the invitations");
    live::SessionId invitedSession{};
    uint64_t inviteTime = 0;
    bool invited = WaitForInvite(friendId, &invitedSession, &inviteTime);
    Check(invited && invitedSession == friendSession, "the first user's invitation shows in the list, to the friend's session", "%s",
          DescribeFriend(FindFriend(friendId)).c_str());
    live::Event told{};
    Check(TakeEvent(live::EventKind::INVITE_RECEIVED, &told) && told.port == PORT, "and is told as an event", "port %d", told.port);
    uint32_t notifications = live::GetNotifications(PORT);
    Check((notifications & (live::NOTIFICATION_INVITE | live::NOTIFICATION_NEW_INVITE)) == (live::NOTIFICATION_INVITE | live::NOTIFICATION_NEW_INVITE),
          "and as a notification, new until it is acknowledged", "notifications 0x%X", static_cast<unsigned>(notifications));
    live::AcknowledgeNewInvite(PORT);
    Check((live::GetNotifications(PORT) & live::NOTIFICATION_NEW_INVITE) == 0, "acknowledged, it is no longer new", "notifications 0x%X",
          static_cast<unsigned>(live::GetNotifications(PORT)));
    if (invited) {
        live::Result declined = FinishChange(live::AnswerInvite(PORT, friendId, live::InviteAnswer::DECLINE));
        const live::Friend *afterDecline = FindFriend(friendId);
        Check(declined == live::Result::SUCCESS && afterDecline != nullptr && !afterDecline->inviteReceived, "the second user declines it", "%s; %s",
              live::DescribeResult(declined), DescribeFriend(afterDecline).c_str());
        bool invitedAgain = WaitForInvite(friendId, &invitedSession, &inviteTime);
        Check(invitedAgain, "the first user's second invitation shows in the list", "%s", DescribeFriend(FindFriend(friendId)).c_str());
        if (invitedAgain) {
            live::Result acceptedInvite = FinishChange(live::AnswerInvite(PORT, friendId, live::InviteAnswer::ACCEPT));
            Check(acceptedInvite == live::Result::SUCCESS, "the second user accepts it", "%s", live::DescribeResult(acceptedInvite));
            events.clear();
            live::Result finding = live::StartFindSession(invitedSession, searchReply);
            live::Event found{};
            bool isFound = finding == live::Result::SUCCESS && WaitForEvent(live::EventKind::SEARCH_DONE, REQUEST_LIMIT, &found) &&
                           found.result == live::Result::SUCCESS && live::GetSearchResultCount() == 1;
            live::SearchResult result{};
            Check(isFound && live::GetSearchResult(0, &result) && result.session == invitedSession, "the invitation's session is found at the service",
                  "%s, then \"%s\", %u results", live::DescribeResult(finding), live::DescribeResult(found.result),
                  static_cast<unsigned>(live::GetSearchResultCount()));
            // The first console sees the acceptance, then the second user in its session.
            RunFrames(std::chrono::seconds(8));
            live::UserState joined;
            joined.playing = true;
            joined.joinable = true;
            joined.session = invitedSession;
            joined.data = std::as_bytes(std::span(SECOND_STATE_DATA));
            live::Result named = live::SetUserState(PORT, joined);
            Check(named == live::Result::SUCCESS, "the second user names the session it joined in its state", "%s", live::DescribeResult(named));
        }
    }

    WriteOwnStatistics(user, SECOND_RATING, SECOND_WINS);
    ReadStatisticsOf(friendId, FIRST_RATING, FIRST_WINS, "the second user reads the friend's rating and wins");
    ReadLeaderboard(friendId, user);

    status::Begin("the friendship ended and made anew");
    bool isGone = WaitForFriend(friendId, PAIR_WAIT, [](const live::Friend *entry) {
        return entry == nullptr;
    });
    Check(isGone, "after the first user removed the second, the friend is gone from the second user's list", "%s",
          DescribeFriend(FindFriend(friendId)).c_str());
    if (isGone)
        static_cast<void>(AskFirstUser(friendId));
    live::StopWatchingFriends(PORT);
}

#endif

// In place of the checks (LIVE_FRIENDS_WATCH_SECONDS): the title stays signed in and writes what it sees every 10
// seconds, and what its own calls give every 30. The first user invites the friend 30 seconds in; the second
// declines that invitation at 130 seconds, removes the friend at 160 and asks again at 190, so that a run in which
// the service stops in between shows what crosses the stop. The events are written as they come (StepFrame).
void WatchSignIn(live::UserId user)
{
    static std::array<std::byte, 4096> findReply;
    live::Result watching = live::WatchFriends(PORT);
    Info("watch: the list is watched: %s", live::DescribeResult(watching));
#if defined(LIVE_FRIENDS_ROLE_FIRST)
    live::Session session{};
    bool hosting = HostSession(&session);
    Info("pair: first user %016" PRIX64, user);
    Info("pair: first gamertag %s", live::GetUser(PORT).gamertag.data());
    Info("pair: first ready");
#else
    static_cast<void>(user);
#endif
    live::UserId friendId = 0;
    auto start = std::chrono::steady_clock::now();
    for (int tick = 1; std::chrono::steady_clock::now() - start < std::chrono::seconds(LIVE_FRIENDS_WATCH_SECONDS); tick++) {
        RunFrames(std::chrono::seconds(10));
        long long elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
        live::Diagnostics diagnostics = live::GetDiagnostics();
        size_t count = live::GetFriends(PORT, friends);
        Info("watch: %lld s: %s, sign-in result \"%s\", presence \"%s\", matchmaking \"%s\", statistics \"%s\", %u pulse replies, %u datagrams to "
             "the gateway, service code 0x%08X; friend: %s",
             elapsed, DescribeState(live::GetSignInState()), live::DescribeResult(live::GetSignInResult()),
             live::DescribeResult(live::GetServiceStatus(live::Service::PRESENCE)), live::DescribeResult(live::GetServiceStatus(live::Service::MATCHMAKING)),
             live::DescribeResult(live::GetServiceStatus(live::Service::STATISTICS)), static_cast<unsigned>(diagnostics.pulseRepliesReceived),
             static_cast<unsigned>(diagnostics.gatewayDatagramsSent), static_cast<unsigned>(diagnostics.serviceCode),
             count > 0 ? DescribeFriend(&friends[0]).c_str() : "none");
        if (count > 0 && friendId == 0)
            friendId = friends[0].id;
#if defined(LIVE_FRIENDS_ROLE_FIRST)
        // 30 seconds in, an invitation to the friend, which the friend answers later.
        if (tick == 3 && friendId != 0)
            Info("watch: %lld s: the friend is invited: %s", elapsed, live::DescribeResult(live::InviteFriends(PORT, session.id, std::span(&friendId, 1))));
#else
        // The friend's invitation is declined 130 seconds in, the friend removed at 160 and asked again at 190.
        if (tick == 13 && friendId != 0)
            Info("watch: %lld s: the invitation is declined: %s", elapsed,
                 live::DescribeResult(live::AnswerInvite(PORT, friendId, live::InviteAnswer::DECLINE)));
        if (tick == 16 && friendId != 0)
            Info("watch: %lld s: the friend is removed: %s", elapsed, live::DescribeResult(live::RemoveFriend(PORT, friendId)));
        if (tick == 19 && friendId != 0)
            Info("watch: %lld s: the friend is asked again: %s", elapsed, live::DescribeResult(live::RequestFriend(PORT, friendId)));
#endif
        if (tick % 3 != 0)
            continue;
#if defined(LIVE_FRIENDS_ROLE_FIRST)
        // A new state every 30 seconds: its data counts up, which the friend's entry on the other console shows.
        char data[8];
        int length = std::snprintf(data, sizeof(data), "t%d", tick);
        live::UserState state;
        state.playing = true;
        state.joinable = hosting;
        state.session = session.id;
        state.data = std::as_bytes(std::span(data, static_cast<size_t>(length)));
        Info("watch: %lld s: the state's data becomes \"%s\": %s", elapsed, data, live::DescribeResult(live::SetUserState(PORT, state)));
#else
        // The friend's session, looked up at the service every 30 seconds.
        if (count == 0 || friends[0].session == live::SessionId{}) {
            Info("watch: %lld s: the friend's entry names no session to look up", elapsed);
            continue;
        }
        live::Result finding = live::StartFindSession(friends[0].session, findReply);
        live::Event found{};
        bool came = finding == live::Result::SUCCESS && WaitForEvent(live::EventKind::SEARCH_DONE, REQUEST_LIMIT, &found);
        Info("watch: %lld s: the friend's session is looked up: %s, then %s \"%s\", %u results", elapsed, live::DescribeResult(finding),
             came ? "the event came with" : "no event; the request's result is", live::DescribeResult(live::GetSearchRequestResult()),
             static_cast<unsigned>(live::GetSearchResultCount()));
#endif
    }
}

// The users' lists as files on the hard disk, in the sizes every title's client of the service keeps them in: the
// friends list, which the sign-in fetched and the watching changed, and on the first console the mute list, which a
// mute and its end went into.
void CheckListFiles()
{
    status::Begin("the lists on the hard disk");
    std::error_code error;
    uintmax_t friendsBytes = std::filesystem::file_size("E:\\CACHE\\LocalCache03.bin", error);
    Check(!error && friendsBytes == 98816, "the friends list is kept in its file on the hard disk", "%s, %llu bytes", error.message().c_str(),
          static_cast<unsigned long long>(friendsBytes));
#if defined(LIVE_FRIENDS_ROLE_FIRST)
    uintmax_t mutedBytes = std::filesystem::file_size("E:\\CACHE\\LocalCache04.bin", error);
    Check(!error && mutedBytes == 37376, "the mute list is kept in its file on the hard disk", "%s, %llu bytes", error.message().c_str(),
          static_cast<unsigned long long>(mutedBytes));
#endif
}

void TestFriends()
{
    live::SetLogLevel(live::LogLevel::STATES);
    live::AcceptedInvite accepted{};
    Check(!live::TakeAcceptedInvite(&accepted), "no invitation to this title was accepted in another one", "none stored");
    if (!StartNetwork())
        return;
    status::Begin("the sign-in");
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    size_t count = live::GetStoredUsers(stored);
    Check(count > 0 && !stored[0].requiresPasscode, "the console's hard disk holds an account without a pass code", "%u accounts",
          static_cast<unsigned>(count));
    if (count == 0 || stored[0].requiresPasscode)
        return;
    if (!SignIn(stored[0].id))
        return;
    events.clear();
    if (LIVE_FRIENDS_WATCH_SECONDS > 0)
        WatchSignIn(stored[0].id);
    else
        RunRole(stored[0].id);

#if defined(LIVE_FRIENDS_ROLE_FIRST)
    if (LIVE_FRIENDS_FREE_KB != 0)
        Info("low memory: %u KB free at the end of the run", GetFreeKilobytes());
#endif
    live::Diagnostics diagnostics = live::GetDiagnostics();
    Info("the network's thread has used %u bytes of its stack of %u", static_cast<unsigned>(diagnostics.networkStackUsedBytes),
         static_cast<unsigned>(diagnostics.networkStackBytes));
    // Every thread's stack, the console's memory and the heap, as the run leaves them.
    xodk::debug::output::PrintState();
    status::Begin("the end");
    live::SignOut();
    RunFrames(std::chrono::milliseconds(500));
    live::Shutdown();
    Check(live::Update() == live::SignInState::SIGNED_OUT, "after the shutdown Live is signed out", "%s", DescribeState(live::GetSignInState()));
    // A watch changes no list, so it leaves no file to check.
    if (LIVE_FRIENDS_WATCH_SECONDS == 0)
        CheckListFiles();
}

}  // namespace

int main()
{
    status::Start("live_friends", 0);
    TestFriends();
    std::printf("live_friends: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
