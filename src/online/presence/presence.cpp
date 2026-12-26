// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The presence service's client over a sign-in (online/presence/presence.h). The alive request is one call with a
// message for each user that is not a guest, in the order of the controller ports; the reply's records are taken one
// by one, each for the user whose message it echoes the number of, up to the first fault. A request that fails, for
// the whole request or for one user, ends the sign-in. A user's state travels in every pulse of the sign-in until a
// pulse reply names the sequence number of the packet that carried the latest of those pulses, or a higher one, and
// each pulse names once the gateway's last pulse reply that had content.

#include "online/presence/presence.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::presence {

namespace {

constexpr uint32_t HTTP_STATUS_OK = 200;

// The throttle flags of the presence service's requests other than a query for a user's session: the delay flag
// and one that only debug builds of the service's own client act on.
constexpr uint32_t ALIVE_THROTTLE_FLAGS = services::THROTTLE_FLAG_DELAY | 0x08;

// The top four bits of the first byte of the console's own session id.
constexpr std::byte SESSION_CLASS_MASK{0xF0};
constexpr std::byte SESSION_CLASS{0x80};

bool IsFailure(uint32_t code)
{
    return static_cast<int32_t>(code) < 0;
}

}  // namespace

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::IDLE:
        return "not started";
    case Result::RUNNING:
        return "telling the presence service";
    case Result::ALIVE:
        return "the presence service knows the users";
    case Result::NOT_SIGNED_IN:
        return "not signed in";
    case Result::NO_USERS:
        return "no user to tell the presence service about";
    case Result::SERVICE_UNAVAILABLE:
        return "the presence service is not available to this sign-in";
    case Result::REQUEST_FAILED:
        return "the presence service's request failed";
    case Result::SERVICE_FAILED:
        return "the presence service answered with a failure";
    case Result::REPLY_REFUSED:
        return "the presence service's reply is malformed";
    case Result::TICKETS_REFUSED:
        return "the presence service refuses the sign-in's tickets";
    }
    return "unknown";
}

// --- Set-up

Presence::Presence(logon::Logon *logon, services::ServiceTransport *transport, logon::Environment *environment)
    : logon(logon), transport(transport), environment(environment), throttle(ALIVE_THROTTLE_FLAGS)
{
    transport->SetControlHandler(this);
    logon->SetPulseSource(this);
}

Presence::~Presence()
{
    transport->Release(&call);
    transport->SetControlHandler(nullptr);
    logon->SetPulseSource(nullptr);
}

// A new sign-in starts everything the client keeps for one anew: the messages' numbers at 1, a random session and key
// for the console (the session's first byte with its top four bits 1000), no state published and no notification
// stored.
void Presence::FollowSignIn()
{
    if (!logon->HasAssociation() || logon->GetSecureAddress() == signInAddress)
        return;
    signInAddress = logon->GetSecureAddress();
    nextRequestNumber = 1;
    environment->FillRandom(consoleSessionId);
    environment->FillRandom(consoleSessionKey);
    consoleSessionId[0] = (consoleSessionId[0] & ~SESSION_CLASS_MASK) | SESSION_CLASS;
    states = {};
    notifications = {};
    stateSequenceNumber = 0;
    unacknowledgedSequenceNumber = 0;
}

const SessionId &Presence::GetConsoleSessionId()
{
    FollowSignIn();
    return consoleSessionId;
}

const SessionKey &Presence::GetConsoleSessionKey()
{
    FollowSignIn();
    return consoleSessionKey;
}

void Presence::SetListVersions(size_t port, uint32_t friendsVersion, uint32_t muteVersion)
{
    if (port >= logon::PORT_COUNT)
        return;
    users[port].friendsVersion = friendsVersion;
    users[port].muteVersion = muteVersion;
    users[port].friendCount = 0;
    users[port].mutedUserCount = 0;
}

void Presence::SetCachedLists(size_t port, uint32_t friendsVersion, std::span<const Friend> cachedFriends, uint32_t muteVersion,
                              std::span<const uint64_t> cachedMutedUsers)
{
    if (port >= logon::PORT_COUNT)
        return;
    UserPresence &user = users[port];
    user.friendsVersion = friendsVersion;
    user.muteVersion = muteVersion;
    user.friendCount = static_cast<uint16_t>(std::min(cachedFriends.size(), friends[port].size()));
    user.mutedUserCount = static_cast<uint16_t>(std::min(cachedMutedUsers.size(), mutedUsers[port].size()));
    std::copy_n(cachedFriends.begin(), user.friendCount, friends[port].begin());
    std::copy_n(cachedMutedUsers.begin(), user.mutedUserCount, mutedUsers[port].begin());
}

// True for a port whose user the service is told about: a user that is not a guest.
bool Presence::IsReportedUser(size_t port) const
{
    if (port >= logon::PORT_COUNT)
        return false;
    const logon::UserInfo &user = logon->GetUsers()[port];
    return user.userId != 0 && (user.userFlags & logon::USER_FLAG_GUEST_MASK) == 0;
}

// The guests signed in with a port's user.
uint32_t Presence::CountGuests(size_t port) const
{
    const std::array<logon::UserInfo, logon::PORT_COUNT> &signedIn = logon->GetUsers();
    return static_cast<uint32_t>(std::ranges::count_if(signedIn, [&](const logon::UserInfo &user) {
        return user.userId == signedIn[port].userId && (user.userFlags & logon::USER_FLAG_GUEST_MASK) != 0;
    }));
}

// --- The alive request

Result Presence::Start(Milliseconds now)
{
    transport->Release(&call);
    code = 0;
    requestCount = 0;
    if (logon->GetResult() != logon::Result::ESTABLISHED || !logon->HasAssociation()) {
        result = Result::NOT_SIGNED_IN;
        return result;
    }
    FollowSignIn();
    const gateway::ConsoleDescription &console = logon->GetConsoleDescription();
    ConsoleAddress address = MakeConsoleAddress(logon->GetLocalAddress(), console, logon->GetEthernetAddress());
    size_t requestBytesUsed = 0;
    for (size_t port = 0; port < logon::PORT_COUNT; port++) {
        std::array<char, MAXIMUM_GAMERTAG_BYTES + 1> gamertag{};
        const keys::AccountRecord &account = logon->GetAccount(port);
        std::copy_n(account.gamertag.begin(), std::min(gamertag.size() - 1, account.gamertag.size()), gamertag.begin());
        // The lists the console holds for the port's user stay, with their versions, for the reply to leave out.
        users[port] = UserPresence{.friendsVersion = users[port].friendsVersion,
                                   .muteVersion = users[port].muteVersion,
                                   .friendCount = users[port].friendCount,
                                   .mutedUserCount = users[port].mutedUserCount};
        if (!IsReportedUser(port))
            continue;
        AliveUser user;
        user.userId = account.userId;
        user.gamertag = gamertag.data();
        user.consoleAddress = address;
        user.sessionId = consoleSessionId;
        user.sessionKey = consoleSessionKey;
        user.friendsVersion = users[port].friendsVersion;
        user.muteVersion = users[port].muteVersion;
        user.titleId = logon->GetTitleIdentity().titleId;
        size_t messageSize = 0;
        if (!BuildAliveMessage(nextRequestNumber, console.identification, user, std::span(requestBytes).subspan(requestBytesUsed), &messageSize))
            continue;
        users[port].userId = account.userId;
        requests[requestCount] = AliveRequestRecord{nextRequestNumber, user.friendsVersion, user.muteVersion};
        requestPorts[requestCount] = static_cast<uint8_t>(port);
        requestCount++;
        nextRequestNumber++;
        requestBytesUsed += messageSize;
    }
    if (requestCount == 0) {
        result = Result::NO_USERS;
        return result;
    }
    requestSize = requestBytesUsed;
    // The service's delay between requests: the request starts now, or after what is left of the delay, or not at all.
    services::ThrottleDecision decision = throttle.Admit(now);
    if (decision.admission == services::Admission::FAIL) {
        Fail(Result::REQUEST_FAILED, services::CODE_THROTTLED);
        return result;
    }
    startAt = now + decision.wait;
    result = Result::RUNNING;
    isCallStarted = false;
    isHeld = false;
    if (startAt <= now)
        SendRequest(now);
    return result;
}

// Starts the call with the request Start built.
void Presence::SendRequest(Milliseconds now)
{
    isCallStarted = true;
    services::CallResult started = transport->StartCall(&call, logon::SERVICE_PRESENCE, PRESENCE_PATH, std::span(requestBytes).first(requestSize),
                                                        std::span(replyBytes).first(GetAliveReplyBytes(requestCount)), now);
    if (started == services::CallResult::RUNNING)
        return;
    if (started == services::CallResult::SERVICE_UNAVAILABLE) {
        result = Result::SERVICE_UNAVAILABLE;
        code = CODE_FAILED;
        return;
    }
    Fail(Result::REQUEST_FAILED, CODE_FAILED);
}

// The request failed: so has the sign-in, which ends with what the code calls for.
void Presence::Fail(Result reason, uint32_t failureCode)
{
    result = reason;
    code = failureCode;
    logon->EndForPresence(failureCode);
}

// Reads the reply of a call that completed. A failure the reply names for the whole request is the request's result;
// only status 200 with a body is a reply; and the first record that is not as the format allows, or that names a
// failure for its user other than an account that needs management, ends the reading with the records before it kept.
void Presence::TakeReply()
{
    const services::ReplyHead &head = call.GetReplyHead();
    throttle.TakeReply(head);
    std::span<const std::byte> reply = call.GetReplyBody();
    uint32_t failure = 0;
    Result reason = Result::SERVICE_FAILED;
    if (head.hasServiceCode && IsFailure(head.serviceCode)) {
        failure = head.serviceCode;
    } else if (head.hasServiceCode && head.serviceCode != 0 && head.serviceCode != CODE_SUCCESS) {
        // A success code other than the plain one: the reply is not read and the request does not end by itself.
        code = head.serviceCode;
        isHeld = true;
        return;
    } else if (head.status != HTTP_STATUS_OK || reply.empty()) {
        failure = CODE_FAILED;
    }

    AliveReplyReader reader(reply, std::span(requests).first(requestCount));
    AliveReplyRecord record;
    ReplyStep step = failure == 0 ? reader.ReadNext(&record) : ReplyStep::END;
    while (step == ReplyStep::RECORD && failure == 0) {
        size_t port = requestPorts[record.requestIndex];
        UserPresence &user = users[port];
        bool managed = record.code == CODE_USER_REQUIRES_MANAGEMENT;
        if (IsFailure(record.code) && !managed) {
            failure = record.code;
            break;
        }
        user.answered = true;
        user.hasMessages = managed || record.code == CODE_USER_HAS_MESSAGE || record.code == CODE_USER_MESSAGES_WAITING;
        // The result is kept unless the sign-in already holds a failure for the user.
        if ((managed || record.code == CODE_USER_HAS_MESSAGE) && !IsFailure(logon->GetUsers()[port].code))
            user.code = record.code;
        user.friendsVersion = record.friendsVersion;
        user.muteVersion = record.muteVersion;
        if (record.hasFriends) {
            user.friendCount = record.friendCount;
            std::span<const std::byte> entries = record.friendEntries;
            for (size_t index = 0; index < record.friendCount; index++)
                ReadFriendEntry(&entries, &friends[port][index]);
        }
        if (record.hasMutedUsers) {
            user.mutedUserCount = record.mutedUserCount;
            for (size_t index = 0; index < record.mutedUserCount; index++)
                mutedUsers[port][index] = ReadMutedUser(record.mutedUserEntries, index);
        }
        step = reader.ReadNext(&record);
    }
    if (failure == 0 && step != ReplyStep::END) {
        failure = step == ReplyStep::OVERFLOWED ? CODE_OVERFLOW : CODE_INTERNAL_ERROR;
        reason = Result::REPLY_REFUSED;
    }
    if (failure == logon::CODE_PRESENCE_FLUSH_TICKETS)
        reason = Result::TICKETS_REFUSED;
    if (failure != 0) {
        Fail(reason, failure);
        return;
    }
    code = 0;
    result = Result::ALIVE;
}

Result Presence::Update(Milliseconds now)
{
    if (result != Result::RUNNING)
        return result;
    if (!isCallStarted) {
        if (now >= startAt)
            SendRequest(now);
        return result;
    }
    if (isHeld) {
        if (now >= logon->GetOverallDeadline())
            Fail(Result::REQUEST_FAILED, CODE_LOGON_TIMED_OUT);
        return result;
    }
    services::CallResult ended = call.GetResult();
    if (ended == services::CallResult::RUNNING)
        return result;
    if (ended == services::CallResult::COMPLETE) {
        TakeReply();
        return result;
    }
    Fail(Result::REQUEST_FAILED, call.GetCode(CODE_FAILED));
    return result;
}

void Presence::Stop()
{
    transport->Release(&call);
    states = {};
    stateSequenceNumber = 0;
    unacknowledgedSequenceNumber = 0;
    result = Result::IDLE;
    code = 0;
}

Result Presence::GetResult() const
{
    return result;
}

uint32_t Presence::GetCode() const
{
    return code;
}

bool Presence::IsHeld() const
{
    return result == Result::RUNNING && isHeld;
}

services::CallResult Presence::GetCallResult() const
{
    return call.GetResult();
}

const services::Call &Presence::GetCall() const
{
    return call;
}

const UserPresence &Presence::GetUser(size_t port) const
{
    return users[port < logon::PORT_COUNT ? port : 0];
}

std::span<const Friend> Presence::GetFriends(size_t port) const
{
    if (port >= logon::PORT_COUNT)
        return {};
    return std::span(friends[port]).first(users[port].friendCount);
}

std::span<const uint64_t> Presence::GetMutedUsers(size_t port) const
{
    if (port >= logon::PORT_COUNT)
        return {};
    return std::span(mutedUsers[port]).first(users[port].mutedUserCount);
}

// --- State and pulses

bool Presence::SetUserState(size_t port, uint32_t flags, const SessionId &sessionId, std::span<const std::byte> titleData)
{
    if (logon->GetResult() != logon::Result::ESTABLISHED || !IsReportedUser(port) || titleData.size() > gateway::MAXIMUM_TITLE_DATA_BYTES)
        return false;
    FollowSignIn();
    UserState &state = states[port];
    uint32_t sent = MakeStateFlags(flags, CountGuests(port));
    uint8_t changes = 0;
    bool urgent = false;
    if (sent != state.flags) {
        // Whether others can join is something they must not learn late.
        urgent = ((sent ^ state.flags) & STATE_JOINABLE) != 0;
        state.flags = sent;
        changes |= gateway::PRESENCE_CHANGE_STATE;
    }
    if (sessionId != state.sessionId) {
        urgent = true;
        state.sessionId = sessionId;
        changes |= gateway::PRESENCE_CHANGE_SESSION;
    }
    if (!std::ranges::equal(titleData, std::span(state.titleData).first(state.titleDataBytes))) {
        std::ranges::copy(titleData, state.titleData.begin());
        state.titleDataBytes = static_cast<uint8_t>(titleData.size());
        changes |= gateway::PRESENCE_CHANGE_TITLE_DATA;
    }
    if (changes == 0)
        return true;
    // No pulse has carried this state yet, so no reply can confirm it.
    state.changes |= changes;
    stateSequenceNumber = 0;
    if (urgent)
        logon->RequestPulse();
    return true;
}

const SessionId &Presence::GetUserSession(size_t port) const
{
    return states[port < logon::PORT_COUNT ? port : 0].sessionId;
}

uint32_t Presence::TakeRequestNumber()
{
    FollowSignIn();
    return nextRequestNumber++;
}

bool Presence::IsStatePending(size_t port) const
{
    return port < logon::PORT_COUNT && states[port].changes != 0;
}

uint32_t Presence::GetStateSequenceNumber() const
{
    return stateSequenceNumber;
}

NotificationSet &Presence::GetNotifications(size_t port)
{
    return notifications[port < logon::PORT_COUNT ? port : 0];
}

uint32_t Presence::GetPulseReplyCount() const
{
    return pulseReplyCount;
}

uint32_t Presence::GetMalformedPulseReplyCount() const
{
    return malformedPulseReplyCount;
}

bool Presence::HasPendingPulse()
{
    if (unacknowledgedSequenceNumber != 0)
        return true;
    return std::ranges::any_of(states, [](const UserState &state) {
        return state.changes != 0;
    });
}

// The pulse names the gateway's last pulse reply with content, once, and carries every field of a user's state that
// the gateway has not confirmed. The packet's sequence number is what a reply must reach to confirm that state.
gateway::Result Presence::BuildPulse(uint32_t sequenceNumber, std::span<std::byte> output, size_t *size)
{
    FollowSignIn();
    std::array<gateway::PresenceUpdate, logon::PORT_COUNT> updates;
    size_t updateCount = 0;
    for (size_t port = 0; port < logon::PORT_COUNT; port++) {
        const UserState &state = states[port];
        if (state.changes == 0 || !IsReportedUser(port))
            continue;
        gateway::PresenceUpdate &update = updates[updateCount];
        update.changeBits = state.changes;
        update.userId = logon->GetUsers()[port].userId;
        update.stateFlags = state.flags;
        update.sessionId = state.sessionId;
        update.titleData = std::span(state.titleData).first(state.titleDataBytes);
        updateCount++;
    }
    gateway::Result built = gateway::BuildPresencePulse(unacknowledgedSequenceNumber, std::span(updates).first(updateCount), output, size);
    if (built != gateway::Result::SUCCESS)
        return built;
    unacknowledgedSequenceNumber = 0;
    if (updateCount > 0)
        stateSequenceNumber = sequenceNumber;
    return built;
}

// A pulse reply. Its first word is the highest sequence number of the console's packets that the gateway has
// processed: when that reaches the packet of the latest pulse with state, every user's state is confirmed and travels
// no more. A reply that holds more than that word is named in the next pulse. Then, user by user, the notifications
// up to a zero word; those of a user who is not signed in here are skipped, and a list that is cut short ends the
// reading.
void Presence::HandlePulseReply(const gateway::ControlMessage &message, uint32_t sequenceNumber)
{
    constexpr size_t WORD_BYTES = sizeof(uint32_t);
    if (message.body.size() < WORD_BYTES || message.body.size() % WORD_BYTES != 0) {
        malformedPulseReplyCount++;
        return;
    }
    FollowSignIn();
    pulseReplyCount++;
    uint32_t processed = 0;
    gateway::PulseReplyReader reader(message.body);
    static_cast<void>(reader.ReadProcessedSequenceNumber(&processed));
    if (stateSequenceNumber != 0 && stateSequenceNumber <= processed) {
        stateSequenceNumber = 0;
        for (UserState &state : states)
            state.changes = 0;
    }
    if (message.body.size() > WORD_BYTES)
        unacknowledgedSequenceNumber = sequenceNumber;

    uint64_t userId = 0;
    gateway::Notification notification;
    const std::array<logon::UserInfo, logon::PORT_COUNT> &signedIn = logon->GetUsers();
    while (reader.ReadUser(&userId) == gateway::ReadStep::ITEM) {
        gateway::ReadStep step = reader.ReadNotification(&notification);
        while (step == gateway::ReadStep::ITEM) {
            for (size_t port = 0; port < logon::PORT_COUNT; port++) {
                if (signedIn[port].userId == userId && IsReportedUser(port))
                    notifications[port].Take(notification);
            }
            step = reader.ReadNotification(&notification);
        }
        if (step != gateway::ReadStep::END)
            return;
    }
}

void Presence::HandlePacket(const gateway::OpenedPacket &packet)
{
    gateway::ControlMessage message;
    if (packet.content.transport != gateway::Transport::INTERNAL ||
        gateway::ParseControlMessage(packet.content.data, &message) != gateway::Result::SUCCESS)
        return;
    if (message.type == gateway::MESSAGE_PULSE_REPLY)
        HandlePulseReply(message, packet.sequenceNumber);
}

}  // namespace xodk::online::presence
