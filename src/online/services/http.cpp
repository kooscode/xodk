// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The HTTP of a request to an online service (online/services/services.h; RFC 9110, RFC 9112): a POST in HTTP/1.0
// whose user agent and content type name the service by its id in hexadecimal, with no Host header, and a reply whose
// status line and four headers are read (Content-Length and the service's own X-Err, X-Delay and X-DelayFlags).

#include "online/services/services.h"

#include <algorithm>
#include <cstdio>
#include <optional>

namespace xodk::online::services {

namespace {

constexpr std::string_view HTTP_VERSION_PREFIX = "HTTP/";
constexpr size_t STATUS_DIGITS = 3;

std::string_view TrimSpaces(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
        text.remove_suffix(1);
    return text;
}

char ToLowerCase(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

// True when name is the header name wanted, which is in lower case.
bool IsHeaderName(std::string_view name, std::string_view wanted)
{
    return std::ranges::equal(name, wanted, [](char first, char second) {
        return ToLowerCase(first) == second;
    });
}

// The value of a run of digits in this base that fits 64 bits without overflow; empty for anything else.
std::optional<uint64_t> ParseNumber(std::string_view text, uint32_t base)
{
    if (text.empty() || text.size() > 16)
        return std::nullopt;
    uint64_t value = 0;
    for (char character : text) {
        uint32_t digit = 0;
        char lower = ToLowerCase(character);
        if (lower >= '0' && lower <= '9')
            digit = static_cast<uint32_t>(lower - '0');
        else if (lower >= 'a' && lower <= 'f')
            digit = static_cast<uint32_t>(lower - 'a' + 10);
        else
            return std::nullopt;
        if (digit >= base)
            return std::nullopt;
        value = value * base + digit;
    }
    return value;
}

// The value of the decimal digits text starts with, after an optional sign: 0 without digits, empty for a negative
// value, and a value past 32 bits reads as the largest.
std::optional<uint32_t> ParseLeadingDecimal(std::string_view text)
{
    bool negative = !text.empty() && text.front() == '-';
    if (!text.empty() && (text.front() == '-' || text.front() == '+'))
        text.remove_prefix(1);
    uint64_t value = 0;
    for (char character : text) {
        if (character < '0' || character > '9')
            break;
        value = std::min<uint64_t>(value * 10 + static_cast<uint64_t>(character - '0'), UINT32_MAX);
    }
    if (negative && value != 0)
        return std::nullopt;
    return static_cast<uint32_t>(value);
}

// The status of a status line ("HTTP/1.0 200 OK"); empty when the line is none.
std::optional<uint32_t> ParseStatusLine(std::string_view line)
{
    if (!line.starts_with(HTTP_VERSION_PREFIX))
        return std::nullopt;
    size_t space = line.find(' ');
    if (space == std::string_view::npos)
        return std::nullopt;
    std::string_view rest = TrimSpaces(line.substr(space));
    if (rest.size() < STATUS_DIGITS || (rest.size() > STATUS_DIGITS && rest[STATUS_DIGITS] != ' '))
        return std::nullopt;
    std::optional<uint64_t> status = ParseNumber(rest.substr(0, STATUS_DIGITS), 10);
    if (!status.has_value())
        return std::nullopt;
    return static_cast<uint32_t>(*status);
}

// Takes one header line into head. False for a Content-Length that is no number: the body's end would be unknown.
bool TakeHeader(std::string_view line, ReplyHead *head)
{
    size_t colon = line.find(':');
    if (colon == std::string_view::npos)
        return true;
    std::string_view name = TrimSpaces(line.substr(0, colon));
    std::string_view value = TrimSpaces(line.substr(colon + 1));
    if (IsHeaderName(name, "content-length")) {
        std::optional<uint64_t> length = ParseNumber(value, 10);
        if (!length.has_value() || *length > SIZE_MAX)
            return false;
        head->hasContentLength = true;
        head->contentLength = static_cast<size_t>(*length);
    } else if (IsHeaderName(name, "x-err")) {
        std::optional<uint64_t> code = ParseNumber(value, 16);
        if (code.has_value() && *code <= UINT32_MAX) {
            head->hasServiceCode = true;
            head->serviceCode = static_cast<uint32_t>(*code);
        }
    } else if (IsHeaderName(name, "x-delay")) {
        std::optional<uint32_t> delay = ParseLeadingDecimal(value);
        if (delay.has_value() && *delay <= MAXIMUM_DELAY_MILLISECONDS) {
            head->hasDelay = true;
            head->delayMilliseconds = *delay;
        }
    } else if (IsHeaderName(name, "x-delayflags")) {
        std::optional<uint64_t> flags = ParseNumber(value, 16);
        if (flags.has_value() && *flags <= UINT32_MAX && (*flags & ~uint64_t{THROTTLE_FLAGS_MASK}) != 0) {
            head->hasDelayFlags = true;
            head->delayFlags = static_cast<uint32_t>(*flags);
        }
    }
    return true;
}

}  // namespace

bool BuildRequestHead(uint32_t serviceId, std::string_view path, size_t contentBytes, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    bool printable = std::ranges::all_of(path, [](char character) {
        return character > ' ' && character < 0x7F;
    });
    if (path.empty() || path.size() > MAXIMUM_PATH_BYTES || !printable)
        return false;
    std::array<char, MAXIMUM_REQUEST_HEAD_BYTES + 1> text;
    int written = std::snprintf(text.data(), text.size(),
                                "POST %.*s HTTP/1.0\r\n"
                                "User-Agent: %x/%s\r\n"
                                "Content-type: xon/%x\r\n"
                                "Content-Length: %zu\r\n"
                                "\r\n",
                                static_cast<int>(path.size()), path.data(), static_cast<unsigned>(serviceId), CLIENT_VERSION,
                                static_cast<unsigned>(serviceId), contentBytes);
    if (written <= 0 || static_cast<size_t>(written) >= text.size() || static_cast<size_t>(written) > output.size())
        return false;
    std::transform(text.begin(), text.begin() + written, output.begin(), [](char character) {
        return static_cast<std::byte>(character);
    });
    *size = static_cast<size_t>(written);
    return true;
}

// A line ends at its line feed; the carriage return before it is not part of the line (RFC 9112 section 2.2 lets a
// reader take a line feed alone).
HeadState ParseReplyHead(std::span<const std::byte> bytes, ReplyHead *head)
{
    *head = ReplyHead{};
    std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    size_t position = 0;
    bool first = true;
    for (;;) {
        size_t end = text.find('\n', position);
        if (end == std::string_view::npos) {
            // Without its end, a first line long enough to show that it is no status line is refused at once.
            bool statusLike = text.size() < HTTP_VERSION_PREFIX.size() || text.starts_with(HTTP_VERSION_PREFIX);
            return first && !statusLike ? HeadState::MALFORMED : HeadState::INCOMPLETE;
        }
        std::string_view line = text.substr(position, end - position);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        position = end + 1;
        if (first) {
            std::optional<uint32_t> status = ParseStatusLine(line);
            if (!status.has_value())
                return HeadState::MALFORMED;
            head->status = *status;
            first = false;
            continue;
        }
        if (line.empty()) {
            head->headBytes = position;
            return HeadState::COMPLETE;
        }
        if (!TakeHeader(line, head))
            return HeadState::MALFORMED;
    }
}

}  // namespace xodk::online::services
