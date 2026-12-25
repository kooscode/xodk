// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// One user's friends list kept current over a sign-in (online/presence/friends.h). While the list is kept, each step
// looks at the queue flags the gateway last named for the user and, with no dequeue under way, asks for the items of
// the first queue that holds some, in the order requests, other changes, invites, invite answers, presence; the
// reply's notification words go to the user's notification store, which is how a queue's flag clears, and its items
// to the list, every one of them; the dequeue's result is the outcome of the last change of the list among them.
// After a dequeue that failed the next one waits 30 s. The user's own changes are checked against the list first and
// change the list at once where they do; they are sent one at a time and answered with success or failure alone.

#include "online/presence/friends.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::presence {

namespace {

constexpr uint32_t HTTP_STATUS_OK = 200;

// The throttle flags of the user's changes and of the dequeues: the delay flag and one that only debug builds of the
// service's own client act on.
constexpr uint32_t THROTTLE_FLAGS = services::THROTTLE_FLAG_DELAY | 0x08;

// The order the queues are emptied in.
constexpr std::array<uint16_t, 5> QUEUE_ORDER = {QUEUE_NUMBER_REQUESTS, QUEUE_NUMBER_CHANGES, QUEUE_NUMBER_INVITES, QUEUE_NUMBER_INVITE_ANSWERS,
                                                 QUEUE_NUMBER_PRESENCE};

// How many of the oldest muted users go when a mute meets a full list.
constexpr size_t MUTED_USERS_DROPPED = 25;

// True for an entry an invite may go to: a confirmed friend the title sees.
bool IsConfirmedFriend(const FriendEntry &entry)
{
    return entry.version != VERSION_HIDDEN && (entry.state & (FRIEND_SENT_REQUEST | FRIEND_RECEIVED_REQUEST)) == 0;
}

bool IsZeroSession(const SessionId &sessionId)
{
    return sessionId == SessionId{};
}

char ToLowerCase(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

// True for two gamertags that differ at most in the case of their letters.
bool AreGamertagsEqual(std::string_view first, std::string_view second)
{
    return std::ranges::equal(first, second, [](char left, char right) {
        return ToLowerCase(left) == ToLowerCase(right);
    });
}

}  // namespace

const char *DescribeChangeResult(ChangeResult result)
{
    switch (result) {
    case ChangeResult::IDLE:
        return "no change";
    case ChangeResult::RUNNING:
        return "waiting for the presence service";
    case ChangeResult::DONE:
        return "the presence service took the change";
    case ChangeResult::NOT_KEPT:
        return "the friends list is not being kept";
    case ChangeResult::BUSY:
        return "a change is under way";
    case ChangeResult::REFUSED:
        return "the change cannot be asked for";
    case ChangeResult::THROTTLED:
        return "the presence service forbids a message so soon";
    case ChangeResult::REQUEST_FAILED:
        return "the change's message got no reply";
    case ChangeResult::SERVICE_FAILED:
        return "the presence service answered the change with a failure";
    }
    return "unknown";
}

Friends::Friends(logon::Logon *logon, services::ServiceTransport *transport, Presence *presence, size_t port)
    : logon(logon), transport(transport), presence(presence), port(port), dequeueThrottle(THROTTLE_FLAGS), changeThrottle(THROTTLE_FLAGS)
{}

Friends::~Friends()
{
    transport->Release(&dequeueCall);
    transport->Release(&changeCall);
    transport->Release(&nameCall);
}

bool Friends::Start()
{
    if (presence->GetResult() != Result::ALIVE || port >= logon::PORT_COUNT || presence->GetUser(port).userId == 0)
        return false;
    list.Reset(presence->GetFriends(port), presence->GetUser(port).friendsVersion, logon->GetTitleIdentity().titleId);
    inviteSession = SessionId{};
    std::span<const uint64_t> muted = presence->GetMutedUsers(port);
    mutedUserCount = muted.size();
    std::ranges::copy(muted, mutedUsers.begin());
    muteVersion = presence->GetUser(port).muteVersion;
    isKept = true;
    isFetching = true;
    hasChanged = true;
    hasMuteChanged = false;
    isDequeueRunning = false;
    dequeueAllowedAt = Milliseconds{0};
    return true;
}

void Friends::Stop()
{
    transport->Release(&dequeueCall);
    transport->Release(&changeCall);
    isKept = false;
    isFetching = false;
    isDequeueRunning = false;
    transport->Release(&nameCall);
    if (changeResult == ChangeResult::RUNNING)
        changeResult = ChangeResult::IDLE;
    if (nameResult == ChangeResult::RUNNING)
        nameResult = ChangeResult::IDLE;
}

// A dequeue under way when the fetching ends is given up: its items stay in the service's queue.
void Friends::SetFetching(bool fetch)
{
    if (!isKept || fetch == isFetching)
        return;
    isFetching = fetch;
    if (!fetch && isDequeueRunning) {
        transport->Release(&dequeueCall);
        isDequeueRunning = false;
    }
}

bool Friends::IsFetching() const
{
    return isFetching;
}

bool Friends::IsKept() const
{
    return isKept;
}

MessageSender Friends::MakeSender()
{
    MessageSender sender;
    sender.requestNumber = presence->TakeRequestNumber();
    sender.identification = logon->GetConsoleDescription().identification;
    sender.userId = presence->GetUser(port).userId;
    return sender;
}

// --- The queues

void Friends::StartDequeue(uint16_t queue, Milliseconds now)
{
    services::ThrottleDecision decision = dequeueThrottle.Admit(now);
    if (decision.admission != services::Admission::START) {
        // Inside the service's delay: the queue is looked at again once the delay has passed.
        dequeueAllowedAt = now + decision.wait;
        return;
    }
    BuildDequeueMessage(MakeSender(), queue, dequeueMessage);
    dequeueQueue = queue;
    dequeueCount++;
    services::CallResult started = transport->StartCall(&dequeueCall, logon::SERVICE_PRESENCE, NOTIFICATION_PATH, dequeueMessage, dequeueReply, now);
    if (started != services::CallResult::RUNNING) {
        FailDequeue(CODE_FAILED, now);
        return;
    }
    isDequeueRunning = true;
}

void Friends::FailDequeue(uint32_t failureCode, Milliseconds now)
{
    isDequeueRunning = false;
    failedDequeueCount++;
    lastDequeueCode = failureCode;
    dequeueAllowedAt = now + DEQUEUE_RETRY_DELAY;
}

// A dequeue's reply: its notification words first, then its items in the layout of the queue the reply names, each
// applied as it is read when the reply is for this list's user. A reply that is not as long as its format requires is
// an overflow; one that names a failure, or whose status is not 200, an internal error; and the outcome of the last
// change of the list among the items is the dequeue's own.
void Friends::TakeDequeueReply(Milliseconds now)
{
    const services::ReplyHead &head = dequeueCall.GetReplyHead();
    dequeueThrottle.TakeReply(head);
    if (head.hasServiceCode && static_cast<int32_t>(head.serviceCode) < 0) {
        FailDequeue(head.serviceCode, now);
        return;
    }
    if (head.status != HTTP_STATUS_OK) {
        FailDequeue(CODE_INTERNAL_ERROR, now);
        return;
    }
    // A reply that comes with a success code other than 0 is not read.
    if (head.hasServiceCode && head.serviceCode != 0) {
        FailDequeue(CODE_OVERFLOW, now);
        return;
    }
    DequeueReplyReader reader(dequeueCall.GetReplyBody());
    DequeueHead replyHead;
    DequeueStep step = reader.ReadHead(&replyHead);
    if (step != DequeueStep::ITEM) {
        FailDequeue(step == DequeueStep::REFUSED ? CODE_INTERNAL_ERROR : CODE_OVERFLOW, now);
        return;
    }
    // A reply for a user who is not this list's changes nothing: its words are dropped, and one with items is refused.
    if (replyHead.userId != presence->GetUser(port).userId) {
        if (replyHead.itemCount != 0)
            FailDequeue(CODE_INTERNAL_ERROR, now);
        else
            isDequeueRunning = false;
        return;
    }
    TakeNotificationWords(replyHead.words, &presence->GetNotifications(port));
    QueueItem item;
    uint32_t outcome = 0;
    step = reader.ReadItem(&item);
    while (step == DequeueStep::ITEM) {
        // What the item's user is in the list before the item and after it says whether the list changed.
        const FriendEntry *known = list.Find(item.userId);
        bool wasKnown = known != nullptr;
        FriendEntry before = wasKnown ? *known : FriendEntry{};
        uint32_t changed = list.Apply(replyHead.queue, item, presence->GetUserSession(port));
        known = list.Find(item.userId);
        hasChanged = hasChanged || (known != nullptr) != wasKnown || (known != nullptr && !(*known == before));
        if (replyHead.queue == QUEUE_NUMBER_REQUESTS || replyHead.queue == QUEUE_NUMBER_CHANGES) {
            outcome = changed;
            // A request sent, applied or refused, is the outcome a request by gamertag waits for.
            if (item.operation == static_cast<uint16_t>(ListOperation::ADD_REQUEST_SENT) && nameResult == ChangeResult::RUNNING)
                FinishNameRequest(item.code);
        }
        appliedItemCount++;
        step = reader.ReadItem(&item);
    }
    if (step != DequeueStep::END) {
        FailDequeue(CODE_OVERFLOW, now);
        return;
    }
    if (static_cast<int32_t>(outcome) < 0) {
        FailDequeue(outcome, now);
        return;
    }
    isDequeueRunning = false;
}

// The user's own invites end when the user's session is no longer the one they were for.
void Friends::FollowOwnSession()
{
    const SessionId &ownSession = presence->GetUserSession(port);
    if (ownSession == inviteSession)
        return;
    list.ClearState(FRIEND_OWN_INVITE_BITS);
    list.Sort();
    inviteSession = ownSession;
    hasChanged = true;
}

void Friends::Update(Milliseconds now)
{
    UpdateNameRequest(now);
    if (changeResult == ChangeResult::RUNNING) {
        if (!isChangeStarted) {
            if (now >= changeStartAt) {
                isChangeStarted = true;
                services::CallResult started = transport->StartCall(&changeCall, logon::SERVICE_PRESENCE, PRESENCE_PATH,
                                                                    std::span(changeMessage).first(changeBytes), changeReply, now);
                if (started != services::CallResult::RUNNING) {
                    changeResult = ChangeResult::REQUEST_FAILED;
                    changeCode = CODE_FAILED;
                }
            }
        } else if (changeCall.GetResult() != services::CallResult::RUNNING) {
            FinishChange();
        }
    }
    if (!isKept || !isFetching)
        return;
    FollowOwnSession();
    if (isDequeueRunning) {
        services::CallResult ended = dequeueCall.GetResult();
        if (ended == services::CallResult::COMPLETE)
            TakeDequeueReply(now);
        else if (ended != services::CallResult::RUNNING)
            FailDequeue(dequeueCall.GetCode(CODE_FAILED), now);
        return;
    }
    if (now < dequeueAllowedAt || logon->GetResult() != logon::Result::ESTABLISHED)
        return;
    uint32_t flags = presence->GetNotifications(port).GetQueueFlags();
    for (uint16_t queue : QUEUE_ORDER) {
        if ((flags & (uint32_t{1} << queue)) != 0) {
            StartDequeue(queue, now);
            return;
        }
    }
}

// --- The user's changes

ChangeResult Friends::RefuseChange(ChangeResult reason, uint32_t failureCode)
{
    if (reason != ChangeResult::BUSY) {
        changeResult = reason;
        changeCode = failureCode;
    }
    return reason;
}

// True when a change that names targetId may be built: the list is kept, no change is under way, and the target is
// not the user. Otherwise the refusal is the change's result.
bool Friends::CanChange(uint64_t targetId)
{
    if (changeResult == ChangeResult::RUNNING) {
        static_cast<void>(RefuseChange(ChangeResult::BUSY, 0));
        return false;
    }
    if (!isKept || logon->GetResult() != logon::Result::ESTABLISHED) {
        static_cast<void>(RefuseChange(ChangeResult::NOT_KEPT, CODE_NO_TASK));
        return false;
    }
    if (targetId == presence->GetUser(port).userId) {
        static_cast<void>(RefuseChange(ChangeResult::REFUSED, CODE_SELF));
        return false;
    }
    return true;
}

// Sends the change built in the change's buffer, now or when the service's delay has passed.
ChangeResult Friends::SendChange(uint32_t type, uint64_t targetId, size_t messageBytes, Milliseconds now)
{
    services::ThrottleDecision decision = changeThrottle.Admit(now);
    if (decision.admission == services::Admission::FAIL)
        return RefuseChange(ChangeResult::THROTTLED, services::CODE_THROTTLED);
    changeType = type;
    changeTarget = targetId;
    changeBytes = messageBytes;
    changeCode = 0;
    changeResult = ChangeResult::RUNNING;
    isChangeStarted = false;
    changeStartAt = now + decision.wait;
    return changeResult;
}

// The reply to a change says only whether the service took it. A mute and its end change the muted users once the
// service has taken them; a full list of muted users gives up its 25 oldest for a new one.
void Friends::FinishChange()
{
    if (changeCall.GetResult() != services::CallResult::COMPLETE) {
        changeResult = ChangeResult::REQUEST_FAILED;
        changeCode = changeCall.GetCode(CODE_FAILED);
        return;
    }
    const services::ReplyHead &head = changeCall.GetReplyHead();
    changeThrottle.TakeReply(head);
    if (head.hasServiceCode && static_cast<int32_t>(head.serviceCode) < 0) {
        changeResult = ChangeResult::SERVICE_FAILED;
        changeCode = head.serviceCode;
        return;
    }
    if (head.status != HTTP_STATUS_OK) {
        changeResult = ChangeResult::SERVICE_FAILED;
        changeCode = CODE_FAILED;
        return;
    }
    changeResult = ChangeResult::DONE;
    changeCode = 0;
    bool isMuted = std::find(mutedUsers.begin(), mutedUsers.begin() + mutedUserCount, changeTarget) != mutedUsers.begin() + mutedUserCount;
    if (changeType == MESSAGE_MUTE_ADD && !isMuted) {
        if (mutedUserCount == mutedUsers.size()) {
            std::copy(mutedUsers.begin() + MUTED_USERS_DROPPED, mutedUsers.end(), mutedUsers.begin());
            mutedUserCount -= MUTED_USERS_DROPPED;
        }
        mutedUsers[mutedUserCount] = changeTarget;
        mutedUserCount++;
    } else if (changeType == MESSAGE_MUTE_REMOVE && isMuted) {
        auto end = std::remove(mutedUsers.begin(), mutedUsers.begin() + mutedUserCount, changeTarget);
        mutedUserCount = static_cast<size_t>(end - mutedUsers.begin());
    }
    // Each mute and each end of one makes the list's version one higher; the end of a mute that was none leaves the
    // list without a version.
    if (changeType == MESSAGE_MUTE_ADD || changeType == MESSAGE_MUTE_REMOVE) {
        muteVersion = changeType == MESSAGE_MUTE_REMOVE && !isMuted ? 0 : muteVersion + 1;
        hasChanged = true;
        hasMuteChanged = true;
    }
}

// A change that has nothing to send is done at once.
ChangeResult Friends::FinishWithoutMessage()
{
    changeResult = ChangeResult::DONE;
    changeCode = 0;
    return changeResult;
}

ChangeResult Friends::RequestFriend(uint64_t userId, Milliseconds now)
{
    if (!CanChange(userId))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    const FriendEntry *entry = list.Find(userId);
    if (entry != nullptr && IsConfirmedFriend(*entry))
        return RefuseChange(ChangeResult::REFUSED, CODE_USER_ALREADY_EXISTS);
    if (list.GetEntries().size() >= MAXIMUM_FRIENDS)
        return RefuseChange(ChangeResult::REFUSED, CODE_LIST_FULL);
    size_t size = 0;
    BuildUserMessage(MESSAGE_FRIEND_REQUEST, MakeSender(), userId, changeMessage, &size);
    return SendChange(MESSAGE_FRIEND_REQUEST, userId, size, now);
}

ChangeResult Friends::RemoveFriend(uint64_t userId, Milliseconds now)
{
    if (!CanChange(userId))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    size_t size = 0;
    BuildUserMessage(MESSAGE_FRIEND_REMOVE, MakeSender(), userId, changeMessage, &size);
    // The entry is hidden at once.
    list.Hide(userId);
    hasChanged = true;
    return SendChange(MESSAGE_FRIEND_REMOVE, userId, size, now);
}

ChangeResult Friends::AcceptRequest(uint64_t userId, Milliseconds now)
{
    if (!CanChange(userId))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    const FriendEntry *entry = list.Find(userId);
    if (entry == nullptr || entry->version == VERSION_HIDDEN)
        return RefuseChange(ChangeResult::REFUSED, CODE_USER_NOT_FOUND);
    if ((entry->state & FRIEND_SENT_REQUEST) != 0)
        return RefuseChange(ChangeResult::REFUSED, CODE_FRIEND_PENDING);
    size_t size = 0;
    BuildUserMessage(MESSAGE_FRIEND_ACCEPT, MakeSender(), userId, changeMessage, &size);
    return SendChange(MESSAGE_FRIEND_ACCEPT, userId, size, now);
}

ChangeResult Friends::DeclineRequest(uint64_t userId, bool block, Milliseconds now)
{
    if (!CanChange(userId))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    const FriendEntry *entry = list.Find(userId);
    if (entry == nullptr || entry->version == VERSION_HIDDEN)
        return RefuseChange(ChangeResult::REFUSED, CODE_USER_NOT_FOUND);
    if ((entry->state & FRIEND_SENT_REQUEST) != 0)
        return RefuseChange(ChangeResult::REFUSED, CODE_FRIEND_PENDING);
    size_t size = 0;
    BuildDeclineMessage(MakeSender(), userId, block, changeMessage, &size);
    list.Hide(userId);
    hasChanged = true;
    return SendChange(MESSAGE_FRIEND_DECLINE, userId, size, now);
}

ChangeResult Friends::MuteUser(uint64_t userId, Milliseconds now)
{
    if (!CanChange(userId))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    size_t size = 0;
    BuildUserMessage(MESSAGE_MUTE_ADD, MakeSender(), userId, changeMessage, &size);
    return SendChange(MESSAGE_MUTE_ADD, userId, size, now);
}

ChangeResult Friends::UnmuteUser(uint64_t userId, Milliseconds now)
{
    if (!CanChange(userId))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    size_t size = 0;
    BuildUserMessage(MESSAGE_MUTE_REMOVE, MakeSender(), userId, changeMessage, &size);
    return SendChange(MESSAGE_MUTE_REMOVE, userId, size, now);
}

ChangeResult Friends::InviteFriends(const SessionId &sessionId, std::span<const uint64_t> friendIds, Milliseconds now)
{
    if (!CanChange(0))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    // Only confirmed friends the title sees are invited; with none of them left nothing is sent.
    size_t invitedCount = 0;
    for (uint64_t friendId : friendIds) {
        const FriendEntry *entry = list.Find(friendId);
        if (entry != nullptr && IsConfirmedFriend(*entry) && invitedCount < invitedFriends.size()) {
            invitedFriends[invitedCount] = friendId;
            invitedCount++;
        }
    }
    if (invitedCount == 0)
        return FinishWithoutMessage();
    size_t size = 0;
    BuildInviteMessage(MakeSender(), logon->GetTitleIdentity().titleId, sessionId, std::span(invitedFriends).first(invitedCount), changeMessage,
                       &size);
    // The session is remembered as the one the user's invites are for, and each friend shows as invited at once.
    inviteSession = sessionId;
    for (size_t index = 0; index < invitedCount; index++) {
        FriendEntry *entry = list.Find(invitedFriends[index]);
        entry->state = (entry->state & ~(FRIEND_INVITE_ACCEPTED | FRIEND_INVITE_REJECTED)) | FRIEND_SENT_INVITE;
    }
    list.Sort();
    hasChanged = true;
    return SendChange(MESSAGE_INVITE, 0, size, now);
}

ChangeResult Friends::RevokeInvites(const SessionId &sessionId, std::span<const uint64_t> friendIds, Milliseconds now)
{
    if (!CanChange(0))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    if (friendIds.size() > MAXIMUM_FRIENDS)
        return RefuseChange(ChangeResult::REFUSED, CODE_INVALID_ARGUMENT);
    // Only invites to the session the user is in can be ended, and only where one stands.
    if (IsZeroSession(sessionId) || sessionId != presence->GetUserSession(port))
        return FinishWithoutMessage();
    bool isInvited = false;
    for (const FriendEntry &entry : list.GetAllEntries()) {
        bool isNamed = friendIds.empty() || std::ranges::find(friendIds, entry.userId) != friendIds.end();
        isInvited = isInvited || (isNamed && (entry.state & FRIEND_SENT_INVITE) != 0);
    }
    if (!isInvited)
        return FinishWithoutMessage();
    size_t size = 0;
    BuildRevokeMessage(MakeSender(), sessionId, friendIds, changeMessage, &size);
    if (friendIds.empty())
        list.ClearState(FRIEND_OWN_INVITE_BITS);
    for (uint64_t friendId : friendIds)
        list.ClearState(friendId, FRIEND_OWN_INVITE_BITS);
    list.Sort();
    hasChanged = true;
    return SendChange(MESSAGE_INVITE_REVOKE, 0, size, now);
}

ChangeResult Friends::AnswerInvite(uint64_t inviterId, bool accept, Milliseconds now)
{
    if (!CanChange(inviterId))
        return changeResult == ChangeResult::RUNNING ? ChangeResult::BUSY : changeResult;
    FriendEntry *entry = list.Find(inviterId);
    if (entry == nullptr || entry->version == VERSION_HIDDEN)
        return RefuseChange(ChangeResult::REFUSED, CODE_USER_NOT_FOUND);
    // Without a standing invite there is nothing to answer.
    if ((entry->state & FRIEND_RECEIVED_INVITE) == 0)
        return FinishWithoutMessage();
    if (IsZeroSession(entry->sessionId)) {
        entry->state &= ~FRIEND_RECEIVED_INVITE;
        hasChanged = true;
        return FinishWithoutMessage();
    }
    size_t size = 0;
    BuildInviteAnswerMessage(MakeSender(), inviterId, entry->sessionId, accept, changeMessage, &size);
    entry->state &= ~FRIEND_RECEIVED_INVITE;
    entry->inviteTime = 0;
    entry->inviteSession = SessionId{};
    // An accepted invite ends every invite of the user's own.
    if (accept)
        list.ClearState(FRIEND_OWN_INVITE_BITS);
    list.Sort();
    hasChanged = true;
    return SendChange(MESSAGE_INVITE_ANSWER, inviterId, size, now);
}

// --- A request by gamertag
//
// It runs beside the user's other changes, with a message, a reply and a result of its own: only a second request by
// gamertag is refused while one waits for its verdict.

ChangeResult Friends::RefuseNameRequest(ChangeResult reason, uint32_t failureCode)
{
    nameResult = reason;
    nameCode = failureCode;
    return reason;
}

// One step of a request by gamertag: its 60 seconds, its message once the service's delay has passed, and the
// message's reply, which says only that the service has it. A reply that is a failure ends the request.
void Friends::UpdateNameRequest(Milliseconds now)
{
    if (nameResult != ChangeResult::RUNNING)
        return;
    if (now >= nameDeadline) {
        transport->Release(&nameCall);
        static_cast<void>(RefuseNameRequest(ChangeResult::REQUEST_FAILED, CODE_TIMED_OUT));
        return;
    }
    if (!isNameStarted) {
        if (now < nameStartAt)
            return;
        isNameStarted = true;
        services::CallResult started =
            transport->StartCall(&nameCall, logon::SERVICE_PRESENCE, PRESENCE_PATH, std::span(nameMessage).first(nameBytes), nameReply, now);
        if (started != services::CallResult::RUNNING)
            static_cast<void>(RefuseNameRequest(ChangeResult::REQUEST_FAILED, CODE_FAILED));
        return;
    }
    if (isNameAnswered || nameCall.GetResult() == services::CallResult::RUNNING)
        return;
    if (nameCall.GetResult() != services::CallResult::COMPLETE) {
        static_cast<void>(RefuseNameRequest(ChangeResult::REQUEST_FAILED, nameCall.GetCode(CODE_FAILED)));
        return;
    }
    const services::ReplyHead &head = nameCall.GetReplyHead();
    changeThrottle.TakeReply(head);
    if (head.hasServiceCode && static_cast<int32_t>(head.serviceCode) < 0)
        static_cast<void>(RefuseNameRequest(ChangeResult::SERVICE_FAILED, head.serviceCode));
    else if (head.status != HTTP_STATUS_OK)
        static_cast<void>(RefuseNameRequest(ChangeResult::SERVICE_FAILED, CODE_SERVER_ERROR));
    else
        isNameAnswered = true;
}

// The outcome of a request by gamertag, from the code of the list change that reports it.
void Friends::FinishNameRequest(uint32_t itemCode)
{
    transport->Release(&nameCall);
    if (static_cast<int32_t>(itemCode) >= 0) {
        static_cast<void>(RefuseNameRequest(ChangeResult::DONE, 0));
        return;
    }
    uint32_t failureCode = itemCode == CODE_ITEM_USER_EXISTS ? CODE_USER_ALREADY_EXISTS : itemCode == CODE_ITEM_NO_SUCH_USER ? CODE_USER_NOT_FOUND : itemCode;
    static_cast<void>(RefuseNameRequest(ChangeResult::SERVICE_FAILED, failureCode));
}

ChangeResult Friends::RequestFriendByGamertag(std::string_view gamertag, Milliseconds now)
{
    if (nameResult == ChangeResult::RUNNING)
        return ChangeResult::BUSY;
    if (gamertag.empty() || gamertag.size() > MAXIMUM_NAMED_GAMERTAG_BYTES)
        return RefuseNameRequest(ChangeResult::REFUSED, CODE_INVALID_ARGUMENT);
    if (!isKept || !isFetching || logon->GetResult() != logon::Result::ESTABLISHED)
        return RefuseNameRequest(ChangeResult::NOT_KEPT, CODE_NO_TASK);
    if (AreGamertagsEqual(gamertag, logon->GetAccount(port).gamertag.data()))
        return RefuseNameRequest(ChangeResult::REFUSED, CODE_SELF);
    if (list.GetAllEntries().size() >= MAXIMUM_FRIENDS)
        return RefuseNameRequest(ChangeResult::REFUSED, CODE_LIST_FULL);
    for (const FriendEntry &entry : list.GetEntries()) {
        if (AreGamertagsEqual(gamertag, entry.gamertag.data()))
            return RefuseNameRequest(ChangeResult::REFUSED, CODE_USER_ALREADY_EXISTS);
    }
    services::ThrottleDecision decision = changeThrottle.Admit(now);
    if (decision.admission == services::Admission::FAIL)
        return RefuseNameRequest(ChangeResult::THROTTLED, services::CODE_THROTTLED);
    BuildNameRequestMessage(MakeSender(), gamertag, nameMessage, &nameBytes);
    isNameStarted = false;
    isNameAnswered = false;
    nameStartAt = now + decision.wait;
    nameDeadline = now + NAME_REQUEST_LIMIT;
    return RefuseNameRequest(ChangeResult::RUNNING, 0);
}

ChangeResult Friends::GetNameRequestResult() const
{
    return nameResult;
}

uint32_t Friends::GetNameRequestCode() const
{
    return nameCode;
}

const services::Call &Friends::GetNameRequestCall() const
{
    return nameCall;
}

// --- What the client holds

bool Friends::TakeChanged()
{
    bool changed = hasChanged;
    hasChanged = false;
    return changed;
}

std::span<const FriendEntry> Friends::GetFriends() const
{
    return list.GetEntries();
}

std::span<const uint64_t> Friends::GetMutedUsers() const
{
    return std::span(mutedUsers).first(mutedUserCount);
}

uint32_t Friends::GetListVersion() const
{
    return list.GetVersion();
}

std::span<const FriendEntry> Friends::GetAllFriends() const
{
    return list.GetAllEntries();
}

const FriendEntry *Friends::FindFriend(uint64_t userId) const
{
    for (const FriendEntry &entry : list.GetAllEntries()) {
        if (entry.userId == userId)
            return &entry;
    }
    return nullptr;
}

uint32_t Friends::GetMuteVersion() const
{
    return muteVersion;
}

bool Friends::TakeMuteChanged()
{
    bool changed = hasMuteChanged;
    hasMuteChanged = false;
    return changed;
}

bool Friends::NeedsAcceptRecord(uint64_t inviterId) const
{
    const FriendEntry *entry = FindFriend(inviterId);
    return isKept && entry != nullptr && entry->version != VERSION_HIDDEN && (entry->state & FRIEND_RECEIVED_INVITE) != 0 &&
           !IsZeroSession(entry->sessionId) && entry->titleId != logon->GetTitleIdentity().titleId;
}

ChangeResult Friends::GetChangeResult() const
{
    return changeResult;
}

uint32_t Friends::GetChangeCode() const
{
    return changeCode;
}

uint32_t Friends::GetDequeueCount() const
{
    return dequeueCount;
}

uint32_t Friends::GetFailedDequeueCount() const
{
    return failedDequeueCount;
}

uint32_t Friends::GetLastDequeueCode() const
{
    return lastDequeueCode;
}

uint32_t Friends::GetAppliedItemCount() const
{
    return appliedItemCount;
}

const services::Call &Friends::GetDequeueCall() const
{
    return dequeueCall;
}

const services::Call &Friends::GetChangeCall() const
{
    return changeCall;
}

}  // namespace xodk::online::presence
