// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/live/friends.hpp>: a signed-in user's friends, the requests between users, invitations to a
// session and the users whose voice a user has muted. Each function calls its C++ twin and names the controller port
// of the user it is for; every one is called from the thread that calls xodk_live_update.
//
//     xodk_live_result watching = xodk_live_watch_friends(0);
//     ...on XODK_LIVE_EVENT_FRIENDS_CHANGED:
//     xodk_live_friend friends[XODK_LIVE_MAX_FRIENDS];
//     size_t count = xodk_live_get_friends(0, friends, XODK_LIVE_MAX_FRIENDS);
//
// A user's own changes run one at a time for each user: a call that answers XODK_LIVE_SUCCESS has started one, and
// XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE and xodk_live_get_friends_request_result say how it ended.

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif
#include <xodk/live/live.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- The friends list

#define XODK_LIVE_MAX_FRIENDS 100
#define XODK_LIVE_MAX_MUTED_USERS 250
#define XODK_LIVE_MAX_FRIEND_STATE_DATA_BYTES 32

// A friend, or a user a request stands with. A friend who is not online has no title, session or state data.
typedef struct xodk_live_friend {
    uint64_t id;
    char gamertag[XODK_LIVE_GAMERTAG_BYTES];
    bool online;
    bool playing;           // in play, not in the title's menus
    bool joinable;          // the friend's session takes friends
    bool voice;             // the friend has a voice headset
    bool request_sent;      // this user asked to be friends; the other has not answered
    bool request_received;  // the other asked: xodk_live_answer_friend_request
    bool invite_sent;       // this user invited the friend to its session
    bool invite_received;   // the friend invited this user: session and invite_time say where and when
    bool invite_accepted;   // the friend accepted this user's invitation
    bool invite_rejected;
    uint32_t title_id;      // the title the friend runs, or the title of the friend's invitation; 0: unknown or offline
    xodk_live_session_id session;  // the friend's session, or the session of the friend's invitation; zeros: none
    uint64_t invite_time;   // when the friend's invitation was sent: 100 ns since 1601, UTC
    uint8_t state_data_bytes;
    // The friend's title data as far as the service passes it on, then what the service adds about the friend.
    uint8_t state_data[XODK_LIVE_MAX_FRIEND_STATE_DATA_BYTES];
} xodk_live_friend;

// Starts keeping the list of the user on a port current; XODK_LIVE_EVENT_FRIENDS_CHANGED says when to read it again.
xodk_live_result xodk_live_watch_friends(int port);
// Stops fetching. The list stays as it is and is written to the hard disk by the next xodk_live_update.
void xodk_live_stop_watching_friends(int port);
// The list in the order a title shows it; returns how many were written.
size_t xodk_live_get_friends(int port, xodk_live_friend *friends, size_t capacity);

// Asks a user to be a friend.
xodk_live_result xodk_live_request_friend(int port, uint64_t user);
// Asks the user with a gamertag (1 to 15 characters, with its terminating zero) to be a friend. The list must be
// watched: the service's verdict comes through it and ends the request, within 60 seconds, with
// XODK_LIVE_EVENT_GAMERTAG_REQUEST_DONE. It runs beside the user's other changes; a second one meanwhile is busy.
xodk_live_result xodk_live_request_friend_by_gamertag(int port, const char *gamertag);
// XODK_LIVE_RUNNING, XODK_LIVE_SUCCESS, or why the user's last request by gamertag failed.
xodk_live_result xodk_live_get_gamertag_request_result(int port);

typedef enum xodk_live_request_answer {
    XODK_LIVE_REQUEST_ACCEPT,
    XODK_LIVE_REQUEST_DECLINE,
    XODK_LIVE_REQUEST_BLOCK,  // decline, and take no more requests from this user
} xodk_live_request_answer;

// Answers a request the list shows as received.
xodk_live_result xodk_live_answer_friend_request(int port, uint64_t user, xodk_live_request_answer answer);
// Removes a friend, or takes back a request this user sent.
xodk_live_result xodk_live_remove_friend(int port, uint64_t user);
// XODK_LIVE_RUNNING, XODK_LIVE_SUCCESS, or why the user's last change failed.
xodk_live_result xodk_live_get_friends_request_result(int port);

// --- Invitations

// Invites friends to the session the user's state names.
xodk_live_result xodk_live_invite_friends(int port, const xodk_live_session_id *session, const uint64_t *friends, size_t friend_count);
// Takes back the invitations of these friends; with friend_count 0, every invitation of the user.
xodk_live_result xodk_live_revoke_invites(int port, const xodk_live_session_id *session, const uint64_t *friends, size_t friend_count);

typedef enum xodk_live_invite_answer {
    XODK_LIVE_INVITE_ACCEPT,
    XODK_LIVE_INVITE_DECLINE,
} xodk_live_invite_answer;

// Answers the invitation the list shows as received from a friend. Accepting one to another title first writes a
// record of it to the hard disk, which that title reads with xodk_live_take_accepted_invite.
xodk_live_result xodk_live_answer_invite(int port, uint64_t inviter, xodk_live_invite_answer answer);

// An invitation to this title that a user accepted in another title or in the dashboard.
typedef struct xodk_live_accepted_invite {
    uint64_t accepted_by;
    xodk_live_friend inviter;  // as the list held the friend when the invitation was accepted: its session is the one to join
    uint64_t accept_time;      // 100 ns since 1601, UTC
    uint64_t users[XODK_LIVE_PORT_COUNT];         // who was signed in on each controller port then; 0: nobody
    uint8_t guest_numbers[XODK_LIVE_PORT_COUNT];  // 0: the user itself; 1 to 3: a guest of that user
} xodk_live_accepted_invite;

// The invitation to this title that was accepted within the last 15 minutes: read once at start-up. False for none.
// The record is removed by the call. Reads and writes the disk and needs neither the network nor a sign-in.
bool xodk_live_take_accepted_invite(xodk_live_accepted_invite *invite);

// --- Notifications

// What waits for a user, for an icon: bits of these.
#define XODK_LIVE_NOTIFICATION_FRIEND_REQUEST 0x01u  // a request to be friends waits for an answer
#define XODK_LIVE_NOTIFICATION_INVITE 0x02u          // an invitation to a session waits for an answer
#define XODK_LIVE_NOTIFICATION_NEW_INVITE 0x04u      // an invitation arrived since the title last acknowledged one

uint32_t xodk_live_get_notifications(int port);
// Clears XODK_LIVE_NOTIFICATION_NEW_INVITE for the user on a port.
void xodk_live_acknowledge_new_invite(int port);

// --- Muted users

// The users whose voice the user on a port has muted; returns how many were written.
size_t xodk_live_get_muted_users(int port, uint64_t *users, size_t capacity);
// Mutes a user, and ends the mute: changes like a request.
xodk_live_result xodk_live_mute_user(int port, uint64_t user);
xodk_live_result xodk_live_unmute_user(int port, uint64_t user);

#ifdef __cplusplus
}
#endif
