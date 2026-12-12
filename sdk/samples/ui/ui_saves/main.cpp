// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_saves: a save manager for this sample's own saves, built with XODK's widgets (<xodk/ui/ui.hpp>). At the left, a
// panel with E:'s free space as a meter; at the right, the saves (xodk::console::saves) as a scrolling list with their
// sizes. A renames the selected save (typed on the on-screen keyboard), X copies it, Y deletes it after a warning. A save
// is a folder named from its SaveMeta.xbx, so a rename opens a save under the new name, copies the files across and
// deletes the old save. The first run makes three example saves. Drawn on the canvas, read with gamepad button events;
// no SDL and no OpenGL.

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace saves = xodk::console::saves;
namespace storage = xodk::console::storage;
namespace safe_save = xodk::runtime::files::safe_save;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float ROW_HEIGHT = 24;

// The file each example save holds, and what is in it.
constexpr const char *EXAMPLE_FILE = "progress.txt";
const std::vector<std::string> EXAMPLE_SAVES = {"SLOT 1", "SLOT 2", "SLOT 3"};

// --- Sizes and names

// A size as the list shows it: bytes, KB or MB.
std::string FormatSize(uint64_t bytes)
{
    char text[32];
    if (bytes < 1024)
        std::snprintf(text, sizeof(text), "%u BYTES", static_cast<unsigned>(bytes));
    else if (bytes < 1024 * 1024)
        std::snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
    else
        std::snprintf(text, sizeof(text), "%u MB", static_cast<unsigned>(bytes / (1024 * 1024)));
    return text;
}

// Whether two names or paths are the same on FATX, which ignores case.
bool IsSameName(const std::string &first, const std::string &second)
{
    return ui::UpperCase(first) == ui::UpperCase(second);
}

// --- The saves on the disk

// One save as the list shows it.
struct SaveEntry {
    std::string name;
    std::string path;
    uint64_t bytes;
};

// The bytes of the files in a save's folder.
uint64_t MeasureSave(const std::string &path)
{
    std::vector<storage::DirectoryEntry> entries;
    if (storage::ListDirectory(path.c_str(), &entries) != storage::ListResult::SUCCESS)
        return 0;
    uint64_t bytes = 0;
    for (const storage::DirectoryEntry &entry : entries)
        bytes += entry.size;
    return bytes;
}

// Makes the example saves, each with a small file. Empty when they were made, else what failed.
std::string MakeExampleSaves()
{
    for (size_t index = 0; index < EXAMPLE_SAVES.size(); index++) {
        std::string folder;
        saves::SaveResult opened = saves::OpenSave(EXAMPLE_SAVES[index], &folder);
        if (opened != saves::SaveResult::SUCCESS)
            return ui::UpperCase(saves::DescribeSaveResult(opened));
        std::string contents = "LEVEL " + std::to_string(index + 1) + "\r\nSCORE " + std::to_string((index + 1) * 1250) + "\r\n";
        safe_save::Result written = safe_save::ReplaceFileContents((folder + EXAMPLE_FILE).c_str(), contents);
        if (written != safe_save::Result::SUCCESS)
            return ui::UpperCase(safe_save::DescribeResult(written));
    }
    return {};
}

// Copies the files of the save folder from into the save folder to (SaveMeta.xbx is left out: OpenSave wrote the new
// save's own). Empty when every file was copied, else what failed.
std::string CopySaveFiles(const std::string &from, const std::string &to)
{
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult listed = storage::ListDirectory(from.c_str(), &entries);
    if (listed != storage::ListResult::SUCCESS)
        return ui::UpperCase(storage::DescribeListResult(listed));
    for (const storage::DirectoryEntry &entry : entries) {
        if (entry.isDirectory || IsSameName(entry.name, "SaveMeta.xbx"))
            continue;
        std::vector<std::byte> contents;
        safe_save::Result read = safe_save::ReadFileContents((from + entry.name).c_str(), &contents);
        if (read != safe_save::Result::SUCCESS)
            return ui::UpperCase(safe_save::DescribeResult(read));
        safe_save::Result written = safe_save::ReplaceFileContents((to + entry.name).c_str(), contents);
        if (written != safe_save::Result::SUCCESS)
            return ui::UpperCase(safe_save::DescribeResult(written));
    }
    return {};
}

// --- The manager's state

// What the screen is doing besides showing the list.
enum class Mode : uint8_t {
    LIST,      // the list takes the buttons
    RENAMING,  // the keyboard is open on the new name
    DELETING,  // the warning before a delete
    WAITING,   // a rename or a copy is about to run under the wait dialog
    NOTICE,    // a failure is shown
};

// The work the wait dialog is shown for.
enum class Work : uint8_t {
    RENAME,
    COPY,
};

struct Manager {
    std::vector<SaveEntry> entries;
    std::string listFailure;                   // why the saves could not be listed, empty when they were
    std::optional<storage::DriveSpace> space;  // E:'s space, empty when it could not be read
    int selected = 0;
    ui::ListState list;
    Mode mode = Mode::LIST;
    ui::TextBoxState name{"", 0, saves::SAVE_FOLDER_CHARACTERS};
    ui::KeyboardState keyboard;
    Work work = Work::COPY;
    std::string workName;                      // the name the rename or the copy makes
    int waitFrames = 0;                        // frames drawn with the wait dialog before the work runs
    std::string noticeTitle;
    std::string noticeDetail;
    ui::Toast toast;
    bool running = true;
};

void ShowNotice(Manager &manager, const std::string &title, const std::string &detail)
{
    manager.noticeTitle = title;
    manager.noticeDetail = detail;
    manager.mode = Mode::NOTICE;
}

// Lists the saves and reads E:'s space again, keeping the save called selectName selected when given.
void Refresh(Manager &manager, const std::string &selectName = {})
{
    std::vector<saves::Save> list;
    saves::SaveResult listed = saves::ListSaves(&list);
    manager.listFailure = listed == saves::SaveResult::SUCCESS ? "" : ui::UpperCase(saves::DescribeSaveResult(listed));
    manager.entries.clear();
    for (const saves::Save &save : list)
        manager.entries.push_back(SaveEntry{save.name, save.path, MeasureSave(save.path)});
    for (size_t index = 0; index < manager.entries.size(); index++) {
        if (!selectName.empty() && manager.entries[index].name == selectName)
            manager.selected = static_cast<int>(index);
    }
    manager.selected = std::clamp(manager.selected, 0, std::max(0, static_cast<int>(manager.entries.size()) - 1));
    manager.space = storage::GetDriveSpace("E:\\");
}

// Whether a save other than the selected one is called name (FATX ignores case).
bool HasOtherSave(const Manager &manager, const std::string &name)
{
    for (size_t index = 0; index < manager.entries.size(); index++) {
        if (static_cast<int>(index) != manager.selected && IsSameName(manager.entries[index].name, name))
            return true;
    }
    return false;
}

// --- Renaming and copying

// Makes the save called workName from the selected one: opens it, copies the files across, and for a rename deletes
// the old save. A failure halfway deletes the new save again and shows a notice.
void RunWork(Manager &manager)
{
    const SaveEntry source = manager.entries[static_cast<size_t>(manager.selected)];
    const char *failedTitle = manager.work == Work::RENAME ? "NOT RENAMED" : "NOT COPIED";
    std::string folder;
    saves::SaveResult opened = saves::OpenSave(manager.workName, &folder);
    if (opened != saves::SaveResult::SUCCESS) {
        ShowNotice(manager, failedTitle, ui::UpperCase(saves::DescribeSaveResult(opened)));
        return;
    }
    // Names that differ only in characters FATX does not take can give the same folder: never copy a save onto one.
    bool folderTaken = std::any_of(manager.entries.begin(), manager.entries.end(), [&folder](const SaveEntry &entry) {
        return IsSameName(entry.path, folder);
    });
    if (folderTaken) {
        ShowNotice(manager, failedTitle, "NAME IN USE");
        return;
    }
    std::string copyFailure = CopySaveFiles(source.path, folder);
    if (!copyFailure.empty()) {
        static_cast<void>(saves::DeleteSave(manager.workName));
        Refresh(manager);
        ShowNotice(manager, failedTitle, copyFailure);
        return;
    }
    if (manager.work == Work::RENAME) {
        saves::SaveResult deleted = saves::DeleteSave(source.name);
        if (deleted != saves::SaveResult::SUCCESS) {
            Refresh(manager, manager.workName);
            ShowNotice(manager, "OLD SAVE NOT DELETED", ui::UpperCase(saves::DescribeSaveResult(deleted)));
            return;
        }
    }
    Refresh(manager, manager.workName);
    ui::ShowToast(manager.toast, manager.work == Work::RENAME ? "RENAMED" : "COPIED");
    manager.mode = Mode::LIST;
}

// Shows the wait dialog for a rename or a copy to name; the main loop runs it once the dialog is on screen.
void StartWork(Manager &manager, Work work, const std::string &name)
{
    if (HasOtherSave(manager, name) || (work == Work::COPY && IsSameName(name, manager.entries[static_cast<size_t>(manager.selected)].name))) {
        ShowNotice(manager, "SAVE EXISTS", name);
        return;
    }
    manager.work = work;
    manager.workName = name;
    manager.waitFrames = 0;
    manager.mode = Mode::WAITING;
}

void DeleteSelected(Manager &manager)
{
    std::string name = manager.entries[static_cast<size_t>(manager.selected)].name;
    saves::SaveResult deleted = saves::DeleteSave(name);
    Refresh(manager);
    if (deleted != saves::SaveResult::SUCCESS) {
        ShowNotice(manager, "NOT DELETED", ui::UpperCase(saves::DescribeSaveResult(deleted)));
        return;
    }
    ui::ShowToast(manager.toast, "DELETED");
    manager.mode = Mode::LIST;
}

// --- Input

void PressRenaming(Manager &manager, Button button)
{
    ui::KeyboardResult result = ui::PressKeyboard(manager.keyboard, manager.name, button);
    if (result == ui::KeyboardResult::CANCEL) {
        manager.mode = Mode::LIST;
        return;
    }
    if (result != ui::KeyboardResult::ENTER)
        return;
    manager.mode = Mode::LIST;
    if (manager.name.text.empty()) {
        ShowNotice(manager, "NOT RENAMED", "NO NAME");
        return;
    }
    if (manager.name.text == manager.entries[static_cast<size_t>(manager.selected)].name)
        return;
    StartWork(manager, Work::RENAME, manager.name.text);
}

void PressList(Manager &manager, Button button)
{
    int count = static_cast<int>(manager.entries.size());
    if (button == Button::BACK) {
        manager.running = false;
        return;
    }
    if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP)
        manager.selected = std::max(0, manager.selected - 1);
    else if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN)
        manager.selected = std::min(std::max(0, count - 1), manager.selected + 1);
    if (count == 0)
        return;
    const std::string &selectedName = manager.entries[static_cast<size_t>(manager.selected)].name;
    if (button == Button::A) {
        manager.name.text = selectedName;
        manager.name.caret = selectedName.size();
        ui::OpenKeyboard(manager.keyboard, ui::KeyboardLayout::TEXT);
        manager.mode = Mode::RENAMING;
    } else if (button == Button::X) {
        StartWork(manager, Work::COPY, selectedName + " COPY");
    } else if (button == Button::Y) {
        manager.mode = Mode::DELETING;
    }
}

void Press(Manager &manager, Button button)
{
    switch (manager.mode) {
    case Mode::LIST:
        PressList(manager, button);
        break;
    case Mode::RENAMING:
        PressRenaming(manager, button);
        break;
    case Mode::DELETING:
        if (button == Button::A)
            DeleteSelected(manager);
        else if (button == Button::B)
            manager.mode = Mode::LIST;
        break;
    case Mode::NOTICE:
        if (button == Button::A)
            manager.mode = Mode::LIST;
        break;
    case Mode::WAITING:
        break;
    }
}

// --- Drawing

// The storage panel at the left: E:'s space as lamps, lines and a meter, and how many saves there are.
void DrawStoragePanel(const Manager &manager)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(ui::Rect{20, 96, 240, 340});
    ui::DrawPanelHeading(panel, "STORAGE");
    if (manager.space) {
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "DRIVE E:", ui::Lamp::ON,
                                 {{"FREE: " + FormatSize(manager.space->freeBytes), theme.text},
                                  {"SIZE: " + FormatSize(manager.space->totalBytes), theme.dimText}});
    } else {
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "DRIVE E:", ui::Lamp::FAILED, {{"NOT READABLE", theme.error}});
    }
    if (manager.listFailure.empty()) {
        uint64_t bytes = 0;
        for (const SaveEntry &entry : manager.entries)
            bytes += entry.bytes;
        std::string count = manager.entries.size() == 1 ? "1 SAVE" : std::to_string(manager.entries.size()) + " SAVES";
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SAVES", ui::Lamp::ON, {{count + ", " + FormatSize(bytes), theme.text}});
    } else {
        std::vector<ui::StatusLine> lines;
        for (const std::string &line : ui::WrapText(manager.listFailure, static_cast<size_t>((panel.width - 20) / 8)))
            lines.push_back({line, theme.error});
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SAVES", ui::Lamp::FAILED, lines);
    }
    if (!manager.space || manager.space->totalBytes == 0)
        return;
    ui::DrawPanelDivider(panel);
    ui::DrawPanelSection(panel, "E: USED");
    float used = 1.0f - static_cast<float>(manager.space->freeBytes) / static_cast<float>(manager.space->totalBytes);
    ui::DrawProgressBar(ui::Rect{panel.x, panel.y, panel.width, 7}, used, used > 0.9f);
    panel.y += 14;
    ui::DrawText(panel.x, panel.y, std::to_string(static_cast<int>(used * 100 + 0.5f)) + "%", theme.dimText);
}

// The saves panel at the right: the saves as a list, each with its size.
void DrawSavesPanel(Manager &manager, ui::Panel panel)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::DrawPanelHeading(panel, "SAVES");
    if (manager.entries.empty()) {
        ui::DrawText(panel.x + 12, panel.y + 8, manager.listFailure.empty() ? "NO SAVES" : "SAVES NOT READ", theme.dimText);
        return;
    }
    ui::Rect area{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    int count = static_cast<int>(manager.entries.size());
    ui::ListView list = ui::BeginList(area, count, ROW_HEIGHT, manager.selected, manager.list);
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        const SaveEntry &entry = manager.entries[static_cast<size_t>(index)];
        ui::Rect row = ui::ListRow(list, index);
        std::string size = FormatSize(entry.bytes);
        float sizeWidth = ui::MeasureText(size);
        size_t room = static_cast<size_t>((row.w - sizeWidth - 48) / 8);
        ui::DrawText(row.x + 16, row.y + 8, ui::ShortenText(entry.name, room), index == manager.selected ? theme.accentPale : theme.text);
        ui::DrawText(row.x + row.w - sizeWidth - 16, row.y + 8, size, theme.dimText);
    }
    ui::EndList(list);
}

// The rename box over the screen: the name in a text box and the keyboard under it, the box as tall as they need.
void DrawRenameBox(const Manager &manager)
{
    constexpr float BOX_WIDTH = 660;
    constexpr float KEYBOARD_TOP = 12 + ui::HEADING_HEIGHT + 40;
    ui::Rect keyboardArea = ui::PlaceKeyboard(manager.keyboard, ui::Rect{0, 0, BOX_WIDTH, 0}, 0);
    float boxHeight = KEYBOARD_TOP + keyboardArea.h + 12;
    ui::FillDown(ui::Rect{0, 0, WIDTH, HEIGHT}, ui::MakeColour(0x000000, 0.6f), ui::MakeColour(0x000000, 0.6f));
    ui::Panel panel = ui::DrawPanel(ui::Rect{(WIDTH - BOX_WIDTH) / 2, (HINTS_Y - boxHeight) / 2, BOX_WIDTH, boxHeight});
    ui::DrawPanelHeading(panel, "RENAME SAVE");
    ui::DrawTextBox(ui::Rect{panel.x, panel.y + 4, panel.width, 22}, manager.name, true, "NAME");
    ui::DrawKeyboard(ui::PlaceKeyboard(manager.keyboard, panel.rect, panel.rect.y + KEYBOARD_TOP), manager.keyboard);
}

// The dialog shown over the saves panel, if any.
void DrawDialogs(const Manager &manager, const ui::Rect &area)
{
    ui::Dialog dialog;
    if (manager.mode == Mode::DELETING) {
        const SaveEntry &entry = manager.entries[static_cast<size_t>(manager.selected)];
        dialog.kind = ui::DialogKind::WARNING;
        dialog.title = "DELETE SAVE?";
        dialog.detail = ui::ShortenText(entry.name, 40) + ", " + FormatSize(entry.bytes);
        dialog.alert = "THIS CANNOT BE UNDONE.";
    } else if (manager.mode == Mode::WAITING) {
        dialog.kind = ui::DialogKind::WAIT;
        dialog.title = manager.work == Work::RENAME ? "RENAMING SAVE" : "COPYING SAVE";
        dialog.body = "PLEASE WAIT";
    } else if (manager.mode == Mode::NOTICE) {
        dialog.kind = ui::DialogKind::NOTICE;
        dialog.title = manager.noticeTitle;
        dialog.detail = manager.noticeDetail;
    } else {
        return;
    }
    ui::DrawDialog(area, dialog);
}

void Draw(Manager &manager)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    ui::DrawGlowingText((WIDTH - ui::MeasureText("UI SAVES", 3)) / 2, 36, "UI SAVES", theme.accentPale, theme.accent, 3);
    DrawStoragePanel(manager);
    ui::Panel panel = ui::DrawPanel(ui::Rect{276, 96, WIDTH - 296, 340});
    DrawSavesPanel(manager, panel);
    ui::DrawToast(manager.toast, panel.rect.x + panel.rect.w / 2, panel.rect.y + panel.rect.h - 34);
    if (manager.mode == Mode::LIST) {
        std::vector<ui::Hint> hints{{ui::PillGlyph("UP DOWN"), "MOVE"}};
        if (!manager.entries.empty()) {
            hints.push_back({ui::GamepadGlyph(Button::A), "RENAME"});
            hints.push_back({ui::GamepadGlyph(Button::X), "COPY"});
            hints.push_back({ui::GamepadGlyph(Button::Y), "DELETE"});
        }
        hints.push_back({ui::GamepadGlyph(Button::BACK), "QUIT"});
        ui::DrawHints(30, HINTS_Y, hints);
    } else if (manager.mode == Mode::RENAMING) {
        // The keyboard draws its own hints; the legend adds the caret's.
        DrawRenameBox(manager);
        ui::DrawHints(30, HINTS_Y, {{ui::PillGlyph("LT RT"), "CARET"}});
    }
    DrawDialogs(manager, panel.rect);
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open(ui::PlainTheme()))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Manager manager;
    Refresh(manager);
    if (manager.listFailure.empty() && manager.entries.empty()) {
        std::string failure = MakeExampleSaves();
        Refresh(manager);
        if (!failure.empty())
            ShowNotice(manager, "SAVES NOT CREATED", failure);
    }
    while (manager.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(manager, event.button);
        }
        Draw(manager);
        // The work runs once the wait dialog has been presented, so it is on screen while the files are copied.
        if (manager.mode == Mode::WAITING && ++manager.waitFrames >= 2)
            RunWork(manager);
    }
    ui::Close();
    return 0;
}
