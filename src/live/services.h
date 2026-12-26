// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What Live runs on (live.cpp, sessions.cpp): the console's stored records, the interfaces a sign-in takes
// (online/logon/logon.h), the network stack under the consoles' sessions with its lock, the frame's time and the debug
// output. The console's are in console_services.cpp; a test on the build machine links its own in their place
// (tests/live_host), so that the whole public API runs there against a simulated service.

#pragma once

#include <chrono>
#include <xodk/live/live.hpp>
#include "online/keys/keys.h"
#include "online/logon/logon.h"
#include "online/sessions/quality.h"
#include "online/ticket_cache/ticket_cache.h"

namespace xodk::live {

// The console's stored records and identity. Needs no network.
[[nodiscard]] online::keys::ConsoleAccess &GetConsoleAccess();

// The files beside the stored records that hold the tickets of earlier sign-ins and the users' sign-in times: the ones
// OpenServices hands a sign-in. Needs no network.
[[nodiscard]] online::ticket_cache::CacheStorage &GetCacheStorage();

// Starts the network when it is not running and makes what a sign-in runs on, once; later calls give the same
// interfaces. SUCCESS, NO_NETWORK or OUT_OF_MEMORY.
[[nodiscard]] Result OpenServices(online::logon::Interfaces *interfaces);

// Frees what OpenServices made. The sign-in that used it is gone by then. Called without the lock.
void CloseServices();

// Takes the lock that guards the sign-in and everything on it, and gives it back. On a console it is the network's
// lock (network/stack_thread.h): the network's thread holds it while it works on the same objects. A second lock inside
// the first changes nothing. Nothing that waits for the network is called between the two.
void LockServices();
void UnlockServices();

// The longest the title's thread has held the lock for Live, and the longest the network's thread has waited for
// the lock, since ResetLockTimes. Called without the lock or with it.
struct LockTimes {
    std::chrono::microseconds longestHold;
    std::chrono::microseconds longestNetworkWait;
};

[[nodiscard]] LockTimes GetLockTimes();
void ResetLockTimes();

// The network thread's stack: the most of it that was ever used, by whatever ran on the thread, and its size, in
// bytes; 0 for both where there is no such thread. Called without the lock or with it.
struct NetworkThreadStack {
    size_t deepestBytes;
    size_t stackBytes;
};

[[nodiscard]] NetworkThreadStack GetNetworkThreadStack();

// Puts the consoles' sessions on the network stack opened by OpenServices: the stack's interface for secure addresses,
// through which a title's sockets reach the associations, and on a console the network's thread as the place where
// the sign-in's and the sessions' datagrams are handled as they arrive. The three outlive the stack. SUCCESS,
// OUT_OF_MEMORY, or FAILED when the stack does not take the interface. Called without the lock.
[[nodiscard]] Result StartSessionStack(online::logon::Logon *logon, online::sessions::Peers *peers, online::sessions::Quality *quality);

// Takes them off again; nothing when they are not on it. Called without the lock.
void StopSessionStack();

// The time a step runs at, from a clock that never goes back: on a console the one the network's thread gives the
// same objects.
[[nodiscard]] online::logon::Milliseconds GetFrameTime();

// The console's date and time as a FILETIME (100 ns since 1601, UTC). Needs no network.
[[nodiscard]] uint64_t GetSystemTime();

// Writes one line of the log, without its line end.
void WriteLogLine(const char *line);

}  // namespace xodk::live
