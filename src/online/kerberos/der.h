// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ASN.1 in the Distinguished Encoding Rules (ITU-T X.690), as far as Kerberos 5 messages (RFC 4120) need it: elements
// with one-byte tags and definite lengths, integers, octet strings, bit strings of 32 flags, GeneralString text and
// GeneralizedTime in whole seconds. DERReader walks a received buffer and never reads outside it; DERWriter fills a
// fixed buffer front to back. Times are FILETIME values: 100 ns units since 1601-01-01 UTC.
//
//     bool valid = true;
//     DERReader message = DERReader(datagram, &valid).Enter(ApplicationTag(30)).Enter(TAG_SEQUENCE);
//     int64_t version = message.ReadTaggedInteger(0);
//     if (!valid)
//         return Result::MALFORMED;

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace xodk::online::kerberos {

// --- Tags

inline constexpr uint8_t TAG_INTEGER = 0x02;
inline constexpr uint8_t TAG_BIT_STRING = 0x03;
inline constexpr uint8_t TAG_OCTET_STRING = 0x04;
inline constexpr uint8_t TAG_GENERALIZED_TIME = 0x18;
inline constexpr uint8_t TAG_GENERAL_STRING = 0x1B;
inline constexpr uint8_t TAG_SEQUENCE = 0x30;

// The largest tag number a one-byte tag holds.
inline constexpr uint8_t MAX_TAG_NUMBER = 30;

// The tag of the constructed, context-specific element [number].
[[nodiscard]] constexpr uint8_t ContextTag(uint8_t number)
{
    return static_cast<uint8_t>(0xA0 | number);
}

// The tag of the constructed element [APPLICATION number].
[[nodiscard]] constexpr uint8_t ApplicationTag(uint8_t number)
{
    return static_cast<uint8_t>(0x60 | number);
}

// --- Times

inline constexpr uint64_t FILETIME_PER_SECOND = 10'000'000;
inline constexpr uint64_t FILETIME_PER_MICROSECOND = 10;

// The microseconds within its second of a FILETIME, as Kerberos sends them beside a time.
[[nodiscard]] uint32_t GetMicroseconds(uint64_t fileTime);

// --- Reading

// A position in received DER. Every read moves past one element; a read that does not find what it asks for, or whose
// element would end outside the buffer, clears *valid and gives an empty or zero value, and so does every read after
// it, so a parser reads a whole message and checks *valid once. A reader made by Enter shares its parent's valid.
class DERReader {
public:
    DERReader(std::span<const std::byte> data, bool *valid);

    // True when no element is left.
    [[nodiscard]] bool IsAtEnd() const;

    // True when the next element has this tag.
    [[nodiscard]] bool HasTag(uint8_t tag) const;

    // The bytes not read yet.
    [[nodiscard]] std::span<const std::byte> GetRemaining() const;

    // Moves past the next element, which must have this tag, and gives a reader of its content.
    [[nodiscard]] DERReader Enter(uint8_t tag);

    // Moves past the next element, which must have this tag, and gives it whole, with its tag and length.
    [[nodiscard]] std::span<const std::byte> ReadWhole(uint8_t tag);

    // Moves past the next element whatever it is.
    void Skip();

    // The next element as one value. An integer is at most 8 bytes, and ReadInt32 refuses one of more than 4; text is
    // copied with a NUL into a field it must fit and may hold no NUL itself; a bit string gives its first 32 bits, the
    // first bit as the highest. ReadContent gives the content bytes of an element of any one tag, as they are.
    [[nodiscard]] int64_t ReadInteger();
    [[nodiscard]] int32_t ReadInt32();
    [[nodiscard]] std::span<const std::byte> ReadOctetString();
    [[nodiscard]] std::span<const std::byte> ReadContent(uint8_t tag);
    [[nodiscard]] uint32_t ReadBitFlags();
    [[nodiscard]] uint64_t ReadTime();
    void ReadText(std::span<char> field);

    // The same inside the element [number], which must hold that value and nothing else. The two sized integers are
    // Kerberos's Int32 and UInt32; the latter is also taken from a sender that wrote it as a negative Int32.
    [[nodiscard]] int64_t ReadTaggedInteger(uint8_t number);
    [[nodiscard]] int32_t ReadTaggedInt32(uint8_t number);
    [[nodiscard]] uint32_t ReadTaggedUInt32(uint8_t number);
    [[nodiscard]] std::span<const std::byte> ReadTaggedOctetString(uint8_t number);
    [[nodiscard]] uint32_t ReadTaggedBitFlags(uint8_t number);
    [[nodiscard]] uint64_t ReadTaggedTime(uint8_t number);
    void ReadTaggedText(uint8_t number, std::span<char> field);

    // Clears *valid unless every element was read: for content that must hold nothing more.
    void ExpectEnd();

private:
    // Splits the next element off: its content, and how many bytes its tag and length take. False (and *valid cleared)
    // when there is none with this tag.
    bool TakeElement(uint8_t tag, std::span<const std::byte> *content, size_t *headerBytes);

    // The next element as an integer of at most maxBytes content bytes.
    int64_t ReadSizedInteger(size_t maxBytes);

    std::span<const std::byte> remaining;
    bool *valid;
};

// --- Writing

// DER written front to back into a fixed buffer. An element with content is opened with Begin and closed with End,
// which writes its length in the shortest form. What does not fit is dropped and HasOverflowed says so.
class DERWriter {
public:
    explicit DERWriter(std::span<std::byte> buffer);

    // Opens an element; the value returned goes to the End that closes it.
    [[nodiscard]] size_t Begin(uint8_t tag);

    void End(size_t mark);

    void WriteInteger(int64_t value);
    void WriteOctetString(std::span<const std::byte> value);
    void WriteBitFlags(uint32_t flags);
    void WriteTime(uint64_t fileTime);
    void WriteText(std::string_view text);

    // Bytes that are DER already: an element kept from a received message.
    void WriteEncoded(std::span<const std::byte> element);

    // The value as the only content of the element [number].
    void WriteTaggedInteger(uint8_t number, int64_t value);
    void WriteTaggedOctetString(uint8_t number, std::span<const std::byte> value);
    void WriteTaggedBitFlags(uint8_t number, uint32_t flags);
    void WriteTaggedTime(uint8_t number, uint64_t fileTime);
    void WriteTaggedText(uint8_t number, std::string_view text);

    [[nodiscard]] bool HasOverflowed() const;

    // What was written so far.
    [[nodiscard]] std::span<const std::byte> GetBytes() const;

private:
    void WriteByte(uint8_t value);
    void WriteBytes(std::span<const std::byte> bytes);

    std::span<std::byte> buffer;
    size_t size = 0;
    bool overflowed = false;
};

}  // namespace xodk::online::kerberos
