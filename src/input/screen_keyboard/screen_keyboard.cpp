// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The on-screen keyboard's layouts and moves (screen_keyboard.h).

#include "input/screen_keyboard/screen_keyboard.h"

#include <array>
#include <cstddef>

namespace xodk::input::screen_keyboard {

namespace {

// A row of one-column keys, one per character, typing the character of shifted at the same place with shift.
template <size_t LENGTH>
consteval std::array<Key, LENGTH - 1> CharacterKeys(const char (&characters)[LENGTH], const char (&shifted)[LENGTH])
{
    std::array<Key, LENGTH - 1> keys{};
    for (size_t index = 0; index + 1 < LENGTH; index++) {
        keys[index] = Key{KeyAction::TYPE, std::string_view(&characters[index], 1), std::string_view(&shifted[index], 1), 1, ""};
    }
    return keys;
}

// The same, for keys shift does not change.
template <size_t LENGTH>
consteval std::array<Key, LENGTH - 1> CharacterKeys(const char (&characters)[LENGTH])
{
    return CharacterKeys(characters, characters);
}

constexpr Key ShiftKey(int columns)
{
    return Key{KeyAction::SHIFT, "", "", columns, "SHIFT"};
}

constexpr Key BackspaceKey(int columns)
{
    return Key{KeyAction::BACKSPACE, "", "", columns, "DEL"};
}

constexpr Key EnterKey(int columns)
{
    return Key{KeyAction::ENTER, "", "", columns, "ENTER"};
}

constexpr Key SpaceKey(int columns)
{
    return Key{KeyAction::TYPE, " ", " ", columns, "SPACE"};
}

constexpr Key TextKey(std::string_view text, int columns)
{
    return Key{KeyAction::TYPE, text, text, columns, ""};
}

constexpr Key PageKey(std::string_view label, LayoutKind page, int columns)
{
    return Key{KeyAction::PAGE, "", "", columns, label, page};
}

// A row of one-column keys typing letters (UTF-8, one a key), and capitals at the same place with shift.
template <size_t COUNT>
consteval std::array<Key, COUNT> LetterKeys(const std::array<std::string_view, COUNT> &letters, const std::array<std::string_view, COUNT> &capitals)
{
    std::array<Key, COUNT> keys{};
    for (size_t index = 0; index < COUNT; index++)
        keys[index] = Key{KeyAction::TYPE, letters[index], capitals[index], 1, ""};
    return keys;
}

// Whether every row of a layout spans exactly its columns.
consteval bool RowsFill(std::span<const std::span<const Key>> rows, int columns)
{
    for (std::span<const Key> row : rows) {
        int spanned = 0;
        for (const Key &key : row)
            spanned += key.columns;
        if (spanned != columns)
            return false;
    }
    return true;
}

// Text: digits and letters, punctuation with shift.
constexpr auto TEXT_DIGITS = CharacterKeys("1234567890", "!@#$%&*()'");
constexpr auto TEXT_LETTERS_1 = CharacterKeys("abcdefghij", "ABCDEFGHIJ");
constexpr auto TEXT_LETTERS_2 = CharacterKeys("klmnopqrst", "KLMNOPQRST");
constexpr auto TEXT_LETTERS_3 = CharacterKeys("uvwxyz.,-/", "UVWXYZ:;_?");
constexpr std::array<Key, 5> TEXT_BOTTOM = {ShiftKey(2), PageKey("\u00C0\u00C9", LayoutKind::ACCENTS, 2), SpaceKey(2), BackspaceKey(2), EnterKey(2)};
constexpr std::array<std::span<const Key>, 5> TEXT_ROWS = {TEXT_DIGITS, TEXT_LETTERS_1, TEXT_LETTERS_2, TEXT_LETTERS_3, TEXT_BOTTOM};
constexpr std::array<std::string_view, 1> TEXT_CONTROLS = {"A type  B delete  X space  Y shift  START enter  BACK close"};
static_assert(RowsFill(TEXT_ROWS, 10));

// TEXT's accented letters: Western European (Latin-1) in the first three rows, Central European (Latin Extended-A) in
// the next two; the page key goes back to TEXT.
using Letters = std::array<std::string_view, 10>;
constexpr auto ACCENTS_1 = LetterKeys(Letters{"à", "á", "â", "ã", "ä", "å", "æ", "ç", "è", "é"}, Letters{"À", "Á", "Â", "Ã", "Ä", "Å", "Æ", "Ç", "È", "É"});
constexpr auto ACCENTS_2 = LetterKeys(Letters{"ê", "ë", "ì", "í", "î", "ï", "ñ", "ò", "ó", "ô"}, Letters{"Ê", "Ë", "Ì", "Í", "Î", "Ï", "Ñ", "Ò", "Ó", "Ô"});
constexpr auto ACCENTS_3 = LetterKeys(Letters{"õ", "ö", "ø", "ù", "ú", "û", "ü", "ý", "ÿ", "ß"}, Letters{"Õ", "Ö", "Ø", "Ù", "Ú", "Û", "Ü", "Ý", "Ÿ", "ß"});
constexpr auto ACCENTS_4 = LetterKeys(Letters{"ą", "ć", "ę", "ł", "ń", "ś", "ź", "ż", "č", "ř"}, Letters{"Ą", "Ć", "Ę", "Ł", "Ń", "Ś", "Ź", "Ż", "Č", "Ř"});
constexpr auto ACCENTS_5 = LetterKeys(Letters{"ď", "ě", "ň", "š", "ť", "ž", "ů", "ő", "ű", "ş"}, Letters{"Ď", "Ě", "Ň", "Š", "Ť", "Ž", "Ů", "Ő", "Ű", "Ş"});
constexpr std::array<Key, 5> ACCENTS_BOTTOM = {ShiftKey(2), PageKey("ABC", LayoutKind::TEXT, 2), SpaceKey(2), BackspaceKey(2), EnterKey(2)};
constexpr std::array<std::span<const Key>, 6> ACCENTS_ROWS = {ACCENTS_1, ACCENTS_2, ACCENTS_3, ACCENTS_4, ACCENTS_5, ACCENTS_BOTTOM};
static_assert(RowsFill(ACCENTS_ROWS, 10));
constexpr std::array<std::span<const Key>, 4> LATIN1_ACCENTS_ROWS = {ACCENTS_1, ACCENTS_2, ACCENTS_3, ACCENTS_BOTTOM};

// E-mail addresses and user names: @ . _ - beside the letters, the other characters an address may hold with shift.
constexpr auto EMAIL_DIGITS = CharacterKeys("1234567890", "!#$%&'*+=?");
constexpr auto EMAIL_LETTERS_3 = CharacterKeys("uvwxyz@._-", "UVWXYZ@._-");
constexpr std::array<Key, 4> EMAIL_BOTTOM = {ShiftKey(2), TextKey(".com", 3), BackspaceKey(2), EnterKey(3)};
constexpr std::array<std::span<const Key>, 5> EMAIL_ROWS = {EMAIL_DIGITS, TEXT_LETTERS_1, TEXT_LETTERS_2, EMAIL_LETTERS_3, EMAIL_BOTTOM};

// Web addresses: : / . - beside the letters, the characters of queries with shift.
constexpr auto URL_DIGITS = CharacterKeys("1234567890", "?&=#%~+!*,");
constexpr auto URL_LETTERS_3 = CharacterKeys("uvwxyz:/.-", "UVWXYZ:/._");
constexpr std::array<Key, 5> URL_BOTTOM = {ShiftKey(2), TextKey("https://", 3), TextKey(".com", 2), BackspaceKey(1), EnterKey(2)};
constexpr std::array<std::span<const Key>, 5> URL_ROWS = {URL_DIGITS, TEXT_LETTERS_1, TEXT_LETTERS_2, URL_LETTERS_3, URL_BOTTOM};
constexpr std::array<std::string_view, 1> ADDRESS_CONTROLS = {"A type  B delete  X dot  Y shift  START enter  BACK close"};
static_assert(RowsFill(EMAIL_ROWS, 10) && RowsFill(URL_ROWS, 10));

// Numbers and PINs: a keypad of digits.
constexpr auto KEYPAD_1 = CharacterKeys("123");
constexpr auto KEYPAD_2 = CharacterKeys("456");
constexpr auto KEYPAD_3 = CharacterKeys("789");
constexpr std::array<Key, 3> NUMBER_BOTTOM = {BackspaceKey(1), TextKey("0", 1), EnterKey(1)};
constexpr std::array<std::span<const Key>, 4> NUMBER_ROWS = {KEYPAD_1, KEYPAD_2, KEYPAD_3, NUMBER_BOTTOM};
constexpr std::array<std::string_view, 2> NUMBER_CONTROLS = {"A type  B delete", "START enter  BACK close"};
static_assert(RowsFill(NUMBER_ROWS, 3));

// IPv4 addresses: the keypad with a dot beside the 0, and a wide enter key below.
constexpr std::array<Key, 3> IPV4_ZERO_ROW = {TextKey(".", 1), TextKey("0", 1), BackspaceKey(1)};
constexpr std::array<Key, 1> IPV4_BOTTOM = {EnterKey(3)};
constexpr std::array<std::span<const Key>, 5> IPV4_ROWS = {KEYPAD_1, KEYPAD_2, KEYPAD_3, IPV4_ZERO_ROW, IPV4_BOTTOM};
constexpr std::array<std::string_view, 2> IPV4_CONTROLS = {"A type  B delete  X dot", "START enter  BACK close"};
static_assert(RowsFill(IPV4_ROWS, 3));

// Letters and digits only: shift changes the letters alone, and no key or button types a space or punctuation.
constexpr auto ALPHANUMERIC_DIGITS = CharacterKeys("1234567890");
constexpr std::array<Key, 7> ALPHANUMERIC_LETTERS_3 = {Key{KeyAction::TYPE, "u", "U", 1, ""}, Key{KeyAction::TYPE, "v", "V", 1, ""},
                                                       Key{KeyAction::TYPE, "w", "W", 1, ""}, Key{KeyAction::TYPE, "x", "X", 1, ""},
                                                       Key{KeyAction::TYPE, "y", "Y", 1, ""}, Key{KeyAction::TYPE, "z", "Z", 1, ""},
                                                       BackspaceKey(4)};
constexpr std::array<Key, 2> ALPHANUMERIC_BOTTOM = {ShiftKey(5), EnterKey(5)};
constexpr std::array<std::span<const Key>, 5> ALPHANUMERIC_ROWS = {ALPHANUMERIC_DIGITS, TEXT_LETTERS_1, TEXT_LETTERS_2, ALPHANUMERIC_LETTERS_3,
                                                                   ALPHANUMERIC_BOTTOM};
constexpr std::array<std::string_view, 1> ALPHANUMERIC_CONTROLS = {"A type  B delete  Y shift  START enter  BACK close"};
static_assert(RowsFill(ALPHANUMERIC_ROWS, 10));

constexpr Layout TEXT_LAYOUT{TEXT_ROWS, 10, 620, 1, " ", true, TEXT_CONTROLS};
constexpr Layout EMAIL_LAYOUT{EMAIL_ROWS, 10, 620, 1, ".", true, ADDRESS_CONTROLS};
constexpr Layout URL_LAYOUT{URL_ROWS, 10, 620, 1, ".", true, ADDRESS_CONTROLS};
constexpr Layout NUMBER_LAYOUT{NUMBER_ROWS, 3, 280, 0, "", false, NUMBER_CONTROLS};
constexpr Layout IPV4_LAYOUT{IPV4_ROWS, 3, 280, 0, ".", false, IPV4_CONTROLS};
constexpr Layout ACCENTS_LAYOUT{ACCENTS_ROWS, 10, 620, 0, " ", true, TEXT_CONTROLS};
constexpr Layout LATIN1_ACCENTS_LAYOUT{LATIN1_ACCENTS_ROWS, 10, 620, 0, " ", true, TEXT_CONTROLS};
constexpr Layout ALPHANUMERIC_LAYOUT{ALPHANUMERIC_ROWS, 10, 620, 1, "", true, ALPHANUMERIC_CONTROLS};

}  // namespace

const Layout &GetLayout(LayoutKind kind)
{
    switch (kind) {
    case LayoutKind::EMAIL:
        return EMAIL_LAYOUT;
    case LayoutKind::URL:
        return URL_LAYOUT;
    case LayoutKind::NUMBER:
        return NUMBER_LAYOUT;
    case LayoutKind::IPV4:
        return IPV4_LAYOUT;
    case LayoutKind::ACCENTS:
        return ACCENTS_LAYOUT;
    case LayoutKind::LATIN1_ACCENTS:
        return LATIN1_ACCENTS_LAYOUT;
    case LayoutKind::ALPHANUMERIC:
        return ALPHANUMERIC_LAYOUT;
    case LayoutKind::TEXT:
        break;
    }
    return TEXT_LAYOUT;
}

PlacedKey KeyAt(const Layout &layout, int row, int column)
{
    std::span<const Key> keys = layout.rows[static_cast<size_t>(row)];
    int firstColumn = 0;
    for (const Key &key : keys) {
        if (column < firstColumn + key.columns)
            return PlacedKey{&key, firstColumn};
        firstColumn += key.columns;
    }
    return PlacedKey{&keys.back(), firstColumn - keys.back().columns};
}

Selection MoveSelection(const Layout &layout, Selection selection, Move move)
{
    int rows = static_cast<int>(layout.rows.size());
    int columns = layout.columns;
    int row = selection.row;
    int column = selection.column;
    if (move == Move::UP)
        row = (row + rows - 1) % rows;
    if (move == Move::DOWN)
        row = (row + 1) % rows;
    PlacedKey placed = KeyAt(layout, row, column);
    if (move == Move::LEFT)
        column = placed.firstColumn == 0 ? KeyAt(layout, row, columns - 1).firstColumn : KeyAt(layout, row, placed.firstColumn - 1).firstColumn;
    if (move == Move::RIGHT)
        column = (placed.firstColumn + placed.key->columns) % columns;
    return Selection{row, column};
}

}  // namespace xodk::input::screen_keyboard
