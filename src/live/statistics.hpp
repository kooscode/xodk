// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Leaderboards: numbered boards the title defines with the service's tools, each a ranking of users by a rating, with
// further numbered values for each user. A title writes its users' values, reads the values of users it names, and
// reads a board's pages in the order of the ranks. The sign-in asks for the service (SignInOptions::statistics), and
// GetServiceStatus(Service::STATISTICS) says whether it was granted. The C API is <xodk/live/statistics.h>.
//
//     std::array<live::Statistic, 2> values = {{{live::STATISTIC_RATING, live::StatisticKind::INTEGER_64, 1500, 0},
//                                               {1, live::StatisticKind::INTEGER_32, 12, 0}}};
//     live::StatisticEntry entry{live::GetUser(0).id, 1, values};
//     live::Result started = live::StartWriteStatistics(std::span(&entry, 1));
//     ...STATISTICS_DONE
//
// One request runs at a time: a second Start... answers BUSY. A call that answers SUCCESS has started one;
// STATISTICS_DONE and GetStatisticsRequestResult say how it ended. A read's and a page's reply stays in a buffer of
// the title's and is read in place, until the next request. Every function is called from the thread that calls
// live::Update.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <xodk/live/live.hpp>

namespace xodk::live {

// --- Values

// The most values in one entry and entries in one write the service takes, and the most entries Live reads at once.
inline constexpr size_t MAX_STATISTICS_IN_ENTRY = 64;
inline constexpr size_t MAX_ENTRIES_IN_WRITE = 20;
inline constexpr size_t MAX_ENTRIES_IN_READ = 20;
inline constexpr size_t MAX_LEADERBOARD_ROWS = 100;

// The numbers of the values every board has.
inline constexpr uint16_t STATISTIC_RANK = 0xFFFF;              // 32-bit, read only: the user's place on the board, from 1
inline constexpr uint16_t STATISTIC_RATING = 0xFFFE;            // 64-bit: what the board is ranked by, the highest first
inline constexpr uint16_t STATISTIC_LEADERBOARD_SIZE = 0xFFFC;  // 32-bit, read only: the users on the board

enum class StatisticKind : uint8_t {
    NONE,  // the user has no such value
    INTEGER_32,
    INTEGER_64,
    REAL,  // a double
};

struct Statistic {
    uint16_t number = 0;
    StatisticKind kind = StatisticKind::NONE;
    int64_t integer = 0;  // INTEGER_32 and INTEGER_64
    double real = 0;      // REAL
};

// One user's values on one board: for a write the values to set, for a read the numbers wanted (kind and value are
// not looked at).
struct StatisticEntry {
    UserId user = 0;
    uint32_t leaderboard = 0;
    std::span<const Statistic> statistics;
};

// --- Writing and reading users' values

// Sets values of users' entries: up to MAX_ENTRIES_IN_WRITE entries of up to MAX_STATISTICS_IN_ENTRY values each,
// read during the call. INVALID_ARGUMENT for no entry, too many of either, or a value without a kind; TOO_LARGE for a
// write of more than 4 096 bytes (20 bytes an entry, 7 to 11 a value); NOT_SIGNED_IN; THROTTLED.
[[nodiscard]] Result StartWriteStatistics(std::span<const StatisticEntry> entries);

// The bytes the reply to a read of these entries needs.
[[nodiscard]] size_t GetStatisticsReplyBytes(std::span<const StatisticEntry> entries);

// Reads the numbered values of each entry's user and board: up to MAX_ENTRIES_IN_READ entries, read during the call.
// The reply lands in replyBuffer, which holds it until the next request; a buffer that is too small fails the read
// with FAILED.
[[nodiscard]] Result StartReadStatistics(std::span<const StatisticEntry> entries, std::span<std::byte> replyBuffer);

// After a read that succeeded: the value the service holds for an entry of the request (by its place in entries)
// and a number of that entry (by its place in the entry's statistics). kind is NONE for a value the user does not
// have. False for a place that does not exist, and when the last request was no read that succeeded.
[[nodiscard]] bool GetReadStatistic(size_t entryIndex, size_t statisticIndex, Statistic *statistic);

// --- A board's pages

struct LeaderboardOptions {
    uint32_t leaderboard = 0;
    uint32_t firstRank = 1;                      // the page starts at this rank, unless aroundUser is set
    UserId aroundUser = 0;                       // not 0: the page starts at this user's entry
    size_t maximumRows = 10;                     // 1 to MAX_LEADERBOARD_ROWS
    std::span<const uint16_t> statisticNumbers;  // further values wanted for each row, up to MAX_STATISTICS_IN_ENTRY
    std::span<std::byte> replyBuffer;            // holds the page until the next request: GetLeaderboardReplyBytes
};

// The bytes the reply to a page of maximumRows rows with statisticCount further values needs.
[[nodiscard]] size_t GetLeaderboardReplyBytes(size_t maximumRows, size_t statisticCount);

// Reads a page of a board in the order of the ranks. INVALID_ARGUMENT for a row count or a count of numbers out of
// range.
[[nodiscard]] Result StartReadLeaderboard(const LeaderboardOptions &options);

struct LeaderboardRow {
    UserId user;
    uint32_t rank;    // from 1
    int64_t rating;
    std::array<char, GAMERTAG_BYTES> gamertag;
};

// After a page that succeeded: how many rows it has, and how many users the board has; 0 otherwise.
[[nodiscard]] size_t GetLeaderboardRowCount();
[[nodiscard]] uint32_t GetLeaderboardSize();

// A row of the page, and one of its further values by its place among the values the service sent for the row
// (statistic->number says which it is). False for a place that does not exist.
[[nodiscard]] bool GetLeaderboardRow(size_t index, LeaderboardRow *row);
[[nodiscard]] bool GetLeaderboardStatistic(size_t rowIndex, size_t statisticIndex, Statistic *statistic);

// --- Resetting

// Removes a user's entry from a board; board 0: from every board of the title.
[[nodiscard]] Result StartResetStatistics(UserId user, uint32_t leaderboard);

// RUNNING, SUCCESS, or why the last request failed. SUCCESS before the first one.
[[nodiscard]] Result GetStatisticsRequestResult();

}  // namespace xodk::live
