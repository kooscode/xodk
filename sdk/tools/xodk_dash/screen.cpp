// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The dash's screen (screen.hpp), built with XODK's widgets (<xodk/ui/ui.hpp>) in the dash's own theme (DashTheme): flat
// surfaces in one green on a plain dark background, with one-unit edges and no glows, gradients or shadows, in Vegur
// Regular (the SDK's share/fonts/vegur_regular.otf, CC0-1.0) loaded at the three sizes the screen draws. The dash draws
// its own logo (xodk_dash_logo.svg, drawn into PNG files at both screen sizes by make dash_logo) and its launch fade;
// the panels, tabs, tree, buttons, hints, lamps, radio buttons, choices and dialogs are the SDK's.

#include "screen.hpp"

#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <span>
#include <xodk.hpp>
#include "activity.hpp"
#include "console_status.hpp"
#include "dash_settings.hpp"
#include "debugger_line.hpp"
#include "ftp_server.hpp"

namespace dash::screen {

namespace {

namespace canvas = xodk::graphics::canvas;
namespace ui = xodk::ui;
using ui::Blend;
using ui::Colour;
using ui::Lamp;
using ui::Rect;
using Clock = std::chrono::steady_clock;
using xodk::input::gamepad::Button;

// The logo drawn at 480p's and 720p's sizes (xodk_dash_logo.svg, make dash_logo), built into the XBE.
constexpr unsigned char LOGO_480[] = {
#embed "xodk_dash_logo_480.png"
};
constexpr unsigned char LOGO_720[] = {
#embed "xodk_dash_logo_720.png"
};

// Vegur Regular (the Makefile names the SDK's share/fonts as an embed folder), built into the XBE: the dash is one file.
constexpr unsigned char FONT_FILE[] = {
#embed <vegur_regular.otf>
};

// --- The canvas

constexpr float HEIGHT = 480;
constexpr float LOGO_WIDTH = 640;
constexpr float LOGO_HEIGHT = 104;
// The rules beside the banner, in the logo's units: from the logo's edge to just before each diamond.
constexpr float RULE_Y = 82.2f;
constexpr float RULE_OUTER = 25.45f;
constexpr float RULE_LEFT_END = 137.53f;
constexpr float RULE_RIGHT_START = 502.48f;
// The screen's edge to the panels, and the space between two panels and between the panels and the legend under them.
constexpr float MARGIN = 8;
constexpr float PANEL_GAP = 6;
// The address panel under the logo's banner, across the screen: its top, and the room above and below its two lines.
// The console card and the tabs stand under it (State::tabsY), down to the legend (State::panelBottom, hintsY).
constexpr float ADDRESS_PANEL_Y = 104;
constexpr float ADDRESS_PANEL_PADDING = 4;
constexpr float ROW_H = 24;
// The heights the three fonts are loaded at, in units: the text, the buttons and the addresses being set, and the
// menu, the dialogs' titles and the addresses under the logo.
constexpr float TEXT_FONT_HEIGHT = 11;
// The console card's lines are a text height and CARD_LINE_GAP apart, its blocks CARD_BLOCK_GAP; a tree's row is its
// text and TREE_ROW_ROOM.
constexpr float CARD_LINE_GAP = 1;
constexpr float CARD_BLOCK_GAP = 5;
constexpr float TREE_ROW_ROOM = 3;
constexpr float MEDIUM_FONT_HEIGHT = 14;
constexpr float LARGE_FONT_HEIGHT = 18;
// The space added after each letter, in units (a whole pixel at 480 and at 720 lines): Vegur's capitals stand with no
// pixel between F and T, and its T reaches into a T or an A after it, and the dash's text is mostly capitals.
constexpr float LETTER_SPACING = 0.7f;

struct State {
    bool open = false;
    canvas::Texture *logo = nullptr;
    float width = 640;          // the canvas: 640 or 854
    float tabsY = 160;          // the top of the tabs and of the console card, under the address panel
    float panelBottom = 448;    // their bottom
    float hintsY = 454;         // the legend's top
    // The fonts beside the theme's: none while the font could not be loaded (the built-in font is then stretched).
    std::optional<ui::Font> mediumFont;
    std::optional<ui::Font> largeFont;
    Tab lastTab = Tab::TITLES;
    float tabSince = 0;         // when the tab shown last changed
    bool wasLaunching = false;
    float launchingSince = 0;   // when the launch's animation started
    ui::TabsState tabs;
    ui::ListState titles;       // the TITLES tree's scroll and selection bar
    ui::ListState extensions;   // the EXTENSIONS list's
    xodk::network::InterfaceAddresses addresses{};  // NetworkAddresses' last reading
    Clock::time_point addressesReadAt{};            // and when it was read
    size_t logLinesShown = 20;
};

State state;

// --- The dash's theme

// One green in four shades, off-white and grey text, and the flat surfaces' fills and edge.
const Colour GREEN = ui::MakeColour(0x4CC538);
const Colour LIGHT_GREEN = ui::MakeColour(0x8BD97E);
const Colour PALE_GREEN = ui::MakeColour(0xD2F0CD);
const Colour DARK_GREEN = ui::MakeColour(0x2E6A22);
const Colour TEXT = ui::MakeColour(0xF5F5F5);
const Colour DIM_TEXT = ui::MakeColour(0xA8B0B8);
const Colour AMBER = ui::MakeColour(0xF1B33C);
const Colour RED = ui::MakeColour(0xFF6A5C);
const Colour BACKGROUND = ui::MakeColour(0x0F1A12);
const Colour PANEL_FILL = ui::MakeColour(0x1A241C);         // panels and dialogs
const Colour PANEL_EDGE = ui::MakeColour(0x34423A);         // their edges, and those of unlit controls
const Colour CONTROL_FILL = ui::MakeColour(0x162218);       // unlit buttons, keys, pills and bars
const Colour TAB_FILL = ui::MakeColour(0x2A322C);           // a tab that is not selected
const Colour SELECTED_TAB_FILL = ui::MakeColour(0x566358);  // the selected tab
const Colour SELECTION_FILL = ui::MakeColour(0x283C2A);     // a list's selected row
constexpr float SELECTION_MARK_WIDTH = 3;                   // the accent bar at the selected row's left

// The widgets' surfaces drawn flat (Theme::drawSurface): one fill, an edge one unit wide, the accent for what is lit;
// tabs as plates, the selected one lighter; the selected row as a fill with an accent bar at its left.
bool DrawFlatSurface(const Rect *rect, float radius, ui::Surface surface, ui::SurfaceState state, void *)
{
    bool lit = state == ui::SurfaceState::LIT || state == ui::SurfaceState::FOCUSED_LIT;
    bool focused = state == ui::SurfaceState::FOCUSED_NORMAL || state == ui::SurfaceState::FOCUSED_LIT;
    switch (surface) {
    case ui::Surface::PANEL:
        ui::FillRounded(*rect, radius, PANEL_FILL, PANEL_FILL);
        ui::StrokeRounded(*rect, radius, 1, PANEL_EDGE);
        return true;
    case ui::Surface::DIALOG:
        ui::FillRounded(*rect, radius, PANEL_FILL, PANEL_FILL);
        ui::StrokeRounded(*rect, radius, 1, GREEN);
        return true;
    case ui::Surface::TAB: {
        // A unit clear of the tab beside it and of the panel's edge under it.
        Colour plate = lit ? SELECTED_TAB_FILL : TAB_FILL;
        ui::FillRoundedTop(Rect{rect->x + 1, rect->y, rect->w - 2, rect->h - 1}, radius, plate, plate);
        return true;
    }
    case ui::Surface::SELECTION_BAR:
        ui::FillDown(*rect, SELECTION_FILL, SELECTION_FILL);
        ui::FillDown(Rect{rect->x, rect->y, SELECTION_MARK_WIDTH, rect->h}, GREEN, GREEN);
        return true;
    case ui::Surface::BUTTON:
    case ui::Surface::KEY:
    case ui::Surface::CHOICE:
    case ui::Surface::SELECTOR:
        if (lit) {
            ui::FillRounded(*rect, radius, GREEN, GREEN);
        } else {
            ui::FillRounded(*rect, radius, CONTROL_FILL, CONTROL_FILL);
            ui::StrokeRounded(*rect, radius, 1, PANEL_EDGE);
        }
        if (focused)
            ui::StrokeRounded(*rect, radius, 2, PALE_GREEN);
        return true;
    }
    return false;
}

ui::Theme DashTheme()
{
    ui::Theme theme = ui::PlainTheme();
    theme.accent = GREEN;
    theme.accentLight = LIGHT_GREEN;
    theme.accentPale = PALE_GREEN;
    theme.accentDark = DARK_GREEN;
    theme.accentDeep = BACKGROUND;
    theme.textOnAccent = BACKGROUND;
    theme.text = TEXT;
    theme.dimText = DIM_TEXT;
    theme.warning = AMBER;
    theme.error = RED;
    theme.metal = ui::MakeColour(0x6A727A);
    theme.panelTop = PANEL_FILL;
    theme.panelBottom = PANEL_FILL;
    theme.plateTop = CONTROL_FILL;
    theme.plateBottom = CONTROL_FILL;
    theme.track = CONTROL_FILL;
    theme.headingPlate = PANEL_FILL;
    theme.panelRadius = 8;
    theme.buttonRadius = 6;
    theme.glow = 0;
    theme.tabText = ui::MakeColour(0xC4CAC6);
    theme.selectedTabText = TEXT;
    theme.background = ui::Background::GRADIENT;
    theme.backgroundTop = BACKGROUND;
    theme.backgroundBottom = BACKGROUND;
    theme.scanlines = false;
    theme.darkSides = false;
    theme.flatShading = true;
    theme.litLampRing = ui::MakeColour(0xC2CCC4);
    theme.onLampFill = GREEN;
    theme.drawSurface = DrawFlatSurface;
    theme.stillSelection = true;
    theme.hideSelectionChevron = true;
    theme.hideMenuChevron = true;
    theme.statusLineGap = CARD_LINE_GAP;
    theme.statusBlockGap = CARD_BLOCK_GAP;
    return theme;
}

// The theme with Vegur in it: the text at TEXT_FONT_HEIGHT, and each part drawn larger in a font loaded at its size
// and drawn at scale 1 (a loaded font stretched is soft). The theme is left as it was when the font cannot be loaded.
void LoadFonts()
{
    std::optional<ui::Font> text = canvas::LoadFont(FONT_FILE, sizeof(FONT_FILE), TEXT_FONT_HEIGHT);
    if (!text) {
        Log(LogKind::WARNING, "font: Vegur could not be loaded; the built-in font is used");
        return;
    }
    static_cast<void>(canvas::SetLetterSpacing(*text, LETTER_SPACING));
    ui::Theme theme = ui::GetTheme();
    theme.font = *text;
    theme.buttonTextScale = 1;
    // The tree's rows as low as the text allows, its titles in the text's size and colour (a large label's).
    theme.treeRowHeight = ui::GetTextHeight(1, *text) + TREE_ROW_ROOM;
    theme.ownTreeLabelFont = true;
    theme.treeLabelFont = *text;
    state.mediumFont = canvas::LoadFont(FONT_FILE, sizeof(FONT_FILE), MEDIUM_FONT_HEIGHT);
    state.largeFont = canvas::LoadFont(FONT_FILE, sizeof(FONT_FILE), LARGE_FONT_HEIGHT);
    if (state.mediumFont) {
        static_cast<void>(canvas::SetLetterSpacing(*state.mediumFont, LETTER_SPACING));
        theme.ownButtonFont = true;
        theme.buttonFont = *state.mediumFont;
    }
    if (state.largeFont) {
        static_cast<void>(canvas::SetLetterSpacing(*state.largeFont, LETTER_SPACING));
        theme.ownMenuFont = true;
        theme.menuFont = *state.largeFont;
        theme.menuTextScale = 1;
        theme.ownDialogTitleFont = true;
        theme.dialogTitleFont = *state.largeFont;
        theme.dialogTitleScale = 1;
    }
    ui::SetTheme(theme);
}

// Text larger than the rest: in font at scale 1, or without it (the font was not loaded) the theme's font stretched.
struct LargerText {
    std::optional<ui::Font> font;
    float scale;  // the theme's font's scale without font

    float Measure(std::string_view text) const
    {
        return font ? ui::MeasureText(text, 1, *font) : ui::MeasureText(text, scale);
    }

    float GetHeight() const
    {
        return font ? ui::GetTextHeight(1, *font) : ui::GetTextHeight(scale);
    }

    void Draw(float x, float y, std::string_view text, Colour colour) const
    {
        if (font)
            ui::DrawTextInFont(x, y, text, colour, 1, *font);
        else
            ui::DrawText(x, y, text, colour, scale);
    }
};

LargerText MediumText()
{
    return LargerText{state.mediumFont, 1.5f};
}

LargerText LargeText()
{
    return LargerText{state.largeFont, 2};
}

// --- The logo

void DrawLogo(float t)
{
    if (state.logo == nullptr)
        return;
    Rect where{(state.width - LOGO_WIDTH) / 2, 2, LOGO_WIDTH, LOGO_HEIGHT};
    float fadeIn = ui::SmoothStep(t / 0.6f);
    canvas::DrawTexture(state.logo, where, Colour{1, 1, 1, fadeIn}, Blend::BLEND);
    Colour rule = ui::FadeColour(DARK_GREEN, fadeIn);
    ui::FillAcross(Rect{where.x + RULE_OUTER, where.y + RULE_Y, RULE_LEFT_END - RULE_OUTER, 1}, rule, rule);
    ui::FillAcross(Rect{where.x + RULE_RIGHT_START, where.y + RULE_Y, LOGO_WIDTH - RULE_OUTER - RULE_RIGHT_START, 1}, rule, rule);
}

// --- What the panels say

// The screen's texts are written into buffers on the stack, or into strings kept between frames and assigned in
// place, so a steady frame and the periodic refresh of the card and the addresses allocate nothing.

// Writes text printf's way into buffer and gives what was written.
template <size_t SIZE>
__attribute__((format(printf, 2, 3))) std::string_view Format(char (&buffer)[SIZE], const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int written = std::vsnprintf(buffer, SIZE, format, arguments);
    va_end(arguments);
    return std::string_view(buffer, static_cast<size_t>(std::clamp(written, 0, static_cast<int>(SIZE) - 1)));
}

// A size in the largest unit that keeps it readable: "1.4 MB".
template <size_t SIZE>
std::string_view FormatBytes(char (&buffer)[SIZE], double bytes)
{
    if (bytes >= 1024.0 * 1024 * 1024)
        return Format(buffer, "%.1f GB", bytes / (1024.0 * 1024 * 1024));
    if (bytes >= 1024.0 * 1024)
        return Format(buffer, "%.1f MB", bytes / (1024.0 * 1024));
    return Format(buffer, "%.0f KB", bytes / 1024.0);
}

template <size_t SIZE>
std::string_view FormatDuration(char (&buffer)[SIZE], double seconds)
{
    long whole = static_cast<long>(seconds + 0.5);
    if (whole >= 3600)
        return Format(buffer, "%ld:%02ld:%02ld", whole / 3600, whole / 60 % 60, whole % 60);
    return Format(buffer, "%ld:%02ld", whole / 60, whole % 60);
}

// The length of a view as printf's "%.*s" takes it.
int LengthOf(std::string_view text)
{
    return static_cast<int>(text.size());
}

// A deploy time as the list shows it: the time of day for today's, else the date (the console's local time); empty
// when the time is not known.
template <size_t SIZE>
std::string_view FormatDeployTime(char (&buffer)[SIZE], time_t deployed)
{
    SDL_DateTime then{};
    SDL_DateTime now{};
    SDL_Time current = 0;
    if (deployed <= 0 || !SDL_GetCurrentTime(&current) || !SDL_TimeToDateTime(static_cast<SDL_Time>(deployed) * SDL_NS_PER_SECOND, &then, true)
        || !SDL_TimeToDateTime(current, &now, true))
        return {};
    constexpr const char *MONTHS[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    if (then.year == now.year && then.month == now.month && then.day == now.day)
        return Format(buffer, "%02d:%02d", then.hour, then.minute);
    return Format(buffer, "%s %d", MONTHS[std::clamp(then.month, 1, 12) - 1], then.day);
}

// A deploy folder's title as the tree's right end shows it: its size and when it was deployed.
template <size_t SIZE>
std::string_view FormatDeployInfo(char (&buffer)[SIZE], const titles::InstalledTitle &title)
{
    char bytes[32];
    char time[16];
    std::string_view size = FormatBytes(bytes, static_cast<double>(title.bytes));
    std::string_view deployed = FormatDeployTime(time, title.deployed);
    return Format(buffer, "%.*s  %.*s", LengthOf(size), size.data(), LengthOf(deployed), deployed.data());
}

// An address as text: "192.0.2.10" (xodk::network::FormatAddress gives the same as a std::string, which allocates).
template <size_t SIZE>
std::string_view FormatAddress(char (&buffer)[SIZE], const xodk::network::Ipv4Address &address)
{
    return Format(buffer, "%u.%u.%u.%u", address.octets[0], address.octets[1], address.octets[2], address.octets[3]);
}

// The console's addresses and link while the network runs, read at most once a second (zero while it does not run, the
// MAC address kept): reading them asks the network card's PHY for the link, and the network's own start (DHCP) talks
// to the PHY too, so the screen stays away from it then and asks rarely otherwise.
const xodk::network::InterfaceAddresses &NetworkAddresses()
{
    constexpr auto INTERVAL = std::chrono::seconds(1);
    ftp::NetworkState network = ftp::GetNetworkState();
    bool running = network == ftp::NetworkState::RUNNING || network == ftp::NetworkState::SERVER_FAILED;
    if (!running) {
        std::array<uint8_t, 6> mac = state.addresses.macAddress;
        state.addresses = {};
        state.addresses.macAddress = mac;
        state.addressesReadAt = {};
        return state.addresses;
    }
    Clock::time_point now = Clock::now();
    if (state.addressesReadAt == Clock::time_point{} || now - state.addressesReadAt >= INTERVAL) {
        state.addresses = xodk::network::GetAddresses();
        state.addressesReadAt = now;
    }
    return state.addresses;
}

// Whether the network runs and its card has no cable (unknown, so false, while it does not run).
bool IsCableOut()
{
    const xodk::network::InterfaceAddresses &addresses = NetworkAddresses();
    return addresses.address != xodk::network::Ipv4Address{} && !addresses.linkUp;
}

// What the screen knows of the debugger, for debugger_line.
debugger_line::Facts DebuggerFacts(const console_status::Debugger &debugger, bool loaded)
{
    return debugger_line::Facts{loaded, debugger.statusText, debugger.name, debugger.staticAddress, debugger.ownBits, IsCableOut()};
}

// The console's address while the network runs, else empty.
template <size_t SIZE>
std::string_view FormatCurrentAddress(char (&buffer)[SIZE])
{
    ftp::NetworkState network = ftp::GetNetworkState();
    if (network != ftp::NetworkState::RUNNING && network != ftp::NetworkState::SERVER_FAILED)
        return {};
    return FormatAddress(buffer, NetworkAddresses().address);
}

const char *ExitActionName(ExitAction action)
{
    switch (action) {
    case ExitAction::BOOT_MANAGER:
        return "OXOS BOOT MANAGER";
    case ExitAction::DASHBOARD:
        return "DASHBOARD";
    case ExitAction::REBOOT:
        return "REBOOT";
    case ExitAction::POWER_OFF:
        return "POWER OFF";
    }
    return "";
}

Colour ColourOf(LogKind kind)
{
    switch (kind) {
    case LogKind::COMMAND:
        return DIM_TEXT;
    case LogKind::SUCCESS:
        return LIGHT_GREEN;
    case LogKind::WARNING:
        return AMBER;
    case LogKind::FAILURE:
        return RED;
    case LogKind::INFO:
        break;
    }
    return TEXT;
}

// --- The console card, beside every tab

float CardWidth()
{
    return state.width > 700 ? 262 : 200;
}

// The tabs and their panel, right of the card.
Rect TabsArea()
{
    float x = MARGIN + CardWidth() + PANEL_GAP;
    return Rect{x, state.tabsY, state.width - MARGIN - x, state.panelBottom - state.tabsY};
}

// The panel under the tabs, which each tab fills (as DrawTabs lays it out).
Rect TabPanel()
{
    return ui::GetTabsPanelArea(TabsArea());
}

// The card's lines under its statuses, on the step of a status's lines (the theme's statusLineGap); a bar is centred
// on its line.
constexpr float CARD_BAR_HEIGHT = 7;

float CardLineStep()
{
    return ui::GetTextHeight() + CARD_LINE_GAP;
}

float CentreBar(float lineY)
{
    return lineY + (ui::GetTextHeight() - CARD_BAR_HEIGHT) / 2;
}

void DrawTransfer(float x, float *y, float width, const char *label, const TransferView &transfer)
{
    char bytes[32];
    char text[96];
    std::string_view rate = FormatBytes(bytes, transfer.bytesPerSecond);
    std::string_view speed = Format(text, "%.*s/S", LengthOf(rate), rate.data());
    ui::DrawText(x, *y, label, LIGHT_GREEN);
    ui::DrawText(x + width - ui::MeasureText(speed), *y, speed, TEXT);
    *y += CardLineStep();
    float fraction = transfer.total > 0 ? static_cast<float>(std::clamp(static_cast<double>(transfer.done) / static_cast<double>(transfer.total), 0.0, 1.0))
                                        : 0.0f;
    ui::DrawProgressBar(Rect{x, CentreBar(*y), width, CARD_BAR_HEIGHT}, fraction);
    *y += CardLineStep();
    char duration[32];
    std::string_view left = transfer.total > 0 && transfer.bytesPerSecond > 0
                                ? FormatDuration(duration, static_cast<double>(transfer.total - transfer.done) / transfer.bytesPerSecond)
                                : std::string_view();
    std::string_view name = transfer.running > 1 ? Format(text, "%s +%d", transfer.name.c_str(), transfer.running - 1) : std::string_view(transfer.name);
    static std::string shortened;
    ui::DrawText(x, *y, ui::ShortenToWidth(name, width - ui::MeasureText(left) - 8, 1, shortened), DIM_TEXT);
    ui::DrawText(x + width - ui::MeasureText(left), *y, left, DIM_TEXT);
    *y += CardLineStep() + CARD_BLOCK_GAP;
}

// The card's texts, made again a few times a second (RefreshClock) and drawn from these in between. The strings keep
// their room, so making them again allocates nothing.
struct Card {
    Lamp ftpLamp = Lamp::WAITING;
    std::vector<ui::StatusLine> ftpLines;
    const char *debuggerName = "DEBUGGER";
    Lamp debuggerLamp = Lamp::OFF;
    std::vector<ui::StatusLine> debuggerLines;
    std::string kernel;
    char mac[24] = "";
    std::vector<std::string> driveSpaces;
};

// Writes a status line into lines at index, growing the list to hold it and reusing the line's string.
void SetLine(std::vector<ui::StatusLine> &lines, size_t index, Colour colour, std::string_view text)
{
    if (lines.size() <= index)
        lines.resize(index + 1);
    lines[index].text.assign(text);
    lines[index].colour = colour;
}

// The console card's two statuses from the live state: the FTP server (green: working; amber: waiting; red: an error,
// with its reason, as the network retries) and the debugger (its address on the LAN and its serial port, and whether gdb
// is attached and over which; greyed out when disabled).
void MakeCard(const console_status::ConsoleStatus &console, Card &card)
{
    static ftp::NetworkStatus network;
    ftp::ReadNetworkStatus(network);
    bool up = network.state == ftp::NetworkState::RUNNING || network.state == ftp::NetworkState::SERVER_FAILED;
    bool cableOut = IsCableOut();
    size_t clients = CountClients();
    char text[96];
    char address[20];
    size_t count = 0;
    card.ftpLamp = Lamp::WAITING;
    if (up) {
        std::string_view current = FormatCurrentAddress(address);
        SetLine(card.ftpLines, count++, TEXT, Format(text, "IP: %.*s", LengthOf(current), current.data()));
    }
    if (up && cableOut) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, "NO CABLE");
    } else if (network.state == ftp::NetworkState::SERVER_FAILED) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, network.detail);
    } else if (up) {
        card.ftpLamp = Lamp::ON;
        if (clients == 0)
            SetLine(card.ftpLines, count++, DIM_TEXT, "PORT 21  NO CLIENTS");
        else
            SetLine(card.ftpLines, count++, LIGHT_GREEN, Format(text, "PORT 21  %u %s", static_cast<unsigned>(clients), clients == 1 ? "CLIENT" : "CLIENTS"));
    } else if (network.state == ftp::NetworkState::STOPPED) {
        card.ftpLamp = Lamp::OFF;
        SetLine(card.ftpLines, count++, DIM_TEXT, "STOPPED");
    } else if (cableOut) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, "NO CABLE, RETRYING");
    } else if (!network.detail.empty()) {
        card.ftpLamp = Lamp::FAILED;
        SetLine(card.ftpLines, count++, RED, Format(text, "%s, RETRYING", network.detail.c_str()));
    } else {
        SetLine(card.ftpLines, count++, AMBER, network.manualAddress ? "APPLYING STATIC ADDRESS" : "WAITING FOR DHCP");
    }
    card.ftpLines.resize(count);

    // The debugger's lines: white address while it has one, green serial while gdb is attached over it.
    const console_status::Debugger &debugger = console.debugger;
    debugger_line::Transports transports = debugger_line::DescribeTransports(DebuggerFacts(debugger, true));
    // The serial port is connected while a PC talks on it (VS Code's serial bridge, gdb); with the serial transport on but
    // nothing talking, not connected.
    bool serialInUse = transports.serialHost;
    std::string_view shownAddress = transports.address;
    if (cableOut)
        shownAddress = "NO CABLE";
    else if (transports.address.empty())
        shownAddress = "NOT CONNECTED";
    card.debuggerName = "DEBUGGER";
    count = 0;
    SetLine(card.debuggerLines, count++, cableOut || transports.address.empty() ? DIM_TEXT : TEXT,
            Format(text, "IP: %.*s", LengthOf(shownAddress), shownAddress.data()));
    SetLine(card.debuggerLines, count++, serialInUse ? LIGHT_GREEN : DIM_TEXT,
            serialInUse ? "SERIAL: CONNECTED" : transports.serial ? "SERIAL: NOT CONNECTED" : "SERIAL: OFF");
    switch (debugger.state) {
    case console_status::DebuggerState::NONE:
        card.debuggerLamp = Lamp::OFF;
        count = 0;
        SetLine(card.debuggerLines, count++, DIM_TEXT, "NOT INSTALLED");
        break;
    case console_status::DebuggerState::DISABLED:
        card.debuggerName = "DEBUGGER (DISABLED)";
        card.debuggerLamp = Lamp::OFF;
        count = 0;
        break;
    case console_status::DebuggerState::FAILED:
        card.debuggerLamp = Lamp::FAILED;
        count = 0;
        SetLine(card.debuggerLines, count++, RED, "FAILED TO LOAD");
        break;
    case console_status::DebuggerState::INSTALLED:
        SetLine(card.debuggerLines, count++, LIGHT_GREEN, "INSTALLED");
        card.debuggerLamp = Lamp::ON;
        break;
    case console_status::DebuggerState::WAITING:
        SetLine(card.debuggerLines, count++, DIM_TEXT, "GDB NOT ATTACHED");
        card.debuggerLamp = Lamp::WAITING;
        break;
    case console_status::DebuggerState::CONNECTED:
        if (transports.attachedOver.empty())
            SetLine(card.debuggerLines, count++, LIGHT_GREEN, "GDB ATTACHED");
        else
            SetLine(card.debuggerLines, count++, LIGHT_GREEN,
                    Format(text, "GDB ATTACHED: %.*s", LengthOf(transports.attachedOver), transports.attachedOver.data()));
        card.debuggerLamp = Lamp::ON;
        break;
    }
    card.debuggerLines.resize(count);
}

// When text made from the console's live state (its address, the FTP server's clients, the debugger) is made again: a
// few times a second, and at once when the console's status changes, so a steady frame builds no strings.
struct RefreshClock {
    float next = -1;
    uint32_t revision = 0;

    bool Due()
    {
        float now = ui::GetTime();
        uint32_t current = console_status::GetRevision();
        if (next >= 0 && now < next && current == revision)
            return false;
        next = now + 0.25f;
        revision = current;
        return true;
    }
};

void DrawCard(const View &view, const console_status::ConsoleStatus &console, float slide)
{
    float width = CardWidth();
    // The card slides in from the left at the start.
    ui::OffsetScope slideIn(-(1 - slide) * (width + 40), 0);
    ui::Panel panel = ui::DrawPanel(Rect{MARGIN, state.tabsY, width, state.panelBottom - state.tabsY});
    ui::DrawPanelHeading(panel, "CONSOLE");

    static Card card;
    static RefreshClock clock;
    // The values' column: after the longer label, KERNEL.
    float valueX = panel.x + ui::MeasureText("KERNEL") + 8;
    if (clock.Due()) {
        MakeCard(console, card);
        static std::string shortened;
        card.kernel.assign(ui::ShortenToWidth(console.kernel, panel.x + panel.width - valueX, 1, shortened));
        const std::array<uint8_t, 6> &mac = NetworkAddresses().macAddress;
        static_cast<void>(Format(card.mac, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]));
        card.driveSpaces.resize(console.drives.size());
        for (size_t index = 0; index < console.drives.size(); index++) {
            char bytes[32];
            char text[48];
            std::string_view free = FormatBytes(bytes, static_cast<double>(console.drives[index].freeBytes));
            card.driveSpaces[index].assign(Format(text, "%.*s FREE", LengthOf(free), free.data()));
        }
    }
    float y = ui::DrawStatus(panel.x, panel.y, panel.width, "FTP SERVER", card.ftpLamp, card.ftpLines);
    y = ui::DrawStatus(panel.x, y, panel.width, card.debuggerName, card.debuggerLamp, card.debuggerLines);

    // Under a divider: the transfers while files move, else the kernel, the MAC address and the drives' free space.
    ui::DrawDivider(panel.x, y - 3, panel.width);
    y += 1 + CARD_BLOCK_GAP;
    float bottom = panel.rect.y + panel.rect.h - 6;
    if (view.upload.running > 0 || view.download.running > 0) {
        if (view.upload.running > 0)
            DrawTransfer(panel.x, &y, panel.width, "UPLOAD", view.upload);
        if (view.download.running > 0 && y + 3 * CardLineStep() <= bottom)
            DrawTransfer(panel.x, &y, panel.width, "DOWNLOAD", view.download);
        return;
    }
    ui::DrawText(panel.x, y, "KERNEL", DIM_TEXT);
    ui::DrawText(valueX, y, card.kernel, TEXT);
    y += CardLineStep();
    ui::DrawText(panel.x, y, "MAC", DIM_TEXT);
    ui::DrawText(valueX, y, card.mac, TEXT);
    y += CardLineStep();
    // Every drive's bar is as wide as the others: the room left of the widest free space there can be.
    float barX = panel.x + ui::MeasureText("W") + 6;
    float barWidth = panel.x + panel.width - ui::MeasureText("1023.9 MB FREE") - 8 - barX;
    for (size_t index = 0; index < console.drives.size() && index < card.driveSpaces.size(); index++) {
        const console_status::DriveSpace &drive = console.drives[index];
        if (y + ui::GetTextHeight() > bottom)
            break;
        const std::string &space = card.driveSpaces[index];
        ui::DrawText(panel.x, y, std::string_view(&drive.letter, 1), TEXT);
        double used = drive.totalBytes > 0 ? 1.0 - static_cast<double>(drive.freeBytes) / static_cast<double>(drive.totalBytes) : 0;
        ui::DrawProgressBar(Rect{barX, CentreBar(y), barWidth, CARD_BAR_HEIGHT}, static_cast<float>(used), used > 0.9);
        ui::DrawText(panel.x + panel.width - ui::MeasureText(space), y, space, DIM_TEXT);
        y += CardLineStep();
    }
}

// --- The TITLES tab: the title folders as a tree

// Whether the title folder location holds subfolders.
bool HasSubfolders(const View &view, const std::string &location)
{
    for (const titles::Subfolder &subfolder : view.titleList.subfolders) {
        if (subfolder.location == location && subfolder.parent == location)
            return true;
    }
    return false;
}

// A node of the title folders' tree as the tree widget draws it: title folders and subfolders by their names, titles'
// folders as titles (the tree's large labels, which the theme draws in the text's colour at the text's size), XBEs by
// their file names with their certificate's name after them; at the right a title folder's count, a development
// build's size and deploy time.
ui::TreeNode MakeTreeNode(const View &view, const TitleNode &node)
{
    ui::TreeNode tree;
    tree.depth = node.depth;
    tree.open = node.open;
    switch (node.kind) {
    case TitleNodeKind::TITLE_FOLDER:
        tree.label = node.label;
        tree.icon = ui::TreeIcon::FOLDER;
        tree.expandable = true;
        tree.highlighted = node.deploy;
        tree.note = node.deploy ? "(DEPLOY TARGET)" : "";
        if (node.count > 0)
            tree.info = std::to_string(node.count) + (node.count == 1 ? " TITLE" : " TITLES");
        else if (!HasSubfolders(view, node.location))
            tree.info = "NO TITLES";
        break;
    case TitleNodeKind::SUBFOLDER:
        tree.label = node.label;
        tree.icon = ui::TreeIcon::FOLDER;
        tree.expandable = true;
        break;
    case TitleNodeKind::FOLDER: {
        tree.label = node.label;
        tree.labelScale = 1.5f;
        tree.icon = ui::TreeIcon::FOLDER;
        tree.expandable = true;
        if (node.deploy) {
            const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(node.title)];
            char info[64];
            tree.info = FormatDeployInfo(info, title);
            tree.infoInAccent = true;
        }
        break;
    }
    case TitleNodeKind::XBE: {
        const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(node.title)];
        tree.label = ui::UpperCase(node.label);
        tree.icon = ui::TreeIcon::FILE;
        tree.detail = title.certificateName.empty() ? "" : "(" + title.certificateName + ")";
        break;
    }
    }
    return tree;
}

// The index of the selected node in nodes, 0 when it is not there.
size_t FindSelectedNode(const View &view, const std::vector<TitleNode> &nodes)
{
    for (size_t index = 0; index < nodes.size(); index++) {
        if (nodes[index].key == view.selectedNode)
            return index;
    }
    return 0;
}

// The TITLES tab's nodes and the rows the tree draws for them, made again only when the titles, the open folders or the
// settings change. Once a minute the deploy times are written again into the rows' own strings (a deploy time shows the
// time of day, or the date once the day has passed, and the clock may be set after the start): a steady frame builds
// no strings, and the minute's update allocates nothing.
struct TitleTree {
    bool made = false;
    uint32_t treeRevision = 0;
    uint32_t settingsRevision = 0;
    int64_t minute = 0;
    std::vector<TitleNode> nodes;
    std::vector<ui::TreeNode> rows;
};

const TitleTree &CurrentTitleTree(const View &view)
{
    static TitleTree tree;
    SDL_Time now = 0;
    int64_t minute = SDL_GetCurrentTime(&now) ? static_cast<int64_t>(now / (SDL_NS_PER_SECOND * 60)) : 0;
    uint32_t settingsRevision = settings::GetRevision();
    if (tree.made && tree.treeRevision == view.treeRevision && tree.settingsRevision == settingsRevision) {
        if (tree.minute == minute)
            return tree;
        tree.minute = minute;
        for (size_t index = 0; index < tree.nodes.size(); index++) {
            const TitleNode &node = tree.nodes[index];
            if (node.kind != TitleNodeKind::FOLDER || !node.deploy)
                continue;
            char info[64];
            tree.rows[index].info.assign(FormatDeployInfo(info, view.titleList.titles[static_cast<size_t>(node.title)]));
        }
        return tree;
    }
    tree.made = true;
    tree.treeRevision = view.treeRevision;
    tree.settingsRevision = settingsRevision;
    tree.minute = minute;
    tree.nodes = ListTitleNodes(view);
    tree.rows.clear();
    for (const TitleNode &node : tree.nodes)
        tree.rows.push_back(MakeTreeNode(view, node));
    return tree;
}

// The TITLES tab: the title folders as a tree, as VS Code's XODK view shows them, sliding in when the tab opens.
void DrawBuilds(const View &view, const Rect &panel, float slide)
{
    const TitleTree &tree = CurrentTitleTree(view);
    if (tree.nodes.empty())
        return;
    ui::OffsetScope slideIn((1 - slide) * 30, 0);
    ui::DrawTree(Rect{panel.x + 8, panel.y + 8, panel.w - 14, panel.h - 16}, tree.rows, static_cast<int>(FindSelectedNode(view, tree.nodes)),
                 state.titles);
}

// The question before a build is deleted, or why it cannot be. The dialog is kept and made again only when what it
// says changes, so a question that stays up allocates nothing.
void DrawDeleteConfirmation(const View &view)
{
    if (view.deleteTitle < 0 || view.deleteTitle >= static_cast<int>(view.titleList.titles.size()))
        return;
    static ui::Dialog dialog;
    static int madeFor = -1;
    static uint32_t madeAtRevision = 0;
    static std::string madeRefusal;
    if (madeFor != view.deleteTitle || madeAtRevision != view.treeRevision || madeRefusal != view.deleteRefusal) {
        const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(view.deleteTitle)];
        char bytes[32];
        dialog.kind = ui::DialogKind::WARNING;
        dialog.title = "DELETE " + ui::UpperCase(title.folder) + "?";
        dialog.detail = std::string(FormatBytes(bytes, static_cast<double>(title.bytes))) + "  " + ui::UpperCase(title.parent + "\\" + title.folder);
        dialog.alert = view.deleteRefusal.empty() ? "THIS CANNOT BE UNDONE." : view.deleteRefusal;
        dialog.canConfirm = view.deleteRefusal.empty();
        madeFor = view.deleteTitle;
        madeAtRevision = view.treeRevision;
        madeRefusal = view.deleteRefusal;
    }
    ui::DrawDialog(TabPanel(), dialog);
}

// A question over the tab (EXIT's actions ask first): A YES and B NO; or a notice (why settings were not saved) with A
// OK; or a wait (reading the disc) with PLEASE WAIT. Kept and made again only when it changes, as the delete question.
void DrawQuestion(const View &view)
{
    static ui::Dialog dialog;
    static std::string madeQuestion;
    static std::string madeDetail;
    ui::DialogKind kind = view.questionIsWait ? ui::DialogKind::WAIT : view.questionIsNotice ? ui::DialogKind::NOTICE : ui::DialogKind::QUESTION;
    if (dialog.kind != kind || madeQuestion != view.question || madeDetail != view.questionDetail) {
        dialog.kind = kind;
        dialog.title = ui::UpperCase(view.question);
        dialog.detail = ui::UpperCase(view.questionDetail);
        dialog.body = "PLEASE WAIT";
        madeQuestion = view.question;
        madeDetail = view.questionDetail;
    }
    ui::DrawDialog(TabPanel(), dialog);
}

// --- The subtitle, the tabs and the legend

// The address panel's height: two lines in the large font.
float GetAddressPanelHeight()
{
    return 2 * LargeText().GetHeight() + 2 * ADDRESS_PANEL_PADDING;
}

// Under the logo, a panel across the screen with two lines in the large font: the console's own address, which FTP and
// titles use ("FTP: A.B.C.D"), and the debugger's, which has a network card address of its own ("DEBUGGER:
// oxos-gdb.local / A.B.C.D", or why there is none). Until the console has an address, what its network is doing
// instead, flashing amber.
void DrawSubtitle(const console_status::ConsoleStatus &console, float t)
{
    float appear = ui::SmoothStep((t - 0.2f) / 0.5f);
    Rect panel{MARGIN, ADDRESS_PANEL_Y, state.width - 2 * MARGIN, GetAddressPanelHeight()};
    static_cast<void>(ui::DrawPanel(panel));
    // The lines are made again a few times a second (and when the console's status changes), not every frame.
    struct Subtitle {
        bool noAddress = false;
        bool failed = false;
        bool manualAddress = false;
        bool loaded = false;
        std::string lines[2];
    };
    static Subtitle shown;
    static RefreshClock clock;
    if (clock.Due()) {
        char text[96];
        char addressText[20];
        std::string_view address = FormatCurrentAddress(addressText);
        static ftp::NetworkStatus network;
        ftp::ReadNetworkStatus(network);
        const console_status::Debugger &debugger = console.debugger;
        shown.noAddress = address.empty();
        shown.failed = address.empty() && (!network.detail.empty() || IsCableOut());
        shown.manualAddress = network.manualAddress;
        shown.loaded = debugger.state == console_status::DebuggerState::WAITING || debugger.state == console_status::DebuggerState::CONNECTED
                       || debugger.state == console_status::DebuggerState::INSTALLED;
        std::string_view what = !shown.failed ? address : IsCableOut() ? std::string_view("NO CABLE") : std::string_view(network.detail);
        shown.lines[0].assign(Format(text, "FTP: %.*s", LengthOf(what), what.data()));
        debugger_line::Describe(DebuggerFacts(debugger, shown.loaded), shown.lines[1]);
    }
    LargerText large = LargeText();
    float room = panel.w - 24;
    float centre = panel.x + panel.w / 2;
    // No address: why, steady, when a start failed (it goes on retrying), else what it waits for, flashing.
    if (shown.noAddress && !shown.failed) {
        float blink = 0.55f + 0.45f * std::sin(t * 5);
        const char *text = shown.manualAddress ? "APPLYING STATIC ADDRESS..." : "WAITING FOR DHCP...";
        large.Draw(centre - large.Measure(text) / 2, ui::CentreIn(panel, large.GetHeight()), text, ui::FadeColour(AMBER, appear * blink));
        return;
    }
    float y = panel.y + ADDRESS_PANEL_PADDING;
    for (const std::string &line : shown.lines) {
        bool first = &line == &shown.lines[0];
        Colour colour = first ? (shown.failed ? AMBER : TEXT) : shown.loaded ? LIGHT_GREEN : DIM_TEXT;
        // A line too long for the panel is shortened (a long debugger name at 640 units).
        static std::string storage;
        std::string_view fitted = large.font ? ui::ShortenToWidth(line, room, 1, *large.font, storage) : ui::ShortenToWidth(line, room, large.scale, storage);
        large.Draw(centre - large.Measure(fitted) / 2, y, fitted, ui::FadeColour(colour, appear));
        y += large.GetHeight();
    }
}

// A tab's name; at 480p the shorter ones, so five fit.
std::string TabName(Tab tab)
{
    bool wide = state.width > 700;
    switch (tab) {
    case Tab::TITLES:
        return "TITLES";
    case Tab::ADDRESS:
        return "IP ADDRESS";
    case Tab::EXTENSIONS:
        return "EXTENSIONS";
    case Tab::LOG:
        return wide ? "ACTIVITY LOG" : "LOG";
    case Tab::EXIT:
        return "EXIT";
    }
    return "";
}

// The tabs joined to the panel each one fills, LT and RT at their ends; returns the panel.
ui::Panel DrawTabs(const View &view)
{
    // The names, kept between frames and made again when the width (480p's shorter names) changes.
    static std::vector<std::string> labels;
    static float labelsWidth = -1;
    if (labelsWidth != state.width) {
        labelsWidth = state.width;
        labels.clear();
        for (int index = 0; index < TAB_COUNT; index++)
            labels.push_back(TabName(static_cast<Tab>(index)));
    }
    return ui::DrawTabs(TabsArea(), labels, static_cast<int>(view.tab), state.tabs);
}

// The legend's hints, kept between frames: a hint is written into the entry already there, whose strings keep their
// room, so the legend allocates nothing once each of its states has shown.
struct Legend {
    std::vector<ui::Hint> hints;
    size_t count = 0;

    void Add(ui::ButtonGlyph glyph, std::string_view label)
    {
        if (hints.size() <= count)
            hints.emplace_back();
        hints[count].glyph = std::move(glyph);
        hints[count].label.assign(label);
        count++;
    }

    void Add(Button button, std::string_view label)
    {
        Add(ui::GamepadGlyph(button), label);
    }
};

// The legend: the triggers switch tabs, A selects, BACK reboots; while an address is edited, how to edit it. The dash's
// version at the right, under the tabs' panel, where the hints leave room for it.
void DrawLegend(const View &view)
{
    static Legend legend;
    static const ui::ButtonGlyph triggers = ui::PillGlyph("LT RT");
    legend.count = 0;
    if (view.tab == Tab::ADDRESS && view.address.editing) {
        ui::GetKeyboardHints(view.address.keyboard, legend.hints);
        legend.count = legend.hints.size();
        legend.Add(triggers, "CARET");
    } else if (!view.question.empty() && view.questionIsWait) {
        // A wait has no buttons.
    } else if (!view.question.empty() && view.questionIsNotice) {
        legend.Add(Button::A, "OK");
    } else if (!view.question.empty()) {
        legend.Add(Button::A, "YES");
        legend.Add(Button::B, "NO");
    } else if (view.tab == Tab::TITLES && view.confirmingDelete) {
        if (view.deleteRefusal.empty())
            legend.Add(Button::A, "YES");
        legend.Add(Button::B, "NO");
    } else {
        legend.Add(triggers, "TABS");
        if (view.tab == Tab::TITLES) {
            const std::vector<TitleNode> &nodes = CurrentTitleTree(view).nodes;
            if (!nodes.empty()) {
                const TitleNode &node = nodes[FindSelectedNode(view, nodes)];
                legend.Add(Button::A, node.kind == TitleNodeKind::XBE ? "LAUNCH" : node.open ? "CLOSE" : "OPEN");
                if (node.deploy && (node.kind == TitleNodeKind::FOLDER || node.kind == TitleNodeKind::XBE))
                    legend.Add(Button::B, "DELETE");
            }
        } else {
            legend.Add(Button::A, "SELECT");
        }
        if (view.titleDisc)
            legend.Add(Button::START, "LAUNCH DISC");
        legend.Add(Button::BACK, "REBOOT");
    }
    float hintsEnd = ui::DrawHints(MARGIN + 6, state.hintsY, std::span<const ui::Hint>(legend.hints.data(), legend.count));
    static const std::string version = std::string("XODK DASH ") + VERSION;
    Rect area = TabsArea();
    float versionX = area.x + area.w - ui::MeasureText(version);
    if (versionX > hintsEnd)
        ui::DrawText(versionX, ui::CentreIn(Rect{0, state.hintsY, 0, ui::GetHintsHeight()}, ui::GetTextHeight()), version, ui::FadeColour(GREEN, 0.6f));
}

// --- The IP ADDRESS tab

constexpr const char *ADDRESS_LABELS[] = {"ADDRESS", "MASK", "GATEWAY", "DNS 1", "DNS 2"};

// An address with three digits in every octet, as the editor shows it: "192.000.002.010".
template <size_t SIZE>
std::string_view FormatPaddedAddress(char (&buffer)[SIZE], const xodk::network::Ipv4Address &address)
{
    return Format(buffer, "%03u.%03u.%03u.%03u", address.octets[0], address.octets[1], address.octets[2], address.octets[3]);
}

// The height of the tab's rows, and where a row's value starts: after the longest label.
constexpr float ADDRESS_ROW_HEIGHT = 20;

float GetAddressValueX(float x)
{
    return x + 12 + ui::MeasureText("GATEWAY") + 12;
}

// An address in the editor's padded form, in the medium font, in the middle of row's height.
void DrawAddressValue(const xodk::network::Ipv4Address &address, const Rect &row, bool manual, bool selected)
{
    LargerText medium = MediumText();
    char text[20];
    medium.Draw(GetAddressValueX(row.x), ui::CentreIn(row, medium.GetHeight()), FormatPaddedAddress(text, address),
                manual ? (selected ? PALE_GREEN : TEXT) : DIM_TEXT);
}

// The address being typed: its text box in place of the value.
void DrawAddressBox(const AddressEditor &editor, const Rect &row)
{
    ui::DrawTextBox(Rect{GetAddressValueX(row.x), row.y + 1, ui::MeasureText("000.000.000.000") + 24, row.h - 2}, editor.box, true);
}

// APPLY and RESET side by side while changes are pending, else the button alone names (none when it is empty);
// highlighted is the lit column, -1 for none.
void DrawButtonRow(float x, float y, float width, const char *alone, bool pending, int highlighted)
{
    constexpr float HEIGHT_OF_BUTTON = ROW_H + 4;
    if (!pending) {
        if (alone[0] != '\0')
            ui::DrawBoxButton(Rect{x, y, width, HEIGHT_OF_BUTTON}, alone, highlighted >= 0);
        return;
    }
    float half = (width - 10) / 2;
    ui::DrawBoxButton(Rect{x, y, half, HEIGHT_OF_BUTTON}, "APPLY", highlighted == FIRST_COLUMN);
    ui::DrawBoxButton(Rect{x + half + 10, y, half, HEIGHT_OF_BUTTON}, "RESET", highlighted == SECOND_COLUMN);
}

// One labelled row of the tab in row; the selected one carries the bar.
void DrawAddressRow(const AddressEditor &editor, int index, const Rect &row)
{
    bool selected = editor.row == index;
    if (index == BUTTONS_ROW) {
        DrawButtonRow(row.x, row.y + 2, row.w, "RESTART NETWORK", IsChanged(editor), selected ? editor.column : -1);
        return;
    }
    if (selected && !editor.editing)
        ui::DrawSelectionBar(row);
    float labelX = row.x + 12;
    float labelY = ui::CentreIn(row, ui::GetTextHeight());
    Colour labelColour = selected ? PALE_GREEN : DIM_TEXT;
    if (index == MODE_ROW || index == DEBUGGER_MODE_ROW) {
        bool manual = index == MODE_ROW ? editor.values.manual : editor.debugger.manual;
        ui::DrawText(labelX, labelY, "MODE", labelColour);
        // The pills in the middle of the row's height, their ring's room above and below them.
        const ui::ChoicesOptions pills{.height = row.h - 4, .stillRing = true};
        ui::DrawChoices(GetAddressValueX(row.x), ui::CentreIn(row, ui::GetChoicesHeight(pills)), {"DHCP", "STATIC"},
                        manual ? SECOND_COLUMN : FIRST_COLUMN, selected ? editor.column : -1, pills);
        return;
    }
    bool debugger = index == DEBUGGER_ADDRESS_ROW;
    ui::DrawText(labelX, labelY, debugger ? "ADDRESS" : ADDRESS_LABELS[index - FIRST_ADDRESS_ROW], labelColour);
    if (selected && editor.editing) {
        DrawAddressBox(editor, row);
        return;
    }
    if (debugger)
        DrawAddressValue(editor.debugger.address, row, editor.debugger.manual, selected);
    else
        DrawAddressValue(editor.values.addresses[static_cast<size_t>(index - FIRST_ADDRESS_ROW)], row, editor.values.manual, selected);
}

}  // namespace

std::string TitleNodeKey(const std::string &location, const std::string &path)
{
    std::string key = location;
    if (!path.empty()) {
        size_t start = path.size() > location.size() && path[location.size()] == '\\' ? location.size() + 1 : location.size();
        key += ">" + path.substr(std::min(start, path.size()));
    }
    for (char &character : key) {
        if (character >= 'A' && character <= 'Z')
            character = static_cast<char>(character - 'A' + 'a');
    }
    return key;
}

namespace {

// Adds the nodes under the open folder container (a title folder or a subfolder) at depth: its subfolders first, then its
// titles' folders, each followed by what is in it when it is open. Returns how many titles' folders container holds.
int AddFolderNodes(const View &view, const std::string &location, const std::string &container, int depth, bool deploy,
                   std::vector<TitleNode> &nodes)
{
    const titles::TitleList &list = view.titleList;
    for (const titles::Subfolder &subfolder : list.subfolders) {
        if (subfolder.location != location || !settings::IsSameFolder(subfolder.parent, container))
            continue;
        std::string key = TitleNodeKey(location, subfolder.path);
        bool open = view.openFolders.contains(key);
        nodes.push_back(TitleNode{TitleNodeKind::SUBFOLDER, depth, key, subfolder.name, -1, open, deploy, 0, subfolder.path, location});
        if (open)
            AddFolderNodes(view, location, subfolder.path, depth + 1, deploy, nodes);
    }
    // A folder's XBEs come together (titles::ListFolder).
    int titleFolders = 0;
    for (size_t index = 0; index < list.titles.size();) {
        const titles::InstalledTitle &first = list.titles[index];
        size_t end = index + 1;
        while (end < list.titles.size() && list.titles[end].location == first.location && list.titles[end].parent == first.parent &&
               list.titles[end].folder == first.folder)
            end++;
        if (first.location == location && settings::IsSameFolder(first.parent, container)) {
            titleFolders++;
            std::string folderPath = first.parent + "\\" + first.folder;
            std::string folderKey = TitleNodeKey(location, folderPath);
            bool folderOpen = view.openFolders.contains(folderKey);
            nodes.push_back(TitleNode{TitleNodeKind::FOLDER, depth, folderKey, first.folder, static_cast<int>(index), folderOpen, deploy,
                                      static_cast<int>(end - index), folderPath, location});
            for (size_t xbe = index; folderOpen && xbe < end; xbe++) {
                const titles::InstalledTitle &title = list.titles[xbe];
                nodes.push_back(TitleNode{TitleNodeKind::XBE, depth + 1, TitleNodeKey(location, title.path), title.file, static_cast<int>(xbe),
                                          false, deploy, 0, title.path, location});
            }
        }
        index = end;
    }
    return titleFolders;
}

}  // namespace

std::vector<TitleNode> ListTitleNodes(const View &view)
{
    std::vector<TitleNode> nodes;
    const settings::DashSettings dashSettings = settings::Get();
    for (const std::string &location : dashSettings.titleFolders) {
        bool deploy = dashSettings.IsDeployFolder(location);
        std::string locationKey = TitleNodeKey(location);
        bool open = view.openFolders.contains(locationKey);
        size_t heading = nodes.size();
        nodes.push_back(TitleNode{TitleNodeKind::TITLE_FOLDER, 0, locationKey, location, -1, open, deploy, 0, location, location});
        // A closed title folder still counts its titles: its nodes are made, then dropped.
        int count = AddFolderNodes(view, location, location, 1, deploy, nodes);
        nodes[heading].count = count;
        if (!open)
            nodes.resize(heading + 1);
    }
    return nodes;
}

std::vector<ExitAction> ListExitActions(const View &view)
{
    std::vector<ExitAction> actions;
    if (view.bootManager)
        actions.push_back(ExitAction::BOOT_MANAGER);
    actions.insert(actions.end(), {ExitAction::DASHBOARD, ExitAction::REBOOT, ExitAction::POWER_OFF});
    return actions;
}

bool IsAddressRowShown(const AddressEditor &editor, int row)
{
    return editor.showDebugger || (row != DEBUGGER_MODE_ROW && row != DEBUGGER_ADDRESS_ROW);
}

bool IsAddressRowSelectable(const AddressEditor &editor, int row)
{
    if (!IsAddressRowShown(editor, row))
        return false;
    if (row == DEBUGGER_ADDRESS_ROW)
        return editor.debugger.manual;
    if (row >= FIRST_ADDRESS_ROW && row < FIRST_ADDRESS_ROW + address_settings::ADDRESS_COUNT)
        return editor.values.manual;
    return true;
}

bool IsWantedOn(const View &view, const extensions::Extension &extension)
{
    auto choice = view.extensionChoices.find(extension.name);
    return choice != view.extensionChoices.end() ? choice->second : extensions::IsEnabled(extension);
}

bool HasExtensionChanges(const View &view, const std::vector<extensions::Extension> &list)
{
    for (const extensions::Extension &extension : list) {
        if (extensions::CanSwitch(extension) && IsWantedOn(view, extension) != extensions::IsEnabled(extension))
            return true;
    }
    return false;
}

namespace {

// Two sections: the FTP server's address (the console's own, which titles use too) and, when oxos_gdb is installed, the
// debugger's; then APPLY and RESET while changes are pending, else RESTART NETWORK.
void DrawAddressTab(const View &view, const Rect &panel)
{
    const AddressEditor &editor = view.address;
    float inner = panel.x + 14;
    float innerWidth = panel.w - 28;
    float sectionHeight = ui::GetSectionHeight();
    float y = panel.y + 6;
    ui::DrawSectionHeading(inner, y, innerWidth, "FTP SERVER");
    y += sectionHeight + 2;
    Rect edited{inner, y, innerWidth, ADDRESS_ROW_HEIGHT};
    for (int row = 0; row < ADDRESS_ROW_COUNT; row++) {
        if (!IsAddressRowShown(editor, row))
            continue;
        if (row == DEBUGGER_MODE_ROW) {
            y += 4;
            ui::DrawSectionHeading(inner, y, innerWidth, "DEBUGGER");
            y += sectionHeight + 2;
        }
        // The buttons are taller than a row: a little room above them.
        if (row == BUTTONS_ROW)
            y += 6;
        DrawAddressRow(editor, row, Rect{inner, y, innerWidth, ADDRESS_ROW_HEIGHT});
        if (row == editor.row)
            edited.y = y;
        y += ADDRESS_ROW_HEIGHT;
    }
    // The keyboard under the row being typed, or over it when it is in the panel's lower half; the toast beside the
    // text box, on its row.
    if (editor.editing) {
        Rect keyboard = ui::PlaceKeyboard(editor.keyboard, Rect{panel.x + 12, 0, panel.w - 24, 0}, 0, false);
        keyboard.y = edited.y < panel.y + panel.h / 2 ? edited.y + edited.h + 6 : edited.y - keyboard.h - 6;
        ui::DrawKeyboard(keyboard, editor.keyboard, false);
        // The toast as flat as the rest: a plate with an edge in its text's colour, no glow.
        const ui::ToastOptions flat{.fillTop = CONTROL_FILL, .edge = AMBER, .text = AMBER, .height = edited.h - 2, .sidePadding = 10,
                                    .cornerRadius = ui::GetTheme().buttonRadius, .hideGlow = true};
        float boxEnd = GetAddressValueX(edited.x) + ui::MeasureText("000.000.000.000") + 24;
        float toastWidth = ui::MeasureText(editor.toast.text) + 2 * flat.sidePadding;
        ui::DrawToast(editor.toast, boxEnd + 10 + toastWidth / 2, ui::CentreIn(edited, ui::GetToastHeight(flat)), flat);
    }
}

// --- The EXTENSIONS tab

std::string DescribeExtension(const extensions::Extension &extension, bool reported, Lamp *lamp)
{
    uint32_t state = extension.state;
    bool debugger = extension.name == extensions::DEBUGGER_NAME;
    if ((state & extensions::FAILED) != 0) {
        *lamp = Lamp::FAILED;
        return std::string("FAILED: ") + extensions::DescribeReason(extension.reason);
    }
    if ((state & extensions::LOADED) != 0) {
        *lamp = debugger && (state & extensions::GDB_ATTACHED) == 0 ? Lamp::WAITING : Lamp::ON;
        return "LOADED";
    }
    if ((state & extensions::INSTALLED) == 0) {
        *lamp = Lamp::OFF;
        return "NOT INSTALLED";
    }
    if ((state & extensions::LISTED) == 0) {
        *lamp = Lamp::OFF;
        return "DISABLED, NOT LISTED";
    }
    if ((state & extensions::ENABLED) == 0) {
        *lamp = Lamp::OFF;
        return "DISABLED";
    }
    // Enabled and there: on a kernel that reports nothing more, as far as the files can tell.
    *lamp = reported ? Lamp::WAITING : Lamp::ON;
    return reported ? "ENABLED" : "ENABLED (THIS KERNEL TELLS NO MORE)";
}

// The extension's own bits in words: oxos_gdb's by name, another's as hex until it documents them.
std::string DescribeOwnBits(const extensions::Extension &extension)
{
    uint32_t own = extension.state & extensions::OWN_BITS;
    if (own == 0)
        return "";
    if (extension.name != extensions::DEBUGGER_NAME) {
        char text[24];
        std::snprintf(text, sizeof(text), "BITS %08lX", static_cast<unsigned long>(own));
        return text;
    }
    std::string words;
    auto add = [&words](const char *word) {
        words += (words.empty() ? "" : ", ") + std::string(word);
    };
    if ((own & extensions::GDB_NETWORK) != 0)
        add("NETWORK");
    if ((own & extensions::GDB_SERIAL) != 0)
        add("SERIAL");
    if ((own & extensions::GDB_SERIAL_HOST) != 0)
        add("PC ON SERIAL");
    if ((own & extensions::GDB_WAIT_FOR_GDB) != 0)
        add("WAITS FOR GDB");
    if ((own & extensions::GDB_ATTACHED) != 0)
        add((own & extensions::GDB_ON_SERIAL) != 0    ? "GDB ATTACHED OVER SERIAL"
            : (own & extensions::GDB_ON_NETWORK) != 0 ? "GDB ATTACHED OVER LAN"
                                                      : "GDB ATTACHED");
    return words;
}

// A row of the list: the extension's name and its state under it, a unit closer than two separate lines, in the
// middle of the row's height.
float GetExtensionRowHeight()
{
    return std::max(28.0f, 2 * ui::GetTextHeight() + 1);
}

float GetPairHeight()
{
    return 2 * ui::GetTextHeight() - 1;
}

// What the EXTENSIONS tab shows of the extensions, made again only when the list of extensions changes (not when
// another part of the console's status does, as a drive's free space): a steady frame draws from these and builds no
// strings.
struct ExtensionRows {
    struct Row {
        Lamp lamp = Lamp::OFF;
        std::string name;     // in capitals
        std::string version;  // "V1.2.3", empty when it has none
        std::string detail;   // its state, its own bits and where it is loaded
    };

    bool made = false;
    bool madeReported = false;
    std::vector<extensions::Extension> madeFor;  // the list the rows were made from
    std::string heading;
    std::vector<Row> rows;
};

const ExtensionRows &CurrentExtensionRows(const console_status::ConsoleStatus &console)
{
    static ExtensionRows shown;
    if (shown.made && shown.madeReported == console.extensionsReported && shown.madeFor == console.extensions)
        return shown;
    shown.made = true;
    shown.madeReported = console.extensionsReported;
    shown.madeFor = console.extensions;
    shown.heading = "EXTENSIONS  " + std::to_string(console.extensions.size());
    shown.rows.resize(console.extensions.size());
    for (size_t index = 0; index < console.extensions.size(); index++) {
        const extensions::Extension &extension = console.extensions[index];
        ExtensionRows::Row &row = shown.rows[index];
        row.detail = DescribeExtension(extension, console.extensionsReported, &row.lamp);
        // The name is the row's main text: in capitals as the rest of the screen (lower case is small at this size).
        row.name = ui::UpperCase(extension.name);
        row.version = extension.version.empty() ? "" : "V" + ui::UpperCase(extension.version);
        std::string bits = DescribeOwnBits(extension);
        if (!bits.empty())
            row.detail += "  " + bits;
        if ((extension.state & extensions::LOADED) != 0 && extension.imageSize != 0) {
            char where[40];
            std::snprintf(where, sizeof(where), "  AT %08lX, %lu KB", static_cast<unsigned long>(extension.base),
                          static_cast<unsigned long>((extension.imageSize + 1023) / 1024));
            row.detail += where;
        }
    }
    return shown;
}

// The extensions in the kernel's order, each with its lamp, state and ON and OFF radio buttons (not for one whose file
// is missing); APPLY and RESET under them while a radio button differs from oxos_extensions.ini.
void DrawExtensionsTab(const View &view, const console_status::ConsoleStatus &console, const Rect &panel)
{
    constexpr float BUTTONS_H = ROW_H + 4;
    float inner = panel.x + 14;
    float innerWidth = panel.w - 28;
    float textHeight = ui::GetTextHeight();
    const std::vector<extensions::Extension> &list = console.extensions;
    const ExtensionRows &shown = CurrentExtensionRows(console);
    ui::DrawHeading(inner, panel.y + 4, innerWidth, shown.heading);
    float top = panel.y + 6 + ui::GetHeadingHeight() + 4;
    if (list.empty())
        return;
    bool pending = HasExtensionChanges(view, list);
    float bottom = panel.y + panel.h - 8 - (pending ? BUTTONS_H + 10 : 0);
    int count = static_cast<int>(list.size());
    int selected = std::clamp(view.extensionSelected, 0, pending ? count : count - 1);
    // The radio buttons at a row's right: two marks, each with its label and the room after it.
    float radiosWidth = 2 * (ui::GetRadioMarkSize() + 5 + 14) + ui::MeasureText("ON") + ui::MeasureText("OFF");
    ui::ListView rows = ui::BeginList(Rect{inner, top, innerWidth, bottom - top}, count, GetExtensionRowHeight(), selected < count ? selected : -1,
                                      state.extensions);
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(rows, index))
            continue;
        const extensions::Extension &extension = list[static_cast<size_t>(index)];
        const ExtensionRows::Row &text = shown.rows[static_cast<size_t>(index)];
        // The row stops left of the scrollbar while the list scrolls.
        Rect row = ui::ListRow(rows, index);
        bool rowSelected = index == selected;
        ui::DrawLamp(row.x + 18, row.y + row.h / 2, text.lamp);
        float textX = row.x + 32;
        float radiosX = row.x + row.w - radiosWidth + 10;
        float nameY = ui::CentreIn(row, GetPairHeight());
        float versionRoom = text.version.empty() ? 0 : ui::MeasureText(text.version) + 8;
        // In the text's colour whatever the extension's state; the version beside it and the state under it are dimmer.
        static std::string shortened;
        std::string_view name = ui::ShortenToWidth(text.name, std::max(1.0f, radiosX - textX - versionRoom - 8), 1, shortened);
        ui::DrawText(textX, nameY, name, TEXT);
        if (!text.version.empty())
            ui::DrawText(textX + ui::MeasureText(name) + 8, nameY, text.version, DIM_TEXT);
        bool usable = extensions::CanSwitch(extension);
        bool on = IsWantedOn(view, extension);
        int highlighted = rowSelected && usable ? view.extensionColumn : -1;
        float radioY = ui::CentreIn(row, textHeight);
        float x = ui::DrawRadio(radiosX, radioY, "ON", on, highlighted == FIRST_COLUMN, usable, true);
        ui::DrawRadio(x, radioY, "OFF", !on, highlighted == SECOND_COLUMN, usable, false);
        ui::DrawText(textX, nameY + textHeight - 1, ui::ShortenToWidth(text.detail, radiosX - textX - 8, 1, shortened), ui::GetLampTextColour(text.lamp));
    }
    ui::EndList(rows);
    if (pending)
        DrawButtonRow(inner + 8, bottom + 6, innerWidth - 8, "", true, selected == count ? view.extensionColumn : -1);
}

// --- The ACTIVITY LOG and EXIT tabs

void DrawLogTab(const View &view, const Rect &panel)
{
    char heading[64];
    unsigned lineCount = static_cast<unsigned>(GetLogLineCount());
    std::string_view headingText = view.logScroll > 0 ? Format(heading, "ACTIVITY  %u LINES  (%u BACK)", lineCount, static_cast<unsigned>(view.logScroll))
                                                      : Format(heading, "ACTIVITY  %u LINES", lineCount);
    ui::DrawHeading(panel.x + 12, panel.y + 4, panel.w - 24, headingText);
    float lineHeight = ui::GetTextHeight();
    float top = panel.y + 6 + ui::GetHeadingHeight() + 4;
    state.logLinesShown = static_cast<size_t>((panel.y + panel.h - 8 - top) / lineHeight);
    // The lines shown, read again into the same list only when the log, the scroll or the room changes.
    static std::vector<LogLine> lines;
    static uint32_t readAtChange = 0;
    static size_t readScroll = 0;
    static size_t readCount = 0;
    static bool read = false;
    uint32_t change = GetChangeCount();
    if (!read || readAtChange != change || readScroll != view.logScroll || readCount != state.logLinesShown) {
        ReadLogLines(state.logLinesShown, view.logScroll, lines);
        read = true;
        readAtChange = change;
        readScroll = view.logScroll;
        readCount = state.logLinesShown;
    }
    // The lines' text starts after the widest time of day.
    float timeWidth = ui::MeasureText("00:00:00") + 10;
    float y = top;
    static std::string shortened;
    for (const LogLine &line : lines) {
        ui::DrawText(panel.x + 12, y, line.time, ui::FadeColour(GREEN, 0.6f));
        ui::DrawText(panel.x + 12 + timeWidth, y, ui::ShortenToWidth(line.text, panel.w - 24 - timeWidth, 1, shortened), ColourOf(line.kind));
        y += lineHeight;
    }
}

// The EXIT tab's buttons as a menu, the selected one lit. The labels are kept and made again when the actions change.
void DrawExitTab(const View &view, const Rect &panel)
{
    static std::vector<std::string> labels;
    static bool madeWithBootManager = false;
    if (labels.empty() || madeWithBootManager != view.bootManager) {
        labels.clear();
        for (ExitAction action : ListExitActions(view))
            labels.push_back(ExitActionName(action));
        madeWithBootManager = view.bootManager;
    }
    ui::MenuState menu{view.exitSelected};
    ui::DrawMenu(Rect{panel.x + 30, panel.y + 12, panel.w - 60, panel.h - 24}, labels, menu, 36);
}

// A launch: the screen fades to black and says what starts, leaving the line on black as the last frame the title
// starts from (or plays its transition from).
void DrawStarting(const View &view, float t)
{
    float since = t - state.launchingSince;
    Colour dark = ui::MakeColour(0, ui::SmoothStep(since / 0.7f));
    ui::FillDown(Rect{0, 0, state.width, HEIGHT}, dark, dark);
    static std::string capitals;
    std::string_view text = ui::UpperCase(view.message, capitals);
    // In the large font where the line fits the screen, else in the text's.
    LargerText large = LargeText();
    Colour colour = ui::FadeColour(LIGHT_GREEN, ui::SmoothStep(since / 0.2f));
    if (large.Measure(text) <= state.width - 40) {
        large.Draw((state.width - large.Measure(text)) / 2, (HEIGHT - large.GetHeight()) / 2, text, colour);
        return;
    }
    static std::string shortened;
    ui::DrawCentredText(state.width / 2, (HEIGHT - ui::GetTextHeight()) / 2, ui::ShortenToWidth(text, state.width - 40, 1, shortened), colour);
}

// The logo drawn at the screen's resolution, so it stays sharp at 720p.
void MakeLogo(int outputHeight)
{
    bool large = outputHeight > static_cast<int>(HEIGHT);
    xodk::graphics::image::Image image;
    xodk::graphics::image::LoadResult loaded = large ? xodk::graphics::image::LoadFromMemory(LOGO_720, sizeof(LOGO_720), &image)
                                                     : xodk::graphics::image::LoadFromMemory(LOGO_480, sizeof(LOGO_480), &image);
    if (loaded != xodk::graphics::image::LoadResult::SUCCESS) {
        Log(LogKind::WARNING, "logo: %s", xodk::graphics::image::DescribeLoadResult(loaded));
        return;
    }
    state.logo = canvas::CreateTexture(static_cast<int>(image.width), static_cast<int>(image.height), image.pixels.data(), canvas::Filter::LINEAR);
    if (state.logo == nullptr)
        Log(LogKind::WARNING, "logo: no memory for it");
}

}  // namespace

// --- Opening and closing

bool Open()
{
    if (!ui::Open(DashTheme()))
        return false;
    state.open = true;
    state.width = ui::GetScreenArea().w;
    LoadFonts();
    // The legend at the screen's foot; the card and the tabs between the address panel and the legend.
    state.hintsY = HEIGHT - MARGIN - ui::GetHintsHeight();
    state.panelBottom = state.hintsY - PANEL_GAP;
    state.tabsY = ADDRESS_PANEL_Y + GetAddressPanelHeight() + PANEL_GAP;
    MakeLogo(canvas::GetOutputHeight());
    Log(LogKind::INFO, "screen: %d x %d", canvas::GetOutputWidth(), canvas::GetOutputHeight());
    return true;
}

void Close()
{
    canvas::DestroyTexture(state.logo);
    state.logo = nullptr;
    // The canvas frees the fonts as it closes.
    state.mediumFont.reset();
    state.largeFont.reset();
    ui::Close();
    state.open = false;
}

bool IsOpen()
{
    return state.open;
}

size_t GetLogLinesShown()
{
    return state.logLinesShown;
}

// --- Drawing

void Draw(const View &view)
{
    if (!IsOpen())
        return;
    ui::BeginFrame();
    float t = ui::GetTime();
    if (view.tab != state.lastTab) {
        state.lastTab = view.tab;
        state.tabSince = t;
    }
    if (view.launching && !state.wasLaunching)
        state.launchingSince = t;
    state.wasLaunching = view.launching;
    DrawLogo(t);
    // The console's status, copied again only when it changed.
    static console_status::ConsoleStatus console;
    static uint32_t consoleRevision = 0;
    static bool consoleRead = false;
    uint32_t revision = console_status::GetRevision();
    if (!consoleRead || revision != consoleRevision) {
        console_status::Read(console);
        consoleRevision = revision;
        consoleRead = true;
    }
    DrawSubtitle(console, t);
    Rect panel = DrawTabs(view).rect;
    DrawCard(view, console, ui::SmoothStep((t - 0.15f) / 0.45f));
    {
        // A tab's contents stay inside its panel's edge, also while they slide in.
        ui::ClipScope clip(Rect{panel.x + 1, panel.y + 1, panel.w - 2, panel.h - 2});
        if (view.tab == Tab::TITLES)
            DrawBuilds(view, panel, ui::SmoothStep((t - state.tabSince) / 0.3f));
        else if (view.tab == Tab::ADDRESS)
            DrawAddressTab(view, panel);
        else if (view.tab == Tab::EXTENSIONS)
            DrawExtensionsTab(view, console, panel);
        else if (view.tab == Tab::LOG)
            DrawLogTab(view, panel);
        else
            DrawExitTab(view, panel);
    }
    if (view.tab == Tab::TITLES && view.confirmingDelete)
        DrawDeleteConfirmation(view);
    if (!view.question.empty())
        DrawQuestion(view);
    DrawLegend(view);
    if (view.launching)
        DrawStarting(view, t);
    ui::EndFrame();
}

}  // namespace dash::screen
