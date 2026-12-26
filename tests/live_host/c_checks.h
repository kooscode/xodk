// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the suite's C file (c_checks.c) and its C++ file (main.cpp) share: the checks of the C API run from C, with the
// suite's check counter and its frames handed in as functions.

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Notes one check: its name and whether it passed.
typedef void (*live_host_check)(const char *name, int passed);

// Runs one frame of the simulated console and service: the caller has called xodk_live_update.
typedef void (*live_host_frame)(void);

// Signs the first stored user in through the C API, looks at everything it says and signs out.
void RunCChecks(live_host_check check, live_host_frame frame);

// Signs the first stored user in and goes through a session's life with the C API of the sessions: a hosted session,
// a search, a registered key, and a connection to and a quality lookup of the other console of the suite, which is in
// the session whose id and key are 36 bytes of console address, 8 of id and 16 of key here.
void RunCSessionChecks(live_host_check check, live_host_frame frame, const unsigned char *otherConsole, const unsigned char *session,
                       const unsigned char *key);

// Signs the first stored user in with the statistics service and goes through the C API of the friends (a user whose
// list holds the friend and the requester named here, and one muted user) and of the leaderboards.
void RunCFriendChecks(live_host_check check, live_host_frame frame, uint64_t friendId, uint64_t requesterId, uint64_t strangerId);
void RunCStatisticsChecks(live_host_check check, live_host_frame frame);

#ifdef __cplusplus
}
#endif
