// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// live_sign_in: the first account stored on the console signs in to the online service the console's network
// settings lead to (<xodk/live/live.hpp>). The left panel shows the account, the sign-in's state with the reason when
// it fails, the matchmaking service and the NAT type; the right panel lists the events as they come. Live is stepped
// once a frame (live::Update). Drawn with XODK's widgets on the canvas, read with gamepad button events; no SDL and no
// OpenGL.

#include <array>
#include <cstdio>
#include <string>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace live = xodk::live;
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

// What the screen shows. The words are made when something changes, not every frame, so that a steady frame
// allocates nothing.
struct Screen {
    bool running = true;

    // The account that signs in: the first one stored on the console.
    bool hasAccount = false;
    live::StoredUser account{};

    // What the panels were last made from.
    live::SignInState state = live::SignInState::SIGNED_OUT;
    live::Result result = live::Result::SUCCESS;
    live::NATType natType = live::NATType::UNKNOWN;
    bool isPlaying = false;

    // The left panel's lines under each lamp.
    std::vector<ui::StatusLine> signInLines;
    std::vector<ui::StatusLine> serviceLines;
    std::vector<ui::StatusLine> connectionLines;
    ui::Lamp signInLamp = ui::Lamp::OFF;
    ui::Lamp serviceLamp = ui::Lamp::OFF;
    ui::Lamp connectionLamp = ui::Lamp::OFF;

    // The right panel's lines.
    std::vector<std::string> events;
};

// --- The words on screen

const char *NameEvent(live::EventKind kind)
{
    switch (kind) {
    case live::EventKind::SIGNED_IN:
        return "SIGNED IN";
    case live::EventKind::SIGN_IN_ENDED:
        return "SIGN-IN ENDED";
    default:
        return "EVENT";
    }
}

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

// Makes the left panel's lamps and lines from what Live says now.
void RefreshStatus(Screen &screen)
{
    const ui::Theme &theme = ui::GetTheme();
    screen.signInLamp = LampOf(screen.state);
    screen.signInLines.clear();
    screen.signInLines.push_back({NameState(screen.state), ui::GetLampTextColour(screen.signInLamp)});
    if (screen.state == live::SignInState::FAILED)
        screen.signInLines.push_back({live::DescribeResult(screen.result), theme.error});
    if (screen.state == live::SignInState::SIGNED_IN && screen.isPlaying)
        screen.signInLines.push_back({"SHOWN TO FRIENDS AS PLAYING", theme.text});

    bool isSignedIn = screen.state == live::SignInState::SIGNED_IN;
    live::Result matchmaking = live::GetServiceStatus(live::Service::MATCHMAKING);
    screen.serviceLamp = !isSignedIn ? ui::Lamp::OFF : matchmaking == live::Result::SUCCESS ? ui::Lamp::ON : ui::Lamp::FAILED;
    screen.serviceLines.clear();
    if (isSignedIn)
        screen.serviceLines.push_back({matchmaking == live::Result::SUCCESS ? "AVAILABLE" : live::DescribeResult(matchmaking), theme.text});

    screen.connectionLamp = !isSignedIn ? ui::Lamp::OFF : screen.natType == live::NATType::OPEN ? ui::Lamp::ON : ui::Lamp::WAITING;
    screen.connectionLines.clear();
    if (isSignedIn)
        screen.connectionLines.push_back({live::DescribeNATType(screen.natType), theme.text});
}

// --- Live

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
    live::Result started = live::StartSignIn(options);
    if (started != live::Result::SUCCESS)
        AddEventLine(screen, "SIGN-IN NOT STARTED", live::DescribeResult(started));
}

// Tells the service whether the user is in play, which friends see.
void SetPlaying(Screen &screen, bool playing)
{
    live::UserState state;
    state.playing = playing;
    live::Result set = live::SetUserState(0, state);
    if (set == live::Result::SUCCESS)
        screen.isPlaying = playing;
    else
        AddEventLine(screen, "STATE NOT SET", live::DescribeResult(set));
}

// One step of Live, its events onto the events panel, and the status panel made again when something changed.
void StepLive(Screen &screen)
{
    live::SignInState state = live::Update();
    bool changed = false;
    live::Event event;
    while (live::NextEvent(&event)) {
        AddEventLine(screen, NameEvent(event.kind), event.result == live::Result::SUCCESS ? "" : live::DescribeResult(event.result));
        changed = true;
    }
    live::NATType natType = live::GetNATType();
    if (state != live::SignInState::SIGNED_IN)
        screen.isPlaying = false;
    if (!changed && state == screen.state && natType == screen.natType)
        return;
    screen.state = state;
    screen.result = live::GetSignInResult();
    screen.natType = natType;
    RefreshStatus(screen);
}

void Press(Screen &screen, Button button)
{
    bool isIdle = screen.state == live::SignInState::SIGNED_OUT || screen.state == live::SignInState::FAILED;
    if (button == Button::BACK) {
        screen.running = false;
    } else if (button == Button::A && isIdle) {
        StartSignIn(screen);
    } else if (button == Button::A) {
        live::SignOut();
    } else if (button == Button::Y && screen.state == live::SignInState::SIGNED_IN) {
        SetPlaying(screen, !screen.isPlaying);
        RefreshStatus(screen);
    }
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
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "MATCHMAKING", screen.serviceLamp, screen.serviceLines);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "NAT TYPE", screen.connectionLamp, screen.connectionLines);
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
    static const std::string NAME = "LIVE SIGN-IN";
    ui::DrawGlowingText((WIDTH - ui::MeasureText(NAME, 3)) / 2, 28, NAME, theme.accentPale, theme.accent, 3);
    std::array<ui::Rect, 2> columns;
    static constexpr std::array<float, 2> WEIGHTS = {5, 6};
    ui::SplitColumns(ui::Rect{MARGIN, PANELS_Y, WIDTH - 2 * MARGIN, PANELS_HEIGHT}, WEIGHTS, 16, columns);
    DrawStatusPanel(screen, columns[0]);
    DrawEventsPanel(screen, columns[1]);

    bool isIdle = screen.state == live::SignInState::SIGNED_OUT || screen.state == live::SignInState::FAILED;
    static const std::vector<ui::Hint> IDLE_HINTS{{ui::GamepadGlyph(Button::A), "SIGN IN"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> BUSY_HINTS{{ui::GamepadGlyph(Button::A), "SIGN OUT"}, {ui::PillGlyph("BACK"), "QUIT"}};
    static const std::vector<ui::Hint> SIGNED_IN_HINTS{
        {ui::GamepadGlyph(Button::A), "SIGN OUT"}, {ui::GamepadGlyph(Button::Y), "PLAYING ON OR OFF"}, {ui::PillGlyph("BACK"), "QUIT"}};
    const std::vector<ui::Hint> &hints = isIdle ? IDLE_HINTS : screen.state == live::SignInState::SIGNED_IN ? SIGNED_IN_HINTS : BUSY_HINTS;
    ui::DrawHints((WIDTH - ui::MeasureHints(hints)) / 2, HINTS_Y, hints);
    ui::EndFrame();
}

}  // namespace

int main()
{
    // Every word in capitals, the results and NAT types Live describes in lower case included; the gamertag is drawn
    // as written.
    ui::Theme theme = ui::PlainTheme();
    theme.capitals = true;
    if (!ui::Open(theme))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Screen screen;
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
    live::Shutdown();
    ui::Close();
    return 0;
}
