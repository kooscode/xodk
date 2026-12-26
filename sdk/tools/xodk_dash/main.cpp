// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK Dash: the debug dashboard of an OXOS development console. Its services: the titles in the title folders
// (xodk_dash.ini), the development builds XODK's deploy tool puts in the deploy folder newest first, started with the
// pad; the console's drives over FTP (any client, any login), with SITE LAUNCH for deploy tools and SITE TITLES for
// their lists; the console's network settings, edited with the pad; the network, the debugger, the kernel, the free
// space, the transfers and the activity on screen; and the discovery answer deploy tools find the console by (UDP 2161).
// OXOS installs it as C:\OXOS\apps\xodk_dash.xbe; it also runs as a plain title on stock kernels.
//
// The main thread owns the screen and the controllers and starts titles (ftp_server.cpp asks it to); the FTP server
// runs on threads of its own. A launch stops the server and the network, the screen (with it the GPU) and the USB host
// first, so the next title finds the network card, the GPU and the USB controllers stopped.
//
// Pad: LT and RT switch tabs (TITLES, IP ADDRESS, EXTENSIONS, ACTIVITY LOG, EXIT); the D-pad moves within a tab (held
// up or down, it repeats; left and right pick between two choices or buttons); A selects (on IP ADDRESS and EXTENSIONS
// it picks the highlighted choice, and APPLY saves the changes: on EXTENSIONS the dash then starts again so the kernel
// loads or leaves the extensions); B deletes the selected development build (after asking: A yes, B no) and cancels an
// address being edited; BACK reboots the console at once.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include <sys/stat.h>
#include <thread>
#include <xodk.hpp>
#include "activity.hpp"
#include "address_settings.hpp"
#include "console_status.hpp"
#include "dash_settings.hpp"
#include "file_system.hpp"
#include "ftp_server.hpp"
#include "screen.hpp"
#include "extension_settings.hpp"
#include "titles.hpp"

using namespace dash;

namespace {

constexpr uint64_t SPEED_INTERVAL_MS = 1000;
constexpr int ROWS_PER_JUMP = 5;
constexpr uint64_t STARTING_ANIMATION_MS = 700;
constexpr uint64_t RESCAN_DELAY_MS = 1500;
constexpr uint64_t BUSY_FRAME_MS = 100;

namespace gamepad = xodk::input::gamepad;
namespace ui = xodk::ui;
using gamepad::Button;

// Milliseconds since the dash started.
uint64_t Ticks()
{
    static const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}

// What a failed launch leaves in the launch data when the dash starts itself again, so it can say what failed.
constexpr char FAILED_LAUNCH_MARK[16] = "XODK Dash!";

struct FailedLaunchNote {
    char mark[sizeof(FAILED_LAUNCH_MARK)];
    char path[260];
};
static_assert(sizeof(FailedLaunchNote) <= xodk::title::LAUNCH_DATA_BYTES);

// --- Starting titles

// Stops what the dash runs (the FTP server and the network, the screen and the GPU, the USB host), so the next title
// starts on stopped hardware.
void StopEverything()
{
    ftp::Stop();
    screen::Close();
    gamepad::Stop();
}

// Plays the starting animation for name and stops the FTP server and the pads, before a launch. The screen stays up:
// the GPU's shutdown at the reboot leaves its last frame on screen for the title, to start from or play a transition
// from (video::TakePreviousTitleFrame).
void PrepareLaunch(screen::View &view, const std::string &path, const std::string &name)
{
    view.launching = true;
    view.message = "Starting " + name;
    for (uint64_t start = Ticks(); Ticks() - start < STARTING_ANIMATION_MS;)
        screen::Draw(view);
    Log(LogKind::INFO, "starting %s", path.c_str());
    ftp::Stop();
    gamepad::Stop();
}

// Starts the title at path, with a way back to the dash when returnHere (ReturnToCaller). When the title cannot start,
// the dash starts itself again with a note saying so (or, after a format, reboots).
[[noreturn]] void Launch(screen::View &view, const std::string &path, const std::string &name, bool rebootOnFailure, bool returnHere = false)
{
    PrepareLaunch(view, path, name);
    bool started = returnHere ? xodk::title::LaunchTitleAndReturn(path.c_str(), nullptr) : xodk::title::LaunchTitle(path.c_str(), nullptr);
    if (started || rebootOnFailure)
        xodk::title::Reboot();
    std::array<uint8_t, xodk::title::LAUNCH_DATA_BYTES> data{};
    FailedLaunchNote note{};
    std::memcpy(note.mark, FAILED_LAUNCH_MARK, sizeof(FAILED_LAUNCH_MARK));
    std::snprintf(note.path, sizeof(note.path), "%s", path.c_str());
    std::memcpy(data.data(), &note, sizeof(note));
    char self[260];
    if (xodk::title::GetImagePath(self, sizeof(self)))
        static_cast<void>(xodk::title::LaunchTitle(self, data.data()));
    xodk::title::Reboot();
}

// Starts the dash again (a quick reboot): the kernel loads the extensions oxos_extensions.ini turns on before each title,
// and extensions read their settings as they load, so a change to either takes effect this way. Reboots when the dash
// cannot find its own XBE.
[[noreturn]] void RestartDash(screen::View &view, const char *why)
{
    Log(LogKind::INFO, "starting XODK Dash again: %s", why);
    char self[260];
    if (!xodk::title::GetImagePath(self, sizeof(self))) {
        StopEverything();
        xodk::title::Reboot();
    }
    Launch(view, self, "XODK Dash", true);
}

[[noreturn]] void GoToDashboard()
{
    Log(LogKind::INFO, "going to the dashboard");
    StopEverything();
    xodk::title::LaunchDashboard(xodk::title::DashboardPage::MAIN);
}

// Logs the launch that failed before this start, when the dash started itself again after it.
void ReportFailedLaunch()
{
    const uint8_t *data = nullptr;
    if (xodk::title::GetLaunchData(&data) != xodk::title::LaunchKind::BY_TITLE || data == nullptr)
        return;
    FailedLaunchNote note{};
    std::memcpy(&note, data, sizeof(note));
    if (std::memcmp(note.mark, FAILED_LAUNCH_MARK, sizeof(FAILED_LAUNCH_MARK)) != 0)
        return;
    note.path[sizeof(note.path) - 1] = '\0';
    Log(LogKind::FAILURE, "launch FAILED: %s", note.path);
}

// Carries out what a client asked for.
void CarryOut(screen::View &view, const Request &request)
{
    if (request.kind == RequestKind::DASHBOARD)
        GoToDashboard();
    std::optional<titles::InstalledTitle> title = titles::DescribeTitle(request.path, false);
    Launch(view, request.path, title ? title->name : request.path, request.rebootOnFailure);
}

// --- The pad

// Asks question (with detail under it in small text, when given) over the tab until A (yes, true) or B (no) is pressed;
// meanwhile the screen goes on drawing.
bool Confirm(screen::View &view, const std::string &question, const std::string &detail = {})
{
    view.question = question;
    view.questionDetail = detail;
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (!event.pressed || (event.button != Button::A && event.button != Button::B))
                continue;
            view.question.clear();
            view.questionDetail.clear();
            return event.button == Button::A;
        }
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// Shows text (with detail under it) over the tab until A or B closes it.
void Notify(screen::View &view, const std::string &text, const std::string &detail = {})
{
    view.questionIsNotice = true;
    static_cast<void>(Confirm(view, text, detail));
    view.questionIsNotice = false;
}

// The index of the selected node in nodes, 0 when it is not there.
size_t FindSelectedNode(const screen::View &view, const std::vector<screen::TitleNode> &nodes)
{
    for (size_t index = 0; index < nodes.size(); index++) {
        if (nodes[index].key == view.selectedNode)
            return index;
    }
    return 0;
}

// Reads the title folders (and their open subfolders) again and gives the list to the FTP server (SITE TITLES). The
// selected node stays selected where it is still there, else the folder it was in.
void RefreshTitles(screen::View &view)
{
    view.titleList = titles::FindTitles([&view](const std::string &location, const std::string &path) {
        return view.openFolders.contains(screen::TitleNodeKey(location, path));
    });
    view.treeRevision++;
    titles::Publish(view.titleList.titles);
    std::vector<screen::TitleNode> nodes = screen::ListTitleNodes(view);
    auto shown = [&nodes](const std::string &key) {
        for (const screen::TitleNode &node : nodes) {
            if (node.key == key)
                return true;
        }
        return false;
    };
    std::string key = view.selectedNode;
    while (!key.empty() && !shown(key)) {
        size_t separator = key.find_last_of("\\>");
        key = separator == std::string::npos ? "" : key.substr(0, separator);
    }
    view.selectedNode = key.empty() && !nodes.empty() ? nodes.front().key : key;
}

// A drive path ("E:\\XODK-DEV\\demo") or a kernel path through a drive ("\\??\\E:\\XODK-DEV\\demo") as the kernel path of
// its device ("\\Device\\Harddisk0\\Partition1\\XODK-DEV\\demo"), without a closing backslash; empty when a drive in it
// is not mapped.
std::string ResolveDrivePath(std::string path)
{
    // A drive's link may point at another drive's path: a few steps at most.
    for (int step = 0; step < 4; step++) {
        size_t drive = 0;
        if (path.rfind("\\??\\", 0) == 0)
            drive = 4;
        if (path.size() < drive + 2 || path[drive + 1] != ':')
            break;
        std::string target = xodk::console::storage::GetDriveTarget(path[drive]);
        if (target.empty())
            return {};
        path = target + "\\" + path.substr(drive + 2);
    }
    std::string resolved;
    for (char character : path) {
        if (character == '\0' || (character == '\\' && !resolved.empty() && resolved.back() == '\\'))
            continue;
        resolved += character;
    }
    while (!resolved.empty() && resolved.back() == '\\')
        resolved.pop_back();
    return resolved;
}

// Whether folder (a drive path) is the folder the dash itself runs from, D: (deleting it would pull the dash's own
// files from under it).
bool IsOwnFolder(const std::string &folder)
{
    std::string own = ResolveDrivePath("D:\\");
    std::string resolved = ResolveDrivePath(folder);
    return !own.empty() && resolved.size() == own.size() && strncasecmp(resolved.c_str(), own.c_str(), own.size()) == 0;
}

// B on a development build: ask first (or say why it cannot be deleted).
void AskToDelete(screen::View &view, int title)
{
    view.deleteTitle = title;
    view.confirmingDelete = true;
    const titles::InstalledTitle &build = view.titleList.titles[static_cast<size_t>(title)];
    view.deleteRefusal = IsOwnFolder(build.parent + "\\" + build.folder) ? "THE DASH RUNS FROM THIS FOLDER" : "";
}

// A in the question: deletes the build's whole folder, then reads the list again.
void DeleteSelectedBuild(screen::View &view)
{
    const titles::InstalledTitle title = view.titleList.titles[static_cast<size_t>(view.deleteTitle)];
    std::string folder = title.parent + "\\" + title.folder;
    view.confirmingDelete = false;
    std::error_code error = file_system::DeleteTree(file_system::SplitDrivePath(folder));
    if (error)
        Log(LogKind::FAILURE, "delete %s FAILED: %s", folder.c_str(), file_system::DescribeError(error).c_str());
    else
        Log(LogKind::SUCCESS, "deleted %s (%s)", folder.c_str(), title.name.c_str());
    RefreshTitles(view);
}

// Opens a folder node of the tree; a subfolder's contents are read the first time it opens.
void OpenFolder(screen::View &view, const screen::TitleNode &node)
{
    view.openFolders.insert(node.key);
    view.treeRevision++;
    if (node.kind != screen::TitleNodeKind::SUBFOLDER || titles::IsListed(view.titleList, node.location, node.path))
        return;
    for (const titles::Subfolder &subfolder : view.titleList.subfolders) {
        if (subfolder.path == node.path && subfolder.location == node.location) {
            titles::ListFolder(subfolder.path, subfolder.location, subfolder.inDeployFolder, &view.titleList);
            break;
        }
    }
    titles::Publish(view.titleList.titles);
}

void PressOnTitles(screen::View &view, Button button)
{
    if (view.confirmingDelete) {
        if (button == Button::A && view.deleteRefusal.empty())
            DeleteSelectedBuild(view);
        else if (button == Button::B)
            view.confirmingDelete = false;
        return;
    }
    // The tree: up and down move, right opens a folder (or goes into an open one), left closes it (or goes up to the
    // folder it is in), A opens or closes a folder and launches an XBE after asking, B deletes a development build.
    std::vector<screen::TitleNode> nodes = screen::ListTitleNodes(view);
    if (nodes.empty())
        return;
    size_t index = FindSelectedNode(view, nodes);
    const screen::TitleNode node = nodes[index];
    bool folder = node.kind != screen::TitleNodeKind::XBE;
    if (button == Button::DPAD_UP) {
        index = index > 0 ? index - 1 : 0;
    } else if (button == Button::DPAD_DOWN) {
        index = std::min(nodes.size() - 1, index + 1);
    } else if (button == Button::DPAD_RIGHT && folder && !node.open) {
        OpenFolder(view, node);
    } else if (button == Button::DPAD_RIGHT && folder) {
        index = index + 1 < nodes.size() && nodes[index + 1].depth > node.depth ? index + 1 : index;
    } else if (button == Button::DPAD_LEFT && folder && node.open) {
        view.openFolders.erase(node.key);
        view.treeRevision++;
    } else if (button == Button::DPAD_LEFT) {
        while (index > 0 && nodes[index].depth >= node.depth)
            index--;
    } else if (button == Button::A && folder) {
        if (node.open) {
            view.openFolders.erase(node.key);
            view.treeRevision++;
        } else {
            OpenFolder(view, node);
        }
    } else if (button == Button::A) {
        // A copy: the list may be read again while the question is up.
        const titles::InstalledTitle title = view.titleList.titles[static_cast<size_t>(node.title)];
        if (Confirm(view, "Launch " + title.name + "?", title.path))
            Launch(view, title.path, title.name, false);
    } else if (button == Button::B && node.deploy && (node.kind == screen::TitleNodeKind::FOLDER || node.kind == screen::TitleNodeKind::XBE)) {
        // Only development builds are deleted here: a title in another title folder is the user's own.
        AskToDelete(view, node.title);
    }
    view.selectedNode = nodes[index].key;
}

// What APPLY asks before XODK Dash starts again (the debugger and the kernel's extensions take new settings at a launch).
constexpr const char *RESTART_QUESTION = "Restart XODK Dash?";
constexpr const char *RESTART_DETAIL = "XODK Dash needs to restart to apply new settings.";

// APPLY: saves what changed: the console's settings (then the network starts again with them) and the debugger's
// (offering to start the dash again so the debugger takes them). A problem is shown and nothing more is saved.
void Apply(screen::View &view)
{
    screen::AddressEditor &editor = view.address;
    const auto &addresses = editor.values.addresses;
    bool consoleChanged = editor.values != editor.saved;
    bool debuggerChanged = editor.debugger != editor.savedDebugger;
    std::string problem;
    if (debuggerChanged && editor.debugger.manual && editor.values.manual && editor.debugger.address == addresses[0])
        problem = "The debugger needs an address of its own.";
    if (problem.empty() && consoleChanged)
        problem = address_settings::Save(editor.values);
    if (problem.empty() && debuggerChanged)
        problem = address_settings::SaveDebugger(editor.debugger);
    if (!problem.empty()) {
        Log(LogKind::FAILURE, "network settings: %s", problem.c_str());
        Notify(view, "Not saved", problem);
        return;
    }
    if (consoleChanged) {
        if (editor.values.manual)
            Log(LogKind::SUCCESS, "network settings saved: static %s, mask %s, gateway %s", xodk::network::FormatAddress(addresses[0]).c_str(),
                xodk::network::FormatAddress(addresses[1]).c_str(), xodk::network::FormatAddress(addresses[2]).c_str());
        else
            Log(LogKind::SUCCESS, "network settings saved: DHCP");
        editor.saved = editor.values;
        ftp::Restart();
    }
    editor.row = screen::BUTTONS_ROW;
    editor.column = screen::FIRST_COLUMN;
    if (!debuggerChanged)
        return;
    Log(LogKind::SUCCESS, "debugger address saved: %s",
        editor.debugger.manual ? xodk::network::FormatAddress(editor.debugger.address).c_str() : "DHCP");
    editor.savedDebugger = editor.debugger;
    if (Confirm(view, RESTART_QUESTION, RESTART_DETAIL))
        RestartDash(view, "the debugger's address changed");
}

// The address on an address row.
xodk::network::Ipv4Address &AddressOnRow(screen::AddressEditor &editor)
{
    if (editor.row == screen::DEBUGGER_ADDRESS_ROW)
        return editor.debugger.address;
    return editor.values.addresses[static_cast<size_t>(editor.row - screen::FIRST_ADDRESS_ROW)];
}

// An address row being edited: typed in its text box on the IPv4 keyboard. Enter keeps the address when it is one
// (else the box stays open and says so); B or BACK leaves it as it was.
void PressWhileEditing(screen::AddressEditor &editor, Button button)
{
    ui::KeyboardResult result = ui::PressKeyboard(editor.keyboard, editor.box, button);
    if (result == ui::KeyboardResult::CANCEL) {
        editor.editing = false;
        return;
    }
    if (result != ui::KeyboardResult::ENTER)
        return;
    std::optional<xodk::network::Ipv4Address> typed = xodk::network::ParseAddress(editor.box.text);
    if (!typed) {
        ui::ShowToast(editor.toast, "NOT AN IP ADDRESS");
        return;
    }
    AddressOnRow(editor) = *typed;
    editor.editing = false;
}

// Opens the selected address row's text box with its address, on the IPv4 keyboard.
void StartEditing(screen::AddressEditor &editor)
{
    editor.editing = true;
    editor.box = ui::TextBoxState{xodk::network::FormatAddress(AddressOnRow(editor)), 0, 15};
    editor.box.caret = editor.box.text.size();
    ui::OpenKeyboard(editor.keyboard, ui::KeyboardLayout::IPV4);
    // B leaves the entry as it leaves everything else on the dash; the keypad's DEL key deletes.
    editor.keyboard.cancelWithB = true;
}

bool IsModeRow(int row)
{
    return row == screen::MODE_ROW || row == screen::DEBUGGER_MODE_ROW;
}

// Selects row, highlighting its current mode on a mode row and the first button on the buttons row.
void SelectRow(screen::AddressEditor &editor, int row)
{
    editor.row = row;
    editor.column = screen::FIRST_COLUMN;
    bool manual = row == screen::DEBUGGER_MODE_ROW ? editor.debugger.manual : editor.values.manual;
    if (IsModeRow(row) && manual)
        editor.column = screen::SECOND_COLUMN;
}

// The next row up (step -1) or down (+1) that can be selected, or row itself at the end.
int MoveRow(const screen::AddressEditor &editor, int row, int step)
{
    for (int next = row + step; next >= 0 && next < screen::ADDRESS_ROW_COUNT; next += step) {
        if (screen::IsAddressRowSelectable(editor, next))
            return next;
    }
    return row;
}

// The buttons: APPLY or RESET while changes are pending, else RESTART NETWORK (the network starts again with the saved
// settings).
void PressOnButtons(screen::View &view)
{
    screen::AddressEditor &editor = view.address;
    if (!screen::IsChanged(editor)) {
        Log(LogKind::INFO, "restarting the network");
        ftp::Restart();
    } else if (editor.column == screen::FIRST_COLUMN) {
        Apply(view);
    } else {
        editor.values = editor.saved;
        editor.debugger = editor.savedDebugger;
        editor.column = screen::FIRST_COLUMN;
    }
}

void PressOnAddress(screen::View &view, Button button)
{
    screen::AddressEditor &editor = view.address;
    if (editor.editing) {
        PressWhileEditing(editor, button);
        return;
    }
    bool twoColumns = IsModeRow(editor.row) || (editor.row == screen::BUTTONS_ROW && screen::IsChanged(editor));
    if (button == Button::DPAD_UP) {
        SelectRow(editor, MoveRow(editor, editor.row, -1));
    } else if (button == Button::DPAD_DOWN) {
        SelectRow(editor, MoveRow(editor, editor.row, 1));
    } else if (button == Button::DPAD_LEFT && twoColumns) {
        editor.column = screen::FIRST_COLUMN;
    } else if (button == Button::DPAD_RIGHT && twoColumns) {
        editor.column = screen::SECOND_COLUMN;
    } else if (button == Button::A && IsModeRow(editor.row)) {
        bool manual = editor.column == screen::SECOND_COLUMN;
        if (editor.row == screen::DEBUGGER_MODE_ROW)
            editor.debugger.manual = manual;
        else
            editor.values.manual = manual;
    } else if (button == Button::A && editor.row == screen::BUTTONS_ROW) {
        PressOnButtons(view);
    } else if (button == Button::A) {
        StartEditing(editor);
    }
}

// Shows the IP ADDRESS tab's debugger rows while oxos_gdb is installed (moving the selection off them otherwise).
void ShowDebuggerRows(screen::AddressEditor &editor)
{
    editor.showDebugger = console_status::GetDebuggerState() != console_status::DebuggerState::NONE;
    if (!screen::IsAddressRowShown(editor, editor.row))
        SelectRow(editor, screen::BUTTONS_ROW);
}

// The IP ADDRESS tab's settings read again (unless changes are pending), with whether the debugger's rows show.
void LoadAddresses(screen::AddressEditor &editor)
{
    ShowDebuggerRows(editor);
    if (screen::IsChanged(editor))
        return;
    editor.saved = address_settings::Load();
    editor.values = editor.saved;
    editor.savedDebugger = address_settings::LoadDebugger();
    editor.debugger = editor.savedDebugger;
    if (!screen::IsAddressRowSelectable(editor, editor.row))
        SelectRow(editor, screen::MODE_ROW);
}

void ScrollLog(screen::View &view, int lines)
{
    size_t shown = screen::GetLogLinesShown();
    size_t most = GetLogLineCount() > shown ? GetLogLineCount() - shown : 0;
    if (lines > 0)
        view.logScroll = std::min(most, view.logScroll + static_cast<size_t>(lines));
    else
        view.logScroll = view.logScroll > static_cast<size_t>(-lines) ? view.logScroll - static_cast<size_t>(-lines) : 0;
}

void PressOnLog(screen::View &view, Button button)
{
    int page = static_cast<int>(std::max<size_t>(1, screen::GetLogLinesShown() - 1));
    if (button == Button::DPAD_UP)
        ScrollLog(view, 1);
    else if (button == Button::DPAD_DOWN)
        ScrollLog(view, -1);
    else if (button == Button::DPAD_LEFT)
        ScrollLog(view, page);
    else if (button == Button::DPAD_RIGHT)
        ScrollLog(view, -page);
}

// The file name alone from an extension's file: "oxos_gdb.xos" from a full path.
std::string FileNameOf(const std::string &file)
{
    size_t slash = file.find_last_of("\\/");
    return slash == std::string::npos ? file : file.substr(slash + 1);
}

// APPLY on EXTENSIONS: after asking, turns the extensions whose radio buttons changed on or off in oxos_extensions.ini,
// then starts the dash again, which is when the kernel loads or leaves them. Extensions are never loaded or unloaded while a title
// runs: their hooks bind to the title's imports as it loads.
void ApplyExtensions(screen::View &view, const std::vector<extensions::Extension> &list)
{
    if (!Confirm(view, RESTART_QUESTION, RESTART_DETAIL))
        return;
    namespace ini = xodk::runtime::files::ini;
    ini::Document settings;
    ini::Result loaded = ini::Document::LoadFile(console_status::EXTENSIONS_SETTINGS_PATH, &settings);
    if (loaded != ini::Result::SUCCESS && loaded != ini::Result::FILE_NOT_FOUND) {
        Log(LogKind::FAILURE, "extensions: %s could not be read: %s", console_status::EXTENSIONS_SETTINGS_PATH, ini::DescribeResult(loaded));
        Notify(view, "Not saved", "oxos_extensions.ini could not be read.");
        return;
    }
    for (const extensions::Extension &extension : list) {
        bool on = screen::IsWantedOn(view, extension);
        if (!extensions::CanSwitch(extension) || on == extensions::IsEnabled(extension))
            continue;
        if (!extension_settings::SetExtensionEnabled(&settings, extension.name, FileNameOf(extension.file), on))
            Log(LogKind::FAILURE, "extensions: %s cannot be named in oxos_extensions.ini", extension.name.c_str());
        else
            Log(LogKind::INFO, "%s %s", on ? "enabling" : "disabling", extension.name.c_str());
    }
    ini::Result saved = settings.SaveFile(console_status::EXTENSIONS_SETTINGS_PATH);
    if (saved != ini::Result::SUCCESS) {
        Log(LogKind::FAILURE, "extensions: %s could not be written: %s", console_status::EXTENSIONS_SETTINGS_PATH, ini::DescribeResult(saved));
        Notify(view, "Not saved", "oxos_extensions.ini could not be written.");
        return;
    }
    Log(LogKind::SUCCESS, "extensions saved");
    RestartDash(view, "the extensions changed");
}

// Selects an extension's row (or, one past the list, the buttons), highlighting its radio button that is on.
void SelectExtension(screen::View &view, const std::vector<extensions::Extension> &list, int row)
{
    view.extensionSelected = row;
    view.extensionColumn = screen::FIRST_COLUMN;
    if (row < static_cast<int>(list.size()) && !screen::IsWantedOn(view, list[static_cast<size_t>(row)]))
        view.extensionColumn = screen::SECOND_COLUMN;
}

void PressOnExtensions(screen::View &view, Button button)
{
    std::vector<extensions::Extension> list = console_status::Get().extensions;
    int count = static_cast<int>(list.size());
    if (count == 0)
        return;
    bool pending = screen::HasExtensionChanges(view, list);
    int last = pending ? count : count - 1;
    int row = std::clamp(view.extensionSelected, 0, std::max(0, last));
    bool onButtons = pending && row == count;
    bool usable = onButtons || (row < count && extensions::CanSwitch(list[static_cast<size_t>(row)]));
    if (button == Button::DPAD_UP) {
        SelectExtension(view, list, std::max(0, row - 1));
    } else if (button == Button::DPAD_DOWN) {
        SelectExtension(view, list, std::min(last, row + 1));
    } else if (button == Button::DPAD_LEFT && usable) {
        view.extensionColumn = screen::FIRST_COLUMN;
    } else if (button == Button::DPAD_RIGHT && usable) {
        view.extensionColumn = screen::SECOND_COLUMN;
    } else if (button == Button::A && onButtons && view.extensionColumn == screen::FIRST_COLUMN) {
        ApplyExtensions(view, list);
    } else if (button == Button::A && onButtons) {
        view.extensionChoices.clear();
        SelectExtension(view, list, std::min(row, count - 1));
    } else if (button == Button::A && usable) {
        view.extensionChoices[list[static_cast<size_t>(row)].name] = view.extensionColumn == screen::FIRST_COLUMN;
    }
}

void PressOnExit(screen::View &view, Button button)
{
    std::vector<screen::ExitAction> actions = screen::ListExitActions(view);
    int count = static_cast<int>(actions.size());
    if (button == Button::DPAD_UP) {
        view.exitSelected = std::max(0, view.exitSelected - 1);
    } else if (button == Button::DPAD_DOWN) {
        view.exitSelected = std::min(count - 1, view.exitSelected + 1);
    } else if (button == Button::A) {
        screen::ExitAction action = actions[static_cast<size_t>(std::clamp(view.exitSelected, 0, count - 1))];
        if (action == screen::ExitAction::BOOT_MANAGER)
            Launch(view, screen::BOOT_MANAGER_PATH, "OXOS Boot Manager", false, true);
        else if (action == screen::ExitAction::DASHBOARD && Confirm(view, "Leave for the dashboard?"))
            GoToDashboard();
        else if (action == screen::ExitAction::REBOOT && Confirm(view, "Reboot the console?"))
            xodk::title::Reboot();
        else if (action == screen::ExitAction::POWER_OFF && Confirm(view, "Switch the console off?"))
            xodk::title::PowerOff();
    }
}

// --- The disc in the drive

// What the drive holds, kept by WatchDisc.
std::atomic<xodk::title::DiscState> discState = xodk::title::DiscState::NO_DISC;

// Keeps discState, on a thread of its own (a check waits for the drive): the disc is checked at the start and again
// when the tray changes. An empty or unready drive is checked again every few seconds too, as those answers read no
// disc; a disc that failed to read is not read again until the tray changes.
void WatchDisc()
{
    constexpr auto CHECK_INTERVAL = std::chrono::seconds(2);
    uint32_t trayChanges = xodk::title::GetTrayChangeCount();
    xodk::title::DiscState last = xodk::title::CheckDisc();
    discState = last;
    Log(LogKind::INFO, "Disc: %s", xodk::title::DescribeDiscState(last));
    for (;;) {
        std::this_thread::sleep_for(CHECK_INTERVAL);
        uint32_t changes = xodk::title::GetTrayChangeCount();
        bool emptyOrUnready = last == xodk::title::DiscState::NO_DISC || last == xodk::title::DiscState::NOT_READY;
        if (changes == trayChanges && !emptyOrUnready)
            continue;
        trayChanges = changes;
        xodk::title::DiscState state = xodk::title::CheckDisc();
        if (state == last)
            continue;
        last = state;
        discState = state;
        Log(LogKind::INFO, "Disc: %s", xodk::title::DescribeDiscState(state));
    }
}

// START: checks the disc in the drive (the screen keeps drawing meanwhile) and starts its title, or shows why it cannot.
void LaunchFromDrive(screen::View &view)
{
    std::atomic<bool> done = false;
    xodk::title::DiscState state = xodk::title::DiscState::UNREADABLE;
    std::thread reader([&done, &state] {
        state = xodk::title::CheckDisc();
        done = true;
    });
    view.question = "Loading disc";
    view.questionIsWait = true;
    while (!done) {
        if (screen::IsOpen())
            screen::Draw(view);
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    reader.join();
    view.question.clear();
    view.questionIsWait = false;
    Log(state == xodk::title::DiscState::TITLE ? LogKind::INFO : LogKind::FAILURE, "START: %s", xodk::title::DescribeDiscState(state));
    switch (state) {
    case xodk::title::DiscState::TITLE:
        PrepareLaunch(view, "\\Device\\CdRom0\\default.xbe", "the disc");
        xodk::title::LaunchDisc();
    case xodk::title::DiscState::DVD_MOVIE:
    case xodk::title::DiscState::UNKNOWN_DISC:
        Notify(view, "No title on this disc");
        break;
    case xodk::title::DiscState::NO_DISC:
        Notify(view, "No disc");
        break;
    case xodk::title::DiscState::NOT_READY:
        Notify(view, "The drive is not ready");
        break;
    case xodk::title::DiscState::UNREADABLE:
        Notify(view, "The disc cannot be read");
        break;
    case xodk::title::DiscState::READ_ERROR:
        // OXOS's DVD driver shows its own notice for a read that failed after its retries.
        if (!console_status::Get().oxosKernel)
            Notify(view, "The disc cannot be read");
        break;
    }
}

void PressButton(screen::View &view, Button button)
{
    // While an address is typed, every button is the keyboard's (B or BACK cancels it, START enters it).
    if (view.tab == screen::Tab::ADDRESS && view.address.editing) {
        PressOnAddress(view, button);
        return;
    }
    if (button == Button::BACK) {
        Log(LogKind::INFO, "BACK: reboot");
        xodk::title::Reboot();
    }
    if (button == Button::START) {
        // Only while a title's disc is in the drive, as the hint says.
        if (!view.address.editing && !view.confirmingDelete && discState == xodk::title::DiscState::TITLE)
            LaunchFromDrive(view);
        return;
    }
    switch (view.tab) {
    case screen::Tab::TITLES:
        PressOnTitles(view, button);
        break;
    case screen::Tab::ADDRESS:
        PressOnAddress(view, button);
        break;
    case screen::Tab::EXTENSIONS:
        PressOnExtensions(view, button);
        break;
    case screen::Tab::LOG:
        PressOnLog(view, button);
        break;
    case screen::Tab::EXIT:
        PressOnExit(view, button);
        break;
    }
}

// The triggers switch tabs, once per pull; while an address is typed they move its caret.
void PullTrigger(screen::View &view, Button trigger)
{
    bool left = trigger == Button::LEFT_TRIGGER;
    if (view.tab == screen::Tab::ADDRESS && view.address.editing) {
        PressOnAddress(view, trigger);
        return;
    }
    if (!view.confirmingDelete) {
        int tab = (static_cast<int>(view.tab) + (left ? screen::TAB_COUNT - 1 : 1)) % screen::TAB_COUNT;
        view.tab = static_cast<screen::Tab>(tab);
        if (view.tab == screen::Tab::ADDRESS)
            LoadAddresses(view.address);
    }
}

// Whether a held direction repeats (the SDK's repeat, ui::Open): up and down in every list, and every direction on the
// keyboard while an address is typed.
bool RepeatsHere(const screen::View &view, Button button)
{
    if (view.tab == screen::Tab::ADDRESS && view.address.editing)
        return true;
    return button == Button::DPAD_UP || button == Button::DPAD_DOWN;
}

// --- Transfer speeds

// One direction's speed from the bytes moved since the last sample, averaged with the seconds before so the time left
// does not jump.
struct SpeedMeter {
    uint64_t lastMoved = 0;
    double smoothed = 0;
    TransferTotals totals{};  // kept, so a sample copies the newest file's name into the same strings

    // Writes the direction's transfers as the screen shows them into view.
    void Sample(bool upload, uint64_t elapsedMs, screen::TransferView &view)
    {
        ReadTransferTotals(upload, totals);
        double perSecond = static_cast<double>(totals.movedBytes - lastMoved) * 1000.0 / static_cast<double>(std::max<uint64_t>(1, elapsedMs));
        lastMoved = totals.movedBytes;
        if (totals.running <= 0)
            smoothed = 0;
        else
            smoothed = smoothed > 0 ? (smoothed * 3 + perSecond) / 4 : perSecond;
        view.running = totals.running;
        view.bytesPerSecond = smoothed;
        view.done = totals.knownDone;
        view.total = totals.knownTotal;
        view.name.assign(totals.lastName);
    }
};

}  // namespace

int main()
{
    gamepad::Start();
    file_system::MountDrives();
    Log(LogKind::INFO, "XODK Dash %s (%s)", VERSION, GetBuildTime());
    ReportFailedLaunch();
    const settings::DashSettings dashSettings = settings::Get();
    for (const std::string &folder : dashSettings.titleFolders)
        Log(LogKind::INFO, "title folder %s%s", folder.c_str(), dashSettings.IsDeployFolder(folder) ? " (deploy target)" : "");
    console_status::Refresh();
    ftp::Start();
    if (!screen::Open())
        Log(LogKind::FAILURE, "no screen (the debug output says why)");

    screen::View view;
    // OXOS's Boot Manager is offered on the EXIT tab when the kernel is OXOS's and the Boot Manager is on C:.
    struct stat bootManager {};
    view.bootManager = console_status::Get().oxosKernel && stat(screen::BOOT_MANAGER_PATH, &bootManager) == 0;
    // The TITLES tree opens on the deploy folder, as VS Code's does.
    view.openFolders.insert(screen::TitleNodeKey(dashSettings.devFolder));
    RefreshTitles(view);
    LoadAddresses(view.address);
    std::thread(WatchDisc).detach();
    console_status::StartRefreshing();
    SpeedMeter uploads;
    SpeedMeter downloads;
    uint64_t lastSpeed = Ticks();
    uint32_t statusRevision = console_status::GetRevision();
    uint64_t filesChangedAt = 0;
    uint64_t lastFrame = 0;
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            bool trigger = event.button == Button::LEFT_TRIGGER || event.button == Button::RIGHT_TRIGGER;
            if (trigger) {
                if (event.pressed)
                    PullTrigger(view, event.button);
            } else if (event.pressed && (!event.repeat || RepeatsHere(view, event.button))) {
                PressButton(view, event.button);
            }
        }
        if (std::optional<Request> request = TakeRequest())
            CarryOut(view, *request);
        uint64_t now = Ticks();
        if (now - lastSpeed >= SPEED_INTERVAL_MS) {
            uploads.Sample(true, now - lastSpeed, view.upload);
            downloads.Sample(false, now - lastSpeed, view.download);
            lastSpeed = now;
        }
        console_status::RefreshExtensions();
        // The debugger's rows of the IP ADDRESS tab follow the console's status, read again on a thread of its own.
        if (uint32_t revision = console_status::GetRevision(); revision != statusRevision) {
            statusRevision = revision;
            ShowDebuggerRows(view.address);
        }
        // The lists are read again once a client has stopped changing files for a moment, not while files move.
        if (TakeFilesChanged())
            filesChangedAt = now;
        if (filesChangedAt != 0 && now - filesChangedAt >= RESCAN_DELAY_MS && view.upload.running == 0) {
            filesChangedAt = 0;
            RefreshTitles(view);
        }
        // While files move, ten frames a second, so the dash leaves the processor to the transfers.
        bool busy = view.upload.running > 0 || view.download.running > 0;
        if (!screen::IsOpen() || (busy && now - lastFrame < BUSY_FRAME_MS)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        lastFrame = now;
        view.titleDisc = discState == xodk::title::DiscState::TITLE;
        screen::Draw(view);
    }
}
