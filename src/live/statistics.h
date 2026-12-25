// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/live/statistics.hpp>: leaderboards, each a ranking of users by a rating with further numbered
// values for each user. Each function calls its C++ twin; every one is called from the thread that calls
// xodk_live_update. One request runs at a time: a call that answers XODK_LIVE_SUCCESS has started one, and
// XODK_LIVE_EVENT_STATISTICS_DONE and xodk_live_get_statistics_request_result say how it ended.
//
//     xodk_live_statistic values[2] = {{XODK_LIVE_STATISTIC_RATING, XODK_LIVE_STATISTIC_INTEGER_64, 1500, 0},
//                                      {1, XODK_LIVE_STATISTIC_INTEGER_32, 12, 0}};
//     xodk_live_statistic_entry entry = {user.id, 1, values, 2};
//     xodk_live_result started = xodk_live_start_write_statistics(&entry, 1);

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif
#include <xodk/live/live.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- Values

#define XODK_LIVE_MAX_STATISTICS_IN_ENTRY 64
#define XODK_LIVE_MAX_ENTRIES_IN_WRITE 20
#define XODK_LIVE_MAX_ENTRIES_IN_READ 20
#define XODK_LIVE_MAX_LEADERBOARD_ROWS 100

// The numbers of the values every board has.
#define XODK_LIVE_STATISTIC_RANK 0xFFFF              // 32-bit, read only: the user's place on the board, from 1
#define XODK_LIVE_STATISTIC_RATING 0xFFFE            // 64-bit: what the board is ranked by, the highest first
#define XODK_LIVE_STATISTIC_LEADERBOARD_SIZE 0xFFFC  // 32-bit, read only: the users on the board

typedef enum xodk_live_statistic_kind {
    XODK_LIVE_STATISTIC_NONE,  // the user has no such value
    XODK_LIVE_STATISTIC_INTEGER_32,
    XODK_LIVE_STATISTIC_INTEGER_64,
    XODK_LIVE_STATISTIC_REAL,  // a double
} xodk_live_statistic_kind;

typedef struct xodk_live_statistic {
    uint16_t number;
    uint8_t kind;     // an xodk_live_statistic_kind
    int64_t integer;  // XODK_LIVE_STATISTIC_INTEGER_32 and XODK_LIVE_STATISTIC_INTEGER_64
    double real;      // XODK_LIVE_STATISTIC_REAL
} xodk_live_statistic;

// One user's values on one board: for a write the values to set, for a read the numbers wanted.
typedef struct xodk_live_statistic_entry {
    uint64_t user;
    uint32_t leaderboard;
    const xodk_live_statistic *statistics;
    size_t statistic_count;
} xodk_live_statistic_entry;

// --- Writing and reading users' values

xodk_live_result xodk_live_start_write_statistics(const xodk_live_statistic_entry *entries, size_t entry_count);
// The bytes the reply to a read of these entries needs.
size_t xodk_live_get_statistics_reply_bytes(const xodk_live_statistic_entry *entries, size_t entry_count);
// The reply lands in reply_buffer, which holds it until the next request.
xodk_live_result xodk_live_start_read_statistics(const xodk_live_statistic_entry *entries, size_t entry_count, void *reply_buffer,
                                                 size_t reply_buffer_bytes);
// After a read that succeeded: the value of an entry of the request and a number of that entry, each by its place.
bool xodk_live_get_read_statistic(size_t entry_index, size_t statistic_index, xodk_live_statistic *statistic);

// --- A board's pages

typedef struct xodk_live_leaderboard_options {
    uint32_t leaderboard;
    uint32_t first_rank;                // the page starts at this rank, unless around_user is set
    uint64_t around_user;               // not 0: the page starts at this user's entry
    size_t maximum_rows;                // 1 to XODK_LIVE_MAX_LEADERBOARD_ROWS
    const uint16_t *statistic_numbers;  // further values wanted for each row
    size_t statistic_count;
    void *reply_buffer;                 // holds the page until the next request
    size_t reply_buffer_bytes;
} xodk_live_leaderboard_options;

// The first rank 1, ten rows, no further value, no buffer.
void xodk_live_leaderboard_options_default(xodk_live_leaderboard_options *options);
size_t xodk_live_get_leaderboard_reply_bytes(size_t maximum_rows, size_t statistic_count);
xodk_live_result xodk_live_start_read_leaderboard(const xodk_live_leaderboard_options *options);

typedef struct xodk_live_leaderboard_row {
    uint64_t user;
    uint32_t rank;  // from 1
    int64_t rating;
    char gamertag[XODK_LIVE_GAMERTAG_BYTES];
} xodk_live_leaderboard_row;

// After a page that succeeded: how many rows it has, and how many users the board has.
size_t xodk_live_get_leaderboard_row_count(void);
uint32_t xodk_live_get_leaderboard_size(void);
bool xodk_live_get_leaderboard_row(size_t index, xodk_live_leaderboard_row *row);
bool xodk_live_get_leaderboard_statistic(size_t row_index, size_t statistic_index, xodk_live_statistic *statistic);

// --- Resetting

// Removes a user's entry from a board; board 0: from every board of the title.
xodk_live_result xodk_live_start_reset_statistics(uint64_t user, uint32_t leaderboard);
// XODK_LIVE_RUNNING, XODK_LIVE_SUCCESS, or why the last request failed.
xodk_live_result xodk_live_get_statistics_request_result(void);

#ifdef __cplusplus
}
#endif
