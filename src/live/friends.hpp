// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A signed-in user's friends: who they are, what each is doing, requests between users, invitations to a session and
// the users whose voice a user has muted. The list is kept current while a title watches it. Every call names the
// controller port of the user it is for, is made from the thread that calls live::Update while signed in, and none
// waits for the service. The C API is <xodk/live/friends.h>.
//
//     live::Result watching = live::WatchFriends(0);
//     ...on FRIENDS_CHANGED:
//     std::array<live::Friend, live::MAX_FRIENDS> friends;
//     size_t count = live::GetFriends(0, friends);
//
// A user's own changes (a request, an answer, a removal, an invitation, a mute) run one at a time for each user: a
// call that answers SUCCESS has started one, and FRIENDS_REQUEST_DONE and GetFriendsRequestResult say how it ended. A
// second one meanwhile answers BUSY. A request by gamertag runs beside them, with an event and a result of its own.
// The service answers a change with success or failure alone; what it made of one (a request the other user accepted,
// a friend who is gone) reaches the list through FRIENDS_CHANGED.
//
// The lists are kept on the hard disk between runs, in the files every title on the console shares, so that a sign-in
// fetches a list only when it has changed: a user's friends list is written when the title stops watching it and when
// the sign-in ends, the mute list after each change, each by the live::Update or live::SignOut that follows.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <xodk/live/live.hpp>

namespace xodk::live {

// --- The friends list

inline constexpr size_t MAX_FRIENDS = 100;
inline constexpr size_t MAX_MUTED_USERS = 250;
inline constexpr size_t MAX_FRIEND_STATE_DATA_BYTES = 32;

// A friend, or a user a request stands with. What a friend is doing is known while the list is watched; a friend who
// is not online has no title, session or state data.
struct Friend {
    UserId id;
    std::array<char, GAMERTAG_BYTES> gamertag;
    bool online;
    bool playing;           // in play, not in the title's menus
    bool joinable;          // the friend's session takes friends: StartFindSession(session) finds it
    bool voice;             // the friend has a voice headset
    bool requestSent;       // this user asked to be friends; the other has not answered
    bool requestReceived;   // the other asked: AnswerFriendRequest
    bool inviteSent;        // this user invited the friend to its session
    bool inviteReceived;    // the friend invited this user: session and inviteTime say where and when
    bool inviteAccepted;    // the friend accepted this user's invitation
    bool inviteRejected;
    uint32_t titleId;       // the title the friend runs, or the title of the friend's invitation; 0: unknown or offline
    SessionId session;      // the friend's session, or the session of the friend's invitation; zeros: none
    uint64_t inviteTime;    // when the friend's invitation was sent: 100 ns since 1601, UTC
    uint8_t stateDataBytes;
    std::array<uint8_t, MAX_FRIEND_STATE_DATA_BYTES> stateData;  // the friend's title data as far as the service passes
                                                                 // it on, then what the service adds about the friend
};

// Starts keeping the list of the user on a port current: what the service holds for the user (requests, changes of
// the list, friends' states, invitations and their answers) is fetched as it comes, and FRIENDS_CHANGED says when to
// read the list again. NOT_SIGNED_IN, GUEST_NOT_ALLOWED, INVALID_ARGUMENT for a port that does not exist,
// OUT_OF_MEMORY: a user's list takes 22 KB at the user's first call of this header, kept until live::Shutdown.
[[nodiscard]] Result WatchFriends(int port);

// Stops fetching. The list stays as it is and is written to the hard disk by the next live::Update.
void StopWatchingFriends(int port);

// The list in the order a title shows it: an invitation received first, then invitations accepted, invitations
// sent, requests received, requests sent, friends online, friends in this title, the rest by gamertag. Returns how
// many were written; 0 while not signed in. Without WatchFriends the list is the one the sign-in found, with nobody's
// state.
[[nodiscard]] size_t GetFriends(int port, std::span<Friend> friends);

// Asks a user to be a friend. INVALID_ARGUMENT for the user's own id, ALREADY_IN_LIST for a friend, TABLE_FULL with
// MAX_FRIENDS entries in the list.
[[nodiscard]] Result RequestFriend(int port, UserId user);

// Asks the user with a gamertag (1 to 15 characters, compared without regard to case) to be a friend. The list must
// be watched: the service's verdict comes through it, as the request showing in the list, and ends the request:
// SUCCESS, NOT_IN_LIST when the service knows no such user, ALREADY_IN_LIST, SERVICE_FAILED with the service's code,
// or TIMED_OUT when no verdict came within 60 seconds. GAMERTAG_REQUEST_DONE and GetGamertagRequestResult say how
// it ended. The request is apart from the user's other changes, which go on beside it: only a second request by
// gamertag answers BUSY while one waits for its verdict. At once: INVALID_ARGUMENT for a name that is empty, too
// long or the user's own, FAILED for a list that is not watched, TABLE_FULL, ALREADY_IN_LIST for a gamertag the
// list shows, a request of either direction included.
[[nodiscard]] Result RequestFriendByGamertag(int port, std::string_view gamertag);

// RUNNING, SUCCESS, or why the user's last request by gamertag failed. SUCCESS before the first one.
[[nodiscard]] Result GetGamertagRequestResult(int port);

enum class RequestAnswer : uint8_t {
    ACCEPT,
    DECLINE,
    BLOCK,  // decline, and take no more requests from this user
};

// Answers a request the list shows as received. NOT_IN_LIST for a user who is not in the list, INVALID_ARGUMENT for
// a request this user sent. A declined request leaves the list at once; an accepted one becomes a friend when the
// service confirms it.
[[nodiscard]] Result AnswerFriendRequest(int port, UserId user, RequestAnswer answer);

// Removes a friend, or takes back a request this user sent. The entry leaves the list at once.
[[nodiscard]] Result RemoveFriend(int port, UserId user);

// RUNNING, SUCCESS, or why the user's last change failed. SUCCESS before the first one.
[[nodiscard]] Result GetFriendsRequestResult(int port);

// --- Invitations

// Invites friends to a session, which is the one the user's state names (live::SetUserState): the invitations end by
// themselves when the user's state names another session or none. Entries that are no confirmed friends are left
// out; with none left the call succeeds and nothing is sent. Each friend shows inviteSent at once, and
// inviteAccepted or inviteRejected once the friend has answered. A friend who is seen in the user's own session
// (the friend's state names it) has none of the three marks any more: a friend who accepts and joins at once may
// never show inviteAccepted, so a title takes the friend's session, not the mark, as the sign that the friend came.
[[nodiscard]] Result InviteFriends(int port, const SessionId &session, std::span<const UserId> friends);

// Takes back the invitations of these friends to the session the user is in; with no friend named, every
// invitation of the user.
[[nodiscard]] Result RevokeInvites(int port, const SessionId &session, std::span<const UserId> friends);

enum class InviteAnswer : uint8_t {
    ACCEPT,
    DECLINE,
};

// Answers the invitation the list shows as received from a friend. Accepting one to the running title leaves the
// session to join in the list's entry until the call: read it first, then StartFindSession. Accepting one to another
// title first writes a record of it to the hard disk, in the call (FAILED when the disk refuses, and nothing is
// sent): that title reads it with TakeAcceptedInvite when the player starts it. An accepted invitation also ends
// the user's own invitations. NOT_IN_LIST for a user who is not in the list; SUCCESS without a message when no
// invitation stands.
[[nodiscard]] Result AnswerInvite(int port, UserId inviter, InviteAnswer answer);

// An invitation to this title that a user accepted in another title or in the dashboard.
struct AcceptedInvite {
    UserId acceptedBy;
    Friend inviter;       // as the list held the friend when the invitation was accepted: its session is the one to join
    uint64_t acceptTime;  // 100 ns since 1601, UTC
    std::array<UserId, PORT_COUNT> users;        // who was signed in on each controller port then; 0: nobody
    std::array<uint8_t, PORT_COUNT> guestNumbers;  // 0: the user itself; 1 to 3: a guest of that user
};

// The invitation to this title that was accepted within the last 15 minutes: read once at start-up, before the
// title's own menus, to sign acceptedBy in and join inviter.session. False for none. The record is removed by the
// call, an older one included. Reads and writes the disk and needs neither the network nor a sign-in.
[[nodiscard]] bool TakeAcceptedInvite(AcceptedInvite *invite);

// --- Notifications

// What waits for a user, for an icon: bits of these.
inline constexpr uint32_t NOTIFICATION_FRIEND_REQUEST = 0x01;  // a request to be friends waits for an answer
inline constexpr uint32_t NOTIFICATION_INVITE = 0x02;          // an invitation to a session waits for an answer
inline constexpr uint32_t NOTIFICATION_NEW_INVITE = 0x04;      // an invitation arrived since the title last acknowledged one

// The notifications of the user on a port, whether the list is watched or not; 0 while not signed in.
[[nodiscard]] uint32_t GetNotifications(int port);

// Clears NOTIFICATION_NEW_INVITE for the user on a port: the title has shown the invitation.
void AcknowledgeNewInvite(int port);

// --- Muted users

// The users whose voice the user on a port has muted; returns how many were written.
[[nodiscard]] size_t GetMutedUsers(int port, std::span<UserId> users);

// Mutes a user, and ends the mute. Both are changes like a request: FRIENDS_REQUEST_DONE says how they ended, and
// the list of muted users changes when the service has taken them, which FRIENDS_CHANGED tells as well. A full list
// gives up its 25 oldest entries for a new one.
[[nodiscard]] Result MuteUser(int port, UserId user);
[[nodiscard]] Result UnmuteUser(int port, UserId user);

}  // namespace xodk::live
