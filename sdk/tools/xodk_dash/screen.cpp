// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The dash's screen (screen.hpp), built with XODK's widgets (<xodk/ui/ui.hpp>) in the dash's own theme (DashTheme): the
// green look of OXOS's trainers menu (kernel/extensions/oxos_trainers/app in github.com/kooscode/oxos), relicensed under
// MIT by its author for XODK, with the theme's grid background and scanlines. The dash draws its own logo
// (xodk_dash_logo.svg, drawn into PNG files at both screen sizes by make dash_logo) and its launch animation; the panels,
// tabs, tree, buttons, hints, lamps, radio buttons, choices and dialogs are the SDK's.

#include "screen.hpp"

#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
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

// --- The canvas

constexpr float HEIGHT = 480;
constexpr float LOGO_WIDTH = 640;
constexpr float LOGO_HEIGHT = 104;
// The rules beside the banner, in the logo's units: from the logo's edge to just before each diamond.
constexpr float RULE_Y = 82.2f;
constexpr float RULE_OUTER = 25.45f;
constexpr float RULE_LEFT_END = 137.53f;
constexpr float RULE_RIGHT_START = 502.48f;
constexpr float CARD_X = 20;
// The tabs and the panel joined to them, right of the console card; the card stands beside them, as tall.
constexpr float TABS_Y = 136;
constexpr float PANEL_BOTTOM = 440;
constexpr float CARD_Y = TABS_Y;
constexpr float CARD_H = PANEL_BOTTOM - TABS_Y;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float ROW_H = 24;

struct State {
    bool open = false;
    canvas::Texture *logo = nullptr;
    float width = 640;          // the canvas: 640 or 854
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

// --- The dash's theme (the OXOS palette, from its boot splash)

const Colour GREEN = ui::MakeColour(0x8BE31F);
const Colour LIGHT_GREEN = ui::MakeColour(0xC9F58A);
const Colour PALE_GREEN = ui::MakeColour(0xF4FFE6);
const Colour DARK_GREEN = ui::MakeColour(0x3C7A0C);
const Colour DEEP_GREEN = ui::MakeColour(0x0B1F04);
const Colour TEXT = ui::MakeColour(0xE6F2DE);
const Colour DIM_TEXT = ui::MakeColour(0x8FA58A);
const Colour AMBER = ui::MakeColour(0xFFC23D);
const Colour RED = ui::MakeColour(0xFF6A5C);

ui::Theme DashTheme()
{
    ui::Theme theme = ui::PlainTheme();
    theme.accent = GREEN;
    theme.accentLight = LIGHT_GREEN;
    theme.accentPale = PALE_GREEN;
    theme.accentDark = DARK_GREEN;
    theme.accentDeep = DEEP_GREEN;
    theme.textOnAccent = ui::MakeColour(0x061204);
    theme.text = TEXT;
    theme.dimText = DIM_TEXT;
    theme.warning = AMBER;
    theme.error = RED;
    theme.metal = ui::MakeColour(0x5E6B58);
    theme.panelTop = ui::MakeColour(0x0B1A0E, 0.82f);
    theme.panelBottom = ui::MakeColour(0x030805, 0.9f);
    theme.plateTop = ui::MakeColour(0x14301A);
    theme.plateBottom = ui::MakeColour(0x0A1A0E);
    theme.track = ui::MakeColour(0x1E261C);
    theme.headingPlate = ui::MakeColour(0x07110A);
    theme.background = ui::Background::GRID;
    theme.backgroundTop = ui::MakeColour(0x010402);
    theme.backgroundBottom = ui::MakeColour(0x061A0B);
    theme.scanlines = true;
    theme.darkSides = true;
    return theme;
}

// --- The logo

void DrawLogo(float t)
{
    if (state.logo == nullptr)
        return;
    Rect where{(state.width - LOGO_WIDTH) / 2, 2, LOGO_WIDTH, LOGO_HEIGHT};
    float fadeIn = ui::SmoothStep(t / 0.6f);
    canvas::DrawTexture(state.logo, where, Colour{1, 1, 1, fadeIn}, Blend::BLEND);
    ui::FillAcross(Rect{where.x + RULE_OUTER, where.y + RULE_Y, RULE_LEFT_END - RULE_OUTER, 1.4f}, ui::FadeColour(GREEN, 0), ui::FadeColour(GREEN, fadeIn));
    ui::FillAcross(Rect{where.x + RULE_RIGHT_START, where.y + RULE_Y, LOGO_WIDTH - RULE_OUTER - RULE_RIGHT_START, 1.4f}, ui::FadeColour(GREEN, fadeIn),
                   ui::FadeColour(GREEN, 0));
    // The glow the SVG's filters would give: the logo added again, a little larger, breathing.
    float breath = 0.10f + 0.06f * std::sin(t * 2.2f);
    for (float grow : {3.0f, 6.0f}) {
        Rect glow{where.x - grow, where.y - grow / 3, where.w + 2 * grow, where.h + 2 * grow / 3};
        canvas::DrawTexture(state.logo, glow, Colour{1, 1, 1, fadeIn * breath}, Blend::ADD);
    }
}

// --- What the panels say

std::string FormatBytes(double bytes)
{
    char text[32];
    if (bytes >= 1024.0 * 1024 * 1024)
        std::snprintf(text, sizeof(text), "%.1f GB", bytes / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024.0 * 1024)
        std::snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024));
    else
        std::snprintf(text, sizeof(text), "%.0f KB", bytes / 1024.0);
    return text;
}

std::string FormatDuration(double seconds)
{
    long whole = static_cast<long>(seconds + 0.5);
    char text[32];
    if (whole >= 3600)
        std::snprintf(text, sizeof(text), "%ld:%02ld:%02ld", whole / 3600, whole / 60 % 60, whole % 60);
    else
        std::snprintf(text, sizeof(text), "%ld:%02ld", whole / 60, whole % 60);
    return text;
}

// A deploy time as the list shows it: the time of day for today's, else the date (the console's local time).
std::string FormatDeployTime(time_t deployed)
{
    SDL_DateTime then{};
    SDL_DateTime now{};
    SDL_Time current = 0;
    if (deployed <= 0 || !SDL_GetCurrentTime(&current) || !SDL_TimeToDateTime(static_cast<SDL_Time>(deployed) * SDL_NS_PER_SECOND, &then, true)
        || !SDL_TimeToDateTime(current, &now, true))
        return "";
    constexpr const char *MONTHS[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    char text[16];
    if (then.year == now.year && then.month == now.month && then.day == now.day)
        std::snprintf(text, sizeof(text), "%02d:%02d", then.hour, then.minute);
    else
        std::snprintf(text, sizeof(text), "%s %d", MONTHS[std::clamp(then.month, 1, 12) - 1], then.day);
    return text;
}

std::string FormatMac(const std::array<uint8_t, 6> &mac)
{
    char text[24];
    std::snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}

// The console's addresses and link while the network runs, read at most once a second (zero while it does not run, the
// MAC address kept): reading them asks the network card's PHY for the link, and the network's own start (DHCP) talks
// to the PHY too, so the screen stays away from it then and asks rarely otherwise.
const xodk::network::InterfaceAddresses &NetworkAddresses()
{
    constexpr auto INTERVAL = std::chrono::seconds(1);
    ftp::NetworkState network = ftp::GetNetworkStatus().state;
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
std::string CurrentAddress()
{
    ftp::NetworkState network = ftp::GetNetworkStatus().state;
    if (network != ftp::NetworkState::RUNNING && network != ftp::NetworkState::SERVER_FAILED)
        return "";
    return xodk::network::FormatAddress(NetworkAddresses().address);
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
    float x = CARD_X + CardWidth() + 12;
    return Rect{x, TABS_Y, state.width - CARD_X - x, PANEL_BOTTOM - TABS_Y};
}

// The panel under the tabs, which each tab fills (as DrawTabs lays it out).
Rect TabPanel()
{
    Rect area = TabsArea();
    return Rect{area.x, area.y + ui::TAB_HEIGHT, area.w, area.h - ui::TAB_HEIGHT};
}

void DrawTransfer(float x, float *y, float width, const char *label, const TransferView &transfer)
{
    std::string speed = FormatBytes(transfer.bytesPerSecond) + "/S";
    ui::DrawText(x, *y, label, LIGHT_GREEN);
    ui::DrawText(x + width - ui::MeasureText(speed), *y, speed, TEXT);
    *y += 12;
    float fraction = transfer.total > 0 ? static_cast<float>(std::clamp(static_cast<double>(transfer.done) / static_cast<double>(transfer.total), 0.0, 1.0))
                                        : 0.0f;
    ui::DrawProgressBar(Rect{x, *y, width, 8}, fraction);
    *y += 12;
    std::string name = transfer.running > 1 ? transfer.name + " +" + std::to_string(transfer.running - 1) : transfer.name;
    std::string left = transfer.total > 0 && transfer.bytesPerSecond > 0
                           ? FormatDuration(static_cast<double>(transfer.total - transfer.done) / transfer.bytesPerSecond)
                           : "";
    size_t room = static_cast<size_t>((width - ui::MeasureText(left) - 8) / 8);
    ui::DrawText(x, *y, ui::ShortenText(name, room), DIM_TEXT);
    ui::DrawText(x + width - ui::MeasureText(left), *y, left, DIM_TEXT);
    *y += 16;
}

// The console card's two statuses from the live state: the FTP server (green: working; amber: waiting; red: an error,
// with its reason, as the network retries) and the debugger (its address on the LAN and its serial port, and whether gdb
// is attached and over which; greyed out when disabled).
void MakeCard(const console_status::ConsoleStatus &console, Lamp &ftpLamp, std::vector<ui::StatusLine> &ftpLines, std::string &debuggerName,
              Lamp &debuggerLamp, std::vector<ui::StatusLine> &debuggerLines)
{
    ftp::NetworkStatus network = ftp::GetNetworkStatus();
    bool up = network.state == ftp::NetworkState::RUNNING || network.state == ftp::NetworkState::SERVER_FAILED;
    bool linkUp = !IsCableOut();
    size_t clients = GetClients().size();
    ftpLamp = Lamp::WAITING;
    ftpLines.clear();
    if (up)
        ftpLines.push_back(ui::StatusLine{"IP: " + CurrentAddress(), TEXT});
    if (up && !linkUp) {
        ftpLamp = Lamp::FAILED;
        ftpLines.push_back(ui::StatusLine{"NO CABLE", RED});
    } else if (network.state == ftp::NetworkState::SERVER_FAILED) {
        ftpLamp = Lamp::FAILED;
        ftpLines.push_back(ui::StatusLine{network.detail, RED});
    } else if (up) {
        ftpLamp = Lamp::ON;
        std::string clientText = clients == 0 ? "NO CLIENTS" : std::to_string(clients) + (clients == 1 ? " CLIENT" : " CLIENTS");
        ftpLines.push_back(ui::StatusLine{"PORT 21  " + clientText, clients == 0 ? DIM_TEXT : LIGHT_GREEN});
    } else if (network.state == ftp::NetworkState::STOPPED) {
        ftpLamp = Lamp::OFF;
        ftpLines.push_back(ui::StatusLine{"STOPPED", DIM_TEXT});
    } else if (IsCableOut()) {
        ftpLamp = Lamp::FAILED;
        ftpLines.push_back(ui::StatusLine{"NO CABLE, RETRYING", RED});
    } else if (!network.detail.empty()) {
        ftpLamp = Lamp::FAILED;
        ftpLines.push_back(ui::StatusLine{network.detail + ", RETRYING", RED});
    } else {
        ftpLines.push_back(ui::StatusLine{network.manualAddress ? "APPLYING STATIC ADDRESS" : "WAITING FOR DHCP", AMBER});
    }

    // The debugger's lines: white address while it has one, green serial while gdb is attached over it.
    const console_status::Debugger &debugger = console.debugger;
    debugger_line::Transports transports = debugger_line::DescribeTransports(DebuggerFacts(debugger, true));
    bool cableOut = IsCableOut();
    // The serial port is connected while a PC talks on it (VS Code's serial bridge, gdb); with the serial transport on but
    // nothing talking, not connected.
    bool serialInUse = transports.serialHost;
    debuggerName = "DEBUGGER";
    debuggerLines = {
        ui::StatusLine{"IP: " + (cableOut ? std::string("NO CABLE") : transports.address.empty() ? std::string("NOT CONNECTED") : transports.address),
                       cableOut || transports.address.empty() ? DIM_TEXT : TEXT},
        ui::StatusLine{std::string("SERIAL: ") + (serialInUse ? "CONNECTED" : transports.serial ? "NOT CONNECTED" : "OFF"),
                       serialInUse ? LIGHT_GREEN : DIM_TEXT},
    };
    switch (debugger.state) {
    case console_status::DebuggerState::NONE:
        debuggerLamp = Lamp::OFF;
        debuggerLines = {ui::StatusLine{"NOT INSTALLED", DIM_TEXT}};
        break;
    case console_status::DebuggerState::DISABLED:
        debuggerName = "DEBUGGER (DISABLED)";
        debuggerLamp = Lamp::OFF;
        debuggerLines.clear();
        break;
    case console_status::DebuggerState::FAILED:
        debuggerLamp = Lamp::FAILED;
        debuggerLines = {ui::StatusLine{"FAILED TO LOAD", RED}};
        break;
    case console_status::DebuggerState::INSTALLED:
        debuggerLines.push_back(ui::StatusLine{"INSTALLED", LIGHT_GREEN});
        debuggerLamp = Lamp::ON;
        break;
    case console_status::DebuggerState::WAITING:
        debuggerLines.push_back(ui::StatusLine{"GDB NOT ATTACHED", DIM_TEXT});
        debuggerLamp = Lamp::WAITING;
        break;
    case console_status::DebuggerState::CONNECTED:
        debuggerLines.push_back(
            ui::StatusLine{transports.attachedOver.empty() ? "GDB ATTACHED" : "GDB ATTACHED: " + transports.attachedOver, LIGHT_GREEN});
        debuggerLamp = Lamp::ON;
        break;
    }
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
    ui::Panel panel = ui::DrawPanel(Rect{CARD_X, CARD_Y, width, CARD_H});
    ui::DrawPanelHeading(panel, "CONSOLE");

    // The card's lines, made again a few times a second (RefreshClock) and drawn from these in between.
    struct Card {
        Lamp ftpLamp = Lamp::WAITING;
        std::vector<ui::StatusLine> ftpLines;
        std::string debuggerName;
        Lamp debuggerLamp = Lamp::OFF;
        std::vector<ui::StatusLine> debuggerLines;
        std::string kernel;
        std::string mac;
        std::vector<std::string> driveSpaces;
    };
    static Card card;
    static RefreshClock clock;
    if (clock.Due()) {
        MakeCard(console, card.ftpLamp, card.ftpLines, card.debuggerName, card.debuggerLamp, card.debuggerLines);
        card.kernel = ui::ShortenText("KERNEL " + console.kernel, static_cast<size_t>(panel.width / 8));
        card.mac = "MAC " + FormatMac(NetworkAddresses().macAddress);
        card.driveSpaces.clear();
        for (const console_status::DriveSpace &drive : console.drives)
            card.driveSpaces.push_back(FormatBytes(static_cast<double>(drive.freeBytes)) + " FREE");
    }
    float y = ui::DrawStatus(panel.x, panel.y, panel.width, "FTP SERVER", card.ftpLamp, card.ftpLines);
    y = ui::DrawStatus(panel.x, y, panel.width, card.debuggerName, card.debuggerLamp, card.debuggerLines);

    // Under a divider: the transfers while files move, else the kernel, the MAC address and the drives' free space.
    ui::DrawDivider(panel.x, y - 7, panel.width);
    y += 2;
    if (view.upload.running > 0 || view.download.running > 0) {
        if (view.upload.running > 0)
            DrawTransfer(panel.x, &y, panel.width, "UPLOAD", view.upload);
        if (view.download.running > 0 && y < CARD_Y + CARD_H - 36)
            DrawTransfer(panel.x, &y, panel.width, "DOWNLOAD", view.download);
        return;
    }
    ui::DrawText(panel.x, y, card.kernel, DIM_TEXT);
    y += 12;
    ui::DrawText(panel.x, y, card.mac, DIM_TEXT);
    y += 18;
    for (size_t index = 0; index < console.drives.size() && index < card.driveSpaces.size(); index++) {
        const console_status::DriveSpace &drive = console.drives[index];
        if (y > CARD_Y + CARD_H - 16)
            break;
        const std::string &space = card.driveSpaces[index];
        ui::DrawText(panel.x, y, std::string_view(&drive.letter, 1), TEXT);
        float barX = panel.x + 14;
        float barWidth = panel.width - 14 - ui::MeasureText(space) - 8;
        double used = drive.totalBytes > 0 ? 1.0 - static_cast<double>(drive.freeBytes) / static_cast<double>(drive.totalBytes) : 0;
        ui::DrawProgressBar(Rect{barX, y, barWidth, 7}, static_cast<float>(used), used > 0.9);
        ui::DrawText(panel.x + panel.width - ui::MeasureText(space), y, space, DIM_TEXT);
        y += 13;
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

// A node of the title folders' tree as the tree widget draws it: title folders and subfolders by their names in small
// capitals, titles' folders as titles (larger), XBEs by their file names with their certificate's name after them; at
// the right a title folder's count, a development build's size and deploy time.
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
            tree.info = FormatBytes(static_cast<double>(title.bytes)) + "  " + FormatDeployTime(title.deployed);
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
// settings change, and once a minute (a deploy time shows the time of day, or the date once the day has passed, and the
// clock may be set after the start): a steady frame builds no strings.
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
    if (tree.made && tree.treeRevision == view.treeRevision && tree.settingsRevision == settingsRevision && tree.minute == minute)
        return tree;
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
    ui::DrawTree(Rect{panel.x + 14, panel.y + 8, panel.w - 19, panel.h - 16}, tree.rows, static_cast<int>(FindSelectedNode(view, tree.nodes)),
                 state.titles);
}

// The question before a build is deleted, or why it cannot be.
void DrawDeleteConfirmation(const View &view)
{
    if (view.deleteTitle < 0 || view.deleteTitle >= static_cast<int>(view.titleList.titles.size()))
        return;
    const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(view.deleteTitle)];
    ui::Dialog dialog;
    dialog.kind = ui::DialogKind::WARNING;
    dialog.title = "DELETE " + ui::UpperCase(title.folder) + "?";
    dialog.detail = FormatBytes(static_cast<double>(title.bytes)) + "  " + ui::UpperCase(title.parent + "\\" + title.folder);
    dialog.alert = view.deleteRefusal.empty() ? "THIS CANNOT BE UNDONE." : view.deleteRefusal;
    dialog.canConfirm = view.deleteRefusal.empty();
    ui::DrawDialog(TabPanel(), dialog);
}

// A question over the tab (EXIT's actions ask first): A YES and B NO; or a notice (why settings were not saved) with A
// OK; or a wait (reading the disc) with PLEASE WAIT.
void DrawQuestion(const View &view)
{
    ui::Dialog dialog;
    dialog.kind = view.questionIsWait ? ui::DialogKind::WAIT : view.questionIsNotice ? ui::DialogKind::NOTICE : ui::DialogKind::QUESTION;
    dialog.title = ui::UpperCase(view.question);
    dialog.detail = ui::UpperCase(view.questionDetail);
    dialog.body = "PLEASE WAIT";
    ui::DrawDialog(TabPanel(), dialog);
}

// --- The subtitle, the tabs and the legend

// Under the logo, two lines: the console's own address, which FTP and titles use ("FTP: A.B.C.D"), and the debugger's,
// which has a network card address of its own ("DEBUGGER: oxos-gdb.local / A.B.C.D", or why there is none). Until the console
// has an address, what its network is doing instead, flashing amber.
void DrawSubtitle(const console_status::ConsoleStatus &console, float t)
{
    float appear = ui::SmoothStep((t - 0.2f) / 0.5f);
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
        std::string address = CurrentAddress();
        ftp::NetworkStatus network = ftp::GetNetworkStatus();
        const console_status::Debugger &debugger = console.debugger;
        shown.noAddress = address.empty();
        shown.failed = address.empty() && (!network.detail.empty() || IsCableOut());
        shown.manualAddress = network.manualAddress;
        shown.loaded = debugger.state == console_status::DebuggerState::WAITING || debugger.state == console_status::DebuggerState::CONNECTED
                       || debugger.state == console_status::DebuggerState::INSTALLED;
        shown.lines[0] = "FTP: " + (!shown.failed ? address : IsCableOut() ? std::string("NO CABLE") : network.detail);
        shown.lines[1] = debugger_line::Describe(DebuggerFacts(debugger, shown.loaded));
    }
    // No address: why, steady, when a start failed (it goes on retrying), else what it waits for, flashing.
    bool failed = shown.failed;
    bool loaded = shown.loaded;
    if (shown.noAddress && !failed) {
        float blink = 0.55f + 0.45f * std::sin(t * 5);
        const char *text = shown.manualAddress ? "APPLYING STATIC ADDRESS..." : "WAITING FOR DHCP...";
        ui::DrawGlowingText((state.width - ui::MeasureText(text, 2)) / 2, LOGO_HEIGHT + 6, text, ui::FadeColour(AMBER, appear * blink),
                            ui::FadeColour(AMBER, 0.12f * appear * blink), 2);
        return;
    }
    constexpr float SCALE = 1.5f;
    float y = LOGO_HEIGHT + 3;
    for (const std::string &line : shown.lines) {
        bool first = &line == &shown.lines[0];
        Colour colour = first && failed ? AMBER : loaded || first ? PALE_GREEN : DIM_TEXT;
        ui::DrawGlowingText((state.width - ui::MeasureText(line, SCALE)) / 2, y, line, ui::FadeColour(colour, appear), ui::FadeColour(GREEN, 0.12f * appear),
                            SCALE);
        y += 14;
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

ui::Hint MakeHint(Button button, const std::string &label)
{
    return ui::Hint{ui::GamepadGlyph(button), label};
}

ui::Hint MakeHint(const std::string &buttons, const std::string &label)
{
    return ui::Hint{ui::PillGlyph(buttons), label};
}

// The legend: the triggers switch tabs, A selects, BACK reboots; while an address is edited, how to edit it. The dash's
// version at the right, under the tabs' panel.
void DrawLegend(const View &view)
{
    static const std::string version = std::string("XODK DASH ") + VERSION;
    Rect area = TabsArea();
    ui::DrawText(area.x + area.w - ui::MeasureText(version), HINTS_Y + 5, version, ui::FadeColour(GREEN, 0.6f));
    // The hints in a list kept between frames: it allocates nothing once grown.
    static std::vector<ui::Hint> hints;
    hints.clear();
    if (view.tab == Tab::ADDRESS && view.address.editing) {
        ui::GetKeyboardHints(view.address.keyboard, hints);
        hints.push_back(MakeHint("LT RT", "CARET"));
    } else if (!view.question.empty() && view.questionIsWait) {
        return;
    } else if (!view.question.empty() && view.questionIsNotice) {
        hints = {MakeHint(Button::A, "OK")};
    } else if (!view.question.empty()) {
        hints = {MakeHint(Button::A, "YES"), MakeHint(Button::B, "NO")};
    } else if (view.tab == Tab::TITLES && view.confirmingDelete) {
        if (view.deleteRefusal.empty())
            hints.push_back(MakeHint(Button::A, "YES"));
        hints.push_back(MakeHint(Button::B, "NO"));
    } else {
        hints.push_back(MakeHint("LT RT", "TABS"));
        if (view.tab == Tab::TITLES) {
            const std::vector<TitleNode> &nodes = CurrentTitleTree(view).nodes;
            if (!nodes.empty()) {
                const TitleNode &node = nodes[FindSelectedNode(view, nodes)];
                hints.push_back(MakeHint(Button::A, node.kind == TitleNodeKind::XBE ? "LAUNCH" : node.open ? "CLOSE" : "OPEN"));
                if (node.deploy && (node.kind == TitleNodeKind::FOLDER || node.kind == TitleNodeKind::XBE))
                    hints.push_back(MakeHint(Button::B, "DELETE"));
            }
        } else {
            hints.push_back(MakeHint(Button::A, "SELECT"));
        }
        if (view.titleDisc)
            hints.push_back(MakeHint(Button::START, "LAUNCH DISC"));
        hints.push_back(MakeHint(Button::BACK, "REBOOT"));
    }
    ui::DrawHints(30, HINTS_Y, hints);
}

// --- The IP ADDRESS tab

constexpr const char *ADDRESS_LABELS[] = {"ADDRESS", "MASK", "GATEWAY", "DNS 1", "DNS 2"};

// An address with three digits in every octet, as the editor shows it: "192.000.002.010".
std::string FormatPaddedAddress(const xodk::network::Ipv4Address &address)
{
    char text[20];
    std::snprintf(text, sizeof(text), "%03u.%03u.%03u.%03u", address.octets[0], address.octets[1], address.octets[2], address.octets[3]);
    return text;
}

// An address in the editor's padded form.
void DrawAddressValue(const xodk::network::Ipv4Address &address, float x, float y, bool manual, bool selected)
{
    ui::DrawText(x, y + 4, FormatPaddedAddress(address), manual ? (selected ? PALE_GREEN : TEXT) : DIM_TEXT, 2);
}

// The address being typed: its text box in place of the value.
void DrawAddressBox(const AddressEditor &editor, float x, float y)
{
    ui::DrawTextBox(Rect{x, y + 1, ui::MeasureText("000.000.000.000") + 24, ROW_H - 2}, editor.box, true);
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

// One labelled row of the tab; the selected one carries the bar.
void DrawAddressRow(const AddressEditor &editor, int row, float x, float y, float width)
{
    bool selected = editor.row == row;
    if (row == BUTTONS_ROW) {
        DrawButtonRow(x, y + 2, width, "RESTART NETWORK", IsChanged(editor), selected ? editor.column : -1);
        return;
    }
    if (selected && !editor.editing)
        ui::DrawSelectionBar(Rect{x, y, width, ROW_H});
    float valueX = x + 80;
    Colour labelColour = selected ? PALE_GREEN : DIM_TEXT;
    if (row == MODE_ROW || row == DEBUGGER_MODE_ROW) {
        bool manual = row == MODE_ROW ? editor.values.manual : editor.debugger.manual;
        ui::DrawText(x + 12, y + 9, "MODE", labelColour);
        ui::DrawChoices(valueX, y, {"DHCP", "STATIC"}, manual ? SECOND_COLUMN : FIRST_COLUMN, selected ? editor.column : -1);
        return;
    }
    if (row == DEBUGGER_ADDRESS_ROW) {
        ui::DrawText(x + 12, y + 9, "ADDRESS", labelColour);
        if (selected && editor.editing)
            DrawAddressBox(editor, valueX, y);
        else
            DrawAddressValue(editor.debugger.address, valueX, y, editor.debugger.manual, selected);
        return;
    }
    int index = row - FIRST_ADDRESS_ROW;
    ui::DrawText(x + 12, y + 9, ADDRESS_LABELS[index], labelColour);
    if (selected && editor.editing)
        DrawAddressBox(editor, valueX, y);
    else
        DrawAddressValue(editor.values.addresses[static_cast<size_t>(index)], valueX, y, editor.values.manual, selected);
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
    constexpr float ROW_STEP = 22;
    const AddressEditor &editor = view.address;
    float inner = panel.x + 22;
    float innerWidth = panel.w - 36;
    ui::DrawSectionHeading(inner, panel.y + 10, innerWidth, "FTP SERVER");
    float y = panel.y + 24;
    float editedY = y;
    for (int row = 0; row < ADDRESS_ROW_COUNT; row++) {
        if (!IsAddressRowShown(editor, row))
            continue;
        if (row == DEBUGGER_MODE_ROW) {
            y += 6;
            ui::DrawSectionHeading(inner, y, innerWidth, "DEBUGGER");
            y += 14;
        }
        // The buttons are taller than a row: a little room above them.
        if (row == BUTTONS_ROW)
            y += 10;
        DrawAddressRow(editor, row, inner, y, innerWidth);
        if (row == editor.row)
            editedY = y;
        y += ROW_STEP;
    }
    // The keyboard under the row being typed, or over it when it is in the panel's lower half; the toast beside it.
    if (editor.editing) {
        Rect keyboard = ui::PlaceKeyboard(editor.keyboard, Rect{panel.x + 12, 0, panel.w - 24, 0}, 0, false);
        keyboard.y = editedY < panel.y + panel.h / 2 ? editedY + ROW_H + 6 : editedY - keyboard.h - 6;
        ui::DrawKeyboard(keyboard, editor.keyboard, false);
        ui::DrawToast(editor.toast, panel.x + panel.w / 2, editedY < panel.y + panel.h / 2 ? keyboard.y + keyboard.h + 6 : keyboard.y - 30);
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


// The extensions in the kernel's order, each with its lamp, state and ON and OFF radio buttons (not for one whose file
// is missing); APPLY and RESET under them while a radio button differs from oxos_extensions.ini.
void DrawExtensionsTab(const View &view, const console_status::ConsoleStatus &console, const Rect &panel)
{
    constexpr float ROW = 36;
    constexpr float BUTTONS_H = ROW_H + 4;
    float inner = panel.x + 14;
    float innerWidth = panel.w - 30;
    size_t room = static_cast<size_t>(innerWidth / 8);
    const std::vector<extensions::Extension> &list = console.extensions;
    ui::DrawHeading(inner, panel.y + 4, innerWidth, "EXTENSIONS  " + std::to_string(list.size()));
    float top = panel.y + 6 + ui::HEADING_HEIGHT + 4;
    if (list.empty())
        return;
    bool pending = HasExtensionChanges(view, list);
    float bottom = panel.y + panel.h - 8 - (pending ? BUTTONS_H + 10 : 0);
    int count = static_cast<int>(list.size());
    int selected = std::clamp(view.extensionSelected, 0, pending ? count : count - 1);
    float radiosWidth = 2 * (12 + 5 + 14) + ui::MeasureText("ON") + ui::MeasureText("OFF");
    float radiosX = inner + innerWidth - radiosWidth + 10;
    ui::ListView rows = ui::BeginList(Rect{inner, top, innerWidth, bottom - top}, count, ROW, selected < count ? selected : -1, state.extensions);
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(rows, index))
            continue;
        const extensions::Extension &extension = list[static_cast<size_t>(index)];
        float y = ui::ListRow(rows, index).y;
        bool rowSelected = index == selected;
        Lamp lamp = Lamp::OFF;
        std::string status = DescribeExtension(extension, console.extensionsReported, &lamp);
        ui::DrawLamp(inner + 16, y + 9, lamp);
        std::string version = extension.version.empty() ? "" : "V" + ui::UpperCase(extension.version);
        float versionRoom = version.empty() ? 0 : ui::MeasureText(version) + 8;
        float nameRoom = radiosX - (inner + 28) - versionRoom - 8;
        std::string name = ui::ShortenText(extension.name, static_cast<size_t>(std::max(1.0f, nameRoom / 16)));
        ui::DrawText(inner + 28, y + 2, name, lamp == Lamp::OFF ? DIM_TEXT : TEXT, 2);
        if (!version.empty())
            ui::DrawText(inner + 28 + ui::MeasureText(name, 2) + 8, y + 8, version, DIM_TEXT);
        bool usable = extensions::CanSwitch(extension);
        bool on = IsWantedOn(view, extension);
        int highlighted = rowSelected && usable ? view.extensionColumn : -1;
        float x = ui::DrawRadio(radiosX, y + 4, "ON", on, highlighted == FIRST_COLUMN, usable, true);
        ui::DrawRadio(x, y + 4, "OFF", !on, highlighted == SECOND_COLUMN, usable, false);
        std::string detail = status;
        std::string bits = DescribeOwnBits(extension);
        if (!bits.empty())
            detail += "  " + bits;
        if ((extension.state & extensions::LOADED) != 0 && extension.imageSize != 0) {
            char where[40];
            std::snprintf(where, sizeof(where), "  AT %08lX, %lu KB", static_cast<unsigned long>(extension.base),
                          static_cast<unsigned long>((extension.imageSize + 1023) / 1024));
            detail += where;
        }
        ui::DrawText(inner + 28, y + 21, ui::ShortenText(detail, room - 4), ui::GetLampTextColour(lamp));
    }
    ui::EndList(rows);
    if (pending)
        DrawButtonRow(inner + 8, bottom + 6, innerWidth - 8, "", true, selected == count ? view.extensionColumn : -1);
}

// --- The ACTIVITY LOG and EXIT tabs

void DrawLogTab(const View &view, const Rect &panel)
{
    std::string heading = "ACTIVITY  " + std::to_string(GetLogLineCount()) + " LINES";
    if (view.logScroll > 0)
        heading += "  (" + std::to_string(view.logScroll) + " BACK)";
    ui::DrawHeading(panel.x + 12, panel.y + 4, panel.w - 24, heading);
    float lineHeight = 11;
    float top = panel.y + 30;
    state.logLinesShown = static_cast<size_t>((panel.y + panel.h - 8 - top) / lineHeight);
    size_t room = static_cast<size_t>((panel.w - 24 - 72) / 8);
    float y = top;
    for (const LogLine &line : GetLogLines(state.logLinesShown, view.logScroll)) {
        ui::DrawText(panel.x + 12, y, line.time, ui::FadeColour(GREEN, 0.6f));
        ui::DrawText(panel.x + 12 + 72, y, ui::ShortenText(line.text, room), ColourOf(line.kind));
        y += lineHeight;
    }
}

// The EXIT tab's buttons as a menu, the selected one lit with a sweeping shine.
void DrawExitTab(const View &view, const Rect &panel)
{
    std::vector<std::string> labels;
    for (ExitAction action : ListExitActions(view))
        labels.push_back(ExitActionName(action));
    ui::MenuState menu{view.exitSelected};
    ui::DrawMenu(Rect{panel.x, panel.y + 10, panel.w, panel.h - 20}, labels, menu, 36);
}

// A launch: the screen flashes, says what starts, and fades to black, leaving the line on black as the last frame the
// title starts from (or plays its transition from).
void DrawStarting(const View &view, float t)
{
    float since = t - state.launchingSince;
    Colour flashTop = ui::FadeColour(PALE_GREEN, std::max(0.0f, 0.6f - since * 3));
    Colour flashBottom = ui::FadeColour(GREEN, std::max(0.0f, 0.4f - since * 2));
    ui::FillDown(Rect{0, 0, state.width, HEIGHT}, flashTop, flashBottom, Blend::ADD);
    float dark = ui::SmoothStep(since / 0.7f);
    ui::FillDown(Rect{0, 0, state.width, HEIGHT}, ui::MakeColour(0, dark), ui::MakeColour(0, dark));
    std::string text = ui::UpperCase(view.message);
    float scale = ui::MeasureText(text, 2) > state.width - 40 ? 1 : 2;
    ui::DrawText((state.width - ui::MeasureText(text, scale)) / 2, HEIGHT / 2 - 8, text, ui::FadeColour(LIGHT_GREEN, ui::SmoothStep(since / 0.2f)), scale);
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
    MakeLogo(canvas::GetOutputHeight());
    Log(LogKind::INFO, "screen: %d x %d", canvas::GetOutputWidth(), canvas::GetOutputHeight());
    return true;
}

void Close()
{
    canvas::DestroyTexture(state.logo);
    state.logo = nullptr;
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
        console = console_status::Get();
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
