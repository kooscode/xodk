// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The on-screen keyboard's layouts and its moves over the keys, shared by SDL's on-screen keyboard
// (src/engines/sdl3/video/sdl_screen_keyboard.cpp) and XODK's widgets (ui::Keyboard, src/ui/keyboard.cpp), so the two
// keyboards have the same keys and move the same way; each draws them in its own look and types in its own way.

#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace xodk::input::screen_keyboard {

enum class LayoutKind : uint8_t {
    TEXT,    // letters and digits, punctuation with shift
    EMAIL,   // @ . _ - beside the letters, ".com" (e-mail addresses and user names)
    URL,     // : / . - beside the letters, "https://" and ".com"
    NUMBER,  // a keypad of digits
    IPV4,    // a keypad of digits with a dot
    ACCENTS, // TEXT's page of accented letters (Latin-1, then Central European), reached from TEXT's page key
    LATIN1_ACCENTS,  // the same with Latin-1's letters only, for a font that has no others (the built-in ones, SDL's)
    ALPHANUMERIC,    // letters and digits only: no punctuation and no space (codes, names of accounts)
};

enum class KeyAction : uint8_t {
    TYPE,
    SHIFT,
    BACKSPACE,
    ENTER,
    PAGE,  // shows the layout page names (TEXT's accented letters and back)
};

// A key: what it types without and with shift, how many columns it spans, and its label when that is not what it
// types.
struct Key {
    KeyAction action = KeyAction::TYPE;
    std::string_view text;
    std::string_view shiftedText;
    int columns = 1;
    std::string_view label;
    LayoutKind page = LayoutKind::TEXT;
};

// A layout: its rows (each spanning every column), its width in pixels on SDL's keyboard, the row the selection starts
// on, what X types (empty: nothing), whether Y and the shift key change the keys, and the lines SDL's keyboard shows to
// name the pad's buttons.
struct Layout {
    std::span<const std::span<const Key>> rows;
    int columns;
    int maximumWidth;
    int startRow;
    std::string_view spaceText;
    bool shifts;
    std::span<const std::string_view> controls;
};


[[nodiscard]] const Layout &GetLayout(LayoutKind kind);

// A key of a layout and the first column it spans.
struct PlacedKey {
    const Key *key;
    int firstColumn;
};

// The key of row that spans column (the row's last key past its end).
[[nodiscard]] PlacedKey KeyAt(const Layout &layout, int row, int column);

// Where the selection is: a row and a column the selected key spans.
struct Selection {
    int row;
    int column;
};

enum class Move : uint8_t {
    UP,
    DOWN,
    LEFT,
    RIGHT,
};

// The selection moved over the keys, wrapping at the edges: up and down keep the column, left and right step to the
// next key.
[[nodiscard]] Selection MoveSelection(const Layout &layout, Selection selection, Move move);

}  // namespace xodk::input::screen_keyboard
