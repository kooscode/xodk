// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the live area's own files share: the objects one sign-in is made of, the lock that guards them, the events and
// the log (live.cpp), and the part each of the other files has in each step of the sign-in: the sessions'
// (sessions.cpp), the friends' (friends.cpp) and the leaderboards' (statistics.cpp).
//
// On a console the network's thread works on the sign-in's objects too: it hands them the datagrams as they arrive and
// steps the associations between consoles (online/sessions/console_stack.h). Every call into one of the objects is
// therefore made while a ServiceLock exists, and nothing that waits is called while one does: no read or write of the
// hard disk and no key exchange's arithmetic. The sign-in leaves those as slow work, which live.cpp runs with the lock
// released (logon::Logon::RunSlowWork, the one call made without a ServiceLock), and so does the friends' part, whose
// lists live in files on the hard disk (RunFriendsDiskWork). What only the title's thread touches (the sign-in's
// state and result, the events, the sessions' tables in sessions.cpp, the friends lists in friends.cpp) needs no
// lock.

#pragma once

#include <array>
#include <cstddef>
#include <xodk/live/live.hpp>
#include "live/services.h"
#include "online/matchmaking/matchmaking.h"
#include "online/presence/presence.h"
#include "online/services/services.h"
#include "online/sessions/quality.h"
#include "online/statistics/statistics.h"

namespace xodk::live {

// --- The sign-in

// The buffers the two matchmaking clients build their requests in: a session with its attributes, and a search with
// its parameters.
inline constexpr size_t HOST_REQUEST_BYTES = 4096;
inline constexpr size_t SEARCH_REQUEST_BYTES = 2048;
// The buffer the statistics client builds its requests in: a write's entries, a read's numbers.
inline constexpr size_t STATISTICS_REQUEST_BYTES = 4096;

// What a sign-in is made of. Made by the first StartSignIn and kept until Shutdown: the sign-in keeps the console's
// NAT type across sign-ins, the matchmaking client the sessions the console hosts, the Peers the registered keys.
struct SignIn {
    explicit SignIn(const online::logon::Interfaces &interfaces);

    online::logon::Logon logon;
    online::services::ServiceTransport transport;
    online::presence::Presence users;
    std::array<std::byte, HOST_REQUEST_BYTES> hostRequest{};
    std::array<std::byte, SEARCH_REQUEST_BYTES> searchRequest{};
    online::matchmaking::Matchmaking host;    // creates, updates and deletes: one request at a time
    online::matchmaking::Matchmaking search;  // searches: one at a time, beside a request of the host's
    online::sessions::Peers peers;
    online::sessions::Quality quality;
    std::array<std::byte, STATISTICS_REQUEST_BYTES> statisticsRequest{};
    online::statistics::Statistics boards;  // writes, reads, pages and resets: one request at a time
    online::logon::Environment *environment;  // the console's clock, for the time an invitation is accepted at
};

// The sign-in; null before the first StartSignIn and after Shutdown.
[[nodiscard]] SignIn *GetSignIn();

// True while the title is signed in.
[[nodiscard]] bool IsSignedIn();

// Holds the lock that guards the sign-in's objects from its construction to its destruction.
class ServiceLock {
public:
    ServiceLock();
    ~ServiceLock();
    ServiceLock(const ServiceLock &) = delete;
    ServiceLock &operator=(const ServiceLock &) = delete;
};

// --- Results, events and the log

// The result of a failure a service names by a code: the ones a title acts on have results of their own, and any other
// is kept for GetServiceCode.
[[nodiscard]] Result ResultOfServiceCode(uint32_t code);

// The result of a request that got no reply, from how its connection to the service ended.
[[nodiscard]] Result ResultOfCall(online::services::CallResult ended);

// True for a port (0 to PORT_COUNT - 1) with a user of its own in the sign-in that stands: not empty, not a guest.
// Called with the lock.
[[nodiscard]] bool HasOwnUser(size_t port);

// Adds an event; with the queue full the oldest one makes room. The event's fields beside its kind and result are
// the caller's.
void PushEvent(const Event &event);

// Writes a line when the level set asks for lines of this level.
void Log(LogLevel level, const char *format, ...) __attribute__((format(printf, 2, 3)));

// --- The sessions' part of the sign-in (sessions.cpp), each called with the lock held

// One step, after the sign-in's own: the two matchmaking clients, the associations and the quality measurements take
// theirs, and what ended or changed becomes results and events.
void StepSessions(online::logon::Milliseconds now);

// The title is signed in: the sessions the console hosts are advertised again.
void BeginSessionsOfSignIn();

// The sign-in ended, by the title's call or by itself: the requests under way end with NOT_SIGNED_IN, the other
// consoles are told, and the associations with them are gone. A sign-in that ended by itself leaves a CONSOLE_LOST
// event for each console the title had an address for; one the title ended leaves none.
void EndSessionsOfSignIn(online::logon::Milliseconds now, bool byTitle);

// The sign-in's objects are about to be freed: the sessions' tables are emptied.
void ForgetSessions();

// --- The friends' part of the sign-in (friends.cpp)

// A sign-in is about to start for these users, by port (0: nobody, or a guest): the friends list and the mute list
// the hard disk holds for each are read and handed to the presence client, which names their versions to the service.
// Reads the disk: called without the lock; it takes the lock for the hand-over.
void LoadListsForSignIn(const std::array<UserId, PORT_COUNT> &users);

// The title is signed in: the lists the service sent are to be written to the hard disk. Called with the lock.
void BeginFriendsOfSignIn();

// One step, after the presence client's: each user's friends client takes its step, and what ended or changed becomes
// results and events. Called with the lock.
void StepFriends(online::logon::Milliseconds now);

// The sign-in ended: the changes under way end with NOT_SIGNED_IN, and the lists that were watched are to be written
// to the hard disk. Called with the lock.
void EndFriendsOfSignIn();

// Writes the lists that are to be written. Called without the lock, after each step and after the sign-in's end.
void RunFriendsDiskWork();

// The sign-in's objects are about to be freed: the friends clients go first.
void ForgetFriends();

// --- The leaderboards' part of the sign-in (statistics.cpp), each called with the lock

// One step: the statistics client takes its step, and a request that ended becomes a result and an event.
void StepStatistics(online::logon::Milliseconds now);

// The sign-in ended: the request under way ends with NOT_SIGNED_IN.
void EndStatisticsOfSignIn();

void ForgetStatistics();

}  // namespace xodk::live
