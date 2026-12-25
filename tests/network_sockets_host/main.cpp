// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The error a socket's send or receive reports (src/network/socket_api/transfer_errors.h), on the build machine: what
// every socket reports as POSIX has it, and what a socket connected to another console's secure address reports as
// the console's own network stack does. Each check prints "network_sockets_host: PASS name" or "network_sockets_host:
// FAIL name: why"; the exit status is the number of failures.

#include "network/socket_api/transfer_errors.h"

#include <cerrno>
#include <cstdio>

namespace socket_api = xodk::network::socket_api;

namespace {

using socket_api::SocketNote;
using socket_api::StreamFailure;
using socket_api::TransferEnd;
using socket_api::TransferKind;

int failures = 0;

void Check(const char *name, int got, int wanted)
{
    if (got == wanted) {
        std::printf("network_sockets_host: PASS %s (%d)\n", name, got);
        return;
    }
    failures++;
    std::printf("network_sockets_host: FAIL %s: got %d, wanted %d\n", name, got, wanted);
}

// A transfer that lwIP ended with an error.
TransferEnd Failed(TransferKind kind, int error, bool waited = false)
{
    return TransferEnd{.kind = kind, .count = -1, .error = error, .waited = waited};
}

TransferEnd Transferred(TransferKind kind, long count)
{
    return TransferEnd{.kind = kind, .count = count};
}

// A socket connected to an ordinary address answers as POSIX has it: a time-out that runs out would block, and a
// connection lwIP gave up is aborted.
void TestOrdinarySocket()
{
    SocketNote stream{.isStream = true, .wasEstablished = true};
    Check("a waiting send whose time-out runs out would block", ReportTransfer(&stream, Failed(TransferKind::SEND, EWOULDBLOCK, true)), EWOULDBLOCK);
    Check("a waiting receive whose time-out runs out would block", ReportTransfer(&stream, Failed(TransferKind::RECEIVE, EWOULDBLOCK, true)),
          EWOULDBLOCK);
    Check("a send that does not wait would block", ReportTransfer(&stream, Failed(TransferKind::SEND, EWOULDBLOCK)), EWOULDBLOCK);
    Check("a transfer reports its count", ReportTransfer(&stream, Transferred(TransferKind::SEND, 100)), 0);
    Check("a connection given up is aborted", ReportTransfer(&stream, Failed(TransferKind::SEND, ECONNABORTED)), ECONNABORTED);
    Check("and its next send is not connected", ReportTransfer(&stream, Failed(TransferKind::SEND, ENOTCONN)), ENOTCONN);
    Check("its receive ends as a closed stream", ReportTransfer(&stream, Transferred(TransferKind::RECEIVE, 0)), 0);
    SocketNote datagram{};
    Check("a datagram socket's waiting receive would block", ReportTransfer(&datagram, Failed(TransferKind::RECEIVE, EWOULDBLOCK, true)),
          EWOULDBLOCK);
    Check("any other error is lwIP's", ReportTransfer(&datagram, Failed(TransferKind::SEND, EHOSTUNREACH)), EHOSTUNREACH);
}

// Every send on a stream the other end reset is reset, on any socket; a receive after the first is lwIP's.
void TestReset()
{
    SocketNote stream{.isStream = true, .wasEstablished = true};
    Check("a send that meets the reset", ReportTransfer(&stream, Failed(TransferKind::SEND, ECONNRESET)), ECONNRESET);
    Check("the next send is reset as well", ReportTransfer(&stream, Failed(TransferKind::SEND, ENOTCONN)), ECONNRESET);
    Check("and the one after it", ReportTransfer(&stream, Failed(TransferKind::SEND, ENOTCONN)), ECONNRESET);
    Check("a receive after the reset is not connected", ReportTransfer(&stream, Failed(TransferKind::RECEIVE, ENOTCONN)), ENOTCONN);
    SocketNote met{.isStream = true, .isCarried = true, .wasEstablished = true};
    Check("a receive that meets the reset", ReportTransfer(&met, Failed(TransferKind::RECEIVE, ECONNRESET)), ECONNRESET);
    Check("the send after it is reset", ReportTransfer(&met, Failed(TransferKind::SEND, ENOTCONN)), ECONNRESET);
    SocketNote never{.isStream = true, .isCarried = true};
    Check("a send on a stream whose connect was refused is not connected", ReportTransfer(&never, Failed(TransferKind::SEND, ENOTCONN)), ENOTCONN);
    Check("and so is its receive", ReportTransfer(&never, Failed(TransferKind::RECEIVE, ENOTCONN)), ENOTCONN);
}

// A socket connected to a secure address: a waiting transfer whose time-out runs out is timed out and leaves the
// socket usable.
void TestCarriedTimeout()
{
    SocketNote stream{.isStream = true, .isCarried = true, .wasEstablished = true};
    Check("a waiting receive whose time-out runs out is timed out", ReportTransfer(&stream, Failed(TransferKind::RECEIVE, EWOULDBLOCK, true)),
          ETIMEDOUT);
    Check("the next receive reports its bytes", ReportTransfer(&stream, Transferred(TransferKind::RECEIVE, 12)), 0);
    Check("a waiting send whose time-out runs out is timed out", ReportTransfer(&stream, Failed(TransferKind::SEND, EWOULDBLOCK, true)), ETIMEDOUT);
    Check("the next send reports its bytes", ReportTransfer(&stream, Transferred(TransferKind::SEND, 12)), 0);
    Check("no failure is noted", static_cast<int>(stream.failure), static_cast<int>(StreamFailure::NONE));
    Check("a receive that does not wait would block", ReportTransfer(&stream, Failed(TransferKind::RECEIVE, EWOULDBLOCK)), EWOULDBLOCK);
    Check("a send that does not wait would block", ReportTransfer(&stream, Failed(TransferKind::SEND, EWOULDBLOCK)), EWOULDBLOCK);
    Check("the end of the stream is no error", ReportTransfer(&stream, Transferred(TransferKind::RECEIVE, 0)), 0);
    SocketNote datagram{.isCarried = true};
    Check("a datagram socket's waiting receive is timed out", ReportTransfer(&datagram, Failed(TransferKind::RECEIVE, EWOULDBLOCK, true)), ETIMEDOUT);
    Check("a datagram socket's send that finds no room would block", ReportTransfer(&datagram, Failed(TransferKind::SEND, EWOULDBLOCK, true)),
          EWOULDBLOCK);
}

// A stream to a secure address that gave up sending a segment again: timed out, at every later send and receive.
void TestCarriedRetransmissionLimit()
{
    SocketNote stream{.isStream = true, .isCarried = true};
    Check("a first send makes the stream established", ReportTransfer(&stream, Transferred(TransferKind::SEND, 8)), 0);
    Check("the send that meets the given-up connection is timed out", ReportTransfer(&stream, Failed(TransferKind::SEND, ECONNABORTED)), ETIMEDOUT);
    Check("the next send is timed out", ReportTransfer(&stream, Failed(TransferKind::SEND, ENOTCONN)), ETIMEDOUT);
    Check("a receive lwIP ends as a closed stream is timed out", ReportTransfer(&stream, Transferred(TransferKind::RECEIVE, 0)), ETIMEDOUT);
    Check("a receive lwIP ends as not connected is timed out", ReportTransfer(&stream, Failed(TransferKind::RECEIVE, ENOTCONN)), ETIMEDOUT);
    Check("and a send that does not wait", ReportTransfer(&stream, Failed(TransferKind::SEND, ENOTCONN)), ETIMEDOUT);
    SocketNote met{.isStream = true, .isCarried = true, .wasEstablished = true};
    Check("a receive that meets the given-up connection is timed out", ReportTransfer(&met, Failed(TransferKind::RECEIVE, ECONNABORTED)), ETIMEDOUT);
    Check("the send after it is timed out", ReportTransfer(&met, Failed(TransferKind::SEND, ENOTCONN)), ETIMEDOUT);
    SocketNote connecting{.isStream = true, .isCarried = true};
    Check("a stream that was never established is aborted, not timed out", ReportTransfer(&connecting, Failed(TransferKind::SEND, ECONNABORTED)),
          ECONNABORTED);
    Check("and its later sends are not connected", ReportTransfer(&connecting, Failed(TransferKind::SEND, ENOTCONN)), ENOTCONN);
}

// A failure that is pending on an established stream to a secure address is reported by the next receive at once,
// before any bytes that arrived ahead of it; a stream that timed out hands out nothing more.
void TestPendingError()
{
    SocketNote stream{.isStream = true, .isCarried = true, .wasEstablished = true};
    Check("an established stream to a secure address has its pending error looked at", socket_api::ChecksPendingError(stream), 1);
    Check("no pending error lets the receive go on", socket_api::ReportPendingError(&stream, 0), 0);
    Check("a connection given up is timed out before anything is read", socket_api::ReportPendingError(&stream, ECONNABORTED), ETIMEDOUT);
    Check("the failure is noted", static_cast<int>(stream.failure), static_cast<int>(StreamFailure::TIMED_OUT));
    Check("from then on the pending error is not asked for", socket_api::ChecksPendingError(stream), 0);
    Check("bytes lwIP still hands out are not passed on", ReportTransfer(&stream, Transferred(TransferKind::RECEIVE, 12)), ETIMEDOUT);
    Check("and a send is timed out", ReportTransfer(&stream, Failed(TransferKind::SEND, ENOTCONN)), ETIMEDOUT);
    SocketNote reset{.isStream = true, .isCarried = true, .wasEstablished = true};
    Check("a pending reset is the reset", socket_api::ReportPendingError(&reset, ECONNRESET), ECONNRESET);
    Check("after which every send is reset", ReportTransfer(&reset, Failed(TransferKind::SEND, ENOTCONN)), ECONNRESET);
    SocketNote ordinary{.isStream = true, .wasEstablished = true};
    SocketNote connecting{.isStream = true, .isCarried = true};
    SocketNote datagram{.isCarried = true};
    Check("an ordinary stream's pending error is left to lwIP", socket_api::ChecksPendingError(ordinary), 0);
    Check("so is a stream that is not established", socket_api::ChecksPendingError(connecting), 0);
    Check("and a datagram socket's", socket_api::ChecksPendingError(datagram), 0);
}

}  // namespace

int main()
{
    TestOrdinarySocket();
    TestReset();
    TestCarriedTimeout();
    TestCarriedRetransmissionLimit();
    TestPendingError();
    std::printf("network_sockets_host: done, %d failed\n", failures);
    return failures;
}
