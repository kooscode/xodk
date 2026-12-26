// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Gamepad buttons as events: each press and release of any game controller's buttons, in the order they happened, read
// straight from XODK's USB host and XID driver (<xodk/input/usb.hpp>, <xodk/input/xid.hpp>) without SDL. For menus and
// tools: a title that wants the sticks' and triggers' values reads the XID reports itself, or uses SDL's gamepads.
// XODK Dash reads its controllers this way. The C API is <xodk/input/gamepad.h>.
//
//     gamepad::Start();                            // starts the USB host and finds the pads plugged in
//     ...each frame:
//     gamepad::ButtonEvent event;
//     while (gamepad::NextButtonEvent(&event)) {
//         if (event.pressed && event.button == gamepad::Button::A)
//             ...
//     }
//     if (gamepad::IsHeld(gamepad::Button::BACK) && gamepad::IsHeld(gamepad::Button::START))
//         ...                                      // a chord: what is held now, whatever events were read
//     ...before launching another title:
//     gamepad::Stop();                             // leaves the USB controllers stopped for it
//
// An analog button (A, B, X, Y, BLACK, WHITE) counts as held past 0x20 of 0xFF, as SDL's gamepads take it; a trigger
// past half way; a stick direction past half way along it.

#pragma once

#include <cstdint>

namespace xodk::input::gamepad {

enum class Button : uint8_t {
    A,
    B,
    X,
    Y,
    BLACK,
    WHITE,
    START,
    BACK,
    DPAD_UP,
    DPAD_DOWN,
    DPAD_LEFT,
    DPAD_RIGHT,
    LEFT_TRIGGER,
    RIGHT_TRIGGER,
    LEFT_THUMB,   // the left stick pressed in
    RIGHT_THUMB,  // the right stick pressed in
    LEFT_STICK_UP,
    LEFT_STICK_DOWN,
    LEFT_STICK_LEFT,
    LEFT_STICK_RIGHT,
};
inline constexpr int BUTTON_COUNT = 20;

struct ButtonEvent {
    Button button;
    bool pressed;         // false: released
    int port;             // the controller port, 1 to 4 (0 when the pad is behind a hub the driver cannot place)
    bool repeat = false;  // a press repeated while the button is held (SetRepeat)
};

// What a button is: a digital button (A to Y, BLACK, WHITE, START, BACK, the D-pad, a stick pressed in), a trigger
// pulled past half way, or a stick pushed past half way in a direction.
enum class ButtonKind : uint8_t {
    BUTTON,
    TRIGGER,
    STICK,
};

[[nodiscard]] ButtonKind GetButtonKind(Button button);

// Starts the USB host and the XID driver. With waitForPads it waits (at least 0.7 s, at most 2 s) until the pads
// plugged in are there, so the first presses are not missed; without, it returns at once and the pads arrive as they
// are found. Calling it again does nothing.
void Start(bool waitForPads = true);

// Stops the USB host, so the next title finds the USB controllers stopped. Start registers it as an exit step
// (xodk::title::AddExitStep), so launching a title or rebooting calls it by itself.
void Stop();

// The next press or release, oldest first; false when there is none. Reads the pads when the events read before are
// all taken, so call it until it returns false each frame. A pad pulled out releases what it held.
[[nodiscard]] bool NextButtonEvent(ButtonEvent *event);

// Repeats a held D-pad or left-stick direction as presses (with repeat set): the first after delayMilliseconds, then
// one every intervalMilliseconds, so a list scrolls while the button is held. 0 turns it off (the default; ui::Open
// sets 400 and 60).
void SetRepeat(int delayMilliseconds, int intervalMilliseconds);

// A button's bit in the masks GetHeldButtons returns.
[[nodiscard]] constexpr uint32_t MakeButtonMask(Button button)
{
    return 1u << static_cast<uint32_t>(button);
}

// The buttons held now, a bit each (MakeButtonMask), on any pad or on the pad of one controller port (1 to 4): for
// chords (BACK and START together) and for a button held while the title starts. They come from each pad's newest
// report, by the thresholds the events use, without taking it from the events: so they are right as soon as the
// pads are there (after Start with waitForPads, before any event was read), and NextButtonEvent still gives every
// press and release. 0 before Start, and for a pad that has sent no report yet. A pad plugged in later counts once
// NextButtonEvent or CountControllers has found it.
[[nodiscard]] uint32_t GetHeldButtons();
[[nodiscard]] uint32_t GetHeldButtons(int port);

// Whether button is held now, on any pad or on the pad of one controller port (GetHeldButtons).
[[nodiscard]] bool IsHeld(Button button);
[[nodiscard]] bool IsHeld(Button button, int port);

// How many game controllers are plugged in (the pads' hubs are walked first when it is time to).
[[nodiscard]] int CountControllers();

// The name of a button as a legend shows it: "A", "START", "LT", "D-PAD UP".
[[nodiscard]] const char *DescribeButton(Button button);

}  // namespace xodk::input::gamepad
