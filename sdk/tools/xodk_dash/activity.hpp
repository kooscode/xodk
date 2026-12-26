// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the FTP server's threads and the screen share: the dash's name and version, the activity log, the transfers
// in progress, the connected clients, and the requests a client makes of the main thread (start a title, go to the
// dashboard), which only the main thread may carry out because it owns the screen and the controllers.

#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dash {

// --- Name and version

// The XODK release the dash is built from ("0.1.8"), so the screen and SITE INFO say which XODK a console's dash came
// from; a build of a source tree between releases says what git describe does ("0.1.8-3-g1a2b3c4"), and one without
// a version "dev" (the Makefile writes dash_version.hpp).
#if __has_include("dash_version.hpp")
#include "dash_version.hpp"
#else
#define XODK_DASH_VERSION "dev"
#endif
inline constexpr const char *VERSION = XODK_DASH_VERSION;

// When this build was made, "2026-11-28 14:05:31", so a client can tell which build answers.
[[nodiscard]] const char *GetBuildTime();

// --- The activity log

enum class LogKind : uint8_t {
    INFO,     // what happens: a client connects, the network starts
    COMMAND,  // a command as it arrives
    SUCCESS,  // a command that did what it was asked
    WARNING,  // something to look at: no DHCP answer yet
    FAILURE,  // a command refused or failed
};

struct LogLine {
    std::string time;  // the console's clock when it was logged, "14:05:31"
    std::string text;
    LogKind kind;
};

// Adds a line to the log on screen and prints it to the debug output as "ftp: TEXT". Any thread.
void Log(LogKind kind, const char *format, ...) __attribute__((format(printf, 2, 3)));

// Up to count lines of the log into lines, oldest first, ending skipNewest lines before the newest (scrolled back).
// lines' entries and their strings are reused: a list read again into the same vector allocates nothing once grown.
void ReadLogLines(size_t count, size_t skipNewest, std::vector<LogLine> &lines);

// How many lines the log holds.
[[nodiscard]] size_t GetLogLineCount();

// --- Changes for the screen

// A count that goes up whenever something the screen shows changes (a log line, a client, a transfer), so the main
// thread draws only when there is something new.
[[nodiscard]] uint32_t GetChangeCount();
void MarkChanged();

// A client changed files (stored, deleted, made or moved something), so the title lists may be out of date.
void MarkFilesChanged();

// Whether files changed since the last call.
[[nodiscard]] bool TakeFilesChanged();

// --- Transfers

// One file on its way, counted while it lives. The size is 0 when not known (an upload without ALLO).
class TransferInProgress {
public:
    TransferInProgress(bool upload, int64_t start, int64_t size, const std::string &name);
    ~TransferInProgress();
    TransferInProgress(const TransferInProgress &) = delete;
    TransferInProgress &operator=(const TransferInProgress &) = delete;

    // Counts bytes more of the file as moved.
    void Count(uint32_t bytes);

private:
    bool upload;   // a STOR or APPE, else a RETR
    int64_t done;  // the file's bytes so far, from the REST or APPE offset on
    int64_t size;
};

// The transfers of one direction at a moment.
struct TransferTotals {
    int running;           // transfers in progress
    uint64_t movedBytes;   // every byte moved since the start, for the speed
    int64_t knownDone;     // of the transfers whose size is known: bytes done,
    int64_t knownTotal;    // and their sizes
    std::string lastName;  // the file the newest transfer moves
};

// One direction's transfers into totals, whose name's string is reused (read every second, it allocates nothing).
void ReadTransferTotals(bool upload, TransferTotals &totals);

// --- Clients

void AddClient(const std::string &address);
void RemoveClient(const std::string &address);

// How many clients are connected, counting each connection.
[[nodiscard]] size_t CountClients();

// --- Requests to the main thread

enum class RequestKind : uint8_t {
    LAUNCH,     // start the title at path
    DASHBOARD,  // go back to the dashboard
};

struct Request {
    RequestKind kind;
    std::string path;      // LAUNCH: a drive path ("E:\XODK\demo\default.xbe") or a kernel path
    bool rebootOnFailure;  // LAUNCH: reboot when the title cannot start (after a format the old layout is gone)
};

// Asks the main thread to carry out request; a newer request replaces one it has not taken yet.
void PostRequest(const Request &request);

// The request waiting, if any; the main thread takes it once a frame.
[[nodiscard]] std::optional<Request> TakeRequest();

}  // namespace dash
