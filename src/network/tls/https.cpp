// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// HTTPS GET and downloads (<xodk/network/tls.hpp>): HTTP/1.1 requests (RFC 9112) with "Connection: close" over a TLS
// connection, redirects followed (RFC 9110 section 15.4), the body read by Content-Length, by chunks or to the close,
// whole into memory or streamed into a file replaced safely (<xodk/runtime/files/safe_save.hpp>).

#include <xodk/network/tls.hpp>

#include <xodk/crypto/hash.hpp>
#include <xodk/runtime/files/safe_save.hpp>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string>
#include <string_view>
#include <strings.h>

namespace xodk::network::tls {

namespace {

constexpr uint16_t HTTPS_PORT = 443;
// The most the header lines may take.
constexpr size_t MOST_HEADER_BYTES = 64 * 1024;
// The longest line a chunked body's size may take (the size and its extensions).
constexpr size_t MOST_CHUNK_LINE_BYTES = 1024;
// How much one receive asks for.
constexpr size_t RECEIVE_PIECE_BYTES = 16 * 1024;

// --- URLs and headers

struct Url {
    std::string host;
    uint16_t port;
    std::string path;
};

// "https://host[:port][/path]"; false for anything else.
bool ParseUrl(std::string_view url, Url *parsed)
{
    constexpr std::string_view SCHEME = "https://";
    if (!url.starts_with(SCHEME))
        return false;
    url.remove_prefix(SCHEME.size());
    url = url.substr(0, url.find('#'));
    size_t pathStart = url.find_first_of("/?");
    std::string_view authority = url.substr(0, pathStart);
    parsed->path = pathStart == std::string_view::npos ? "/" : std::string(url.substr(pathStart));
    if (parsed->path.starts_with('?'))
        parsed->path.insert(0, "/");
    parsed->port = HTTPS_PORT;
    size_t colon = authority.rfind(':');
    if (colon != std::string_view::npos) {
        std::string_view port = authority.substr(colon + 1);
        unsigned int number = 0;
        std::from_chars_result read = std::from_chars(port.data(), port.data() + port.size(), number);
        if (read.ec != std::errc() || read.ptr != port.data() + port.size() || number == 0 || number > 0xFFFF)
            return false;
        parsed->port = static_cast<uint16_t>(number);
        authority = authority.substr(0, colon);
    }
    if (authority.empty())
        return false;
    parsed->host = std::string(authority);
    return true;
}

// Whether two header names are the same (case does not matter).
bool IsSameHeaderName(std::string_view first, std::string_view second)
{
    return first.size() == second.size() && strncasecmp(first.data(), second.data(), first.size()) == 0;
}

// The value of header name in headers (case does not matter), or empty.
std::string_view HeaderValue(std::string_view headers, std::string_view name)
{
    size_t start = 0;
    while (start < headers.size()) {
        size_t end = headers.find("\r\n", start);
        std::string_view line = headers.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        size_t colon = line.find(':');
        if (colon != std::string_view::npos && IsSameHeaderName(line.substr(0, colon), name)) {
            std::string_view value = line.substr(colon + 1);
            while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
                value.remove_prefix(1);
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
                value.remove_suffix(1);
            return value;
        }
        if (end == std::string_view::npos)
            break;
        start = end + 2;
    }
    return {};
}

// Whether headers holds one named name.
bool HasHeader(std::span<const HttpHeader> headers, std::string_view name)
{
    return std::ranges::any_of(headers, [name](const HttpHeader &header) {
        return IsSameHeaderName(header.name, name);
    });
}

// Whether text could break a request's header lines (a line end or a NUL in it).
bool HasLineBreak(std::string_view text)
{
    return text.find_first_of(std::string_view("\r\n\0", 3)) != std::string_view::npos;
}

// The URL a redirect's Location leads to from current: https:// URLs and paths on the same server. REDIRECT_NOT_HTTPS
// for another scheme.
Result FollowLocation(const Url &current, std::string_view location, Url *next)
{
    if (location.starts_with("https://"))
        return ParseUrl(location, next) ? Result::SUCCESS : Result::PROTOCOL_ERROR;
    if (location.find("://") != std::string_view::npos || location.starts_with("//"))
        return Result::REDIRECT_NOT_HTTPS;
    *next = current;
    location = location.substr(0, location.find('#'));
    if (location.starts_with('/')) {
        next->path = std::string(location);
    } else {
        std::string_view folder = std::string_view(current.path).substr(0, current.path.find('?'));
        next->path = std::string(folder.substr(0, folder.rfind('/') + 1)) + std::string(location);
    }
    return Result::SUCCESS;
}

// Whether status is a redirect a client follows with a GET.
bool IsRedirect(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

// --- Responses

// A response being read: its connection, status and header lines, and what arrived after them and is not used yet.
struct ResponseReader {
    Connection connection;
    int status = 0;
    std::string headers;
    std::string pending;
};

// Appends what arrives next to reader.pending; CLOSED when the server has closed the connection.
Result ReceiveMore(ResponseReader &reader)
{
    size_t start = reader.pending.size();
    reader.pending.resize(start + RECEIVE_PIECE_BYTES);
    size_t count = 0;
    Result result = Receive(reader.connection, std::as_writable_bytes(std::span(reader.pending).subspan(start)), &count);
    reader.pending.resize(start + (result == Result::SUCCESS ? count : 0));
    return result;
}

// Connects to url's server, sends a GET with headers and reads the status line and the header lines.
Result RequestResponse(const Url &url, const ClientSettings &settings, std::span<const HttpHeader> headers, ResponseReader *reader)
{
    *reader = ResponseReader{};
    std::string request = "GET " + url.path + " HTTP/1.1\r\nHost: " + url.host;
    if (url.port != HTTPS_PORT)
        request += ":" + std::to_string(url.port);
    request += "\r\n";
    if (!HasHeader(headers, "User-Agent"))
        request += "User-Agent: XODK\r\n";
    if (!HasHeader(headers, "Accept"))
        request += "Accept: */*\r\n";
    for (const HttpHeader &header : headers) {
        if (header.name.empty() || HasLineBreak(header.name) || HasLineBreak(header.value))
            return Result::INVALID_ARGUMENT;
        request += std::string(header.name) + ": " + std::string(header.value) + "\r\n";
    }
    request += "Connection: close\r\n\r\n";

    ClientSettings connectionSettings = settings;
    if (connectionSettings.applicationProtocol == nullptr)
        connectionSettings.applicationProtocol = "http/1.1";
    Result result = Connect(reader->connection, url.host.c_str(), url.port, connectionSettings);
    if (result != Result::SUCCESS)
        return result;
    result = Send(reader->connection, request);
    if (result != Result::SUCCESS)
        return result;
    size_t headerEnd = std::string::npos;
    while ((headerEnd = reader->pending.find("\r\n\r\n")) == std::string::npos) {
        if (reader->pending.size() > MOST_HEADER_BYTES)
            return Result::PROTOCOL_ERROR;
        result = ReceiveMore(*reader);
        if (result == Result::CLOSED)
            return Result::PROTOCOL_ERROR;
        if (result != Result::SUCCESS)
            return result;
    }
    std::string_view head(reader->pending.data(), headerEnd);
    size_t statusStart = head.find(' ');
    if (!head.starts_with("HTTP/1.") || statusStart == std::string_view::npos)
        return Result::PROTOCOL_ERROR;
    std::from_chars(head.data() + statusStart + 1, head.data() + head.size(), reader->status);
    size_t firstHeader = head.find("\r\n");
    reader->headers = firstHeader == std::string_view::npos ? std::string() : std::string(head.substr(firstHeader + 2));
    reader->pending.erase(0, headerEnd + 4);
    return Result::SUCCESS;
}

// Requests url and follows its redirects as options say, leaving reader at the last response's body.
Result OpenResponse(const char *url, const ClientSettings &settings, const HttpRequestOptions &options, ResponseReader *reader)
{
    Url current;
    if (!ParseUrl(url, &current))
        return Result::INVALID_ARGUMENT;
    for (unsigned int redirects = 0;; redirects++) {
        Result result = RequestResponse(current, settings, options.headers, reader);
        if (result != Result::SUCCESS || options.mostRedirects == 0 || !IsRedirect(reader->status))
            return result;
        std::string_view location = HeaderValue(reader->headers, "Location");
        if (location.empty())
            return Result::SUCCESS;
        if (redirects == options.mostRedirects)
            return Result::TOO_MANY_REDIRECTS;
        Url next;
        result = FollowLocation(current, location, &next);
        if (result != Result::SUCCESS)
            return result;
        current = std::move(next);
    }
}

// --- Bodies

// Takes a body's pieces as they arrive; a result other than SUCCESS stops the reading and is returned.
using BodyReceiver = std::function<Result(std::string_view piece)>;

// Passes the next length bytes of the body to receiver.
Result ReadBodyBytes(ResponseReader &reader, uint64_t length, const BodyReceiver &receiver)
{
    while (length > 0) {
        if (reader.pending.empty()) {
            Result result = ReceiveMore(reader);
            if (result == Result::CLOSED)
                return Result::PROTOCOL_ERROR;
            if (result != Result::SUCCESS)
                return result;
            continue;
        }
        size_t take = static_cast<size_t>(std::min<uint64_t>(reader.pending.size(), length));
        Result result = receiver(std::string_view(reader.pending).substr(0, take));
        if (result != Result::SUCCESS)
            return result;
        reader.pending.erase(0, take);
        length -= take;
    }
    return Result::SUCCESS;
}

// Makes sure reader.pending holds at least count bytes.
Result ReceiveAtLeast(ResponseReader &reader, size_t count)
{
    while (reader.pending.size() < count) {
        Result result = ReceiveMore(reader);
        if (result == Result::CLOSED)
            return Result::PROTOCOL_ERROR;
        if (result != Result::SUCCESS)
            return result;
    }
    return Result::SUCCESS;
}

// A chunked body (RFC 9112 section 7.1), decoded as it arrives; the trailer after the last chunk is left unread.
Result ReadChunkedBody(ResponseReader &reader, const BodyReceiver &receiver)
{
    for (;;) {
        size_t lineEnd = std::string::npos;
        while ((lineEnd = reader.pending.find("\r\n")) == std::string::npos) {
            if (reader.pending.size() > MOST_CHUNK_LINE_BYTES)
                return Result::PROTOCOL_ERROR;
            Result result = ReceiveAtLeast(reader, reader.pending.size() + 1);
            if (result != Result::SUCCESS)
                return result;
        }
        uint64_t size = 0;
        std::from_chars_result read = std::from_chars(reader.pending.data(), reader.pending.data() + lineEnd, size, 16);
        if (read.ec != std::errc() || read.ptr == reader.pending.data())
            return Result::PROTOCOL_ERROR;
        reader.pending.erase(0, lineEnd + 2);
        if (size == 0)
            return Result::SUCCESS;
        Result result = ReadBodyBytes(reader, size, receiver);
        if (result == Result::SUCCESS)
            result = ReceiveAtLeast(reader, 2);
        if (result != Result::SUCCESS)
            return result;
        if (!reader.pending.starts_with("\r\n"))
            return Result::PROTOCOL_ERROR;
        reader.pending.erase(0, 2);
    }
}

// A body that ends when the server closes the connection.
Result ReadBodyToClose(ResponseReader &reader, const BodyReceiver &receiver)
{
    for (;;) {
        if (!reader.pending.empty()) {
            Result result = receiver(reader.pending);
            if (result != Result::SUCCESS)
                return result;
            reader.pending.clear();
        }
        Result result = ReceiveMore(reader);
        if (result == Result::CLOSED)
            return Result::SUCCESS;
        if (result != Result::SUCCESS)
            return result;
    }
}

// The body's length from Content-Length; false (and 0) when the response has none or is chunked.
bool GetContentLength(const ResponseReader &reader, uint64_t *length)
{
    *length = 0;
    if (HeaderValue(reader.headers, "Transfer-Encoding").find("chunked") != std::string_view::npos)
        return false;
    std::string_view value = HeaderValue(reader.headers, "Content-Length");
    if (value.empty())
        return false;
    std::from_chars_result read = std::from_chars(value.data(), value.data() + value.size(), *length);
    if (read.ec == std::errc() && read.ptr == value.data() + value.size())
        return true;
    *length = 0;
    return false;
}

// Passes the response's body to receiver as it arrives, however the server sends it.
Result ReadBody(ResponseReader &reader, const BodyReceiver &receiver)
{
    if (reader.status == 204 || reader.status == 304 || (reader.status >= 100 && reader.status < 200))
        return Result::SUCCESS;
    if (HeaderValue(reader.headers, "Transfer-Encoding").find("chunked") != std::string_view::npos)
        return ReadChunkedBody(reader, receiver);
    uint64_t length = 0;
    if (GetContentLength(reader, &length))
        return ReadBodyBytes(reader, length, receiver);
    return ReadBodyToClose(reader, receiver);
}

}  // namespace

// --- HTTPS GET

Result HttpsGet(const char *url, const ClientSettings &settings, const HttpRequestOptions &options, HttpResponse *response,
                size_t maximumBodyBytes)
{
    if (url == nullptr || response == nullptr)
        return Result::INVALID_ARGUMENT;
    *response = HttpResponse{};
    ResponseReader reader;
    Result result = OpenResponse(url, settings, options, &reader);
    response->status = reader.status;
    response->headers = reader.headers;
    if (result != Result::SUCCESS)
        return result;
    return ReadBody(reader, [response, maximumBodyBytes](std::string_view piece) {
        if (response->body.size() + piece.size() > maximumBodyBytes)
            return Result::OUT_OF_MEMORY;
        response->body.append(piece);
        return Result::SUCCESS;
    });
}

Result HttpsGet(const char *url, const ClientSettings &settings, HttpResponse *response, size_t maximumBodyBytes)
{
    HttpRequestOptions options;
    options.mostRedirects = 0;
    return HttpsGet(url, settings, options, response, maximumBodyBytes);
}

// --- Downloads

Result DownloadFileOverHttps(const char *url, const ClientSettings &settings, const DownloadSettings &download, const char *path, int *status)
{
    namespace safe_save = runtime::files::safe_save;
    if (status != nullptr)
        *status = 0;
    if (url == nullptr || path == nullptr)
        return Result::INVALID_ARGUMENT;
    ResponseReader reader;
    Result result = OpenResponse(url, settings, download.request, &reader);
    if (status != nullptr)
        *status = reader.status;
    if (result != Result::SUCCESS)
        return result;
    if (reader.status < 200 || reader.status >= 300)
        return Result::HTTP_ERROR_STATUS;

    // 0 when the server does not say.
    uint64_t totalBytes = 0;
    GetContentLength(reader, &totalBytes);
    if (download.reportProgress && !download.reportProgress(0, totalBytes))
        return Result::STOPPED;
    // Without Commit, the replacement deletes its temporary file when it goes out of scope, and path stays as it was.
    safe_save::FileReplacement replacement;
    if (replacement.Begin(path) != safe_save::Result::SUCCESS)
        return Result::WRITE_FAILED;
    crypto::hash::SHA256Hash hash;
    uint64_t receivedBytes = 0;
    result = ReadBody(reader, [&](std::string_view piece) {
        std::span<const std::byte> bytes = std::as_bytes(std::span(piece));
        if (replacement.Write(bytes) != safe_save::Result::SUCCESS)
            return Result::WRITE_FAILED;
        hash.AddBytes(bytes);
        receivedBytes += piece.size();
        if (download.reportProgress && !download.reportProgress(receivedBytes, totalBytes))
            return Result::STOPPED;
        return Result::SUCCESS;
    });
    if (result != Result::SUCCESS)
        return result;
    if (download.expectedSHA256 != nullptr && hash.FinishDigest() != *download.expectedSHA256)
        return Result::CHECKSUM_MISMATCH;
    if (replacement.Commit() != safe_save::Result::SUCCESS)
        return Result::WRITE_FAILED;
    return Result::SUCCESS;
}

}  // namespace xodk::network::tls
