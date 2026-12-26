// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of Xbox Live (<xodk/live/live.h>, <xodk/live/sessions.h>, <xodk/live/friends.h>, <xodk/live/statistics.h>)
// called from C17, against the suite's simulated
// console and service (main.cpp): the defaults, the stored users, a pass code, a sign-in with its user, its events and
// what it says about the connection, a user's state, the log level, the counters and the sign-out; then a hosted
// session, a search, a session's key, a secure address with its connection, and a quality lookup.

#include "c_checks.h"

#include <string.h>
#include <xodk/live/friends.h>
#include <xodk/live/live.h>
#include <xodk/live/sessions.h>
#include <xodk/live/statistics.h>

// How many frames a sign-in may take: its own limit of 90 seconds at the suite's 100 ms a frame, and a margin.
#define SIGN_IN_FRAMES 1200
// How many frames a user's state may take to reach the service.
#define STATE_FRAMES 70

void RunCChecks(live_host_check check, live_host_frame frame)
{
    xodk_live_sign_in_options options;
    memset(&options, 0xEE, sizeof(options));
    xodk_live_sign_in_options_default(&options);
    int isDefault = options.matchmaking && !options.statistics;
    for (int port = 0; port < XODK_LIVE_PORT_COUNT; port++)
        isDefault = isDefault && options.players[port].user == 0 && options.players[port].guest_of_port == XODK_LIVE_NO_GUEST;
    check("C: the default options", isDefault);
    check("C: a result's description", strcmp(xodk_live_describe_result(XODK_LIVE_WRONG_PASSCODE), "wrong pass code") == 0);
    check("C: a NAT type's description", strcmp(xodk_live_describe_nat_type(XODK_LIVE_NAT_MODERATE), "moderate") == 0);
    check("C: no user is signed in on no port", xodk_live_start_sign_in(&options) == XODK_LIVE_INVALID_ARGUMENT);

    xodk_live_stored_user stored[XODK_LIVE_MAX_STORED_USERS];
    size_t count = xodk_live_get_stored_users(stored, XODK_LIVE_MAX_STORED_USERS);
    check("C: the stored users", count == 3 && strcmp(stored[0].gamertag, "Player One") == 0 && !stored[0].requires_passcode);
    check("C: room for one stored user", xodk_live_get_stored_users(stored, 1) == 1);
    check("C: the user with a pass code", count == 3 && stored[2].requires_passcode);
    const uint8_t passcode[XODK_LIVE_PASSCODE_INPUTS] = {XODK_LIVE_PASSCODE_DPAD_UP, XODK_LIVE_PASSCODE_X, XODK_LIVE_PASSCODE_LEFT_TRIGGER,
                                                         XODK_LIVE_PASSCODE_RIGHT_TRIGGER};
    const uint8_t wrongPasscode[XODK_LIVE_PASSCODE_INPUTS] = {XODK_LIVE_PASSCODE_X, XODK_LIVE_PASSCODE_DPAD_UP, XODK_LIVE_PASSCODE_LEFT_TRIGGER,
                                                              XODK_LIVE_PASSCODE_RIGHT_TRIGGER};
    check("C: the pass code", xodk_live_check_passcode(stored[2].id, passcode));
    check("C: another pass code", !xodk_live_check_passcode(stored[2].id, wrongPasscode));

    options.players[1].user = stored[2].id;
    check("C: a sign-in without the pass code", xodk_live_start_sign_in(&options) == XODK_LIVE_WRONG_PASSCODE);
    memcpy(options.players[1].passcode, passcode, sizeof(passcode));
    options.players[3].guest_of_port = 1;
    xodk_live_set_log_level(XODK_LIVE_LOG_NONE);
    check("C: the sign-in starts", xodk_live_start_sign_in(&options) == XODK_LIVE_SUCCESS);
    check("C: its state and result", xodk_live_get_sign_in_state() == XODK_LIVE_SIGNING_IN && xodk_live_get_sign_in_result() == XODK_LIVE_RUNNING);
    xodk_live_sign_in_state state = XODK_LIVE_SIGNING_IN;
    for (int step = 0; step < SIGN_IN_FRAMES && state == XODK_LIVE_SIGNING_IN; step++) {
        state = xodk_live_update();
        frame();
    }
    check("C: the user is signed in", state == XODK_LIVE_SIGNED_IN && xodk_live_get_sign_in_result() == XODK_LIVE_SUCCESS);

    xodk_live_signed_in_user user;
    xodk_live_get_user(1, &user);
    check("C: the user of port 1", user.id == stored[2].id && strcmp(user.gamertag, "Locked") == 0 && user.guest_number == 0 && user.may_use_voice);
    check("C: whom the service did not flag", !user.needs_account_management && user.service_code == 0);
    xodk_live_get_user(3, &user);
    check("C: its guest on port 3", user.id == stored[2].id && user.guest_number == 1 && !user.may_use_voice && !user.may_purchase);
    xodk_live_get_user(0, &user);
    check("C: nobody on port 0", user.id == 0);
    check("C: the matchmaking service", xodk_live_get_service_status(XODK_LIVE_SERVICE_MATCHMAKING) == XODK_LIVE_SUCCESS);
    check("C: the statistics service", xodk_live_get_service_status(XODK_LIVE_SERVICE_STATISTICS) == XODK_LIVE_SERVICE_NOT_GRANTED);
    check("C: the NAT type", xodk_live_get_nat_type() == XODK_LIVE_NAT_OPEN);
    xodk_live_connection_info connection;
    xodk_live_get_connection_info(&connection);
    check("C: the console as the service sees it",
          connection.public_address.octets[0] == 203 && connection.public_address.octets[3] == 9 && connection.public_port == 40123);

    xodk_live_event event;
    memset(&event, 0xEE, sizeof(event));
    check("C: the first event", xodk_live_next_event(&event) && event.kind == XODK_LIVE_EVENT_SIGNED_IN && event.result == XODK_LIVE_SUCCESS &&
                                    event.port == 0 && event.lookup == 0);
    check("C: no second event", !xodk_live_next_event(&event));

    xodk_live_user_state userState;
    memset(&userState, 0, sizeof(userState));
    userState.playing = true;
    userState.data = "lobby";
    userState.data_bytes = 5;
    check("C: the user's state", xodk_live_set_user_state(1, &userState) == XODK_LIVE_SUCCESS);
    check("C: a guest's state", xodk_live_set_user_state(3, &userState) == XODK_LIVE_GUEST_NOT_ALLOWED);
    // The state travels with a pulse, within a few seconds.
    for (int step = 0; step < STATE_FRAMES; step++) {
        state = xodk_live_update();
        frame();
    }
    check("C: the sign-in stands", state == XODK_LIVE_SIGNED_IN);
    userState.data_bytes = XODK_LIVE_MAX_STATE_DATA_BYTES + 1;
    check("C: too much state data", xodk_live_set_user_state(1, &userState) == XODK_LIVE_INVALID_ARGUMENT);

    xodk_live_diagnostics diagnostics;
    xodk_live_get_diagnostics(&diagnostics);
    check("C: the counters", diagnostics.gateway_datagrams_sent > 0 && diagnostics.packets_sent > 0 && diagnostics.service_code == 0x001510F0);

    xodk_live_sign_out();
    check("C: signed out", xodk_live_get_sign_in_state() == XODK_LIVE_SIGNED_OUT && xodk_live_update() == XODK_LIVE_SIGNED_OUT);
    check("C: the sign-out's event", xodk_live_next_event(&event) && event.kind == XODK_LIVE_EVENT_SIGN_IN_ENDED && event.result == XODK_LIVE_SUCCESS);
    xodk_live_shutdown();
    check("C: after the shutdown", xodk_live_update() == XODK_LIVE_SIGNED_OUT);
}

// --- Sessions

// How many frames a request to the matchmaking service, a key exchange or a quality lookup may take.
#define REQUEST_FRAMES 400

// An attribute's id in a constant table, as a C title writes it.
static const uint32_t ATTRIBUTE_IDS[] = {
    XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_INTEGER, 1),
    XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_TEXT, 2),
    XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_BLOB, 3),
};

// Runs frames until an event of the kind comes; false when none came in REQUEST_FRAMES frames.
static bool WaitForEvent(live_host_frame frame, xodk_live_event_kind kind, xodk_live_event *event)
{
    for (int step = 0; step < REQUEST_FRAMES; step++) {
        xodk_live_update();
        frame();
        while (xodk_live_next_event(event)) {
            if (event->kind == kind)
                return true;
        }
    }
    return false;
}

void RunCSessionChecks(live_host_check check, live_host_frame frame, const unsigned char *otherConsole, const unsigned char *session,
                       const unsigned char *key)
{
    xodk_live_stored_user stored[XODK_LIVE_MAX_STORED_USERS];
    xodk_live_sign_in_options signIn;
    xodk_live_sign_in_options_default(&signIn);
    xodk_live_event event;
    signIn.players[0].user = xodk_live_get_stored_users(stored, XODK_LIVE_MAX_STORED_USERS) > 0 ? stored[0].id : 0;
    check("C sessions: the user signs in", xodk_live_start_sign_in(&signIn) == XODK_LIVE_SUCCESS &&
                                               WaitForEvent(frame, XODK_LIVE_EVENT_SIGNED_IN, &event));
    check("C sessions: an attribute id from the macro and from the function",
          ATTRIBUTE_IDS[1] == 0x00100002 && xodk_live_make_attribute_id(XODK_LIVE_ATTRIBUTE_TEXT, 2) == ATTRIBUTE_IDS[1] &&
              xodk_live_make_attribute_id(XODK_LIVE_ATTRIBUTE_NONE, 0) == XODK_LIVE_ATTRIBUTE_ID(XODK_LIVE_ATTRIBUTE_NONE, 0));

    // A hosted session.
    const uint8_t rules[3] = {7, 8, 9};
    xodk_live_attribute attributes[3];
    memset(attributes, 0, sizeof(attributes));
    attributes[0].id = ATTRIBUTE_IDS[0];
    attributes[0].kind = XODK_LIVE_ATTRIBUTE_INTEGER;
    attributes[0].integer = 12;
    attributes[1].id = ATTRIBUTE_IDS[1];
    attributes[1].kind = XODK_LIVE_ATTRIBUTE_TEXT;
    attributes[1].text = "canyon";
    attributes[1].text_bytes = 6;
    attributes[2].id = ATTRIBUTE_IDS[2];
    attributes[2].kind = XODK_LIVE_ATTRIBUTE_BLOB;
    attributes[2].blob = rules;
    attributes[2].blob_bytes = sizeof(rules);
    xodk_live_session_options options;
    memset(&options, 0, sizeof(options));
    options.slots.public_open = 7;
    options.slots.public_filled = 1;
    options.attributes = attributes;
    options.attribute_count = 3;
    xodk_live_session hosted;
    check("C sessions: nothing is hosted at first", !xodk_live_get_hosted_session(&hosted));
    check("C sessions: a create starts", xodk_live_start_create_session(&options) == XODK_LIVE_SUCCESS &&
                                             xodk_live_get_session_request_result() == XODK_LIVE_RUNNING);
    check("C sessions: a second create is busy", xodk_live_start_create_session(&options) == XODK_LIVE_BUSY);
    check("C sessions: the create's event", WaitForEvent(frame, XODK_LIVE_EVENT_SESSION_REQUEST_DONE, &event) && event.result == XODK_LIVE_SUCCESS);
    check("C sessions: the hosted session", xodk_live_get_hosted_session(&hosted) && hosted.id.bytes[0] == 0x8A &&
                                                memcmp(hosted.id.bytes, event.session.bytes, sizeof(hosted.id.bytes)) == 0);
    options.slots.public_open = 6;
    options.slots.public_filled = 2;
    options.attribute_count = 1;
    check("C sessions: an update", xodk_live_start_update_session(&hosted.id, &options) == XODK_LIVE_SUCCESS &&
                                       WaitForEvent(frame, XODK_LIVE_EVENT_SESSION_REQUEST_DONE, &event) && event.result == XODK_LIVE_SUCCESS &&
                                       xodk_live_get_session_request_result() == XODK_LIVE_SUCCESS);
    options.attribute_count = XODK_LIVE_MAX_ATTRIBUTES + 1;
    check("C sessions: too many attributes", xodk_live_start_update_session(&hosted.id, &options) == XODK_LIVE_TOO_LARGE);

    // A search finds it.
    static uint8_t reply[4096];
    const xodk_live_attribute_kind kinds[3] = {XODK_LIVE_ATTRIBUTE_INTEGER, XODK_LIVE_ATTRIBUTE_TEXT, XODK_LIVE_ATTRIBUTE_BLOB};
    check("C sessions: a reply's bytes", xodk_live_get_search_reply_bytes(1, kinds, 3) > XODK_LIVE_MIN_SEARCH_REPLY_BYTES &&
                                             xodk_live_get_search_reply_bytes(1, NULL, 0) == XODK_LIVE_MIN_SEARCH_REPLY_BYTES);
    xodk_live_search_options search;
    memset(&search, 0xEE, sizeof(search));
    xodk_live_search_options_default(&search);
    check("C sessions: the default search options", search.query == 0 && search.parameters == NULL && search.parameter_count == 0 &&
                                                        search.maximum_results == 10 && search.reply_buffer == NULL && search.reply_buffer_bytes == 0);
    xodk_live_attribute parameter;
    memset(&parameter, 0, sizeof(parameter));
    parameter.kind = XODK_LIVE_ATTRIBUTE_INTEGER;
    parameter.integer = 5;
    search.query = 2;
    search.parameters = &parameter;
    search.parameter_count = 1;
    search.reply_buffer = reply;
    search.reply_buffer_bytes = sizeof(reply);
    check("C sessions: a search starts", xodk_live_start_search(&search) == XODK_LIVE_SUCCESS && xodk_live_get_search_request_result() == XODK_LIVE_RUNNING);
    check("C sessions: the search's event", WaitForEvent(frame, XODK_LIVE_EVENT_SEARCH_DONE, &event) && event.result == XODK_LIVE_SUCCESS);
    xodk_live_search_result found;
    memset(&found, 0, sizeof(found));
    check("C sessions: the session found", xodk_live_get_search_result_count() == 1 && xodk_live_get_search_result(0, &found) &&
                                               memcmp(found.session.bytes, hosted.id.bytes, sizeof(hosted.id.bytes)) == 0 &&
                                               memcmp(found.key.bytes, hosted.key.bytes, sizeof(hosted.key.bytes)) == 0);
    check("C sessions: its slots", found.slots.public_open == 6 && found.slots.public_filled == 2 && found.slots.private_open == 0 &&
                                       found.attribute_count == 3);
    xodk_live_console_address own;
    xodk_live_get_own_console_address(&own);
    check("C sessions: its host is this console", memcmp(found.host.bytes, own.bytes, sizeof(own.bytes)) == 0);
    xodk_live_attribute read;
    check("C sessions: its text attribute", xodk_live_get_search_result_attribute(0, 1, &read) && read.kind == XODK_LIVE_ATTRIBUTE_TEXT &&
                                                read.text_bytes == 6 && memcmp(read.text, "canyon", 6) == 0);
    check("C sessions: its blob attribute", xodk_live_get_search_result_attribute(0, 2, &read) && read.kind == XODK_LIVE_ATTRIBUTE_BLOB &&
                                                read.blob_bytes == 3 && memcmp(read.blob, rules, 3) == 0);
    check("C sessions: no fourth attribute, no second session", !xodk_live_get_search_result_attribute(0, 3, &read) &&
                                                                    !xodk_live_get_search_result(1, &found));
    check("C sessions: a find by the id", xodk_live_start_find_session(&hosted.id, reply, sizeof(reply)) == XODK_LIVE_SUCCESS &&
                                              WaitForEvent(frame, XODK_LIVE_EVENT_SEARCH_DONE, &event) && xodk_live_get_search_result_count() == 1);

    // The other console's session: its key, its secure address, the connection.
    xodk_live_session_id joined;
    xodk_live_session_key joinedKey;
    xodk_live_console_address other;
    memcpy(joined.bytes, session, sizeof(joined.bytes));
    memcpy(joinedKey.bytes, key, sizeof(joinedKey.bytes));
    memcpy(other.bytes, otherConsole, sizeof(other.bytes));
    xodk_ipv4_address address;
    memset(&address, 0, sizeof(address));
    check("C sessions: a secure address before the key is registered", xodk_live_get_secure_address(&other, &joined, &address) == XODK_LIVE_NOT_REGISTERED);
    check("C sessions: the key is registered", xodk_live_register_session_key(&joined, &joinedKey) == XODK_LIVE_SUCCESS &&
                                                   xodk_live_register_session_key(&joined, &joinedKey) == XODK_LIVE_ALREADY_REGISTERED);
    check("C sessions: the other console's secure address", xodk_live_get_secure_address(&other, &joined, &address) == XODK_LIVE_SUCCESS &&
                                                                address.octets[0] == 0 && xodk_live_get_connect_status(address) == XODK_LIVE_CONNECT_IDLE);
    check("C sessions: a status's description", strcmp(xodk_live_describe_connect_status(XODK_LIVE_CONNECT_PENDING), "connecting") == 0);
    check("C sessions: the connection starts", xodk_live_connect_to_console(address) == XODK_LIVE_SUCCESS);
    check("C sessions: the console connects", WaitForEvent(frame, XODK_LIVE_EVENT_CONSOLE_CONNECTED, &event) &&
                                                  memcmp(event.console.octets, address.octets, 4) == 0 &&
                                                  xodk_live_get_connect_status(address) == XODK_LIVE_CONNECT_CONNECTED);
    xodk_live_console_address behind;
    xodk_live_session_id behindSession;
    check("C sessions: the console behind the address", xodk_live_get_console_address(address, &behind, &behindSession) == XODK_LIVE_SUCCESS &&
                                                            memcmp(behind.bytes, other.bytes, sizeof(other.bytes)) == 0 &&
                                                            memcmp(behindSession.bytes, joined.bytes, sizeof(joined.bytes)) == 0);
    xodk_live_diagnostics diagnostics;
    xodk_live_get_diagnostics(&diagnostics);
    check("C sessions: the last key exchange", diagnostics.key_exchanges_received == 1 && diagnostics.last_key_exchange == XODK_LIVE_KEY_EXCHANGE_ACCEPTED &&
                                                   strcmp(xodk_live_describe_key_exchange_outcome(XODK_LIVE_KEY_EXCHANGE_ACCEPTED), "accepted") == 0);

    // Quality of service.
    xodk_live_listen_options listen;
    memset(&listen, 0xEE, sizeof(listen));
    xodk_live_listen_options_default(&listen);
    check("C sessions: the default listen options", listen.data == NULL && listen.data_bytes == 0 && listen.bits_per_second == 32000 && listen.enabled);
    listen.data = "lobby";
    listen.data_bytes = 5;
    check("C sessions: listening", xodk_live_start_listening(&joined, &listen) == XODK_LIVE_SUCCESS &&
                                       xodk_live_start_listening(&hosted.id, &listen) == XODK_LIVE_NOT_REGISTERED);
    xodk_live_stop_listening(&joined);
    xodk_live_quality_options quality;
    xodk_live_quality_options_default(&quality);
    check("C sessions: the default quality options", quality.probes == 8 && quality.bits_per_second == 64000);
    quality.probes = 2;
    xodk_live_quality_target target;
    target.host = other;
    target.session = joined;
    target.key = joinedKey;
    uint32_t lookup = 0;
    check("C sessions: a quality lookup starts", xodk_live_start_quality_lookup(&target, 1, &quality, &lookup) == XODK_LIVE_SUCCESS && lookup != 0 &&
                                                     xodk_live_get_quality_pending_count(lookup) == 1);
    check("C sessions: the lookup's event", WaitForEvent(frame, XODK_LIVE_EVENT_QUALITY_LOOKUP_DONE, &event) && event.lookup == lookup);
    xodk_live_quality_info info;
    memset(&info, 0, sizeof(info));
    check("C sessions: what it measured", xodk_live_get_quality_info(lookup, 0, &info) && info.done && info.contacted && !info.disabled &&
                                              info.probes_answered == 2 && info.data_bytes == 14 && memcmp(info.data, "simulated host", 14) == 0);
    xodk_live_release_quality_lookup(lookup);
    check("C sessions: a released lookup", !xodk_live_get_quality_info(lookup, 0, &info) && xodk_live_get_quality_pending_count(lookup) == 0);

    // The ends.
    check("C sessions: the address is given back", xodk_live_release_secure_address(address) == XODK_LIVE_SUCCESS &&
                                                       xodk_live_get_connect_status(address) == XODK_LIVE_CONNECT_LOST);
    check("C sessions: the key is unregistered", xodk_live_unregister_session_key(&joined) == XODK_LIVE_SUCCESS &&
                                                     xodk_live_unregister_session_key(&joined) == XODK_LIVE_NOT_REGISTERED);
    check("C sessions: the delete", xodk_live_start_delete_session(&hosted.id) == XODK_LIVE_SUCCESS && !xodk_live_get_hosted_session(&hosted) &&
                                        WaitForEvent(frame, XODK_LIVE_EVENT_SESSION_REQUEST_DONE, &event) && event.result == XODK_LIVE_SUCCESS);
    xodk_live_shutdown();
}

// --- Friends and leaderboards

// Signs the first stored user in with the statistics service; false when the sign-in does not stand.
static bool SignInFirstUser(live_host_frame frame, uint64_t *user)
{
    xodk_live_stored_user stored[XODK_LIVE_MAX_STORED_USERS];
    xodk_live_sign_in_options options;
    xodk_live_sign_in_options_default(&options);
    if (xodk_live_get_stored_users(stored, XODK_LIVE_MAX_STORED_USERS) == 0)
        return false;
    options.players[0].user = stored[0].id;
    options.statistics = true;
    *user = stored[0].id;
    if (xodk_live_start_sign_in(&options) != XODK_LIVE_SUCCESS)
        return false;
    xodk_live_sign_in_state state = XODK_LIVE_SIGNING_IN;
    for (int step = 0; step < SIGN_IN_FRAMES && state == XODK_LIVE_SIGNING_IN; step++) {
        state = xodk_live_update();
        frame();
    }
    xodk_live_event event;
    while (xodk_live_next_event(&event)) {
        // The sign-in's events are not looked at here.
    }
    return state == XODK_LIVE_SIGNED_IN;
}

void RunCFriendChecks(live_host_check check, live_host_frame frame, uint64_t friendId, uint64_t requesterId, uint64_t strangerId)
{
    xodk_live_event event;
    xodk_live_friend friends[XODK_LIVE_MAX_FRIENDS];
    uint64_t muted[XODK_LIVE_MAX_MUTED_USERS];
    uint64_t user = 0;
    xodk_live_accepted_invite accepted;
    check("C: no accepted invitation", !xodk_live_take_accepted_invite(&accepted));
    check("C: watching before a sign-in", xodk_live_watch_friends(0) == XODK_LIVE_NOT_SIGNED_IN);
    check("C: the user is signed in", SignInFirstUser(frame, &user));
    check("C: the list is watched", xodk_live_watch_friends(0) == XODK_LIVE_SUCCESS);
    check("C: the list's first change", WaitForEvent(frame, XODK_LIVE_EVENT_FRIENDS_CHANGED, &event) && event.port == 0);
    size_t count = xodk_live_get_friends(0, friends, XODK_LIVE_MAX_FRIENDS);
    check("C: the friends", count == 2 && friends[0].id == requesterId && friends[0].request_received && !friends[0].request_sent &&
                                friends[1].id == friendId && strcmp(friends[1].gamertag, "Alpha") == 0 && !friends[1].online);
    check("C: room for one friend", xodk_live_get_friends(0, friends, 1) == 1);
    check("C: the notifications", xodk_live_get_notifications(0) == XODK_LIVE_NOTIFICATION_FRIEND_REQUEST);
    xodk_live_acknowledge_new_invite(0);

    check("C: a request starts", xodk_live_request_friend(0, strangerId) == XODK_LIVE_SUCCESS &&
                                     xodk_live_get_friends_request_result(0) == XODK_LIVE_RUNNING);
    check("C: a second change meanwhile", xodk_live_mute_user(0, strangerId) == XODK_LIVE_BUSY);
    check("C: the request's end", WaitForEvent(frame, XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE, &event) && event.port == 0 &&
                                      event.result == XODK_LIVE_SUCCESS && xodk_live_get_friends_request_result(0) == XODK_LIVE_SUCCESS);
    check("C: a request to a friend", xodk_live_request_friend(0, friendId) == XODK_LIVE_ALREADY_IN_LIST);
    check("C: a request by a friend's gamertag", xodk_live_request_friend_by_gamertag(0, "alpha") == XODK_LIVE_ALREADY_IN_LIST);
    check("C: a request by no gamertag", xodk_live_request_friend_by_gamertag(0, NULL) == XODK_LIVE_INVALID_ARGUMENT);
    check("C: the result of the requests by gamertag", xodk_live_get_gamertag_request_result(0) == XODK_LIVE_SUCCESS);
    check("C: an answer for a stranger", xodk_live_answer_friend_request(0, strangerId, XODK_LIVE_REQUEST_ACCEPT) == XODK_LIVE_NOT_IN_LIST);
    check("C: the received request is declined", xodk_live_answer_friend_request(0, requesterId, XODK_LIVE_REQUEST_DECLINE) == XODK_LIVE_SUCCESS &&
                                                     WaitForEvent(frame, XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE, &event));
    check("C: which takes it off the list", xodk_live_get_friends(0, friends, XODK_LIVE_MAX_FRIENDS) == 1 && friends[0].id == friendId);

    xodk_live_session_id session;
    memset(&session, 0x51, sizeof(session));
    check("C: an invitation of the friend", xodk_live_invite_friends(0, &session, &friendId, 1) == XODK_LIVE_SUCCESS &&
                                                WaitForEvent(frame, XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE, &event) && event.result == XODK_LIVE_SUCCESS);
    check("C: taking back the invitations of a session the user is not in sends nothing",
          xodk_live_revoke_invites(0, &session, NULL, 0) == XODK_LIVE_SUCCESS && xodk_live_get_friends_request_result(0) == XODK_LIVE_SUCCESS);
    check("C: an answer to an invitation that does not stand", xodk_live_answer_invite(0, friendId, XODK_LIVE_INVITE_DECLINE) == XODK_LIVE_SUCCESS);
    check("C: an answer for a stranger's invitation", xodk_live_answer_invite(0, strangerId, XODK_LIVE_INVITE_ACCEPT) == XODK_LIVE_NOT_IN_LIST);
    // The two changes that had nothing to send were told at once.
    int told = 0;
    while (xodk_live_next_event(&event))
        told += event.kind == XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE ? 1 : 0;
    check("C: a change without a message is told at once", told == 2);
    check("C: the friend is removed", xodk_live_remove_friend(0, friendId) == XODK_LIVE_SUCCESS &&
                                          WaitForEvent(frame, XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE, &event) &&
                                          xodk_live_get_friends(0, friends, XODK_LIVE_MAX_FRIENDS) == 0);

    check("C: the muted user", xodk_live_get_muted_users(0, muted, XODK_LIVE_MAX_MUTED_USERS) == 1);
    uint64_t wasMuted = muted[0];
    check("C: a mute", xodk_live_mute_user(0, strangerId) == XODK_LIVE_SUCCESS && WaitForEvent(frame, XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE, &event) &&
                           xodk_live_get_muted_users(0, muted, XODK_LIVE_MAX_MUTED_USERS) == 2 && muted[1] == strangerId);
    check("C: the end of a mute", xodk_live_unmute_user(0, wasMuted) == XODK_LIVE_SUCCESS &&
                                      WaitForEvent(frame, XODK_LIVE_EVENT_FRIENDS_REQUEST_DONE, &event) &&
                                      xodk_live_get_muted_users(0, muted, XODK_LIVE_MAX_MUTED_USERS) == 1 && muted[0] == strangerId);
    xodk_live_stop_watching_friends(0);
    xodk_live_sign_out();
    check("C: after the sign-out", xodk_live_get_friends(0, friends, XODK_LIVE_MAX_FRIENDS) == 0 && xodk_live_get_notifications(0) == 0);
    xodk_live_shutdown();
}

void RunCStatisticsChecks(live_host_check check, live_host_frame frame)
{
    xodk_live_event event;
    uint64_t user = 0;
    check("C: the user is signed in for the leaderboards", SignInFirstUser(frame, &user));
    check("C: the statistics service is granted", xodk_live_get_service_status(XODK_LIVE_SERVICE_STATISTICS) == XODK_LIVE_SUCCESS);
    check("C: the presence service", xodk_live_get_service_status(XODK_LIVE_SERVICE_PRESENCE) == XODK_LIVE_SUCCESS);
    const xodk_live_statistic values[2] = {{XODK_LIVE_STATISTIC_RATING, XODK_LIVE_STATISTIC_INTEGER_64, 1500, 0},
                                           {1, XODK_LIVE_STATISTIC_REAL, 0, 2.5}};
    const xodk_live_statistic_entry entry = {user, 7, values, 2};
    check("C: a write of no entry", xodk_live_start_write_statistics(&entry, 0) == XODK_LIVE_INVALID_ARGUMENT);
    check("C: a write of too many entries", xodk_live_start_write_statistics(&entry, XODK_LIVE_MAX_ENTRIES_IN_WRITE + 1) == XODK_LIVE_INVALID_ARGUMENT);
    check("C: a write starts", xodk_live_start_write_statistics(&entry, 1) == XODK_LIVE_SUCCESS &&
                                   xodk_live_get_statistics_request_result() == XODK_LIVE_RUNNING);
    check("C: a second request meanwhile", xodk_live_start_reset_statistics(user, 7) == XODK_LIVE_BUSY);
    check("C: the write's end", WaitForEvent(frame, XODK_LIVE_EVENT_STATISTICS_DONE, &event) && event.result == XODK_LIVE_SUCCESS &&
                                    xodk_live_get_statistics_request_result() == XODK_LIVE_SUCCESS);

    unsigned char reply[1024];
    xodk_live_statistic read;
    check("C: the bytes a read's reply needs", xodk_live_get_statistics_reply_bytes(&entry, 1) == 256 + 12 + 2 * 11);
    check("C: a read", xodk_live_start_read_statistics(&entry, 1, reply, sizeof(reply)) == XODK_LIVE_SUCCESS &&
                           WaitForEvent(frame, XODK_LIVE_EVENT_STATISTICS_DONE, &event) && event.result == XODK_LIVE_SUCCESS);
    check("C: its first value", xodk_live_get_read_statistic(0, 0, &read) && read.number == XODK_LIVE_STATISTIC_RATING &&
                                    read.kind == XODK_LIVE_STATISTIC_INTEGER_64 && read.integer == 1500);
    check("C: its second value", xodk_live_get_read_statistic(0, 1, &read) && read.number == 1 && read.kind == XODK_LIVE_STATISTIC_REAL &&
                                     read.real == 2.5);
    check("C: a value it does not have", !xodk_live_get_read_statistic(0, 2, &read) && !xodk_live_get_read_statistic(1, 0, &read));

    xodk_live_leaderboard_options options;
    memset(&options, 0xEE, sizeof(options));
    xodk_live_leaderboard_options_default(&options);
    check("C: the default options of a page", options.leaderboard == 0 && options.first_rank == 1 && options.around_user == 0 &&
                                                  options.maximum_rows == 10 && options.statistic_numbers == NULL && options.statistic_count == 0 &&
                                                  options.reply_buffer == NULL && options.reply_buffer_bytes == 0);
    const uint16_t numbers[1] = {1};
    options.leaderboard = 7;
    options.statistic_numbers = numbers;
    options.statistic_count = 1;
    options.reply_buffer = reply;
    options.reply_buffer_bytes = sizeof(reply);
    check("C: the bytes a page's reply needs", xodk_live_get_leaderboard_reply_bytes(10, 1) == 268 + 10 * (102 + 11));
    check("C: a page", xodk_live_start_read_leaderboard(&options) == XODK_LIVE_SUCCESS && WaitForEvent(frame, XODK_LIVE_EVENT_STATISTICS_DONE, &event) &&
                           event.result == XODK_LIVE_SUCCESS);
    xodk_live_leaderboard_row row;
    check("C: its rows and the board's size", xodk_live_get_leaderboard_row_count() == 1 && xodk_live_get_leaderboard_size() == 1);
    check("C: its row", xodk_live_get_leaderboard_row(0, &row) && row.user == user && row.rank == 1 && row.rating == 1500 &&
                            strcmp(row.gamertag, "Player One") == 0);
    check("C: the row's further value", xodk_live_get_leaderboard_statistic(0, 0, &read) && read.number == 1 && read.real == 2.5);
    check("C: a row it does not have", !xodk_live_get_leaderboard_row(1, &row) && !xodk_live_get_leaderboard_statistic(0, 1, &read));
    check("C: a reset", xodk_live_start_reset_statistics(user, 7) == XODK_LIVE_SUCCESS && WaitForEvent(frame, XODK_LIVE_EVENT_STATISTICS_DONE, &event) &&
                            event.result == XODK_LIVE_SUCCESS);
    xodk_live_sign_out();
    check("C: a write after the sign-out", xodk_live_start_write_statistics(&entry, 1) == XODK_LIVE_NOT_SIGNED_IN);
    xodk_live_shutdown();
}
