// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The client of an online service's presence service, which a signed-in console tells that its users are there and
// which tells the console about their friends. Three things make it up:
//
//     the alive request     one request after the sign-in (online/services/services.h) with a record for every user
//                           that is not a guest; the reply holds each user's result and, when the console's copy is
//                           out of date, the user's friends list and mute list. A request that fails ends the sign-in
//     the pulses            the sign-in's periodic pulse to the gateway carries each user's state (flags, session,
//                           title data) until the gateway confirms it, and acknowledges the gateway's notifications
//     the notifications     the gateway's pulse replies say, per user, which queues of the service hold news (friend
//                           requests, friends' presence, invites) and whether an invite waits
//
// The messages are pure functions over byte spans (BuildAliveMessage, AliveReplyReader); Presence drives them over a
// sign-in, without waiting or allocating: the title steps it once a frame. There is no message that signs a user out
// of the presence service: the sign-in's end (logon::Logon::SignOut) tells the gateway, and Stop only detaches this
// client from the sign-in.
//
//     services::ServiceTransport transport(&logon, &environment);
//     presence::Presence presence(&logon, &transport, &environment);
//     // once logon is ESTABLISHED:
//     presence.Start(now);
//     // each frame: transport.Update(now); logon.Update(now); presence.Update(now);
//     // presence.GetResult() == presence::Result::ALIVE: GetUser, GetFriends, GetMutedUsers, SetUserState, ...

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include "online/gateway/gateway.h"
#include "online/logon/logon.h"
#include "online/services/services.h"

namespace xodk::online::presence {

using Milliseconds = std::chrono::milliseconds;

// --- Codes of the service's own client library

inline constexpr uint32_t CODE_FAILED = 0x80004005;          // a reply whose status is not 200, or without a body
inline constexpr uint32_t CODE_OVERFLOW = 0x80150001;        // a reply in which a length or a count is not what the format allows
inline constexpr uint32_t CODE_SUCCESS = 0x001500F0;         // the plain success a reply may name
inline constexpr uint32_t CODE_LOGON_TIMED_OUT = 0x80151911;  // the sign-in's 90 seconds ran out
inline constexpr uint32_t CODE_INTERNAL_ERROR = 0x80150007;  // a friends list that makes no sense
// The results for a user that are kept or acted on; any other failure for a user fails the whole request.
inline constexpr uint32_t CODE_USER_HAS_MESSAGE = 0x001512F0;          // kept as the user's result; messages wait
inline constexpr uint32_t CODE_USER_MESSAGES_WAITING = 0x001512F1;     // messages wait; the user's result stays
inline constexpr uint32_t CODE_USER_REQUIRES_MANAGEMENT = 0x80151200;  // kept as the user's result; messages wait

// --- Messages

inline constexpr std::string_view PRESENCE_PATH = "/xpnfront/xpresence.srf";

// Every message to and from the service starts with this header.
inline constexpr size_t MESSAGE_HEADER_BYTES = 32;
inline constexpr uint32_t MESSAGE_ALIVE = 0x401;

struct MessageHeader {
    uint32_t type = 0;
    uint32_t bodyBytes = 0;      // the bytes that follow the header
    uint32_t requestNumber = 0;  // 1 for a sign-in's first message, one higher for each after it; a reply echoes its request's
    std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> identification{};  // the console's, from the gateway
};

// output holds at least MESSAGE_HEADER_BYTES.
void WriteMessageHeader(const MessageHeader &header, std::span<std::byte> output);

// False when bytes is shorter than a header.
[[nodiscard]] bool ReadMessageHeader(std::span<const std::byte> bytes, MessageHeader *header);

// A console's address as other consoles and the service use it: its own IPv4 address, the address and UDP port the
// gateway sees it at (both in network order), its Ethernet address and its online identification.
inline constexpr size_t CONSOLE_ADDRESS_BYTES = 36;
using ConsoleAddress = std::array<std::byte, CONSOLE_ADDRESS_BYTES>;

[[nodiscard]] ConsoleAddress MakeConsoleAddress(const logon::IPv4Address &localAddress, const gateway::ConsoleDescription &console,
                                                const std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> &ethernetAddress);

inline constexpr size_t SESSION_ID_BYTES = 8;
inline constexpr size_t SESSION_KEY_BYTES = 16;
using SessionId = std::array<std::byte, SESSION_ID_BYTES>;
using SessionKey = std::array<std::byte, SESSION_KEY_BYTES>;

// The longest gamertag, without its NUL.
inline constexpr size_t MAXIMUM_GAMERTAG_BYTES = 16;

// One user's record in the alive request.
struct AliveUser {
    uint64_t userId = 0;
    std::string_view gamertag;    // 1 to MAXIMUM_GAMERTAG_BYTES characters
    ConsoleAddress consoleAddress{};
    SessionId sessionId{};        // the console's own session and its key, made anew at each sign-in
    SessionKey sessionKey{};
    uint32_t friendsVersion = 0;  // of the console's copy of the user's friends list; 0 for none
    uint32_t muteVersion = 0;     // of its copy of the mute list
    uint32_t titleId = 0;
};

// The record's bytes before the gamertag, header included.
inline constexpr size_t ALIVE_FIXED_BYTES = 0x98;
// The longest record, and the longest request (four users).
inline constexpr size_t MAXIMUM_ALIVE_MESSAGE_BYTES = ALIVE_FIXED_BYTES + MAXIMUM_GAMERTAG_BYTES + 1;
inline constexpr size_t MAXIMUM_ALIVE_REQUEST_BYTES = logon::PORT_COUNT * MAXIMUM_ALIVE_MESSAGE_BYTES;

// One user's alive message into output: the header, the record and the gamertag with its NUL. False for a gamertag
// that is empty or too long, or an output that is too small.
[[nodiscard]] bool BuildAliveMessage(uint32_t requestNumber, const std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> &identification,
                                     const AliveUser &user, std::span<std::byte> output, size_t *size);

inline constexpr size_t MAXIMUM_FRIENDS = 100;
inline constexpr size_t MAXIMUM_MUTED_USERS = 250;

// The reply buffer an alive request with this many users has: a longer reply fails the request.
[[nodiscard]] constexpr size_t GetAliveReplyBytes(size_t userCount)
{
    return 256 + 4748 * userCount;
}

enum class FriendStatus : uint8_t {
    FRIEND = 0,
    REQUEST_SENT = 1,      // this user asked; the other has not answered
    REQUEST_RECEIVED = 2,  // the other asked; this user has not answered
};

struct Friend {
    uint64_t userId = 0;
    FriendStatus status = FriendStatus::FRIEND;
    std::array<char, MAXIMUM_GAMERTAG_BYTES + 1> gamertag{};  // NUL-terminated
    uint32_t version = 0;  // the list version that last set the entry, for one the hard disk held; 0: the list's own
};

enum class ReplyStep : uint8_t {
    RECORD,     // one more record was read
    END,        // every record the request asked for was read
    OVERFLOW,   // a length, a count or the record's number is not what the format allows: CODE_OVERFLOW
    MALFORMED,  // a friends list that makes no sense (a status that does not exist, an entry without an id or a
                // gamertag, entries under a version that stands for no list): CODE_INTERNAL_ERROR
};

// What a reply's record is checked against: one user's message in the request.
struct AliveRequestRecord {
    uint32_t requestNumber = 0;
    uint32_t friendsVersion = 0;
    uint32_t muteVersion = 0;
};

// One user's record of the reply.
struct AliveReplyRecord {
    size_t requestIndex = 0;      // which of the request's records it answers
    uint32_t code = 0;            // the service's result for the user
    uint32_t friendsVersion = 0;
    uint32_t muteVersion = 0;
    bool hasFriends = false;      // the friends list follows: its version is not the request's
    bool hasMutedUsers = false;
    uint16_t friendCount = 0;     // 0 for a list that does not follow
    uint16_t mutedUserCount = 0;
    std::span<const std::byte> friendEntries;  // inside the reply; read with ReadFriendEntry
    std::span<const std::byte> mutedUserEntries;
};

// Walks the records of an alive reply: as many as the request had messages, in the order they come. A record's type
// is not looked at. Each is checked as it is read: its length (at least the 16 bytes of its fixed fields, and inside
// the reply), the request it answers, and the lists whose versions are not the request's (the counts, every entry,
// and, when the mute list follows, that the entries end where the record ends). What a record holds after its entries
// when the mute list does not follow, and what the reply holds after its last record, is skipped.
class AliveReplyReader {
public:
    AliveReplyReader(std::span<const std::byte> reply, std::span<const AliveRequestRecord> requests);

    [[nodiscard]] ReplyStep ReadNext(AliveReplyRecord *record);

private:
    std::span<const std::byte> rest;
    std::span<const AliveRequestRecord> requests;
    size_t recordsLeft;
};

// Takes the next friend off the front of a record's entries, which AliveReplyReader has checked.
void ReadFriendEntry(std::span<const std::byte> *entries, Friend *entry);

// The muted user at index of a record's entries.
[[nodiscard]] uint64_t ReadMutedUser(std::span<const std::byte> entries, size_t index);

// --- A user's state and notifications

// The state flags a title sets for a user.
inline constexpr uint32_t STATE_ONLINE = 0x00000001;
inline constexpr uint32_t STATE_PLAYING = 0x00000002;
inline constexpr uint32_t STATE_VOICE = 0x00000008;
inline constexpr uint32_t STATE_JOINABLE = 0x00000010;
// What the state sent holds besides: a second bit for a user whose ONLINE flag is clear, and the number of guests
// signed in with the user.
inline constexpr uint32_t STATE_ONLINE_CLEARED = 0x00000004;
inline constexpr uint32_t STATE_GUESTS_SHIFT = 5;
inline constexpr uint32_t STATE_GUESTS_MASK = 0x00000060;

// The flags as they travel: the title's, with ONLINE and STATE_ONLINE_CLEARED set for a user whose ONLINE flag is
// clear, and the guest count.
[[nodiscard]] uint32_t MakeStateFlags(uint32_t titleFlags, uint32_t guestCount);

// The notifications the gateway keeps for a user. A console stores them as 15 words: a notification of index i with
// e extra words takes the words i to i + e.
inline constexpr size_t NOTIFICATION_STORE_WORDS = 15;
inline constexpr uint8_t NOTIFICATION_QUEUES = 0;  // one extra word: the queues of the service that hold items for the user
inline constexpr uint8_t NOTIFICATION_INVITE = 2;  // no extra word; its flag: an invite waits; its version counts invites

// The queues of the first notification's word.
inline constexpr uint32_t QUEUE_FRIEND_REQUESTS = 0x01;
inline constexpr uint32_t QUEUE_FRIEND_CHANGES = 0x02;
inline constexpr uint32_t QUEUE_FRIENDS_PRESENCE = 0x04;
inline constexpr uint32_t QUEUE_INVITES = 0x08;
inline constexpr uint32_t QUEUE_INVITE_ANSWERS = 0x10;

// One user's notifications as the console stores them.
class NotificationSet {
public:
    // Keeps notification when it fits the store (its index, its extra words and one more are below 16), its version is
    // not 0 and is larger than the version of the word now stored at its index. True when it was kept.
    bool Take(const gateway::Notification &notification);

    // The stored notification of this index and number of extra words. False when nothing is stored at the index, or
    // what is stored there is of another index or size.
    [[nodiscard]] bool Get(uint8_t index, uint8_t wordCount, gateway::Notification *notification) const;

    // The queues that hold items for the user.
    [[nodiscard]] uint32_t GetQueueFlags() const;

    // True while an invite to a session waits for the user.
    [[nodiscard]] bool HasInvite() const;

    // The invite counter, and true once for each time it has grown.
    [[nodiscard]] uint32_t GetInviteCount() const;
    [[nodiscard]] bool TakeNewInvite();

private:
    std::array<uint32_t, NOTIFICATION_STORE_WORDS> words{};
    uint32_t seenInviteCount = 0;
};

// --- The client

enum class Result : uint8_t {
    IDLE,                 // not started, or stopped
    RUNNING,              // the alive request is under way
    ALIVE,                // the service knows the users: GetUser has each one's result and lists
    NOT_SIGNED_IN,        // the sign-in is not established
    NO_USERS,             // the sign-in has no user that is not a guest: nothing to tell the service
    SERVICE_UNAVAILABLE,  // the sign-in was not granted the presence service behind its gateway
    REQUEST_FAILED,       // the request got no reply, or the service's delay between requests forbade it: GetCallResult
    SERVICE_FAILED,       // the service answered with a failure, for the request or for one user: GetCode has it
    REPLY_REFUSED,        // the reply is malformed
    TICKETS_REFUSED,      // the service refuses the sign-in's tickets: the next sign-in fetches new ones
};

[[nodiscard]] const char *DescribeResult(Result result);

// What the service said about one port's user.
struct UserPresence {
    uint64_t userId = 0;         // 0: no user that the service was told about
    bool answered = false;       // the reply had a record for the user
    uint32_t code = 0;           // CODE_USER_HAS_MESSAGE or CODE_USER_REQUIRES_MANAGEMENT when the service said so, else 0
    bool hasMessages = false;    // the service has messages for the user to fetch
    uint32_t friendsVersion = 0;
    uint32_t muteVersion = 0;
    uint16_t friendCount = 0;
    uint16_t mutedUserCount = 0;
};

class Presence final : public logon::PacketHandler, public logon::PulseSource {
public:
    // All three outlive the Presence, which makes itself the transport's handler of the gateway's messages and the
    // sign-in's pulse source.
    Presence(logon::Logon *logon, services::ServiceTransport *transport, logon::Environment *environment);
    ~Presence() override;

    // The versions of the friends list and the mute list the console holds for a port's user, when it kept them from
    // an earlier sign-in: the service then sends only a list that has changed. Before Start. The lists themselves
    // are not held here: one the reply leaves out reads as empty.
    void SetListVersions(size_t port, uint32_t friendsVersion, uint32_t muteVersion);

    // The same with the lists (online/presence/list_cache.h): one the reply leaves out, because its version is
    // current, is then the one given here. Before every Start, for every port: what a port holds otherwise is what
    // the sign-in before left there, whoever its user was.
    void SetCachedLists(size_t port, uint32_t friendsVersion, std::span<const Friend> cachedFriends, uint32_t muteVersion,
                        std::span<const uint64_t> cachedMutedUsers);

    // Sends the alive request for the sign-in's users. RUNNING, or why it cannot start.
    [[nodiscard]] Result Start(Milliseconds now);

    // One step. Once a frame, after the transport's and the sign-in's Update. Returns GetResult. A request that
    // failed has ended the sign-in (logon::Logon::EndForPresence) with the request's code.
    Result Update(Milliseconds now);

    // Ends the client's part: a request under way is cancelled and the sign-in's pulses carry no state any more. The
    // service learns that the users are gone when the sign-in ends.
    void Stop();

    [[nodiscard]] Result GetResult() const;

    // The code the service's own client library gives for the alive request: not a failure once ALIVE.
    [[nodiscard]] uint32_t GetCode() const;

    // True while the request is held by a reply that names a success code other than the plain one: the service's own
    // client then waits without end. Here the request stays RUNNING until the sign-in's 90 seconds are over and then
    // fails with the code of that limit, which ends the sign-in.
    [[nodiscard]] bool IsHeld() const;

    // How the request itself ended, and the request with its connection and reply, for a log.
    [[nodiscard]] services::CallResult GetCallResult() const;
    [[nodiscard]] const services::Call &GetCall() const;

    // The session and key the console has in this sign-in: random, made when the sign-in is first used here, and named
    // in every alive record.
    [[nodiscard]] const SessionId &GetConsoleSessionId();
    [[nodiscard]] const SessionKey &GetConsoleSessionKey();

    // After the request: what the service said about the user of a controller port, and the user's lists. A list the
    // reply left out, because the console's version is current, is the one SetCachedLists gave, and empty without
    // one. After a request that failed, the users whose records came before the fault have theirs.
    [[nodiscard]] const UserPresence &GetUser(size_t port) const;
    [[nodiscard]] std::span<const Friend> GetFriends(size_t port) const;
    [[nodiscard]] std::span<const uint64_t> GetMutedUsers(size_t port) const;

    // Sets what other users see of a port's user: the flags (STATE_...), the session the user is in (zero for none)
    // and up to 32 bytes of the title's own data. Nothing is published for a user before the first call. What differs
    // from the state before travels in every pulse of the sign-in from the next on, and at once when the JOINABLE flag
    // or the session changes, until the gateway confirms it. False without an established sign-in, for an empty port, a
    // guest, or too much title data.
    [[nodiscard]] bool SetUserState(size_t port, uint32_t flags, const SessionId &sessionId, std::span<const std::byte> titleData);

    // The session a port's user was last said to be in; zero for none.
    [[nodiscard]] const SessionId &GetUserSession(size_t port) const;

    // The number of the next message to the service, which every message of a sign-in takes in turn.
    [[nodiscard]] uint32_t TakeRequestNumber();

    // True while a port's state waits for the gateway's confirmation.
    [[nodiscard]] bool IsStatePending(size_t port) const;

    // The sequence number of the protected packet that carried the latest pulse with state, which a pulse reply
    // confirms by naming it or a higher one; 0 when no such pulse is out or the state changed since.
    [[nodiscard]] uint32_t GetStateSequenceNumber() const;

    // What the gateway's pulse replies said about a port's user.
    [[nodiscard]] NotificationSet &GetNotifications(size_t port);

    // The gateway's pulse replies that were read, and those dropped for a length no reply has.
    [[nodiscard]] uint32_t GetPulseReplyCount() const;
    [[nodiscard]] uint32_t GetMalformedPulseReplyCount() const;

    void HandlePacket(const gateway::OpenedPacket &packet) override;
    [[nodiscard]] bool HasPendingPulse() override;
    [[nodiscard]] gateway::Result BuildPulse(uint32_t sequenceNumber, std::span<std::byte> output, size_t *size) override;

private:
    // A port's user as the pulses carry it.
    struct UserState {
        uint32_t flags = 0;
        SessionId sessionId{};
        std::array<std::byte, gateway::MAXIMUM_TITLE_DATA_BYTES> titleData{};
        uint8_t titleDataBytes = 0;
        uint8_t changes = 0;  // PRESENCE_CHANGE_ bits the gateway has not confirmed
    };

    void FollowSignIn();
    [[nodiscard]] bool IsReportedUser(size_t port) const;
    [[nodiscard]] uint32_t CountGuests(size_t port) const;
    void SendRequest(Milliseconds now);
    void TakeReply();
    void Fail(Result reason, uint32_t failureCode);
    void HandlePulseReply(const gateway::ControlMessage &message, uint32_t sequenceNumber);

    logon::Logon *logon;
    services::ServiceTransport *transport;
    logon::Environment *environment;
    Result result = Result::IDLE;
    uint32_t code = 0;

    // The sign-in this client has followed: its secure address, the number of the next message and the console's
    // session.
    gateway::SecurityIndex signInAddress{};
    uint32_t nextRequestNumber = 1;
    SessionId consoleSessionId{};
    SessionKey consoleSessionKey{};

    // The alive request: its messages, what each asked, and the reply.
    services::Call call;
    services::Throttle throttle;
    std::array<AliveRequestRecord, logon::PORT_COUNT> requests{};
    std::array<uint8_t, logon::PORT_COUNT> requestPorts{};
    size_t requestCount = 0;
    size_t requestSize = 0;
    bool isCallStarted = false;
    Milliseconds startAt{0};  // when the request may go out
    bool isHeld = false;      // a reply came that the request never ends for
    std::array<std::byte, MAXIMUM_ALIVE_REQUEST_BYTES> requestBytes{};
    std::array<std::byte, GetAliveReplyBytes(logon::PORT_COUNT)> replyBytes{};

    // What the service said.
    std::array<UserPresence, logon::PORT_COUNT> users{};
    std::array<std::array<Friend, MAXIMUM_FRIENDS>, logon::PORT_COUNT> friends{};
    std::array<std::array<uint64_t, MAXIMUM_MUTED_USERS>, logon::PORT_COUNT> mutedUsers{};

    // The pulses.
    std::array<UserState, logon::PORT_COUNT> states{};
    std::array<NotificationSet, logon::PORT_COUNT> notifications{};
    uint32_t stateSequenceNumber = 0;           // of the packet that carried the latest pulse with state, until confirmed
    uint32_t unacknowledgedSequenceNumber = 0;  // of the gateway's last pulse reply with content, until a pulse names it
    uint32_t pulseReplyCount = 0;
    uint32_t malformedPulseReplyCount = 0;
};

}  // namespace xodk::online::presence
