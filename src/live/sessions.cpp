// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of the sessions between consoles (<xodk/live/sessions.hpp>), on the sign-in of live.cpp: two clients
// of the matchmaking service (online/matchmaking/matchmaking.h), one for the sessions the console hosts and one for
// its searches, so that a search runs beside a create, update or delete; the registered keys and the associations
// with other consoles (online/sessions/peers.h); and the quality measurements (online/sessions/quality.h). A title's
// sockets reach the associations through the network stack, not through this file (live/services.h).
//
// What a title is told beyond each call's result is worked out once in each live::Update (StepSessions): a request
// that ended, a lookup that is done, and what changed in the table of associations since the step before. The
// associations change on the network's thread too, so the table is compared with a copy kept here; a change the
// title's own call makes is taken into the copy without an event.
//
// After a new sign-in the console has another address, and a host drops the key exchange of a console that names
// its old one. Each session the console hosts is therefore advertised again, as an update with the slots it was last
// given, before the title's next create, update or delete.

#include <xodk/live/sessions.hpp>

#include <algorithm>
#include <cstring>
#include "live/sign_in.h"

namespace xodk::live {

namespace logon = online::logon;
namespace matchmaking = online::matchmaking;
namespace services = online::services;
namespace sessions = online::sessions;

static_assert(sizeof(SessionId) == sizeof(sessions::SessionId) && sizeof(SessionKey) == sizeof(sessions::SessionKey));
static_assert(sizeof(ConsoleAddress) == sizeof(sessions::ConsoleAddress));
static_assert(sizeof(network::Ipv4Address) == sizeof(sessions::SecureAddress));
static_assert(MAX_HOSTED_SESSIONS == matchmaking::KEPT_SESSIONS && MAX_SESSION_KEYS == sessions::DEFAULT_KEY_TABLE_ENTRIES);
static_assert(MAX_CONSOLES == sessions::MAXIMUM_PEER_ASSOCIATIONS && MAX_DATAGRAM_BYTES == online::gateway::MAXIMUM_DATA_BYTES);
static_assert(MAX_QUALITY_DATA_BYTES == sessions::MAXIMUM_QUALITY_DATA_BYTES && MAX_QUALITY_TARGETS == sessions::MAXIMUM_LOOKUP_TARGETS);
static_assert(MAX_QUALITY_PROBES == sessions::MAXIMUM_PROBES && MIN_SEARCH_REPLY_BYTES == matchmaking::HOST_REPLY_BYTES);
static_assert(MAX_ATTRIBUTE_TEXT_BYTES == matchmaking::SERVICE_STRING_CHARACTERS && MAX_ATTRIBUTE_BLOB_BYTES == matchmaking::SERVICE_BLOB_BYTES);
static_assert(MakeAttributeId(AttributeKind::TEXT, 0) == matchmaking::ATTRIBUTE_STRING);
static_assert(MakeAttributeId(AttributeKind::BLOB, 0) == matchmaking::ATTRIBUTE_BLOB);
static_assert(MakeAttributeId(AttributeKind::NONE, 0) == matchmaking::ATTRIBUTE_NULL);
static_assert(static_cast<int>(ConnectStatus::LOST) == static_cast<int>(sessions::ConnectStatus::LOST));
static_assert(static_cast<int>(ConnectStatus::CONNECTED) == static_cast<int>(sessions::ConnectStatus::CONNECTED));

namespace {

// --- Bytes between the title's types and the online area's

// The online area's array of bytes for one of the title's, and back: the same bytes.
template <typename To, typename From>
To CopyBytes(const From &from)
{
    static_assert(sizeof(To) == sizeof(From));
    To to;
    std::memcpy(&to, &from, sizeof(To));
    return to;
}

sessions::SessionId ToSessionId(const SessionId &session)
{
    return CopyBytes<sessions::SessionId>(session);
}

sessions::SecureAddress ToSecureAddress(network::Ipv4Address address)
{
    return CopyBytes<sessions::SecureAddress>(address);
}

// --- The matchmaking service's results as a title gets them

// The result of a request that did not start or that ended, from its client.
Result ResultOfRequest(matchmaking::Result result, const matchmaking::Matchmaking &client)
{
    switch (result) {
    case matchmaking::Result::RUNNING:
        return Result::RUNNING;
    case matchmaking::Result::DONE:
        return Result::SUCCESS;
    case matchmaking::Result::NOT_SIGNED_IN:
        return Result::NOT_SIGNED_IN;
    case matchmaking::Result::SERVICE_UNAVAILABLE:
        return Result::SERVICE_NOT_GRANTED;
    case matchmaking::Result::BUSY:
        return Result::BUSY;
    case matchmaking::Result::INVALID_ATTRIBUTE:
        return client.GetCode() == matchmaking::CODE_INVALID_DATA_TYPE ? Result::INVALID_ARGUMENT : Result::TOO_LARGE;
    case matchmaking::Result::REQUEST_TOO_LARGE:
        return Result::TOO_LARGE;
    case matchmaking::Result::UNKNOWN_SESSION:
        return Result::INVALID_ARGUMENT;
    case matchmaking::Result::THROTTLED:
        return Result::THROTTLED;
    case matchmaking::Result::SERVICE_FAILED:
        return ResultOfServiceCode(client.GetCode());
    case matchmaking::Result::REQUEST_FAILED:
        break;
    case matchmaking::Result::IDLE:
    case matchmaking::Result::REPLY_REFUSED:
        return Result::FAILED;
    }
    // The request got no reply: how its connection to the service ended says why.
    if (client.GetCode() == services::CODE_THROTTLED)
        return Result::THROTTLED;
    return ResultOfCall(client.GetCallResult());
}

// What a call that starts a request answers: SUCCESS for a request that is under way.
Result ResultOfStart(matchmaking::Result started, const matchmaking::Matchmaking &client)
{
    return started == matchmaking::Result::RUNNING ? Result::SUCCESS : ResultOfRequest(started, client);
}

matchmaking::Slots ToClientSlots(const SessionSlots &slots)
{
    matchmaking::Slots converted;
    converted.publicOpen = slots.publicOpen;
    converted.publicFilled = slots.publicFilled;
    converted.privateOpen = slots.privateOpen;
    converted.privateFilled = slots.privateFilled;
    return converted;
}

using ClientAttributes = std::array<matchmaking::Attribute, MAX_ATTRIBUTES>;

// The attributes as the client takes them. A session's keep their ids and must each be of its id's kind; a query's
// parameters carry their kinds alone. SUCCESS, INVALID_ARGUMENT or TOO_LARGE.
Result ConvertAttributes(std::span<const Attribute> attributes, bool areParameters, ClientAttributes *converted)
{
    if (attributes.size() > MAX_ATTRIBUTES)
        return Result::TOO_LARGE;
    for (size_t index = 0; index < attributes.size(); index++) {
        const Attribute &attribute = attributes[index];
        uint32_t kindBits = MakeAttributeId(attribute.kind, 0);
        if (!areParameters && (attribute.kind == AttributeKind::NONE || (attribute.id & matchmaking::ATTRIBUTE_TYPE_MASK) != kindBits))
            return Result::INVALID_ARGUMENT;
        if (attribute.kind == AttributeKind::TEXT && attribute.text.size() >= MAX_ATTRIBUTE_TEXT_BYTES)
            return Result::TOO_LARGE;
        if (attribute.kind == AttributeKind::BLOB && attribute.blob.size() > MAX_ATTRIBUTE_BLOB_BYTES)
            return Result::TOO_LARGE;
        matchmaking::Attribute &target = (*converted)[index];
        target = matchmaking::Attribute{};
        target.id = areParameters ? kindBits : attribute.id;
        target.integer = attribute.integer;
        target.text = attribute.text;
        target.blob = attribute.blob;
    }
    return Result::SUCCESS;
}

// --- The sessions the console hosts

struct HostedSession {
    bool used = false;
    Session session{};
    SessionSlots slots;             // as the last create or update gave them
    bool needsAdvertising = false;  // a sign-in came since the service was last told where the console is
    uint32_t order = 0;             // of its creation: the highest is the newest
};

std::array<HostedSession, MAX_HOSTED_SESSIONS> hostedSessions{};
uint32_t nextHostedOrder = 1;

// The request of the host's client that is under way.
enum class HostRequest : uint8_t {
    NONE,
    CREATE,
    UPDATE,
    DELETE,
    ADVERTISE,  // Live's own update of a hosted session after a new sign-in
};

HostRequest hostRequest = HostRequest::NONE;
// The session an update, a delete or an advertisement is about, and the slots a create or an update carries.
SessionId requestSession{};
SessionSlots requestSlots;
// How the title's last create, update or delete ended.
Result sessionRequestResult = Result::SUCCESS;

HostedSession *FindHostedSession(const SessionId &session)
{
    for (HostedSession &hosted : hostedSessions) {
        if (hosted.used && hosted.session.id == session)
            return &hosted;
    }
    return nullptr;
}

// Takes a session the service made into the list. With the list full the oldest one makes room, as the client keeps
// the newest sessions' ids for updates and deletes.
void AddHostedSession(const matchmaking::SessionInfo &created, const SessionSlots &slots)
{
    Session session{CopyBytes<SessionId>(created.sessionId), CopyBytes<SessionKey>(created.key)};
    HostedSession *place = FindHostedSession(session.id);
    if (place == nullptr) {
        place = &hostedSessions[0];
        for (HostedSession &hosted : hostedSessions) {
            if (!hosted.used) {
                place = &hosted;
                break;
            }
            if (hosted.order < place->order)
                place = &hosted;
        }
    }
    *place = HostedSession{};
    place->used = true;
    place->session = session;
    place->slots = slots;
    place->order = nextHostedOrder++;
}

void PushSessionEvent(EventKind kind, Result result, const SessionId &session)
{
    Event event{};
    event.kind = kind;
    event.result = result;
    event.session = session;
    PushEvent(event);
}

// The title's request ended: its result is kept and told.
void EndSessionRequest(Result result, const SessionId &session)
{
    hostRequest = HostRequest::NONE;
    sessionRequestResult = result;
    PushSessionEvent(EventKind::SESSION_REQUEST_DONE, result, session);
}

// The host's client has ended a request: what it made of the hosted sessions, and what the title is told.
void TakeHostRequestEnd(SignIn *signIn)
{
    if (hostRequest == HostRequest::NONE || signIn->host.GetResult() == matchmaking::Result::RUNNING)
        return;
    Result result = ResultOfRequest(signIn->host.GetResult(), signIn->host);
    HostedSession *hosted = FindHostedSession(requestSession);
    switch (hostRequest) {
    case HostRequest::CREATE: {
        const matchmaking::SessionInfo &created = signIn->host.GetSession();
        if (result == Result::SUCCESS && !created.hasSession)
            result = Result::FAILED;
        if (result == Result::SUCCESS) {
            AddHostedSession(created, requestSlots);
            requestSession = CopyBytes<SessionId>(created.sessionId);
        }
        EndSessionRequest(result, requestSession);
        break;
    }
    case HostRequest::UPDATE:
        // An update names the console's address as well, so the session needs no advertising after it.
        if (result == Result::SUCCESS && hosted != nullptr) {
            hosted->slots = requestSlots;
            hosted->needsAdvertising = false;
        }
        EndSessionRequest(result, requestSession);
        break;
    case HostRequest::DELETE:
        EndSessionRequest(result, requestSession);
        break;
    case HostRequest::ADVERTISE:
        hostRequest = HostRequest::NONE;
        if (hosted == nullptr)
            break;
        if (result == Result::SUCCESS) {
            hosted->needsAdvertising = false;
            PushSessionEvent(EventKind::HOSTED_SESSION_ADVERTISED, Result::SUCCESS, requestSession);
        } else {
            *hosted = HostedSession{};
            PushSessionEvent(EventKind::HOSTED_SESSION_LOST, result, requestSession);
        }
        break;
    case HostRequest::NONE:
        break;
    }
}

// Starts advertising the oldest hosted session that a new sign-in left at the console's old address, when the
// host's client is free. A session whose update cannot start is lost.
void AdvertiseNextSession(SignIn *signIn, logon::Milliseconds now)
{
    if (!IsSignedIn() || hostRequest != HostRequest::NONE)
        return;
    HostedSession *next = nullptr;
    for (HostedSession &hosted : hostedSessions) {
        if (hosted.used && hosted.needsAdvertising && (next == nullptr || hosted.order < next->order))
            next = &hosted;
    }
    if (next == nullptr)
        return;
    SessionId session = next->session.id;
    matchmaking::Result started = signIn->host.StartUpdate(ToSessionId(session), ToClientSlots(next->slots), {}, now);
    if (started == matchmaking::Result::RUNNING) {
        hostRequest = HostRequest::ADVERTISE;
        requestSession = session;
        Log(LogLevel::STEPS, "a hosted session is advertised again at the console's new address");
        return;
    }
    *next = HostedSession{};
    PushSessionEvent(EventKind::HOSTED_SESSION_LOST, ResultOfRequest(started, signIn->host), session);
}

// --- Searches

// True while a search runs; how the last one ended and how many sessions it found.
bool isSearchRunning = false;
Result searchResult = Result::SUCCESS;
size_t searchResultCount = 0;

void EndSearch(Result result, size_t resultCount)
{
    isSearchRunning = false;
    searchResult = result;
    searchResultCount = resultCount;
    Event event{};
    event.kind = EventKind::SEARCH_DONE;
    event.result = result;
    PushEvent(event);
}

void TakeSearchEnd(SignIn *signIn)
{
    if (!isSearchRunning || signIn->search.GetResult() == matchmaking::Result::RUNNING)
        return;
    Result result = ResultOfRequest(signIn->search.GetResult(), signIn->search);
    size_t count = 0;
    if (result == Result::SUCCESS) {
        matchmaking::SearchResultReader reader = signIn->search.GetResults();
        matchmaking::SearchResult found;
        while (reader.ReadNext(&found))
            count++;
    }
    EndSearch(result, count);
}

// The session at a place of the last search's results; false when there is none.
bool ReadSearchResult(SignIn *signIn, size_t index, matchmaking::SearchResult *found)
{
    if (index >= searchResultCount)
        return false;
    matchmaking::SearchResultReader reader = signIn->search.GetResults();
    for (size_t place = 0; place <= index; place++) {
        if (!reader.ReadNext(found))
            return false;
    }
    return true;
}

// --- The consoles the title is connected to

// The table of associations as the title was last told about it, by the table's slots.
struct KnownConsole {
    bool known = false;
    sessions::SecureAddress address{};
    sessions::ConnectStatus status = sessions::ConnectStatus::IDLE;
};

std::array<KnownConsole, MAX_CONSOLES> knownConsoles{};

void PushConsoleEvent(EventKind kind, const sessions::SecureAddress &address)
{
    Event event{};
    event.kind = kind;
    event.console = CopyBytes<network::Ipv4Address>(address);
    PushEvent(event);
}

// Takes the table of associations into the copy. With report, each console that became connected since the last
// look leaves its event, and so does each one that is lost or gone and was not lost at the last look, whatever it
// was then: an exchange that started and failed between two looks is a console lost like any other.
void WatchConsoles(SignIn *signIn, bool report)
{
    for (size_t slot = 0; slot < knownConsoles.size(); slot++) {
        KnownConsole &console = knownConsoles[slot];
        sessions::SecureAddress address{};
        sessions::ConnectStatus status = sessions::ConnectStatus::LOST;
        bool inUse = signIn->peers.GetAssociation(slot, &address, &status);
        // An association that is gone, or whose slot another one has taken since.
        if (console.known && (!inUse || address != console.address)) {
            if (report && console.status != sessions::ConnectStatus::LOST)
                PushConsoleEvent(EventKind::CONSOLE_LOST, console.address);
            console = KnownConsole{};
        }
        if (!inUse)
            continue;
        if (!console.known) {
            console.known = true;
            console.address = address;
            console.status = sessions::ConnectStatus::IDLE;
        }
        if (report && status == sessions::ConnectStatus::CONNECTED && console.status != sessions::ConnectStatus::CONNECTED)
            PushConsoleEvent(EventKind::CONSOLE_CONNECTED, address);
        if (report && status == sessions::ConnectStatus::LOST && console.status != sessions::ConnectStatus::LOST)
            PushConsoleEvent(EventKind::CONSOLE_LOST, address);
        console.status = status;
    }
}

// --- Quality lookups

// A lookup the title started: its number for the title, the quality layer's, and whether its end was told.
struct Lookup {
    bool used = false;
    uint32_t number = 0;
    sessions::LookupHandle handle = sessions::NO_LOOKUP;
    bool isDoneTold = false;
};

std::array<Lookup, sessions::MAXIMUM_LOOKUPS> lookups{};
uint32_t nextLookupNumber = 1;

Lookup *FindLookup(uint32_t number)
{
    for (Lookup &lookup : lookups) {
        if (lookup.used && lookup.number == number)
            return &lookup;
    }
    return nullptr;
}

void ReportLookups(SignIn *signIn)
{
    for (Lookup &lookup : lookups) {
        if (!lookup.used || lookup.isDoneTold || signIn->quality.GetPendingCount(lookup.handle) != 0)
            continue;
        lookup.isDoneTold = true;
        Event event{};
        event.kind = EventKind::QUALITY_LOOKUP_DONE;
        event.lookup = lookup.number;
        PushEvent(event);
    }
}

}  // namespace

// --- The sessions' part of the sign-in (live/sign_in.h)

void StepSessions(logon::Milliseconds now)
{
    SignIn *signIn = GetSignIn();
    static_cast<void>(signIn->host.Update(now));
    static_cast<void>(signIn->search.Update(now));
    signIn->peers.Update(now);
    signIn->quality.Update(now);
    TakeHostRequestEnd(signIn);
    TakeSearchEnd(signIn);
    AdvertiseNextSession(signIn, now);
    ReportLookups(signIn);
    WatchConsoles(signIn, true);
}

void BeginSessionsOfSignIn()
{
    for (HostedSession &hosted : hostedSessions)
        hosted.needsAdvertising = hosted.used;
}

void EndSessionsOfSignIn(logon::Milliseconds now, bool byTitle)
{
    SignIn *signIn = GetSignIn();
    if (hostRequest != HostRequest::NONE) {
        signIn->host.Cancel();
        // A session whose advertisement was cut short is advertised with the next sign-in.
        if (hostRequest == HostRequest::ADVERTISE)
            hostRequest = HostRequest::NONE;
        else
            EndSessionRequest(Result::NOT_SIGNED_IN, requestSession);
    }
    if (isSearchRunning) {
        signIn->search.Cancel();
        EndSearch(Result::NOT_SIGNED_IN, 0);
    }
    // What changed before the sign-in ended is told; the associations then end with the sign-in, each console told.
    WatchConsoles(signIn, true);
    signIn->peers.Update(now);
    WatchConsoles(signIn, !byTitle);
}

void ForgetSessions()
{
    hostedSessions = {};
    hostRequest = HostRequest::NONE;
    sessionRequestResult = Result::SUCCESS;
    isSearchRunning = false;
    searchResult = Result::SUCCESS;
    searchResultCount = 0;
    knownConsoles = {};
    lookups = {};
}

// --- A session and where its consoles are

ConsoleAddress GetOwnConsoleAddress()
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return ConsoleAddress{};
    ServiceLock lock;
    return CopyBytes<ConsoleAddress>(signIn->peers.GetOwnAddress());
}

// --- Hosting a session

Result StartCreateSession(const SessionOptions &options)
{
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    if (hostRequest != HostRequest::NONE)
        return Result::BUSY;
    ClientAttributes attributes;
    Result converted = ConvertAttributes(options.attributes, false, &attributes);
    if (converted != Result::SUCCESS)
        return converted;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    matchmaking::Result started =
        signIn->host.StartCreate(ToClientSlots(options.slots), std::span(attributes).first(options.attributes.size()), GetFrameTime());
    if (started == matchmaking::Result::RUNNING) {
        hostRequest = HostRequest::CREATE;
        requestSession = SessionId{};
        requestSlots = options.slots;
        sessionRequestResult = Result::RUNNING;
    }
    return ResultOfStart(started, signIn->host);
}

Result StartUpdateSession(const SessionId &session, const SessionOptions &options)
{
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    if (hostRequest != HostRequest::NONE)
        return Result::BUSY;
    if (FindHostedSession(session) == nullptr)
        return Result::INVALID_ARGUMENT;
    ClientAttributes attributes;
    Result converted = ConvertAttributes(options.attributes, false, &attributes);
    if (converted != Result::SUCCESS)
        return converted;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    matchmaking::Result started = signIn->host.StartUpdate(ToSessionId(session), ToClientSlots(options.slots),
                                                           std::span(attributes).first(options.attributes.size()), GetFrameTime());
    if (started == matchmaking::Result::RUNNING) {
        hostRequest = HostRequest::UPDATE;
        requestSession = session;
        requestSlots = options.slots;
        sessionRequestResult = Result::RUNNING;
    }
    return ResultOfStart(started, signIn->host);
}

Result StartDeleteSession(const SessionId &session)
{
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    if (hostRequest != HostRequest::NONE)
        return Result::BUSY;
    HostedSession *hosted = FindHostedSession(session);
    if (hosted == nullptr)
        return Result::INVALID_ARGUMENT;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    matchmaking::Result started = signIn->host.StartDelete(ToSessionId(session), GetFrameTime());
    // The client stops keeping the session once its message is built, whether the request then starts or not.
    if (!signIn->host.IsKeptSession(ToSessionId(session)))
        *hosted = HostedSession{};
    if (started == matchmaking::Result::RUNNING) {
        hostRequest = HostRequest::DELETE;
        requestSession = session;
        sessionRequestResult = Result::RUNNING;
    }
    return ResultOfStart(started, signIn->host);
}

Result GetSessionRequestResult()
{
    return sessionRequestResult;
}

bool GetHostedSession(Session *session)
{
    const HostedSession *newest = nullptr;
    for (const HostedSession &hosted : hostedSessions) {
        if (hosted.used && (newest == nullptr || hosted.order > newest->order))
            newest = &hosted;
    }
    if (newest == nullptr)
        return false;
    *session = newest->session;
    return true;
}

// --- Searching

size_t GetSearchReplyBytes(size_t maximumResults, std::span<const AttributeKind> returnedKinds)
{
    std::array<matchmaking::ResultColumn, MAX_ATTRIBUTES> columns;
    size_t count = std::min(returnedKinds.size(), columns.size());
    for (size_t index = 0; index < count; index++) {
        columns[index].type = MakeAttributeId(returnedKinds[index], 0);
        columns[index].maximumLength = returnedKinds[index] == AttributeKind::TEXT ? MAX_ATTRIBUTE_TEXT_BYTES : MAX_ATTRIBUTE_BLOB_BYTES;
    }
    return std::max(MIN_SEARCH_REPLY_BYTES, matchmaking::GetSearchReplyBytes(maximumResults, std::span(columns).first(count)));
}

Result StartSearch(const SearchOptions &options)
{
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    if (isSearchRunning)
        return Result::BUSY;
    if (options.maximumResults < 1 || options.maximumResults > MAX_SEARCH_RESULTS)
        return Result::INVALID_ARGUMENT;
    ClientAttributes parameters;
    Result converted = ConvertAttributes(options.parameters, true, &parameters);
    if (converted != Result::SUCCESS)
        return converted;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    matchmaking::Result started = signIn->search.StartSearch(options.query, std::span(parameters).first(options.parameters.size()),
                                                             options.maximumResults, options.replyBuffer, GetFrameTime());
    if (started == matchmaking::Result::RUNNING) {
        isSearchRunning = true;
        searchResult = Result::RUNNING;
        searchResultCount = 0;
    }
    return ResultOfStart(started, signIn->search);
}

Result StartFindSession(const SessionId &session, std::span<std::byte> replyBuffer)
{
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    if (isSearchRunning)
        return Result::BUSY;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    matchmaking::Result started = signIn->search.StartFind(ToSessionId(session), replyBuffer, GetFrameTime());
    if (started == matchmaking::Result::RUNNING) {
        isSearchRunning = true;
        searchResult = Result::RUNNING;
        searchResultCount = 0;
    }
    return ResultOfStart(started, signIn->search);
}

Result GetSearchRequestResult()
{
    return searchResult;
}

size_t GetSearchResultCount()
{
    return searchResultCount;
}

bool GetSearchResult(size_t index, SearchResult *result)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return false;
    ServiceLock lock;
    matchmaking::SearchResult found;
    if (!ReadSearchResult(signIn, index, &found))
        return false;
    result->session = CopyBytes<SessionId>(found.sessionId);
    result->key = CopyBytes<SessionKey>(found.key);
    result->host = CopyBytes<ConsoleAddress>(found.hostAddress);
    result->slots.publicOpen = found.slots.publicOpen;
    result->slots.publicFilled = found.slots.publicFilled;
    result->slots.privateOpen = found.slots.privateOpen;
    result->slots.privateFilled = found.slots.privateFilled;
    result->attributeCount = found.attributeCount;
    return true;
}

bool GetSearchResultAttribute(size_t index, size_t attributeIndex, Attribute *attribute)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return false;
    ServiceLock lock;
    matchmaking::SearchResult found;
    matchmaking::ResultAttribute read;
    if (!ReadSearchResult(signIn, index, &found) || !matchmaking::ReadResultAttribute(found, attributeIndex, &read))
        return false;
    *attribute = Attribute{};
    switch (read.type) {
    case matchmaking::ATTRIBUTE_INTEGER:
        attribute->kind = AttributeKind::INTEGER;
        break;
    case matchmaking::ATTRIBUTE_STRING:
        attribute->kind = AttributeKind::TEXT;
        break;
    case matchmaking::ATTRIBUTE_BLOB:
        attribute->kind = AttributeKind::BLOB;
        break;
    default:
        attribute->kind = AttributeKind::NONE;
        break;
    }
    attribute->id = MakeAttributeId(attribute->kind, 0);
    attribute->integer = read.integer;
    // A text travels with the terminating zero its host sent it with, counted in its length: a title gets the text.
    attribute->text = read.text.ends_with('\0') ? read.text.substr(0, read.text.size() - 1) : read.text;
    attribute->blob = read.blob;
    return true;
}

// --- A session's key

Result RegisterSessionKey(const SessionId &session, const SessionKey &key)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    switch (signIn->peers.RegisterKey(ToSessionId(session), CopyBytes<sessions::SessionKey>(key))) {
    case sessions::Result::SUCCESS:
        return Result::SUCCESS;
    case sessions::Result::ALREADY_REGISTERED:
        return Result::ALREADY_REGISTERED;
    case sessions::Result::NO_MORE_ENTRIES:
        return Result::TABLE_FULL;
    case sessions::Result::INVALID_ARGUMENT:
        return Result::INVALID_ARGUMENT;
    default:
        break;
    }
    return Result::FAILED;
}

Result UnregisterSessionKey(const SessionId &session)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    // What other consoles did since the last step is told; the connections this call ends leave no event.
    WatchConsoles(signIn, true);
    sessions::Result unregistered = signIn->peers.UnregisterKey(ToSessionId(session));
    WatchConsoles(signIn, false);
    return unregistered == sessions::Result::SUCCESS ? Result::SUCCESS : Result::NOT_REGISTERED;
}

// --- Secure addresses

Result GetSecureAddress(const ConsoleAddress &console, const SessionId &session, network::Ipv4Address *address)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    if (signIn->peers.GetKeys().Find(ToSessionId(session)) == nullptr)
        return Result::NOT_REGISTERED;
    // The call may end an association whose console has another address now: that one leaves no event.
    WatchConsoles(signIn, true);
    sessions::SecureAddress secureAddress{};
    sessions::Result translated = signIn->peers.TranslateAddress(CopyBytes<sessions::ConsoleAddress>(console), ToSessionId(session), &secureAddress);
    WatchConsoles(signIn, false);
    switch (translated) {
    case sessions::Result::SUCCESS:
        *address = CopyBytes<network::Ipv4Address>(secureAddress);
        return Result::SUCCESS;
    case sessions::Result::NO_MORE_ENTRIES:
        return Result::TABLE_FULL;
    case sessions::Result::INVALID_ARGUMENT:
        return Result::INVALID_ARGUMENT;
    default:
        break;
    }
    return Result::FAILED;
}

Result GetConsoleAddress(network::Ipv4Address address, ConsoleAddress *console, SessionId *session)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    sessions::ConsoleAddress peerAddress{};
    sessions::SessionId peerSession{};
    if (signIn->peers.GetPeerAddress(ToSecureAddress(address), &peerAddress, &peerSession) != sessions::Result::SUCCESS)
        return Result::INVALID_ARGUMENT;
    *console = CopyBytes<ConsoleAddress>(peerAddress);
    *session = CopyBytes<SessionId>(peerSession);
    return Result::SUCCESS;
}

const char *DescribeConnectStatus(ConnectStatus status)
{
    switch (status) {
    case ConnectStatus::IDLE:
        return "idle";
    case ConnectStatus::PENDING:
        return "connecting";
    case ConnectStatus::CONNECTED:
        return "connected";
    case ConnectStatus::LOST:
        return "lost";
    }
    return "unknown";
}

ConnectStatus GetConnectStatus(network::Ipv4Address address)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return ConnectStatus::LOST;
    ServiceLock lock;
    return static_cast<ConnectStatus>(signIn->peers.GetConnectStatus(ToSecureAddress(address)));
}

Result ConnectToConsole(network::Ipv4Address address)
{
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    return signIn->peers.Connect(ToSecureAddress(address)) == sessions::Result::SUCCESS ? Result::SUCCESS : Result::INVALID_ARGUMENT;
}

Result ReleaseSecureAddress(network::Ipv4Address address)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return Result::NOT_SIGNED_IN;
    ServiceLock lock;
    WatchConsoles(signIn, true);
    sessions::Result released = signIn->peers.UnregisterAddress(ToSecureAddress(address));
    WatchConsoles(signIn, false);
    return released == sessions::Result::SUCCESS ? Result::SUCCESS : Result::INVALID_ARGUMENT;
}

// --- Quality of service

Result StartListening(const SessionId &session, const ListenOptions &options)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return Result::NOT_SIGNED_IN;
    if (options.data.size() > MAX_QUALITY_DATA_BYTES)
        return Result::INVALID_ARGUMENT;
    uint32_t flags = sessions::LISTEN_SET_DATA | sessions::LISTEN_SET_RATE | (options.enabled ? sessions::LISTEN_ENABLE : sessions::LISTEN_DISABLE);
    ServiceLock lock;
    switch (signIn->quality.Listen(ToSessionId(session), options.data, options.bitsPerSecond, flags)) {
    case sessions::Result::SUCCESS:
        return Result::SUCCESS;
    case sessions::Result::INVALID_ARGUMENT:
        return Result::NOT_REGISTERED;
    case sessions::Result::NO_BUFFERS:
        return Result::TABLE_FULL;
    default:
        break;
    }
    return Result::FAILED;
}

void StopListening(const SessionId &session)
{
    SignIn *signIn = GetSignIn();
    if (signIn == nullptr)
        return;
    ServiceLock lock;
    // Releasing the listener of a session that has none, or that is not registered, changes nothing.
    static_cast<void>(signIn->quality.Listen(ToSessionId(session), {}, 0, sessions::LISTEN_RELEASE));
}

Result StartQualityLookup(std::span<const QualityTarget> targets, const QualityOptions &options, uint32_t *lookup)
{
    *lookup = 0;
    if (!IsSignedIn())
        return Result::NOT_SIGNED_IN;
    if (targets.empty() || options.probes > MAX_QUALITY_PROBES)
        return Result::INVALID_ARGUMENT;
    auto free = std::find_if(lookups.begin(), lookups.end(), [](const Lookup &candidate) {
        return !candidate.used;
    });
    if (free == lookups.end() || targets.size() > MAX_QUALITY_TARGETS)
        return Result::TABLE_FULL;
    std::array<sessions::LookupTarget, MAX_QUALITY_TARGETS> converted;
    for (size_t index = 0; index < targets.size(); index++) {
        converted[index].address = CopyBytes<sessions::ConsoleAddress>(targets[index].host);
        converted[index].sessionId = ToSessionId(targets[index].session);
        converted[index].sessionKey = CopyBytes<sessions::SessionKey>(targets[index].key);
    }
    SignIn *signIn = GetSignIn();
    ServiceLock lock;
    sessions::LookupHandle handle = sessions::NO_LOOKUP;
    sessions::Result started = signIn->quality.StartLookup(std::span(converted).first(targets.size()), options.probes, options.bitsPerSecond, &handle);
    if (started != sessions::Result::SUCCESS)
        return started == sessions::Result::NO_BUFFERS ? Result::TABLE_FULL : Result::FAILED;
    *free = Lookup{};
    free->used = true;
    free->number = nextLookupNumber;
    free->handle = handle;
    // A lookup's number is never 0, which an event without a lookup carries.
    nextLookupNumber = nextLookupNumber == UINT32_MAX ? 1 : nextLookupNumber + 1;
    *lookup = free->number;
    return Result::SUCCESS;
}

size_t GetQualityPendingCount(uint32_t lookup)
{
    const Lookup *found = FindLookup(lookup);
    if (found == nullptr)
        return 0;
    ServiceLock lock;
    return GetSignIn()->quality.GetPendingCount(found->handle);
}

bool GetQualityInfo(uint32_t lookup, size_t targetIndex, QualityInfo *info)
{
    const Lookup *found = FindLookup(lookup);
    if (found == nullptr)
        return false;
    ServiceLock lock;
    const sessions::QualityInfo *measured = GetSignIn()->quality.GetInfo(found->handle, targetIndex);
    if (measured == nullptr)
        return false;
    *info = QualityInfo{};
    info->done = (measured->flags & sessions::INFO_COMPLETE) != 0;
    info->contacted = (measured->flags & sessions::INFO_TARGET_CONTACTED) != 0;
    info->disabled = (measured->flags & sessions::INFO_TARGET_DISABLED) != 0;
    info->probesSent = measured->probesSent;
    info->probesAnswered = measured->probesReceived;
    // The round trips are worked out when the host is done with.
    info->minimumRoundTripMilliseconds = info->done ? measured->minimumRoundTripMilliseconds : sessions::NO_ROUND_TRIP;
    info->medianRoundTripMilliseconds = info->done ? measured->medianRoundTripMilliseconds : sessions::NO_ROUND_TRIP;
    info->upstreamBitsPerSecond = measured->upstreamBitsPerSecond;
    info->downstreamBitsPerSecond = measured->downstreamBitsPerSecond;
    // The network's thread may still write the data of a host that is not done with.
    if (info->done && (measured->flags & sessions::INFO_DATA_RECEIVED) != 0)
        info->data = std::span(measured->data).first(measured->dataBytes);
    return true;
}

void ReleaseQualityLookup(uint32_t lookup)
{
    Lookup *found = FindLookup(lookup);
    if (found == nullptr)
        return;
    ServiceLock lock;
    GetSignIn()->quality.ReleaseLookup(found->handle);
    *found = Lookup{};
}

}  // namespace xodk::live
