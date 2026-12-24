// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/network/sockets.hpp>: TCP and UDP sockets. A socket is a handle the open functions return and
// xodk_network_close_* frees. Timeouts are in milliseconds, XODK_NETWORK_WAIT_FOREVER for none. Each function calls its
// C++ twin.

#pragma once

#include <xodk/network/network.h>
#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// --- Results

typedef enum xodk_network_result {
    XODK_NETWORK_SUCCESS,
    XODK_NETWORK_TIMED_OUT,
    XODK_NETWORK_CLOSED,
    XODK_NETWORK_NOT_STARTED,
    XODK_NETWORK_ADDRESS_IN_USE,
    XODK_NETWORK_CONNECTION_REFUSED,
    XODK_NETWORK_CONNECTION_RESET,
    XODK_NETWORK_UNREACHABLE,
    XODK_NETWORK_UNKNOWN_HOST,
    XODK_NETWORK_OUT_OF_RESOURCES,
    XODK_NETWORK_INVALID_ARGUMENT,
    XODK_NETWORK_FAILED,
} xodk_network_result;

const char *xodk_network_describe_result(xodk_network_result result);

#define XODK_NETWORK_WAIT_FOREVER (-1)

typedef struct xodk_network_endpoint {
    xodk_ipv4_address address;
    uint16_t port;
} xodk_network_endpoint;

// --- Sockets

typedef struct xodk_network_tcp_listener xodk_network_tcp_listener;
typedef struct xodk_network_tcp_connection xodk_network_tcp_connection;
typedef struct xodk_network_udp_socket xodk_network_udp_socket;

void xodk_network_close_tcp_listener(xodk_network_tcp_listener *listener);
void xodk_network_close_tcp_connection(xodk_network_tcp_connection *connection);
void xodk_network_close_udp_socket(xodk_network_udp_socket *socket);

// --- TCP

xodk_network_result xodk_network_listen(uint16_t port, int backlog, xodk_network_tcp_listener **listener);
xodk_network_result xodk_network_accept(xodk_network_tcp_listener *listener, int32_t timeout_milliseconds, xodk_network_tcp_connection **connection,
                                        xodk_network_endpoint *peer);
xodk_network_result xodk_network_connect(xodk_network_endpoint remote, int32_t timeout_milliseconds, xodk_network_tcp_connection **connection);
xodk_network_result xodk_network_send(xodk_network_tcp_connection *connection, const void *data, size_t size, size_t *sent,
                                      int32_t timeout_milliseconds);
xodk_network_result xodk_network_receive(xodk_network_tcp_connection *connection, void *buffer, size_t size, size_t *received,
                                         int32_t timeout_milliseconds);
xodk_network_result xodk_network_get_peer(const xodk_network_tcp_connection *connection, xodk_network_endpoint *peer);

// --- UDP

xodk_network_result xodk_network_bind(uint16_t port, xodk_network_udp_socket **socket);
xodk_network_result xodk_network_send_to(xodk_network_udp_socket *socket, xodk_network_endpoint remote, const void *data, size_t size);
xodk_network_result xodk_network_receive_from(xodk_network_udp_socket *socket, void *buffer, size_t size, size_t *received,
                                              xodk_network_endpoint *from, int32_t timeout_milliseconds);

// --- Waiting on several sockets

// socket is any of the three handles.
typedef struct xodk_network_socket_wait {
    const void *socket;
    bool ready;
} xodk_network_socket_wait;

xodk_network_result xodk_network_wait_for_sockets(xodk_network_socket_wait *sockets, size_t count, int32_t timeout_milliseconds);

// --- Names

xodk_network_result xodk_network_resolve_host(const char *name, xodk_ipv4_address *address);
// Asks the DNS server at server for name's address, whatever servers the network is set to; nothing is cached.
// XODK_NETWORK_TIMED_OUT when it has not answered within timeout_milliseconds.
xodk_network_result xodk_network_resolve_host_through(xodk_ipv4_address server, const char *name, xodk_ipv4_address *address,
                                                      int timeout_milliseconds);

#ifdef __cplusplus
}
#endif
