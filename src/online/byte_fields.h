// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Fields of the online area's records and messages, read from and written to byte buffers at fixed offsets: integers in
// little-endian order (the records on the hard disk and inside Kerberos pre-authentication data) and runs of bytes or
// characters. The caller has checked that the buffer holds the field.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace xodk::online {

// --- Integers

// The unsigned integer of sizeof(Value) bytes at offset, least significant byte first.
template <typename Value>
[[nodiscard]] Value ReadLittleEndian(std::span<const std::byte> buffer, size_t offset)
{
    Value value = 0;
    for (size_t index = 0; index < sizeof(Value); index++)
        value = static_cast<Value>(value | static_cast<Value>(static_cast<Value>(buffer[offset + index]) << (8 * index)));
    return value;
}

template <typename Value>
void WriteLittleEndian(std::span<std::byte> buffer, size_t offset, Value value)
{
    for (size_t index = 0; index < sizeof(Value); index++)
        buffer[offset + index] = static_cast<std::byte>(value >> (8 * index));
}

// --- Runs of bytes and characters

// Copies the field of field.size() bytes at offset out of buffer.
template <typename Item, size_t Size>
void ReadField(std::span<const std::byte> buffer, size_t offset, std::array<Item, Size> *field)
{
    static_assert(sizeof(Item) == 1);
    std::memcpy(field->data(), buffer.data() + offset, Size);
}

template <typename Item, size_t Size>
void WriteField(std::span<std::byte> buffer, size_t offset, const std::array<Item, Size> &field)
{
    static_assert(sizeof(Item) == 1);
    std::memcpy(buffer.data() + offset, field.data(), Size);
}

// True when both runs are equal, in a time that depends only on their length: for comparing signatures and checksums,
// where the position of the first difference must not show.
[[nodiscard]] inline bool AreBytesEqual(std::span<const std::byte> first, std::span<const std::byte> second)
{
    if (first.size() != second.size())
        return false;
    std::byte difference{0};
    for (size_t index = 0; index < first.size(); index++)
        difference |= first[index] ^ second[index];
    return difference == std::byte{0};
}

// The length of the text in a zero-padded character field: up to its first NUL, or the whole field.
template <size_t Size>
[[nodiscard]] size_t GetTextLength(const std::array<char, Size> &field)
{
    return static_cast<size_t>(std::find(field.begin(), field.end(), '\0') - field.begin());
}

}  // namespace xodk::online
