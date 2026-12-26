# Xbox Live

`<xodk/live/live.hpp>` (`xodk::live`; C: `<xodk/live/live.h>`) signs the console's stored users in to an online service
that speaks the Xbox Live protocols, and tells a title what happened. `<xodk/live/sessions.hpp>` (C:
`<xodk/live/sessions.h>`) puts consoles together: a host advertises a session, other consoles find it, and the title's
ordinary sockets then carry its data between them, encrypted. `<xodk/live/friends.hpp>` (C: `<xodk/live/friends.h>`)
has a user's friends, requests, invitations and muted users, and `<xodk/live/statistics.hpp>` (C:
`<xodk/live/statistics.h>`) the leaderboards. There is one sign-in at a time, stepped by `live::Update()` once a
frame. No function waits for the service, and none calls back into the title. The rules a coding agent follows when it
writes a Live title are in [`agents/live.md`](../agents/live.md).

## What works today

| Works | Not yet available |
|---|---|
| listing the accounts on the hard disk, checking a pass code | accounts on memory units |
| signing in up to four users by controller port, guests included | changing the users without a new sign-in |
| the sign-in's state and result, polled or as events | a friend request with a text or an attachment |
| each signed-in user: gamertag, guest number, voice and purchase rights, a waiting message, an account that needs attention | the state of users who are not friends |
| whether the presence, matchmaking and statistics services were granted | title updates through the service |
| a user's state as friends see it: playing, joinable, voice, a session, title data | voice |
| the NAT type, and the address and port the service sees the console at | opening the dashboard's network, sign-up and account pages |
| hosting a session: create, update, delete, with slots and attributes | sessions without a service (system link) |
| searching by a query, and for one session by its ID | a title's own servers behind the service's gateway |
| a session's key, secure addresses, connecting, and UDP and TCP sockets between the session's consoles | a leaderboard entry's nickname and attachment, team boards |
| the service's limit on what a title's sockets send to other consoles | messages, teams, competitions, storage, content downloads |
| quality of service: a host's listener with the title's data, and lookups of up to eight hosts | |
| a user's friends list with each friend's state, kept current; requests sent, accepted, declined, blocked, taken back; friends removed | |
| invitations to a session: sent, taken back, answered; the invitation to this title that was accepted in another one | |
| notifications of a waiting request or invitation; the mute list | |
| leaderboards: users' values written and read, a board's pages by rank or from a user's entry, an entry reset | |
| a log on the debug output, and counters with the last key exchange's outcome | |

## Which service

A title names no server. The sign-in looks up the Xbox Live names of its ticket servers (`MACS`, `AS` and `TGS` under
`XBOXLIVE.COM`) with the DNS servers the network runs with: the ones in the console's network settings when they are
set by hand, else DHCP's. The service that answers those names is the service the console signs in to, and it names its
own gateway from there on.

- To use a service, set the console's DNS server to that service's in the dashboard's network settings.
- The service is told the title's ID and version, from the XBE's certificate: `XODK_TITLE_ID` and
  `XODK_TITLE_VERSION` in the Makefile. Which IDs and versions a service takes is the service's matter.
- The ID is a 32-bit number. Written as two letters and a number, the letters become its upper two bytes as they are
  typed and the number its lower two: `AB-001` is 0x41420001, and `ab-001` another title. Write the letters as
  capitals.
- **The console remembers the service.** A sign-in keeps its tickets on the hard disk, and the ticket for the
  services is filed under the users, the title's ID, the title's version and the services asked for; it holds the
  gateway's address. A sign-in that finds that ticket in the first half of its life uses it with that gateway and
  asks no DNS server. A console whose DNS setting moved to another service therefore keeps signing in to the old
  one, as long as its gateway answers, until the ticket has aged or the title has another version: a build for
  another service gets its own `XODK_TITLE_VERSION`. A gateway from a kept ticket that does not answer costs one
  round of repeats; Live then fetches new tickets, through DNS, and tries once more.
- Accounts are made by a dashboard that can sign up with the service. XODK reads them and never makes one.

```make
XODK_TITLE_ID := AB-001
XODK_TITLE_VERSION := 3     # a 32-bit number, decimal or 0x00010002; 0 when unset
```

## Signing in

```cpp
namespace live = xodk::live;

// Signs the first stored user in; false when there is none or the sign-in could not start.
bool StartOnline()
{
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored;
    if (live::GetStoredUsers(stored) == 0)
        return false;                                  // no account on this console
    live::SignInOptions options;
    options.players[0].user = stored[0].id;            // controller port 1
    live::Result started = live::StartSignIn(options);
    if (started != live::Result::SUCCESS)
        ShowMessage(live::DescribeResult(started));
    return started == live::Result::SUCCESS;
}

// Each frame.
void StepOnline()
{
    live::SignInState state = live::Update();
    live::Event event;
    while (live::NextEvent(&event)) {
        if (event.kind == live::EventKind::SIGN_IN_ENDED && event.result != live::Result::SUCCESS)
            ShowMessage(live::DescribeResult(event.result));
    }
    if (state == live::SignInState::SIGNED_IN)
        DrawLabel(live::GetUser(0).gamertag.data());
}
```

- **Stored users** come from `GetStoredUsers` as the dashboard lists them: the user that started a sign-in last
  first, by the console's clock, then the users that never signed in on this console in the order of the disk's
  account slots. Every sign-in that gets under way counts, in any title and whatever became of it, so `stored[0]`
  is the account to offer first.
- **Players** go by controller port: `options.players[port].user` is a stored user's ID. The same user on two ports,
  or no player at all, is `INVALID_ARGUMENT`; a user that is not stored is `NO_ACCOUNT`.
- **Guests:** `options.players[2].guestOfPort = 0` signs a guest of port 0's user in on port 2 (its `user` stays 0).
  `GetUser` gives a guest its user's ID and gamertag with `guestNumber` 1 to 3; a guest has neither voice nor
  purchases, and `SetUserState` answers `GUEST_NOT_ALLOWED` for it.
- **Pass codes:** a `StoredUser` with `requiresPasscode` signs in only with its four inputs in
  `players[port].passcode` (`live::PasscodeInput`: the D-pad's directions, X, Y and the triggers), else `StartSignIn`
  answers `WRONG_PASSCODE`. The check is local. `CheckPasscode` does the same check alone, for a screen that tells
  the player before signing in.
- **Services:** presence, which friends and invitations run on, comes with every sign-in. `options.matchmaking` (on
  by default) and `options.statistics` (for leaderboards) ask for those services; `GetServiceStatus` says whether
  each of the three was granted.
- **A sign-in takes 90 seconds at most**, counted from `StartSignIn` over every step: the ticket servers, the
  gateway, the presence service's answer and the NAT type's decision. A presence service that does not answer ends
  it sooner, with `SERVICE_UNREACHABLE`: after 20 seconds when its connection does not open, after 30 when no reply
  comes. With the tickets of an earlier sign-in still on the hard disk a sign-in is one exchange with the gateway
  and one request to the presence service, with nothing sent to the ticket servers.
- **A title the service wants updated** ends with `UPDATE_REQUIRED`: the service says so in its answer to the
  request for the service ticket. A sign-in that only renews a ticket from the hard disk which is still valid goes
  on with that ticket instead.
- **`StartSignIn` over a sign-in that stands** signs that one out first. A call that is refused for its players
  (`INVALID_ARGUMENT`, `NO_ACCOUNT`, `WRONG_PASSCODE`) leaves it standing.
- **`SignOut`** tells the service and every console the title is connected to, ends the requests under way with
  `NOT_SIGNED_IN` and leaves the state `SIGNED_OUT`; registered session keys stay. **`Shutdown`** also frees Live's
  memory, the keys included; call it before `network::Shutdown`.

### States, results, events

`Update` returns the state; `GetSignInState` and `GetSignInResult` give it and the reason at any time. Each change
is also an event: `SIGNED_IN`, and `SIGN_IN_ENDED` with the reason (`SUCCESS` after `SignOut`). The 32 newest events
wait for `NextEvent`; a title may ignore them and poll.

| Event | Fields | Means |
|---|---|---|
| `SIGNED_IN`, `SIGN_IN_ENDED` | `result` | the sign-in's state changed |
| `SESSION_REQUEST_DONE` | `result`, `session` | a create, update or delete of a session ended |
| `SEARCH_DONE` | `result` | a search, or a search for one session by its ID, ended |
| `QUALITY_LOOKUP_DONE` | `lookup` | every host of a lookup is done with |
| `CONSOLE_CONNECTED`, `CONSOLE_LOST` | `console` | another console's connection, each loss once |
| `HOSTED_SESSION_ADVERTISED`, `HOSTED_SESSION_LOST` | `session`, `result` | a hosted session after a new sign-in |
| `FRIENDS_CHANGED` | `port` | the user's friends list or muted users changed: read them again |
| `INVITE_RECEIVED` | `port` | an invitation to a session arrived for the user |
| `FRIENDS_REQUEST_DONE` | `port`, `result` | a change the user asked for ended |
| `GAMERTAG_REQUEST_DONE` | `port`, `result` | the user's friend request by gamertag ended |
| `STATISTICS_DONE` | `result` | a leaderboard request ended |

| State | `GetSignInResult` | The title |
|---|---|---|
| `SIGNED_OUT` | `SUCCESS` | plays offline; may call `StartSignIn` |
| `SIGNING_IN` | `RUNNING` | shows progress; keeps calling `Update` |
| `SIGNED_IN` | `SUCCESS` | reads `GetUser`, `GetServiceStatus`, `GetNATType` |
| `FAILED` | why, below | tells the player; `StartSignIn` or `SignOut` leaves the state |

| Result | Means | The title |
|---|---|---|
| `NO_NETWORK` | no cable or no address (from `StartSignIn`) | points the player at the dashboard's network settings |
| `SERVICE_UNREACHABLE` | a server's name has no address, a server did not answer, or the 90 seconds ran out | offers to try again |
| `SERVERS_BUSY` | the service asks to try again later | tries again later |
| `UPDATE_REQUIRED` | the service refuses this version of the title | plays offline: XODK has no title update |
| `USER_REFUSED` | the service does not know a user or refuses the account | points the player at the dashboard's account management |
| `SERVICE_NOT_GRANTED` | the service did not grant the sign-in its presence service | plays offline |
| `CONNECTION_LOST` | the gateway fell silent or dropped the console, during or after the sign-in | tells the player; may sign in again |
| `SIGNED_IN_ELSEWHERE` | a user signed in on another console | removes that user from play |
| `SERVICE_FAILED` | the service answered with a code of its own: `GetServiceCode()` | shows the code |
| `THROTTLED` | the service set a delay between sign-ins and this one came inside it | tries again later |

A signed-in user may still need attention. `SignedInUser::needsAccountManagement` says the service answered the
sign-in with a failure code for that user (`serviceCode` has it). Such a user is signed in like the others: the
service knows the user as online, `SetUserState` takes the user's state, and the user counts in sessions. What the
code calls for is the title's part: tell the player that the account needs attention and point at the dashboard's
account management, and take the user out of online play when the title does not want a flagged account in it.
`hasMessage` says that a message waits in the dashboard.

## A user's state

What Live sends about the users, and when:

| When | What | To |
|---|---|---|
| the gateway's key exchange is done | one alive request that names every user of the sign-in but the guests: ID, gamertag, the console's address, the title's ID. It carries no state | the presence service |
| the state becomes `SIGNED_IN` | each of those users' state: online, nothing else | the gateway, in the next pulse |
| `SetUserState(port, state)` | the user's new state: online with `playing`, `joinable`, `voice`, the session the user is in and up to 32 bytes of the title's own data | the gateway, in the next pulse |

Live sends the alive request by itself, as the service's own client library does; that library leaves the first
state to the title, and Live publishes each user as online in its place, so that a title which never calls
`SetUserState` still has its users seen. A state travels within a few seconds (a change of `joinable` or of the
session at once) and is repeated in each pulse until the gateway confirms it. A service may pass only the first 8
bytes of the data on to friends.

## The connection

- `GetNATType()`: `OPEN`, `MODERATE` or `STRICT` once signed in; `UNKNOWN` while not signed in. The sign-in decides
  it before the state becomes `SIGNED_IN`, which adds up to 17 seconds with a service that tests the NAT. `OPEN`
  also when the service gives the console nothing to test with.
- The type is the service's measurement, made with a second gateway of the service: `STRICT` when that gateway sees
  the console at another public port than the sign-in's gateway does, `MODERATE` when the port is the same and a
  test packet from another sender does not reach the console, `OPEN` when it does, when the console has a public
  address of its own, and when the service has no second gateway or that gateway does not answer. `OPEN` is
  therefore no proof that other consoles reach this one: at a service without the test, a router that gives each
  destination a port of its own reads `OPEN`. A title uses the type to explain a connection that failed, not to
  decide whether to try one.
- `GetConnectionInfo()`: the public address and port the service sees the console at, and the service's limit on
  what the title sends to other consoles (`upstreamLimitBitsPerSecond`, 0 for none), which the sockets to secure
  addresses are held to ([below](#what-the-sockets-may-do-with-a-secure-address)).

## Sessions

A session is what consoles meet in. The matchmaking service gives it an ID and a key; a console that registers the
two reaches every other console that has them. `<xodk/live/sessions.hpp>` holds all of it; every call is made from the
thread that calls `live::Update`, after the first `StartSignIn`.

| Step | Host | Joining console |
|---|---|---|
| 1 | `StartCreateSession`, then `GetHostedSession` on `SESSION_REQUEST_DONE` | `StartSearch`, then `GetSearchResult` on `SEARCH_DONE` |
| 2 | `RegisterSessionKey(session.id, session.key)` | (optional) `StartQualityLookup` over the results, `GetQualityInfo` on `QUALITY_LOOKUP_DONE` |
| 3 | `StartListening(session.id, listen)` | `RegisterSessionKey(result.session, result.key)` |
| 4 | `network::Bind`, `network::Listen` | `GetSecureAddress(result.host, result.session, &host)` |
| 5 | `ReceiveFrom` / `Accept`: the sender or peer is the joining console's secure address | `SendTo` / `Connect` to `{host, port}` |

One request of each kind runs at a time: one create, update or delete, one search, two quality lookups (and, beside
them, one change of each user's friends and one leaderboard request). A second `Start...` answers `BUSY`. Each request's end is an event, and `GetSessionRequestResult` and
`GetSearchRequestResult` say the same.

### Hosting

```cpp
constexpr uint32_t ATTRIBUTE_MAP = live::MakeAttributeId(live::AttributeKind::TEXT, 1);
constexpr uint16_t TITLE_PORT = 1000;

network::UdpSocket titleSocket;
live::Session session{};
bool isHosting = false;

// Advertises the session; false when the request could not be started.
bool StartHosting()
{
    std::array<live::Attribute, 1> attributes;
    attributes[0].id = ATTRIBUTE_MAP;
    attributes[0].kind = live::AttributeKind::TEXT;
    attributes[0].text = "canyon";
    live::SessionOptions options;
    options.slots.publicOpen = 7;
    options.slots.publicFilled = 1;
    options.attributes = attributes;
    live::Result started = live::StartCreateSession(options);
    if (started != live::Result::SUCCESS)
        Log("session: %s", live::DescribeResult(started));
    return started == live::Result::SUCCESS;
}

// Once the service has made the session: registers its key, opens the title's port and answers quality probes.
bool OpenSession()
{
    if (!live::GetHostedSession(&session))
        return false;
    live::Result registered = live::RegisterSessionKey(session.id, session.key);
    if (registered != live::Result::SUCCESS) {
        Log("session key: %s", live::DescribeResult(registered));
        return false;
    }
    network::Result bound = network::Bind(titleSocket, TITLE_PORT);
    if (bound != network::Result::SUCCESS) {
        Log("port: %s", network::DescribeResult(bound));
        return false;
    }
    live::ListenOptions listen;
    listen.data = std::as_bytes(std::span(std::string_view("canyon 1/8")));
    live::Result listening = live::StartListening(session.id, listen);
    if (listening != live::Result::SUCCESS)
        Log("listener: %s", live::DescribeResult(listening));
    return true;
}

// Each frame, after live::Update().
void StepHost()
{
    live::Event event;
    while (live::NextEvent(&event)) {
        if (event.kind == live::EventKind::SESSION_REQUEST_DONE && !isHosting) {
            if (event.result == live::Result::SUCCESS)
                isHosting = OpenSession();
            else
                Log("session: %s", live::DescribeResult(event.result));
        }
        if (event.kind == live::EventKind::HOSTED_SESSION_LOST)
            isHosting = false;   // create a new session: this one is gone from the service
    }
    if (!isHosting)
        return;
    std::array<std::byte, 512> packet;
    size_t size = 0;
    network::Endpoint from;  // from.address is the sender's secure address, 0.x.y.z
    while (network::ReceiveFrom(titleSocket, packet, &size, &from, std::chrono::milliseconds(0)) == network::Result::SUCCESS) {
        network::Result sent = network::SendTo(titleSocket, from, std::span(packet).first(size));
        if (sent != network::Result::SUCCESS)
            Log("answer: %s", network::DescribeResult(sent));
    }
}

// On leaving: the listener goes with the key; the delete's outcome arrives as SESSION_REQUEST_DONE.
void StopHosting()
{
    live::Result deleted = live::StartDeleteSession(session.id);
    live::Result unregistered = live::UnregisterSessionKey(session.id);
    if (deleted != live::Result::SUCCESS || unregistered != live::Result::SUCCESS)
        Log("leaving: %s, %s", live::DescribeResult(deleted), live::DescribeResult(unregistered));
    network::Close(titleSocket);
    isHosting = false;
}
```

- **Slots and attributes** are the title's: four counters, and up to 64 numbered values of a kind each (an integer, a
  text of up to 399 bytes, a blob of up to 800). `MakeAttributeId(kind, number)` makes an attribute's ID; a create or
  an update of more than 4 096 bytes answers `TOO_LARGE`. Which attributes and queries a title has is set up with the
  service's own tools.
- **`StartUpdateSession`** replaces the slots and sends the attributes given; the others stay.
- **`StartDeleteSession`** takes the session off the service. The consoles in it stay connected until the key is
  unregistered.
- **The host does nothing for a joining console.** Its key exchange is answered by itself; the console shows up as
  `CONSOLE_CONNECTED`, as the sender of a datagram or as the peer of an accepted connection.
  `GetConsoleAddress(from.address, &console, &session)` gives the console's address, to hand on to the other players;
  `GetOwnConsoleAddress()` is the host's own, new at each sign-in.
- **The listener** answers probes until `StopListening(session.id)` or the key is unregistered; a second
  `StartListening` changes its data, its rate or its switch.
- **The console hosts up to four sessions.** `GetHostedSession` gives the newest; an event's `session` says which one
  a `SESSION_REQUEST_DONE` or a `HOSTED_SESSION_` event is about.

### After a new sign-in

A console gets a new console address with every sign-in, and a host drops the key exchange of a console that names
its old one. When a title signs in again while it hosts a session, Live advertises the session again by itself, as an
update with the slots the title last gave it, before the title's next create, update or delete (which may answer
`BUSY` meanwhile):

| Event | Means | The title |
|---|---|---|
| `HOSTED_SESSION_ADVERTISED` | searches find the session at the console's new address | goes on hosting |
| `HOSTED_SESSION_LOST`, with the reason in `result` | the service did not take the update; the console no longer hosts the session | unregisters the key and creates a new session |

The consoles that were connected are lost with the sign-in either way, and join again through a new search.

### Searching and joining

```cpp
constexpr uint16_t TITLE_PORT = 1000;

std::array<std::byte, 4096> reply;
std::array<live::QualityTarget, live::MAX_QUALITY_TARGETS> targets;
size_t found = 0;
uint32_t lookup = 0;
network::UdpSocket titleSocket;

// Asks the service for sessions of query 1; false when the search could not be started.
bool StartLooking()
{
    live::SearchOptions search;
    search.query = 1;
    search.replyBuffer = reply;
    live::Result started = live::StartSearch(search);
    if (started != live::Result::SUCCESS)
        Log("search: %s", live::DescribeResult(started));
    return started == live::Result::SUCCESS;
}

// On SEARCH_DONE with SUCCESS: measures the connection to every host found; false when there is none.
bool MeasureHosts()
{
    found = 0;
    size_t count = std::min(live::GetSearchResultCount(), targets.size());
    for (size_t index = 0; index < count; index++) {
        live::SearchResult result;
        if (live::GetSearchResult(index, &result))
            targets[found++] = {result.host, result.session, result.key};
    }
    if (found == 0)
        return false;
    live::Result started = live::StartQualityLookup(std::span(targets).first(found), {}, &lookup);
    if (started != live::Result::SUCCESS)
        Log("quality: %s", live::DescribeResult(started));
    return started == live::Result::SUCCESS;
}

// On QUALITY_LOOKUP_DONE: joins the host with the shortest round trip that answered and takes players.
bool JoinBestHost()
{
    size_t best = found;
    uint16_t bestRoundTrip = 0xFFFF;
    for (size_t index = 0; index < found; index++) {
        live::QualityInfo info;
        if (!live::GetQualityInfo(lookup, index, &info) || !info.contacted || info.disabled)
            continue;
        if (best == found || info.medianRoundTripMilliseconds < bestRoundTrip) {
            best = index;
            bestRoundTrip = info.medianRoundTripMilliseconds;
        }
    }
    live::ReleaseQualityLookup(lookup);
    if (best == found)
        return false;   // no host answered
    const live::QualityTarget &target = targets[best];
    live::Result registered = live::RegisterSessionKey(target.session, target.key);
    if (registered != live::Result::SUCCESS) {
        Log("session key: %s", live::DescribeResult(registered));
        return false;
    }
    network::Ipv4Address host;
    live::Result translated = live::GetSecureAddress(target.host, target.session, &host);
    network::Result bound = translated == live::Result::SUCCESS ? network::Bind(titleSocket, TITLE_PORT) : network::Result::FAILED;
    // The datagram waits for the key exchange; the host's answer arrives on the socket with host as its sender.
    network::Result sent = bound == network::Result::SUCCESS ?
                               network::SendTo(titleSocket, {host, TITLE_PORT}, std::as_bytes(std::span(std::string_view("join")))) :
                               network::Result::FAILED;
    if (sent != network::Result::SUCCESS) {
        Log("join: %s, %s, %s", live::DescribeResult(translated), network::DescribeResult(bound), network::DescribeResult(sent));
        static_cast<void>(live::UnregisterSessionKey(target.session));
        network::Close(titleSocket);
    }
    return sent == network::Result::SUCCESS;
}
```

- **The reply buffer is the title's** and holds the results until the next search: a result's text and blob
  attributes point into it. `GetSearchReplyBytes(maximumResults, kinds)` says how many bytes a query's reply needs
  (280 at least); a reply that is longer gives the sessions that fit.
- **A query's parameters** carry their kinds alone, in the query's order; `AttributeKind::NONE` leaves one out. A
  result's attributes are read by their place in the query's list (`GetSearchResultAttribute`).
- **`StartFindSession(id, buffer)`** asks for one session by its ID, without attributes: for a session a user's state
  names.
- **A quality lookup** needs no registered key: it takes each result's host, session and key, sends `probes` pairs
  of probes to each host and gives the round trip, the bandwidth each way and the data the host's listener publishes.
  `probesAnswered` counts the pairs the host answered whole and `probesSent` every pair sent and the request for
  the host's data: `probes` and `probes + 1` when nothing was lost, and one more sent for each pair that was (up to
  5 more, each after a wait of 2 seconds). A host that never answers is done with after 10 seconds, as not
  `contacted`: it is the first test of a host's address. `GetQualityPendingCount(lookup)` says how many hosts are
  still measured, for a meter. `ReleaseQualityLookup` frees the lookup; two can run at once.
- **`GetSecureAddress`** sends nothing. The first datagram or connection starts the key exchange (a second or less, 10
  at most) and waits for it; `ConnectToConsole` starts it without sending anything of the title's. `CONSOLE_CONNECTED`
  and `GetConnectStatus` say when it is done.
- **How long a connect takes:** the exchange's first message goes straight to the other console: to its local address
  when both consoles are behind one public address, else to its public address and port. It goes out again every
  second, nine times, and from the first repeat on a request travels with it through the service, which asks the
  other console to open its NAT towards this one. A path that needs that request completes after one second or
  several; a title shows the connection as under way until `CONSOLE_CONNECTED` or `CONSOLE_LOST`, and sets no
  shorter time-out of its own.

### What the sockets may do with a secure address

A secure address is `0.x.y.z` (the console's own in a session is `127.0.0.1`). The sockets of
`<xodk/network/sockets.hpp>`, `<sys/socket.h>` and `<winsock2.h>` take it like any other address, from any thread;
what travels is encrypted and authenticated with keys made from the session's.

| | What holds |
|---|---|
| UDP | a datagram carries at most 1 304 bytes (`live::MAX_DATAGRAM_BYTES`); a longer one is refused: `network::Result::INVALID_ARGUMENT`, `EMSGSIZE` from `sendto` |
| TCP | `Connect`, `Listen`, `Accept`, `Send` and `Receive` as on any network, through the SDK's own TCP; segments are sized to the 1 304 bytes by themselves |
| Before the key exchange is done | datagrams and a connection's first segment wait for it. With 16 KB of one socket waiting, that socket's next send answers `network::Result::TIMED_OUT` (`EWOULDBLOCK`), and with 16 packets waiting in all `OUT_OF_RESOURCES` (`ENOBUFS`), until the exchange is over |
| The sender of a datagram, the peer of a connection | the other console's secure address; `GetConsoleAddress` gives the console behind it |
| A port of the other console without a socket | a connection is refused at once (`CONNECTION_REFUSED`, `ECONNREFUSED`); a datagram is dropped without an answer |
| A console that never answers the key exchange | the exchange is given up after 10 seconds, which refuses the connection that waited for it (`ECONNREFUSED`, also as the `SO_ERROR` of a connect that did not wait) |
| A waiting `send` on a stream whose buffer stays full | with a send time-out (`SO_SNDTIMEO`) it ends with `ETIMEDOUT` once the time is up, and nothing of it is sent; without one it waits. Only a socket connected to a secure address answers so: any other socket's send ends with `EWOULDBLOCK` |
| A waiting `recv` that gets nothing | with a receive time-out (`SO_RCVTIMEO`) it ends with `ETIMEDOUT` on a stream or a datagram socket connected to a secure address, and the socket stays as it was: the next receive works. A socket that is not connected to one, such as a bound datagram socket read with `recvfrom`, ends with `EWOULDBLOCK` |
| A stream whose segments get no acknowledgement | once the stack gives up sending a segment again, every later `send` and `recv` on the connection ends with `ETIMEDOUT`, the `recv` at once: bytes that arrived before and were not read are gone. A `recv` takes the pending error off the socket, so `SO_ERROR` reads 0 after it |
| `getsockname` | the socket's port at the address 0.0.0.0, also once the socket is connected to a secure address |
| The console's own address | `GetSecureAddress` gives 127.0.0.1 for the console's own address in a session. What is sent to 127.0.0.1 or to the console's own network address arrives on the console itself, with the address it was sent to as its sender |
| The service's limit | the title's datagrams and segments to all consoles together are held to `GetConnectionInfo().upstreamLimitBitsPerSecond`, after a burst the service sizes in seconds. Each packet counts with its headers (a datagram of 1 000 bytes as 1 074) plus a millisecond of line time. A packet beyond the limit is dropped as it leaves: the send still reports success, a datagram is lost, and TCP sends its segment again at its time-out. A title that paces what it sends below the rate loses nothing |
| Not carried | anything but UDP and TCP, and a datagram in fragments |
| Latency | a packet is sealed on the thread that sends it and opened on the network's thread as it arrives: neither waits for `live::Update` |

A console is lost when it does not answer the key exchange for 10 seconds, sends nothing for 130 seconds (Live sends
a pulse by itself every 20), says goodbye (the other title unregistered the key, released the address or signed out),
or when this console's sign-in ends. Then:

| Where | What the title sees |
|---|---|
| Events | `CONSOLE_LOST` with the console's secure address, once |
| `GetConnectStatus(address)` | `LOST` |
| `SendTo` to the address | `network::Result::UNREACHABLE` (`EHOSTUNREACH`) |
| Datagrams that arrived from it before | stay in the socket and are read as usual, with the lost address as their sender |
| An open TCP connection to it | `network::Result::CONNECTION_RESET` (`ECONNRESET`) from `Receive`, once the bytes that arrived before are read, and from every `Send` |
| A new `Connect` to it, from a TCP or a datagram socket | `network::Result::UNREACHABLE` (`EHOSTUNREACH`) at once; nothing is sent |

`GetSecureAddress` gives a lost console a new secure address when it is asked again; `ReleaseSecureAddress` gives
one back. A connection the title ends itself (`ReleaseSecureAddress`, `UnregisterSessionKey`, `SignOut`) tells the
other console and leaves no event here.

## Friends

`<xodk/live/friends.hpp>` keeps a signed-in user's friends list. Every call names the user's controller port; a guest
has no list (`GUEST_NOT_ALLOWED`).

```cpp
std::array<live::Friend, live::MAX_FRIENDS> friends;
size_t friendCount = 0;

// Once signed in.
bool WatchList()
{
    live::Result watching = live::WatchFriends(0);
    if (watching != live::Result::SUCCESS)
        Log("friends: %s", live::DescribeResult(watching));
    return watching == live::Result::SUCCESS;
}

// Each frame, after live::Update().
void StepFriends()
{
    live::Event event;
    while (live::NextEvent(&event)) {
        if (event.kind == live::EventKind::FRIENDS_CHANGED)
            friendCount = live::GetFriends(event.port, friends);
        if (event.kind == live::EventKind::FRIENDS_REQUEST_DONE && event.result != live::Result::SUCCESS)
            ShowMessage(live::DescribeResult(event.result));
    }
}
```

- **Watching:** `WatchFriends(port)` starts fetching what the service holds for the user: requests, changes of the
  list, friends' states, invitations and their answers. `FRIENDS_CHANGED` says when to call `GetFriends` again.
  Without it the list is the one the sign-in found, with nobody's state, and nothing is fetched.
  `StopWatchingFriends` stops the fetching and leaves the list as it is.
- **The list** comes in the order a title shows it: an invitation received first, then invitations accepted,
  invitations sent, requests received, requests sent, friends online, friends in this title, the rest by gamertag. A
  `Friend` has the user's ID and gamertag, the state (`online`, `playing`, `joinable`, `voice`), the title the friend
  runs, the friend's session and up to 32 bytes of state data, and the marks of a request or an invitation that
  stands. The state data starts with the friend's title data (`UserState::data`) as far as the service passes it on,
  8 bytes at a service that keeps to the original's limit; a service may add data of its own after it. A friend who
  is not online has no title, session or data.
- **A user's own changes** run one at a time for each user. A call that answers `SUCCESS` has started one;
  `FRIENDS_REQUEST_DONE` and `GetFriendsRequestResult(port)` say how it ended, and a second call meanwhile answers
  `BUSY`. A change that has nothing to send (an invitation of nobody who is a friend) succeeds, and its event comes
  at once. The service answers a change with success or failure alone: what it made of one reaches the list through
  `FRIENDS_CHANGED`. A request by gamertag is apart from them: it runs beside the user's other changes, one at a
  time, and ends with `GAMERTAG_REQUEST_DONE` and `GetGamertagRequestResult(port)`.

| Call | Does | Answers at once |
|---|---|---|
| `RequestFriend(port, user)` | asks a user, by ID, to be a friend; the entry shows as `requestSent` once the service confirms it | `INVALID_ARGUMENT` for the user's own ID, `ALREADY_IN_LIST` for a friend, `TABLE_FULL` with 100 entries |
| `RequestFriendByGamertag(port, gamertag)` | asks the user with that gamertag (1 to 15 characters, case ignored). The list must be watched: the request ends when the service's verdict comes through it, within 60 seconds, with `GAMERTAG_REQUEST_DONE` and `GetGamertagRequestResult(port)`: `SUCCESS`, `NOT_IN_LIST` for a gamertag the service does not know, `ALREADY_IN_LIST`, `SERVICE_FAILED` or `TIMED_OUT` | `BUSY` while an earlier request by gamertag waits for its verdict (the user's other changes go on beside it), `INVALID_ARGUMENT` for a name that is empty, too long or the user's own, `FAILED` for a list that is not watched, `ALREADY_IN_LIST` for a gamertag the list shows, `TABLE_FULL` |
| `AnswerFriendRequest(port, user, ACCEPT)` | accepts a request the list shows as `requestReceived`; the entry becomes a friend when the service confirms it | `NOT_IN_LIST`, `INVALID_ARGUMENT` for a request this user sent |
| `AnswerFriendRequest(port, user, DECLINE or BLOCK)` | declines it, with `BLOCK` for good; the entry leaves the list at once | the same |
| `RemoveFriend(port, user)` | removes a friend, or takes back a request this user sent; the entry leaves the list at once | |
| `MuteUser(port, user)`, `UnmuteUser(port, user)` | mutes a user's voice, and ends the mute; `GetMutedUsers` changes when the service has taken it | `INVALID_ARGUMENT` for the user's own ID |

A title asks a user by an ID it has (a leaderboard row's, or one another console sent it) or by the gamertag the
player types. `FRIENDS_CHANGED` also comes when the muted users change.

### Invitations

An invitation asks a friend into a session. The host's side:

```cpp
// The user hosts session (sessions.hpp) and invites a friend into it.
bool InviteFriend(const live::Session &session, live::UserId friendId)
{
    live::UserState state;
    state.playing = true;
    state.joinable = true;
    state.session = session.id;                 // the invitations are to the session the state names
    live::Result set = live::SetUserState(0, state);
    live::Result invited = set == live::Result::SUCCESS ? live::InviteFriends(0, session.id, std::span(&friendId, 1)) : set;
    if (invited != live::Result::SUCCESS)
        Log("invitation: %s", live::DescribeResult(invited));
    return invited == live::Result::SUCCESS;
}
```

The invited user's side:

```cpp
std::array<std::byte, live::MIN_SEARCH_REPLY_BYTES> reply;

// On INVITE_RECEIVED, once the player has said yes: joins the session of the first invitation in the list.
bool AcceptInvite()
{
    size_t count = live::GetFriends(0, friends);
    if (count == 0 || !friends[0].inviteReceived)
        return false;
    live::SessionId session = friends[0].session;   // read before the answer, which clears it
    live::Result answered = live::AnswerInvite(0, friends[0].id, live::InviteAnswer::ACCEPT);
    live::Result finding = answered == live::Result::SUCCESS ? live::StartFindSession(session, reply) : answered;
    if (finding != live::Result::SUCCESS)
        Log("invitation: %s", live::DescribeResult(finding));
    return finding == live::Result::SUCCESS;        // SEARCH_DONE has the session's key and host: join as after a search
}
```

- **The inviting user** sees `inviteSent` on the friend at once, and `inviteAccepted` or `inviteRejected` once the
  friend has answered. Entries that are no confirmed friends are left out of an invitation. `RevokeInvites(port,
  session, friends)` takes invitations back, all of the user's with no friend named. The invitations end by
  themselves when the user's state names another session or none. A friend whose state names the user's own
  session loses the three marks: a friend who accepts and joins at once may never show `inviteAccepted`, so the
  friend's `session` is the sign that the friend came, and the mark that the friend is on the way.
- **The invited user** gets `INVITE_RECEIVED` once for each invitation, and the friend's entry shows
  `inviteReceived` with the invitation's session, title and time while the list is watched. A friend who is
  `joinable` can be joined without an invitation: `StartFindSession(friend.session, reply)`.
- **An invitation to another title:** `AnswerInvite(..., ACCEPT)` writes a record of it to the hard disk before the
  answer is sent (`FAILED` when the disk refuses, and nothing is sent). The player then starts that title, which
  calls `TakeAcceptedInvite` once at start-up, before its menus: within 15 minutes of the acceptance it gets the
  user who accepted, the users that were signed in on each port, and the inviting friend with the session to join.
  The call removes the record and needs neither the network nor a sign-in.

```cpp
// At start-up. True when the title was started to join a session.
bool JoinAcceptedInvite()
{
    live::AcceptedInvite invite;
    if (!live::TakeAcceptedInvite(&invite))
        return false;
    live::SignInOptions options;
    options.players[0].user = invite.acceptedBy;
    pendingSession = invite.inviter.session;        // StartFindSession once signed in
    return live::StartSignIn(options) == live::Result::SUCCESS;
}
```

### Notifications

`GetNotifications(port)` gives what waits for a user, for an icon, whether the list is watched or not:

| Bit | Set while |
|---|---|
| `NOTIFICATION_FRIEND_REQUEST` | a request to be friends waits for the user's answer |
| `NOTIFICATION_INVITE` | an invitation to a session waits for the user's answer |
| `NOTIFICATION_NEW_INVITE` | an invitation has arrived that the title has not acknowledged (`AcknowledgeNewInvite`) |

An invitation that arrives while the list is not watched is told by `INVITE_RECEIVED` and the two invitation bits;
its session shows once the list is watched, and the invitation is then told once more.

## Leaderboards

`<xodk/live/statistics.hpp>` reads and writes the title's leaderboards: numbered boards, each a ranking of users by a
64-bit rating (`STATISTIC_RATING`, the highest first), with up to 64 further numbered values for each user, each a
32-bit integer, a 64-bit integer or a double. Which boards and values a title has is set up with the service's own
tools. The sign-in asks for the service: `options.statistics = true`.

```cpp
constexpr uint32_t BOARD = 1;
constexpr uint16_t STATISTIC_WINS = 1;

std::array<std::byte, 2048> boardReply;

// After a match: the user's new rating and wins.
bool WriteResult(live::UserId user, int64_t rating, int32_t wins)
{
    std::array<live::Statistic, 2> values = {live::Statistic{live::STATISTIC_RATING, live::StatisticKind::INTEGER_64, rating, 0},
                                             live::Statistic{STATISTIC_WINS, live::StatisticKind::INTEGER_32, wins, 0}};
    live::StatisticEntry entry{user, BOARD, values};
    live::Result started = live::StartWriteStatistics(std::span(&entry, 1));
    if (started != live::Result::SUCCESS)
        Log("leaderboard: %s", live::DescribeResult(started));
    return started == live::Result::SUCCESS;
}

// The board's first ten rows, each with the user's wins.
bool StartPage()
{
    static constexpr std::array<uint16_t, 1> NUMBERS = {STATISTIC_WINS};
    live::LeaderboardOptions options;
    options.leaderboard = BOARD;
    options.statisticNumbers = NUMBERS;
    options.replyBuffer = boardReply;
    return live::StartReadLeaderboard(options) == live::Result::SUCCESS;
}

// On STATISTICS_DONE with SUCCESS after StartPage.
void DrawPage()
{
    for (size_t index = 0; index < live::GetLeaderboardRowCount(); index++) {
        live::LeaderboardRow row;
        live::Statistic wins;
        if (live::GetLeaderboardRow(index, &row) && live::GetLeaderboardStatistic(index, 0, &wins))
            DrawRow(row.rank, row.gamertag.data(), row.rating, wins.integer);
    }
}
```

- **One request runs at a time:** a write, a read, a page or a reset. A second `Start...` answers `BUSY`; each
  request's end is `STATISTICS_DONE`, and `GetStatisticsRequestResult` says the same.
- **A write** takes up to 20 entries of up to 64 values, read during the call, in a message of at most 4 096 bytes
  (20 bytes an entry, 7 to 11 a value): more answers `INVALID_ARGUMENT` or `TOO_LARGE`. The rating is a value like
  the others: write it with the number `STATISTIC_RATING`.
- **A read** (`StartReadStatistics(entries, replyBuffer)`) names up to 20 entries, each a user, a board and the
  numbers wanted. The reply stays in the title's buffer until the next request (`GetStatisticsReplyBytes(entries)`
  says how many bytes it needs; a buffer that is too small fails the read with `FAILED`), and
  `GetReadStatistic(entryIndex, statisticIndex, &value)` reads a value by its place in the request. A value the user
  does not have has the kind `NONE`.
- **A page** has up to 100 rows in the order of the ranks, from `firstRank` on or, with `aroundUser`, from that
  user's entry. `GetLeaderboardReplyBytes(maximumRows, statisticCount)` sizes the buffer. Each row has the user's
  ID, rank, rating and gamertag, and `GetLeaderboardStatistic(row, index, &value)` gives the row's further values in
  the order the service sent them, each with its number. `GetLeaderboardSize()` is the number of users on the board.
- **`StartResetStatistics(user, board)`** removes a user's entry; board 0 removes it from every board of the title.
- A sign-in that did not ask for the service, or was not granted it, answers `SERVICE_NOT_GRANTED`; a failure of
  the service's own is `SERVICE_FAILED` with `GetServiceCode()`.

## What a sign-in costs

- **The network:** the first `StartSignIn` starts the network when it is not running, which waits up to 10 seconds
  for a DHCP address. Start it earlier, behind the loading screen (`network::Initialize`), and `StartSignIn` returns
  at once.
- **Memory:** about 180 KB, taken at the first `StartSignIn` and kept until `Shutdown`: the sign-in, the presence,
  matchmaking and statistics clients, 30 console connections with their waiting packets, and the quality listeners
  and lookups. A user's friends list takes 22 KB more at the user's first call of `<xodk/live/friends.hpp>`, kept
  until `Shutdown` as well. Reading or writing a list file takes up to 110 KB from the heap for the length of the
  call.
- **Per frame:** `Update` allocates nothing: not in a steady frame, not in one that sends a pulse or a changed
  state, and not with a watched friends list or a leaderboard request under way. Packets between consoles are sealed
  and opened without the heap as well.
- **Threads:** none of Live's own. The datagrams of the sign-in and of the consoles' sessions are handled on the
  network's thread as they arrive, so a quality probe or a title's packet is answered without waiting for a frame;
  `Update` once a frame steps the requests and makes the events. `Update` holds the network's lock for its step
  alone: what a sign-in reads from and writes to the hard disk, and the arithmetic of its key exchange with the
  gateway, run on the thread that calls `Update` with the lock released, so they cost that frame their time and the
  network's thread and the title's sockets nothing.
- **The disk:** a sign-in writes what the service's own client library writes: the machine's account in its
  configuration sector when the service made a new one, the tickets and each user's sign-in time in files under
  `E:\CACHE`, and the console's clock when a server says it is too far off. `GetStoredUsers` and `CheckPasscode`
  read the disk: call them once, not each frame.
- **The lists on the disk:** each user's friends list (99 KB for eight users) and mute list (37 KB) are kept in
  files under `E:\CACHE` that every title on the console shares, so that a sign-in fetches a list only when it has
  changed. `StartSignIn` reads both files. A user for whom the service holds no list (it answers the sign-in with
  version 0, and the disk has none) gets no file written: XODK writes a list file only when there is a list to keep. They are written by the `Update` that follows the event, with the
  network's lock released, so the write costs that one frame its time and the network nothing: after a
  sign-in whose service sent a list, after `StopWatchingFriends` when the watched list changed, after each mute and
  its end, and by `SignOut` for a list that is still watched. `AnswerInvite` writes the one-sector record of an
  invitation to another title in the call, and `TakeAcceptedInvite` reads and clears it.

## When it does not sign in

`live::SetLogLevel(live::LogLevel::STEPS)` writes a line to the debug output for each state, each step of the sign-in
and each event, each starting `live: ` (`bin/xodk log HOST` shows them, [debugging](debugging.md)). A failure's line
has the codes behind it, and `GetDiagnostics()` gives them with the counters:

| Counter | Says |
|---|---|
| `ticketDatagramsSent` | 0 with cached tickets; growing without a state change: the ticket servers do not answer |
| `gatewayDatagramsSent`, `packetsSent` | the key exchange and what followed it |
| `gatewayResponsesDropped` | answers to the key exchange that did not check out: a ticket for another gateway or console |
| `pulseRepliesReceived`, `pulseRepliesDropped` | the gateway answers the console's pulses while the connection stands |
| `serviceCode`, `detailCode` | the result as the service's own client library names it, and its code for the cause |
| `ticketServerError` | the Kerberos error (RFC 4120) that ended the sign-in |
| `keyExchangesReceived`, `keyExchangesDropped` | key-exchange messages from other consoles, and the ones that failed a check |
| `longestLockHoldMicroseconds` | the longest a Live call, `live::Update` included, has held the network's lock in this sign-in |
| `longestNetworkWaitMicroseconds` | the longest the network's thread has waited for that lock in this sign-in: how long a packet's handling was put off |
| `networkStackUsedBytes`, `networkStackBytes` | the most of its stack the network's thread has used, by Live, the network stack and the interrupts that arrived on it, and the stack's size; a stack that overflows stops the console without a bug check, so a title's statistics line is the place to watch the margin |
| `lastKeyExchange` | what became of the last one (`DescribeKeyExchangeOutcome`): the first thing to read when two consoles do not connect |

| Symptom | Check |
|---|---|
| `GetStoredUsers` returns 0 | the console has no account: make one with a dashboard that signs up with the service |
| `SERVICE_UNREACHABLE` at once | the console's DNS servers do not know the service's names: set the service's DNS server in the dashboard |
| `SERVICE_UNREACHABLE` after seconds | UDP ports 88 and 3074 towards the service; the log's last step says which server |
| `USER_REFUSED` | the account is another service's, or the service removed it |
| a search finds no session | both consoles run the same title ID and version; the host's create ended with `SUCCESS`; the query exists at the service |
| a quality lookup ends with the host not `contacted` | the host listens (`StartListening`) with the key registered; the host's console address in the search result is its current one: after a new sign-in, wait for `HOSTED_SESSION_ADVERTISED` |
| the console stays `PENDING`, then `LOST` | `lastKeyExchange` on both consoles: `OWN_ADDRESS_DIFFERS` on the host means the joining console holds an old address of the host; `SESSION_NOT_REGISTERED` that the host did not register the key; `WRONG_KEY` that the two keys differ |
| consoles behind NATs do not connect | each console's `GetNATType`; UDP port 3074 must leave both networks |
| the friends list stays without states, a request never shows | the list is watched (`WatchFriends`); `GetServiceStatus(Service::PRESENCE)` |
| a friend never sees an invitation | the inviting user's state names the invitation's session (`SetUserState`) before `InviteFriends`; the friend is a confirmed friend, not a request |
| a leaderboard call answers `SERVICE_NOT_GRANTED` | the sign-in asked for the service (`options.statistics`); the service grants it to the title's ID |

## Testing against a service

- **A test service** on the local network or the internet, with accounts made for testing: friend requests, removals
  and leaderboard writes change an account for good, and a sign-in writes to the console (the machine's account, the
  ticket and list files under `E:\CACHE`, the clock when a server says it is off).
- **Pointing a console at it:** the service's DNS server in the dashboard's network settings. A test build may set
  the DNS servers itself before the sign-in, from a build option that is empty in a shipped build:
  `network::Initialize` with `Ipv4Settings::primaryDns` set (`AddressMode::CONSOLE_SETTINGS` keeps the rest), or
  `network::SetDnsServers` once the network runs ([networking](networking.md)). Give that build a title version of
  its own ([Which service](#which-service)).
- **Two consoles on one network** connect over their local addresses, with no NAT between them: that run says
  nothing about routers. Run the host and the joining console on two networks, in both directions, and once without
  the quality lookup, so that the key exchange is the first thing the two consoles send each other.
- **xemu** signs in, watches friends and reads leaderboards against a service the PC reaches, from a disk that holds
  an account. Two xemus on one PC share the PC's address, so a session between them needs a network that gives each
  a public address of its own; NAT behaviour, latency, loss and the bandwidth limit under load are a console's to
  show.
- **What to keep of a failed run,** from both consoles: the log at `LogLevel::STEPS`, `GetDiagnostics()` at the
  failure, `GetNATType()` and `GetConnectionInfo()`, and the title's ID and version.

## Samples

- [`samples/live/live_sign_in`](../samples/live/live_sign_in/) signs the first stored user in and shows the
  state, the matchmaking service, the NAT type and the events with XODK UI.
- [`samples/live/live_session`](../samples/live/live_session/) hosts a session on one console and, on another,
  searches for it, measures the host, joins it and exchanges datagrams with it through an ordinary socket.
- [`samples/live/live_friends`](../samples/live/live_friends/) shows the first user's friends with their states,
  answers requests and invitations, invites a friend to a session it hosts, and writes to and reads a leaderboard.
