# Writing an Xbox Live title

For a title that signs users in, puts consoles together in sessions, shows friends and invitations or keeps
leaderboards. The API with every table, limit and code sample is [`docs/live.md`](../docs/live.md); this page is the
rules that keep such a title working on two real networks, each with its reason. Names in backticks are relative to
`xodk/`. Headers: `<xodk/live/live.hpp>`, `sessions.hpp`, `friends.hpp`, `statistics.hpp` (C: the same names with
`.h`); `xodk.hpp` includes them all.

Not built, so do not design for it: voice, messages, content download, title updates, teams and competitions, storage,
system link, a title's own servers behind the service, accounts on memory units, and the hand-off to the dashboard's
network, sign-up and account pages ([`docs/live.md`](../docs/live.md), "What works today").

## Set-up

1. **Set `XODK_TITLE_ID` and `XODK_TITLE_VERSION` in the Makefile.** The service is told both at every sign-in, and
   two consoles meet only when both run the same ID and version. Which IDs a service takes is the service's matter.
2. **Write the ID as two capital letters and a number (`AB-001`), or eight hex digits.** The letters become the upper
   two bytes of the 32-bit ID as they are typed, so `ab-001` is another title to the service than `AB-001`.
3. **The version is a 32-bit number, 0 when unset.** Raise it when the title's sessions or leaderboards change
   meaning; it is also part of what a cached sign-in ticket is filed under ([Which service](#which-service-and-test-builds)).
4. **Start from the closest sample:** `samples/live/live_sign_in` (sign-in, state, events), `samples/live/live_session`
   (host, search, measure, join, sockets), `samples/live/live_friends` (friends, invitations, a leaderboard).

```make
XODK_TITLE_ID := AB-001
XODK_TITLE_VERSION := 3
```

## The frame: one thread, one `Update`

1. **Call `live::Update()` once a frame, signed in or not, then drain `live::NextEvent` until it returns false**
   (`while (live::NextEvent(&event))`). `Update` steps every request and makes the events; only the 32 newest are kept.
2. **Make every Live call from the thread that calls `Update`.** The API is made for one thread: Live starts none,
   no call waits for the service and none calls back. Never call Live from an audio callback, a worker thread or a
   thread that reads sockets: hand the work to the frame's thread.
3. **Sockets to secure addresses work from any thread** (one thread at a time per socket). Packets are sealed on the
   sending thread and opened on the network's thread, so a network thread of the title's own needs no `Update`.
4. **Start the network behind the loading screen** (`network::Initialize(nullptr)`). The first `StartSignIn` starts it
   otherwise and waits up to 10 s for a DHCP address; with no cable or address it answers `NO_NETWORK`.
5. **Budget the memory:** about 180 KB from the first `StartSignIn` until `live::Shutdown`, 22 KB more for each user
   whose friends list is used, and up to 110 KB of heap for the length of a call that reads or writes a list file.
   Reply buffers (searches, leaderboards) are the title's own: allocate them once.
6. **Keep disk work out of play.** `GetStoredUsers`, `CheckPasscode` and `TakeAcceptedInvite` read the disk, and
   `StartSignIn` reads the friends and mute list files: call them from a menu, once, never each frame. `Update`
   itself allocates nothing; a frame that writes a list file (after a sign-in, `StopWatchingFriends`, a mute) pays
   the write once.
7. **On leaving, `live::Shutdown()` before `network::Shutdown`.** `SignOut` alone keeps the memory and the registered
   session keys.

## Signing in

1. **The title picks the users.** `GetStoredUsers` lists the console's accounts with the one that started a sign-in
   last first: offer `stored[0]` first, and let the player choose among the others. It returning 0 means the console
   has no account: say so; accounts are made by a dashboard that signs up with the service, never by a title.
2. **Players go by controller port:** `options.players[port].user`. A guest is `players[port].guestOfPort = hostPort`
   with `user` left 0; guests have no friends list, voice or purchases (`GUEST_NOT_ALLOWED`).
3. **A `StoredUser` with `requiresPasscode` needs its four inputs** in `players[port].passcode`. Ask for them on a
   screen of the title's and check with `CheckPasscode` (local, nothing is sent) before `StartSignIn`, which answers
   `WRONG_PASSCODE` otherwise.
4. **Ask only for the services used:** `options.matchmaking` (on by default), `options.statistics` for leaderboards.
   After `SIGNED_IN`, `GetServiceStatus` says whether each was granted; a call to one that was not answers
   `SERVICE_NOT_GRANTED`.
5. **Show progress while `SIGNING_IN`, with no time-out of the title's own.** A sign-in ends by itself within 90 s;
   a service that tests the NAT adds up to 17 s before `SIGNED_IN`.
6. **Show a result for every failure,** with `DescribeResult` in the log and words of the title's on screen:

| Result | Show the player |
|---|---|
| `NO_NETWORK` | no cable or address: the dashboard's network settings |
| `NO_ACCOUNT`, no stored user | this console has no account for the service |
| `WRONG_PASSCODE` | the pass code is wrong: ask again |
| `SERVICE_UNREACHABLE`, `SERVERS_BUSY`, `THROTTLED` | the service cannot be reached now: offer to try again, not in a loop |
| `UPDATE_REQUIRED` | the service refuses this version: play offline (XODK has no title update) |
| `USER_REFUSED` | the account is not known to this service: the dashboard's account management |
| `SERVICE_FAILED` | the service's code (`GetServiceCode()`), for support |
| `CONNECTION_LOST`, `SIGNED_IN_ELSEWHERE` | the connection to the service ended, or the user signed in on another console |

7. **A signed-in user may be flagged.** `GetUser(port).needsAccountManagement` with `serviceCode` means the service
   answered the sign-in with a failure code for that user, who is signed in all the same. Tell the player the account
   needs attention in the dashboard, and decide whether the title lets a flagged account play online.
8. **Live never signs in again by itself.** `SIGN_IN_ENDED` with a result other than `SUCCESS` leaves the state
   `FAILED` until `StartSignIn` or `SignOut`: every request under way ends with `NOT_SIGNED_IN`, every connected
   console is lost, a hosted session stays the console's. Take the players out of online play, say why, and offer to
   sign in again; a sign-in that follows advertises the hosted session again ([Hosting](#hosting-a-session)).

## Which service, and test builds

1. **Name no server.** The service is the one whose DNS answers the Xbox Live names of the ticket servers, asked of
   the DNS servers the network runs with: the console's network settings when set by hand, else DHCP's. A shipped
   build holds no service address or DNS server.
2. **A test build may set the DNS servers before the sign-in,** from a make variable that is empty by default, so the
   shipped build cannot carry it: start the network with settings, or call `network::SetDnsServers` once it runs.

```make
TEST_SERVICE_DNS ?=
XODK_CXXFLAGS_EXTRA += -DTEST_SERVICE_DNS='"$(TEST_SERVICE_DNS)"'
```

```cpp
// Starts the network; a test build (make TEST_SERVICE_DNS=ADDRESS) asks that server for the service's names.
bool StartNetwork()
{
    network::Ipv4Settings settings{};
    settings.mode = network::AddressMode::CONSOLE_SETTINGS;
    std::optional<network::Ipv4Address> testServer = network::ParseAddress(TEST_SERVICE_DNS);
    if (testServer.has_value())
        settings.primaryDns = *testServer;
    network::InitializeResult started = network::Initialize(testServer.has_value() ? &settings : nullptr);
    if (started != network::InitializeResult::SUCCESS)
        Log("network: %s", network::DescribeInitializeResult(started));
    return started == network::InitializeResult::SUCCESS;
}
```

3. **A console remembers its service.** A sign-in's tickets are kept on the hard disk (`E:\CACHE`); the service
   ticket is filed under the users, the title's ID, its version and the services asked for, and holds the gateway's
   address. While that ticket is in the first half of its life a sign-in uses it and its gateway and asks no DNS
   server. A console moved to another service therefore keeps signing in to the old one, while its gateway answers,
   until the ticket has aged or the build has another `XODK_TITLE_VERSION`. Give a build for another service its own
   version, and read `ticketDatagramsSent` (0: cached tickets were used) before concluding which service answered.
4. **A sign-in writes to the console** (the machine's account, the ticket and list files, the clock when a server says
   it is off): say so in a test title's README, as the samples do.

## Hosting a session

1. **Create, then open on `SESSION_REQUEST_DONE` with `SUCCESS`:** `GetHostedSession`, `RegisterSessionKey`, bind the
   title's socket, `StartListening`. The service makes the ID and the key.
2. **Keep attributes few and small.** A create or update is one message of at most 4 096 bytes (`TOO_LARGE` beyond):
   up to 64 attributes, each an integer, a text of up to 399 bytes or a blob of up to 800, with the kind part of the
   ID (`MakeAttributeId`). Attributes and queries exist at the service only when they are set up there.
3. **Update when slots or data change, through one pending flag.** One create, update or delete runs at a time and a
   second answers `BUSY`: mark the session as out of date on `CONSOLE_CONNECTED` and `CONSOLE_LOST`, and send the
   update when `GetSessionRequestResult()` is not `RUNNING` (`live_session`'s `StepHost`). `StartUpdateSession`
   replaces the slots and sends the attributes given; the others stay.
4. **Publish what a searching console needs in the listener's data** (`ListenOptions::data`, up to 256 bytes): the
   title's own protocol version, the mode, the players. It comes from the host itself, whatever the service keeps of
   the attributes. `enabled = false` tells searchers the session takes nobody now; call `StartListening` again to
   change data, rate or switch.
5. **The host does nothing for a joining console.** Its key exchange is answered on the network's thread; it shows as
   `CONSOLE_CONNECTED`, as a datagram's sender or as an accepted connection's peer. `GetConsoleAddress(from.address,
   ...)` gives the address to hand on to the other players, who each connect to it.
6. **After a new sign-in Live advertises each hosted session again by itself** (the console's address changed).
   `HOSTED_SESSION_ADVERTISED`: go on hosting. `HOSTED_SESSION_LOST`: unregister the key and create a new session.
   Until one of the two has come, a create, update or delete may answer `BUSY`. The consoles that were connected are
   gone either way and join again through a search.
7. **Delete what was created:** `StartDeleteSession`, then `UnregisterSessionKey` (which ends the connections and the
   listener), then close the socket. The console hosts at most four sessions, and a fifth takes the oldest out of its
   hands, so a title that never deletes leaves sessions at the service that it can no longer remove.

## Finding a session

1. **The reply buffer is the title's and must outlive the results:** text and blob attributes point into it until
   the next search. Size it with `GetSearchReplyBytes(maximumResults, kinds)` (at least `MIN_SEARCH_REPLY_BYTES`,
   280). A reply longer than the buffer gives only the sessions that fit: fewer results than the service holds, with
   no error.
2. **Do not trust the service to have filtered.** A service with no such query installed for the title answers with
   the title's sessions, whatever the parameters. Filter on the console: the slots, an attribute where the result
   has one (`GetSearchResultAttribute` returns false when it does not), and the protocol version and mode in the
   host's listener data from the quality lookup.
3. **Skip a result whose `host` equals `GetOwnConsoleAddress()`:** it is this console's own session, and its secure
   address would be 127.0.0.1.
4. **`StartFindSession(id, buffer)` finds one session by its ID,** without attributes: for a friend's session or an
   invitation's. `SUCCESS` with 0 results means the session is gone.
5. **One search runs at a time** (`BUSY`); a request with no answer ends with `TIMED_OUT` after 30 s. Show the search
   as running until `SEARCH_DONE`.

## Measuring hosts

1. **Measure before joining** (`StartQualityLookup`, no key registered yet): it is the first test that a host's
   address answers at all, and gives the round trip, the bandwidth each way and the host's listener data. At most 8
   hosts a lookup and two lookups at once; more results go in turns.
2. **Read the counts as pairs.** `probesAnswered` counts pairs answered whole, `probesSent` every pair and the
   request for the host's data: with nothing lost, 8 probes read "8 answered of 9 sent". Each lost pair is sent once
   more (up to 5, each after 2 s), so the pairs sent again are `probesSent - 1 - probesAnswered`.
3. **A host is usable when `contacted` and not `disabled`.** One that never answers is done with after 10 s as not
   `contacted`; `minimumRoundTripMilliseconds` of `0xFFFF` and a bandwidth of 0 mean "not measured", not "bad".
4. **Pick the lowest `medianRoundTripMilliseconds` among the usable hosts** that pass the title's own filter, copy
   what is needed of `data` (valid until the release), then `ReleaseQualityLookup`. Show
   `GetQualityPendingCount` as progress.

## Connecting, and sockets over secure addresses

1. **The order:** `RegisterSessionKey(result.session, result.key)`, `GetSecureAddress(result.host, result.session,
   &address)`, then an ordinary UDP or TCP socket to `{address, the title's own port}`. `GetSecureAddress` sends
   nothing; the first datagram or `Connect` starts the key exchange and waits for it. `ConnectToConsole` starts it
   without sending anything of the title's.
2. **Show "connecting" until `CONSOLE_CONNECTED` or `CONSOLE_LOST`, with no shorter time-out of the title's.** A
   direct path completes in under a second. When the first message does not get through, the exchange repeats every
   second and, from the first repeat on, asks the service to open the other console's NAT: such a connect completes
   after one to several seconds. Live gives up after 10 s.
3. **A datagram carries at most `live::MAX_DATAGRAM_BYTES` (1 304).** A longer one is refused
   (`network::Result::INVALID_ARGUMENT`, `EMSGSIZE`) and fragments are not carried: cut the title's messages to that
   size for secure peers. TCP segments size themselves.
4. **Treat a failed send as a dropped packet, not as an error to retry in a loop.** While the key exchange runs,
   waiting packets are bounded: `TIMED_OUT` (`EWOULDBLOCK`) with 16 KB of one socket waiting, `OUT_OF_RESOURCES`
   (`ENOBUFS`) with 16 packets waiting in all. After a loss, `SendTo` answers `UNREACHABLE` (`EHOSTUNREACH`).
5. **Pace sends below `GetConnectionInfo().upstreamLimitBitsPerSecond`** (0: no limit), all consoles together. A
   packet over the allowance is dropped as it leaves while the send reports success; each packet counts with its
   headers (a 1 000-byte datagram as 1 074 bytes) plus a millisecond of line time.
6. **Code ported from other sockets must expect what differs** ([`docs/live.md`](../docs/live.md), "What the sockets
   may do with a secure address"): a timed-out `recv` on a socket connected to a secure address ends with
   `ETIMEDOUT`, on an unconnected one with `EWOULDBLOCK`, so test for both; a port without a socket refuses TCP at
   once and drops UDP silently; a console that never answers refuses the waiting `connect` after 10 s
   (`ECONNREFUSED`); a lost console gives `ECONNRESET` on its streams and `EHOSTUNREACH` on new sends;
   `getsockname` gives the port at 0.0.0.0.
7. **Handle `CONSOLE_LOST` once for each console:** remove the player, close its streams, update the slots. A console
   is lost after 10 s without an answer to the key exchange, 130 s of silence (Live sends a pulse itself every 20 s),
   a goodbye, or the end of this console's sign-in. The title needs no keep-alive of its own for the connection, only
   for its own notion of a player who stopped playing. A connection the title ends itself leaves no event.
8. **Leaving:** `UnregisterSessionKey` (every console of the session is told) or `ReleaseSecureAddress` for one
   console; a lost console gets a new secure address from the next `GetSecureAddress`. At most 4 keys and 30
   consoles at a time (`TABLE_FULL`).

## NAT

1. **`GetNATType()` is the service's measurement, decided during the sign-in:** `STRICT` when a second gateway of
   the service sees the console at another public port than the first, `MODERATE` when the port is the same and a
   test packet from another sender does not come in, `OPEN` otherwise.
2. **`OPEN` is not proof.** It is also the answer when the service offers nothing to test with (no second gateway,
   or one that does not answer), so a router that maps each destination to its own port reads `OPEN` at such a
   service. Use the type to explain a failure, never to skip the connect or its time-out.
3. **`GetConnectionInfo()`** gives the public address and port the service sees, for a diagnostics screen, and the
   upstream limit. All zeros while not signed in.
4. **When a connect fails** (`CONSOLE_LOST` while `PENDING`, a refused `connect`): tell the player the host could
   not be reached, show this console's NAT type, and offer another host. For support, the text is: UDP port 3074
   must leave both networks. Never report it as "the service is down": the sign-in still stands.

## Friends and invitations

1. **`WatchFriends(port)` once signed in, `GetFriends` again on every `FRIENDS_CHANGED`.** Without watching, the list
   is the one the sign-in found, with nobody's state, and nothing is fetched. The list arrives ordered for display:
   invitations first, then requests, friends online, the rest by gamertag.
2. **A user's changes run one at a time** (`BUSY`): `RequestFriend`, `AnswerFriendRequest`, `RemoveFriend`,
   `InviteFriends`, `RevokeInvites`, `AnswerInvite`, `MuteUser`. `SUCCESS` means started; `FRIENDS_REQUEST_DONE` says
   how it ended, and what the service made of it reaches the list through `FRIENDS_CHANGED`.
3. **A request by gamertag is apart:** `RequestFriendByGamertag` needs the list watched (`FAILED` otherwise), runs
   beside the other changes, and ends within 60 s with `GAMERTAG_REQUEST_DONE` and `GetGamertagRequestResult`
   (`NOT_IN_LIST` for a gamertag the service does not know).
4. **Publish the state before inviting.** `SetUserState(port, {playing, joinable, session, data})` names the session;
   `InviteFriends` invites to that session, and the invitations end when the state names another session or none.
   Up to 32 bytes of title data, of which a service may pass on only the first 8: put what friends' screens need
   there. A state reaches the service with the next pulse (within 5 s) and friends when the service passes it on:
   never wait on a friend's screen in step with yours.
5. **On `INVITE_RECEIVED`, ask the player; then read the session, answer, find, join:** read `friend.session` from
   the entry with `inviteReceived` before `AnswerInvite(..., ACCEPT)` clears it, then `StartFindSession` and join as
   after a search. A `joinable` friend can be joined the same way without an invitation.
6. **The friend's `session`, not a mark, says that an invited friend came.** A friend whose state names the user's
   own session loses `inviteSent`, `inviteAccepted` and `inviteRejected` at once, so one who accepts and joins
   quickly may never show `inviteAccepted`.
7. **Call `TakeAcceptedInvite` once at start-up, before the menus.** An invitation to this title accepted in another
   one (within 15 minutes) names the user to sign in and the session to find; the call needs no network and removes
   the record.
8. **`GetNotifications(port)` gives waiting requests and invitations for an icon,** watched or not
   (`AcknowledgeNewInvite` once shown). The mute list (`GetMutedUsers`, `MuteUser`, `UnmuteUser`) changes when the
   service has taken the change; `FRIENDS_CHANGED` tells that as well.

## Leaderboards

1. **Sign in with `options.statistics = true`** and check `GetServiceStatus(Service::STATISTICS)`. Boards and values
   exist at the service only when they are set up there.
2. **One request at a time** (a write, a read, a page or a reset; `BUSY`), each ending with `STATISTICS_DONE`. Queue
   a page read behind the write that precedes it.
3. **A write** takes up to 20 entries of up to 64 values in at most 4 096 bytes, read during the call. The rating is
   a value like the others: number `STATISTIC_RATING`, the board's order, highest first.
4. **Replies stay in the title's buffer until the next request.** Size it with `GetStatisticsReplyBytes(entries)` or
   `GetLeaderboardReplyBytes(maximumRows, statisticCount)`; a read into a buffer that is too small ends `FAILED`.
5. **A page** has up to 100 rows from `firstRank` or from `aroundUser`'s entry; take each further value's number
   from `statistic.number`, since the service orders them.
6. **A value nobody wrote reads as kind `NONE` at one service and as a typed 0 at another.** Treat both as "no
   value yet".

## Events

Poll `NextEvent` until false after every `Update`. Every call answers with one `live::Result`
(`DescribeResult(result)` for the log); a `Start...` call that answers `SUCCESS` has only started.

| Event | The title |
|---|---|
| `SIGNED_IN` | reads `GetUser`, `GetServiceStatus`, `GetNATType`; `WatchFriends`; publishes the user's state |
| `SIGN_IN_ENDED` | `result` is why (`SUCCESS` after `SignOut`): leaves online play, tells the player, offers to sign in again |
| `SESSION_REQUEST_DONE` | `result`, `session`: after a create, opens the session; after an update or delete, sends the next pending one |
| `SEARCH_DONE` | `result`: reads the results, filters, starts the quality lookup or the join |
| `QUALITY_LOOKUP_DONE` | `lookup`: reads `GetQualityInfo` of each host, picks one, releases the lookup |
| `CONSOLE_CONNECTED` | `console`: the secure address is connected; the host counts the player and updates the slots |
| `CONSOLE_LOST` | `console`: removes the player; a joining console whose host is lost leaves the session |
| `HOSTED_SESSION_ADVERTISED` | `session`: goes on hosting after a new sign-in |
| `HOSTED_SESSION_LOST` | `session`, `result`: unregisters the key, creates a new session |
| `FRIENDS_CHANGED` | `port`: reads `GetFriends` and `GetMutedUsers` again |
| `INVITE_RECEIVED` | `port`: shows the invitation |
| `FRIENDS_REQUEST_DONE` | `port`, `result`: says a failed change; starts the next one that waits |
| `GAMERTAG_REQUEST_DONE` | `port`, `result`: says whether the gamertag was found |
| `STATISTICS_DONE` | `result`: reads the reply; starts the next request that waits |

`GetDiagnostics().eventsDropped` above 0 means the title did not drain the events in time.

## Debugging

1. **Turn the log on in development builds:** `live::SetLogLevel(live::LogLevel::STEPS)` prints a `live: ` line for
   each state, sign-in step and event (`STATES`: state changes only, with the service's codes behind a failure).
   Read it with `bin/xodk log HOST --grep "live: "` ([`docs/debugging.md`](../docs/debugging.md)).
2. **Read `GetDiagnostics()` when something does not connect** ([`docs/live.md`](../docs/live.md) has every
   counter): `ticketDatagramsSent` (0: cached tickets were used; growing with no state change: the ticket servers do
   not answer), `serviceCode`, `detailCode` and `ticketServerError` behind a failed sign-in, and `lastKeyExchange`
   on both consoles when two do not connect: `SESSION_NOT_REGISTERED` (the host registered no key), `WRONG_KEY`,
   `OWN_ADDRESS_DIFFERS` (the joining console holds an address from before the host's last sign-in).
   `longestLockHoldMicroseconds` and `networkStackUsedBytes` of `networkStackBytes` belong on a statistics line.
3. **For a freeze, start the state lines at start-up:** `xodk::debug::output::StartStateLines(10)` prints free
   memory, heap use and every thread's stack use every 10 s; the last lines before the freeze say whether memory or
   a stack ran out. A stack that overflows stops the console without a bug check; `xodk::runtime::threads::GetStackUses`
   gives the same figures to the title, and `XODK_THREAD_STACK_SIZE` raises the stacks.
4. **Match the symptom** in [`docs/live.md`](../docs/live.md), "When it does not sign in": `SERVICE_UNREACHABLE` at
   once (the DNS servers do not know the service), after seconds (UDP 88 and 3074 towards the service), a search
   that finds nothing (ID and version differ, or the create did not end with `SUCCESS`), a host not `contacted` (not
   listening, or an address from before its last sign-in), `PENDING` then `LOST` (`lastKeyExchange` on both).
5. **For a bug report, capture from both consoles:** the `live: ` log at `STEPS`, `GetDiagnostics()` printed at the
   failure, `GetNATType()` and `GetConnectionInfo()`, the title's ID and version, each `live::Result` that was not
   `SUCCESS` with the call that gave it, and the state lines when the title stopped.

## Testing

1. **Test against a test service,** on the LAN or the internet, with accounts made for testing: friends requests,
   removals and leaderboard writes change the account for good. Point the console at it through its DNS setting, or
   a test build through its make variable ([above](#which-service-and-test-builds)).
2. **Two consoles on one network prove little.** Behind one public address they connect over their local addresses,
   with no NAT in the path. Before calling sessions done, run host and joining console on two networks, in both
   directions, and once with the quality lookup skipped so that the key exchange is the first contact.
3. **Make the title drive itself for these runs:** a build option picks the role (host or joining console), the title
   prints `NAME: PASS`/`FAIL` for each step and `NAME: done`, and the log of both consoles is read with `bin/xodk
   log`. XODK's source repository has such titles as models (`tests/live_signin`, `tests/live_sessions`,
   `tests/live_friends`), with runners that start two consoles side by side.
4. **xemu covers the sign-in, friends and leaderboards against a service the PC reaches,** from a disk that holds an
   account. Two xemus on one PC share one address, so sessions between them need a network that gives each its own;
   routers' NAT behaviour, real latency and loss, and the bandwidth limit under load are tested on consoles only.
5. **Test the unhappy paths on purpose:** the cable pulled while signed in and while hosting, the service stopped,
   the host switched off mid-session, a full session, an invitation accepted in another title, a sign-in on a
   console with no account and with a pass code.

## Never

- **A LAN broadcast or a server browser of the title's own for Live play:** hosting and finding go through sessions,
  and a console's address means nothing without the session's key.
- **A Live call from another thread or from a callback,** or two `Update` calls a frame.
- **A blocking call or an allocation each frame around Live:** no waiting `recv` on the frame's thread, no
  `GetStoredUsers` each frame, no reply buffer made per search.
- **A service address, DNS server or account in a shipped build,** or a test DNS switch that is on by default.
- **Creating, changing or repairing accounts from a title:** that is the dashboard's.
- **Relying on one service's behaviour without a fallback:** filtered search results, more than 8 bytes of state
  data, a typed 0 for an unwritten value, a NAT type that was really tested.
- **Hiding a failure:** every `live::Result` and socket result is checked and logged, and the player is told when
  online play ends.
