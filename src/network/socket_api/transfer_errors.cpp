// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The error a socket's send or receive reports (transfer_errors.h). lwIP reports a time-out that ran out as
// EWOULDBLOCK, a reset to the one call that meets it first and ENOTCONN to those after it, and a connection it gave up
// (a segment sent again as often as it sends one) as ECONNABORTED, again once.

#include "network/socket_api/transfer_errors.h"

#include <cerrno>

namespace xodk::network::socket_api {

bool ChecksPendingError(const SocketNote &note)
{
    return note.isStream && note.isCarried && note.wasEstablished && note.failure == StreamFailure::NONE;
}

int ReportPendingError(SocketNote *note, int pendingError)
{
    if (pendingError == 0)
        return 0;
    if (pendingError == ECONNABORTED) {
        note->failure = StreamFailure::TIMED_OUT;
        return ETIMEDOUT;
    }
    if (pendingError == ECONNRESET)
        note->failure = StreamFailure::RESET;
    return pendingError;
}

int ReportTransfer(SocketNote *note, const TransferEnd &end)
{
    // A stream that timed out stays timed out, whatever lwIP still holds of it: its later receives report no bytes,
    // and its sends, which lwIP ends as not connected, the time-out.
    if (note->failure == StreamFailure::TIMED_OUT && (end.count <= 0 || end.kind == TransferKind::RECEIVE))
        return ETIMEDOUT;
    if (end.count >= 0) {
        if (note->isStream && end.count > 0)
            note->wasEstablished = true;
        return 0;
    }
    switch (end.error) {
    case ECONNRESET:
        note->failure = StreamFailure::RESET;
        return ECONNRESET;
    case ECONNABORTED:
        if (!note->isCarried || !note->wasEstablished)
            return ECONNABORTED;
        note->failure = StreamFailure::TIMED_OUT;
        return ETIMEDOUT;
    case ENOTCONN:
        return end.kind == TransferKind::SEND && note->failure == StreamFailure::RESET ? ECONNRESET : ENOTCONN;
    case EWOULDBLOCK: {
        bool timesOut = end.waited && note->isCarried && (end.kind == TransferKind::RECEIVE || note->isStream);
        return timesOut ? ETIMEDOUT : EWOULDBLOCK;
    }
    default:
        break;
    }
    return end.error;
}

}  // namespace xodk::network::socket_api
