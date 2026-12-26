// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests the held state of the gamepad events (gamepad::IsHeld, GetHeldButtons; <xodk/input/gamepad.hpp>) in xemu or
// on a console, with a pad on port 1 that holds A and the right trigger from before the title starts and lets go of
// both within 60 s (in xemu: `xodk pad down A`, `xodk pad trigger RIGHT 1`, the title deployed, then `xodk pad
// release`). What is held is checked before any event is read, the events must still give both presses, and after
// the release nothing is held. Each check prints "gamepad_held: PASS|FAIL <check> (<detail>)" to the debug output,
// then "gamepad_held: done, P passed, F failed".

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <xodk.h>
#include <xodk.hpp>

namespace gamepad = xodk::input::gamepad;

namespace {

using Clock = std::chrono::steady_clock;
using gamepad::Button;

constexpr uint32_t HELD_AT_START = gamepad::MakeButtonMask(Button::A) | gamepad::MakeButtonMask(Button::RIGHT_TRIGGER);
constexpr auto RELEASE_LIMIT = std::chrono::seconds(60);

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    xodk::debug::output::Print("gamepad_held: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

void CheckMask(uint32_t mask, uint32_t expected, const char *check)
{
    char detail[64];
    std::snprintf(detail, sizeof(detail), "0x%05lX, expected 0x%05lX", static_cast<unsigned long>(mask), static_cast<unsigned long>(expected));
    Report(mask == expected, check, detail);
}

}  // namespace

int main()
{
    xodk::debug::output::Print("gamepad_held: start\n");
    CheckMask(gamepad::GetHeldButtons(), 0, "nothing is held before the gamepads start");
    gamepad::Start();

    // Before any event is read: what the pad held when the title started.
    CheckMask(gamepad::GetHeldButtons(), HELD_AT_START, "the buttons held at the start are held");
    Report(gamepad::IsHeld(Button::A) && gamepad::IsHeld(Button::RIGHT_TRIGGER), "IsHeld gives each of them", "A and the right trigger");
    Report(!gamepad::IsHeld(Button::B) && !gamepad::IsHeld(Button::LEFT_TRIGGER), "and no other button", "B and the left trigger");
    CheckMask(gamepad::GetHeldButtons(1), HELD_AT_START, "port 1 holds them");
    CheckMask(gamepad::GetHeldButtons(2), 0, "port 2 holds nothing");
    Report(gamepad::IsHeld(Button::A, 1) && !gamepad::IsHeld(Button::A, 2), "IsHeld tells the ports apart", "");
    CheckMask(xodk_gamepad_get_held_buttons(), HELD_AT_START, "the C interface gives the same mask");
    CheckMask(xodk_gamepad_get_held_buttons_on_port(1), XODK_GAMEPAD_BUTTON_MASK(XODK_GAMEPAD_A) | XODK_GAMEPAD_BUTTON_MASK(XODK_GAMEPAD_RIGHT_TRIGGER),
              "and the same by port");
    Report(xodk_gamepad_is_held(XODK_GAMEPAD_A) && xodk_gamepad_is_held_on_port(XODK_GAMEPAD_RIGHT_TRIGGER, 1)
               && !xodk_gamepad_is_held_on_port(XODK_GAMEPAD_A, 3),
           "and the same buttons", "");

    // The held state took no report from the events: both presses still come.
    uint32_t pressed = 0;
    gamepad::ButtonEvent event;
    while (gamepad::NextButtonEvent(&event)) {
        if (event.pressed)
            pressed |= gamepad::MakeButtonMask(event.button);
    }
    CheckMask(pressed, HELD_AT_START, "the events still give their presses");
    CheckMask(gamepad::GetHeldButtons(), HELD_AT_START, "they are still held after the events were read");

    // Until the pad lets go: the held state follows it without the events being read, then the events give the releases.
    xodk::debug::output::Print("gamepad_held: waiting for the release\n");
    Clock::time_point start = Clock::now();
    while (gamepad::GetHeldButtons() != 0 && Clock::now() - start < RELEASE_LIMIT)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CheckMask(gamepad::GetHeldButtons(), 0, "nothing is held after the release");
    Report(!gamepad::IsHeld(Button::A) && !gamepad::IsHeld(Button::RIGHT_TRIGGER, 1), "IsHeld follows", "");
    uint32_t released = 0;
    while (gamepad::NextButtonEvent(&event)) {
        if (!event.pressed)
            released |= gamepad::MakeButtonMask(event.button);
    }
    CheckMask(released, HELD_AT_START, "the events give both releases");
    gamepad::Stop();
    CheckMask(gamepad::GetHeldButtons(), 0, "nothing is held after the gamepads stop");

    xodk::debug::output::Print("gamepad_held: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
