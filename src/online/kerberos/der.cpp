// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The DER reader and writer of online/kerberos/der.h (ITU-T X.690). A length is one byte below 128, else a count byte
// (0x81 to 0x84) and that many length bytes, highest first; the reader also takes a length written longer than it
// needs to be, as other encoders send it, and refuses the indefinite form. The calendar is the C++ library's.

#include "online/kerberos/der.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace xodk::online::kerberos {

// --- Times

namespace {

// Seconds from 1601-01-01, where FILETIME starts, to 1970-01-01, where the C++ library's calendar does.
constexpr int64_t SECONDS_TO_1970 = 11'644'473'600;
constexpr int64_t SECONDS_PER_DAY = 86'400;

// "YYYYMMDDHHMMSSZ": the only form of GeneralizedTime Kerberos allows (RFC 4120 section 5.2.3).
constexpr size_t TIME_CHARACTERS = 15;

// The last second a GeneralizedTime can say, 9999-12-31 23:59:59, in seconds since 1601.
constexpr uint64_t LAST_TIME_SECONDS = 265'046'774'399;

// The number written in the digits at text[offset, offset + count); -1 when one of them is not a digit.
int ParseDigits(std::span<const std::byte> text, size_t offset, size_t count)
{
    int value = 0;
    for (size_t index = offset; index < offset + count; index++) {
        auto character = static_cast<char>(text[index]);
        if (character < '0' || character > '9')
            return -1;
        value = value * 10 + (character - '0');
    }
    return value;
}

}  // namespace

uint32_t GetMicroseconds(uint64_t fileTime)
{
    return static_cast<uint32_t>(fileTime % FILETIME_PER_SECOND / FILETIME_PER_MICROSECOND);
}

// --- Reading

DERReader::DERReader(std::span<const std::byte> data, bool *valid) : remaining(data), valid(valid) {}

bool DERReader::IsAtEnd() const
{
    return remaining.empty();
}

bool DERReader::HasTag(uint8_t tag) const
{
    return *valid && !remaining.empty() && static_cast<uint8_t>(remaining[0]) == tag;
}

std::span<const std::byte> DERReader::GetRemaining() const
{
    return remaining;
}

bool DERReader::TakeElement(uint8_t tag, std::span<const std::byte> *content, size_t *headerBytes)
{
    *content = {};
    *headerBytes = 0;
    if (!*valid)
        return false;
    *valid = false;
    if (remaining.size() < 2 || static_cast<uint8_t>(remaining[0]) != tag)
        return false;
    size_t header = 2;
    size_t length = static_cast<uint8_t>(remaining[1]);
    if (length >= 0x80) {
        size_t lengthBytes = length & 0x7F;
        if (lengthBytes == 0 || lengthBytes > 4 || remaining.size() < 2 + lengthBytes)
            return false;
        length = 0;
        for (size_t index = 0; index < lengthBytes; index++)
            length = length << 8 | static_cast<uint8_t>(remaining[2 + index]);
        header += lengthBytes;
    }
    if (length > remaining.size() - header)
        return false;
    *content = remaining.subspan(header, length);
    *headerBytes = header;
    remaining = remaining.subspan(header + length);
    *valid = true;
    return true;
}

DERReader DERReader::Enter(uint8_t tag)
{
    std::span<const std::byte> content;
    size_t headerBytes;
    static_cast<void>(TakeElement(tag, &content, &headerBytes));
    return DERReader(content, valid);
}

std::span<const std::byte> DERReader::ReadWhole(uint8_t tag)
{
    std::span<const std::byte> before = remaining;
    std::span<const std::byte> content;
    size_t headerBytes;
    if (!TakeElement(tag, &content, &headerBytes))
        return {};
    return before.first(headerBytes + content.size());
}

void DERReader::Skip()
{
    if (remaining.empty() || (static_cast<uint8_t>(remaining[0]) & 0x1F) > MAX_TAG_NUMBER) {
        *valid = false;
        return;
    }
    std::span<const std::byte> content;
    size_t headerBytes;
    static_cast<void>(TakeElement(static_cast<uint8_t>(remaining[0]), &content, &headerBytes));
}

int64_t DERReader::ReadInteger()
{
    return ReadSizedInteger(sizeof(int64_t));
}

int64_t DERReader::ReadSizedInteger(size_t maxBytes)
{
    std::span<const std::byte> content;
    size_t headerBytes;
    if (!TakeElement(TAG_INTEGER, &content, &headerBytes))
        return 0;
    if (content.empty() || content.size() > maxBytes) {
        *valid = false;
        return 0;
    }
    // Two's complement, highest byte first: the first byte's top bit is the sign.
    uint64_t value = (static_cast<uint8_t>(content[0]) & 0x80) != 0 ? ~uint64_t{0} : 0;
    for (std::byte item : content)
        value = value << 8 | static_cast<uint8_t>(item);
    return static_cast<int64_t>(value);
}

int32_t DERReader::ReadInt32()
{
    // At most four content bytes: a longer INTEGER is refused even when its value would fit.
    return static_cast<int32_t>(ReadSizedInteger(sizeof(int32_t)));
}

std::span<const std::byte> DERReader::ReadOctetString()
{
    return ReadContent(TAG_OCTET_STRING);
}

std::span<const std::byte> DERReader::ReadContent(uint8_t tag)
{
    std::span<const std::byte> content;
    size_t headerBytes;
    static_cast<void>(TakeElement(tag, &content, &headerBytes));
    return content;
}

uint32_t DERReader::ReadBitFlags()
{
    std::span<const std::byte> content;
    size_t headerBytes;
    if (!TakeElement(TAG_BIT_STRING, &content, &headerBytes))
        return 0;
    // The first content byte counts the unused bits of the last one.
    if (content.empty() || static_cast<uint8_t>(content[0]) > 7) {
        *valid = false;
        return 0;
    }
    uint32_t flags = 0;
    for (size_t index = 0; index < sizeof(uint32_t); index++) {
        uint32_t item = index + 1 < content.size() ? static_cast<uint8_t>(content[index + 1]) : 0;
        flags = flags << 8 | item;
    }
    return flags;
}

uint64_t DERReader::ReadTime()
{
    std::span<const std::byte> content;
    size_t headerBytes;
    if (!TakeElement(TAG_GENERALIZED_TIME, &content, &headerBytes))
        return 0;
    *valid = false;
    if (content.size() != TIME_CHARACTERS || static_cast<char>(content[TIME_CHARACTERS - 1]) != 'Z')
        return 0;
    int year = ParseDigits(content, 0, 4);
    int month = ParseDigits(content, 4, 2);
    int day = ParseDigits(content, 6, 2);
    int hour = ParseDigits(content, 8, 2);
    int minute = ParseDigits(content, 10, 2);
    int second = ParseDigits(content, 12, 2);
    if (year < 0 || month < 0 || day < 0 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
        return 0;
    std::chrono::year_month_day date{std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)},
                                     std::chrono::day{static_cast<unsigned>(day)}};
    if (!date.ok())
        return 0;
    int64_t days = std::chrono::sys_days{date}.time_since_epoch().count();
    int64_t seconds = days * SECONDS_PER_DAY + hour * 3600 + minute * 60 + second + SECONDS_TO_1970;
    if (seconds < 0)
        return 0;
    *valid = true;
    return static_cast<uint64_t>(seconds) * FILETIME_PER_SECOND;
}

void DERReader::ReadText(std::span<char> field)
{
    std::fill(field.begin(), field.end(), '\0');
    std::span<const std::byte> content;
    size_t headerBytes;
    if (!TakeElement(TAG_GENERAL_STRING, &content, &headerBytes))
        return;
    if (content.size() >= field.size() || std::ranges::find(content, std::byte{0}) != content.end()) {
        *valid = false;
        return;
    }
    if (!content.empty())
        std::memcpy(field.data(), content.data(), content.size());
}

int64_t DERReader::ReadTaggedInteger(uint8_t number)
{
    DERReader inner = Enter(ContextTag(number));
    int64_t value = inner.ReadInteger();
    inner.ExpectEnd();
    return value;
}

int32_t DERReader::ReadTaggedInt32(uint8_t number)
{
    DERReader inner = Enter(ContextTag(number));
    int32_t value = inner.ReadInt32();
    inner.ExpectEnd();
    return value;
}

uint32_t DERReader::ReadTaggedUInt32(uint8_t number)
{
    int64_t value = ReadTaggedInteger(number);
    if (value < INT32_MIN || value > UINT32_MAX) {
        *valid = false;
        return 0;
    }
    return static_cast<uint32_t>(value);
}

std::span<const std::byte> DERReader::ReadTaggedOctetString(uint8_t number)
{
    DERReader inner = Enter(ContextTag(number));
    std::span<const std::byte> value = inner.ReadOctetString();
    inner.ExpectEnd();
    return value;
}

uint32_t DERReader::ReadTaggedBitFlags(uint8_t number)
{
    DERReader inner = Enter(ContextTag(number));
    uint32_t flags = inner.ReadBitFlags();
    inner.ExpectEnd();
    return flags;
}

uint64_t DERReader::ReadTaggedTime(uint8_t number)
{
    DERReader inner = Enter(ContextTag(number));
    uint64_t fileTime = inner.ReadTime();
    inner.ExpectEnd();
    return fileTime;
}

void DERReader::ReadTaggedText(uint8_t number, std::span<char> field)
{
    DERReader inner = Enter(ContextTag(number));
    inner.ReadText(field);
    inner.ExpectEnd();
}

void DERReader::ExpectEnd()
{
    if (!remaining.empty())
        *valid = false;
}

// --- Writing

namespace {

// Begin leaves room for the longest length this writer writes (0x82 and two bytes); End closes the gap a shorter one
// leaves.
constexpr size_t RESERVED_LENGTH_BYTES = 3;
constexpr size_t MAX_ELEMENT_BYTES = 0xFFFF;

}  // namespace

DERWriter::DERWriter(std::span<std::byte> buffer) : buffer(buffer) {}

void DERWriter::WriteByte(uint8_t value)
{
    if (size == buffer.size()) {
        overflowed = true;
        return;
    }
    buffer[size] = static_cast<std::byte>(value);
    size++;
}

void DERWriter::WriteBytes(std::span<const std::byte> bytes)
{
    if (bytes.size() > buffer.size() - size) {
        overflowed = true;
        return;
    }
    if (!bytes.empty())
        std::memcpy(buffer.data() + size, bytes.data(), bytes.size());
    size += bytes.size();
}

size_t DERWriter::Begin(uint8_t tag)
{
    WriteByte(tag);
    for (size_t index = 0; index < RESERVED_LENGTH_BYTES; index++)
        WriteByte(0);
    return size;
}

void DERWriter::End(size_t mark)
{
    if (overflowed)
        return;
    size_t length = size - mark;
    if (length > MAX_ELEMENT_BYTES) {
        overflowed = true;
        return;
    }
    size_t lengthBytes = length < 0x80 ? 1 : (length <= 0xFF ? 2 : 3);
    size_t lengthStart = mark - RESERVED_LENGTH_BYTES;
    size_t gap = RESERVED_LENGTH_BYTES - lengthBytes;
    std::memmove(buffer.data() + mark - gap, buffer.data() + mark, length);
    size -= gap;
    if (lengthBytes == 1) {
        buffer[lengthStart] = static_cast<std::byte>(length);
    } else if (lengthBytes == 2) {
        buffer[lengthStart] = std::byte{0x81};
        buffer[lengthStart + 1] = static_cast<std::byte>(length);
    } else {
        buffer[lengthStart] = std::byte{0x82};
        buffer[lengthStart + 1] = static_cast<std::byte>(length >> 8);
        buffer[lengthStart + 2] = static_cast<std::byte>(length);
    }
}

void DERWriter::WriteInteger(int64_t value)
{
    // The fewest bytes whose sign extension gives value back: a leading byte goes while it only repeats the sign of
    // the byte after it.
    auto bits = static_cast<uint64_t>(value);
    size_t count = sizeof(int64_t);
    while (count > 1) {
        uint8_t top = static_cast<uint8_t>(bits >> (8 * (count - 1)));
        bool nextIsNegative = (bits >> (8 * (count - 1) - 1) & 1) != 0;
        bool redundant = (top == 0x00 && !nextIsNegative) || (top == 0xFF && nextIsNegative);
        if (!redundant)
            break;
        count--;
    }
    size_t mark = Begin(TAG_INTEGER);
    for (size_t index = count; index > 0; index--)
        WriteByte(static_cast<uint8_t>(bits >> (8 * (index - 1))));
    End(mark);
}

void DERWriter::WriteOctetString(std::span<const std::byte> value)
{
    size_t mark = Begin(TAG_OCTET_STRING);
    WriteBytes(value);
    End(mark);
}

void DERWriter::WriteBitFlags(uint32_t flags)
{
    // Kerberos sends its flags as 32 bits, none unused (RFC 4120 section 5.2.8).
    size_t mark = Begin(TAG_BIT_STRING);
    WriteByte(0);
    for (int shift = 24; shift >= 0; shift -= 8)
        WriteByte(static_cast<uint8_t>(flags >> shift));
    End(mark);
}

void DERWriter::WriteTime(uint64_t fileTime)
{
    // A time past what the four digits of a year can say is written as the last second they can.
    uint64_t seconds = std::min(fileTime / FILETIME_PER_SECOND, LAST_TIME_SECONDS);
    int64_t sinceCalendarStart = static_cast<int64_t>(seconds) - SECONDS_TO_1970;
    int64_t days = sinceCalendarStart >= 0 ? sinceCalendarStart / SECONDS_PER_DAY : -((-sinceCalendarStart + SECONDS_PER_DAY - 1) / SECONDS_PER_DAY);
    auto secondOfDay = static_cast<unsigned>(sinceCalendarStart - days * SECONDS_PER_DAY);
    std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::days{days}}};
    char text[TIME_CHARACTERS + 1];
    std::snprintf(text, sizeof(text), "%04d%02u%02u%02u%02u%02uZ", static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                  static_cast<unsigned>(date.day()), secondOfDay / 3600, secondOfDay / 60 % 60, secondOfDay % 60);
    size_t mark = Begin(TAG_GENERALIZED_TIME);
    WriteBytes(std::as_bytes(std::span(text, TIME_CHARACTERS)));
    End(mark);
}

void DERWriter::WriteText(std::string_view text)
{
    size_t mark = Begin(TAG_GENERAL_STRING);
    WriteBytes(std::as_bytes(std::span(text)));
    End(mark);
}

void DERWriter::WriteEncoded(std::span<const std::byte> element)
{
    WriteBytes(element);
}

void DERWriter::WriteTaggedInteger(uint8_t number, int64_t value)
{
    size_t mark = Begin(ContextTag(number));
    WriteInteger(value);
    End(mark);
}

void DERWriter::WriteTaggedOctetString(uint8_t number, std::span<const std::byte> value)
{
    size_t mark = Begin(ContextTag(number));
    WriteOctetString(value);
    End(mark);
}

void DERWriter::WriteTaggedBitFlags(uint8_t number, uint32_t flags)
{
    size_t mark = Begin(ContextTag(number));
    WriteBitFlags(flags);
    End(mark);
}

void DERWriter::WriteTaggedTime(uint8_t number, uint64_t fileTime)
{
    size_t mark = Begin(ContextTag(number));
    WriteTime(fileTime);
    End(mark);
}

void DERWriter::WriteTaggedText(uint8_t number, std::string_view text)
{
    size_t mark = Begin(ContextTag(number));
    WriteText(text);
    End(mark);
}

bool DERWriter::HasOverflowed() const
{
    return overflowed;
}

std::span<const std::byte> DERWriter::GetBytes() const
{
    return buffer.first(size);
}

}  // namespace xodk::online::kerberos
