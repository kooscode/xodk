// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// live_session: two consoles that run this title meet in a session of the online service the console's network
// settings lead to (<xodk/live/sessions.hpp>). On one console the player hosts: the title advertises a session,
// registers its key, answers quality probes and opens a datagram socket. On the other the player joins: the title
// searches for sessions, measures the connection to each host, registers the key of the best one, gets the host's
// secure address and sends a datagram a second to it through an ordinary socket, which the host answers. The left
// panel shows the sign-in, the session and the connection; the right panel lists the events as they come. Live is
// stepped once a frame (live::Update), and every result is checked. Drawn with XODK's widgets on the canvas, read
// with gamepad button events; no SDL and no OpenGL.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace live = xodk::live;
namespace network = xodk::network;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float MARGIN = 24;
constexpr float PANELS_Y = 84;
constexpr float PANELS_HEIGHT = 340;
constexpr float HINTS_Y = HEIGHT - 32;

// The events the right panel keeps, newest last.
constexpr size_t SHOWN_EVENTS = 12;

// The port of the title's datagrams, the query a search runs, and a session's slots: the host and three more players.
// The title has no query installed at a service: a service that knows none answers with the title's sessions.
constexpr uint16_t TITLE_PORT = 1000;
constexpr uint32_t SEARCH_QUERY = 1;
constexpr uint32_t SESSION_PLAYERS = 4;
// How often a joined console sends its datagram.
constexpr std::chrono::milliseconds SEND_PERIOD{1000};
// What a joined console sends; the host sends it back.
constexpr std::string_view GREETING = "hello";

// What the title is doing with a session.
enum class Role : uint8_t {
    NONE,
    CREATING,   // the host's session is being made
    HOSTING,
    SEARCHING,  // the search runs
    MEASURING,  // the quality lookup of the hosts found runs
    JOINED,     // datagrams go to the host
};

// What the screen shows. The words are made when something changes, not every frame, so that a steady frame
// allocates nothing.
struct Screen {
    bool running = true;

    // The account that signs in: the first one stored on the console.
    bool hasAccount = false;
    live::StoredUser account{};
    live::SignInState state = live::SignInState::SIGNED_OUT;
    live::Result result = live::Result::SUCCESS;

    // The session.
    Role role = Role::NONE;
    live::Session session{};       // hosted, or joined
    network::UdpSocket titleSocket;
    uint32_t joinedConsoles = 0;   // the host: the consoles connected to it
    bool areSlotsCurrent = true;   // the host: the service has the session's slots as they are now

    // The search and the host it led to.
    std::array<std::byte, 4096> reply{};
    std::array<live::QualityTarget, live::MAX_QUALITY_TARGETS> targets{};
    size_t foundCount = 0;
    uint32_t lookup = 0;
    network::Endpoint host{};
    std::string hostData;          // what the host's listener published

    // The datagrams of a joined console.
    std::chrono::steady_clock::time_point lastSend{};
    uint32_t sentCount = 0;
    uint32_t answeredCount = 0;
    uint32_t servedCount = 0;      // the host: datagrams sent back
    long long roundTripMicroseconds = 0;

    // The left panel's lines under each lamp.
    std::vector<ui::StatusLine> signInLines;
    std::vector<ui::StatusLine> sessionLines;
    std::vector<ui::StatusLine> connectionLines;
    ui::Lamp signInLamp = ui::Lamp::OFF;
    ui::Lamp sessionLamp = ui::Lamp::OFF;
    ui::Lamp connectionLamp = ui::Lamp::OFF;

    // The right panel's lines.
    std::vector<std::string> events;
};

// --- The words on screen

const char *NameState(live::SignInState state)
{
    switch (state) {
    case live::SignInState::SIGNED_OUT:
        return "SIGNED OUT";
    case live::SignInState::SIGNING_IN:
        return "SIGNING IN";
    case live::SignInState::SIGNED_IN:
        return "SIGNED IN";
    case live::SignInState::FAILED:
        return "FAILED";
    }
    return "";
}

const char *NameRole(Role role)
{
    switch (role) {
    case Role::NONE:
        return "NO SESSION";
    case Role::CREATING:
        return "CREATING A SESSION";
    case Role::HOSTING:
        return "HOSTING";
    case Role::SEARCHING:
        return "SEARCHING";
    case Role::MEASURING:
        return "MEASURING THE HOSTS";
    case Role::JOINED:
        return "JOINED";
    }
    return "";
}

ui::Lamp LampOf(live::SignInState state)
{
    switch (state) {
    case live::SignInState::SIGNED_OUT:
        return ui::Lamp::OFF;
    case live::SignInState::SIGNING_IN:
        return ui::Lamp::WAITING;
    case live::SignInState::SIGNED_IN:
        return ui::Lamp::ON;
    case live::SignInState::FAILED:
        return ui::Lamp::FAILED;
    }
    return ui::Lamp::OFF;
}

// Adds a line to the events panel with the time since the title started; the oldest line makes room.
void AddEventLine(Screen &screen, const char *what, const char *detail)
{
    int seconds = static_cast<int>(ui::GetTime());
    char line[96];
    std::snprintf(line, sizeof(line), "%d:%02d  %s%s%s", seconds / 60, seconds % 60, what, detail[0] != '\0' ? ": " : "", detail);
    if (screen.events.size() == SHOWN_EVENTS)
        screen.events.erase(screen.events.begin());
    screen.events.emplace_back(line);
}

// Says on the events panel that a call of Live's did not do what was asked; true when it did.
bool Succeeded(Screen &screen, live::Result result, const char *what)
{
    if (result != live::Result::SUCCESS)
        AddEventLine(screen, what, live::DescribeResult(result));
    return result == live::Result::SUCCESS;
}

// The same for a call of the sockets.
bool Succeeded(Screen &screen, network::Result result, const char *what)
{
    if (result != network::Result::SUCCESS)
        AddEventLine(screen, what, network::DescribeResult(result));
    return result == network::Result::SUCCESS;
}

// Makes the left panel's lamps and lines from what the title holds now.
void RefreshStatus(Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    char text[64];
    screen.signInLamp = LampOf(screen.state);
    screen.signInLines.clear();
    screen.signInLines.push_back({NameState(screen.state), ui::GetLampTextColour(screen.signInLamp)});
    if (screen.state == live::SignInState::FAILED)
        screen.signInLines.push_back({live::DescribeResult(screen.result), theme.error});

    bool isBusy = screen.role == Role::CREATING || screen.role == Role::SEARCHING || screen.role == Role::MEASURING;
    screen.sessionLamp = screen.role == Role::NONE ? ui::Lamp::OFF : isBusy ? ui::Lamp::WAITING : ui::Lamp::ON;
    screen.sessionLines.clear();
    screen.sessionLines.push_back({NameRole(screen.role), ui::GetLampTextColour(screen.sessionLamp)});
    if (screen.role == Role::HOSTING) {
        std::snprintf(text, sizeof(text), "%u OF %u PLAYERS", static_cast<unsigned>(1 + screen.joinedConsoles), static_cast<unsigned>(SESSION_PLAYERS));
        screen.sessionLines.push_back({text, theme.text});
    }
    if (screen.role == Role::JOINED && !screen.hostData.empty())
        screen.sessionLines.push_back({screen.hostData, theme.text});

    screen.connectionLamp = ui::Lamp::OFF;
    screen.connectionLines.clear();
    if (screen.role == Role::HOSTING) {
        screen.connectionLamp = screen.joinedConsoles > 0 ? ui::Lamp::ON : ui::Lamp::WAITING;
        std::snprintf(text, sizeof(text), "%u DATAGRAMS ANSWERED", static_cast<unsigned>(screen.servedCount));
        screen.connectionLines.push_back({text, theme.text});
    }
    if (screen.role == Role::JOINED) {
        live::ConnectStatus status = live::GetConnectStatus(screen.host.address);
        screen.connectionLamp = status == live::ConnectStatus::CONNECTED ? ui::Lamp::ON : status == live::ConnectStatus::LOST ? ui::Lamp::FAILED
                                                                                                                           : ui::Lamp::WAITING;
        screen.connectionLines.push_back({live::DescribeConnectStatus(status), ui::GetLampTextColour(screen.connectionLamp)});
        std::snprintf(text, sizeof(text), "%u OF %u DATAGRAMS ANSWERED", static_cast<unsigned>(screen.answeredCount),
                      static_cast<unsigned>(screen.sentCount));
        screen.connectionLines.push_back({text, theme.text});
        if (screen.answeredCount > 0) {
            std::snprintf(text, sizeof(text), "ROUND TRIP %.1f MS", static_cast<double>(screen.roundTripMicroseconds) / 1000.0);
            screen.connectionLines.push_back({text, theme.text});
        }
    }
}

// --- The sign-in

// Starts signing the stored account in, and says on the events panel why when it cannot start.
void StartSignIn(Screen &screen)
{
    if (!screen.hasAccount) {
        AddEventLine(screen, "NO ACCOUNT ON THIS CONSOLE", "");
        return;
    }
    if (screen.account.requiresPasscode) {
        AddEventLine(screen, "THE ACCOUNT HAS A PASS CODE", "");
        return;
    }
    live::SignInOptions options;
    options.players[0].user = screen.account.id;
    static_cast<void>(Succeeded(screen, live::StartSignIn(options), "SIGN-IN NOT STARTED"));
}

// --- Leaving a session

// Ends what the title has of a session: the host's listener and, with isAdvertised, its session at the service, the
// session's key with its connections, and the socket. The other consoles are told.
void LeaveSession(Screen &screen, bool isAdvertised = true)
{
    if (screen.role == Role::MEASURING)
        live::ReleaseQualityLookup(screen.lookup);
    if (screen.role == Role::HOSTING) {
        live::StopListening(screen.session.id);
        // The service is asked while the title is signed in; signed out, the session ends with the console's silence.
        if (isAdvertised && screen.state == live::SignInState::SIGNED_IN)
            static_cast<void>(Succeeded(screen, live::StartDeleteSession(screen.session.id), "SESSION NOT DELETED"));
    }
    if (screen.role == Role::HOSTING || screen.role == Role::JOINED)
        static_cast<void>(Succeeded(screen, live::UnregisterSessionKey(screen.session.id), "KEY NOT UNREGISTERED"));
    network::Close(screen.titleSocket);
    screen.role = Role::NONE;
    screen.joinedConsoles = 0;
    screen.hostData.clear();
}

// --- Hosting

// The session's slots as they are now: the host and the consoles that joined fill the public ones.
live::SessionSlots GetSlots(const Screen &screen)
{
    live::SessionSlots slots;
    slots.publicFilled = std::min(1 + screen.joinedConsoles, SESSION_PLAYERS);
    slots.publicOpen = SESSION_PLAYERS - slots.publicFilled;
    return slots;
}

// Advertises a session of this console.
void StartHosting(Screen &screen)
{
    live::SessionOptions options;
    options.slots = GetSlots(screen);
    if (Succeeded(screen, live::StartCreateSession(options), "SESSION NOT CREATED"))
        screen.role = Role::CREATING;
}

// The service has made the session: registers its key, opens the title's port and answers quality probes with the
// host's gamertag. False, with the session deleted again, when one of them fails.
bool OpenSession(Screen &screen)
{
    if (!live::GetHostedSession(&screen.session))
        return false;
    screen.role = Role::HOSTING;
    char data[48];
    int length = std::snprintf(data, sizeof(data), "HOST %s", screen.account.gamertag.data());
    live::ListenOptions listen;
    listen.data = std::as_bytes(std::span(data, static_cast<size_t>(length)));
    bool opened = Succeeded(screen, live::RegisterSessionKey(screen.session.id, screen.session.key), "KEY NOT REGISTERED") &&
                  Succeeded(screen, network::Bind(screen.titleSocket, TITLE_PORT), "PORT NOT OPENED") &&
                  Succeeded(screen, live::StartListening(screen.session.id, listen), "NOT LISTENING");
    if (!opened)
        LeaveSession(screen);
    return opened;
}

// Sends back what joined consoles sent, and tells the service the session's slots when a console came or went. The
// update waits while another request of the session's runs.
void StepHost(Screen &screen)
{
    std::array<std::byte, 64> datagram;
    size_t size = 0;
    network::Endpoint from{};  // from.address is the sender's secure address, 0.x.y.z
    while (network::ReceiveFrom(screen.titleSocket, datagram, &size, &from, std::chrono::milliseconds(0)) == network::Result::SUCCESS) {
        if (Succeeded(screen, network::SendTo(screen.titleSocket, from, std::span(datagram).first(size)), "DATAGRAM NOT ANSWERED"))
            screen.servedCount++;
    }
    if (screen.areSlotsCurrent || screen.state != live::SignInState::SIGNED_IN || live::GetSessionRequestResult() == live::Result::RUNNING)
        return;
    live::SessionOptions options;
    options.slots = GetSlots(screen);
    live::Result started = live::StartUpdateSession(screen.session.id, options);
    if (started == live::Result::BUSY)
        return;
    screen.areSlotsCurrent = true;
    static_cast<void>(Succeeded(screen, started, "SESSION NOT UPDATED"));
}

// --- Joining

// Asks the service for the title's sessions.
void StartLooking(Screen &screen)
{
    live::SearchOptions search;
    search.query = SEARCH_QUERY;
    search.replyBuffer = screen.reply;
    if (Succeeded(screen, live::StartSearch(search), "SEARCH NOT STARTED"))
        screen.role = Role::SEARCHING;
}

// The search has ended: measures the connection to every host found.
void MeasureHosts(Screen &screen)
{
    screen.role = Role::NONE;
    screen.foundCount = 0;
    size_t count = std::min(live::GetSearchResultCount(), screen.targets.size());
    for (size_t index = 0; index < count; index++) {
        live::SearchResult found;
        if (live::GetSearchResult(index, &found))
            screen.targets[screen.foundCount++] = {found.host, found.session, found.key};
    }
    if (screen.foundCount == 0) {
        AddEventLine(screen, "NO SESSION FOUND", "");
        return;
    }
    if (Succeeded(screen, live::StartQualityLookup(std::span(screen.targets).first(screen.foundCount), {}, &screen.lookup), "HOSTS NOT MEASURED"))
        screen.role = Role::MEASURING;
}

// The lookup has ended: joins the host with the shortest round trip that answered and takes players, with the
// session's key, the host's secure address and a socket.
void JoinBestHost(Screen &screen)
{
    screen.role = Role::NONE;
    size_t best = screen.foundCount;
    uint16_t bestRoundTrip = 0xFFFF;
    for (size_t index = 0; index < screen.foundCount; index++) {
        live::QualityInfo info;
        if (!live::GetQualityInfo(screen.lookup, index, &info) || !info.contacted || info.disabled)
            continue;
        if (best == screen.foundCount || info.medianRoundTripMilliseconds < bestRoundTrip) {
            best = index;
            bestRoundTrip = info.medianRoundTripMilliseconds;
            screen.hostData.assign(reinterpret_cast<const char *>(info.data.data()), info.data.size());
        }
    }
    live::ReleaseQualityLookup(screen.lookup);
    if (best == screen.foundCount) {
        AddEventLine(screen, "NO HOST ANSWERED", "");
        return;
    }
    const live::QualityTarget &target = screen.targets[best];
    if (!Succeeded(screen, live::RegisterSessionKey(target.session, target.key), "KEY NOT REGISTERED"))
        return;
    screen.session = {target.session, target.key};
    screen.role = Role::JOINED;
    screen.host.port = TITLE_PORT;
    screen.sentCount = 0;
    screen.answeredCount = 0;
    bool joined = Succeeded(screen, live::GetSecureAddress(target.host, target.session, &screen.host.address), "NO SECURE ADDRESS") &&
                  Succeeded(screen, network::Bind(screen.titleSocket, TITLE_PORT), "PORT NOT OPENED");
    if (!joined)
        LeaveSession(screen);
}

// Sends the host a datagram a second, the first of which starts the key exchange and waits for it, and takes the
// host's answers. True when something the panel shows has changed.
bool StepGuest(Screen &screen)
{
    bool changed = false;
    auto now = std::chrono::steady_clock::now();
    if (now - screen.lastSend >= SEND_PERIOD) {
        screen.lastSend = now;
        if (Succeeded(screen, network::SendTo(screen.titleSocket, screen.host, std::as_bytes(std::span(GREETING))), "DATAGRAM NOT SENT"))
            screen.sentCount++;
        changed = true;
    }
    std::array<std::byte, 64> datagram;
    size_t size = 0;
    network::Endpoint from{};
    while (network::ReceiveFrom(screen.titleSocket, datagram, &size, &from, std::chrono::milliseconds(0)) == network::Result::SUCCESS) {
        if (from.address != screen.host.address || size != GREETING.size() || std::memcmp(datagram.data(), GREETING.data(), size) != 0)
            continue;
        screen.answeredCount++;
        screen.roundTripMicroseconds = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - screen.lastSend).count();
        changed = true;
    }
    return changed;
}

// --- Live's events

// What an event does to the session, and its line on the events panel.
void HandleEvent(Screen &screen, const live::Event &event)
{
    const char *detail = event.result == live::Result::SUCCESS ? "" : live::DescribeResult(event.result);
    switch (event.kind) {
    case live::EventKind::SIGNED_IN:
        AddEventLine(screen, "SIGNED IN", "");
        break;
    case live::EventKind::SIGN_IN_ENDED:
        AddEventLine(screen, "SIGN-IN ENDED", detail);
        // A host keeps its session for the next sign-in, which advertises it again; the consoles went with the
        // sign-in. Everything else of a session ends here.
        screen.joinedConsoles = 0;
        if (screen.role != Role::HOSTING)
            LeaveSession(screen);
        break;
    case live::EventKind::SESSION_REQUEST_DONE:
        AddEventLine(screen, "SESSION REQUEST DONE", detail);
        if (screen.role == Role::CREATING && (event.result != live::Result::SUCCESS || !OpenSession(screen)))
            screen.role = Role::NONE;
        break;
    case live::EventKind::HOSTED_SESSION_ADVERTISED:
        AddEventLine(screen, "SESSION ADVERTISED AGAIN", "");
        break;
    case live::EventKind::HOSTED_SESSION_LOST:
        AddEventLine(screen, "HOSTED SESSION LOST", detail);
        // The console no longer hosts the session: there is nothing to delete at the service.
        LeaveSession(screen, false);
        break;
    case live::EventKind::SEARCH_DONE:
        AddEventLine(screen, "SEARCH DONE", detail);
        if (screen.role == Role::SEARCHING && event.result == live::Result::SUCCESS)
            MeasureHosts(screen);
        else if (screen.role == Role::SEARCHING)
            screen.role = Role::NONE;
        break;
    case live::EventKind::QUALITY_LOOKUP_DONE:
        AddEventLine(screen, "HOSTS MEASURED", "");
        if (screen.role == Role::MEASURING && event.lookup == screen.lookup)
            JoinBestHost(screen);
        break;
    case live::EventKind::CONSOLE_CONNECTED:
        AddEventLine(screen, "CONSOLE CONNECTED", "");
        if (screen.role == Role::HOSTING) {
            screen.joinedConsoles++;
            screen.areSlotsCurrent = false;
        }
        break;
    case live::EventKind::CONSOLE_LOST:
        AddEventLine(screen, "CONSOLE LOST", "");
        if (screen.role == Role::HOSTING && screen.joinedConsoles > 0) {
            screen.joinedConsoles--;
            screen.areSlotsCurrent = false;
        }
        if (screen.role == Role::JOINED && event.console == screen.host.address)
            LeaveSession(screen);
        break;
    default:
        break;
    }
}

// One step of Live and of the session's socket, with the status panel made again when something changed.
void StepLive(Screen &screen)
{
    live::SignInState state = live::Update();
    bool changed = state != screen.state;
    screen.state = state;
    screen.result = live::GetSignInResult();
    live::Event event;
    while (live::NextEvent(&event)) {
        HandleEvent(screen, event);
        changed = true;
    }
    uint32_t served = screen.servedCount;
    if (screen.role == Role::HOSTING)
        StepHost(screen);
    if (screen.role == Role::JOINED)
        changed = StepGuest(screen) || changed;
    if (changed || served != screen.servedCount)
        RefreshStatus(screen);
}

void Press(Screen &screen, Button button)
{
    bool isSignedIn = screen.state == live::SignInState::SIGNED_IN;
    bool isIdle = screen.state == live::SignInState::SIGNED_OUT || screen.state == live::SignInState::FAILED;
    if (button == Button::BACK) {
        screen.running = false;
    } else if (button == Button::Y && isIdle) {
        StartSignIn(screen);
    } else if (button == Button::Y) {
        live::SignOut();
    } else if (button == Button::A && isSignedIn && screen.role == Role::NONE) {
        StartHosting(screen);
    } else if (button == Button::X && isSignedIn && screen.role == Role::NONE) {
        StartLooking(screen);
    } else if (button == Button::B && (screen.role == Role::HOSTING || screen.role == Role::JOINED)) {
        LeaveSession(screen);
    }
    RefreshStatus(screen);
}

// --- The screen

void DrawStatusPanel(const Screen &screen, const ui::Rect &area)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(area);
    ui::DrawPanelHeading(panel, "XBOX LIVE");
    ui::DrawPanelSection(panel, "ACCOUNT");
    if (screen.hasAccount) {
        // A gamertag keeps its own letters under a theme of capitals.
        ui::DrawTextAsWritten(panel.x, panel.y, screen.account.gamertag.data(), theme.accentPale, 2);
        panel.y += ui::GetTextHeight(2) + 10;
    } else {
        ui::DrawText(panel.x, panel.y, "NO ACCOUNT ON THIS CONSOLE", theme.warning);
        panel.y += ui::GetTextHeight() + 10;
    }
    ui::DrawPanelDivider(panel);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SIGN-IN", screen.signInLamp, screen.signInLines);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SESSION", screen.sessionLamp, screen.sessionLines);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "CONNECTION", screen.connectionLamp, screen.connectionLines);
}

void DrawEventsPanel(const Screen &screen, const ui::Rect &area)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(area);
    ui::DrawPanelHeading(panel, "EVENTS");
    if (screen.events.empty())
        ui::DrawText(panel.x, panel.y, "NONE YET", theme.dimText);
    for (size_t index = 0; index < screen.events.size(); index++) {
        bool isNewest = index + 1 == screen.events.size();
        const ui::FittedText &line = ui::FitText(screen.events[index], panel.width);
        panel.y += ui::DrawFittedText(panel.x, panel.y, line, isNewest ? theme.text : theme.dimText) + 6;
    }
}

void Draw(const Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    static const std::string NAME = "LIVE SESSION";
    ui::DrawGlowingText((WIDTH - ui::MeasureText(NAME, 3)) / 2, 28, NAME, theme.accentPale, theme.accent, 3);
    std::array<ui::Rect, 2> columns;
    static constexpr std::array<float, 2> WEIGHTS = {5, 6};
    ui::SplitColumns(ui::Rect{MARGIN, PANELS_Y, WIDTH - 2 * MARGIN, PANELS_HEIGHT}, WEIGHTS, 16, columns);
    DrawStatusPanel(screen, columns[0]);
    DrawEventsPanel(screen, columns[1]);

    static const std::vector<ui::Hint> SIGNED_OUT_HINTS{{ui::GamepadGlyph(Button::Y), "SIGN IN"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> BUSY_HINTS{{ui::GamepadGlyph(Button::Y), "SIGN OUT"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> CHOICE_HINTS{{ui::GamepadGlyph(Button::A), "HOST"},
                                                    {ui::GamepadGlyph(Button::X), "JOIN"},
                                                    {ui::GamepadGlyph(Button::Y), "SIGN OUT"},
                                                    {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> SESSION_HINTS{{ui::GamepadGlyph(Button::B), "LEAVE"},
                                                     {ui::GamepadGlyph(Button::Y), "SIGN OUT"},
                                                     {ui::PillGlyph("BACK"), "QUIT"}};
    bool isIdle = screen.state == live::SignInState::SIGNED_OUT || screen.state == live::SignInState::FAILED;
    bool isInSession = screen.role == Role::HOSTING || screen.role == Role::JOINED;
    const std::vector<ui::Hint> &hints = isIdle ? SIGNED_OUT_HINTS
                                         : isInSession ? SESSION_HINTS
                                         : screen.state == live::SignInState::SIGNED_IN && screen.role == Role::NONE ? CHOICE_HINTS
                                                                                                                     : BUSY_HINTS;
    ui::DrawHints((WIDTH - ui::MeasureHints(hints)) / 2, HINTS_Y, hints);
    ui::EndFrame();
}

}  // namespace

int main()
{
    // Every word in capitals, the results Live and the sockets describe in lower case included; the gamertag is drawn
    // as written.
    ui::Theme theme = ui::PlainTheme();
    theme.capitals = true;
    if (!ui::Open(theme))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    static Screen screen;
    screen.events.reserve(SHOWN_EVENTS);
    std::array<live::StoredUser, live::MAX_STORED_USERS> stored{};
    screen.hasAccount = live::GetStoredUsers(stored) > 0;
    screen.account = stored[0];
    RefreshStatus(screen);
    // The first frame goes up before the network starts, which the sign-in's start waits for.
    Draw(screen);
    StartSignIn(screen);
    while (screen.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(screen, event.button);
        }
        StepLive(screen);
        Draw(screen);
    }
    LeaveSession(screen);
    // Live is shut down before the network it runs on.
    live::Shutdown();
    ui::Close();
    return 0;
}
