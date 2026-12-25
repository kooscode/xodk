// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of the leaderboards (<xodk/live/statistics.hpp>), on the sign-in of live.cpp: one client of the
// statistics service (online/statistics/statistics.h), whose request under way and its end a title is told about.
// A write is built an entry at a time from the title's values. A read's entries and numbers are copied here, since
// the client checks the reply against them and the title's own go out of scope; the reply itself stays in the title's
// buffer and is walked again for each value a title asks for.

#include <xodk/live/statistics.hpp>

#include <algorithm>
#include <cstring>
#include "live/sign_in.h"

namespace xodk::live {

namespace logon = online::logon;
namespace services = online::services;
namespace statistics = online::statistics;

static_assert(MAX_STATISTICS_IN_ENTRY == statistics::SERVICE_STATS_IN_ENTRY && MAX_ENTRIES_IN_WRITE == statistics::SERVICE_ENTRIES_IN_WRITE);
static_assert(STATISTIC_RANK == statistics::STAT_RANK && STATISTIC_RATING == statistics::STAT_RATING);
static_assert(STATISTIC_LEADERBOARD_SIZE == statistics::STAT_LEADERBOARD_SIZE);
static_assert(GAMERTAG_BYTES == statistics::MAXIMUM_USER_NAME_BYTES + 1);

namespace {

// --- The request under way

// True while a request runs; how the last one ended.
bool isRequestRunning = false;
Result requestResult = Result::SUCCESS;

// The entries of the last read and the numbers each asked for, which the client reads the reply against.
std::array<statistics::ReadEntry, MAX_ENTRIES_IN_READ> readEntries{};
std::array<uint16_t, MAX_ENTRIES_IN_READ * MAX_STATISTICS_IN_ENTRY> readNumbers{};
size_t readEntryCount = 0;

// What the last page that succeeded holds.
size_t leaderboardRowCount = 0;
uint32_t leaderboardSize = 0;

// The result of a request that did not start or that ended, from its client.
Result ResultOfRequest(statistics::Result result, const statistics::Statistics &client)
{
    switch (result) {
    case statistics::Result::RUNNING:
        return Result::RUNNING;
    case statistics::Result::DONE:
        return Result::SUCCESS;
    case statistics::Result::NOT_SIGNED_IN:
        return Result::NOT_SIGNED_IN;
    case statistics::Result::SERVICE_UNAVAILABLE:
        return Result::SERVICE_NOT_GRANTED;
    case statistics::Result::BUSY:
        return Result::BUSY;
    case statistics::Result::INVALID_REQUEST:
        return Result::INVALID_ARGUMENT;
    case statistics::Result::REQUEST_TOO_LARGE:
        return Result::TOO_LARGE;
    case statistics::Result::THROTTLED:
        return Result::THROTTLED;
    case statistics::Result::SERVICE_FAILED:
        return ResultOfServiceCode(client.GetCode());
    case statistics::Result::REQUEST_FAILED:
        // The request got no reply: how its connection to the service ended says why.
        return client.GetCode() == services::CODE_THROTTLED ? Result::THROTTLED : ResultOfCall(client.GetCallResult());
    case statistics::Result::IDLE:
    case statistics::Result::REPLY_REFUSED:
        break;
    }
    return Result::FAILED;
}

// Takes what a request's start answered: SUCCESS for a request that is under way.
Result TakeStart(statistics::Result started, const statistics::Statistics &client)
{
    if (started != statistics::Result::RUNNING)
        return ResultOfRequest(started, client);
    isRequestRunning = true;
    requestResult = Result::RUNNING;
    leaderboardRowCount = 0;
    leaderboardSize = 0;
    return Result::SUCCESS;
}

void EndRequest(Result result)
{
    isRequestRunning = false;
    requestResult = result;
    Event event{};
    event.kind = EventKind::STATISTICS_DONE;
    event.result = result;
    PushEvent(event);
}

// SUCCESS when a request can be started now, else why not.
Result CheckStart()
{
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    return isRequestRunning ? Result::BUSY : Result::SUCCESS;
}

// --- Values between the title's form and the client's

// False for a value without a kind, which cannot be written.
bool ToStat(const Statistic &statistic, statistics::Stat *stat)
{
    *stat = statistics::Stat{};
    stat->id = statistic.number;
    switch (statistic.kind) {
    case StatisticKind::INTEGER_32:
        stat->type = statistics::StatType::LONG;
        stat->integer = statistic.integer;
        return true;
    case StatisticKind::INTEGER_64:
        stat->type = statistics::StatType::LONG_LONG;
        stat->integer = statistic.integer;
        return true;
    case StatisticKind::REAL:
        stat->type = statistics::StatType::DOUBLE;
        stat->real = statistic.real;
        return true;
    case StatisticKind::NONE:
        break;
    }
    return false;
}

// A value of the reply as a title reads it. Text (a nickname, the path of an attachment) reads as no value.
Statistic ToStatistic(const statistics::Stat &stat)
{
    Statistic statistic;
    statistic.number = stat.id;
    switch (stat.type) {
    case statistics::StatType::LONG:
        statistic.kind = StatisticKind::INTEGER_32;
        statistic.integer = stat.integer;
        break;
    case statistics::StatType::LONG_LONG:
        statistic.kind = StatisticKind::INTEGER_64;
        statistic.integer = stat.integer;
        break;
    case statistics::StatType::DOUBLE:
        statistic.kind = StatisticKind::REAL;
        statistic.real = stat.real;
        break;
    case statistics::StatType::NONE:
    case statistics::StatType::STRING:
        break;
    }
    return statistic;
}

// The entries of a read as the client takes them, in buffers the caller holds: the numbers of every entry one after
// another. False for more entries than a read takes or more numbers in one than an entry has.
bool ConvertReadEntries(std::span<const StatisticEntry> entries, std::span<statistics::ReadEntry> converted, std::span<uint16_t> numbers)
{
    if (entries.empty() || entries.size() > converted.size())
        return false;
    size_t used = 0;
    for (size_t index = 0; index < entries.size(); index++) {
        size_t count = entries[index].statistics.size();
        if (count > MAX_STATISTICS_IN_ENTRY)
            return false;
        for (size_t place = 0; place < count; place++)
            numbers[used + place] = entries[index].statistics[place].number;
        converted[index].userId = entries[index].user;
        converted[index].leaderboardId = entries[index].leaderboard;
        converted[index].statIds = numbers.subspan(used, count);
        used += count;
    }
    return true;
}

// The page's row at index with the reader behind it, for the row's values; false when the page has no such row.
bool FindLeaderboardRow(size_t index, statistics::EnumerateReplyReader *reader, statistics::BoardEntry *row, uint32_t *valuesInRow)
{
    uint32_t boardSize = 0;
    uint32_t rowCount = 0;
    if (index >= leaderboardRowCount || reader->ReadHead(&boardSize, &rowCount, valuesInRow) != statistics::ReplyStep::ITEM)
        return false;
    for (size_t place = 0; place <= index; place++) {
        if (reader->NextEntry(row) != statistics::ReplyStep::ITEM)
            return false;
        // The values of the rows before the one wanted are passed over.
        statistics::Stat skipped;
        for (uint32_t value = 0; place < index && value < *valuesInRow; value++) {
            if (reader->NextStat(&skipped) != statistics::ReplyStep::ITEM)
                return false;
        }
    }
    return true;
}

}  // namespace

// --- The leaderboards' part of the sign-in (live/sign_in.h)

void StepStatistics(logon::Milliseconds now)
{
    SignIn *signIn = GetSignIn();
    statistics::Result result = signIn->boards.Update(now);
    if (!isRequestRunning || result == statistics::Result::RUNNING)
        return;
    Result ended = ResultOfRequest(result, signIn->boards);
    // A page's counts are read once, when it arrives.
    if (ended == Result::SUCCESS && signIn->boards.GetRequest() == statistics::Request::ENUMERATE) {
        statistics::EnumerateReplyReader reader = signIn->boards.GetEnumerateResults();
        uint32_t rowCount = 0;
        uint32_t valuesInRow = 0;
        if (reader.ReadHead(&leaderboardSize, &rowCount, &valuesInRow) == statistics::ReplyStep::ITEM) {
            // The reply may end before the rows its head names: the rows it holds count.
            statistics::BoardEntry row;
            statistics::Stat value;
            while (leaderboardRowCount < rowCount && reader.NextEntry(&row) == statistics::ReplyStep::ITEM) {
                leaderboardRowCount++;
                for (uint32_t index = 0; index < valuesInRow; index++)
                    static_cast<void>(reader.NextStat(&value));
            }
        }
    }
    EndRequest(ended);
}

void EndStatisticsOfSignIn()
{
    if (!isRequestRunning)
        return;
    GetSignIn()->boards.Cancel();
    EndRequest(Result::NOT_SIGNED_IN);
}

void ForgetStatistics()
{
    isRequestRunning = false;
    requestResult = Result::SUCCESS;
    readEntryCount = 0;
    leaderboardRowCount = 0;
    leaderboardSize = 0;
}

// --- Writing and reading users' values

Result StartWriteStatistics(std::span<const StatisticEntry> entries)
{
    Result ready = CheckStart();
    if (ready != Result::SUCCESS)
        return ready;
    if (entries.empty() || entries.size() > MAX_ENTRIES_IN_WRITE)
        return Result::INVALID_ARGUMENT;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    statistics::Result built = signIn->boards.BeginWrite();
    for (size_t index = 0; index < entries.size() && built == statistics::Result::IDLE; index++) {
        const StatisticEntry &entry = entries[index];
        std::array<statistics::Stat, MAX_STATISTICS_IN_ENTRY> stats;
        bool isValid = entry.statistics.size() <= stats.size();
        for (size_t place = 0; isValid && place < entry.statistics.size(); place++)
            isValid = ToStat(entry.statistics[place], &stats[place]);
        if (!isValid)
            return Result::INVALID_ARGUMENT;
        statistics::WriteEntry converted;
        converted.userId = entry.user;
        converted.leaderboardId = entry.leaderboard;
        converted.stats = std::span(stats).first(entry.statistics.size());
        built = signIn->boards.AddWriteEntry(converted);
    }
    if (built != statistics::Result::IDLE)
        return ResultOfRequest(built, signIn->boards);
    return TakeStart(signIn->boards.SendWrite(GetFrameTime()), signIn->boards);
}

size_t GetStatisticsReplyBytes(std::span<const StatisticEntry> entries)
{
    std::array<statistics::ReadEntry, MAX_ENTRIES_IN_READ> converted;
    std::array<uint16_t, MAX_ENTRIES_IN_READ * MAX_STATISTICS_IN_ENTRY> numbers;
    if (!ConvertReadEntries(entries, converted, numbers))
        return 0;
    return statistics::GetReadReplyBytes(std::span(converted).first(entries.size()));
}

Result StartReadStatistics(std::span<const StatisticEntry> entries, std::span<std::byte> replyBuffer)
{
    Result ready = CheckStart();
    if (ready != Result::SUCCESS)
        return ready;
    readEntryCount = 0;
    if (!ConvertReadEntries(entries, readEntries, readNumbers))
        return Result::INVALID_ARGUMENT;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    statistics::Result started = signIn->boards.StartRead(std::span(readEntries).first(entries.size()), replyBuffer, GetFrameTime());
    if (started == statistics::Result::RUNNING)
        readEntryCount = entries.size();
    return TakeStart(started, signIn->boards);
}

// The reply holds an entry's values in the order the service chose: the one with the number asked for is looked for.
bool GetReadStatistic(size_t entryIndex, size_t statisticIndex, Statistic *statistic)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr || isRequestRunning || requestResult != Result::SUCCESS || entryIndex >= readEntryCount ||
        statisticIndex >= readEntries[entryIndex].statIds.size())
        return false;
    ServiceLock lock;
    if (signIn->boards.GetRequest() != statistics::Request::READ)
        return false;
    statistics::ReadReplyReader reader = signIn->boards.GetReadResults();
    size_t index = 0;
    statistics::Stat stat;
    for (size_t place = 0; place <= entryIndex; place++) {
        if (reader.NextEntry(&index) != statistics::ReplyStep::ITEM)
            return false;
        statistics::ReplyStep step = reader.NextStat(&stat);
        while (step == statistics::ReplyStep::ITEM) {
            if (place == entryIndex && stat.id == readEntries[entryIndex].statIds[statisticIndex]) {
                *statistic = ToStatistic(stat);
                return true;
            }
            step = reader.NextStat(&stat);
        }
        if (step != statistics::ReplyStep::END)
            return false;
    }
    return false;
}

// --- A board's pages

size_t GetLeaderboardReplyBytes(size_t maximumRows, size_t statisticCount)
{
    std::array<uint16_t, MAX_STATISTICS_IN_ENTRY> numbers{};
    return statistics::GetEnumerateReplyBytes(static_cast<uint32_t>(std::min(maximumRows, MAX_LEADERBOARD_ROWS)),
                                              std::span(numbers).first(std::min(statisticCount, numbers.size())));
}

Result StartReadLeaderboard(const LeaderboardOptions &options)
{
    Result ready = CheckStart();
    if (ready != Result::SUCCESS)
        return ready;
    if (options.maximumRows < 1 || options.maximumRows > MAX_LEADERBOARD_ROWS || options.statisticNumbers.size() > MAX_STATISTICS_IN_ENTRY)
        return Result::INVALID_ARGUMENT;
    statistics::PageStart start;
    start.aroundUser = options.aroundUser != 0;
    start.userId = options.aroundUser;
    start.firstRank = options.firstRank;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    statistics::Result started = signIn->boards.StartEnumerate(options.leaderboard, start, static_cast<uint32_t>(options.maximumRows),
                                                               options.statisticNumbers, options.replyBuffer, GetFrameTime());
    return TakeStart(started, signIn->boards);
}

size_t GetLeaderboardRowCount()
{
    return leaderboardRowCount;
}

uint32_t GetLeaderboardSize()
{
    return leaderboardSize;
}

bool GetLeaderboardRow(size_t index, LeaderboardRow *row)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr || index >= leaderboardRowCount)
        return false;
    ServiceLock lock;
    statistics::EnumerateReplyReader reader = signIn->boards.GetEnumerateResults();
    statistics::BoardEntry found;
    uint32_t valuesInRow = 0;
    if (!FindLeaderboardRow(index, &reader, &found, &valuesInRow))
        return false;
    *row = LeaderboardRow{};
    row->user = found.userId;
    row->rank = found.rank;
    row->rating = found.rating;
    std::memcpy(row->gamertag.data(), found.name.data(), std::min(found.name.size(), row->gamertag.size() - 1));
    return true;
}

// The values every board has are the row's own and the page's, whatever the reply's value of that number holds.
bool GetLeaderboardStatistic(size_t rowIndex, size_t statisticIndex, Statistic *statistic)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr || rowIndex >= leaderboardRowCount)
        return false;
    ServiceLock lock;
    statistics::EnumerateReplyReader reader = signIn->boards.GetEnumerateResults();
    statistics::BoardEntry row;
    uint32_t valuesInRow = 0;
    if (!FindLeaderboardRow(rowIndex, &reader, &row, &valuesInRow) || statisticIndex >= valuesInRow)
        return false;
    statistics::Stat stat;
    for (size_t place = 0; place <= statisticIndex; place++) {
        if (reader.NextStat(&stat) != statistics::ReplyStep::ITEM)
            return false;
    }
    *statistic = ToStatistic(stat);
    if (stat.id == STATISTIC_RANK)
        *statistic = Statistic{STATISTIC_RANK, StatisticKind::INTEGER_32, row.rank, 0};
    else if (stat.id == STATISTIC_RATING)
        *statistic = Statistic{STATISTIC_RATING, StatisticKind::INTEGER_64, row.rating, 0};
    else if (stat.id == STATISTIC_LEADERBOARD_SIZE)
        *statistic = Statistic{STATISTIC_LEADERBOARD_SIZE, StatisticKind::INTEGER_32, leaderboardSize, 0};
    return true;
}

// --- Resetting

Result StartResetStatistics(UserId user, uint32_t leaderboard)
{
    Result ready = CheckStart();
    if (ready != Result::SUCCESS)
        return ready;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    return TakeStart(signIn->boards.StartReset(user, leaderboard, GetFrameTime()), signIn->boards);
}

Result GetStatisticsRequestResult()
{
    return requestResult;
}

}  // namespace xodk::live
