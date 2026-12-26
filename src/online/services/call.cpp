// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// One request to an online service and its reply (online/services/services.h): a connection of its own carries the
// request's head and body, the reply's head is collected until its empty line and its body goes into the caller's
// buffer, and the connection is closed once the reply is whole. A reply is whole when its Content-Length has arrived,
// or without one when the service closed the connection; a body longer than the caller's buffer is cut at the
// buffer's size, and the reply counts as whole once the buffer is full. A call that has no whole reply 30 s after its start has
// timed out. Also the delay a service sets between requests of one kind.

#include "online/services/services.h"

#include <algorithm>

namespace xodk::online::services {

const char *DescribeCallResult(CallResult result)
{
    switch (result) {
    case CallResult::IDLE:
        return "no request";
    case CallResult::RUNNING:
        return "waiting for the reply";
    case CallResult::COMPLETE:
        return "replied";
    case CallResult::INVALID_REQUEST:
        return "invalid request";
    case CallResult::SERVICE_UNAVAILABLE:
        return "the service is not available to this sign-in";
    case CallResult::TOO_MANY_CALLS:
        return "too many requests under way";
    case CallResult::LINK_DOWN:
        return "the association ended";
    case CallResult::CONNECTION_REFUSED:
        return "the service refused the connection";
    case CallResult::CONNECTION_RESET:
        return "the service reset the connection";
    case CallResult::CONNECTION_CLOSED:
        return "the service closed the connection before the reply was whole";
    case CallResult::CONNECTION_TIMED_OUT:
        return "the connection to the service timed out";
    case CallResult::TIMED_OUT:
        return "the service did not reply in time";
    case CallResult::REPLY_TOO_LARGE:
        return "the reply is larger than its buffer";
    case CallResult::MALFORMED_REPLY:
        return "the reply is not HTTP";
    case CallResult::CANCELLED:
        return "cancelled";
    }
    return "unknown";
}

// --- A call

CallResult Call::Start(PacketLink *link, const CallTarget &target, const CallSettings &settings, std::span<const std::byte> body,
                       std::span<std::byte> buffer, Milliseconds now)
{
    connection.Abort();
    replyHeadCount = 0;
    hasReplyHead = false;
    replyHead = ReplyHead{};
    replyBuffer = buffer;
    replyBodyBytes = 0;
    isReplyCut = false;
    size_t headBytes = 0;
    if (!BuildRequestHead(target.serviceId, target.path, body.size(), requestHead, &headBytes)) {
        result = CallResult::INVALID_REQUEST;
        return result;
    }
    ConnectionSettings connectionSettings;
    connectionSettings.localPort = settings.localPort;
    connectionSettings.remotePort = target.port;
    connectionSettings.initialSequenceNumber = settings.initialSequenceNumber;
    connection.Open(link, connectionSettings, std::span(requestHead).first(headBytes), body, now);
    deadline = now + CALL_TIMEOUT;
    result = connection.GetState() == ConnectionState::LINK_DOWN ? CallResult::LINK_DOWN : CallResult::RUNNING;
    return result;
}

// Ends the call: a whole reply closes the connection in order, anything else resets it.
void Call::Finish(CallResult ended, Milliseconds now)
{
    result = ended;
    if (ended == CallResult::COMPLETE) {
        connection.Close(now);
        closeDeadline = now + CLOSE_TIMEOUT;
        return;
    }
    connection.Abort();
}

// Bytes of the reply's body: as many as the buffer still has room for; the rest is dropped.
void Call::TakeBody(std::span<const std::byte> bytes)
{
    size_t limit = replyHead.hasContentLength ? std::min(replyHead.contentLength, replyBuffer.size()) : replyBuffer.size();
    size_t taken = std::min(bytes.size(), limit - replyBodyBytes);
    std::copy_n(bytes.begin(), taken, replyBuffer.begin() + replyBodyBytes);
    replyBodyBytes += taken;
    if (taken < bytes.size() && replyBodyBytes == replyBuffer.size())
        isReplyCut = true;
}

void Call::TakeReceived(std::span<const std::byte> received, Milliseconds now)
{
    if (hasReplyHead) {
        TakeBody(received);
    } else {
        size_t taken = std::min(received.size(), replyHeadBytes.size() - replyHeadCount);
        std::copy_n(received.begin(), taken, replyHeadBytes.begin() + replyHeadCount);
        replyHeadCount += taken;
        HeadState parsed = ParseReplyHead(std::span(replyHeadBytes).first(replyHeadCount), &replyHead);
        if (parsed == HeadState::MALFORMED)
            result = CallResult::MALFORMED_REPLY;
        else if (parsed == HeadState::INCOMPLETE && taken < received.size())
            result = CallResult::REPLY_TOO_LARGE;
        else if (parsed == HeadState::COMPLETE) {
            hasReplyHead = true;
            isReplyCut = replyHead.hasContentLength && replyHead.contentLength > replyBuffer.size();
            // What the head's buffer holds past the head is the body's start, and what did not fit it follows.
            TakeBody(std::span(replyHeadBytes).subspan(replyHead.headBytes, replyHeadCount - replyHead.headBytes));
            TakeBody(received.subspan(taken));
        }
    }
    if (result != CallResult::RUNNING)
        Finish(result, now);
}

// Ends the call when the connection has ended or the reply is whole.
void Call::CheckComplete(Milliseconds now)
{
    switch (connection.GetState()) {
    case ConnectionState::REFUSED:
        Finish(CallResult::CONNECTION_REFUSED, now);
        return;
    case ConnectionState::RESET:
        Finish(CallResult::CONNECTION_RESET, now);
        return;
    case ConnectionState::LINK_DOWN:
        Finish(CallResult::LINK_DOWN, now);
        return;
    case ConnectionState::TIMED_OUT:
        Finish(CallResult::CONNECTION_TIMED_OUT, now);
        return;
    default:
        break;
    }
    bool whole = hasReplyHead && replyHead.hasContentLength && replyBodyBytes >= std::min(replyHead.contentLength, replyBuffer.size());
    // A body that outgrew its buffer has ended as far as the caller is concerned.
    whole = whole || (hasReplyHead && isReplyCut && replyBodyBytes == replyBuffer.size());
    if (whole || (connection.IsPeerClosed() && hasReplyHead && !replyHead.hasContentLength))
        Finish(CallResult::COMPLETE, now);
    else if (connection.IsPeerClosed())
        Finish(CallResult::CONNECTION_CLOSED, now);
}

bool Call::HandlePacket(const gateway::PacketContent &content, Milliseconds now)
{
    if (!connection.IsOwnSegment(content))
        return false;
    std::span<const std::byte> received;
    connection.HandleSegment(content, now, &received);
    if (result == CallResult::RUNNING && !received.empty())
        TakeReceived(received, now);
    if (result == CallResult::RUNNING)
        CheckComplete(now);
    return true;
}

CallResult Call::Update(Milliseconds now)
{
    connection.Update(now);
    if (result == CallResult::RUNNING) {
        CheckComplete(now);
        if (result == CallResult::RUNNING && now >= deadline)
            Finish(CallResult::TIMED_OUT, now);
    } else if (connection.IsActive() && now >= closeDeadline) {
        connection.Abort();
    }
    return result;
}

void Call::Cancel()
{
    if (result == CallResult::RUNNING)
        result = CallResult::CANCELLED;
    connection.Abort();
}

CallResult Call::GetResult() const
{
    return result;
}

bool Call::IsIdle() const
{
    return !connection.IsActive();
}

const ReplyHead &Call::GetReplyHead() const
{
    return replyHead;
}

std::span<const std::byte> Call::GetReplyBody() const
{
    return result == CallResult::COMPLETE ? replyBuffer.first(replyBodyBytes) : std::span<const std::byte>{};
}

uint32_t Call::GetCode(uint32_t failureCode) const
{
    if (result == CallResult::TIMED_OUT)
        return CODE_TIMED_OUT;
    if (result == CallResult::CONNECTION_TIMED_OUT)
        return CODE_CONNECTION_TIMED_OUT;
    if (result != CallResult::COMPLETE)
        return failureCode;
    if (replyHead.hasServiceCode)
        return replyHead.serviceCode;
    return replyHead.status >= 400 ? CODE_SERVER_ERROR : 0;
}

bool Call::IsReplyCut() const
{
    return result == CallResult::COMPLETE && isReplyCut;
}

const Connection &Call::GetConnection() const
{
    return connection;
}

uint16_t Call::GetActivePort() const
{
    return connection.IsActive() ? connection.GetLocalPort() : 0;
}

// --- Throttling

Throttle::Throttle(uint32_t initialFlags) : flags(initialFlags) {}

// Without a request before or without a delay every request starts; else what is left of the delay decides, and the
// flags say what a request inside it gets: failure before cancelling the previous request before waiting.
ThrottleDecision Throttle::Admit(Milliseconds now)
{
    ThrottleDecision decision;
    bool delays = (flags & THROTTLE_FLAG_DELAY) != 0;
    Milliseconds remaining{0};
    if (hasPrevious && delay.count() != 0)
        remaining = previousStart + delay + (delays ? previousWait : Milliseconds{0}) - now;
    if (remaining.count() > 0) {
        if ((flags & THROTTLE_FLAG_FAIL) != 0)
            decision.admission = Admission::FAIL;
        else if ((flags & THROTTLE_FLAG_CANCEL_PREVIOUS) != 0)
            decision.admission = Admission::WAIT_AND_CANCEL;
        else if (delays)
            decision.admission = Admission::WAIT;
    }
    if (decision.admission != Admission::START)
        decision.wait = remaining;
    if (decision.admission == Admission::FAIL && !delays)
        return decision;
    hasPrevious = true;
    previousStart = now;
    previousWait = decision.wait;
    return decision;
}

void Throttle::TakeReply(const ReplyHead &head)
{
    if (head.hasDelay)
        delay = Milliseconds(head.delayMilliseconds);
    if (head.hasDelayFlags)
        flags = head.delayFlags;
}

uint32_t Throttle::GetFlags() const
{
    return flags;
}

Milliseconds Throttle::GetDelay() const
{
    return delay;
}

}  // namespace xodk::online::services
