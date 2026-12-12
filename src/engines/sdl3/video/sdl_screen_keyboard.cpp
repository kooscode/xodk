// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL's on-screen keyboard on the console: SDL_StartTextInput shows it (the console has no keyboard, so SDL shows it
// by itself), SDL_StopTextInput hides it. Any pad types on it: the D-pad (or the left stick) moves over the keys, A
// types the key (SDL_EVENT_TEXT_INPUT, or a key event for the backspace and enter keys), B is backspace, X a space (a
// dot on the address and IPv4 layouts), Y shift, START enter, the triggers the left and right arrow keys, and BACK
// closes it. While it is shown, it takes the pads' input reports and holds them back from SDL's joystick driver, so
// the title's gamepads see no new input. The text
// goes to the title, which shows it, as with a physical keyboard; the keyboard draws no copy of it, so a password is
// never on screen through the keyboard.
//
// The toggle button (BLACK, or the one XODK_KEYBOARD_TOGGLE_BUTTON names; "none" for no toggle) hides the keyboard and
// shows it again while the text input stays active, so the player can see the whole screen; BACK hides it too, as a
// cancel. Hidden, it takes no reports: it watches the toggle in the pads' newest reports (xid::PeekReport), so the
// title's gamepads get all their input. The press that shows it again is normally not seen by the title: the video
// driver's pump runs before SDL's joystick update, so the keyboard shows and holds the reports back first; a title
// that updates its joysticks itself between pumps may see it. The buttons held as the keyboard hides (the press that
// hid it) are still taken until they are let go, so the title does not see them either. Without active text input
// the button is the title's.
//
// Its layout follows the text input properties (SDL_StartTextInputWithProperties): letters and digits for text, the
// same with @ . _ - on the first page for e-mail addresses and user names, : / . - and "https://" for web addresses
// (XODK_URL_PROPERTY), a keypad of digits for numbers and PINs, and digits with a dot for IPv4 addresses
// (XODK_IPV4_PROPERTY with a number type). SDL_CAPITALIZE_LETTERS starts it shifted.
//
// It is drawn over the screen: after each copy of the window's surface to the screen, and, while SDL's renderer runs,
// by the renderer with the GPU into each frame it presents (the frame overlay), so every frame shown carries it. When
// the GPU shows frames without SDL's renderer (OpenGL ES, the title's own drawing), it is drawn into the frame on screen
// at each event pump.

#include "video/sdl_video.h"
#include "joystick/sdl_joystick.h"
#include "input/screen_keyboard/screen_keyboard.h"

extern "C" {
#include <../src/events/SDL_keyboard_c.h>
}

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/video.hpp>
#include <span>
#include <string>
#include <string_view>

namespace xodk::graphics::sdl {

namespace {

// The XODK text input properties (booleans), named in the SDK's docs/sdl3.md: a web address layout for a text type, an
// IPv4 address keypad for a number type.
constexpr const char *XODK_URL_PROPERTY = "XODK.textinput.url";
constexpr const char *XODK_IPV4_PROPERTY = "XODK.textinput.ipv4";

// --- The keys (the layouts are shared with XODK's widgets: src/input/screen_keyboard)

using input::screen_keyboard::Key;
using input::screen_keyboard::KeyAction;
using input::screen_keyboard::Layout;
using input::screen_keyboard::LayoutKind;
using input::screen_keyboard::PlacedKey;

// The layout for a text input's properties.
const Layout &LayoutFor(SDL_PropertiesID properties)
{
    switch (SDL_GetTextInputType(properties)) {
    case SDL_TEXTINPUT_TYPE_TEXT_EMAIL:
    case SDL_TEXTINPUT_TYPE_TEXT_USERNAME:
        return input::screen_keyboard::GetLayout(LayoutKind::EMAIL);
    case SDL_TEXTINPUT_TYPE_NUMBER:
    case SDL_TEXTINPUT_TYPE_NUMBER_PASSWORD_HIDDEN:
    case SDL_TEXTINPUT_TYPE_NUMBER_PASSWORD_VISIBLE:
        return input::screen_keyboard::GetLayout(SDL_GetBooleanProperty(properties, XODK_IPV4_PROPERTY, false) ? LayoutKind::IPV4 : LayoutKind::NUMBER);
    default:
        return input::screen_keyboard::GetLayout(SDL_GetBooleanProperty(properties, XODK_URL_PROPERTY, false) ? LayoutKind::URL : LayoutKind::TEXT);
    }
}

// --- The toggle button

// A value of the toggle hint, the button it names and the button's name on the keyboard.
struct ToggleButton {
    const char *hintValue;
    uint32_t button;
    const char *name;
};

constexpr std::array<ToggleButton, 7> TOGGLE_BUTTONS = {{
    {"black", PAD_BLACK, "BLACK"},
    {"white", PAD_WHITE, "WHITE"},
    {"back", PAD_BACK, "BACK"},
    {"start", PAD_START, "START"},
    {"left_thumb", PAD_LEFT_THUMB, "LEFT STICK"},
    {"right_thumb", PAD_RIGHT_THUMB, "RIGHT STICK"},
    {"none", 0, ""},
}};

constexpr const ToggleButton *DEFAULT_TOGGLE = &TOGGLE_BUTTONS[0];

// The toggle button a value of the hint names (in any case): the default for no value or one it does not know.
const ToggleButton *ToggleButtonOf(const char *value)
{
    if (value == nullptr || value[0] == '\0')
        return DEFAULT_TOGGLE;
    for (const ToggleButton &toggle : TOGGLE_BUTTONS) {
        if (SDL_strcasecmp(value, toggle.hintValue) == 0)
            return &toggle;
    }
    debug::output::Print("SDL on-screen keyboard: %s \"%s\" names no button; the toggle stays %s\n", KEYBOARD_TOGGLE_HINT, value, DEFAULT_TOGGLE->name);
    return DEFAULT_TOGGLE;
}

// The toggle button, set by the hint's callback on the thread that sets the hint.
std::atomic<const ToggleButton *> currentToggle{DEFAULT_TOGGLE};
bool followingToggleHint = false;

const ToggleButton &CurrentToggle()
{
    return *currentToggle.load(std::memory_order_relaxed);
}

void SDLCALL ToggleHintChanged(void *, const char *, const char *, const char *newValue)
{
    currentToggle.store(ToggleButtonOf(newValue), std::memory_order_relaxed);
}

// What the lines naming the pad's buttons say about the toggle: nothing (none, or BACK, which closes the keyboard
// anyway), "hide" in place of START's "enter" (the toggle wins over the keyboard's own use of the button), or "hide"
// after the layout's last line when it fits there, else on a line of its own.
enum class TogglePlace : uint8_t { NONE, IN_PLACE_OF_ENTER, AFTER_LAST_LINE, OWN_LINE };

constexpr std::string_view CONTROL_GAP = "  ";
constexpr std::string_view ENTER_CONTROL = "START enter";
constexpr std::string_view TOGGLE_ACTION = " hide";

// --- The look

constexpr int SCREEN_MARGIN = 20;
constexpr int PADDING = 10;
constexpr int KEY_GAP = 4;
constexpr int KEY_HEIGHT = 30;
constexpr int TEXT_SCALE = 2;
constexpr int CONTROLS_LINE_GAP = 4;

// --- The keyboard's state

struct Keyboard {
    bool shown = false;
    const Layout *layout = &input::screen_keyboard::GetLayout(LayoutKind::TEXT);
    // The selected key: its row, and a column it spans.
    int row = 1;
    int column = 0;
    bool shifted = false;
    PadPresses presses;
    // The buttons held on the pads at the last look.
    uint32_t held = 0;
    // The toggle button the image names.
    const ToggleButton *drawnToggle = DEFAULT_TOGGLE;
    // While hidden: the buttons held as it hid, still taken from the pads until they are let go; the toggle button
    // watched (null when none is) and whether it was held in the pads' newest reports at the last look.
    uint32_t heldAtHide = 0;
    const ToggleButton *watchedToggle = nullptr;
    bool toggleHeld = false;
    // The keyboard drawn in the screen's format and size, made again when it changes, and where it goes on screen.
    SDL_Surface *image = nullptr;
    bool imageCurrent = false;
    SDL_Point position{0, 0};
    bool atTop = false;
    // Changes each time the image is drawn again, for the renderer's copy of it.
    uint32_t generation = 0;
};

Keyboard keyboard;

// The key of row that spans column (the row's last key past its end).
PlacedKey KeyAt(int row, int column)
{
    return input::screen_keyboard::KeyAt(*keyboard.layout, row, column);
}

int RowCount()
{
    return static_cast<int>(keyboard.layout->rows.size());
}

// --- Drawing

int KeyWidth(int width)
{
    int columns = keyboard.layout->columns;
    return (width - 2 * PADDING - (columns - 1) * KEY_GAP) / columns;
}

// Where the toggle button is named on an image width pixels wide.
TogglePlace PlaceOfToggle(int width)
{
    const ToggleButton &toggle = *keyboard.drawnToggle;
    if (toggle.button == 0 || toggle.button == PAD_BACK)
        return TogglePlace::NONE;
    if (toggle.button == PAD_START)
        return TogglePlace::IN_PLACE_OF_ENTER;
    int joinedWidth = TextWidth(keyboard.layout->controls.back(), 1) + TextWidth(CONTROL_GAP, 1) + TextWidth(toggle.name, 1) + TextWidth(TOGGLE_ACTION, 1);
    return joinedWidth <= width - 2 * PADDING ? TogglePlace::AFTER_LAST_LINE : TogglePlace::OWN_LINE;
}

int ControlsHeight(int width)
{
    auto lines = static_cast<int>(keyboard.layout->controls.size());
    if (PlaceOfToggle(width) == TogglePlace::OWN_LINE)
        lines++;
    return lines * GLYPH_SIZE + (lines - 1) * CONTROLS_LINE_GAP;
}

int ImageHeight(int width)
{
    return 2 * PADDING + RowCount() * (KEY_HEIGHT + KEY_GAP) + ControlsHeight(width);
}

void DrawKey(SDL_Surface *image, int row, const PlacedKey &placed, bool selected)
{
    int keyWidth = KeyWidth(image->w);
    int columns = placed.key->columns;
    SDL_Rect rectangle{PADDING + placed.firstColumn * (keyWidth + KEY_GAP), PADDING + row * (KEY_HEIGHT + KEY_GAP),
                       columns * keyWidth + (columns - 1) * KEY_GAP, KEY_HEIGHT};
    bool lit = placed.key->action == KeyAction::SHIFT && keyboard.shifted;
    Uint32 fill = selected ? SDL_MapSurfaceRGB(image, 205, 202, 53) : SDL_MapSurfaceRGB(image, 105, 102, 99);
    Uint32 text = selected ? SDL_MapSurfaceRGB(image, 32, 32, 32) : SDL_MapSurfaceRGB(image, 230, 230, 230);
    Uint32 border = lit ? SDL_MapSurfaceRGB(image, 205, 202, 53) : SDL_MapSurfaceRGB(image, 140, 135, 129);
    DrawFrame(image, rectangle, fill, border, lit ? 2 : 1);
    std::string_view label = placed.key->label;
    if (label.empty())
        label = keyboard.shifted ? placed.key->shiftedText : placed.key->text;
    int scale = TextWidth(label, TEXT_SCALE) <= rectangle.w - 4 ? TEXT_SCALE : 1;
    DrawText(image, rectangle.x + (rectangle.w - TextWidth(label, scale)) / 2, rectangle.y + (rectangle.h - GLYPH_SIZE * scale) / 2, label, scale,
             text);
}

void DrawImage(SDL_Surface *image)
{
    SDL_FillSurfaceRect(image, nullptr, SDL_MapSurfaceRGB(image, 56, 54, 53));
    for (int row = 0; row < RowCount(); row++) {
        int firstColumn = 0;
        for (const Key &key : keyboard.layout->rows[static_cast<size_t>(row)]) {
            PlacedKey placed{&key, firstColumn};
            bool selected = row == keyboard.row && KeyAt(row, keyboard.column).key == &key;
            DrawKey(image, row, placed, selected);
            firstColumn += key.columns;
        }
    }
    Uint32 controlsColor = SDL_MapSurfaceRGB(image, 170, 166, 160);
    TogglePlace place = PlaceOfToggle(image->w);
    std::string toggleControl = std::string(keyboard.drawnToggle->name) + std::string(TOGGLE_ACTION);
    int y = image->h - PADDING - ControlsHeight(image->w);
    std::span<const std::string_view> controls = keyboard.layout->controls;
    for (size_t index = 0; index < controls.size(); index++) {
        std::string line(controls[index]);
        size_t enter = line.find(ENTER_CONTROL);
        if (place == TogglePlace::IN_PLACE_OF_ENTER && enter != std::string::npos)
            line.replace(enter, ENTER_CONTROL.size(), toggleControl);
        if (place == TogglePlace::AFTER_LAST_LINE && index + 1 == controls.size())
            line += std::string(CONTROL_GAP) + toggleControl;
        DrawText(image, (image->w - TextWidth(line, 1)) / 2, y, line, 1, controlsColor);
        y += GLYPH_SIZE + CONTROLS_LINE_GAP;
    }
    if (place == TogglePlace::OWN_LINE)
        DrawText(image, (image->w - TextWidth(toggleControl, 1)) / 2, y, toggleControl, 1, controlsColor);
}

// The keyboard's place: at the bottom of the screen, or at the top when the title's text area is in the bottom half.
SDL_Point PositionOn(int screenWidth, int screenHeight, int width, int height)
{
    int y = screenHeight - SCREEN_MARGIN - height;
    keyboard.atTop = false;
    SDL_Window *window = SDL_GetKeyboardFocus();
    if (window != nullptr && window->text_input_rect.w > 0 && window->text_input_rect.y + window->text_input_rect.h > screenHeight / 2) {
        y = SCREEN_MARGIN;
        keyboard.atTop = true;
    }
    return SDL_Point{(screenWidth - width) / 2, y};
}

// Makes the keyboard's image (in format, for a screen of the size given) again when the keys or the screen changed, and
// places it; false when there is no memory for it.
bool PrepareImage(int screenWidth, int screenHeight, SDL_PixelFormat format)
{
    int width = std::min(screenWidth - 2 * SCREEN_MARGIN, keyboard.layout->maximumWidth);
    int height = ImageHeight(width);
    if (keyboard.image != nullptr && (keyboard.image->format != format || keyboard.image->w != width || keyboard.image->h != height)) {
        SDL_DestroySurface(keyboard.image);
        keyboard.image = nullptr;
    }
    if (keyboard.image == nullptr) {
        keyboard.image = SDL_CreateSurface(width, height, format);
        if (keyboard.image == nullptr)
            return false;
        keyboard.imageCurrent = false;
    }
    if (!keyboard.imageCurrent) {
        DrawImage(keyboard.image);
        keyboard.imageCurrent = true;
        keyboard.generation++;
    }
    keyboard.position = PositionOn(screenWidth, screenHeight, width, height);
    return true;
}

// Draws the keyboard on screen, making its image again first when the keys or the screen changed.
void DrawOn(SDL_Surface *screen)
{
    if (!PrepareImage(screen->w, screen->h, screen->format))
        return;
    SDL_Rect destination{keyboard.position.x, keyboard.position.y, keyboard.image->w, keyboard.image->h};
    SDL_BlitSurface(keyboard.image, nullptr, screen, &destination);
}

// The frame overlay's source: the keyboard, for SDL's renderer to draw into the frame it presents.
bool KeyboardOverFrame(int screenWidth, int screenHeight, FrameOverlay *overlay)
{
    if (!keyboard.shown)
        return false;
    SDL_PixelFormat format = FormatOfDepth(video::GetMode().bitsPerPixel);
    if (!PrepareImage(screenWidth, screenHeight, format))
        return false;
    overlay->image = keyboard.image;
    overlay->position = keyboard.position;
    overlay->generation = keyboard.generation;
    return true;
}

// Draws the keyboard on the screen now, unless SDL's renderer draws it into each frame it presents.
void DrawOnScreen()
{
    if (RendererDrawsFrameOverlay())
        return;
    SDL_Surface *screen = WrapScreen();
    if (screen == nullptr)
        return;
    DrawOn(screen);
    FlushScreen();
    SDL_DestroySurface(screen);
}

// Where the keyboard was drawn last, or an empty rectangle.
SDL_Rect AreaOnScreen()
{
    if (keyboard.image == nullptr)
        return SDL_Rect{0, 0, 0, 0};
    return SDL_Rect{keyboard.position.x, keyboard.position.y, keyboard.image->w, keyboard.image->h};
}

// Takes what the keyboard drew in area off the screen: the window's surface is copied again (with what is shown over
// it now), a renderer draws over it with its next frame, and a screen without either is cleared there.
void EraseFromScreen(const SDL_Rect &area)
{
    if (IsGpuShowingFrames() || RedrawWindowSurface() || area.w == 0)
        return;
    SDL_Surface *screen = WrapScreen();
    if (screen == nullptr)
        return;
    SDL_FillSurfaceRect(screen, &area, SDL_MapSurfaceRGB(screen, 0, 0, 0));
    FlushScreen();
    SDL_DestroySurface(screen);
}

// Takes the layout and the shift a text input's properties ask for, with the first key of the layout's start row
// selected.
void ApplyProperties(SDL_PropertiesID properties)
{
    keyboard.layout = &LayoutFor(properties);
    keyboard.row = keyboard.layout->startRow;
    keyboard.column = 0;
    keyboard.shifted = keyboard.layout->shifts && SDL_GetTextInputCapitalization(properties) == SDL_CAPITALIZE_LETTERS;
    keyboard.imageCurrent = false;
}

// --- Typing

void Type(std::string_view text)
{
    std::array<char, 16> terminated{};
    size_t length = std::min(text.size(), terminated.size() - 1);
    std::copy_n(text.data(), length, terminated.data());
    SDL_SendKeyboardText(terminated.data());
}

void PressKey(SDL_Scancode scancode)
{
    SDL_SendKeyboardKeyAutoRelease(0, scancode);
}

void ToggleShift()
{
    if (!keyboard.layout->shifts)
        return;
    keyboard.shifted = !keyboard.shifted;
    keyboard.imageCurrent = false;
}

void PressSelectedKey()
{
    const Key &key = *KeyAt(keyboard.row, keyboard.column).key;
    switch (key.action) {
    case KeyAction::TYPE:
        Type(keyboard.shifted ? key.shiftedText : key.text);
        break;
    case KeyAction::SHIFT:
        ToggleShift();
        break;
    case KeyAction::BACKSPACE:
        PressKey(SDL_SCANCODE_BACKSPACE);
        break;
    case KeyAction::ENTER:
        PressKey(SDL_SCANCODE_RETURN);
        break;
    }
}

// Moves over the keys, wrapping at the edges: up and down keep the column, left and right step to the next key.
void Move(uint32_t pressed)
{
    using input::screen_keyboard::Move;
    input::screen_keyboard::Selection selection{keyboard.row, keyboard.column};
    for (auto [bit, move] : {std::pair{PAD_UP, Move::UP}, std::pair{PAD_DOWN, Move::DOWN}, std::pair{PAD_LEFT, Move::LEFT}, std::pair{PAD_RIGHT, Move::RIGHT}}) {
        if ((pressed & bit) != 0)
            selection = input::screen_keyboard::MoveSelection(*keyboard.layout, selection, move);
    }
    if (selection.row != keyboard.row || selection.column != keyboard.column) {
        keyboard.row = selection.row;
        keyboard.column = selection.column;
        keyboard.imageCurrent = false;
    }
}

// Whether the keyboard takes the pads' reports (shown, or hidden with buttons still held), and so holds them back from
// SDL's joysticks: a report that came between the keyboard's read and theirs would otherwise reach the title too.
void HoldReportsWhileTaking()
{
    input::sdl::HoldGameControllerReports(input::sdl::ReportHolder::SCREEN_KEYBOARD, keyboard.shown || keyboard.heldAtHide != 0);
}

// Shows the keyboard with the layout it has. The buttons held now (the press that showed it) count once they are let go.
void Show()
{
    StartPads();
    keyboard.held = PeekPads();
    keyboard.presses.Ignore(keyboard.held);
    keyboard.heldAtHide = 0;
    keyboard.watchedToggle = nullptr;
    if (keyboard.drawnToggle != &CurrentToggle()) {
        keyboard.drawnToggle = &CurrentToggle();
        keyboard.imageCurrent = false;
    }
    keyboard.shown = true;
    HoldReportsWhileTaking();
    SetFrameOverlaySource(FrameOverlayLayer::SCREEN_KEYBOARD, KeyboardOverFrame);
    DrawOnScreen();
}

// Takes the keyboard off the screen. The buttons held on it now are still taken from the pads until they are let go.
void Hide()
{
    keyboard.shown = false;
    keyboard.heldAtHide = keyboard.held;
    HoldReportsWhileTaking();
    EraseFromScreen(AreaOnScreen());
}

// The window while its text input is active, else null.
SDL_Window *TextInputWindow()
{
    SDL_Window *window = SDL_GetKeyboardFocus();
    if (window == nullptr || !SDL_TextInputActive(window))
        return nullptr;
    return window;
}

// Whether SDL shows the screen keyboard with text input (SDL_HINT_ENABLE_SCREEN_KEYBOARD; "auto", the default, while no
// keyboard is plugged in), as SDL_StartTextInput decides.
bool ScreenKeyboardWanted()
{
    const char *hint = SDL_GetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD);
    if (hint == nullptr || SDL_strcasecmp(hint, "auto") == 0)
        return !SDL_HasKeyboard();
    return SDL_GetHintBoolean(SDL_HINT_ENABLE_SCREEN_KEYBOARD, false);
}

// The keyboard while it is shown: reads the pads into keys and moves; the toggle button and BACK hide it.
void PumpShown()
{
    const ToggleButton &toggle = CurrentToggle();
    if (keyboard.drawnToggle != &toggle) {
        // The image names the new toggle; it may have a line less, so the old one comes off the screen first.
        SDL_Rect oldArea = AreaOnScreen();
        keyboard.drawnToggle = &toggle;
        keyboard.imageCurrent = false;
        EraseFromScreen(oldArea);
    }
    keyboard.held = ReadPads();
    uint32_t pressed = keyboard.presses.Update(keyboard.held, SDL_GetTicks());
    uint32_t hiding = pressed & (toggle.button | PAD_BACK);
    pressed &= ~toggle.button;
    Move(pressed);
    if ((pressed & PAD_A) != 0)
        PressSelectedKey();
    if ((pressed & PAD_B) != 0)
        PressKey(SDL_SCANCODE_BACKSPACE);
    if ((pressed & PAD_X) != 0 && !keyboard.layout->spaceText.empty())
        Type(keyboard.layout->spaceText);
    if ((pressed & PAD_Y) != 0)
        ToggleShift();
    if ((pressed & PAD_START) != 0)
        PressKey(SDL_SCANCODE_RETURN);
    if ((pressed & PAD_LEFT_TRIGGER) != 0)
        PressKey(SDL_SCANCODE_LEFT);
    if ((pressed & PAD_RIGHT_TRIGGER) != 0)
        PressKey(SDL_SCANCODE_RIGHT);
    if (hiding != 0) {
        Hide();
        SDL_SendScreenKeyboardHidden();
        return;
    }
    // Each frame the GPU shows is drawn without the keyboard; the window's surface keeps it until the keys change.
    if (IsGpuShowingFrames() || !keyboard.imageCurrent)
        DrawOnScreen();
}

// The keyboard while it is hidden: the buttons held as it hid are taken from the pads until they are let go; then,
// while the window's text input is active, the toggle button is watched in the pads' newest reports without taking
// them. True when its press showed the keyboard again.
bool WatchWhileHidden()
{
    if (keyboard.heldAtHide != 0) {
        keyboard.heldAtHide &= ReadPads();
        HoldReportsWhileTaking();
        return false;
    }
    const ToggleButton &toggle = CurrentToggle();
    if (toggle.button == 0 || TextInputWindow() == nullptr) {
        keyboard.watchedToggle = nullptr;
        return false;
    }
    bool held = (PeekPads() & toggle.button) != 0;
    // The first look after the watch starts (or the button changes) only learns whether the button is held.
    bool pressed = keyboard.watchedToggle == &toggle && held && !keyboard.toggleHeld;
    keyboard.watchedToggle = &toggle;
    keyboard.toggleHeld = held;
    return pressed && PressScreenKeyboardToggle();
}

}  // namespace

void StartScreenKeyboard()
{
    if (followingToggleHint)
        return;
    // Runs the callback with the hint's value now.
    followingToggleHint = SDL_AddHintCallback(KEYBOARD_TOGGLE_HINT, ToggleHintChanged, nullptr);
}

void StopScreenKeyboard()
{
    if (followingToggleHint)
        SDL_RemoveHintCallback(KEYBOARD_TOGGLE_HINT, ToggleHintChanged, nullptr);
    followingToggleHint = false;
}

bool PressScreenKeyboardToggle()
{
    if (CurrentToggle().button == 0)
        return false;
    if (keyboard.shown) {
        Hide();
        SDL_SendScreenKeyboardHidden();
        return true;
    }
    SDL_Window *window = TextInputWindow();
    if (window == nullptr || !ScreenKeyboardWanted())
        return false;
    // SDL keeps a copy of the text input's properties with the window. The selection and shift stay with the layout.
    if (&LayoutFor(window->text_input_props) != keyboard.layout)
        ApplyProperties(window->text_input_props);
    Show();
    SDL_SendScreenKeyboardShown();
    return true;
}

const char *ScreenKeyboardToggleName()
{
    return CurrentToggle().name;
}

bool HasScreenKeyboardSupport(SDL_VideoDevice *)
{
    return true;
}

void ShowScreenKeyboard(SDL_VideoDevice *, SDL_Window *, SDL_PropertiesID properties)
{
    if (!keyboard.shown) {
        ApplyProperties(properties);
        Show();
    }
    SDL_SendScreenKeyboardShown();
}

void SetScreenKeyboardProperties(SDL_VideoDevice *, SDL_Window *, SDL_PropertiesID properties)
{
    if (!keyboard.shown || &LayoutFor(properties) == keyboard.layout)
        return;
    // The old layout comes off the screen as the new one goes on: it may be smaller.
    SDL_Rect oldArea = AreaOnScreen();
    ApplyProperties(properties);
    EraseFromScreen(oldArea);
    DrawOnScreen();
}

void HideScreenKeyboard(SDL_VideoDevice *, SDL_Window *)
{
    if (keyboard.shown)
        Hide();
    SDL_SendScreenKeyboardHidden();
}

void ResetScreenKeyboard()
{
    keyboard.heldAtHide = 0;
    keyboard.watchedToggle = nullptr;
    if (keyboard.shown) {
        keyboard.shown = false;
        SDL_SendScreenKeyboardHidden();
    }
    HoldReportsWhileTaking();
    if (keyboard.image != nullptr) {
        SDL_DestroySurface(keyboard.image);
        keyboard.image = nullptr;
    }
}

bool IsScreenKeyboardAtTop()
{
    return keyboard.shown && keyboard.atTop;
}

void PumpScreenKeyboard()
{
    // When the toggle shows the keyboard, PumpShown reads the pads at once: the report with the press is taken before
    // SDL's joystick update in this pump.
    if (!keyboard.shown && !WatchWhileHidden())
        return;
    PumpShown();
}

void DrawScreenKeyboardOver(SDL_Surface *screen)
{
    if (keyboard.shown)
        DrawOn(screen);
}

}  // namespace xodk::graphics::sdl
