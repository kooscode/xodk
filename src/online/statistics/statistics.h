// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The client of an online service's statistics service, which keeps a title's leaderboards: on each board an entry
// for a user with up to 64 stats, each a 16-bit id and a 32-bit integer, a 64-bit integer or a 64-bit real. Four
// requests (online/services/services.h):
//
//     write        sets stats in the entries of some users on some boards
//     read         asks for named stats of some users' entries; the reply holds each entry in the request's order
//     enumerate    asks for a page of a board in rank order, from a rank on or around a user's entry
//     reset        clears a user's entry on a board, or on all boards
//
// Besides a title's own stats an entry has a rank, a rating, a nickname and the number of entries on its board
// (STAT_RANK and the ids beside it).
//
// The messages are pure functions over byte spans; Statistics drives them over a sign-in, one request at a time,
// without waiting or allocating: the request is built in a buffer the caller gives, and a read's or an enumeration's
// reply lands in the caller's buffer and is read in place. Uploading an attachment for an entry is not part of this
// client: a write whose result is CODE_CAN_UPLOAD_ATTACHMENT only says that the service would take one.
//
//     statistics::Statistics boards(&logon, &transport, requestBuffer);
//     boards.StartWrite(entries, now);
//     // each frame: transport.Update(now); logon.Update(now); boards.Update(now);
//     // boards.GetResult() == statistics::Result::DONE

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include "online/logon/logon.h"
#include "online/services/services.h"

namespace xodk::online::statistics {

using Milliseconds = std::chrono::milliseconds;

// --- Codes of the service's own client library

inline constexpr uint32_t CODE_FAILED = 0x80004005;         // an enumeration's reply whose counts, lengths or names are out of bounds
inline constexpr uint32_t CODE_INTERNAL_ERROR = 0x80150007;  // a reply that does not answer what was asked
inline constexpr uint32_t CODE_SERVER_ERROR = 0x8015000A;    // a status other than 200, or a reply that is cut short
inline constexpr uint32_t CODE_TOO_MANY_SPECS = 0x80159004;    // the service's: more entries in a write than it takes
inline constexpr uint32_t CODE_TOO_MANY_STATS = 0x80159005;    // the service's: more stats in an entry than it takes
inline constexpr uint32_t CODE_INVALID_ACCESS_TOKEN = 0x8015C005;  // an attachment reply that names more attachments than a write has
inline constexpr uint32_t CODE_INVALID_STORAGE_PATH = 0x8015C008;  // an attachment reply whose path is longer than a path may be
inline constexpr uint32_t CODE_CAN_UPLOAD_ATTACHMENT = 0x00159203;  // a write's success: the entry qualifies for an attachment

// --- Stats

// The stats every entry has.
inline constexpr uint16_t STAT_RANK = 0xFFFF;              // 32-bit; the service's
inline constexpr uint16_t STAT_RATING = 0xFFFE;            // 64-bit; the title writes it, and it orders the board
inline constexpr uint16_t STAT_NICKNAME = 0xFFFD;          // a string
inline constexpr uint16_t STAT_LEADERBOARD_SIZE = 0xFFFC;  // 32-bit; the entries on the board
inline constexpr uint16_t STAT_ATTACHMENT_PATH = 0xFFFB;   // a string; in replies only

enum class StatType : uint8_t {
    NONE = 0,      // no value: in a reply, the entry has no such stat
    LONG = 1,      // 32 bits, signed
    LONG_LONG = 2,  // 64 bits, signed
    DOUBLE = 3,
    STRING = 4,    // the nickname (UTF-16) or the attachment path (UTF-8)
};

// The service takes at most this many entries in a write and stats in an entry, and refuses more; the console sends
// what it is given.
inline constexpr size_t SERVICE_ENTRIES_IN_WRITE = 20;
inline constexpr size_t SERVICE_STATS_IN_ENTRY = 64;
// A nickname's bytes in a write travel behind one byte of length.
inline constexpr size_t MAXIMUM_NICKNAME_BYTES = 255;
// In an enumeration's entry: the most bytes of a nickname, of a user's name and of a team's (a team's id has 0xFE as
// its top byte).
inline constexpr size_t MAXIMUM_ENUMERATED_NICKNAME_BYTES = 63;
inline constexpr size_t MAXIMUM_USER_NAME_BYTES = 15;
inline constexpr size_t MAXIMUM_TEAM_NAME_BYTES = 47;

struct Stat {
    uint16_t id = 0;
    StatType type = StatType::NONE;
    int64_t integer = 0;                // LONG and LONG_LONG
    double real = 0;                    // DOUBLE
    std::span<const std::byte> string;  // STRING: the bytes as they travel
};

// One user's entry on one board, for a write: the stats to set.
struct WriteEntry {
    uint64_t userId = 0;
    uint32_t leaderboardId = 0;
    std::span<const Stat> stats;
};

// One user's entry on one board, for a read: the ids of the stats wanted.
struct ReadEntry {
    uint64_t userId = 0;
    uint32_t leaderboardId = 0;
    std::span<const uint16_t> statIds;
};

enum class BuildResult : uint8_t {
    SUCCESS,
    INVALID_STAT,       // a string that is not the nickname or is too long for its length byte, or a type that does not exist
    BUFFER_TOO_SMALL,
};

[[nodiscard]] const char *DescribeBuildResult(BuildResult result);

// --- Messages

inline constexpr std::string_view WRITE_PATH = "/xstats/xstatsset.ashx";
inline constexpr std::string_view READ_PATH = "/xstats/xstatsget.ashx";
inline constexpr std::string_view ENUMERATE_PATH = "/xstats/xstatsenumlb.ashx";
inline constexpr std::string_view RESET_PATH = "/xstats/xstatsreset.ashx";

inline constexpr size_t WRITE_REPLY_BYTES = 904;
inline constexpr size_t RESET_REPLY_BYTES = 256;
inline constexpr size_t RESET_MESSAGE_BYTES = 16;

// A write: one block an entry, back to back.
[[nodiscard]] BuildResult BuildWriteMessage(uint32_t titleId, std::span<const WriteEntry> entries, std::span<std::byte> output, size_t *size);

// A read: one block an entry, with the ids of the stats wanted.
[[nodiscard]] BuildResult BuildReadMessage(uint32_t titleId, std::span<const ReadEntry> entries, std::span<std::byte> output, size_t *size);

// Where an enumeration's page starts: at a rank, or around a user's entry.
struct PageStart {
    bool aroundUser = false;
    uint64_t userId = 0;     // with aroundUser
    uint32_t firstRank = 0;  // without
};

[[nodiscard]] BuildResult BuildEnumerateMessage(uint32_t titleId, uint32_t leaderboardId, const PageStart &start, uint32_t pageSize,
                                                std::span<const uint16_t> statIds, std::span<std::byte> output, size_t *size);

// A reset of a user's entry on a board; board 0 is every board. output holds at least RESET_MESSAGE_BYTES.
void BuildResetMessage(uint32_t titleId, uint64_t userId, uint32_t leaderboardId, std::span<std::byte> output);

// The reply buffers a read of these entries and an enumeration of a page of this size with these stats need.
[[nodiscard]] size_t GetReadReplyBytes(std::span<const ReadEntry> entries);
[[nodiscard]] size_t GetEnumerateReplyBytes(uint32_t pageSize, std::span<const uint16_t> statIds);

enum class ReplyStep : uint8_t {
    ITEM,        // one more item was read
    END,         // nothing is left to read
    TRUNCATED,   // the reply ends inside a stat, or inside a read's entry: CODE_SERVER_ERROR
    MISMATCHED,  // an item that was not asked for, or a value the format does not allow: CODE_INTERNAL_ERROR
    EXCESSIVE,   // an enumeration with more entries or stats than were asked for, or an entry of it whose fixed part or
                 // names do not fit the reply or their limits: CODE_FAILED
};

// What a reply with CODE_CAN_UPLOAD_ATTACHMENT is checked for before anything else: its body starts with the token for
// the upload (its kind, a path whose length is the 16-bit word at 0x1C, a last block with a length of its own), and
// the count of attachments follows the token. First the count, at most 20 (CODE_INVALID_ACCESS_TOKEN, also for a token
// longer than the 408 bytes a token may have), then the path's length, at most 256 (CODE_INVALID_STORAGE_PATH). 0 for a
// reply that passes both; what the reply does not hold reads as 0.
[[nodiscard]] uint32_t CheckAttachmentReply(std::span<const std::byte> reply);

// Takes one stat off the front of *bytes: its id, its type and its value. A string points into the bytes.
[[nodiscard]] ReplyStep ReadStat(std::span<const std::byte> *bytes, Stat *stat);

// Walks a read's reply: for each entry asked for, in the request's order, the entry's stats in the order the service
// sent them. NextEntry opens the next entry and checks that it is the one asked for; NextStat gives its stats, each
// of which must be one that was asked for, and END after as many as were asked for.
class ReadReplyReader {
public:
    ReadReplyReader(std::span<const std::byte> reply, std::span<const ReadEntry> entries);

    [[nodiscard]] ReplyStep NextEntry(size_t *entryIndex);
    [[nodiscard]] ReplyStep NextStat(Stat *stat);

private:
    std::span<const std::byte> rest;
    std::span<const ReadEntry> entries;
    size_t nextEntry = 0;
    size_t statsLeft = 0;
};

// One entry of an enumeration's page.
struct BoardEntry {
    uint64_t userId = 0;
    uint32_t rank = 0;
    int64_t rating = 0;
    std::span<const std::byte> name;      // a user's gamertag, as bytes
    std::span<const std::byte> nickname;  // UTF-16, or empty
};

// Walks an enumeration's reply: the board's size, then each entry and its stats.
class EnumerateReplyReader {
public:
    // pageSize and statCount are what the request asked for: a reply with more of either is refused.
    EnumerateReplyReader(std::span<const std::byte> reply, uint32_t pageSize, size_t statCount);

    // First: the entries on the board and in this reply, and the stats each entry has.
    [[nodiscard]] ReplyStep ReadHead(uint32_t *boardSize, uint32_t *entryCount, uint32_t *statsPerEntry);

    [[nodiscard]] ReplyStep NextEntry(BoardEntry *entry);
    [[nodiscard]] ReplyStep NextStat(Stat *stat);

private:
    std::span<const std::byte> rest;
    uint32_t pageSize;
    size_t statCount;
    uint32_t entriesLeft = 0;
    uint32_t statsPerEntry = 0;
    uint32_t statsLeft = 0;
};

// --- The client

enum class Result : uint8_t {
    IDLE,                 // no request was started
    RUNNING,
    DONE,                 // the service answered: GetCode is its result, and a read's or an enumeration's reply can be read
    NOT_SIGNED_IN,        // the sign-in is not established
    SERVICE_UNAVAILABLE,  // the sign-in was not granted the statistics service behind its gateway
    BUSY,                 // a request is under way
    INVALID_REQUEST,      // the request cannot be sent: GetCode says why
    REQUEST_TOO_LARGE,    // the message does not fit the request buffer, or the reply does not fit its buffer
    THROTTLED,            // the service forbids a request so soon after the one before
    REQUEST_FAILED,       // the request got no reply: GetCallResult says why
    SERVICE_FAILED,       // the service answered with a failure: GetCode has it
    REPLY_REFUSED,        // the reply does not answer what was asked, or is cut short: GetCode says which
};

[[nodiscard]] const char *DescribeResult(Result result);

enum class Request : uint8_t {
    NONE,
    WRITE,
    READ,
    ENUMERATE,
    RESET,
};

class Statistics {
public:
    // logon and transport outlive the Statistics, and so does requestBuffer, which every request is built in.
    Statistics(logon::Logon *logon, services::ServiceTransport *transport, std::span<std::byte> requestBuffer);
    ~Statistics();

    // Sets stats. RUNNING, or why the request cannot start. A request of the same kind that still waits for the
    // service's delay is dropped for the new one; any other request under way makes the new one BUSY.
    [[nodiscard]] Result StartWrite(std::span<const WriteEntry> entries, Milliseconds now);

    // The same write built an entry at a time, for a caller that holds its entries in another form: BeginWrite, then
    // AddWriteEntry for each entry, then SendWrite. BeginWrite and AddWriteEntry answer IDLE when the write can go
    // on, else why it cannot, as StartWrite does; SendWrite answers as StartWrite.
    [[nodiscard]] Result BeginWrite();
    [[nodiscard]] Result AddWriteEntry(const WriteEntry &entry);
    [[nodiscard]] Result SendWrite(Milliseconds now);

    // Asks for stats. entries and replyBuffer outlive the reading of the results; GetReadReplyBytes says how long
    // replyBuffer must be.
    [[nodiscard]] Result StartRead(std::span<const ReadEntry> entries, std::span<std::byte> replyBuffer, Milliseconds now);

    // Asks for a page of a board. replyBuffer outlives the reading of the results; GetEnumerateReplyBytes says how
    // long it must be.
    [[nodiscard]] Result StartEnumerate(uint32_t leaderboardId, const PageStart &start, uint32_t pageSize, std::span<const uint16_t> statIds,
                                        std::span<std::byte> replyBuffer, Milliseconds now);

    // Clears a user's entry on a board (0: on every board).
    [[nodiscard]] Result StartReset(uint64_t userId, uint32_t leaderboardId, Milliseconds now);

    // One step. Once a frame, after the transport's and the sign-in's Update. Returns GetResult.
    Result Update(Milliseconds now);

    // Ends a request under way.
    void Cancel();

    [[nodiscard]] Result GetResult() const;
    [[nodiscard]] Request GetRequest() const;

    // The code the service's own client library gives for the request.
    [[nodiscard]] uint32_t GetCode() const;

    // How the request itself ended, and the request with its connection and reply, for a log.
    [[nodiscard]] services::CallResult GetCallResult() const;
    [[nodiscard]] const services::Call &GetCall() const;

    // After a read is DONE: its reply, which has passed every check.
    [[nodiscard]] ReadReplyReader GetReadResults() const;

    // After an enumeration is DONE: its reply, which has passed every check.
    [[nodiscard]] EnumerateReplyReader GetEnumerateResults() const;

private:
    [[nodiscard]] bool Prepare(Request kind);
    [[nodiscard]] Result Refuse(Result reason, uint32_t failureCode);
    [[nodiscard]] Result RefuseBuild(BuildResult built);
    [[nodiscard]] Result Begin(Request kind, std::string_view path, size_t requestBytes, std::span<std::byte> replyBuffer, Milliseconds now);
    [[nodiscard]] services::Throttle &GetThrottle(Request kind);
    void SendRequest(Milliseconds now);
    void TakeReply();
    [[nodiscard]] uint32_t CheckReadReply() const;
    [[nodiscard]] uint32_t CheckEnumerateReply() const;

    logon::Logon *logon;
    services::ServiceTransport *transport;
    std::span<std::byte> requestBuffer;

    Result result = Result::IDLE;
    Request request = Request::NONE;
    uint32_t code = 0;
    services::Call call;
    std::array<services::Throttle, 4> throttles;  // write, read, enumerate, reset
    std::string_view requestPath;
    size_t requestSize = 0;
    size_t builtWriteBytes = 0;  // of a write that is built an entry at a time
    bool isCallStarted = false;
    Milliseconds startAt{0};

    std::array<std::byte, WRITE_REPLY_BYTES> smallReply{};
    std::span<std::byte> replyTarget;
    std::span<const ReadEntry> readEntries;
    uint32_t enumeratePageSize = 0;
    size_t enumerateStatCount = 0;
};

}  // namespace xodk::online::statistics
