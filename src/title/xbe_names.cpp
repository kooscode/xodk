// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title name in an XBE (title.hpp, ReadTitleName). The image header gives its base address (+0x104) and the
// certificate's address (+0x118); the certificate holds the name as 40 UTF-16 characters at +0x0C (the XBE format as
// Caustik's and the Xbox-Linux project's public descriptions of it give it).

#include <xodk/title/title.hpp>

#include <cstdio>
#include <cstring>
#include <vector>

namespace xodk::title {

namespace {

constexpr uint32_t XBE_MAGIC = 0x48454258;  // "XBEH"
// The certificate is in the XBE's headers, usually in their first page; more is read only when it is past that.
constexpr size_t XBE_FIRST_READ_BYTES = 4 * 1024;
constexpr size_t XBE_HEADER_READ_BYTES = 64 * 1024;
constexpr size_t CERTIFICATE_NAME_OFFSET = 0x0C;

template <typename Value>
Value ReadValue(const std::vector<uint8_t> &bytes, size_t offset)
{
    Value value{};
    if (offset + sizeof(Value) <= bytes.size())
        std::memcpy(&value, bytes.data() + offset, sizeof(Value));
    return value;
}

// Appends code point as UTF-8.
void AppendUtf8(std::string &text, uint32_t codePoint)
{
    if (codePoint < 0x80) {
        text += static_cast<char>(codePoint);
    } else if (codePoint < 0x800) {
        text += static_cast<char>(0xC0 | (codePoint >> 6));
        text += static_cast<char>(0x80 | (codePoint & 0x3F));
    } else if (codePoint < 0x10000) {
        text += static_cast<char>(0xE0 | (codePoint >> 12));
        text += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
        text += static_cast<char>(0x80 | (codePoint & 0x3F));
    } else {
        text += static_cast<char>(0xF0 | (codePoint >> 18));
        text += static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F));
        text += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
        text += static_cast<char>(0x80 | (codePoint & 0x3F));
    }
}

}  // namespace

std::string ConvertUtf16ToUtf8(const uint16_t *text, size_t characters)
{
    std::string converted;
    for (size_t index = 0; index < characters && text[index] != 0; index++) {
        uint32_t unit = text[index];
        // A surrogate pair is one code point; a lone surrogate becomes U+FFFD.
        if (unit >= 0xD800 && unit < 0xDC00 && index + 1 < characters && text[index + 1] >= 0xDC00 && text[index + 1] < 0xE000) {
            AppendUtf8(converted, 0x10000 + ((unit - 0xD800) << 10) + (text[index + 1] - 0xDC00));
            index++;
        } else if (unit >= 0xD800 && unit < 0xE000) {
            AppendUtf8(converted, 0xFFFD);
        } else {
            AppendUtf8(converted, unit);
        }
    }
    return converted;
}

std::string ReadTitleName(const char *xbePath)
{
    std::FILE *file = std::fopen(xbePath, "rb");
    if (file == nullptr)
        return "";
    std::vector<uint8_t> header(XBE_FIRST_READ_BYTES);
    header.resize(std::fread(header.data(), 1, header.size(), file));
    uint32_t base = ReadValue<uint32_t>(header, 0x104);
    uint32_t certificate = ReadValue<uint32_t>(header, 0x118);
    size_t nameOffset = certificate - base + CERTIFICATE_NAME_OFFSET;
    size_t nameBytes = TITLE_NAME_CHARACTERS * 2;
    bool valid = ReadValue<uint32_t>(header, 0) == XBE_MAGIC && certificate >= base;
    if (valid && nameOffset + nameBytes > header.size() && header.size() == XBE_FIRST_READ_BYTES) {
        size_t had = header.size();
        header.resize(XBE_HEADER_READ_BYTES);
        header.resize(had + std::fread(header.data() + had, 1, header.size() - had, file));
    }
    std::fclose(file);
    if (!valid || nameOffset + nameBytes > header.size())
        return "";
    uint16_t name[TITLE_NAME_CHARACTERS];
    std::memcpy(name, header.data() + nameOffset, nameBytes);
    return ConvertUtf16ToUtf8(name, TITLE_NAME_CHARACTERS);
}

}  // namespace xodk::title
