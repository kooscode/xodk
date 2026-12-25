// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/live/sessions.hpp>: hosting a session with the matchmaking service, searching for sessions,
// measuring the connection to their hosts and joining one. A console that registers a session's id and key reaches the
// session's other consoles through ordinary sockets (<sys/socket.h>, <xodk/network/sockets.h>): the address of another
// console is a secure address, 0.x.y.z, whose four bytes are a struct in_addr's. Each function calls its C++ twin;
// every one is called from the thread that calls xodk_live_update, and needs the state the first
// xodk_live_start_sign_in makes.
//
//   The host:                                                    A joining console:
//     xodk_live_start_create_session(&options);                    xodk_live_start_search(&search);
//     ...XODK_LIVE_EVENT_SESSION_REQUEST_DONE                      ...XODK_LIVE_EVENT_SEARCH_DONE
//     xodk_live_get_hosted_session(&session);                      xodk_live_get_search_result(0, &result);
//     xodk_live_register_session_key(&session.id, &session.key);   xodk_live_register_session_key(&result.session, &result.key);
//     xodk_live_start_listening(&session.id, &listen);             xodk_live_get_secure_address(&result.host, &result.session, &host);
//     bind, recvfrom                                               bind, sendto

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif
#include <xodk/live/live.h>
#include <xodk/network/network.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- A session and where its consoles are

// The key of a session: who has it can talk to the session's consoles.
typedef struct xodk_live_session_key {
    uint8_t bytes[16];
} xodk_live_session_key;

// Where a console is, as the service and other consoles hand it on: opaque, copied whole.
typedef struct xodk_live_console_address {
    uint8_t bytes[36];
} xodk_live_console_address;

// This console's own address; all zeros in its public part while not signed in.
void xodk_live_get_own_console_address(xodk_live_console_address *address);

// --- Attributes

typedef enum xodk_live_attribute_kind {
    XODK_LIVE_ATTRIBUTE_INTEGER,
    XODK_LIVE_ATTRIBUTE_TEXT,
    XODK_LIVE_ATTRIBUTE_BLOB,
    XODK_LIVE_ATTRIBUTE_NONE,  // in a search's parameters: a parameter left out
} xodk_live_attribute_kind;

#define XODK_LIVE_MAX_ATTRIBUTES 64
#define XODK_LIVE_MAX_ATTRIBUTE_TEXT_BYTES 400  // with the terminating zero the text travels with
#define XODK_LIVE_MAX_ATTRIBUTE_BLOB_BYTES 800

// The id of a title's attribute number (0 to 0xFFFF) of a kind, for constant tables; the function gives the same.
#define XODK_LIVE_ATTRIBUTE_ID(kind, number) \
    ((uint32_t)((kind) == XODK_LIVE_ATTRIBUTE_NONE ? 0x00F00000u : (uint32_t)(kind) << 20) | (uint32_t)(uint16_t)(number))
uint32_t xodk_live_make_attribute_id(xodk_live_attribute_kind kind, uint16_t number);

typedef struct xodk_live_attribute {
    uint32_t id;                    // XODK_LIVE_ATTRIBUTE_ID; in a search's parameters and results the kind alone counts
    xodk_live_attribute_kind kind;
    uint64_t integer;               // XODK_LIVE_ATTRIBUTE_INTEGER
    const char *text;               // XODK_LIVE_ATTRIBUTE_TEXT: UTF-8, text_bytes of it, without a terminator
    size_t text_bytes;
    const void *blob;               // XODK_LIVE_ATTRIBUTE_BLOB
    size_t blob_bytes;
} xodk_live_attribute;

// --- Hosting a session

typedef struct xodk_live_session_slots {
    uint32_t public_open;
    uint32_t public_filled;
    uint32_t private_open;
    uint32_t private_filled;
} xodk_live_session_slots;

typedef struct xodk_live_session_options {
    xodk_live_session_slots slots;
    const xodk_live_attribute *attributes;  // read during the call
    size_t attribute_count;
} xodk_live_session_options;

typedef struct xodk_live_session {
    xodk_live_session_id id;
    xodk_live_session_key key;
} xodk_live_session;

#define XODK_LIVE_MAX_HOSTED_SESSIONS 4

// Advertises a session of this console. XODK_LIVE_SUCCESS: under way; XODK_LIVE_EVENT_SESSION_REQUEST_DONE and
// xodk_live_get_session_request_result say how it ended, and xodk_live_get_hosted_session then has its id and key.
xodk_live_result xodk_live_start_create_session(const xodk_live_session_options *options);
// Changes a hosted session's slots and the attributes given; the others stay.
xodk_live_result xodk_live_start_update_session(const xodk_live_session_id *session, const xodk_live_session_options *options);
// Takes the session off the service; the console stops hosting it whatever the service answers.
xodk_live_result xodk_live_start_delete_session(const xodk_live_session_id *session);
xodk_live_result xodk_live_get_session_request_result(void);
// The session the console hosts that the last create made; false when the console hosts none.
bool xodk_live_get_hosted_session(xodk_live_session *session);

// --- Searching

#define XODK_LIVE_MAX_SEARCH_RESULTS 50
#define XODK_LIVE_MIN_SEARCH_REPLY_BYTES 280

typedef struct xodk_live_search_options {
    uint32_t query;                         // the number of a query the title defined with the service's tools
    const xodk_live_attribute *parameters;  // the query's parameters, in its order
    size_t parameter_count;
    size_t maximum_results;                 // the most sessions kept, 1 to XODK_LIVE_MAX_SEARCH_RESULTS
    void *reply_buffer;                     // holds the reply until the next search
    size_t reply_buffer_bytes;
} xodk_live_search_options;

// The C++ defaults: query 0, no parameters, 10 results, no buffer.
void xodk_live_search_options_default(xodk_live_search_options *options);

// The bytes a reply of maximum_results sessions needs, each with attributes of these kinds.
size_t xodk_live_get_search_reply_bytes(size_t maximum_results, const xodk_live_attribute_kind *returned_kinds, size_t kind_count);
xodk_live_result xodk_live_start_search(const xodk_live_search_options *options);
// Asks for one session by its id.
xodk_live_result xodk_live_start_find_session(const xodk_live_session_id *session, void *reply_buffer, size_t reply_buffer_bytes);
xodk_live_result xodk_live_get_search_request_result(void);

typedef struct xodk_live_search_result {
    xodk_live_session_id session;
    xodk_live_session_key key;
    xodk_live_console_address host;
    xodk_live_session_slots slots;
    size_t attribute_count;
} xodk_live_search_result;

size_t xodk_live_get_search_result_count(void);
bool xodk_live_get_search_result(size_t index, xodk_live_search_result *result);
// An attribute of a found session by its place; text and blob point into the search's reply buffer.
bool xodk_live_get_search_result_attribute(size_t index, size_t attribute_index, xodk_live_attribute *attribute);

// --- A session's key

#define XODK_LIVE_MAX_SESSION_KEYS 4

// Registers a session: from now on this console answers the session's consoles and can reach them.
xodk_live_result xodk_live_register_session_key(const xodk_live_session_id *session, const xodk_live_session_key *key);
// Ends every connection of the session, stops listening for it, and forgets the key.
xodk_live_result xodk_live_unregister_session_key(const xodk_live_session_id *session);

// --- Secure addresses

#define XODK_LIVE_MAX_CONSOLES 30
#define XODK_LIVE_MAX_DATAGRAM_BYTES 1304  // the most data a datagram to a secure address carries

// The address that stands for a console in a registered session, for sockets: 0.x.y.z. Nothing is sent.
xodk_live_result xodk_live_get_secure_address(const xodk_live_console_address *console, const xodk_live_session_id *session,
                                              xodk_ipv4_address *address);
// The console and session behind a secure address, such as the sender of a datagram.
xodk_live_result xodk_live_get_console_address(xodk_ipv4_address address, xodk_live_console_address *console, xodk_live_session_id *session);

typedef enum xodk_live_connect_status {
    XODK_LIVE_CONNECT_IDLE,     // nothing was sent yet
    XODK_LIVE_CONNECT_PENDING,  // the key exchange is under way
    XODK_LIVE_CONNECT_CONNECTED,
    XODK_LIVE_CONNECT_LOST,     // the console did not answer, said goodbye, or the address stands for nothing
} xodk_live_connect_status;

const char *xodk_live_describe_connect_status(xodk_live_connect_status status);
xodk_live_connect_status xodk_live_get_connect_status(xodk_ipv4_address address);
// Starts the key exchange with the console without sending anything of the title's.
xodk_live_result xodk_live_connect_to_console(xodk_ipv4_address address);
// Ends the connection to one console (it is told) and gives its secure address back.
xodk_live_result xodk_live_release_secure_address(xodk_ipv4_address address);

// --- Quality of service

#define XODK_LIVE_MAX_QUALITY_DATA_BYTES 256
#define XODK_LIVE_MAX_QUALITY_TARGETS 8
#define XODK_LIVE_MAX_QUALITY_PROBES 64

typedef struct xodk_live_listen_options {
    const void *data;          // what searching consoles get
    size_t data_bytes;
    uint32_t bits_per_second;  // the most the answers may take of the host's line: 4 000 to 100 000 000
    bool enabled;              // false: answers say that the session takes nobody at the moment
} xodk_live_listen_options;

// The C++ defaults: no data, 32 000 bits per second, enabled.
void xodk_live_listen_options_default(xodk_live_listen_options *options);

// Answers the quality probes of consoles that search for a registered session; a second call changes the options.
xodk_live_result xodk_live_start_listening(const xodk_live_session_id *session, const xodk_live_listen_options *options);
void xodk_live_stop_listening(const xodk_live_session_id *session);

// A host to measure: what a search result holds.
typedef struct xodk_live_quality_target {
    xodk_live_console_address host;
    xodk_live_session_id session;
    xodk_live_session_key key;
} xodk_live_quality_target;

typedef struct xodk_live_quality_options {
    uint32_t probes;           // pairs of probes per host, up to XODK_LIVE_MAX_QUALITY_PROBES; 0: only the hosts' data
    uint32_t bits_per_second;  // the most the probes may take of this console's line
} xodk_live_quality_options;

// The C++ defaults: 8 probes, 64 000 bits per second.
void xodk_live_quality_options_default(xodk_live_quality_options *options);

// Starts measuring the connection to each host. *lookup names the lookup for the calls below and is never 0.
xodk_live_result xodk_live_start_quality_lookup(const xodk_live_quality_target *targets, size_t target_count, const xodk_live_quality_options *options,
                                                uint32_t *lookup);

typedef struct xodk_live_quality_info {
    bool done;                 // nothing more will come for this host
    bool contacted;            // the host answered
    bool disabled;             // its listener is switched off
    uint8_t probes_sent;      // pairs and requests for the host's data sent: the probes asked for + 1 when nothing was lost
    uint8_t probes_answered;  // pairs the host answered whole: the probes asked for at most
    uint16_t minimum_round_trip_milliseconds;  // 0xFFFF: not measured
    uint16_t median_round_trip_milliseconds;
    uint32_t upstream_bits_per_second;         // towards the host; 0: not measured
    uint32_t downstream_bits_per_second;
    const void *data;          // the host's data once done, valid until the lookup is released
    size_t data_bytes;
} xodk_live_quality_info;

size_t xodk_live_get_quality_pending_count(uint32_t lookup);
bool xodk_live_get_quality_info(uint32_t lookup, size_t target_index, xodk_live_quality_info *info);
void xodk_live_release_quality_lookup(uint32_t lookup);

#ifdef __cplusplus
}
#endif
