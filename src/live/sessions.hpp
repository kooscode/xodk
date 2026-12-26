// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Sessions: a console that hosts one advertises it with the matchmaking service, other consoles search for it, measure
// their connection to its host and join it. The service gives a session an id and a key; a console that registers the
// two can be reached by every other console that has them, and reaches them, through ordinary sockets: the address of
// another console in a session is a secure address, 0.x.y.z, that this header hands out and that the sockets of
// <xodk/network/sockets.hpp>, <sys/socket.h> and <winsock2.h> take like any other. What travels between two consoles
// is encrypted and authenticated with keys made from the session's. The C API is <xodk/live/sessions.h>.
//
//   The host:                                              A joining console:
//     live::StartCreateSession(options);                     live::StartSearch(search);
//     ...SESSION_REQUEST_DONE                                ...SEARCH_DONE
//     live::Session session;                                 live::SearchResult result;
//     live::GetHostedSession(&session);                      live::GetSearchResult(0, &result);
//     live::RegisterSessionKey(session.id, session.key);     live::RegisterSessionKey(result.session, result.key);
//     live::StartListening(session.id, listen);              live::GetSecureAddress(result.host, result.session, &host);
//     network::Bind(socket, 1000);                           network::Bind(socket, 1000);
//     network::ReceiveFrom(socket, buffer, &size, &from);    network::SendTo(socket, {host, 1000}, data);
//
// The first datagram or connection to a secure address starts the key exchange with that console (a second or less,
// ten at most); what is sent meanwhile waits. The host does nothing for it: a joining console appears as the sender of
// the first datagram, or as the peer of an accepted connection. A datagram to a secure address carries at most
// MAX_DATAGRAM_BYTES.
//
// Every function here is called from the thread that calls live::Update, and needs the Live state the first
// live::StartSignIn makes: before it, a call that returns a Result answers NOT_SIGNED_IN. The sockets are used from
// any thread.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <xodk/live/live.hpp>
#include <xodk/network/network.hpp>

namespace xodk::live {

// --- A session and where its consoles are

// A session's id is live::SessionId (live.hpp).

// The key of a session: who has it can talk to the session's consoles. A title passes it on only inside the session.
struct SessionKey {
    std::array<uint8_t, 16> bytes;
};

// Where a console is, as the service and other consoles hand it on: opaque to a title, which copies it whole.
struct ConsoleAddress {
    std::array<uint8_t, 36> bytes;

    friend constexpr bool operator==(const ConsoleAddress &, const ConsoleAddress &) = default;
};

// This console's own address; all zeros in its public part while not signed in, and all zeros before the first
// sign-in. Each sign-in gives the console a new one.
[[nodiscard]] ConsoleAddress GetOwnConsoleAddress();

// --- Attributes

// What a session says about itself and a search asks for: numbered values the title defines with the service's
// tools. An id's kind is part of the id.
enum class AttributeKind : uint8_t {
    INTEGER,
    TEXT,
    BLOB,
    NONE,  // in a search's parameters: a parameter left out
};

inline constexpr size_t MAX_ATTRIBUTES = 64;
inline constexpr size_t MAX_ATTRIBUTE_TEXT_BYTES = 400;  // with the terminating zero the text travels with
inline constexpr size_t MAX_ATTRIBUTE_BLOB_BYTES = 800;

// The id of a title's attribute number (0 to 0xFFFF) of a kind.
[[nodiscard]] constexpr uint32_t MakeAttributeId(AttributeKind kind, uint16_t number)
{
    // The kind's place in an id, as the matchmaking service reads it.
    constexpr uint32_t KIND_BITS[] = {0x00000000, 0x00100000, 0x00200000, 0x00F00000};
    return KIND_BITS[static_cast<size_t>(kind) & 3] | number;
}

struct Attribute {
    uint32_t id = 0;                           // MakeAttributeId; in a search's parameters and results the kind alone counts
    AttributeKind kind = AttributeKind::NONE;
    uint64_t integer = 0;                      // INTEGER
    std::string_view text;                     // TEXT, UTF-8
    std::span<const std::byte> blob;           // BLOB
};

// --- Hosting a session

struct SessionSlots {
    uint32_t publicOpen = 0;
    uint32_t publicFilled = 0;
    uint32_t privateOpen = 0;
    uint32_t privateFilled = 0;
};

struct SessionOptions {
    SessionSlots slots;
    std::span<const Attribute> attributes;  // read during the call
};

struct Session {
    SessionId id;
    SessionKey key;
};

// The sessions a console hosts at one time.
inline constexpr size_t MAX_HOSTED_SESSIONS = 4;

// Advertises a session of this console with the matchmaking service. SUCCESS: under way; SESSION_REQUEST_DONE and
// GetSessionRequestResult say how it ended, and GetHostedSession then has its id and key. The service makes both.
// Otherwise nothing was started: BUSY while a create, update or delete runs, NOT_SIGNED_IN, SERVICE_NOT_GRANTED,
// THROTTLED, INVALID_ARGUMENT for an attribute whose kind is NONE or is not its id's, TOO_LARGE for more than
// MAX_ATTRIBUTES, a text or a blob over its limit, or a message of more than 4 096 bytes. With MAX_HOSTED_SESSIONS
// hosted, the oldest is no longer this console's to update or delete.
[[nodiscard]] Result StartCreateSession(const SessionOptions &options);

// Changes a hosted session's slots and the attributes given; the others stay. INVALID_ARGUMENT for a session this
// console does not host.
[[nodiscard]] Result StartUpdateSession(const SessionId &session, const SessionOptions &options);

// Takes the session off the service; the console stops hosting it whatever the service answers. Consoles that are in
// it stay connected until the key is unregistered.
[[nodiscard]] Result StartDeleteSession(const SessionId &session);

// RUNNING, SUCCESS, or why the last create, update or delete failed.
[[nodiscard]] Result GetSessionRequestResult();

// The session the console hosts that the last create made; false when the console hosts none.
[[nodiscard]] bool GetHostedSession(Session *session);

// A console's address changes with each sign-in, and a host answers only consoles that name its current one. After
// a new sign-in Live therefore advertises each hosted session again by itself, as an update with the session's slots:
// HOSTED_SESSION_ADVERTISED says that searches find the session at the console's new address, HOSTED_SESSION_LOST
// that the service did not take the update (the event's result says why) and the console no longer hosts the session.
// Until one of the two has come for every hosted session, a create, update or delete may answer BUSY.

// --- Searching

inline constexpr size_t MAX_SEARCH_RESULTS = 50;

struct SearchOptions {
    uint32_t query = 0;                     // the number of a query the title defined with the service's tools
    std::span<const Attribute> parameters;  // the query's parameters, in its order
    size_t maximumResults = 10;             // the most sessions kept, 1 to MAX_SEARCH_RESULTS; the service decides how many it sends
    std::span<std::byte> replyBuffer;       // holds the reply until the next search: GetSearchReplyBytes says how much it needs
};

// The bytes a reply of maximumResults sessions needs, each with attributes of these kinds (a result's attributes are
// the ones the query returns).
[[nodiscard]] size_t GetSearchReplyBytes(size_t maximumResults, std::span<const AttributeKind> returnedKinds);

// The least a reply buffer may be: what a search for one session without attributes needs.
inline constexpr size_t MIN_SEARCH_REPLY_BYTES = 280;

// Asks the service for sessions. SUCCESS: under way; SEARCH_DONE and GetSearchRequestResult say how it ended. A reply
// that is longer than replyBuffer gives the sessions that fit. Otherwise nothing was started: BUSY while a search
// runs, NOT_SIGNED_IN, SERVICE_NOT_GRANTED, THROTTLED, INVALID_ARGUMENT for a maximumResults outside its range,
// TOO_LARGE for a replyBuffer under MIN_SEARCH_REPLY_BYTES, more than MAX_ATTRIBUTES parameters or parameters of more
// than 2 048 bytes.
[[nodiscard]] Result StartSearch(const SearchOptions &options);

// Asks for one session by its id: for a friend's session, or an invite's. The result has none of the title's
// attributes.
[[nodiscard]] Result StartFindSession(const SessionId &session, std::span<std::byte> replyBuffer);

// RUNNING, SUCCESS, or why the last search failed.
[[nodiscard]] Result GetSearchRequestResult();

struct SearchResult {
    SessionId session;
    SessionKey key;
    ConsoleAddress host;
    SessionSlots slots;
    size_t attributeCount;
};

// How many sessions the last search found; 0 while it runs and after a failure.
[[nodiscard]] size_t GetSearchResultCount();

// A found session, and one of its attributes by its place in the query's list of returned attributes. Text and blob
// point into the search's reply buffer. False for a place that does not exist or an attribute the reply does not hold
// as the query defines it.
[[nodiscard]] bool GetSearchResult(size_t index, SearchResult *result);
[[nodiscard]] bool GetSearchResultAttribute(size_t index, size_t attributeIndex, Attribute *attribute);

// --- A session's key

inline constexpr size_t MAX_SESSION_KEYS = 4;

// Registers a session: from now on this console answers the session's consoles and can reach them. ALREADY_REGISTERED,
// TABLE_FULL (MAX_SESSION_KEYS are registered), INVALID_ARGUMENT for an id that is no online session's. A key stays
// registered through a sign-out, until UnregisterSessionKey or live::Shutdown.
[[nodiscard]] Result RegisterSessionKey(const SessionId &session, const SessionKey &key);

// Ends every connection of the session (each console is told), stops listening for it, and forgets the key.
// NOT_REGISTERED.
[[nodiscard]] Result UnregisterSessionKey(const SessionId &session);

// --- Secure addresses

inline constexpr size_t MAX_CONSOLES = 30;          // the consoles a title has secure addresses for at one time
inline constexpr size_t MAX_DATAGRAM_BYTES = 1304;  // the most data a datagram to a secure address carries

// The address that stands for a console in a registered session, for sockets: 0.x.y.z. Nothing is sent. The console's
// own address gives 127.0.0.1. NOT_REGISTERED, TABLE_FULL (MAX_CONSOLES), INVALID_ARGUMENT for an address without its
// public part. A console that was lost, or whose console address has changed, gets a new secure address.
[[nodiscard]] Result GetSecureAddress(const ConsoleAddress &console, const SessionId &session, network::Ipv4Address *address);

// The console and session behind a secure address, such as the sender of a datagram: to hand a joining console's
// address to the other players. INVALID_ARGUMENT for an address that stands for no console, or for a lost one.
[[nodiscard]] Result GetConsoleAddress(network::Ipv4Address address, ConsoleAddress *console, SessionId *session);

enum class ConnectStatus : uint8_t {
    IDLE,       // nothing was sent yet
    PENDING,    // the key exchange is under way
    CONNECTED,
    LOST,       // the console did not answer, said goodbye, or the address stands for nothing
};

[[nodiscard]] const char *DescribeConnectStatus(ConnectStatus status);
[[nodiscard]] ConnectStatus GetConnectStatus(network::Ipv4Address address);

// Starts the key exchange with the console without sending anything of the title's: for a title that wants to know
// that the console answers before it shows the player as joined. CONSOLE_CONNECTED or CONSOLE_LOST says how it ended.
// NOT_SIGNED_IN, INVALID_ARGUMENT for an address that stands for no console, or for a lost one.
[[nodiscard]] Result ConnectToConsole(network::Ipv4Address address);

// Ends the connection to one console (it is told) and gives its secure address back. INVALID_ARGUMENT for an address
// that stands for no console.
[[nodiscard]] Result ReleaseSecureAddress(network::Ipv4Address address);

// CONSOLE_CONNECTED comes for each console whose key exchange completes, whichever console started it, and
// CONSOLE_LOST for each console that was connected or connecting and no longer answers, said goodbye or went with
// the sign-in. A connection the title ends itself (ReleaseSecureAddress, UnregisterSessionKey, live::SignOut) leaves
// no event. Live looks at the connections once in each live::Update.

// --- Quality of service

inline constexpr size_t MAX_QUALITY_DATA_BYTES = 256;
inline constexpr size_t MAX_QUALITY_TARGETS = 8;
inline constexpr uint32_t MAX_QUALITY_PROBES = 64;

struct ListenOptions {
    std::span<const std::byte> data;  // what searching consoles get: a map's name, the players, whatever the title shows
    uint32_t bitsPerSecond = 32000;   // the most the answers may take of the host's line: 4 000 to 100 000 000
    bool enabled = true;              // false: answers say that the session takes nobody at the moment
};

// Answers the quality probes of consoles that search for a registered session; a second call changes the data, the
// rate or the switch. NOT_REGISTERED, INVALID_ARGUMENT for more than MAX_QUALITY_DATA_BYTES of data. A rate outside
// its range is taken as the nearest one inside.
[[nodiscard]] Result StartListening(const SessionId &session, const ListenOptions &options);

void StopListening(const SessionId &session);

// A host to measure: what a search result holds.
struct QualityTarget {
    ConsoleAddress host;
    SessionId session;
    SessionKey key;
};

struct QualityOptions {
    uint32_t probes = 8;             // pairs of probes per host, up to MAX_QUALITY_PROBES; 0: only the hosts' data
    uint32_t bitsPerSecond = 64000;  // the most the probes may take of this console's line
};

// Starts measuring the connection to each host (none of the keys needs to be registered). *lookup names the lookup
// for the calls below and is never 0. TABLE_FULL when two lookups run or there are more than MAX_QUALITY_TARGETS
// hosts, INVALID_ARGUMENT for no host or more than MAX_QUALITY_PROBES probes, NOT_SIGNED_IN. QUALITY_LOOKUP_DONE comes
// when every host is done with.
[[nodiscard]] Result StartQualityLookup(std::span<const QualityTarget> targets, const QualityOptions &options, uint32_t *lookup);

struct QualityInfo {
    bool done;                // nothing more will come for this host
    bool contacted;           // the host answered
    bool disabled;            // its listener is switched off
    uint8_t probesSent;       // pairs and requests for the host's data sent: QualityOptions::probes + 1 when nothing was lost
    uint8_t probesAnswered;   // pairs the host answered whole: QualityOptions::probes at most
    uint16_t minimumRoundTripMilliseconds;  // 0xFFFF: not measured
    uint16_t medianRoundTripMilliseconds;
    uint32_t upstreamBitsPerSecond;         // towards the host; 0: not measured
    uint32_t downstreamBitsPerSecond;
    std::span<const std::byte> data;        // the host's data once done, valid until the lookup is released
};

// How many hosts of the lookup are not done with yet (a host that never answers takes 10 seconds).
[[nodiscard]] size_t GetQualityPendingCount(uint32_t lookup);

// What is known of a host, by its place in the targets; false for a place or a lookup that does not exist.
[[nodiscard]] bool GetQualityInfo(uint32_t lookup, size_t targetIndex, QualityInfo *info);

void ReleaseQualityLookup(uint32_t lookup);

}  // namespace xodk::live
