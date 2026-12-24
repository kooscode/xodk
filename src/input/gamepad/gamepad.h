// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/input/gamepad.hpp>: each press and release of any game controller's buttons as an event. Each
// function calls its C++ twin.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum xodk_gamepad_button {
    XODK_GAMEPAD_A = 0,
    XODK_GAMEPAD_B = 1,
    XODK_GAMEPAD_X = 2,
    XODK_GAMEPAD_Y = 3,
    XODK_GAMEPAD_BLACK = 4,
    XODK_GAMEPAD_WHITE = 5,
    XODK_GAMEPAD_START = 6,
    XODK_GAMEPAD_BACK = 7,
    XODK_GAMEPAD_DPAD_UP = 8,
    XODK_GAMEPAD_DPAD_DOWN = 9,
    XODK_GAMEPAD_DPAD_LEFT = 10,
    XODK_GAMEPAD_DPAD_RIGHT = 11,
    XODK_GAMEPAD_LEFT_TRIGGER = 12,
    XODK_GAMEPAD_RIGHT_TRIGGER = 13,
    XODK_GAMEPAD_LEFT_THUMB = 14,
    XODK_GAMEPAD_RIGHT_THUMB = 15,
    XODK_GAMEPAD_LEFT_STICK_UP = 16,
    XODK_GAMEPAD_LEFT_STICK_DOWN = 17,
    XODK_GAMEPAD_LEFT_STICK_LEFT = 18,
    XODK_GAMEPAD_LEFT_STICK_RIGHT = 19,
} xodk_gamepad_button;

typedef struct xodk_gamepad_button_event {
    xodk_gamepad_button button;
    bool pressed;  // false: released
    int port;      // 1 to 4
    bool repeat;   // a held direction repeated (xodk_gamepad_set_repeat)
} xodk_gamepad_button_event;

typedef enum xodk_gamepad_button_kind {
    XODK_GAMEPAD_KIND_BUTTON = 0,
    XODK_GAMEPAD_KIND_TRIGGER = 1,
    XODK_GAMEPAD_KIND_STICK = 2,
} xodk_gamepad_button_kind;

xodk_gamepad_button_kind xodk_gamepad_get_button_kind(xodk_gamepad_button button);
void xodk_gamepad_start(void);
// Without waiting for the pads plugged in.
void xodk_gamepad_start_without_waiting(void);
void xodk_gamepad_stop(void);
bool xodk_gamepad_next_button_event(xodk_gamepad_button_event *event);
void xodk_gamepad_set_repeat(int delay_milliseconds, int interval_milliseconds);
// A button's bit in the masks xodk_gamepad_get_held_buttons returns.
#define XODK_GAMEPAD_BUTTON_MASK(button) (1u << (button))
// The buttons held now, a bit each, on any pad or on the pad of one controller port (1 to 4); gamepad.hpp's
// GetHeldButtons and IsHeld.
uint32_t xodk_gamepad_get_held_buttons(void);
uint32_t xodk_gamepad_get_held_buttons_on_port(int port);
bool xodk_gamepad_is_held(xodk_gamepad_button button);
bool xodk_gamepad_is_held_on_port(xodk_gamepad_button button, int port);
int xodk_gamepad_count_controllers(void);
const char *xodk_gamepad_describe_button(xodk_gamepad_button button);

#ifdef __cplusplus
}
#endif
