// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox Live for a title: signing the console's stored users in to the online service the console is set up for,
// telling the service what each user is doing, and learning what happened since the last frame. The service is the
// one the console's network settings lead to; a title names no server. Sessions between consoles are in
// <xodk/live/sessions.hpp>, friends and invitations in <xodk/live/friends.hpp>, leaderboards in
// <xodk/live/statistics.hpp>. The C API is <xodk/live/live.h>.
//
//     std::array<live::StoredUser, live::MAX_STORED_USERS> stored;
//     size_t count = live::GetStoredUsers(stored);
//     live::SignInOptions options;
//     options.players[0].user = stored[0].id;
//     live::Result started = live::StartSignIn(options);
//     ...each frame:
//     if (live::Update() == live::SignInState::SIGNED_IN)
//         ...
//
// One sign-in exists at a time. Every function here is called from the thread that calls Update; none waits for the
// service, and none calls back into the title.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <xodk/network/network.hpp>

namespace xodk::live {

// --- Results

// Why a call or a request did not do what was asked. One set for the whole Live API.
enum class Result : uint8_t {
    SUCCESS,
    RUNNING,               // a request's state while it is under way
    BUSY,                  // a request of this kind runs already
    INVALID_ARGUMENT,
    NOT_SIGNED_IN,         // the call needs a sign-in, or this port has no signed-in user
    GUEST_NOT_ALLOWED,     // the service does not take this from a guest
    NO_NETWORK,            // no cable, or no address
    NO_ACCOUNT,            // the user is not stored on this console
    WRONG_PASSCODE,        // the user has a pass code, and the inputs given are not it
    SERVICE_UNREACHABLE,   // the service's servers did not answer
    SERVERS_BUSY,          // the service asks to try again later
    UPDATE_REQUIRED,       // the service refuses this version of the title
    USER_REFUSED,          // the service does not know a user, or refuses the account
    CONNECTION_LOST,       // the service stopped answering, or dropped the console
    SIGNED_IN_ELSEWHERE,   // the service dropped the console because a user signed in on another one
    SERVICE_NOT_GRANTED,   // the sign-in did not ask for the service, or the users may not use it
    SERVICE_FAILED,        // the service answered with a failure of its own: GetServiceCode has it
    THROTTLED,             // the service asked for this kind of request to wait
    TIMED_OUT,             // a request got no answer in 30 seconds
    TOO_LARGE,             // the request does not fit one message, or a buffer is too small for its reply
    NOT_REGISTERED,        // the session's key is not registered
    ALREADY_REGISTERED,
    TABLE_FULL,            // no room for another session key, console, lookup or friend
    OUT_OF_MEMORY,
    FAILED,                // anything else
    NOT_IN_LIST,           // the user named is not in the friends list
    ALREADY_IN_LIST,       // the user named is a friend already
};

[[nodiscard]] const char *DescribeResult(Result result);

// The service's own 32-bit code of the request that failed last with SERVICE_FAILED, for a log or a support screen.
[[nodiscard]] uint32_t GetServiceCode();

// --- Users

inline constexpr int PORT_COUNT = 4;           // controller ports, and so signed-in users
inline constexpr size_t MAX_STORED_USERS = 8;  // accounts on the hard disk
inline constexpr size_t GAMERTAG_BYTES = 16;   // 15 characters and the terminating zero

// A user's id at the service.
using UserId = uint64_t;

// An account stored on the console. A title never sees the account's key.
struct StoredUser {
    UserId id;
    std::array<char, GAMERTAG_BYTES> gamertag;
    bool requiresPasscode;  // the user set a pass code, which the title asks for and hands to StartSignIn
};

// The accounts on the console's hard disk, the one that started a sign-in last first, as the dashboard lists them;
// accounts that never signed in on this console follow in the order of the disk's account slots. Every StartSignIn
// that gets under way counts, whatever becomes of the sign-in. Returns how many. Reads the disk: call it once, not
// each frame.
[[nodiscard]] size_t GetStoredUsers(std::span<StoredUser> users);

// The four inputs of a pass code, each one of these. The values are the ones an account stores.
enum class PasscodeInput : uint8_t {
    DPAD_UP = 1,
    DPAD_DOWN,
    DPAD_LEFT,
    DPAD_RIGHT,
    X,
    Y,
    LEFT_TRIGGER = 9,
    RIGHT_TRIGGER,
};

inline constexpr size_t PASSCODE_INPUTS = 4;

// Whether the four inputs are the stored user's pass code, for a screen that says so before it signs the user in. The
// check is local; the code never leaves the console. True for a stored user without a pass code, false for a user
// that is not stored. Reads the disk.
[[nodiscard]] bool CheckPasscode(UserId user, std::span<const PasscodeInput, PASSCODE_INPUTS> inputs);

// --- Signing in

// The services a title uses. Presence, which friends, invitations and the mute list run on, comes with every sign-in;
// the sign-in's options ask for the other two.
enum class Service : uint8_t {
    MATCHMAKING,
    STATISTICS,
    PRESENCE,
};

// Who plays on a controller port.
struct Player {
    UserId user = 0;                 // a stored user's id; 0: nobody on this port, or a guest
    std::optional<int> guestOfPort;  // a guest of the user on that port (0 to 3), user staying 0; none: the user itself
    std::array<PasscodeInput, PASSCODE_INPUTS> passcode{};  // the user's pass code as the player entered it, the first
                                                            // input first; read only for a user that has one
};

struct SignInOptions {
    std::array<Player, PORT_COUNT> players{};  // by controller port, the first port first
    bool matchmaking = true;                   // ask for the matchmaking service
    bool statistics = false;                   // ask for the statistics service
};

enum class SignInState : uint8_t {
    SIGNED_OUT,  // no sign-in, or SignOut was called
    SIGNING_IN,
    SIGNED_IN,
    FAILED,      // GetSignInResult says why; SignOut or StartSignIn leaves it
};

// Starts signing the players in. SUCCESS: under way, Update says how it goes (90 seconds at most). INVALID_ARGUMENT
// (the same user on two ports, a guest without its user, no player), NO_ACCOUNT or WRONG_PASSCODE: nothing was
// started, and a sign-in that stands stays as it is. Otherwise a sign-in that stands is signed out first, and
// NO_NETWORK, OUT_OF_MEMORY or FAILED (the network's stack did not take Live's interface for secure addresses) say
// that the new one was not started. The first call takes the memory Live needs and starts the network when it is not
// running, with the console's settings, which waits up to 10 seconds for a DHCP address: a title that must not stall
// starts the network itself first (network::Initialize).
[[nodiscard]] Result StartSignIn(const SignInOptions &options);

// One step of everything Live does: call it once a frame, signed in or not. Returns the sign-in's state.
SignInState Update();

[[nodiscard]] SignInState GetSignInState();

// Why the sign-in failed or ended; SUCCESS while signed in and after SignOut, RUNNING while signing in.
[[nodiscard]] Result GetSignInResult();

// Ends the sign-in: the service and every console the title is connected to are told, and the requests under way end
// with NOT_SIGNED_IN. Registered session keys stay.
void SignOut();

// Signs out and frees the memory Live took, registered session keys included. StartSignIn takes it again. The network
// keeps running: a title that shuts the network down calls this first.
void Shutdown();

// A user of the sign-in.
struct SignedInUser {
    UserId id;                    // 0: nobody is signed in on this port; a guest has its user's id
    std::array<char, GAMERTAG_BYTES> gamertag;
    uint8_t guestNumber;          // 0: the user itself; 1 to 3: a guest of that user
    bool mayUseVoice;
    bool mayPurchase;
    bool hasMessage;              // the service has a message for the user to read in the dashboard
    bool needsAccountManagement;  // the service answered the sign-in with a failure code for this user: see below
    uint32_t serviceCode;         // the service's own code for the user at sign-in: 0 when it named none
};

// The user on a controller port (0 to 3). id is 0 for an empty port and while not signed in. A user the service
// flags with a failure code (needsAccountManagement) is signed in like the others: the service knows the user as
// online, the user's state can be set and the user counts in sessions. What the code calls for is the title's part:
// tell the player that the account needs attention and offer the dashboard's account management, and take the user
// out of online play when the title does not want a flagged account in it. serviceCode has the code for a log or a
// support screen.
[[nodiscard]] SignedInUser GetUser(int port);

// SUCCESS when the service can be used; NOT_SIGNED_IN; SERVICE_NOT_GRANTED when the sign-in did not ask for it or the
// service refused it; SERVICE_UNREACHABLE when the service gave no answer about it.
[[nodiscard]] Result GetServiceStatus(Service service);

// --- What a user is doing

inline constexpr size_t MAX_STATE_DATA_BYTES = 32;

// The id the matchmaking service gives a session (sessions.hpp).
struct SessionId {
    std::array<uint8_t, 8> bytes;

    friend constexpr bool operator==(const SessionId &, const SessionId &) = default;
};

// What friends see of a user. Live names the users to the presence service by itself during the sign-in, in a
// request that carries no state, and publishes each as online when the title is signed in; the title says the rest.
struct UserState {
    bool playing = false;             // in play, not in the title's menus
    bool joinable = false;            // friends may join the session
    bool voice = false;               // the user has a voice headset
    SessionId session{};              // the session the user is in; zeros: none
    std::span<const std::byte> data;  // up to MAX_STATE_DATA_BYTES the title's own screens understand; a service may
                                      // pass only the first 8 on to friends
};

// Sets the state of the user on a port. It reaches the service with the next pulse (within 5 seconds) and friends when
// they next ask. INVALID_ARGUMENT for too much data or a port that does not exist, NOT_SIGNED_IN, GUEST_NOT_ALLOWED.
[[nodiscard]] Result SetUserState(int port, const UserState &state);

// --- The connection

// How the console's network lets other consoles reach it. The sign-in works it out before the title is signed in.
enum class NATType : uint8_t {
    UNKNOWN,  // not signed in
    OPEN,     // also when the service gave the console nothing to test its NAT with
    MODERATE,
    STRICT,
};

[[nodiscard]] const char *DescribeNATType(NATType type);
[[nodiscard]] NATType GetNATType();

// The console as the service sees it: for a diagnostics screen. All zeros while not signed in.
struct ConnectionInfo {
    network::Ipv4Address publicAddress;
    uint16_t publicPort;
    uint32_t upstreamLimitBitsPerSecond;  // what the title may send to other consoles (below); 0: no limit
};

// The console's public address and the limit on its sending. The service may limit what a title sends to the other
// consoles of its sessions, all of them together: a datagram or a stream's segment that goes beyond the rate, after
// a burst of a few seconds, is dropped as it leaves, and the socket's send reports success all the same. A stream
// sends its dropped segment again by itself; a datagram is lost like any other. A title that sends at a steady rate
// below the limit loses nothing to it.
[[nodiscard]] ConnectionInfo GetConnectionInfo();

// --- Events

enum class EventKind : uint8_t {
    SIGNED_IN,
    SIGN_IN_ENDED,          // result: why (SUCCESS after SignOut)
    SESSION_REQUEST_DONE,   // result, session: a create, update or delete of a session ended (sessions.hpp)
    SEARCH_DONE,            // result
    QUALITY_LOOKUP_DONE,    // lookup
    CONSOLE_CONNECTED,      // console: its secure address
    CONSOLE_LOST,           // console
    FRIENDS_CHANGED,        // port: the user's friends list has changed (friends.hpp)
    INVITE_RECEIVED,        // port: an invitation to a session has arrived for the user
    FRIENDS_REQUEST_DONE,   // port, result: a change the user asked for ended
    STATISTICS_DONE,        // result: a write, a read, a leaderboard page or a reset ended (statistics.hpp)
    HOSTED_SESSION_ADVERTISED,  // session: after a new sign-in, Live advertised a session the console hosts again
    HOSTED_SESSION_LOST,        // result, session: it could not; the console no longer hosts the session
    GAMERTAG_REQUEST_DONE,      // port, result: the user's friend request by gamertag ended (friends.hpp)
};

// What happened. The fields a kind does not name are 0.
struct Event {
    EventKind kind;
    Result result;
    int port;
    uint32_t lookup;               // a quality lookup's number
    network::Ipv4Address console;  // another console's secure address
    SessionId session;             // a session the console hosts
};

inline constexpr size_t MAX_WAITING_EVENTS = 32;

// The next thing that happened, oldest first; false when there is none. Call it until it returns false after Update.
// The MAX_WAITING_EVENTS newest are kept; a title that never calls it loses nothing else, since every event's fact
// can also be asked for.
[[nodiscard]] bool NextEvent(Event *event);

// --- Diagnostics

// What Live writes to the debug output (<xodk/debug/output.hpp>), each line starting "live: ".
enum class LogLevel : uint8_t {
    NONE,    // nothing: the default
    STATES,  // a line for each change of the sign-in's state, with the service's codes behind a failure
    STEPS,   // and a line for each step a sign-in takes and each event
};

void SetLogLevel(LogLevel level);

// What became of a key-exchange message another console sent (sessions.hpp): the first thing to look at when two
// consoles do not connect.
enum class KeyExchangeOutcome : uint8_t {
    NONE,                    // none has arrived
    ACCEPTED,                // a joining console's message was answered, or a host's answer made the connection
    ANSWERED_AGAIN,          // a repeat of a message this console was answering already
    MALFORMED,
    NOT_SIGNED_IN,           // this console is not signed in
    SESSION_NOT_REGISTERED,  // a joining console's message for a session whose key is not registered here
    NO_CONNECTION,           // an answer to an exchange this console did not start
    WRONG_STATE,             // an answer for a connection that waits for none
    WRONG_EXCHANGE,          // an answer to another exchange, or for another session
    INVALID_SENDER,          // the sender names itself in a way no console does
    WRONG_KEY,               // its authentication failed: the two consoles hold different keys for the session
    OWN_ADDRESS_DIFFERS,     // it names another console address as this console's than the one this console has now
    SENDER_UNREACHABLE,      // the sender's console address has no usable local or public part
    OLD_MESSAGE,             // older than one already accepted from the sender
    IGNORED,                 // both consoles started an exchange, and this console's stands
    TABLE_FULL,              // no room for another console
    FAILED,                  // a key could not be computed
};

[[nodiscard]] const char *DescribeKeyExchangeOutcome(KeyExchangeOutcome outcome);

// Counters of the sign-in under way, and of the last one once it ended: for a diagnostics screen or a log.
struct Diagnostics {
    uint32_t ticketDatagramsSent;      // to the service's ticket servers
    uint32_t gatewayDatagramsSent;     // to the service's gateway: the key exchange and every packet after it
    uint32_t packetsSent;              // of those, packets on the connection the key exchange made
    uint32_t gatewayResponsesDropped;  // answers to the key exchange that did not check out
    uint32_t pulseRepliesReceived;     // the gateway's answers to the pulses that keep the connection
    uint32_t pulseRepliesDropped;      // of those, the ones that were malformed
    uint32_t eventsDropped;            // events lost since the first sign-in because NextEvent was not called
    uint32_t serviceCode;              // how the sign-in ended, as the service's own client library names it
    uint32_t detailCode;               // that library's code for the cause, or 0
    int32_t ticketServerError;         // the Kerberos error (RFC 4120) that ended the sign-in, or 0
    uint32_t keyExchangesReceived;     // key-exchange messages from other consoles, since the first sign-in
    uint32_t keyExchangesDropped;      // of those and of the requests that travel with them, the ones that failed a check
    KeyExchangeOutcome lastKeyExchange;  // what became of the last one that arrived
    uint32_t longestLockHoldMicroseconds;     // the longest a Live call has held the network's lock, live::Update included
    uint32_t longestNetworkWaitMicroseconds;  // the longest the network's thread has waited for that lock, whoever held it
    uint32_t networkStackUsedBytes;           // the most of its stack the network's thread has used since the network started
    uint32_t networkStackBytes;               // that stack's size: one that overflows stops the console without a bug check
};

[[nodiscard]] Diagnostics GetDiagnostics();

}  // namespace xodk::live
