// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The statistics service's client over a sign-in (online/statistics/statistics.h): one request at a time, built into
// the caller's buffer and answered with status 200 or with a failure. The service's delay between requests of one
// kind makes a new request wait, and a request of the same kind that still waits is dropped for it. A read's and an
// enumeration's reply is checked whole before the request counts as done.

#include "online/statistics/statistics.h"

#include <algorithm>

namespace xodk::online::statistics {

namespace {

constexpr uint32_t HTTP_STATUS_OK = 200;

// The throttle flags each kind of request starts with: a new request cancels the one before it, and a flag that only
// debug builds of the service's own client act on.
constexpr uint32_t THROTTLE_FLAGS = services::THROTTLE_FLAG_CANCEL_PREVIOUS | 0x08;

uint32_t GetStepCode(ReplyStep step)
{
    switch (step) {
    case ReplyStep::TRUNCATED:
        return CODE_SERVER_ERROR;
    case ReplyStep::MISMATCHED:
        return CODE_INTERNAL_ERROR;
    case ReplyStep::EXCESSIVE:
        return CODE_FAILED;
    default:
        return 0;
    }
}

}  // namespace

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::IDLE:
        return "no request";
    case Result::RUNNING:
        return "waiting for the statistics service";
    case Result::DONE:
        return "the statistics service answered";
    case Result::NOT_SIGNED_IN:
        return "not signed in";
    case Result::SERVICE_UNAVAILABLE:
        return "the statistics service is not available to this sign-in";
    case Result::BUSY:
        return "a statistics request is under way";
    case Result::INVALID_REQUEST:
        return "the statistics request cannot be sent";
    case Result::REQUEST_TOO_LARGE:
        return "the request or its reply does not fit its buffer";
    case Result::THROTTLED:
        return "the statistics service forbids a request so soon";
    case Result::REQUEST_FAILED:
        return "the statistics request failed";
    case Result::SERVICE_FAILED:
        return "the statistics service answered with a failure";
    case Result::REPLY_REFUSED:
        return "the statistics service's reply does not answer the request";
    }
    return "unknown";
}

Statistics::Statistics(logon::Logon *logon, services::ServiceTransport *transport, std::span<std::byte> requestBuffer)
    : logon(logon), transport(transport), requestBuffer(requestBuffer),
      throttles{services::Throttle(THROTTLE_FLAGS), services::Throttle(THROTTLE_FLAGS), services::Throttle(THROTTLE_FLAGS),
                services::Throttle(THROTTLE_FLAGS)}
{}

Statistics::~Statistics()
{
    transport->Release(&call);
}

services::Throttle &Statistics::GetThrottle(Request kind)
{
    return throttles[static_cast<size_t>(kind) - static_cast<size_t>(Request::WRITE)];
}

// --- Starting a request

Result Statistics::Refuse(Result reason, uint32_t failureCode)
{
    request = Request::NONE;
    result = reason;
    code = failureCode;
    return reason;
}

Result Statistics::RefuseBuild(BuildResult built)
{
    switch (built) {
    case BuildResult::BUFFER_TOO_SMALL:
        return Refuse(Result::REQUEST_TOO_LARGE, CODE_FAILED);
    default:
        return Refuse(Result::INVALID_REQUEST, CODE_FAILED);
    }
}

// True when a request of this kind may be built now: the sign-in is established, and nothing is under way but a
// request of the same kind that still waits for the service's delay.
bool Statistics::Prepare(Request kind)
{
    if (result == Result::RUNNING && (isCallStarted || request != kind))
        return false;
    if (logon->GetResult() != logon::Result::ESTABLISHED || !logon->HasAssociation()) {
        static_cast<void>(Refuse(Result::NOT_SIGNED_IN, CODE_FAILED));
        return false;
    }
    return true;
}

Result Statistics::Begin(Request kind, std::string_view path, size_t requestBytes, std::span<std::byte> replyBuffer, Milliseconds now)
{
    services::ThrottleDecision decision = GetThrottle(kind).Admit(now);
    if (decision.admission == services::Admission::FAIL)
        return Refuse(Result::THROTTLED, services::CODE_THROTTLED);
    request = kind;
    requestPath = path;
    requestSize = requestBytes;
    replyTarget = replyBuffer;
    code = 0;
    result = Result::RUNNING;
    isCallStarted = false;
    startAt = now + decision.wait;
    if (startAt <= now)
        SendRequest(now);
    return result;
}

void Statistics::SendRequest(Milliseconds now)
{
    isCallStarted = true;
    services::CallResult started =
        transport->StartCall(&call, logon::SERVICE_STATISTICS, requestPath, requestBuffer.first(requestSize), replyTarget, now);
    if (started == services::CallResult::RUNNING)
        return;
    result = started == services::CallResult::SERVICE_UNAVAILABLE ? Result::SERVICE_UNAVAILABLE : Result::REQUEST_FAILED;
    code = CODE_FAILED;
}

Result Statistics::StartWrite(std::span<const WriteEntry> entries, Milliseconds now)
{
    if (!Prepare(Request::WRITE))
        return result == Result::RUNNING ? Result::BUSY : result;
    size_t size = 0;
    BuildResult built = BuildWriteMessage(logon->GetTitleIdentity().titleId, entries, requestBuffer, &size);
    if (built != BuildResult::SUCCESS)
        return RefuseBuild(built);
    return Begin(Request::WRITE, WRITE_PATH, size, smallReply, now);
}

Result Statistics::BeginWrite()
{
    if (!Prepare(Request::WRITE))
        return result == Result::RUNNING ? Result::BUSY : result;
    builtWriteBytes = 0;
    return Result::IDLE;
}

Result Statistics::AddWriteEntry(const WriteEntry &entry)
{
    size_t size = 0;
    BuildResult built =
        BuildWriteMessage(logon->GetTitleIdentity().titleId, std::span(&entry, 1), requestBuffer.subspan(builtWriteBytes), &size);
    if (built != BuildResult::SUCCESS)
        return RefuseBuild(built);
    builtWriteBytes += size;
    return Result::IDLE;
}

Result Statistics::SendWrite(Milliseconds now)
{
    return Begin(Request::WRITE, WRITE_PATH, builtWriteBytes, smallReply, now);
}

Result Statistics::StartRead(std::span<const ReadEntry> entries, std::span<std::byte> replyBuffer, Milliseconds now)
{
    if (!Prepare(Request::READ))
        return result == Result::RUNNING ? Result::BUSY : result;
    size_t size = 0;
    BuildResult built = BuildReadMessage(logon->GetTitleIdentity().titleId, entries, requestBuffer, &size);
    if (built != BuildResult::SUCCESS)
        return RefuseBuild(built);
    readEntries = entries;
    return Begin(Request::READ, READ_PATH, size, replyBuffer, now);
}

Result Statistics::StartEnumerate(uint32_t leaderboardId, const PageStart &start, uint32_t pageSize, std::span<const uint16_t> statIds,
                                  std::span<std::byte> replyBuffer, Milliseconds now)
{
    if (!Prepare(Request::ENUMERATE))
        return result == Result::RUNNING ? Result::BUSY : result;
    size_t size = 0;
    BuildResult built = BuildEnumerateMessage(logon->GetTitleIdentity().titleId, leaderboardId, start, pageSize, statIds, requestBuffer, &size);
    if (built != BuildResult::SUCCESS)
        return RefuseBuild(built);
    enumeratePageSize = pageSize;
    enumerateStatCount = statIds.size();
    return Begin(Request::ENUMERATE, ENUMERATE_PATH, size, replyBuffer, now);
}

Result Statistics::StartReset(uint64_t userId, uint32_t leaderboardId, Milliseconds now)
{
    if (!Prepare(Request::RESET))
        return result == Result::RUNNING ? Result::BUSY : result;
    if (requestBuffer.size() < RESET_MESSAGE_BYTES)
        return Refuse(Result::REQUEST_TOO_LARGE, CODE_FAILED);
    BuildResetMessage(logon->GetTitleIdentity().titleId, userId, leaderboardId, requestBuffer);
    return Begin(Request::RESET, RESET_PATH, RESET_MESSAGE_BYTES, std::span(smallReply).first(RESET_REPLY_BYTES), now);
}

// --- The reply

// Walks a read's reply to its end: 0, or the code of the first fault.
uint32_t Statistics::CheckReadReply() const
{
    ReadReplyReader reader(call.GetReplyBody(), readEntries);
    size_t index = 0;
    Stat stat;
    ReplyStep step = reader.NextEntry(&index);
    while (step == ReplyStep::ITEM) {
        step = reader.NextStat(&stat);
        while (step == ReplyStep::ITEM)
            step = reader.NextStat(&stat);
        if (step == ReplyStep::END)
            step = reader.NextEntry(&index);
    }
    return GetStepCode(step);
}

uint32_t Statistics::CheckEnumerateReply() const
{
    EnumerateReplyReader reader(call.GetReplyBody(), enumeratePageSize, enumerateStatCount);
    uint32_t boardSize = 0;
    uint32_t entryCount = 0;
    uint32_t statsPerEntry = 0;
    BoardEntry entry;
    Stat stat;
    ReplyStep step = reader.ReadHead(&boardSize, &entryCount, &statsPerEntry);
    if (step == ReplyStep::ITEM)
        step = reader.NextEntry(&entry);
    while (step == ReplyStep::ITEM) {
        step = reader.NextStat(&stat);
        while (step == ReplyStep::ITEM)
            step = reader.NextStat(&stat);
        if (step == ReplyStep::END)
            step = reader.NextEntry(&entry);
    }
    return GetStepCode(step);
}

// The reply's own code is the request's result, a failure or not; without one only status 200 is an answer.
void Statistics::TakeReply()
{
    const services::ReplyHead &head = call.GetReplyHead();
    GetThrottle(request).TakeReply(head);
    if (head.hasServiceCode && static_cast<int32_t>(head.serviceCode) < 0) {
        code = head.serviceCode;
        result = Result::SERVICE_FAILED;
        return;
    }
    if (head.status != HTTP_STATUS_OK) {
        code = CODE_SERVER_ERROR;
        result = Result::SERVICE_FAILED;
        return;
    }
    // With the code that offers an attachment the body is first read as an attachment reply, whatever was asked.
    uint32_t fault = 0;
    if (head.hasServiceCode && head.serviceCode == CODE_CAN_UPLOAD_ATTACHMENT)
        fault = CheckAttachmentReply(call.GetReplyBody());
    if (fault == 0 && request == Request::READ)
        fault = CheckReadReply();
    else if (fault == 0 && request == Request::ENUMERATE)
        fault = CheckEnumerateReply();
    if (fault != 0) {
        code = fault;
        result = Result::REPLY_REFUSED;
        return;
    }
    code = head.hasServiceCode ? head.serviceCode : 0;
    result = Result::DONE;
}

Result Statistics::Update(Milliseconds now)
{
    if (result != Result::RUNNING)
        return result;
    if (!isCallStarted) {
        if (now >= startAt)
            SendRequest(now);
        return result;
    }
    services::CallResult ended = call.GetResult();
    if (ended == services::CallResult::RUNNING)
        return result;
    if (ended == services::CallResult::COMPLETE) {
        TakeReply();
        return result;
    }
    code = call.GetCode(CODE_FAILED);
    result = Result::REQUEST_FAILED;
    return result;
}

void Statistics::Cancel()
{
    transport->Release(&call);
    if (result == Result::RUNNING)
        result = Result::IDLE;
    request = Request::NONE;
}

Result Statistics::GetResult() const
{
    return result;
}

Request Statistics::GetRequest() const
{
    return request;
}

uint32_t Statistics::GetCode() const
{
    return code;
}

services::CallResult Statistics::GetCallResult() const
{
    return call.GetResult();
}

const services::Call &Statistics::GetCall() const
{
    return call;
}

ReadReplyReader Statistics::GetReadResults() const
{
    if (result != Result::DONE || request != Request::READ)
        return ReadReplyReader({}, {});
    return ReadReplyReader(call.GetReplyBody(), readEntries);
}

EnumerateReplyReader Statistics::GetEnumerateResults() const
{
    if (result != Result::DONE || request != Request::ENUMERATE)
        return EnumerateReplyReader({}, 0, 0);
    return EnumerateReplyReader(call.GetReplyBody(), enumeratePageSize, enumerateStatCount);
}

}  // namespace xodk::online::statistics
