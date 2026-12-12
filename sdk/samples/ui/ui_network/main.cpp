// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_network: a network set-up and server connect screen made of XODK's widgets (<xodk/ui/ui.hpp>): choices, text boxes
// typed on the on-screen keyboard's IPv4, URL, number, e-mail and text layouts, a box button, status lamps, a progress
// bar, dialogs and toasts. It is a simulation: it changes no settings and opens no connection. Drawn on the canvas, read
// with gamepad button events; no SDL and no OpenGL.

#include <algorithm>
#include <charconv>
#include <iterator>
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
constexpr ui::Rect PANEL{20, 20, WIDTH - 40, 412};

// The rows of the form, left column: a label, then its control.
constexpr float ROW_HEIGHT = 30;
constexpr float LABEL_WIDTH = 110;
constexpr float CONTROL_WIDTH = 300;
constexpr float FORM_WIDTH = 440;
constexpr float SECTION_GAP = 12;  // above a section after the first

// The status block, right column.
constexpr float STATUS_X = 500;

// How long each step of the simulated connection takes, in seconds.
constexpr float STEP_SECONDS = 1;

enum class Field : uint8_t {
    MODE,
    ADDRESS,
    MASK,
    GATEWAY,
    URL,
    PORT,
    LOGIN,
    PASSWORD,
    CONNECT,
};

// The three steps of the connection, in order.
enum class Step : uint8_t {
    NETWORK,
    SERVER,
    LOGIN,
};
constexpr int STEP_COUNT = 3;

enum class Dialog : uint8_t {
    NONE,
    CONNECTED,
    FAILED,
};

// What the screen shows: the settings typed, the selected row, the keyboard, the connection's progress.
struct Screen {
    bool staticAddress = true;
    ui::TextBoxState address{"192.0.2.10", 10, 15};
    ui::TextBoxState mask{"255.255.255.0", 13, 15};
    ui::TextBoxState gateway{"192.0.2.1", 9, 15};
    ui::TextBoxState url{"https://example.com", 19, 64};
    ui::TextBoxState port{"443", 3, 5};
    ui::TextBoxState login{"", 0, 48};
    ui::TextBoxState password{"", 0, 48};
    int selected = 0;               // the selected row of VisibleFields
    bool typing = false;            // the keyboard is open on the selected row
    std::string before;             // the text before typing, put back on cancel
    ui::KeyboardState keyboard;
    bool connecting = false;
    float connectStart = 0;         // GetTime when CONNECT was pressed
    ui::Lamp lamps[STEP_COUNT] = {ui::Lamp::OFF, ui::Lamp::OFF, ui::Lamp::OFF};
    std::string failure;            // what was missing, for the LOGIN or SERVER lamp and the notice
    Dialog dialog = Dialog::NONE;
    ui::Toast toast;
    bool running = true;
};

// --- Fields

// The rows shown: the address rows only for a static address.
std::vector<Field> VisibleFields(const Screen &screen)
{
    std::vector<Field> fields{Field::MODE};
    if (screen.staticAddress) {
        fields.push_back(Field::ADDRESS);
        fields.push_back(Field::MASK);
        fields.push_back(Field::GATEWAY);
    }
    for (Field field : {Field::URL, Field::PORT, Field::LOGIN, Field::PASSWORD, Field::CONNECT})
        fields.push_back(field);
    return fields;
}

Field SelectedField(const Screen &screen)
{
    return VisibleFields(screen)[static_cast<size_t>(screen.selected)];
}

// The text box of a text row; null for MODE and CONNECT.
ui::TextBoxState *FindTextBox(Screen &screen, Field field)
{
    switch (field) {
    case Field::ADDRESS:
        return &screen.address;
    case Field::MASK:
        return &screen.mask;
    case Field::GATEWAY:
        return &screen.gateway;
    case Field::URL:
        return &screen.url;
    case Field::PORT:
        return &screen.port;
    case Field::LOGIN:
        return &screen.login;
    case Field::PASSWORD:
        return &screen.password;
    default:
        return nullptr;
    }
}

ui::KeyboardLayout FindLayout(Field field)
{
    switch (field) {
    case Field::URL:
        return ui::KeyboardLayout::URL;
    case Field::PORT:
        return ui::KeyboardLayout::NUMBER;
    case Field::LOGIN:
        return ui::KeyboardLayout::EMAIL;
    case Field::PASSWORD:
        return ui::KeyboardLayout::TEXT;
    default:
        return ui::KeyboardLayout::IPV4;
    }
}

const char *DescribeField(Field field)
{
    switch (field) {
    case Field::MODE:
        return "MODE";
    case Field::ADDRESS:
        return "ADDRESS";
    case Field::MASK:
        return "MASK";
    case Field::GATEWAY:
        return "GATEWAY";
    case Field::URL:
        return "URL";
    case Field::PORT:
        return "PORT";
    case Field::LOGIN:
        return "LOGIN";
    case Field::PASSWORD:
        return "PASSWORD";
    default:
        return "";
    }
}

bool IsPort(const std::string &text)
{
    int port = 0;
    std::from_chars_result result = std::from_chars(text.data(), text.data() + text.size(), port);
    return result.ec == std::errc() && result.ptr == text.data() + text.size() && port >= 1 && port <= 65535;
}

// Whether field's text may be kept: an address must parse, a port be 1 to 65535. Shows a toast when not.
bool CheckField(Screen &screen, Field field)
{
    const ui::TextBoxState &box = *FindTextBox(screen, field);
    bool isAddress = field == Field::ADDRESS || field == Field::MASK || field == Field::GATEWAY;
    if (isAddress && !xodk::network::ParseAddress(box.text)) {
        ui::ShowToast(screen.toast, "NOT AN IP ADDRESS");
        return false;
    }
    if (field == Field::PORT && !IsPort(box.text)) {
        ui::ShowToast(screen.toast, "PORT MUST BE 1 TO 65535");
        return false;
    }
    return true;
}

// --- The connection

// Starts the simulated connection, or fails it at once on the step whose setting is missing.
void Connect(Screen &screen)
{
    screen.connecting = true;
    screen.connectStart = ui::GetTime();
    screen.failure.clear();
    for (ui::Lamp &lamp : screen.lamps)
        lamp = ui::Lamp::OFF;
}

// What the connection is missing at step, empty when nothing is.
std::string FindMissing(const Screen &screen, Step step)
{
    if (step == Step::SERVER && screen.url.text.empty())
        return "NO SERVER URL";
    if (step != Step::LOGIN)
        return "";
    if (screen.login.text.empty() && screen.password.text.empty())
        return "NO LOGIN OR PASSWORD";
    if (screen.login.text.empty())
        return "NO LOGIN";
    if (screen.password.text.empty())
        return "NO PASSWORD";
    return "";
}

// Moves the connection on: each step waits STEP_SECONDS, then lights its lamp, or fails it and shows what is missing.
void UpdateConnection(Screen &screen)
{
    if (!screen.connecting)
        return;
    float elapsed = ui::GetTime() - screen.connectStart;
    for (int step = 0; step < STEP_COUNT; step++) {
        if (screen.lamps[step] == ui::Lamp::ON)
            continue;
        if (elapsed < STEP_SECONDS * static_cast<float>(step + 1)) {
            screen.lamps[step] = ui::Lamp::WAITING;
            return;
        }
        std::string missing = FindMissing(screen, static_cast<Step>(step));
        if (!missing.empty()) {
            screen.lamps[step] = ui::Lamp::FAILED;
            screen.failure = missing;
            screen.connecting = false;
            screen.dialog = Dialog::FAILED;
            return;
        }
        screen.lamps[step] = ui::Lamp::ON;
    }
    screen.connecting = false;
    screen.dialog = Dialog::CONNECTED;
}

// --- Input

void PressKeyboard(Screen &screen, Button button)
{
    Field field = SelectedField(screen);
    ui::TextBoxState &box = *FindTextBox(screen, field);
    ui::KeyboardResult result = ui::PressKeyboard(screen.keyboard, box, button);
    if (result == ui::KeyboardResult::ENTER && CheckField(screen, field))
        screen.typing = false;
    if (result == ui::KeyboardResult::CANCEL) {
        box.text = screen.before;
        box.caret = box.text.size();
        screen.typing = false;
    }
}

void Press(Screen &screen, Button button)
{
    if (screen.dialog != Dialog::NONE) {
        if (button == Button::A)
            screen.dialog = Dialog::NONE;
        return;
    }
    if (screen.connecting)
        return;
    if (screen.typing) {
        PressKeyboard(screen, button);
        return;
    }
    int last = static_cast<int>(VisibleFields(screen).size()) - 1;
    Field field = SelectedField(screen);
    bool left = button == Button::DPAD_LEFT || button == Button::LEFT_STICK_LEFT;
    bool right = button == Button::DPAD_RIGHT || button == Button::LEFT_STICK_RIGHT;
    if (button == Button::BACK) {
        screen.running = false;
    } else if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP) {
        screen.selected = std::max(0, screen.selected - 1);
    } else if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN) {
        screen.selected = std::min(last, screen.selected + 1);
    } else if (field == Field::MODE && (left || right || button == Button::A)) {
        screen.staticAddress = left ? false : right ? true : !screen.staticAddress;
    } else if (field == Field::CONNECT && button == Button::A) {
        Connect(screen);
    } else if (button == Button::A) {
        ui::TextBoxState &box = *FindTextBox(screen, field);
        screen.before = box.text;
        box.caret = box.text.size();
        ui::OpenKeyboard(screen.keyboard, FindLayout(field));
        screen.typing = true;
    }
}

// --- Drawing

// The form at the left; returns the selected row's rectangle, for the keyboard.
ui::Rect DrawForm(Screen &screen, ui::Panel panel)
{
    const ui::Theme &theme = ui::GetTheme();
    std::vector<Field> fields = VisibleFields(screen);
    Field selected = fields[static_cast<size_t>(screen.selected)];
    ui::Rect selectedRow{panel.x, panel.y, FORM_WIDTH, ROW_HEIGHT};
    for (Field field : fields) {
        if (field == Field::URL || field == Field::LOGIN)
            panel.y += SECTION_GAP;
        if (field == Field::MODE)
            ui::DrawSectionHeading(panel.x, panel.y, FORM_WIDTH, "CONSOLE");
        else if (field == Field::URL)
            ui::DrawSectionHeading(panel.x, panel.y, FORM_WIDTH, "SERVER");
        else if (field == Field::LOGIN)
            ui::DrawSectionHeading(panel.x, panel.y, FORM_WIDTH, "ACCOUNT");
        if (field == Field::MODE || field == Field::URL || field == Field::LOGIN)
            panel.y += ui::SECTION_HEIGHT + 4;
        bool isSelected = field == selected && screen.dialog == Dialog::NONE;
        ui::Rect row{panel.x, panel.y, FORM_WIDTH, ROW_HEIGHT};
        if (field == selected)
            selectedRow = row;
        if (field == Field::CONNECT) {
            panel.y += SECTION_GAP;
            ui::DrawBoxButton(ui::Rect{panel.x + LABEL_WIDTH, panel.y, CONTROL_WIDTH, 30}, "CONNECT", isSelected);
            break;
        }
        if (isSelected && !screen.typing)
            ui::DrawSelectionBar(row);
        ui::DrawText(panel.x + 12, panel.y + 10, DescribeField(field), isSelected ? theme.accentPale : theme.dimText);
        float controlX = panel.x + LABEL_WIDTH;
        if (field == Field::MODE) {
            ui::DrawChoices(controlX, panel.y + 2, {"DHCP", "STATIC"}, screen.staticAddress ? 1 : 0, isSelected ? (screen.staticAddress ? 1 : 0) : -1);
        } else {
            const ui::TextBoxState &box = *FindTextBox(screen, field);
            bool focused = screen.typing && isSelected;
            ui::DrawTextBox(ui::Rect{controlX, panel.y + 3, CONTROL_WIDTH, 22}, box, focused, "PRESS A TO TYPE", field == Field::PASSWORD);
        }
        panel.y += ROW_HEIGHT;
    }
    return selectedRow;
}

// The status block at the right: a lamp for each step of the connection and a progress bar.
void DrawStatusBlock(const Screen &screen, const ui::Panel &panel)
{
    const ui::Theme &theme = ui::GetTheme();
    float x = panel.x + STATUS_X - PANEL.x;
    float width = panel.x + panel.width - x;
    float y = panel.y;
    ui::DrawSectionHeading(x, y, width, "STATUS");
    y += ui::SECTION_HEIGHT + 4;
    const char *names[STEP_COUNT] = {"NETWORK", "SERVER", "LOGIN"};
    std::string values[STEP_COUNT] = {screen.staticAddress ? screen.address.text : "DHCP", screen.url.text + ":" + screen.port.text, screen.login.text};
    for (int step = 0; step < STEP_COUNT; step++) {
        ui::Lamp lamp = screen.lamps[step];
        std::vector<ui::StatusLine> lines;
        if (lamp == ui::Lamp::WAITING)
            lines.push_back({"WAITING", theme.warning});
        else if (lamp == ui::Lamp::ON)
            lines.push_back({ui::ShortenText(values[step], static_cast<size_t>(width / 8) - 2), theme.text});
        else if (lamp == ui::Lamp::FAILED)
            lines.push_back({screen.failure, theme.error});
        y = ui::DrawStatus(x, y, width, names[step], lamp, lines);
        if (lines.empty())
            y += ui::GetTextHeight() + 4;
    }
    // While connecting the time gone; after it, the steps that were reached.
    float progress = static_cast<float>(std::count(std::begin(screen.lamps), std::end(screen.lamps), ui::Lamp::ON)) / STEP_COUNT;
    if (screen.connecting)
        progress = (ui::GetTime() - screen.connectStart) / (STEP_SECONDS * STEP_COUNT);
    ui::DrawProgressBar(ui::Rect{x, y + 6, width, 8}, std::clamp(progress, 0.0f, 1.0f));
}

std::vector<ui::Hint> FindHints(const Screen &screen)
{
    if (screen.typing) {
        std::vector<ui::Hint> hints = ui::GetKeyboardHints(screen.keyboard);
        hints.push_back({ui::PillGlyph("LT RT"), "CARET"});
        return hints;
    }
    if (screen.connecting || screen.dialog != Dialog::NONE)
        return {};
    std::vector<ui::Hint> hints{{ui::PillGlyph("UP DOWN"), "MOVE"}};
    Field field = SelectedField(screen);
    if (field == Field::MODE)
        hints.push_back({ui::PillGlyph("LEFT RIGHT"), "CHANGE"});
    else if (field == Field::CONNECT)
        hints.push_back({ui::GamepadGlyph(Button::A), "CONNECT"});
    else
        hints.push_back({ui::GamepadGlyph(Button::A), "TYPE"});
    hints.push_back({ui::GamepadGlyph(Button::BACK), "QUIT"});
    return hints;
}

void Draw(Screen &screen)
{
    ui::BeginFrame();
    UpdateConnection(screen);
    ui::Panel panel = ui::DrawPanel(PANEL);
    ui::Rect row = DrawForm(screen, panel);
    DrawStatusBlock(screen, panel);
    if (screen.typing) {
        // Under the row typed into when the keyboard fits there, else over it.
        ui::Rect keyboard = ui::PlaceKeyboard(screen.keyboard, PANEL, row.y + row.h + 6);
        if (keyboard.y + keyboard.h > PANEL.y + PANEL.h)
            keyboard.y = row.y - keyboard.h - 6;
        ui::DrawKeyboard(keyboard, screen.keyboard);
    }
    if (screen.dialog == Dialog::CONNECTED) {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::NOTICE;
        dialog.title = "CONNECTED";
        dialog.detail = screen.url.text + ":" + screen.port.text;
        ui::DrawDialog(PANEL, dialog);
    } else if (screen.dialog == Dialog::FAILED) {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::NOTICE;
        dialog.title = "NOT CONNECTED";
        dialog.detail = screen.failure;
        ui::DrawDialog(PANEL, dialog);
    }
    ui::DrawToast(screen.toast, WIDTH / 2, PANEL.y + PANEL.h - 34);
    ui::DrawHints(30, HINTS_Y, FindHints(screen));
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open(ui::PlainTheme()))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Screen screen;
    while (screen.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(screen, event.button);
        }
        Draw(screen);
    }
    ui::Close();
    return 0;
}
