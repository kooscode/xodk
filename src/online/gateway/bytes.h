// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the files of the gateway's packet layer share for handling bytes: integers in the byte orders of its packets
// (little-endian for the fields of its own messages, network order for addresses, ports and the embedded TCP fields),
// each read or written at the start of a span the caller has checked to be long enough, and the comparison for
// authentication values.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace xodk::online::gateway {

[[nodiscard]] inline uint16_t ReadLittleEndian16(std::span<const std::byte> bytes)
{
    return static_cast<uint16_t>(static_cast<uint16_t>(bytes[0]) | (static_cast<uint16_t>(bytes[1]) << 8));
}

[[nodiscard]] inline uint32_t ReadLittleEndian32(std::span<const std::byte> bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) | (static_cast<uint32_t>(bytes[2]) << 16) |
           (static_cast<uint32_t>(bytes[3]) << 24);
}

[[nodiscard]] inline uint64_t ReadLittleEndian64(std::span<const std::byte> bytes)
{
    return static_cast<uint64_t>(ReadLittleEndian32(bytes)) | (static_cast<uint64_t>(ReadLittleEndian32(bytes.subspan(4))) << 32);
}

[[nodiscard]] inline uint16_t ReadBigEndian16(std::span<const std::byte> bytes)
{
    return static_cast<uint16_t>((static_cast<uint16_t>(bytes[0]) << 8) | static_cast<uint16_t>(bytes[1]));
}

[[nodiscard]] inline uint32_t ReadBigEndian32(std::span<const std::byte> bytes)
{
    return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) | (static_cast<uint32_t>(bytes[2]) << 8) |
           static_cast<uint32_t>(bytes[3]);
}

inline void WriteLittleEndian16(std::span<std::byte> bytes, uint16_t value)
{
    bytes[0] = static_cast<std::byte>(value & 0xFF);
    bytes[1] = static_cast<std::byte>(value >> 8);
}

inline void WriteLittleEndian32(std::span<std::byte> bytes, uint32_t value)
{
    WriteLittleEndian16(bytes, static_cast<uint16_t>(value & 0xFFFF));
    WriteLittleEndian16(bytes.subspan(2), static_cast<uint16_t>(value >> 16));
}

inline void WriteLittleEndian64(std::span<std::byte> bytes, uint64_t value)
{
    WriteLittleEndian32(bytes, static_cast<uint32_t>(value & 0xFFFFFFFF));
    WriteLittleEndian32(bytes.subspan(4), static_cast<uint32_t>(value >> 32));
}

inline void WriteBigEndian16(std::span<std::byte> bytes, uint16_t value)
{
    bytes[0] = static_cast<std::byte>(value >> 8);
    bytes[1] = static_cast<std::byte>(value & 0xFF);
}

inline void WriteBigEndian32(std::span<std::byte> bytes, uint32_t value)
{
    WriteBigEndian16(bytes, static_cast<uint16_t>(value >> 16));
    WriteBigEndian16(bytes.subspan(2), static_cast<uint16_t>(value & 0xFFFF));
}

// True when the two spans hold the same bytes. Its time depends only on their lengths, not on where they differ, so
// that an attacker who times rejected packets learns nothing about the right tag.
[[nodiscard]] inline bool AreBytesEqual(std::span<const std::byte> first, std::span<const std::byte> second)
{
    if (first.size() != second.size())
        return false;
    std::byte difference{0};
    for (size_t position = 0; position < first.size(); position++)
        difference |= first[position] ^ second[position];
    return difference == std::byte{0};
}

}  // namespace xodk::online::gateway
