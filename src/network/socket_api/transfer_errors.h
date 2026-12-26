// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The error a socket's send or receive reports, where lwIP's own differs from what a title is to get (stack.cpp).
// Three rules hold for every socket: a send or a receive that would wait reports EWOULDBLOCK, with a time-out or
// without one, as POSIX has it; every send on a stream the other end reset reports ECONNRESET, not only the first;
// and any other error is lwIP's. A socket connected to another console's secure address (an address behind the
// stack's carried interface) answers as the console's own network stack answers a title there:
//     a waiting send on a stream, or a waiting receive, whose time-out runs out    ETIMEDOUT; the socket stays usable
//     a stream that was established and gave up sending a segment again            ETIMEDOUT, from every later send
//                                                                                  and receive as well; what arrived
//                                                                                  before and was not read is gone
// The rules are a function over what is noted about a socket, without lwIP, so that they run on the build machine
// (tests/network_sockets_host).

#pragma once

#include <cstdint>

namespace xodk::network::socket_api {

// How a stream ended, as far as its later transfers report it.
enum class StreamFailure : uint8_t {
    NONE,
    RESET,      // the other end reset the connection
    TIMED_OUT,  // an established connection to a secure address gave up sending a segment again
};

// What is noted about a socket between its calls.
struct SocketNote {
    bool isStream = false;
    bool isCarried = false;       // connected to an address behind the carried interface, or accepted from one
    bool wasEstablished = false;  // a stream whose connection was made
    StreamFailure failure = StreamFailure::NONE;
};

enum class TransferKind : uint8_t {
    SEND,
    RECEIVE,
};

// One send or receive as lwIP ended it.
struct TransferEnd {
    TransferKind kind = TransferKind::SEND;
    long count = 0;      // lwIP's result: the bytes transferred, or -1
    int error = 0;       // errno when count is -1
    bool waited = false;  // the call was one that waits: a blocking socket, without the flag that forbids waiting
};

// The errno the transfer reports, 0 for a transfer that reports its count; updates what is noted about the socket.
[[nodiscard]] int ReportTransfer(SocketNote *note, const TransferEnd &end);

// True for a socket whose pending error is looked at before a receive: an established stream to a secure address
// that has not failed yet. lwIP hands out the bytes that arrived before a failure first; such a socket reports the
// failure at once.
[[nodiscard]] bool ChecksPendingError(const SocketNote &note);

// The errno a receive reports for the error that was pending on such a socket before it (0: none, the receive goes
// on), without reading: a connection given up is ETIMEDOUT, any other error is itself. Updates what is noted.
[[nodiscard]] int ReportPendingError(SocketNote *note, int pendingError);

}  // namespace xodk::network::socket_api
