// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of a user's friends (<xodk/live/friends.hpp>), on the sign-in of live.cpp: for each controller
// port a friends client of the online area (online/presence/friends.h), made at the first call that names the port
// and started from what the sign-in's presence client holds for the port's user; the events and results a title gets
// from it; and the users' lists and the accepted invitation on the hard disk (online/presence/list_cache.h).
//
// The hard disk is read and written without the lock that guards the sign-in (live/sign_in.h), at four places: before
// a sign-in starts, the lists the disk holds for its users are read and handed to the presence client; after each
// live::Update and after the sign-in's end, the lists noted for writing are written (the ones a sign-in's reply
// brought, a friends list the title has stopped watching, a mute list a change went into); AnswerInvite writes the
// record of an invitation to another title before it sends the answer; and TakeAcceptedInvite reads that record. A
// friends client's list is touched by the title's thread alone, so it is read for writing without the lock; what the
// presence client holds is copied out under the lock first.

#include <xodk/live/friends.hpp>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include "live/sign_in.h"
#include "online/presence/friends.h"
#include "online/presence/list_cache.h"

namespace xodk::live {

namespace logon = online::logon;
namespace presence = online::presence;
namespace services = online::services;

static_assert(MAX_FRIENDS == presence::MAXIMUM_FRIENDS && MAX_MUTED_USERS == presence::MAXIMUM_MUTED_USERS);
static_assert(MAX_FRIEND_STATE_DATA_BYTES == online::gateway::MAXIMUM_TITLE_DATA_BYTES);
static_assert(sizeof(SessionId) == sizeof(presence::SessionId));

namespace {

// --- A port's friends

// What Live keeps for the user on a port.
struct PortFriends {
    presence::Friends *client = nullptr;  // made at the first call for the port, kept until Shutdown
    bool isOpen = false;                  // the client holds the lists of the sign-in's user on the port
    bool isWatched = false;
    UserId user = 0;                      // whose lists the client holds
    bool isChangeRunning = false;         // a change of the user's is under way
    Result changeResult = Result::SUCCESS;  // how the last one ended
    bool isNameRequestRunning = false;    // a request by gamertag of the user's is under way
    Result nameRequestResult = Result::SUCCESS;
    bool hasNewInvite = false;            // an invitation arrived that the title has not acknowledged
    uint32_t seenInviteCount = 0;         // the service's count of the user's invitations when one was last told
    uint64_t newestInviteTime = 0;        // of the invitations the list has shown
    // What the hard disk holds no longer matches.
    bool isFriendsListStale = false;
    bool isMuteListStale = false;
    // What the sign-in's reply brought, to be written from the presence client.
    bool isReplyFriendsListNew = false;
    bool isReplyMuteListNew = false;
    // The versions the sign-in named to the service.
    uint32_t namedFriendsVersion = 0;
    uint32_t namedMuteVersion = 0;
};

std::array<PortFriends, PORT_COUNT> ports{};

// True when a list waits to be written.
bool hasDiskWork = false;

presence::SessionId ToSessionId(const SessionId &session)
{
    presence::SessionId converted;
    std::memcpy(converted.data(), session.bytes.data(), converted.size());
    return converted;
}

// A list entry as a title reads it.
Friend ToFriend(const presence::FriendEntry &entry)
{
    presence::FriendEntry view = presence::MakeFriendView(entry);
    Friend converted{};
    converted.id = view.userId;
    std::memcpy(converted.gamertag.data(), view.gamertag.data(), converted.gamertag.size() - 1);
    converted.online = (view.state & presence::STATE_ONLINE) != 0;
    converted.playing = (view.state & presence::STATE_PLAYING) != 0;
    converted.joinable = (view.state & presence::STATE_JOINABLE) != 0;
    converted.voice = (view.state & presence::STATE_VOICE) != 0;
    converted.requestSent = (view.state & presence::FRIEND_SENT_REQUEST) != 0;
    converted.requestReceived = (view.state & presence::FRIEND_RECEIVED_REQUEST) != 0;
    converted.inviteSent = (view.state & presence::FRIEND_SENT_INVITE) != 0;
    converted.inviteReceived = (view.state & presence::FRIEND_RECEIVED_INVITE) != 0;
    converted.inviteAccepted = (view.state & presence::FRIEND_INVITE_ACCEPTED) != 0;
    converted.inviteRejected = (view.state & presence::FRIEND_INVITE_REJECTED) != 0;
    converted.titleId = view.titleId;
    std::memcpy(converted.session.bytes.data(), view.sessionId.data(), converted.session.bytes.size());
    converted.inviteTime = view.inviteTime;
    converted.stateDataBytes = view.stateDataBytes;
    std::memcpy(converted.stateData.data(), view.stateData.data(), converted.stateData.size());
    return converted;
}

void PushPortEvent(EventKind kind, size_t port, Result result)
{
    Event event{};
    event.kind = kind;
    event.result = result;
    event.port = static_cast<int>(port);
    PushEvent(event);
}

// The user's change ended: its result is kept and told.
void EndChange(size_t port, Result result)
{
    ports[port].isChangeRunning = false;
    ports[port].changeResult = result;
    PushPortEvent(EventKind::FRIENDS_REQUEST_DONE, port, result);
}

// The result of a change or of a request by gamertag that did not start or that ended: what its client says of it,
// the code behind it, and the message it sent.
Result ResultOfChange(presence::ChangeResult result, uint32_t code, const services::Call &call)
{
    switch (result) {
    case presence::ChangeResult::RUNNING:
        return Result::RUNNING;
    case presence::ChangeResult::DONE:
        return Result::SUCCESS;
    case presence::ChangeResult::NOT_KEPT:
        return Result::NOT_SIGNED_IN;
    case presence::ChangeResult::BUSY:
        return Result::BUSY;
    case presence::ChangeResult::THROTTLED:
        return Result::THROTTLED;
    case presence::ChangeResult::SERVICE_FAILED:
        // The service's verdict on a request by gamertag.
        if (code == presence::CODE_USER_NOT_FOUND)
            return Result::NOT_IN_LIST;
        if (code == presence::CODE_USER_ALREADY_EXISTS)
            return Result::ALREADY_IN_LIST;
        return ResultOfServiceCode(code);
    case presence::ChangeResult::REFUSED:
        switch (code) {
        case presence::CODE_LIST_FULL:
            return Result::TABLE_FULL;
        case presence::CODE_USER_ALREADY_EXISTS:
            return Result::ALREADY_IN_LIST;
        case presence::CODE_USER_NOT_FOUND:
            return Result::NOT_IN_LIST;
        default:
            break;
        }
        return Result::INVALID_ARGUMENT;
    case presence::ChangeResult::REQUEST_FAILED:
        // The message got no reply, or a request by gamertag no verdict: how the connection to the service ended
        // says why.
        if (code == presence::CODE_TIMED_OUT)
            return Result::TIMED_OUT;
        return code == services::CODE_THROTTLED ? Result::THROTTLED : ResultOfCall(call.GetResult());
    case presence::ChangeResult::IDLE:
        break;
    }
    return Result::FAILED;
}

Result ResultOfChange(presence::ChangeResult result, const presence::Friends &client)
{
    return ResultOfChange(result, client.GetChangeCode(), client.GetChangeCall());
}

// The user's request by gamertag ended: its result is kept and told.
void EndNameRequest(size_t port, Result result)
{
    ports[port].isNameRequestRunning = false;
    ports[port].nameRequestResult = result;
    PushPortEvent(EventKind::GAMERTAG_REQUEST_DONE, port, result);
}

// The friends client of the user on a port, started when it is not; null with *why set when the port has no user
// whose friends can be kept. Called with the lock.
presence::Friends *OpenPort(int port, Result *why)
{
    if (port < 0 || port >= PORT_COUNT) {
        *why = Result::INVALID_ARGUMENT;
        return nullptr;
    }
    SignIn *signIn = GetSignIn();
    size_t index = static_cast<size_t>(port);
    if (!IsSignedIn() || signIn->logon.GetUsers()[index].userId == 0) {
        *why = Result::NOT_SIGNED_IN;
        return nullptr;
    }
    if (!HasOwnUser(index)) {
        *why = Result::GUEST_NOT_ALLOWED;
        return nullptr;
    }
    PortFriends &state = ports[index];
    if (state.isOpen)
        return state.client;
    if (state.client == nullptr)
        state.client = new (std::nothrow) presence::Friends(&signIn->logon, &signIn->transport, &signIn->users, index);
    if (state.client == nullptr) {
        *why = Result::OUT_OF_MEMORY;
        return nullptr;
    }
    if (!state.client->Start()) {
        *why = Result::FAILED;
        return nullptr;
    }
    // The queues are fetched while the title watches the list.
    state.client->SetFetching(false);
    state.isOpen = true;
    state.isWatched = false;
    state.user = signIn->logon.GetUsers()[index].userId;
    return state.client;
}

// The friends client for a change of the user on a port; null with *why set when the port has no such user or a
// change of the user's is under way. Called with the lock.
presence::Friends *OpenPortForChange(int port, Result *why)
{
    presence::Friends *client = OpenPort(port, why);
    if (client != nullptr && ports[static_cast<size_t>(port)].isChangeRunning) {
        *why = Result::BUSY;
        return nullptr;
    }
    return client;
}

// Takes what a change's start answered: SUCCESS for a change that is under way and for one that had nothing to send,
// whose end is told at once.
Result TakeChangeStart(int port, presence::ChangeResult started)
{
    PortFriends &state = ports[static_cast<size_t>(port)];
    if (started == presence::ChangeResult::RUNNING) {
        state.isChangeRunning = true;
        state.changeResult = Result::RUNNING;
        return Result::SUCCESS;
    }
    Result result = ResultOfChange(started, *state.client);
    if (result == Result::SUCCESS)
        EndChange(static_cast<size_t>(port), Result::SUCCESS);
    return result;
}

// --- The lists on the hard disk

// What a sign-in's presence client holds for one user, copied out under the lock for writing.
struct ReplyLists {
    std::array<presence::FriendEntry, presence::MAXIMUM_FRIENDS> friends{};
    size_t friendCount = 0;
    uint32_t friendsVersion = 0;
    std::array<uint64_t, presence::MAXIMUM_MUTED_USERS> mutedUsers{};
    size_t mutedUserCount = 0;
    uint32_t muteVersion = 0;
};

// The lists the hard disk holds for a sign-in's users, between reading them and handing them over.
struct LoadedLists {
    std::array<presence::CachedFriends, PORT_COUNT> friends;
    std::array<presence::CachedMutedUsers, PORT_COUNT> mutedUsers;
};

void NoteDiskWork()
{
    hasDiskWork = true;
}

// Writes the lists the sign-in's reply brought for a port's user, as the service sent them.
void StoreReplyLists(size_t port, const online::keys::ConsoleKey &hardDiskKey, ReplyLists *lists)
{
    PortFriends &state = ports[port];
    bool storesFriends = state.isReplyFriendsListNew;
    bool storesMuted = state.isReplyMuteListNew;
    state.isReplyFriendsListNew = false;
    state.isReplyMuteListNew = false;
    UserId user = 0;
    {
        ServiceLock lock;
        SignIn *signIn = GetSignIn();
        const presence::UserPresence &held = signIn->users.GetUser(port);
        user = held.userId;
        std::span<const presence::Friend> friends = signIn->users.GetFriends(port);
        lists->friendCount = friends.size();
        lists->friendsVersion = held.friendsVersion;
        for (size_t index = 0; index < friends.size(); index++) {
            presence::FriendEntry &entry = lists->friends[index];
            entry = presence::FriendEntry{};
            entry.userId = friends[index].userId;
            entry.gamertag = friends[index].gamertag;
            entry.version = held.friendsVersion;
            if (friends[index].status == presence::FriendStatus::REQUEST_SENT)
                entry.state = presence::FRIEND_SENT_REQUEST;
            else if (friends[index].status == presence::FriendStatus::REQUEST_RECEIVED)
                entry.state = presence::FRIEND_RECEIVED_REQUEST;
        }
        std::span<const uint64_t> muted = signIn->users.GetMutedUsers(port);
        lists->mutedUserCount = muted.size();
        lists->muteVersion = held.muteVersion;
        std::ranges::copy(muted, lists->mutedUsers.begin());
    }
    if (user == 0)
        return;
    online::ticket_cache::CacheStorage &storage = GetCacheStorage();
    // A list that cannot be written is fetched again by the next sign-in.
    if (storesFriends) {
        static_cast<void>(presence::StoreCachedFriends(storage, hardDiskKey, user, lists->friendsVersion,
                                                       std::span(lists->friends).first(lists->friendCount)));
    }
    if (storesMuted) {
        static_cast<void>(presence::StoreCachedMutedUsers(storage, hardDiskKey, user, lists->muteVersion,
                                                          std::span(lists->mutedUsers).first(lists->mutedUserCount)));
    }
}

// Writes a port's friends list from its client once the list's watching has ended, and its mute list after each
// change: the ones the hard disk no longer matches.
void StoreClientLists(size_t port, const online::keys::ConsoleKey &hardDiskKey)
{
    PortFriends &state = ports[port];
    if (state.client == nullptr)
        return;
    online::ticket_cache::CacheStorage &storage = GetCacheStorage();
    // A list that cannot be written is fetched again by the next sign-in.
    if (state.isFriendsListStale && !state.isWatched) {
        state.isFriendsListStale = false;
        static_cast<void>(presence::StoreCachedFriends(storage, hardDiskKey, state.user, state.client->GetListVersion(), state.client->GetAllFriends()));
    }
    if (state.isMuteListStale) {
        state.isMuteListStale = false;
        static_cast<void>(presence::StoreCachedMutedUsers(storage, hardDiskKey, state.user, state.client->GetMuteVersion(),
                                                          state.client->GetMutedUsers()));
    }
}

// --- Notifications

// The newest invitation among the list's entries; 0 for none.
uint64_t FindNewestInviteTime(const presence::Friends &client)
{
    uint64_t newest = 0;
    for (const presence::FriendEntry &entry : client.GetFriends()) {
        presence::FriendEntry view = presence::MakeFriendView(entry);
        if ((view.state & presence::FRIEND_RECEIVED_INVITE) != 0)
            newest = std::max(newest, std::max<uint64_t>(view.inviteTime, 1));
    }
    return newest;
}

void TellInvite(size_t port)
{
    ports[port].hasNewInvite = true;
    PushPortEvent(EventKind::INVITE_RECEIVED, port, Result::SUCCESS);
}

// An invitation is told once: from the list while it is watched, where the invitation shows with its session, and
// from the service's count of the user's invitations while it is not.
void WatchInvites(SignIn *signIn, size_t port, bool hasListChanged)
{
    PortFriends &state = ports[port];
    presence::NotificationSet &notifications = signIn->users.GetNotifications(port);
    uint32_t count = notifications.GetInviteCount();
    if (state.isOpen && state.isWatched) {
        state.seenInviteCount = count;
        uint64_t newest = hasListChanged ? FindNewestInviteTime(*state.client) : 0;
        if (newest > state.newestInviteTime) {
            state.newestInviteTime = newest;
            TellInvite(port);
        }
        return;
    }
    if (count != state.seenInviteCount) {
        bool hasGrown = count > state.seenInviteCount;
        state.seenInviteCount = count;
        if (hasGrown && notifications.HasInvite())
            TellInvite(port);
    }
}

}  // namespace

// --- The friends' part of the sign-in (live/sign_in.h)

void LoadListsForSignIn(const std::array<UserId, PORT_COUNT> &users)
{
    SignIn *signIn = GetSignIn();
    // Without room for the lists the sign-in names no version and the service sends them whole.
    std::unique_ptr<LoadedLists> loaded(new (std::nothrow) LoadedLists);
    if (loaded != nullptr)
        presence::LoadCachedLists(GetCacheStorage(), GetConsoleAccess().ReadIdentity().hardDiskKey, users, loaded->friends, loaded->mutedUsers);
    ServiceLock lock;
    for (size_t port = 0; port < users.size(); port++) {
        PortFriends &state = ports[port];
        state.namedFriendsVersion = 0;
        state.namedMuteVersion = 0;
        if (loaded == nullptr) {
            signIn->users.SetCachedLists(port, 0, {}, 0, {});
            continue;
        }
        const presence::CachedFriends &friends = loaded->friends[port];
        const presence::CachedMutedUsers &muted = loaded->mutedUsers[port];
        state.namedFriendsVersion = friends.version;
        state.namedMuteVersion = muted.version;
        // A list without a version cannot be named to the service, which then sends the list.
        signIn->users.SetCachedLists(port, friends.version, std::span(friends.friends).first(friends.version != 0 ? friends.count : 0), muted.version,
                                     std::span(muted.users).first(muted.version != 0 ? muted.count : 0));
    }
}

// A list the reply brought is one whose version is not the one the sign-in named. A user for whom neither names a
// list has none on the disk and none to write.
void BeginFriendsOfSignIn()
{
    SignIn *signIn = GetSignIn();
    for (size_t port = 0; port < ports.size(); port++) {
        PortFriends &state = ports[port];
        state.hasNewInvite = false;
        state.seenInviteCount = 0;
        state.newestInviteTime = 0;
        if (!HasOwnUser(port))
            continue;
        const presence::UserPresence &held = signIn->users.GetUser(port);
        if (!held.answered)
            continue;
        state.isReplyFriendsListNew = held.friendsVersion != state.namedFriendsVersion;
        state.isReplyMuteListNew = held.muteVersion != state.namedMuteVersion;
        if (state.isReplyFriendsListNew || state.isReplyMuteListNew)
            NoteDiskWork();
    }
}

void StepFriends(logon::Milliseconds now)
{
    SignIn *signIn = GetSignIn();
    for (size_t port = 0; port < ports.size(); port++) {
        PortFriends &state = ports[port];
        bool hasListChanged = false;
        if (state.isOpen) {
            state.client->Update(now);
            if (state.isChangeRunning && state.client->GetChangeResult() != presence::ChangeResult::RUNNING)
                EndChange(port, ResultOfChange(state.client->GetChangeResult(), *state.client));
            if (state.isNameRequestRunning && state.client->GetNameRequestResult() != presence::ChangeResult::RUNNING) {
                EndNameRequest(port, ResultOfChange(state.client->GetNameRequestResult(), state.client->GetNameRequestCode(),
                                                    state.client->GetNameRequestCall()));
            }
            hasListChanged = state.client->TakeChanged();
            if (hasListChanged) {
                // What a watched list takes in is what the hard disk is to hold once the watching ends.
                state.isFriendsListStale = state.isFriendsListStale || state.isWatched;
                PushPortEvent(EventKind::FRIENDS_CHANGED, port, Result::SUCCESS);
            }
            if (state.client->TakeMuteChanged()) {
                state.isMuteListStale = true;
                NoteDiskWork();
            }
        }
        if (IsSignedIn() && HasOwnUser(port))
            WatchInvites(signIn, port, hasListChanged);
    }
}

void EndFriendsOfSignIn()
{
    for (size_t port = 0; port < ports.size(); port++) {
        PortFriends &state = ports[port];
        if (!state.isOpen)
            continue;
        state.client->Stop();
        state.isOpen = false;
        state.isWatched = false;
        if (state.isChangeRunning)
            EndChange(port, Result::NOT_SIGNED_IN);
        if (state.isNameRequestRunning)
            EndNameRequest(port, Result::NOT_SIGNED_IN);
        if (state.isFriendsListStale || state.isMuteListStale)
            NoteDiskWork();
    }
}

void RunFriendsDiskWork()
{
    if (!hasDiskWork)
        return;
    hasDiskWork = false;
    online::keys::ConsoleKey hardDiskKey = GetConsoleAccess().ReadIdentity().hardDiskKey;
    std::unique_ptr<ReplyLists> lists;
    for (size_t port = 0; port < ports.size(); port++) {
        PortFriends &state = ports[port];
        if (state.isReplyFriendsListNew || state.isReplyMuteListNew) {
            if (lists == nullptr)
                lists.reset(new (std::nothrow) ReplyLists);
            if (lists != nullptr)
                StoreReplyLists(port, hardDiskKey, lists.get());
            state.isReplyFriendsListNew = false;
            state.isReplyMuteListNew = false;
        }
        StoreClientLists(port, hardDiskKey);
    }
}

void ForgetFriends()
{
    for (PortFriends &state : ports) {
        delete state.client;
        state = PortFriends{};
    }
    hasDiskWork = false;
}

// --- The friends list

Result WatchFriends(int port)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPort(port, &why);
    if (client == nullptr)
        return why;
    client->SetFetching(true);
    ports[static_cast<size_t>(port)].isWatched = true;
    return Result::SUCCESS;
}

void StopWatchingFriends(int port)
{
    if (port < 0 || port >= PORT_COUNT)
        return;
    PortFriends &state = ports[static_cast<size_t>(port)];
    if (!state.isOpen || !state.isWatched)
        return;
    ServiceLock lock;
    state.client->SetFetching(false);
    state.isWatched = false;
    if (state.isFriendsListStale)
        NoteDiskWork();
}

size_t GetFriends(int port, std::span<Friend> friends)
{
    if (GetSignIn() == nullptr)
        return 0;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPort(port, &why);
    if (client == nullptr)
        return 0;
    std::span<const presence::FriendEntry> entries = client->GetFriends();
    size_t count = std::min(entries.size(), friends.size());
    for (size_t index = 0; index < count; index++)
        friends[index] = ToFriend(entries[index]);
    return count;
}

Result RequestFriend(int port, UserId user)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPortForChange(port, &why);
    return client != nullptr ? TakeChangeStart(port, client->RequestFriend(user, GetFrameTime())) : why;
}

// The private client refuses a list that is not fetched as one that is not kept; a title is told apart from a
// missing sign-in. The request has a result of its own, beside the user's other changes.
Result RequestFriendByGamertag(int port, std::string_view gamertag)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPort(port, &why);
    if (client == nullptr)
        return why;
    PortFriends &state = ports[static_cast<size_t>(port)];
    if (state.isNameRequestRunning)
        return Result::BUSY;
    if (!gamertag.empty() && gamertag.size() <= presence::MAXIMUM_NAMED_GAMERTAG_BYTES && !state.isWatched)
        return Result::FAILED;
    presence::ChangeResult started = client->RequestFriendByGamertag(gamertag, GetFrameTime());
    if (started != presence::ChangeResult::RUNNING)
        return ResultOfChange(started, client->GetNameRequestCode(), client->GetNameRequestCall());
    state.isNameRequestRunning = true;
    state.nameRequestResult = Result::RUNNING;
    return Result::SUCCESS;
}

Result GetGamertagRequestResult(int port)
{
    if (port < 0 || port >= PORT_COUNT)
        return Result::INVALID_ARGUMENT;
    return ports[static_cast<size_t>(port)].nameRequestResult;
}

Result AnswerFriendRequest(int port, UserId user, RequestAnswer answer)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPortForChange(port, &why);
    if (client == nullptr)
        return why;
    if (answer == RequestAnswer::ACCEPT)
        return TakeChangeStart(port, client->AcceptRequest(user, GetFrameTime()));
    return TakeChangeStart(port, client->DeclineRequest(user, answer == RequestAnswer::BLOCK, GetFrameTime()));
}

Result RemoveFriend(int port, UserId user)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPortForChange(port, &why);
    return client != nullptr ? TakeChangeStart(port, client->RemoveFriend(user, GetFrameTime())) : why;
}

Result GetFriendsRequestResult(int port)
{
    if (port < 0 || port >= PORT_COUNT)
        return Result::INVALID_ARGUMENT;
    return ports[static_cast<size_t>(port)].changeResult;
}

// --- Invitations

Result InviteFriends(int port, const SessionId &session, std::span<const UserId> friends)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPortForChange(port, &why);
    return client != nullptr ? TakeChangeStart(port, client->InviteFriends(ToSessionId(session), friends, GetFrameTime())) : why;
}

Result RevokeInvites(int port, const SessionId &session, std::span<const UserId> friends)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPortForChange(port, &why);
    return client != nullptr ? TakeChangeStart(port, client->RevokeInvites(ToSessionId(session), friends, GetFrameTime())) : why;
}

// The record of an invitation to another title is written before the answer is sent, without the lock; the answer
// is not sent when the record cannot be written.
Result AnswerInvite(int port, UserId inviter, InviteAnswer answer)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    presence::AcceptedInvite record;
    bool needsRecord = false;
    {
        ServiceLock lock;
        Result why = Result::FAILED;
        presence::Friends *client = OpenPortForChange(port, &why);
        if (client == nullptr)
            return why;
        needsRecord = answer == InviteAnswer::ACCEPT && client->NeedsAcceptRecord(inviter);
        if (needsRecord) {
            SignIn *signIn = GetSignIn();
            record.acceptedBy = ports[static_cast<size_t>(port)].user;
            record.inviter = presence::MakeFriendView(*client->FindFriend(inviter));
            record.acceptTime = signIn->environment->GetSystemTime();
            for (size_t index = 0; index < record.userIds.size(); index++) {
                record.userIds[index] = signIn->logon.GetUsers()[index].userId;
                record.userFlags[index] = signIn->logon.GetUsers()[index].userFlags & logon::USER_FLAG_GUEST_MASK;
            }
        }
    }
    if (needsRecord && !presence::StoreAcceptedInvite(GetCacheStorage(), GetConsoleAccess().ReadIdentity().hardDiskKey, record))
        return Result::FAILED;
    ServiceLock lock;
    return TakeChangeStart(port, ports[static_cast<size_t>(port)].client->AnswerInvite(inviter, answer == InviteAnswer::ACCEPT, GetFrameTime()));
}

bool TakeAcceptedInvite(AcceptedInvite *invite)
{
    online::keys::ConsoleAccess &console = GetConsoleAccess();
    presence::AcceptedInvite record;
    if (!presence::TakeAcceptedInvite(GetCacheStorage(), console.ReadIdentity().hardDiskKey, console.ReadTitleIdentity().titleId, GetSystemTime(),
                                      &record))
        return false;
    *invite = AcceptedInvite{};
    invite->acceptedBy = record.acceptedBy;
    // The record holds the friend as the accepting title's list showed it.
    invite->inviter = ToFriend(record.inviter);
    invite->acceptTime = record.acceptTime;
    for (size_t port = 0; port < invite->users.size(); port++) {
        invite->users[port] = record.userIds[port];
        invite->guestNumbers[port] = static_cast<uint8_t>(record.userFlags[port] & logon::USER_FLAG_GUEST_MASK);
    }
    return true;
}

// --- Notifications

uint32_t GetNotifications(int port)
{
    if (port < 0 || port >= PORT_COUNT || GetSignIn() == nullptr)
        return 0;
    ServiceLock lock;
    size_t index = static_cast<size_t>(port);
    if (!HasOwnUser(index))
        return 0;
    const PortFriends &state = ports[index];
    presence::NotificationSet &waiting = GetSignIn()->users.GetNotifications(index);
    uint32_t queues = waiting.GetQueueFlags();
    uint32_t notifications = state.hasNewInvite ? NOTIFICATION_NEW_INVITE : 0;
    if ((queues & presence::QUEUE_FRIEND_REQUESTS) != 0)
        notifications |= NOTIFICATION_FRIEND_REQUEST;
    // The service's mark that an invitation waits counts while the list is not watched; a watched list shows the
    // invitation itself, until it is answered.
    bool isListWatched = state.isOpen && state.isWatched;
    if ((queues & presence::QUEUE_INVITES) != 0 || (!isListWatched && waiting.HasInvite()))
        notifications |= NOTIFICATION_INVITE;
    if (!state.isOpen)
        return notifications;
    // What the list has taken from the queues still waits for the user's answer.
    for (const presence::FriendEntry &entry : state.client->GetFriends()) {
        presence::FriendEntry view = presence::MakeFriendView(entry);
        if ((view.state & presence::FRIEND_RECEIVED_REQUEST) != 0)
            notifications |= NOTIFICATION_FRIEND_REQUEST;
        if ((view.state & presence::FRIEND_RECEIVED_INVITE) != 0)
            notifications |= NOTIFICATION_INVITE;
    }
    return notifications;
}

void AcknowledgeNewInvite(int port)
{
    if (port >= 0 && port < PORT_COUNT)
        ports[static_cast<size_t>(port)].hasNewInvite = false;
}

// --- Muted users

size_t GetMutedUsers(int port, std::span<UserId> users)
{
    if (GetSignIn() == nullptr)
        return 0;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPort(port, &why);
    if (client == nullptr)
        return 0;
    std::span<const uint64_t> muted = client->GetMutedUsers();
    size_t count = std::min(muted.size(), users.size());
    std::copy_n(muted.begin(), count, users.begin());
    return count;
}

Result MuteUser(int port, UserId user)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPortForChange(port, &why);
    return client != nullptr ? TakeChangeStart(port, client->MuteUser(user, GetFrameTime())) : why;
}

Result UnmuteUser(int port, UserId user)
{
    if (GetSignIn() == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    Result why = Result::FAILED;
    presence::Friends *client = OpenPortForChange(port, &why);
    return client != nullptr ? TakeChangeStart(port, client->UnmuteUser(user, GetFrameTime())) : why;
}

}  // namespace xodk::live
