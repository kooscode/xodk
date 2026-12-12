// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_file_browser: the console's drives as a tree view (<xodk/ui/ui.hpp>). Each mounted drive is a top node; folders open
// and close and are read when first opened; files show their sizes, and XBEs the title name from their certificate. A
// panel at the left shows each drive's lamp and free space, and what is selected. A on an XBE asks, then launches it.
// Drawn on the canvas, read with gamepad button events; no SDL and no OpenGL.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <strings.h>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace storage = xodk::console::storage;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr ui::Rect DRIVES_PANEL{20, 20, 250, 412};
constexpr ui::Rect TREE_PANEL{282, 20, WIDTH - 302, 412};

// The drive letters the left panel always lists, mounted or not; others that are mounted are added.
constexpr const char *USUAL_DRIVES = "CDEFGXYZ";

// The drive the browser opens at the start.
constexpr char FIRST_OPEN_DRIVE = 'E';

enum class Kind : uint8_t {
    DRIVE,
    FOLDER,
    FILE,
    TITLE,    // an XBE
    MESSAGE,  // a row that says a folder is empty or could not be read
};

// A drive, folder or file of the tree. A folder's children are read when it is first opened and kept.
struct Item {
    std::string name;
    std::string path;
    Kind kind = Kind::FILE;
    uint64_t size = 0;
    std::string titleName;  // TITLE: the name in its certificate, empty when it names none
    bool failed = false;    // MESSAGE: the folder could not be read
    bool open = false;
    bool listed = false;
    std::vector<Item> children;
};

// A row of the tree as shown: the item and how deep it is.
struct Row {
    Item *item;
    int depth;
};

// A drive of the left panel.
struct Drive {
    char letter;
    bool mounted;
    std::optional<storage::DriveSpace> space;
};

enum class Dialog : uint8_t {
    NONE,
    LAUNCH,         // the question before a launch
    LAUNCH_FAILED,  // the notice after a launch that did not start
};

// What the browser shows: the drives, the tree, the selected row and the dialog.
struct Browser {
    std::vector<Drive> drives;
    std::vector<Item> roots;
    std::vector<Row> rows;
    int selected = 0;
    Dialog dialog = Dialog::NONE;
    std::string launchPath;
    std::string launchName;
    bool running = true;
    ui::ListState tree;
};

// --- Reading the drives

// A size as the tree and the panel show it: "512 B", "48 KB", "1.2 MB", "7.5 GB".
std::string FormatSize(uint64_t bytes)
{
    char text[32];
    if (bytes < 1024)
        std::snprintf(text, sizeof(text), "%u B", static_cast<unsigned>(bytes));
    else if (bytes < 1024 * 1024)
        std::snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
    else if (bytes < 1024ull * 1024 * 1024)
        std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    else
        std::snprintf(text, sizeof(text), "%.1f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    return text;
}

bool IsXBE(const std::string &name)
{
    return name.size() > 4 && strcasecmp(name.c_str() + name.size() - 4, ".xbe") == 0;
}

// Reads folder's entries into its children, once: folders first, then files, each by name.
void ListFolder(Item &folder)
{
    if (folder.listed)
        return;
    folder.listed = true;
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult result = storage::ListDirectory(folder.path.c_str(), &entries);
    if (result != storage::ListResult::SUCCESS) {
        xodk::debug::output::Print("ui_file_browser: %s: %s\n", folder.path.c_str(), storage::DescribeListResult(result));
        folder.children.push_back(Item{ui::UpperCase(storage::DescribeListResult(result)), "", Kind::MESSAGE, 0, "", true});
        return;
    }
    if (entries.empty()) {
        folder.children.push_back(Item{"EMPTY", "", Kind::MESSAGE});
        return;
    }
    std::sort(entries.begin(), entries.end(), [](const storage::DirectoryEntry &left, const storage::DirectoryEntry &right) {
        if (left.isDirectory != right.isDirectory)
            return left.isDirectory;
        return strcasecmp(left.name.c_str(), right.name.c_str()) < 0;
    });
    for (const storage::DirectoryEntry &entry : entries) {
        Item item;
        item.name = entry.name;
        item.path = folder.path.back() == '\\' ? folder.path + entry.name : folder.path + "\\" + entry.name;
        item.size = entry.size;
        if (entry.isDirectory) {
            item.kind = Kind::FOLDER;
        } else if (IsXBE(entry.name)) {
            item.kind = Kind::TITLE;
            item.titleName = xodk::title::ReadTitleName(item.path.c_str());
        }
        folder.children.push_back(item);
    }
}

// Mounts the hard disk's drives and makes a top node for each mounted drive, and the left panel's list.
void FindDrives(Browser &browser)
{
    std::string hardDisk = storage::MountHardDiskDrives();
    if (hardDisk.empty())
        xodk::debug::output::Print("ui_file_browser: no hard disk drive could be mounted\n");
    std::string mounted = storage::GetMountedDriveLetters();
    std::string letters = USUAL_DRIVES;
    for (char letter : mounted) {
        if (letters.find(letter) == std::string::npos)
            letters += letter;
    }
    std::sort(letters.begin(), letters.end());
    for (char letter : letters) {
        std::string path = std::string(1, letter) + ":\\";
        bool isMounted = mounted.find(letter) != std::string::npos;
        browser.drives.push_back(Drive{letter, isMounted, isMounted ? storage::GetDriveSpace(path.c_str()) : std::nullopt});
        if (!isMounted)
            continue;
        Item drive;
        drive.name = std::string(1, letter) + ":";
        drive.path = path;
        drive.kind = Kind::DRIVE;
        drive.size = browser.drives.back().space ? browser.drives.back().space->totalBytes : 0;
        browser.roots.push_back(drive);
    }
}

// --- The tree's rows

void AddRows(std::vector<Row> &rows, std::vector<Item> &items, int depth)
{
    for (Item &item : items) {
        rows.push_back(Row{&item, depth});
        if (item.open)
            AddRows(rows, item.children, depth + 1);
    }
}

// Lists the rows shown (a closed folder's children left out) and keeps the selection inside them.
void UpdateRows(Browser &browser)
{
    browser.rows.clear();
    AddRows(browser.rows, browser.roots, 0);
    browser.selected = std::clamp(browser.selected, 0, std::max(0, static_cast<int>(browser.rows.size()) - 1));
}

bool IsFolder(const Item &item)
{
    return item.kind == Kind::DRIVE || item.kind == Kind::FOLDER;
}

void OpenFolder(Browser &browser, Item &item, bool open)
{
    if (open)
        ListFolder(item);
    item.open = open;
    UpdateRows(browser);
}

// Opens the drive letter at the start and selects it.
void OpenFirstDrive(Browser &browser)
{
    UpdateRows(browser);
    for (int index = 0; index < static_cast<int>(browser.rows.size()); index++) {
        Item &item = *browser.rows[static_cast<size_t>(index)].item;
        if (item.name[0] == FIRST_OPEN_DRIVE) {
            browser.selected = index;
            OpenFolder(browser, item, true);
            return;
        }
    }
}

// --- Input

void Draw(Browser &browser);

// Draws a last frame without the dialog, stops the pads and starts the title; the canvas stays open, so the frame
// stays on screen for the next title. Shows a notice when the title does not start.
void Launch(Browser &browser)
{
    browser.dialog = Dialog::NONE;
    Draw(browser);
    // LaunchTitle stops the gamepads itself (an exit step) once the title will start; it returns when it will not.
    if (!xodk::title::LaunchTitle(browser.launchPath.c_str(), nullptr))
        xodk::debug::output::Print("ui_file_browser: %s did not start\n", browser.launchPath.c_str());
    browser.dialog = Dialog::LAUNCH_FAILED;
}

void PressDialog(Browser &browser, Button button)
{
    if (browser.dialog == Dialog::LAUNCH && button == Button::A)
        Launch(browser);
    else if (browser.dialog == Dialog::LAUNCH && button == Button::B)
        browser.dialog = Dialog::NONE;
    else if (browser.dialog == Dialog::LAUNCH_FAILED && button == Button::A)
        browser.dialog = Dialog::NONE;
}

void Press(Browser &browser, Button button)
{
    if (browser.dialog != Dialog::NONE) {
        PressDialog(browser, button);
        return;
    }
    if (button == Button::BACK) {
        browser.running = false;
        return;
    }
    if (browser.rows.empty())
        return;
    int last = static_cast<int>(browser.rows.size()) - 1;
    Row row = browser.rows[static_cast<size_t>(browser.selected)];
    Item &item = *row.item;
    if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP) {
        browser.selected = std::max(0, browser.selected - 1);
    } else if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN) {
        browser.selected = std::min(last, browser.selected + 1);
    } else if (button == Button::A && IsFolder(item)) {
        OpenFolder(browser, item, !item.open);
    } else if (button == Button::A && item.kind == Kind::TITLE) {
        browser.launchPath = item.path;
        browser.launchName = ui::UpperCase(item.titleName.empty() ? item.name : item.titleName);
        browser.dialog = Dialog::LAUNCH;
    } else if ((button == Button::DPAD_RIGHT || button == Button::LEFT_STICK_RIGHT) && IsFolder(item)) {
        OpenFolder(browser, item, true);
    } else if (button == Button::DPAD_LEFT || button == Button::LEFT_STICK_LEFT) {
        // Left closes an open folder, or else goes up to the folder the row is in.
        if (IsFolder(item) && item.open) {
            OpenFolder(browser, item, false);
            return;
        }
        for (int index = browser.selected - 1; index >= 0; index--) {
            if (browser.rows[static_cast<size_t>(index)].depth < row.depth) {
                browser.selected = index;
                return;
            }
        }
    }
}

// --- Drawing

std::string DescribeKind(Kind kind)
{
    switch (kind) {
    case Kind::DRIVE:
        return "DRIVE";
    case Kind::FOLDER:
        return "FOLDER";
    case Kind::TITLE:
        return "TITLE";
    default:
        return "FILE";
    }
}

// The left panel: each drive's lamp and a meter of its used space with the free space after it, then what is selected.
void DrawDrivesPanel(const Browser &browser)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(DRIVES_PANEL);
    ui::DrawPanelHeading(panel, "DRIVES");
    for (const Drive &drive : browser.drives) {
        ui::DrawLamp(panel.x + 5, panel.y + 4, drive.mounted ? ui::Lamp::ON : ui::Lamp::OFF);
        ui::DrawText(panel.x + 16, panel.y, std::string(1, drive.letter) + ":", drive.mounted ? theme.text : theme.dimText);
        if (drive.space && drive.space->totalBytes > 0) {
            float used = 1.0f - static_cast<float>(drive.space->freeBytes) / static_cast<float>(drive.space->totalBytes);
            ui::DrawProgressBar(ui::Rect{panel.x + 38, panel.y, 70, 7}, used, used > 0.9f);
            ui::DrawText(panel.x + 116, panel.y, FormatSize(drive.space->freeBytes) + " FREE", theme.dimText);
        } else if (drive.mounted) {
            ui::DrawText(panel.x + 38, panel.y, "NO SIZE", theme.warning);
        }
        panel.y += 16;
    }
    ui::DrawPanelDivider(panel);
    ui::DrawPanelSection(panel, "SELECTED");
    if (browser.rows.empty()) {
        ui::DrawText(panel.x, panel.y, "NO DRIVES", theme.error);
        return;
    }
    const Item &item = *browser.rows[static_cast<size_t>(browser.selected)].item;
    if (item.kind == Kind::MESSAGE)
        return;
    size_t room = static_cast<size_t>((panel.width - 48) / 8);
    std::vector<std::pair<std::string, std::string>> lines{{"NAME", ui::ShortenText(ui::UpperCase(item.name), room)}, {"KIND", DescribeKind(item.kind)}};
    if (item.kind != Kind::FOLDER)
        lines.push_back({"SIZE", FormatSize(item.size)});
    for (const auto &[label, value] : lines) {
        ui::DrawText(panel.x, panel.y, label, theme.dimText);
        ui::DrawText(panel.x + 48, panel.y, value, theme.text);
        panel.y += 14;
    }
}

void DrawTreePanel(Browser &browser)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(TREE_PANEL);
    if (browser.roots.empty()) {
        ui::DrawText(panel.x, panel.y, "NO DRIVES ARE MOUNTED", theme.error);
        return;
    }
    std::vector<ui::TreeNode> nodes;
    for (const Row &row : browser.rows) {
        const Item &item = *row.item;
        ui::TreeNode node;
        node.depth = row.depth;
        node.label = ui::UpperCase(item.name);
        node.expandable = IsFolder(item);
        node.open = item.open;
        if (item.kind == Kind::DRIVE) {
            node.icon = ui::TreeIcon::FOLDER;
            node.labelScale = 1.5f;
            node.highlighted = true;
        } else if (item.kind == Kind::FOLDER) {
            node.icon = ui::TreeIcon::FOLDER;
        } else if (item.kind == Kind::MESSAGE) {
            node.detail = item.failed ? "" : node.label;
            node.note = item.failed ? node.label : "";
            node.label.clear();
        } else {
            node.icon = ui::TreeIcon::FILE;
            node.info = FormatSize(item.size);
            node.infoInAccent = item.kind == Kind::TITLE;
            node.detail = item.titleName.empty() ? "" : "(" + ui::UpperCase(item.titleName) + ")";
        }
        nodes.push_back(node);
    }
    ui::DrawTree(ui::Rect{panel.x + 8, panel.y, panel.width - 4, panel.bottom - panel.y}, nodes, browser.selected, browser.tree);
}

std::vector<ui::Hint> FindHints(const Browser &browser)
{
    std::vector<ui::Hint> hints{{ui::PillGlyph("UP DOWN"), "MOVE"}};
    if (!browser.rows.empty()) {
        const Item &item = *browser.rows[static_cast<size_t>(browser.selected)].item;
        if (IsFolder(item))
            hints.push_back({ui::GamepadGlyph(Button::A), item.open ? "CLOSE" : "OPEN"});
        else if (item.kind == Kind::TITLE)
            hints.push_back({ui::GamepadGlyph(Button::A), "LAUNCH"});
    }
    hints.push_back({ui::GamepadGlyph(Button::BACK), "QUIT"});
    return hints;
}

void Draw(Browser &browser)
{
    ui::BeginFrame();
    DrawDrivesPanel(browser);
    DrawTreePanel(browser);
    ui::Rect screen{0, 0, WIDTH, HEIGHT};
    if (browser.dialog == Dialog::LAUNCH) {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::QUESTION;
        dialog.title = "LAUNCH " + browser.launchName + "?";
        ui::DrawDialog(screen, dialog);
    } else if (browser.dialog == Dialog::LAUNCH_FAILED) {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::NOTICE;
        dialog.title = "COULD NOT LAUNCH";
        dialog.detail = ui::UpperCase(browser.launchPath);
        ui::DrawDialog(screen, dialog);
    } else {
        ui::DrawHints(30, HINTS_Y, FindHints(browser));
    }
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open(ui::PlainTheme()))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Browser browser;
    FindDrives(browser);
    OpenFirstDrive(browser);
    while (browser.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(browser, event.button);
        }
        Draw(browser);
    }
    ui::Close();
    return 0;
}
