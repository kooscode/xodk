// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_text_editor: a text editor's screens, built with XODK's widgets (<xodk/ui/ui.hpp>). The first screen lists a few
// example files; the editor shows a file's lines with their numbers, sections in the accent and comments dim; A edits a
// line on the on-screen keyboard, X adds a line, Y deletes one, START saves. The files are examples kept in memory: no
// file on the console is read or written. Drawn on the canvas, read with gamepad button events; no SDL and no OpenGL.

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr ui::Rect PANEL_AREA{20, 96, WIDTH - 40, 340};

// The example files the list offers, with their text.
struct ExampleFile {
    const char *name;
    const char *contents;
};
constexpr ExampleFile EXAMPLE_FILES[] = {
    {"settings.ini", "; Display and sound\n"
                     "[display]\n"
                     "width=1280\n"
                     "height=720\n"
                     "widescreen=yes\n"
                     "\n"
                     "[audio]\n"
                     "music_volume=80\n"
                     "effects_volume=100\n"},
    {"controls.ini", "; Buttons for each action\n"
                     "[player_1]\n"
                     "jump=A\n"
                     "fire=X\n"
                     "pause=START\n"
                     "\n"
                     "[player_2]\n"
                     "jump=A\n"
                     "fire=RIGHT_TRIGGER\n"
                     "pause=START\n"},
    {"server.ini", "; Where the scores are sent\n"
                   "[server]\n"
                   "address=192.168.0.10\n"
                   "port=8080\n"
                   "name=Living room\n"
                   "\n"
                   "[account]\n"
                   "player=Player one\n"
                   "email=player@example.com\n"},
    {"notes.txt", "Things to do\n"
                  "Finish the second level\n"
                  "A longer line, so that the editor shortens it at the edge of the panel when it does not fit\n"
                  "Try the new music\n"},
};

// --- Files

// A size as the list shows it: bytes or KB.
std::string FormatSize(uint64_t bytes)
{
    char text[32];
    if (bytes < 1024)
        std::snprintf(text, sizeof(text), "%u BYTES", static_cast<unsigned>(bytes));
    else
        std::snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
    return text;
}

// A file the first screen offers.
struct FileEntry {
    std::string path;
    std::string contents;
};

// A file's text as lines, with what it is saved back with.
struct Document {
    std::string path;
    std::vector<std::string> lines;
    std::string lineEnding = "\r\n";  // "\r\n" or "\n", as the file had them
    bool endsWithLineEnding = true;   // the last line had an ending too
};

// Splits contents into lines, taking the line ending the file uses.
Document SplitLines(const std::string &path, const std::string &contents)
{
    Document document;
    document.path = path;
    document.lineEnding = contents.find("\r\n") != std::string::npos || contents.find('\n') == std::string::npos ? "\r\n" : "\n";
    document.endsWithLineEnding = !contents.empty() && contents.back() == '\n';
    size_t start = 0;
    while (start < contents.size()) {
        size_t end = contents.find('\n', start);
        if (end == std::string::npos)
            end = contents.size();
        std::string line = contents.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        document.lines.push_back(line);
        start = end + 1;
    }
    return document;
}

// The document's lines joined with its line ending, as the file is saved.
std::string JoinLines(const Document &document)
{
    std::string contents;
    for (size_t index = 0; index < document.lines.size(); index++) {
        contents += document.lines[index];
        if (index + 1 < document.lines.size() || document.endsWithLineEnding)
            contents += document.lineEnding;
    }
    return contents;
}

// --- The editor's state

enum class Screen : uint8_t {
    FILES,
    EDITOR,
};

// The dialog or the keyboard shown over the screen.
enum class Prompt : uint8_t {
    NONE,
    TYPING,       // the keyboard is open on the selected line
    DELETE_LINE,  // the question before a line is deleted
    SAVE,         // the question before the file is saved
    LEAVE,        // the question before unsaved changes are left
};

struct Editor {
    Screen screen = Screen::FILES;
    std::vector<FileEntry> files;
    int selectedFile = 0;
    ui::ListState fileList;
    Document document;
    bool modified = false;
    int selectedLine = 0;
    ui::ListState lineList;
    Prompt prompt = Prompt::NONE;
    ui::TextBoxState line;
    ui::KeyboardState keyboard;
    ui::Toast toast;
    bool running = true;
};

// --- The file list

void ListExampleFiles(Editor &editor)
{
    for (const ExampleFile &file : EXAMPLE_FILES)
        editor.files.push_back(FileEntry{file.name, file.contents});
}

void OpenSelectedFile(Editor &editor)
{
    const FileEntry &file = editor.files[static_cast<size_t>(editor.selectedFile)];
    editor.document = SplitLines(file.path, file.contents);
    editor.modified = false;
    editor.selectedLine = 0;
    editor.lineList = ui::ListState{};
    editor.screen = Screen::EDITOR;
}

// --- Editing

void SaveDocument(Editor &editor)
{
    // Kept in memory: the example files are not on the console.
    for (FileEntry &file : editor.files) {
        if (file.path == editor.document.path)
            file.contents = JoinLines(editor.document);
    }
    editor.modified = false;
    editor.prompt = Prompt::NONE;
    ui::ShowToast(editor.toast, "SAVED");
}

void PressTyping(Editor &editor, Button button)
{
    ui::KeyboardResult result = ui::PressKeyboard(editor.keyboard, editor.line, button);
    if (result == ui::KeyboardResult::NONE)
        return;
    editor.prompt = Prompt::NONE;
    std::string &line = editor.document.lines[static_cast<size_t>(editor.selectedLine)];
    if (result == ui::KeyboardResult::ENTER && editor.line.text != line) {
        line = editor.line.text;
        editor.modified = true;
    }
}

void PressEditor(Editor &editor, Button button)
{
    std::vector<std::string> &lines = editor.document.lines;
    int count = static_cast<int>(lines.size());
    if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP) {
        editor.selectedLine = std::max(0, editor.selectedLine - 1);
    } else if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN) {
        editor.selectedLine = std::min(std::max(0, count - 1), editor.selectedLine + 1);
    } else if (button == Button::A && count > 0) {
        const std::string &line = lines[static_cast<size_t>(editor.selectedLine)];
        editor.line = ui::TextBoxState{line, line.size(), 0};
        ui::OpenKeyboard(editor.keyboard, ui::KeyboardLayout::TEXT);
        editor.prompt = Prompt::TYPING;
    } else if (button == Button::X) {
        int below = count == 0 ? 0 : editor.selectedLine + 1;
        lines.insert(lines.begin() + below, std::string());
        editor.selectedLine = below;
        editor.modified = true;
    } else if (button == Button::Y && count > 0) {
        editor.prompt = Prompt::DELETE_LINE;
    } else if (button == Button::START) {
        editor.prompt = Prompt::SAVE;
    } else if (button == Button::B) {
        if (editor.modified)
            editor.prompt = Prompt::LEAVE;
        else
            editor.screen = Screen::FILES;
    }
}

void PressFiles(Editor &editor, Button button)
{
    int count = static_cast<int>(editor.files.size());
    if (button == Button::BACK)
        editor.running = false;
    else if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP)
        editor.selectedFile = std::max(0, editor.selectedFile - 1);
    else if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN)
        editor.selectedFile = std::min(std::max(0, count - 1), editor.selectedFile + 1);
    else if (button == Button::A && count > 0)
        OpenSelectedFile(editor);
}

// A and B on the questions: A does what was asked, B goes back to the editor.
void PressQuestion(Editor &editor, Button button)
{
    if (button == Button::B) {
        editor.prompt = Prompt::NONE;
        return;
    }
    if (button != Button::A)
        return;
    if (editor.prompt == Prompt::DELETE_LINE) {
        std::vector<std::string> &lines = editor.document.lines;
        lines.erase(lines.begin() + editor.selectedLine);
        editor.selectedLine = std::clamp(editor.selectedLine, 0, std::max(0, static_cast<int>(lines.size()) - 1));
        editor.modified = true;
        editor.prompt = Prompt::NONE;
    } else if (editor.prompt == Prompt::SAVE) {
        SaveDocument(editor);
    } else {
        editor.prompt = Prompt::NONE;
        editor.screen = Screen::FILES;
    }
}

void Press(Editor &editor, Button button)
{
    switch (editor.prompt) {
    case Prompt::NONE:
        if (editor.screen == Screen::FILES)
            PressFiles(editor, button);
        else
            PressEditor(editor, button);
        break;
    case Prompt::TYPING:
        PressTyping(editor, button);
        break;
    case Prompt::DELETE_LINE:
    case Prompt::SAVE:
    case Prompt::LEAVE:
        PressQuestion(editor, button);
        break;
    }
}

// --- Drawing

void DrawFilesScreen(Editor &editor)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(PANEL_AREA);
    ui::DrawPanelHeading(panel, "FILES");
    if (editor.files.empty()) {
        ui::DrawText(panel.x + 16, panel.y + 8, "NO FILES", theme.dimText);
        return;
    }
    ui::Rect area{panel.x, panel.y, panel.width, panel.bottom - panel.y - 4};
    int count = static_cast<int>(editor.files.size());
    ui::ListView list = ui::BeginList(area, count, 24, editor.selectedFile, editor.fileList);
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        const FileEntry &file = editor.files[static_cast<size_t>(index)];
        ui::Rect row = ui::ListRow(list, index);
        std::string size = FormatSize(file.contents.size());
        float sizeWidth = ui::MeasureText(size);
        size_t room = static_cast<size_t>((row.w - sizeWidth - 48) / 8);
        ui::DrawText(row.x + 16, row.y + 8, ui::ShortenText(ui::UpperCase(file.path), room), index == editor.selectedFile ? theme.accentPale : theme.text);
        ui::DrawText(row.x + row.w - sizeWidth - 16, row.y + 8, size, theme.dimText);
    }
    ui::EndList(list);
}

// The colour a line is drawn in: sections in the accent, comments dim, the rest as text.
ui::Colour LineColour(const std::string &line)
{
    const ui::Theme &theme = ui::GetTheme();
    size_t first = line.find_first_not_of(" \t");
    if (first == std::string::npos)
        return theme.text;
    if (line[first] == '[')
        return theme.accentLight;
    if (line[first] == ';' || line[first] == '#')
        return theme.dimText;
    return theme.text;
}

void DrawEditorScreen(Editor &editor, ui::Panel panel)
{
    constexpr float ROW_HEIGHT = 16;
    constexpr float NUMBER_WIDTH = 5 * 8;
    const ui::Theme &theme = ui::GetTheme();
    std::string heading = ui::UpperCase(editor.document.path) + (editor.modified ? " *" : "");
    ui::DrawPanelHeading(panel, ui::ShortenText(heading, static_cast<size_t>(panel.width / 8) - 6));
    std::vector<std::string> &lines = editor.document.lines;
    if (lines.empty()) {
        ui::DrawText(panel.x + 16, panel.y + 4, "EMPTY FILE", theme.dimText);
        return;
    }
    ui::Rect area{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    int count = static_cast<int>(lines.size());
    ui::ListView list = ui::BeginList(area, count, ROW_HEIGHT, editor.selectedLine, editor.lineList);
    size_t room = static_cast<size_t>((area.w - NUMBER_WIDTH - 48) / 8);
    for (int index = 0; index < count; index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        ui::Rect row = ui::ListRow(list, index);
        std::string number = std::to_string(index + 1);
        ui::DrawText(row.x + 16 + NUMBER_WIDTH - 8 - ui::MeasureText(number), row.y + 4, number, theme.dimText);
        const std::string &line = lines[static_cast<size_t>(index)];
        ui::DrawText(row.x + 16 + NUMBER_WIDTH, row.y + 4, ui::ShortenText(line, room), LineColour(line));
    }
    ui::EndList(list);
}

// The line's text box and the keyboard over the screen, the box as tall as they need.
void DrawLineBox(const Editor &editor)
{
    constexpr float BOX_WIDTH = 660;
    constexpr float KEYBOARD_TOP = 12 + ui::HEADING_HEIGHT + 40;
    ui::Rect keyboardArea = ui::PlaceKeyboard(editor.keyboard, ui::Rect{0, 0, BOX_WIDTH, 0}, 0);
    float boxHeight = KEYBOARD_TOP + keyboardArea.h + 12;
    ui::FillDown(ui::Rect{0, 0, WIDTH, HEIGHT}, ui::MakeColour(0x000000, 0.6f), ui::MakeColour(0x000000, 0.6f));
    ui::Panel panel = ui::DrawPanel(ui::Rect{(WIDTH - BOX_WIDTH) / 2, (HINTS_Y - boxHeight) / 2, BOX_WIDTH, boxHeight});
    ui::DrawPanelHeading(panel, "LINE " + std::to_string(editor.selectedLine + 1));
    ui::DrawTextBox(ui::Rect{panel.x, panel.y + 4, panel.width, 22}, editor.line, true);
    ui::DrawKeyboard(ui::PlaceKeyboard(editor.keyboard, panel.rect, panel.rect.y + KEYBOARD_TOP), editor.keyboard);
}

// The dialog shown over the panel, if any.
void DrawPrompt(const Editor &editor, const ui::Rect &area)
{
    ui::Dialog dialog;
    if (editor.prompt == Prompt::DELETE_LINE) {
        dialog.title = "DELETE LINE " + std::to_string(editor.selectedLine + 1) + "?";
        dialog.detail = ui::ShortenText(editor.document.lines[static_cast<size_t>(editor.selectedLine)], 60);
    } else if (editor.prompt == Prompt::SAVE) {
        dialog.title = "SAVE FILE?";
        dialog.detail = ui::UpperCase(editor.document.path);
    } else if (editor.prompt == Prompt::LEAVE) {
        dialog.title = "EXIT WITHOUT SAVING CHANGES?";
    } else {
        return;
    }
    ui::DrawDialog(area, dialog);
}

std::vector<ui::Hint> FindHints(const Editor &editor)
{
    if (editor.prompt == Prompt::TYPING)
        return {{ui::PillGlyph("LT RT"), "CARET"}};
    if (editor.screen == Screen::FILES) {
        std::vector<ui::Hint> hints{{ui::PillGlyph("UP DOWN"), "MOVE"}};
        if (!editor.files.empty())
            hints.push_back({ui::GamepadGlyph(Button::A), "OPEN"});
        hints.push_back({ui::GamepadGlyph(Button::BACK), "QUIT"});
        return hints;
    }
    std::vector<ui::Hint> hints{{ui::PillGlyph("UP DOWN"), "MOVE"}};
    if (!editor.document.lines.empty())
        hints.push_back({ui::GamepadGlyph(Button::A), "EDIT"});
    hints.push_back({ui::GamepadGlyph(Button::X), "INSERT"});
    if (!editor.document.lines.empty())
        hints.push_back({ui::GamepadGlyph(Button::Y), "DELETE"});
    hints.push_back({ui::GamepadGlyph(Button::START), "SAVE"});
    hints.push_back({ui::GamepadGlyph(Button::B), "FILES"});
    return hints;
}

void Draw(Editor &editor)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    ui::DrawGlowingText((WIDTH - ui::MeasureText("UI TEXT EDITOR", 3)) / 2, 36, "UI TEXT EDITOR", theme.accentPale, theme.accent, 3);
    if (editor.screen == Screen::FILES)
        DrawFilesScreen(editor);
    else
        DrawEditorScreen(editor, ui::DrawPanel(PANEL_AREA));
    ui::DrawToast(editor.toast, PANEL_AREA.x + PANEL_AREA.w / 2, PANEL_AREA.y + PANEL_AREA.h - 34);
    // The questions and notices bring their own hints.
    if (editor.prompt == Prompt::NONE || editor.prompt == Prompt::TYPING)
        ui::DrawHints(30, HINTS_Y, FindHints(editor));
    if (editor.prompt == Prompt::TYPING)
        DrawLineBox(editor);
    DrawPrompt(editor, PANEL_AREA);
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open(ui::PlainTheme()))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Editor editor;
    ListExampleFiles(editor);
    while (editor.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(editor, event.button);
        }
        Draw(editor);
    }
    ui::Close();
    return 0;
}
