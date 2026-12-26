// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The state the FTP server's threads and the screen share (activity.hpp), each part behind its own lock.

#include "activity.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <mutex>
#include <xodk.hpp>

namespace dash {

// --- Name and version

namespace {

// __DATE__ ("Nov 28 2026") and __TIME__ ("14:05:31") as "2026-11-28 14:05:31", made by the compiler.
struct BuildTimeText {
    std::array<char, 20> text;
};

consteval BuildTimeText MakeBuildTime()
{
    constexpr const char *MONTHS = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *date = __DATE__;
    const char *time = __TIME__;
    int month = 1;
    for (int index = 0; index < 12; index++) {
        if (date[0] == MONTHS[3 * index] && date[1] == MONTHS[3 * index + 1] && date[2] == MONTHS[3 * index + 2])
            month = index + 1;
    }
    BuildTimeText built{};
    const char characters[] = {date[7], date[8], date[9], date[10], '-', static_cast<char>('0' + month / 10), static_cast<char>('0' + month % 10), '-',
                               date[4] == ' ' ? '0' : date[4], date[5], ' ', time[0], time[1], time[2], time[3], time[4], time[5], time[6], time[7]};
    for (size_t index = 0; index < sizeof(characters); index++)
        built.text[index] = characters[index];
    return built;
}

constexpr BuildTimeText BUILD_TIME = MakeBuildTime();

}  // namespace

const char *GetBuildTime()
{
    return BUILD_TIME.text.data();
}

// --- Changes for the screen

namespace {

std::atomic<uint32_t> changeCount;
std::atomic<bool> filesChanged;

}  // namespace

void MarkFilesChanged()
{
    filesChanged = true;
}

bool TakeFilesChanged()
{
    return filesChanged.exchange(false);
}

uint32_t GetChangeCount()
{
    return changeCount.load();
}

void MarkChanged()
{
    changeCount.fetch_add(1);
}

// --- The activity log

namespace {

constexpr size_t LOG_LINES_KEPT = 400;
// The longest text of a line, with its NUL.
constexpr size_t LOG_TEXT_SIZE = 400;

std::mutex logLock;
std::deque<LogLine> logLines;  // oldest first

// The console's local time of day, "14:05:31".
std::string FormatClock()
{
    SDL_Time now = 0;
    SDL_DateTime local{};
    if (!SDL_GetCurrentTime(&now) || !SDL_TimeToDateTime(now, &local, true))
        return "--:--:--";
    char text[16];
    std::snprintf(text, sizeof(text), "%02d:%02d:%02d", local.hour, local.minute, local.second);
    return text;
}

}  // namespace

void Log(LogKind kind, const char *format, ...)
{
    char text[LOG_TEXT_SIZE];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    xodk::debug::output::Print("ftp: %s\n", text);
    LogLine line{FormatClock(), text, kind};
    {
        std::lock_guard lock(logLock);
        logLines.push_back(std::move(line));
        if (logLines.size() > LOG_LINES_KEPT)
            logLines.pop_front();
    }
    MarkChanged();
}

void ReadLogLines(size_t count, size_t skipNewest, std::vector<LogLine> &lines)
{
    std::lock_guard lock(logLock);
    size_t end = logLines.size() - std::min(skipNewest, logLines.size());
    size_t begin = end - std::min(count, end);
    lines.resize(end - begin);
    for (size_t index = begin; index < end; index++) {
        LogLine &line = lines[index - begin];
        // Room for the longest line there is, so that a new line read into this entry never allocates.
        line.text.reserve(LOG_TEXT_SIZE);
        line.time.assign(logLines[index].time);
        line.text.assign(logLines[index].text);
        line.kind = logLines[index].kind;
    }
}

size_t GetLogLineCount()
{
    std::lock_guard lock(logLock);
    return logLines.size();
}

// --- Transfers

namespace {

// One direction's transfers; the counters change from the transfers' threads, the name under its lock.
struct Direction {
    std::atomic<int> running;
    std::atomic<uint64_t> movedBytes;
    std::atomic<int64_t> knownDone;
    std::atomic<int64_t> knownTotal;
    std::mutex nameLock;
    std::string lastName;
};

Direction uploads;
Direction downloads;

Direction &DirectionOf(bool upload)
{
    return upload ? uploads : downloads;
}

}  // namespace

TransferInProgress::TransferInProgress(bool upload, int64_t start, int64_t size, const std::string &name) : upload(upload), done(start), size(size)
{
    Direction &direction = DirectionOf(upload);
    {
        std::lock_guard lock(direction.nameLock);
        direction.lastName = name;
    }
    if (size > 0) {
        direction.knownTotal.fetch_add(size);
        direction.knownDone.fetch_add(start);
    }
    direction.running.fetch_add(1);
    MarkChanged();
}

TransferInProgress::~TransferInProgress()
{
    Direction &direction = DirectionOf(upload);
    if (size > 0) {
        direction.knownTotal.fetch_sub(size);
        direction.knownDone.fetch_sub(done);
    }
    direction.running.fetch_sub(1);
    MarkChanged();
}

void TransferInProgress::Count(uint32_t bytes)
{
    Direction &direction = DirectionOf(upload);
    direction.movedBytes.fetch_add(bytes);
    done += bytes;
    if (size > 0)
        direction.knownDone.fetch_add(bytes);
}

void ReadTransferTotals(bool upload, TransferTotals &totals)
{
    Direction &direction = DirectionOf(upload);
    totals.running = direction.running.load();
    totals.movedBytes = direction.movedBytes.load();
    totals.knownDone = direction.knownDone.load();
    totals.knownTotal = direction.knownTotal.load();
    std::lock_guard lock(direction.nameLock);
    totals.lastName.assign(direction.lastName);
}

// --- Clients

namespace {

std::mutex clientLock;
std::vector<std::string> clients;

}  // namespace

void AddClient(const std::string &address)
{
    {
        std::lock_guard lock(clientLock);
        clients.push_back(address);
    }
    MarkChanged();
}

void RemoveClient(const std::string &address)
{
    {
        std::lock_guard lock(clientLock);
        auto found = std::find(clients.begin(), clients.end(), address);
        if (found != clients.end())
            clients.erase(found);
    }
    MarkChanged();
}

size_t CountClients()
{
    std::lock_guard lock(clientLock);
    return clients.size();
}

// --- Requests to the main thread

namespace {

std::mutex requestLock;
std::optional<Request> waitingRequest;

}  // namespace

void PostRequest(const Request &request)
{
    std::lock_guard lock(requestLock);
    waitingRequest = request;
}

std::optional<Request> TakeRequest()
{
    std::lock_guard lock(requestLock);
    std::optional<Request> taken = std::move(waitingRequest);
    waitingRequest.reset();
    return taken;
}

}  // namespace dash
