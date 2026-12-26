// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// One signed-in user's friends list kept current, on the presence service's client (online/presence/presence.h).
// The list starts as the alive reply gave it. From then on the gateway's notifications say which of the service's
// queues hold items for the user (friend requests and other changes of the list, friends' presence, invites to
// sessions and their answers); while a queue holds items the client fetches them, one request at a time, and applies
// each to the list. The user's own changes (a friend request, its answer, a removal, a mute, an invite) are messages
// to the service whose replies carry only success or failure: what the service made of one comes back through the
// queues.
//
// The messages are pure functions over byte spans; Friends drives them over a sign-in without waiting or allocating:
// the title steps it once a frame. The lists are kept on the hard disk by the Friends' owner
// (online/presence/list_cache.h), which hands the presence client the stored ones before a sign-in and stores what
// GetAllFriends, GetListVersion, GetMutedUsers and GetMuteVersion give.
//
//     presence::Friends friends(&logon, &transport, &presence, port);
//     // once presence is ALIVE:
//     friends.Start();
//     // each frame, after presence.Update(now): friends.Update(now);
//     // friends.TakeChanged(): friends.GetFriends() has new content

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include "online/presence/presence.h"

namespace xodk::online::presence {

// --- Codes of the service's own client library

inline constexpr uint32_t CODE_INVALID_ARGUMENT = 0x80070057;      // a list change that cannot be made: its operation, user or gamertag
inline constexpr uint32_t CODE_LIST_FULL = 0x80152002;             // the user has 100 friends already
inline constexpr uint32_t CODE_FRIEND_PENDING = 0x80152004;        // an answer to a request the user sent
inline constexpr uint32_t CODE_USER_ALREADY_EXISTS = 0x80152007;   // a request to a user who is a friend
inline constexpr uint32_t CODE_USER_NOT_FOUND = 0x80152008;        // an answer for a user who is not in the list
inline constexpr uint32_t CODE_SELF = 0x8015200A;                  // the user as the target
inline constexpr uint32_t CODE_NO_TASK = 0x8015200C;               // the list is not being kept
inline constexpr uint32_t CODE_SERVER_ERROR = 0x8015000A;          // a request by gamertag whose reply's status is not 200
inline constexpr uint32_t CODE_TIMED_OUT = 0x800705B4;             // a request by gamertag whose outcome did not come in time
// What a list change's item names as the outcome of a request by gamertag that the service refused.
inline constexpr uint32_t CODE_ITEM_USER_EXISTS = 0x80070524;
inline constexpr uint32_t CODE_ITEM_NO_SUCH_USER = 0x80070525;

// --- Messages

inline constexpr std::string_view NOTIFICATION_PATH = "/xpnfront/xnotification.srf";

inline constexpr uint32_t MESSAGE_FRIEND_REQUEST = 0x3EC;
inline constexpr uint32_t MESSAGE_FRIEND_REMOVE = 0x3ED;
inline constexpr uint32_t MESSAGE_FRIEND_ACCEPT = 0x3EE;
inline constexpr uint32_t MESSAGE_FRIEND_DECLINE = 0x3EF;
inline constexpr uint32_t MESSAGE_MUTE_ADD = 0x3F0;
inline constexpr uint32_t MESSAGE_MUTE_REMOVE = 0x3F1;
inline constexpr uint32_t MESSAGE_INVITE = 0x3F2;
inline constexpr uint32_t MESSAGE_INVITE_REVOKE = 0x3F3;
inline constexpr uint32_t MESSAGE_INVITE_ANSWER = 0x3F4;
inline constexpr uint32_t MESSAGE_FRIEND_REQUEST_BY_NAME = 0x416;
inline constexpr uint32_t MESSAGE_DEQUEUE = 8;

// The longest message of a change: an invite to every friend.
inline constexpr size_t MAXIMUM_CHANGE_MESSAGE_BYTES = 0x36 + 8 * MAXIMUM_FRIENDS;
inline constexpr size_t DEQUEUE_MESSAGE_BYTES = 0x34;
// The reply buffers: a change's, and a dequeue's, which is also the most bytes a dequeue asks for.
inline constexpr size_t CHANGE_REPLY_BYTES = 256;
inline constexpr size_t DEQUEUE_REPLY_BYTES = 2048;
inline constexpr uint16_t DEQUEUE_MAXIMUM_ITEMS = 20;

// What every message of a user starts with: its number, the console's identification and the user.
struct MessageSender {
    uint32_t requestNumber = 0;
    std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> identification{};
    uint64_t userId = 0;
};

// A message that names one other user: a friend request, a removal, an acceptance, a mute or its end (0x30 bytes;
// the request has a zero word after the target, 0x32 bytes). *size is the message's length; output holds at least
// MAXIMUM_CHANGE_MESSAGE_BYTES.
void BuildUserMessage(uint32_t type, const MessageSender &sender, uint64_t targetId, std::span<std::byte> output, size_t *size);

// A friend request to a user named by gamertag (NAME_REQUEST_MESSAGE_BYTES): the sender, no target id, no message
// flags, no message block, and the gamertag in 16 bytes, filled with zeros. gamertag has at most
// MAXIMUM_NAMED_GAMERTAG_BYTES; output holds at least the message.
inline constexpr size_t MAXIMUM_NAMED_GAMERTAG_BYTES = 15;
inline constexpr size_t NAME_REQUEST_MESSAGE_BYTES = 0x46;
void BuildNameRequestMessage(const MessageSender &sender, std::string_view gamertag, std::span<std::byte> output, size_t *size);

// A decline of a friend request, or with block a decline for good (0x34 bytes).
void BuildDeclineMessage(const MessageSender &sender, uint64_t requesterId, bool block, std::span<std::byte> output, size_t *size);

// An invite of friends to a session of a title.
void BuildInviteMessage(const MessageSender &sender, uint32_t titleId, const SessionId &sessionId, std::span<const uint64_t> friendIds,
                        std::span<std::byte> output, size_t *size);

// The end of invites to a session: of the friends named, or of every invite of the user when none is named.
void BuildRevokeMessage(const MessageSender &sender, const SessionId &sessionId, std::span<const uint64_t> friendIds, std::span<std::byte> output,
                        size_t *size);

// The answer to a friend's invite.
void BuildInviteAnswerMessage(const MessageSender &sender, uint64_t inviterId, const SessionId &sessionId, bool accept, std::span<std::byte> output,
                              size_t *size);

// A request for the items of one of the user's queues; output holds at least DEQUEUE_MESSAGE_BYTES.
void BuildDequeueMessage(const MessageSender &sender, uint16_t queue, std::span<std::byte> output);

// The queues, by number.
inline constexpr uint16_t QUEUE_NUMBER_REQUESTS = 0;
inline constexpr uint16_t QUEUE_NUMBER_CHANGES = 1;
inline constexpr uint16_t QUEUE_NUMBER_PRESENCE = 2;
inline constexpr uint16_t QUEUE_NUMBER_INVITES = 3;
inline constexpr uint16_t QUEUE_NUMBER_INVITE_ANSWERS = 4;

// What a list change does.
enum class ListOperation : uint16_t {
    NONE = 0,
    ADD_REQUEST_SENT = 1,
    ADD_REQUEST_RECEIVED = 2,
    ADD_FRIEND = 3,  // or the confirmation of an entry that was a request
    REMOVE = 4,
    REMOVE_OTHER = 5,
};

// One item of a queue. Which fields count depends on the queue it came from.
struct QueueItem {
    uint64_t userId = 0;  // the other user

    // Queues 0 and 1: a change of the list.
    uint32_t listVersion = 0;
    uint16_t operation = 0;  // a ListOperation, or a value that is none
    uint32_t code = 0;       // the change's result; a failure changes nothing
    uint16_t gamertagBytes = 0;  // as the item says; a change with 0 or more than 16 cannot be made
    std::array<char, MAXIMUM_GAMERTAG_BYTES + 1> gamertag{};

    // Queue 2: a friend's presence. Queues 2 and 3: the title and the session.
    uint32_t titleId = 0;
    uint32_t stateFlags = 0;
    SessionId sessionId{};
    std::array<std::byte, gateway::MAXIMUM_TITLE_DATA_BYTES> stateData{};  // the second block, then the first
    uint8_t stateDataBytes = 0;
    bool stateDataTooLong = false;  // a block longer than it may be: the item is skipped

    // Queue 3: when the invite was sent, as a FILETIME. Queue 4: the answer.
    uint64_t inviteTime = 0;
    bool accepted = false;
};

enum class DequeueStep : uint8_t {
    ITEM,
    END,         // every item was read
    OVERFLOWED,  // the reply or an item is not as long as its format requires: CODE_OVERFLOW
    REFUSED,     // the reply names a failure as its result: CODE_INTERNAL_ERROR
};

// What a dequeue's reply says before its items.
struct DequeueHead {
    uint64_t userId = 0;  // whose list the items are for
    uint16_t queue = 0;   // which decides the items' layout
    uint16_t itemCount = 0;
    std::span<const std::byte> words;  // the notification words, inside the reply
};

// Walks a dequeue's reply: first the head with the notification words the reply carries, then the items in the
// layout of the queue the reply names.
class DequeueReplyReader {
public:
    explicit DequeueReplyReader(std::span<const std::byte> reply);

    [[nodiscard]] DequeueStep ReadHead(DequeueHead *head);

    // Then each item; after the last one the reply must have ended. An invite longer than an invite is comes out as
    // an item, read from its first bytes, and the step after it is OVERFLOWED.
    [[nodiscard]] DequeueStep ReadItem(QueueItem *item);

private:
    std::span<const std::byte> rest;
    uint16_t queue = 0;
    uint16_t itemsLeft = 0;
    bool refused = false;  // the item just read was longer than its kind is
};

// Hands a run of notification words to a user's store: a first word and its extra words, then the next first word,
// to the end of the run. A zero word is a notification like any other, which no store takes.
void TakeNotificationWords(std::span<const std::byte> words, NotificationSet *store);

// --- The list

// The state bits of a friend the service and the console set; the low bits are the friend's own STATE_ flags.
inline constexpr uint32_t FRIEND_SENT_INVITE = 0x04000000;
inline constexpr uint32_t FRIEND_RECEIVED_INVITE = 0x08000000;
inline constexpr uint32_t FRIEND_INVITE_ACCEPTED = 0x10000000;
inline constexpr uint32_t FRIEND_INVITE_REJECTED = 0x20000000;
inline constexpr uint32_t FRIEND_SENT_REQUEST = 0x40000000;
inline constexpr uint32_t FRIEND_RECEIVED_REQUEST = 0x80000000;
// The bits a presence item leaves as they are, the four of them that are about invites, and the three an ended invite
// of the user's own clears.
inline constexpr uint32_t FRIEND_KEPT_BITS = 0xFC000000;
inline constexpr uint32_t FRIEND_INVITE_BITS = 0x3C000000;
inline constexpr uint32_t FRIEND_OWN_INVITE_BITS = FRIEND_SENT_INVITE | FRIEND_INVITE_ACCEPTED | FRIEND_INVITE_REJECTED;

// The two values of an entry's version that are marks: a hidden entry (made from presence alone, or removed by the
// user), and a second mark that counts as no version either.
inline constexpr uint32_t VERSION_HIDDEN = 0xFFFFFFFF;
inline constexpr uint32_t VERSION_RESERVED = 0xFFFFFFFE;

struct FriendEntry {
    uint64_t userId = 0;
    std::array<char, MAXIMUM_GAMERTAG_BYTES + 1> gamertag{};  // NUL-terminated
    uint32_t state = 0;         // the friend's STATE_ flags and the FRIEND_ bits
    uint32_t titleId = 0;       // the title the friend runs; 0: unknown
    SessionId sessionId{};      // the friend's session, or the session of the friend's invite; zero: none
    std::array<std::byte, gateway::MAXIMUM_TITLE_DATA_BYTES> stateData{};
    uint8_t stateDataBytes = 0;
    uint64_t inviteTime = 0;    // when the friend invited the user, as a FILETIME
    SessionId inviteSession{};  // the session of that invite
    uint32_t version = 0;       // the list version of the change that made or last changed the entry, or a mark

    [[nodiscard]] bool operator==(const FriendEntry &other) const = default;
};

// An entry as a title reads it: a friend who appears offline (state bit 0x4) shows no state unless an invite between
// the two stands, and a friend who is not online shows no invite, title, session or state data.
[[nodiscard]] FriendEntry MakeFriendView(const FriendEntry &entry);

// A user's friends as the console keeps them: at most MAXIMUM_FRIENDS entries, the hidden ones last, and the list's
// version.
class FriendList {
public:
    // Starts the list from what an alive reply gave. ownTitleId is the running title's, which the order looks at.
    void Reset(std::span<const Friend> friends, uint32_t version, uint32_t ownTitleId);

    // Applies an item of a queue. ownSession is the session the user is in. The outcome of a change of the list: 0,
    // CODE_INVALID_ARGUMENT for a change that cannot be made, CODE_FAILED for an add to a full list; 0 for the items of
    // the other queues.
    [[nodiscard]] uint32_t Apply(uint16_t queue, const QueueItem &item, const SessionId &ownSession);

    // Hides the user's entry: what a removal, a decline and a block by the user do at once.
    void Hide(uint64_t userId);

    // Clears state bits of every entry, or of one user's.
    void ClearState(uint32_t bits);
    void ClearState(uint64_t userId, uint32_t bits);

    // Puts the entries in the order a title shows them, the hidden ones last: an invite received, an invite accepted,
    // an invite sent and not declined, a request received, a request sent, online, in the running title, then by
    // gamertag without regard to case.
    void Sort();

    // The entry of a user, hidden or not; null for none.
    [[nodiscard]] FriendEntry *Find(uint64_t userId);

    // The entries a title sees: all but the hidden ones.
    [[nodiscard]] std::span<const FriendEntry> GetEntries() const;

    // Every entry, the hidden ones included.
    [[nodiscard]] std::span<const FriendEntry> GetAllEntries() const;
    [[nodiscard]] uint32_t GetVersion() const;

private:
    [[nodiscard]] FriendEntry *Add(uint64_t userId);
    [[nodiscard]] uint32_t ApplyChange(const QueueItem &item);
    void ApplyPresence(const QueueItem &item, const SessionId &ownSession);

    std::array<FriendEntry, MAXIMUM_FRIENDS> entries{};
    size_t count = 0;
    uint32_t version = 0;
    uint32_t titleId = 0;
};

// --- The client

enum class ChangeResult : uint8_t {
    IDLE,            // no change was started
    RUNNING,
    DONE,            // the service took the message; what it made of it comes through the queues
    NOT_KEPT,        // the list is not being kept (Start): CODE_NO_TASK
    BUSY,            // a change is under way
    REFUSED,         // the change cannot be asked for: GetChangeCode says why
    THROTTLED,       // the service forbids a message so soon after the one before
    REQUEST_FAILED,  // the message got no reply
    SERVICE_FAILED,  // the service answered with a failure: GetChangeCode has it
};

[[nodiscard]] const char *DescribeChangeResult(ChangeResult result);

// After a dequeue failed, the next one waits this long.
inline constexpr Milliseconds DEQUEUE_RETRY_DELAY{30000};
// How long a request by gamertag waits for its outcome, from the call on.
inline constexpr Milliseconds NAME_REQUEST_LIMIT{60001};

class Friends {
public:
    // All outlive the Friends. port is the controller port of the user whose list this is.
    Friends(logon::Logon *logon, services::ServiceTransport *transport, Presence *presence, size_t port);
    ~Friends();

    // Starts keeping the list, from the friends and the muted users the alive reply gave for the port. False when the
    // presence client is not ALIVE or the port has no user it told the service about.
    [[nodiscard]] bool Start();

    // Stops keeping the list: requests under way are cancelled.
    void Stop();

    // Whether the queues' items are fetched: set by Start. With it clear the list stays as it is, and the user's own
    // changes are still taken and sent.
    void SetFetching(bool fetch);
    [[nodiscard]] bool IsFetching() const;
    [[nodiscard]] bool IsKept() const;

    // One step: fetches the items of a queue that holds some and applies them. Once a frame, after the presence
    // client's Update.
    void Update(Milliseconds now);

    // True once after the list has changed: an item that leaves its user's entry as it was (a service may send one
    // again) is no change.
    [[nodiscard]] bool TakeChanged();

    [[nodiscard]] std::span<const FriendEntry> GetFriends() const;
    [[nodiscard]] std::span<const uint64_t> GetMutedUsers() const;
    [[nodiscard]] uint32_t GetListVersion() const;

    // Every entry, the hidden ones included, and the entry of one user (null for none): what the list's record on the
    // hard disk and the record of an accepted invite are written from.
    [[nodiscard]] std::span<const FriendEntry> GetAllFriends() const;
    [[nodiscard]] const FriendEntry *FindFriend(uint64_t userId) const;

    // The mute list's version: the service's at the sign-in, one higher for each mute and each end of one the service
    // took since, and 0 (no version: the next sign-in fetches the list) once the end of a mute named a user who was
    // not muted.
    [[nodiscard]] uint32_t GetMuteVersion() const;

    // True once after the muted users have changed.
    [[nodiscard]] bool TakeMuteChanged();

    // True when accepting inviterId's invite needs the record of an accepted invite on the hard disk first: an invite
    // that stands, to a session, from a friend who runs another title. The caller writes the record, then answers.
    [[nodiscard]] bool NeedsAcceptRecord(uint64_t inviterId) const;

    // The user's own changes, one at a time. RUNNING, or why the change does not start; DONE at once for a change that
    // has nothing to send. A request to a user by id; the removal of a friend or of a request the user sent, and the
    // decline of a request (for good with block), each of which hides the entry at once; the acceptance of a request,
    // which shows when the service confirms it; a mute and its end; an invite of friends to a session (those that are
    // no confirmed friends are left out); its end, for the session the user is in (for nobody named: every invite of
    // the user); and the answer to a friend's invite. Before the acceptance of an invite to another title the caller
    // writes the record that title reads from the hard disk (NeedsAcceptRecord).
    [[nodiscard]] ChangeResult RequestFriend(uint64_t userId, Milliseconds now);

    // A request to a user named by gamertag, which runs beside the changes above with a result of its own
    // (GetNameRequestResult): only a second request by gamertag is BUSY while one runs. The service's reply to the
    // message says nothing: the request stays RUNNING until the next list change of the kind "request sent" is
    // fetched for the user, whichever friend it names, and ends with that item's outcome (DONE; SERVICE_FAILED with
    // CODE_USER_ALREADY_EXISTS, CODE_USER_NOT_FOUND or the item's own code), or after NAME_REQUEST_LIMIT without
    // one (REQUEST_FAILED, CODE_TIMED_OUT). The checks before anything is sent, in this order: a name that is empty or longer than
    // MAXIMUM_NAMED_GAMERTAG_BYTES (REFUSED, CODE_INVALID_ARGUMENT), a list that is not kept or not fetched
    // (NOT_KEPT), the user's own gamertag (CODE_SELF), a list of MAXIMUM_FRIENDS entries with the hidden ones
    // (CODE_LIST_FULL), an entry of that gamertag that is not hidden, a request of either direction included
    // (CODE_USER_ALREADY_EXISTS). Gamertags are compared without regard to case.
    [[nodiscard]] ChangeResult RequestFriendByGamertag(std::string_view gamertag, Milliseconds now);
    [[nodiscard]] ChangeResult GetNameRequestResult() const;
    [[nodiscard]] uint32_t GetNameRequestCode() const;
    [[nodiscard]] const services::Call &GetNameRequestCall() const;
    [[nodiscard]] ChangeResult RemoveFriend(uint64_t userId, Milliseconds now);
    [[nodiscard]] ChangeResult AcceptRequest(uint64_t userId, Milliseconds now);
    [[nodiscard]] ChangeResult DeclineRequest(uint64_t userId, bool block, Milliseconds now);
    [[nodiscard]] ChangeResult MuteUser(uint64_t userId, Milliseconds now);
    [[nodiscard]] ChangeResult UnmuteUser(uint64_t userId, Milliseconds now);
    [[nodiscard]] ChangeResult InviteFriends(const SessionId &sessionId, std::span<const uint64_t> friendIds, Milliseconds now);
    [[nodiscard]] ChangeResult RevokeInvites(const SessionId &sessionId, std::span<const uint64_t> friendIds, Milliseconds now);
    [[nodiscard]] ChangeResult AnswerInvite(uint64_t inviterId, bool accept, Milliseconds now);

    [[nodiscard]] ChangeResult GetChangeResult() const;
    [[nodiscard]] uint32_t GetChangeCode() const;

    // The dequeues sent, those that failed with the code of the last failure, and the items applied, for a log or a
    // test.
    [[nodiscard]] uint32_t GetDequeueCount() const;
    [[nodiscard]] uint32_t GetFailedDequeueCount() const;
    [[nodiscard]] uint32_t GetLastDequeueCode() const;
    [[nodiscard]] uint32_t GetAppliedItemCount() const;
    [[nodiscard]] const services::Call &GetDequeueCall() const;
    [[nodiscard]] const services::Call &GetChangeCall() const;

private:
    [[nodiscard]] MessageSender MakeSender();
    [[nodiscard]] ChangeResult RefuseChange(ChangeResult reason, uint32_t failureCode);
    [[nodiscard]] bool CanChange(uint64_t targetId);
    [[nodiscard]] ChangeResult FinishWithoutMessage();
    void FollowOwnSession();
    [[nodiscard]] ChangeResult SendChange(uint32_t type, uint64_t targetId, size_t messageBytes, Milliseconds now);
    void FinishChange();
    [[nodiscard]] ChangeResult RefuseNameRequest(ChangeResult reason, uint32_t failureCode);
    void UpdateNameRequest(Milliseconds now);
    void FinishNameRequest(uint32_t itemCode);
    void StartDequeue(uint16_t queue, Milliseconds now);
    void TakeDequeueReply(Milliseconds now);
    void FailDequeue(uint32_t failureCode, Milliseconds now);

    logon::Logon *logon;
    services::ServiceTransport *transport;
    Presence *presence;
    size_t port;
    bool isKept = false;
    bool isFetching = false;
    bool hasChanged = false;
    bool hasMuteChanged = false;

    FriendList list;
    std::array<uint64_t, MAXIMUM_MUTED_USERS> mutedUsers{};
    size_t mutedUserCount = 0;
    uint32_t muteVersion = 0;

    // The fetching of queued items.
    services::Call dequeueCall;
    services::Throttle dequeueThrottle;
    bool isDequeueRunning = false;
    uint16_t dequeueQueue = 0;
    Milliseconds dequeueAllowedAt{0};
    uint32_t dequeueCount = 0;
    uint32_t failedDequeueCount = 0;
    uint32_t lastDequeueCode = 0;
    uint32_t appliedItemCount = 0;
    std::array<std::byte, DEQUEUE_MESSAGE_BYTES> dequeueMessage{};
    std::array<std::byte, DEQUEUE_REPLY_BYTES> dequeueReply{};

    // The user's own change under way.
    services::Call changeCall;
    services::Throttle changeThrottle;
    ChangeResult changeResult = ChangeResult::IDLE;
    uint32_t changeCode = 0;
    uint32_t changeType = 0;
    uint64_t changeTarget = 0;
    size_t changeBytes = 0;
    bool isChangeStarted = false;
    Milliseconds changeStartAt{0};
    std::array<uint64_t, MAXIMUM_FRIENDS> invitedFriends{};
    SessionId inviteSession{};  // the session of the user's last invite, which ends when the user's own session moves on
    std::array<std::byte, MAXIMUM_CHANGE_MESSAGE_BYTES> changeMessage{};
    std::array<std::byte, CHANGE_REPLY_BYTES> changeReply{};

    // The user's request by gamertag under way.
    services::Call nameCall;
    ChangeResult nameResult = ChangeResult::IDLE;
    uint32_t nameCode = 0;
    size_t nameBytes = 0;
    bool isNameStarted = false;      // its message has gone out
    bool isNameAnswered = false;     // the service has answered the message: the verdict is waited for
    Milliseconds nameStartAt{0};
    Milliseconds nameDeadline{0};
    std::array<std::byte, NAME_REQUEST_MESSAGE_BYTES> nameMessage{};
    std::array<std::byte, CHANGE_REPLY_BYTES> nameReply{};
};

}  // namespace xodk::online::presence
