// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The matchmaking service's client over a sign-in (online/matchmaking/matchmaking.h): one request at a time, built
// into the caller's buffer, held back by the delay the service set for its kind, and answered with status 200 or with
// a failure. The ids of the last four sessions a create's or an update's reply named are kept, and only those can be
// updated or deleted. The NAT type a create and a search name is the sign-in's (open while it is not decided).

#include "online/matchmaking/matchmaking.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::matchmaking {

namespace {

constexpr uint32_t HTTP_STATUS_OK = 200;

// The throttle flags each kind of request starts with: the delay flag and one that only debug builds of the
// service's own client act on.
constexpr uint32_t THROTTLE_FLAGS = services::THROTTLE_FLAG_DELAY | 0x08;

// The NAT type as requests name it.
uint8_t GetNATNumber(logon::NATType type)
{
    switch (type) {
    case logon::NATType::OPEN:
        return 1;
    case logon::NATType::MODERATE:
        return 2;
    case logon::NATType::STRICT:
        return 3;
    case logon::NATType::UNKNOWN:
        break;
    }
    return 1;
}

uint32_t GetBuildCode(BuildResult built)
{
    switch (built) {
    case BuildResult::INVALID_DATA_TYPE:
        return CODE_INVALID_DATA_TYPE;
    case BuildResult::STRING_TOO_LONG:
        return CODE_STRING_TOO_LONG;
    case BuildResult::BLOB_TOO_LONG:
        return CODE_BLOB_TOO_LONG;
    default:
        return logon::CODE_FAILED;
    }
}

}  // namespace

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::IDLE:
        return "no request";
    case Result::RUNNING:
        return "waiting for the matchmaking service";
    case Result::DONE:
        return "the matchmaking service answered";
    case Result::NOT_SIGNED_IN:
        return "not signed in";
    case Result::SERVICE_UNAVAILABLE:
        return "the matchmaking service is not available to this sign-in";
    case Result::BUSY:
        return "a matchmaking request is under way";
    case Result::INVALID_ATTRIBUTE:
        return "an attribute cannot be sent";
    case Result::REQUEST_TOO_LARGE:
        return "the request or its reply does not fit its buffer";
    case Result::UNKNOWN_SESSION:
        return "not a session this console advertises";
    case Result::THROTTLED:
        return "the matchmaking service forbids a request so soon";
    case Result::REQUEST_FAILED:
        return "the matchmaking request failed";
    case Result::SERVICE_FAILED:
        return "the matchmaking service answered with a failure";
    case Result::REPLY_REFUSED:
        return "the matchmaking service's reply is too short";
    }
    return "unknown";
}

Matchmaking::Matchmaking(logon::Logon *logon, services::ServiceTransport *transport, std::span<std::byte> requestBuffer)
    : logon(logon), transport(transport), requestBuffer(requestBuffer), hostThrottle(THROTTLE_FLAGS), searchThrottle(THROTTLE_FLAGS),
      deleteThrottle(THROTTLE_FLAGS)
{}

Matchmaking::~Matchmaking()
{
    transport->Release(&call);
}

// --- Starting a request

// A request that does not start: its reason and code are kept, and a request under way goes on.
Result Matchmaking::Refuse(Result reason, uint32_t failureCode)
{
    if (reason == Result::BUSY)
        return reason;
    request = Request::NONE;
    result = reason;
    code = failureCode;
    return reason;
}

// What every request names of the console: its address and its NAT type. False, with the reason as the result, when
// the sign-in cannot give them.
bool Matchmaking::PrepareAddress(ConsoleAddress *address, uint8_t *natType)
{
    if (result == Result::RUNNING) {
        static_cast<void>(Refuse(Result::BUSY, 0));
        return false;
    }
    if (logon->GetResult() != logon::Result::ESTABLISHED || !logon->HasAssociation()) {
        static_cast<void>(Refuse(Result::NOT_SIGNED_IN, logon::CODE_FAILED));
        return false;
    }
    *natType = GetNATNumber(logon->GetNATType());
    *address = presence::MakeConsoleAddress(logon->GetLocalAddress(), logon->GetConsoleDescription(), logon->GetEthernetAddress());
    return true;
}

// Starts the request built in the request buffer, now or when the service's delay for its kind has passed.
Result Matchmaking::Begin(Request kind, services::Throttle *throttle, std::string_view path, size_t requestBytes, std::span<std::byte> replyBuffer,
                          Milliseconds now)
{
    services::ThrottleDecision decision = throttle->Admit(now);
    if (decision.admission == services::Admission::FAIL)
        return Refuse(Result::THROTTLED, services::CODE_THROTTLED);
    request = kind;
    requestPath = path;
    requestSize = requestBytes;
    replyTarget = replyBuffer;
    session = SessionInfo{};
    code = 0;
    result = Result::RUNNING;
    isCallStarted = false;
    startAt = now + decision.wait;
    if (startAt <= now)
        SendRequest(now);
    return result;
}

void Matchmaking::SendRequest(Milliseconds now)
{
    isCallStarted = true;
    services::CallResult started =
        transport->StartCall(&call, logon::SERVICE_MATCHMAKING, requestPath, requestBuffer.first(requestSize), replyTarget, now);
    if (started == services::CallResult::RUNNING)
        return;
    result = started == services::CallResult::SERVICE_UNAVAILABLE ? Result::SERVICE_UNAVAILABLE : Result::REQUEST_FAILED;
    code = logon::CODE_FAILED;
}

Result Matchmaking::StartCreate(const Slots &slots, std::span<const Attribute> attributes, Milliseconds now)
{
    SessionMessage message;
    uint8_t natType = 0;
    if (!PrepareAddress(&message.hostAddress, &natType))
        return result == Result::RUNNING ? Result::BUSY : result;
    message.sessionId = MakeNewSessionId(natType);
    message.titleId = logon->GetTitleIdentity().titleId;
    message.slots = slots;
    message.attributes = attributes;
    size_t size = 0;
    BuildResult built = BuildSessionMessage(message, requestBuffer, &size);
    if (built != BuildResult::SUCCESS)
        return Refuse(built == BuildResult::BUFFER_TOO_SMALL ? Result::REQUEST_TOO_LARGE : Result::INVALID_ATTRIBUTE, GetBuildCode(built));
    return Begin(Request::CREATE, &hostThrottle, HOST_PATH, size, hostReply, now);
}

Result Matchmaking::StartUpdate(const SessionId &sessionId, const Slots &slots, std::span<const Attribute> attributes, Milliseconds now)
{
    SessionMessage message;
    uint8_t natType = 0;
    if (!PrepareAddress(&message.hostAddress, &natType))
        return result == Result::RUNNING ? Result::BUSY : result;
    if (!IsKeptSession(sessionId))
        return Refuse(Result::UNKNOWN_SESSION, CODE_INVALID_SESSION_ID);
    KeepSession(sessionId);
    message.sessionId = sessionId;
    message.titleId = logon->GetTitleIdentity().titleId;
    message.slots = slots;
    message.attributes = attributes;
    message.changedOnly = true;
    size_t size = 0;
    BuildResult built = BuildSessionMessage(message, requestBuffer, &size);
    if (built != BuildResult::SUCCESS)
        return Refuse(built == BuildResult::BUFFER_TOO_SMALL ? Result::REQUEST_TOO_LARGE : Result::INVALID_ATTRIBUTE, GetBuildCode(built));
    return Begin(Request::UPDATE, &hostThrottle, HOST_PATH, size, hostReply, now);
}

Result Matchmaking::StartDelete(const SessionId &sessionId, Milliseconds now)
{
    ConsoleAddress address;
    uint8_t natType = 0;
    if (!PrepareAddress(&address, &natType))
        return result == Result::RUNNING ? Result::BUSY : result;
    if (!IsKeptSession(sessionId))
        return Refuse(Result::UNKNOWN_SESSION, CODE_INVALID_SESSION_ID);
    if (requestBuffer.size() < DELETE_MESSAGE_BYTES)
        return Refuse(Result::REQUEST_TOO_LARGE, logon::CODE_FAILED);
    BuildDeleteMessage(sessionId, logon->GetTitleIdentity().titleId, requestBuffer);
    // The console stops keeping the session whatever the service answers.
    ForgetSession(sessionId);
    return Begin(Request::DELETE, &deleteThrottle, DELETE_PATH, DELETE_MESSAGE_BYTES, hostReply, now);
}

Result Matchmaking::StartSearch(uint32_t procedureIndex, std::span<const Attribute> parameters, size_t mostResults, std::span<std::byte> replyBuffer,
                                Milliseconds now)
{
    SearchMessage message;
    uint8_t natType = 0;
    if (!PrepareAddress(&message.consoleAddress, &natType))
        return result == Result::RUNNING ? Result::BUSY : result;
    if (replyBuffer.size() < HOST_REPLY_BYTES)
        return Refuse(Result::REQUEST_TOO_LARGE, logon::CODE_FAILED);
    message.titleId = logon->GetTitleIdentity().titleId;
    message.procedureIndex = procedureIndex;
    message.userCount = static_cast<uint16_t>(std::ranges::count_if(logon->GetUsers(), [](const logon::UserInfo &user) {
        return user.userId != 0;
    }));
    message.natType = natType;
    message.parameters = parameters;
    size_t size = 0;
    BuildResult built = BuildSearchMessage(message, requestBuffer, &size);
    if (built != BuildResult::SUCCESS)
        return Refuse(built == BuildResult::BUFFER_TOO_SMALL ? Result::REQUEST_TOO_LARGE : Result::INVALID_ATTRIBUTE, GetBuildCode(built));
    maximumResults = mostResults;
    return Begin(Request::SEARCH, &searchThrottle, SEARCH_PATH, size, replyBuffer, now);
}

Result Matchmaking::StartFind(const SessionId &sessionId, Milliseconds now)
{
    return StartFind(sessionId, hostReply, now);
}

Result Matchmaking::StartFind(const SessionId &sessionId, std::span<std::byte> replyBuffer, Milliseconds now)
{
    // One integer parameter with id 0: the session's id as a number.
    Attribute parameter;
    parameter.id = ATTRIBUTE_INTEGER;
    parameter.integer = ReadLittleEndian<uint64_t>(sessionId, 0);
    return StartSearch(PROCEDURE_FIND_FROM_ID, {&parameter, 1}, 1, replyBuffer, now);
}

// --- The reply

// A failure the reply names is the request's result; only status 200 is an answer, and a search's must have a body.
void Matchmaking::TakeReply()
{
    const services::ReplyHead &head = call.GetReplyHead();
    services::Throttle &throttle = request == Request::SEARCH ? searchThrottle : request == Request::DELETE ? deleteThrottle : hostThrottle;
    throttle.TakeReply(head);
    std::span<const std::byte> reply = call.GetReplyBody();
    if (head.hasServiceCode && static_cast<int32_t>(head.serviceCode) < 0) {
        code = head.serviceCode;
        result = Result::SERVICE_FAILED;
        return;
    }
    if (head.status != HTTP_STATUS_OK || (request == Request::SEARCH && reply.empty())) {
        code = CODE_SERVER_ERROR;
        result = Result::SERVICE_FAILED;
        return;
    }
    if (request == Request::CREATE || request == Request::UPDATE) {
        if (!ParseSessionReply(reply, &session)) {
            code = CODE_SERVER_ERROR;
            result = Result::REPLY_REFUSED;
            return;
        }
        if (session.hasSession)
            KeepSession(session.sessionId);
    }
    code = head.hasServiceCode ? head.serviceCode : 0;
    result = Result::DONE;
}

Result Matchmaking::Update(Milliseconds now)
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
    code = call.GetCode(logon::CODE_FAILED);
    result = Result::REQUEST_FAILED;
    return result;
}

void Matchmaking::Cancel()
{
    transport->Release(&call);
    if (result == Result::RUNNING)
        result = Result::IDLE;
    request = Request::NONE;
}

// --- What a request left

// Puts a session's id at the front of the kept ones; the fourth drops out when the id is a new one.
void Matchmaking::KeepSession(const SessionId &sessionId)
{
    ForgetSession(sessionId);
    keptCount = std::min(keptCount + 1, KEPT_SESSIONS);
    std::copy_backward(keptSessions.begin(), keptSessions.begin() + keptCount - 1, keptSessions.begin() + keptCount);
    keptSessions[0] = sessionId;
}

void Matchmaking::ForgetSession(const SessionId &sessionId)
{
    auto kept = std::find(keptSessions.begin(), keptSessions.begin() + keptCount, sessionId);
    if (kept == keptSessions.begin() + keptCount)
        return;
    std::copy(kept + 1, keptSessions.begin() + keptCount, kept);
    keptCount--;
}

bool Matchmaking::IsKeptSession(const SessionId &sessionId) const
{
    return std::find(keptSessions.begin(), keptSessions.begin() + keptCount, sessionId) != keptSessions.begin() + keptCount;
}

Result Matchmaking::GetResult() const
{
    return result;
}

Request Matchmaking::GetRequest() const
{
    return request;
}

uint32_t Matchmaking::GetCode() const
{
    return code;
}

services::CallResult Matchmaking::GetCallResult() const
{
    return call.GetResult();
}

const services::Call &Matchmaking::GetCall() const
{
    return call;
}

const SessionInfo &Matchmaking::GetSession() const
{
    return session;
}

SearchResultReader Matchmaking::GetResults() const
{
    if (result != Result::DONE || request != Request::SEARCH)
        return SearchResultReader({}, 0);
    return SearchResultReader(call.GetReplyBody(), maximumResults);
}

}  // namespace xodk::online::matchmaking
