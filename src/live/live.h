// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/live/live.hpp>: signing the console's stored users in to the online service the console is set
// up for, telling the service what each user is doing, and learning what happened since the last frame. Each function
// calls its C++ twin; every one is called from the thread that calls xodk_live_update. Sessions between consoles are in
// <xodk/live/sessions.h>.
//
//     xodk_live_stored_user stored[XODK_LIVE_MAX_STORED_USERS];
//     size_t count = xodk_live_get_stored_users(stored, XODK_LIVE_MAX_STORED_USERS);
//     xodk_live_sign_in_options options;
//     xodk_live_sign_in_options_default(&options);
//     options.players[0].user = stored[0].id;
//     xodk_live_result started = xodk_live_start_sign_in(&options);
//     ...each frame:
//     if (xodk_live_update() == XODK_LIVE_SIGNED_IN)
//         ...

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif
#include <xodk/network/network.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- Results

// Why a call or a request did not do what was asked. One set for the whole Live API.
typedef enum xodk_live_result {
    XODK_LIVE_SUCCESS,
    XODK_LIVE_RUNNING,              // a request's state while it is under way
    XODK_LIVE_BUSY,                 // a request of this kind runs already
    XODK_LIVE_INVALID_ARGUMENT,
    XODK_LIVE_NOT_SIGNED_IN,        // the call needs a sign-in, or this port has no signed-in user
    XODK_LIVE_GUEST_NOT_ALLOWED,    // the service does not take this from a guest
    XODK_LIVE_NO_NETWORK,           // no cable, or no address
    XODK_LIVE_NO_ACCOUNT,           // the user is not stored on this console
    XODK_LIVE_WRONG_PASSCODE,       // the user has a pass code, and the inputs given are not it
    XODK_LIVE_SERVICE_UNREACHABLE,  // the service's servers did not answer
    XODK_LIVE_SERVERS_BUSY,         // the service asks to try again later
    XODK_LIVE_UPDATE_REQUIRED,      // the service refuses this version of the title
    XODK_LIVE_USER_REFUSED,         // the service does not know a user, or refuses the account
    XODK_LIVE_CONNECTION_LOST,      // the service stopped answering, or dropped the console
    XODK_LIVE_SIGNED_IN_ELSEWHERE,  // the service dropped the console because a user signed in on another one
    XODK_LIVE_SERVICE_NOT_GRANTED,  // the sign-in did not ask for the service, or the users may not use it
    XODK_LIVE_SERVICE_FAILED,       // the service answered with a failure of its own: xodk_live_get_service_code has it
    XODK_LIVE_THROTTLED,            // the service asked for this kind of request to wait
    XODK_LIVE_TIMED_OUT,            // a request got no answer in 30 seconds
    XODK_LIVE_TOO_LARGE,            // the request does not fit one message, or a buffer is too small for its reply
    XODK_LIVE_NOT_REGISTERED,       // the session's key is not registered
    XODK_LIVE_ALREADY_REGISTERED,
    XODK_LIVE_TABLE_FULL,           // no room for another session key, console, lookup or friend
    XODK_LIVE_OUT_OF_MEMORY,
    XODK_LIVE_FAILED,               // anything else
    XODK_LIVE_NOT_IN_LIST,          // the user named is not in the friends list
    XODK_LIVE_ALREADY_IN_LIST,      // the user named is a friend already
} xodk_live_result;

const char *xodk_live_describe_result(xodk_live_result result);
// The service's own 32-bit code of the request that failed last with XODK_LIVE_SERVICE_FAILED.
uint32_t xodk_live_get_service_code(void);

// --- Users

#define XODK_LIVE_PORT_COUNT 4          // controller ports, and so signed-in users
#define XODK_LIVE_MAX_STORED_USERS 8    // accounts on the hard disk
#define XODK_LIVE_GAMERTAG_BYTES 16     // 15 characters and the terminating zero
#define XODK_LIVE_PASSCODE_INPUTS 4

// An account stored on the console.
typedef struct xodk_live_stored_user {
    uint64_t id;
    char gamertag[XODK_LIVE_GAMERTAG_BYTES];
    bool requires_passcode;  // the user set a pass code, which the title asks for and hands to xodk_live_start_sign_in
} xodk_live_stored_user;

// The accounts on the console's hard disk into users, which holds capacity of them; returns how many. Reads the disk.
size_t xodk_live_get_stored_users(xodk_live_stored_user *users, size_t capacity);

// The inputs of a pass code, as an account stores them: one in each byte of a pass code.
typedef enum xodk_live_passcode_input {
    XODK_LIVE_PASSCODE_DPAD_UP = 1,
    XODK_LIVE_PASSCODE_DPAD_DOWN,
    XODK_LIVE_PASSCODE_DPAD_LEFT,
    XODK_LIVE_PASSCODE_DPAD_RIGHT,
    XODK_LIVE_PASSCODE_X,
    XODK_LIVE_PASSCODE_Y,
    XODK_LIVE_PASSCODE_LEFT_TRIGGER = 9,
    XODK_LIVE_PASSCODE_RIGHT_TRIGGER,
} xodk_live_passcode_input;

// Whether the XODK_LIVE_PASSCODE_INPUTS inputs are the stored user's pass code. The check is local. True for a stored
// user without a pass code, false for a user that is not stored. Reads the disk.
bool xodk_live_check_passcode(uint64_t user, const uint8_t *inputs);

// --- Signing in

typedef enum xodk_live_service {
    XODK_LIVE_SERVICE_MATCHMAKING,
    XODK_LIVE_SERVICE_STATISTICS,
    XODK_LIVE_SERVICE_PRESENCE,
} xodk_live_service;

#define XODK_LIVE_NO_GUEST (-1)

// Who plays on a controller port.
typedef struct xodk_live_player {
    uint64_t user;      // a stored user's id; 0: nobody on this port, or a guest
    int guest_of_port;  // a guest of the user on that port (0 to 3), user staying 0; XODK_LIVE_NO_GUEST: the user itself
    uint8_t passcode[XODK_LIVE_PASSCODE_INPUTS];  // the user's pass code as the player entered it, the first input first
} xodk_live_player;

typedef struct xodk_live_sign_in_options {
    xodk_live_player players[XODK_LIVE_PORT_COUNT];  // by controller port, the first port first
    bool matchmaking;                                // ask for the matchmaking service
    bool statistics;                                 // ask for the statistics service
} xodk_live_sign_in_options;

// The C++ defaults: no player, matchmaking asked for, statistics not.
void xodk_live_sign_in_options_default(xodk_live_sign_in_options *options);

typedef enum xodk_live_sign_in_state {
    XODK_LIVE_SIGNED_OUT,
    XODK_LIVE_SIGNING_IN,
    XODK_LIVE_SIGNED_IN,
    XODK_LIVE_SIGN_IN_FAILED,  // xodk_live_get_sign_in_result says why
} xodk_live_sign_in_state;

// Starts signing the players in. XODK_LIVE_SUCCESS: under way, xodk_live_update says how it goes. The first call starts
// the network when it is not running, which waits up to 10 seconds for a DHCP address.
xodk_live_result xodk_live_start_sign_in(const xodk_live_sign_in_options *options);
// One step of everything Live does: once a frame, signed in or not. Returns the sign-in's state.
xodk_live_sign_in_state xodk_live_update(void);
xodk_live_sign_in_state xodk_live_get_sign_in_state(void);
xodk_live_result xodk_live_get_sign_in_result(void);
void xodk_live_sign_out(void);
// Signs out and frees the memory Live took.
void xodk_live_shutdown(void);

// A user of the sign-in.
typedef struct xodk_live_signed_in_user {
    uint64_t id;                     // 0: nobody is signed in on this port; a guest has its user's id
    char gamertag[XODK_LIVE_GAMERTAG_BYTES];
    uint8_t guest_number;            // 0: the user itself; 1 to 3: a guest of that user
    bool may_use_voice;
    bool may_purchase;
    bool has_message;                // the service has a message for the user to read in the dashboard
    bool needs_account_management;   // the service answered the sign-in with a failure code for this user, who is
                                     // signed in all the same: the title offers the dashboard's account management
    uint32_t service_code;           // the service's own code for the user at sign-in: 0 when it named none
} xodk_live_signed_in_user;

// The user on a controller port (0 to 3).
void xodk_live_get_user(int port, xodk_live_signed_in_user *user);
xodk_live_result xodk_live_get_service_status(xodk_live_service service);

// --- What a user is doing

#define XODK_LIVE_MAX_STATE_DATA_BYTES 32

// The id the matchmaking service gives a session.
typedef struct xodk_live_session_id {
    uint8_t bytes[8];
} xodk_live_session_id;

// What friends see of a user.
typedef struct xodk_live_user_state {
    bool playing;                  // in play, not in the title's menus
    bool joinable;                 // friends may join the session
    bool voice;                    // the user has a voice headset
    xodk_live_session_id session;  // the session the user is in; zeros: none
    const void *data;              // up to XODK_LIVE_MAX_STATE_DATA_BYTES the title's own screens understand
    size_t data_bytes;
} xodk_live_user_state;

xodk_live_result xodk_live_set_user_state(int port, const xodk_live_user_state *state);

// --- The connection

typedef enum xodk_live_nat_type {
    XODK_LIVE_NAT_UNKNOWN,  // not signed in
    XODK_LIVE_NAT_OPEN,     // also when the service gave the console nothing to test its NAT with
    XODK_LIVE_NAT_MODERATE,
    XODK_LIVE_NAT_STRICT,
} xodk_live_nat_type;

const char *xodk_live_describe_nat_type(xodk_live_nat_type type);
xodk_live_nat_type xodk_live_get_nat_type(void);

// The console as the service sees it. All zeros while not signed in.
typedef struct xodk_live_connection_info {
    xodk_ipv4_address public_address;
    uint16_t public_port;
    uint32_t upstream_limit_bits_per_second;  // what the title may send to other consoles; 0: no limit
} xodk_live_connection_info;

// The limit holds for all the consoles of the title's sessions together: a packet beyond it is dropped as it leaves,
// and the socket's send reports success all the same.
void xodk_live_get_connection_info(xodk_live_connection_info *info);

// --- Events

typedef enum xodk_live_event_kind {
    XODK_LIVE_EVENT_SIGNED_IN,
    XODK_LIVE_EVENT_SIGN_IN_ENDED,          // result: why (XODK_LIVE_SUCCESS after xodk_live_sign_out)
    XODK_LIVE_EVENT_SESSION_REQUEST_DONE,   // result, session
    XODK_LIVE_EVENT_SEARCH_DONE,            // result
    XODK_LIVE_EVENT_QUALITY_LOOKUP_DONE,    // lookup
    XODK_LIVE_EVENT_CONSOLE_CONNECTED,      // console
    XODK_LIVE_EVENT_CONSOLE_LOST,           // console
    XODK_LIVE_EVENT_FRIENDS_CHANGED,        // port: the user's friends list has changed (friends.h)
    XODK_LIVE_EVENT_INVITE_RECEIVED,        // port: an invitation to a session has arrived for the user
    XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE,   // port, result: a change the user asked for ended
    XODK_LIVE_EVENT_STATISTICS_DONE,        // result: a write, a read, a leaderboard page or a reset ended (statistics.h)
    XODK_LIVE_EVENT_HOSTED_SESSION_ADVERTISED,  // session: after a new sign-in, a hosted session was advertised again
    XODK_LIVE_EVENT_HOSTED_SESSION_LOST,        // result, session: it could not be; the console no longer hosts it
    XODK_LIVE_EVENT_GAMERTAG_REQUEST_DONE,      // port, result: the user's friend request by gamertag ended (friends.h)
} xodk_live_event_kind;

// What happened. The fields a kind does not name are 0.
typedef struct xodk_live_event {
    xodk_live_event_kind kind;
    xodk_live_result result;
    int port;
    uint32_t lookup;            // a quality lookup's number
    xodk_ipv4_address console;  // another console's secure address
    xodk_live_session_id session;  // a session the console hosts
} xodk_live_event;

#define XODK_LIVE_MAX_WAITING_EVENTS 32

// The next thing that happened, oldest first; false when there is none.
bool xodk_live_next_event(xodk_live_event *event);

// --- Diagnostics

typedef enum xodk_live_log_level {
    XODK_LIVE_LOG_NONE,
    XODK_LIVE_LOG_STATES,  // a line for each change of the sign-in's state
    XODK_LIVE_LOG_STEPS,   // and a line for each step a sign-in takes and each event
} xodk_live_log_level;

void xodk_live_set_log_level(xodk_live_log_level level);

// What became of a key-exchange message another console sent.
typedef enum xodk_live_key_exchange_outcome {
    XODK_LIVE_KEY_EXCHANGE_NONE,                    // none has arrived
    XODK_LIVE_KEY_EXCHANGE_ACCEPTED,
    XODK_LIVE_KEY_EXCHANGE_ANSWERED_AGAIN,
    XODK_LIVE_KEY_EXCHANGE_MALFORMED,
    XODK_LIVE_KEY_EXCHANGE_NOT_SIGNED_IN,
    XODK_LIVE_KEY_EXCHANGE_SESSION_NOT_REGISTERED,
    XODK_LIVE_KEY_EXCHANGE_NO_CONNECTION,
    XODK_LIVE_KEY_EXCHANGE_WRONG_STATE,
    XODK_LIVE_KEY_EXCHANGE_WRONG_EXCHANGE,
    XODK_LIVE_KEY_EXCHANGE_INVALID_SENDER,
    XODK_LIVE_KEY_EXCHANGE_WRONG_KEY,               // the two consoles hold different keys for the session
    XODK_LIVE_KEY_EXCHANGE_OWN_ADDRESS_DIFFERS,     // it names another console address as this console's
    XODK_LIVE_KEY_EXCHANGE_SENDER_UNREACHABLE,
    XODK_LIVE_KEY_EXCHANGE_OLD_MESSAGE,
    XODK_LIVE_KEY_EXCHANGE_IGNORED,
    XODK_LIVE_KEY_EXCHANGE_TABLE_FULL,
    XODK_LIVE_KEY_EXCHANGE_FAILED,
} xodk_live_key_exchange_outcome;

const char *xodk_live_describe_key_exchange_outcome(xodk_live_key_exchange_outcome outcome);

// Counters of the sign-in under way, and of the last one once it ended.
typedef struct xodk_live_diagnostics {
    uint32_t ticket_datagrams_sent;
    uint32_t gateway_datagrams_sent;
    uint32_t packets_sent;
    uint32_t gateway_responses_dropped;
    uint32_t pulse_replies_received;
    uint32_t pulse_replies_dropped;
    uint32_t events_dropped;
    uint32_t service_code;
    uint32_t detail_code;
    int32_t ticket_server_error;
    uint32_t key_exchanges_received;
    uint32_t key_exchanges_dropped;
    uint8_t last_key_exchange;  // an xodk_live_key_exchange_outcome
    uint32_t longest_lock_hold_microseconds;     // the longest a Live call has held the network's lock
    uint32_t longest_network_wait_microseconds;  // the longest the network's thread has waited for that lock
    uint32_t network_stack_used_bytes;           // the most of its stack the network's thread has used
    uint32_t network_stack_bytes;                // that stack's size
} xodk_live_diagnostics;

void xodk_live_get_diagnostics(xodk_live_diagnostics *diagnostics);

#ifdef __cplusplus
}
#endif
