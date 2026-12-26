// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The client of an online service's matchmaking service, where a console advertises a session other consoles can
// join and searches for the sessions of others. Four requests (online/services/services.h), each a message whose
// first word is its own length:
//
//     create, update     the host's console address, the session's four slot counters and its attributes; the reply
//                        names the session's id and the key consoles exchange keys with. The service chooses both
//     delete             the session's id
//     search             a query of the title's by its number, with the query's parameters; the reply holds a record
//                        for each session found: its id, its host's address, its key, its counters and the attributes
//                        the query returns
//
// An attribute is a 32-bit id, whose bits 20 to 23 are its type, and an integer, a string or a blob; a query's
// parameters are attributes whose ids carry the type alone.
//
// The messages are pure functions over byte spans; Matchmaking drives them over a sign-in, one request at a time,
// without waiting or allocating: the request is built in a buffer the caller gives, and a search's reply lands in the
// caller's buffer and is read in place. What a title does with a result (registering the key, the key exchange with
// the host, measuring the connection) is not part of this client.
//
//     matchmaking::Matchmaking sessions(&logon, &transport, requestBuffer);
//     sessions.StartCreate(slots, attributes, now);
//     // each frame: transport.Update(now); logon.Update(now); sessions.Update(now);
//     // sessions.GetResult() == matchmaking::Result::DONE: sessions.GetSession()

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include "online/logon/logon.h"
#include "online/presence/presence.h"
#include "online/services/services.h"

namespace xodk::online::matchmaking {

using Milliseconds = std::chrono::milliseconds;
using presence::ConsoleAddress;
using presence::SessionId;
using presence::SessionKey;

// --- Codes of the service's own client library

inline constexpr uint32_t CODE_INVALID_SESSION_ID = 0x80155100;  // an update or a delete of a session this console does not keep
inline constexpr uint32_t CODE_INVALID_TITLE_ID = 0x80155101;    // the service's: it does not know the title
inline constexpr uint32_t CODE_STRING_TOO_LONG = 0x8015510C;     // the service's: a string over its limit
inline constexpr uint32_t CODE_BLOB_TOO_LONG = 0x8015510D;       // the service's: a blob over its limit
inline constexpr uint32_t CODE_INVALID_DATA_TYPE = 0x80155102;
inline constexpr uint32_t CODE_SERVER_ERROR = 0x8015511E;        // a reply whose status is not 200, or a search reply without a body

// --- Attributes

inline constexpr uint32_t ATTRIBUTE_TYPE_MASK = 0x00F00000;
inline constexpr uint32_t ATTRIBUTE_INTEGER = 0x00000000;
inline constexpr uint32_t ATTRIBUTE_STRING = 0x00100000;
inline constexpr uint32_t ATTRIBUTE_BLOB = 0x00200000;
inline constexpr uint32_t ATTRIBUTE_NULL = 0x00F00000;  // a query's parameter that is left out

// The service takes a string of at most this many UTF-16 characters, its terminator included, and a blob of at most
// this many bytes, and refuses longer ones; the console sends what it is given.
inline constexpr size_t SERVICE_STRING_CHARACTERS = 400;
inline constexpr size_t SERVICE_BLOB_BYTES = 800;
// What a message can carry: a string's or a blob's length travels in 16 bits.
inline constexpr size_t MAXIMUM_VALUE_BYTES = 0xFFFF;

// An attribute of a session, or a parameter of a query. The type bits of id say which of the values counts.
struct Attribute {
    uint32_t id = 0;
    uint64_t integer = 0;
    std::string_view text;             // UTF-8, without a terminator
    std::span<const std::byte> blob;
    bool changed = true;               // an update sends only the attributes that have changed
};

enum class BuildResult : uint8_t {
    SUCCESS,
    INVALID_DATA_TYPE,  // an id whose type bits name no type: CODE_INVALID_DATA_TYPE
    STRING_TOO_LONG,    // a string whose length does not fit 16 bits: CODE_STRING_TOO_LONG
    BLOB_TOO_LONG,      // a blob whose length does not fit 16 bits: CODE_BLOB_TOO_LONG
    BUFFER_TOO_SMALL,   // the message does not fit the output
};

[[nodiscard]] const char *DescribeBuildResult(BuildResult result);

// --- Messages

inline constexpr std::string_view HOST_PATH = "/xmatch/xmatchhost.srf";
inline constexpr std::string_view SEARCH_PATH = "/xmatch/xmatchclient.srf";
inline constexpr std::string_view DELETE_PATH = "/xmatch/xmatchhostdelete.srf";

// The reply buffer of a create, an update, a delete and a search for one session by its id.
inline constexpr size_t HOST_REPLY_BYTES = 280;

// A session's slot counters.
struct Slots {
    uint32_t publicOpen = 0;
    uint32_t privateOpen = 0;
    uint32_t publicFilled = 0;
    uint32_t privateFilled = 0;
};

struct SessionMessage {
    SessionId sessionId{};     // a create: MakeNewSessionId; an update: the session's
    uint32_t titleId = 0;
    ConsoleAddress hostAddress{};
    Slots slots;
    std::span<const Attribute> attributes;
    bool changedOnly = false;  // an update: only the attributes marked as changed travel
};

// The id field of a create: the console's NAT type (1 open, 2 moderate, 3 strict) in the top four bits of the first
// byte, the rest zero.
[[nodiscard]] SessionId MakeNewSessionId(uint8_t natType);

// The message of a create or an update into output.
[[nodiscard]] BuildResult BuildSessionMessage(const SessionMessage &message, std::span<std::byte> output, size_t *size);

inline constexpr size_t DELETE_MESSAGE_BYTES = 16;

// The message of a delete; output holds at least DELETE_MESSAGE_BYTES.
void BuildDeleteMessage(const SessionId &sessionId, uint32_t titleId, std::span<std::byte> output);

// The query number of a search for one session by its id.
inline constexpr uint32_t PROCEDURE_FIND_FROM_ID = 0xFFFFFFFF;

struct SearchMessage {
    uint32_t titleId = 0;
    uint32_t procedureIndex = 0;  // the title's query number
    ConsoleAddress consoleAddress{};
    uint16_t userCount = 0;       // the users signed in on the console, guests included
    uint16_t natType = 0;
    std::span<const Attribute> parameters;  // in the query's order; each id is its type bits alone
};

[[nodiscard]] BuildResult BuildSearchMessage(const SearchMessage &message, std::span<std::byte> output, size_t *size);

// What a create or an update returned.
struct SessionInfo {
    bool hasSession = false;  // the reply named a session
    SessionId sessionId{};
    SessionKey key{};
};

// Reads the reply of a create or an update: empty names no session; else the id and the key. False for a reply that
// is not empty and too short for both, which the service's own client reads all the same.
[[nodiscard]] bool ParseSessionReply(std::span<const std::byte> reply, SessionInfo *info);

// A column of a query's results: its type and, for a string, the most characters with the terminator, for a blob
// the most bytes.
struct ResultColumn {
    uint32_t type = ATTRIBUTE_INTEGER;
    size_t maximumLength = 0;
};

// The reply buffer a search for at most maximumResults sessions with these columns needs.
[[nodiscard]] size_t GetSearchReplyBytes(size_t maximumResults, std::span<const ResultColumn> columns);

// A search reply's bytes before its first record, and a record's bytes before its attributes' offsets.
inline constexpr size_t SEARCH_REPLY_HEAD_BYTES = 12;
inline constexpr size_t RESULT_FIXED_BYTES = 84;

// One session of a search's reply. record is the record inside the reply.
struct SearchResult {
    SessionId sessionId{};
    ConsoleAddress hostAddress{};
    SessionKey key{};
    Slots slots;
    uint32_t attributeCount = 0;
    std::span<const std::byte> record;
};

// Walks the records of a search reply: a record counts while at least a record's fixed bytes are left and its own
// length does not reach past the reply, and the walk steps by that length whatever it is, up to maximumResults. A
// record that says its length is 0 therefore counts again and again.
class SearchResultReader {
public:
    SearchResultReader(std::span<const std::byte> reply, size_t maximumResults);

    [[nodiscard]] bool ReadNext(SearchResult *result);

private:
    std::span<const std::byte> rest;
    size_t resultsLeft;
};

// An attribute of a result: type is one of the ATTRIBUTE_ values; text and blob point into the record.
struct ResultAttribute {
    uint32_t type = ATTRIBUTE_NULL;
    uint64_t integer = 0;
    std::string_view text;  // UTF-8, as it travels
    std::span<const std::byte> blob;
};

// The attribute at index of a result. False when the result has no such attribute, its id is not one of the four
// types alone, or its offset or its value lies outside the record.
[[nodiscard]] bool ReadResultAttribute(const SearchResult &result, size_t index, ResultAttribute *attribute);

// --- The client

enum class Result : uint8_t {
    IDLE,                 // no request was started
    RUNNING,
    DONE,                 // the service answered: GetSession or GetReply has the answer
    NOT_SIGNED_IN,        // the sign-in is not established
    SERVICE_UNAVAILABLE,  // the sign-in was not granted the matchmaking service behind its gateway
    BUSY,                 // a request is under way
    INVALID_ATTRIBUTE,    // an attribute cannot be sent: GetCode says why
    REQUEST_TOO_LARGE,    // the message does not fit the request buffer, or a search's reply buffer is under 280 bytes
    UNKNOWN_SESSION,      // an update or a delete of a session that is not among the last four the service named
    THROTTLED,            // the service forbids a request so soon after the one before
    REQUEST_FAILED,       // the request got no reply: GetCallResult says why
    SERVICE_FAILED,       // the service answered with a failure: GetCode has it
    REPLY_REFUSED,        // a create's or an update's reply is too short
};

[[nodiscard]] const char *DescribeResult(Result result);

enum class Request : uint8_t {
    NONE,
    CREATE,
    UPDATE,
    DELETE,
    SEARCH,
};

// The sessions whose ids a console keeps for updates and deletes.
inline constexpr size_t KEPT_SESSIONS = 4;

class Matchmaking {
public:
    // logon and transport outlive the Matchmaking, and so does requestBuffer, which every request is built in.
    Matchmaking(logon::Logon *logon, services::ServiceTransport *transport, std::span<std::byte> requestBuffer);
    ~Matchmaking();

    // Advertises a new session with every attribute given. RUNNING, or why the request cannot start.
    [[nodiscard]] Result StartCreate(const Slots &slots, std::span<const Attribute> attributes, Milliseconds now);

    // Replaces the counters of a session this console advertises and sends the attributes marked as changed.
    [[nodiscard]] Result StartUpdate(const SessionId &sessionId, const Slots &slots, std::span<const Attribute> attributes, Milliseconds now);

    // Stops advertising a session this console keeps.
    [[nodiscard]] Result StartDelete(const SessionId &sessionId, Milliseconds now);

    // Runs the title's query with this number. The reply lands in replyBuffer, which outlives the results' use and
    // is at least HOST_REPLY_BYTES long; GetSearchReplyBytes says how long it must be for the query's columns. A reply
    // longer than the buffer is cut there, and the results are the records that lie whole inside it.
    [[nodiscard]] Result StartSearch(uint32_t procedureIndex, std::span<const Attribute> parameters, size_t maximumResults,
                                     std::span<std::byte> replyBuffer, Milliseconds now);

    // Looks one session up by its id: at most one result, without the title's attributes.
    [[nodiscard]] Result StartFind(const SessionId &sessionId, Milliseconds now);

    // The same with the reply in replyBuffer, as StartSearch takes it: for a caller that runs its searches in a buffer
    // of its own.
    [[nodiscard]] Result StartFind(const SessionId &sessionId, std::span<std::byte> replyBuffer, Milliseconds now);

    // One step. Once a frame, after the transport's and the sign-in's Update. Returns GetResult.
    Result Update(Milliseconds now);

    // Ends a request under way.
    void Cancel();

    [[nodiscard]] Result GetResult() const;
    [[nodiscard]] Request GetRequest() const;

    // The code the service's own client library gives for the request: 0 once DONE.
    [[nodiscard]] uint32_t GetCode() const;

    // How the request itself ended, and the request with its connection and reply, for a log.
    [[nodiscard]] services::CallResult GetCallResult() const;
    [[nodiscard]] const services::Call &GetCall() const;

    // After a create or an update is DONE: the session the service named.
    [[nodiscard]] const SessionInfo &GetSession() const;

    // After a search or a find is DONE: its results, read in place.
    [[nodiscard]] SearchResultReader GetResults() const;

    // True for a session this console may update and delete: one of the last four a create's or an update's reply named.
    [[nodiscard]] bool IsKeptSession(const SessionId &sessionId) const;

private:
    [[nodiscard]] Result Begin(Request kind, services::Throttle *throttle, std::string_view path, size_t requestBytes, std::span<std::byte> replyBuffer,
                               Milliseconds now);
    [[nodiscard]] Result Refuse(Result reason, uint32_t failureCode);
    [[nodiscard]] bool PrepareAddress(ConsoleAddress *address, uint8_t *natType);
    void SendRequest(Milliseconds now);
    void TakeReply();
    void KeepSession(const SessionId &sessionId);
    void ForgetSession(const SessionId &sessionId);

    logon::Logon *logon;
    services::ServiceTransport *transport;
    std::span<std::byte> requestBuffer;

    Result result = Result::IDLE;
    Request request = Request::NONE;
    uint32_t code = 0;
    services::Call call;
    services::Throttle hostThrottle;
    services::Throttle searchThrottle;
    services::Throttle deleteThrottle;
    std::string_view requestPath;
    size_t requestSize = 0;
    bool isCallStarted = false;
    Milliseconds startAt{0};
    size_t maximumResults = 0;

    std::array<std::byte, HOST_REPLY_BYTES> hostReply{};
    std::span<std::byte> replyTarget;
    SessionInfo session;
    std::array<SessionId, KEPT_SESSIONS> keptSessions{};  // newest first
    size_t keptCount = 0;
};

}  // namespace xodk::online::matchmaking
