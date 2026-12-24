// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// TLS (xodk::network::tls) against the PC's servers: the random generator, the certificate authorities (the test
// authority and Mozilla's bundle from the disc), handshakes with TLS 1.2 and 1.3, RSA and ECDSA keys and each key
// exchange (with their times), the certificate failures (expired, another name, an authority not trusted), HTTPS GET
// (Content-Length and chunked), its request headers and redirects, downloads to a file (progress, SHA-256 check, stop,
// error status), the transfer speed with each cipher, and real sites when xemu reaches the internet: a page, GitHub's
// API with its Accept header, and a Git LFS file on GitHub, whose raw URL redirects to another server and whose SHA-256
// its LFS pointer gives.

#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <xodk/crypto/hash.hpp>
#include <xodk/network/tls.h>
#include <xodk/network/tls.hpp>
#include <xodk/runtime/files/safe_save.hpp>

#include "checks.hpp"

namespace tests::network {

namespace {

namespace tls = xodk::network::tls;

// The test authority on the disc (make_certificates.py) and the SDK's Mozilla bundle (XODK_CA_BUNDLE).
constexpr const char *TEST_AUTHORITY_PATH = "D:\\certificates\\test_ca.pem";

tls::CertificateAuthorities testAuthority;
tls::CertificateAuthorities mozillaAuthorities;

tls::ClientSettings TestSettings()
{
    tls::ClientSettings settings;
    settings.authorities = &testAuthority;
    settings.timeout = std::chrono::milliseconds(20000);
    return settings;
}

const char *NameOf(tls::KeyExchange keyExchange)
{
    switch (keyExchange) {
    case tls::KeyExchange::X25519:
        return "X25519";
    case tls::KeyExchange::P256:
        return "P-256";
    case tls::KeyExchange::P384:
        return "P-384";
    default:
        return "any";
    }
}

void TestRandom()
{
    std::byte first[32];
    std::byte second[32];
    bool generated = tls::GenerateRandom(first) == tls::Result::SUCCESS && tls::GenerateRandom(second) == tls::Result::SUCCESS;
    tls::RandomInfo info = tls::GetRandomInfo();
    Check(generated && info.seeded && std::memcmp(first, second, sizeof(first)) != 0, "random generator seeded",
          std::format("{} ms, seed file read {}, written {}", info.seedingMilliseconds, info.seedFileRead, info.seedFileWritten));
    std::error_code error;
    uintmax_t seedBytes = std::filesystem::file_size(RANDOM_SEED_PATH, error);
    Check(!error && seedBytes == 64 && info.seedFileWritten, "C: the seed file where xodk_tls_set_random_seed_file put it",
          error ? error.message() : std::format("{} bytes", seedBytes));
}

void TestAuthorities()
{
    size_t count = 0;
    tls::Result loaded = tls::LoadCertificateAuthorities(testAuthority, TEST_AUTHORITY_PATH, &count);
    Check(loaded == tls::Result::SUCCESS && count == 1, "load the test authority", std::format("{}, {}", tls::DescribeResult(loaded), count));
    auto started = std::chrono::steady_clock::now();
    loaded = tls::LoadCertificateAuthorities(mozillaAuthorities, tls::DISC_CA_BUNDLE_PATH, &count);
    auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    Check(loaded == tls::Result::SUCCESS && count > 100, "load Mozilla's bundle", std::format("{} certificates in {} ms", count, milliseconds));
    tls::CertificateAuthorities missing;
    Check(tls::LoadCertificateAuthorities(missing, "D:\\no_such_file.pem") == tls::Result::FILE_UNREADABLE, "a missing file",
          "FILE_UNREADABLE");
    const char garbage[] = "-----BEGIN CERTIFICATE-----\nnot base64\n-----END CERTIFICATE-----\n";
    Check(tls::AddCertificateAuthorities(missing, std::as_bytes(std::span(garbage))) == tls::Result::BAD_CERTIFICATE_DATA, "bad PEM",
          "BAD_CERTIFICATE_DATA");
}

// A handshake, an echo over it, and its time.
void TestHandshake(uint16_t port, const char *server, tls::Version version, tls::KeyExchange keyExchange)
{
    tls::ClientSettings settings = TestSettings();
    settings.minimumVersion = version;
    settings.maximumVersion = version;
    settings.keyExchange = keyExchange;
    tls::Connection connection;
    tls::Result result = tls::Connect(connection, HOST_ADDRESS, port, settings);
    std::string check = std::format("handshake {} {} {}", version == tls::Version::TLS_1_3 ? "TLS 1.3" : "TLS 1.2", server, NameOf(keyExchange));
    if (result != tls::Result::SUCCESS) {
        Check(false, check, tls::DescribeResult(result));
        return;
    }
    tls::SessionInfo info = tls::GetSessionInfo(connection);
    const char message[] = "over TLS";
    size_t received = 0;
    std::byte reply[sizeof(message)];
    bool echoed = tls::Send(connection, std::as_bytes(std::span(message))) == tls::Result::SUCCESS &&
                  tls::Receive(connection, reply, &received) == tls::Result::SUCCESS && received > 0;
    Check(echoed, check, std::format("{} {}, {} ms", info.version, info.cipherSuite, info.handshakeMilliseconds));
}

void TestHandshakes()
{
    TestHandshake(TLS13_RSA_PORT, "RSA-2048", tls::Version::TLS_1_3, tls::KeyExchange::X25519);
    TestHandshake(TLS13_RSA_PORT, "RSA-2048", tls::Version::TLS_1_3, tls::KeyExchange::P256);
    TestHandshake(TLS13_ECDSA_PORT, "ECDSA P-256", tls::Version::TLS_1_3, tls::KeyExchange::X25519);
    TestHandshake(TLS13_ECDSA_PORT, "ECDSA P-256", tls::Version::TLS_1_3, tls::KeyExchange::P256);
    TestHandshake(TLS12_RSA_PORT, "RSA-2048", tls::Version::TLS_1_2, tls::KeyExchange::X25519);
    TestHandshake(TLS12_RSA_PORT, "RSA-2048", tls::Version::TLS_1_2, tls::KeyExchange::P256);
    // TLS 1.2 ties the certificate's curve to the groups offered: an ECDSA P-256 server needs P-256 among them.
    TestHandshake(TLS12_ECDSA_PORT, "ECDSA P-256", tls::Version::TLS_1_2, tls::KeyExchange::ANY);
    TestHandshake(TLS12_ECDSA_PORT, "ECDSA P-256", tls::Version::TLS_1_2, tls::KeyExchange::P256);
    TestHandshake(TLS13_ECDSA_PORT, "ECDSA P-256", tls::Version::TLS_1_3, tls::KeyExchange::P384);
}

// Over a socket the test connects itself, verified for the certificate's name rather than its address.
void TestSecureByName()
{
    int socket = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(TLS13_ECDSA_PORT);
    inet_pton(AF_INET, HOST_ADDRESS, &address.sin_addr);
    if (connect(socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        close(socket);
        Check(false, "Secure over a connected socket", "connect failed");
        return;
    }
    tls::Connection connection;
    tls::Result result = tls::Secure(connection, socket, TEST_SERVER_NAME, TestSettings());
    Check(result == tls::Result::SUCCESS, "Secure over a connected socket, by name", tls::DescribeResult(result));
}

// The protocol offered with ALPN is the one the server chooses, and none is chosen when none is offered.
void TestApplicationProtocol()
{
    tls::Connection connection;
    tls::ClientSettings offering = TestSettings();
    offering.applicationProtocol = "xodk-test";
    tls::Result result = tls::Connect(connection, HOST_ADDRESS, TLS13_ECDSA_PORT, offering);
    const char *chosen = tls::GetSessionInfo(connection).applicationProtocol;
    Check(result == tls::Result::SUCCESS && chosen != nullptr && std::string_view(chosen) == "xodk-test", "ALPN protocol chosen",
          chosen != nullptr ? chosen : tls::DescribeResult(result));
    result = tls::Connect(connection, HOST_ADDRESS, TLS12_RSA_PORT, TestSettings());
    Check(result == tls::Result::SUCCESS && tls::GetSessionInfo(connection).applicationProtocol == nullptr, "no ALPN protocol without an offer",
          tls::DescribeResult(result));
}

// A connection pinned to the server's certificate or key is made, also to a server no authority vouches for; one pinned
// to another server's is not.
void TestPins()
{
    tls::Connection connection;
    tls::ClientSettings unverified = TestSettings();
    unverified.verification = tls::Verification::DO_NOT_VERIFY;
    unverified.authorities = nullptr;
    tls::SHA256Fingerprint certificate{};
    tls::SHA256Fingerprint publicKey{};
    tls::SHA256Fingerprint otherCertificate{};
    tls::SHA256Fingerprint otherPublicKey{};
    bool read = tls::Connect(connection, HOST_ADDRESS, TLS_UNTRUSTED_PORT, unverified) == tls::Result::SUCCESS &&
                tls::GetCertificateFingerprints(connection, &certificate, &publicKey) &&
                tls::Connect(connection, HOST_ADDRESS, TLS13_RSA_PORT, unverified) == tls::Result::SUCCESS &&
                tls::GetCertificateFingerprints(connection, &otherCertificate, &otherPublicKey);
    Check(read && certificate != otherCertificate && publicKey != otherPublicKey && certificate != publicKey, "certificate fingerprints read",
          xodk::crypto::hash::FormatDigestHex(publicKey));
    if (!read)
        return;
    tls::ClientSettings pinned = unverified;
    pinned.pinnedPublicKey = &publicKey;
    tls::Result result = tls::Connect(connection, HOST_ADDRESS, TLS_UNTRUSTED_PORT, pinned);
    Check(result == tls::Result::SUCCESS, "pinned public key, unverified server", tls::DescribeResult(result));
    pinned.pinnedCertificate = &certificate;
    result = tls::Connect(connection, HOST_ADDRESS, TLS_UNTRUSTED_PORT, pinned);
    Check(result == tls::Result::SUCCESS, "pinned certificate and public key", tls::DescribeResult(result));
    pinned.pinnedCertificate = &otherCertificate;
    result = tls::Connect(connection, HOST_ADDRESS, TLS_UNTRUSTED_PORT, pinned);
    Check(result == tls::Result::CERTIFICATE_PIN_MISMATCH && !connection.IsOpen(), "another certificate's pin refused", tls::DescribeResult(result));
    tls::ClientSettings verified = TestSettings();
    verified.pinnedPublicKey = &publicKey;
    result = tls::Connect(connection, HOST_ADDRESS, TLS13_RSA_PORT, verified);
    Check(result == tls::Result::CERTIFICATE_PIN_MISMATCH, "a verified server with another key refused", tls::DescribeResult(result));
    verified.pinnedPublicKey = &otherPublicKey;
    result = tls::Connect(connection, HOST_ADDRESS, TLS13_RSA_PORT, verified);
    Check(result == tls::Result::SUCCESS, "a verified server with the pinned key", tls::DescribeResult(result));
}

std::vector<std::byte> ReadFileBytes(const char *path)
{
    std::vector<std::byte> bytes;
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
        return bytes;
    std::byte piece[1024];
    for (size_t count = std::fread(piece, 1, sizeof(piece), file); count > 0; count = std::fread(piece, 1, sizeof(piece), file))
        bytes.insert(bytes.end(), piece, piece + count);
    std::fclose(file);
    return bytes;
}

// The C twins over a socket the test connects itself, and the random bytes.
void TestSecureFromC()
{
    uint8_t random[16] = {};
    uint8_t zeros[16] = {};
    Check(xodk_tls_generate_random(random, sizeof(random)) && std::memcmp(random, zeros, sizeof(random)) != 0, "C: random bytes", "");
    int socket = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(TLS13_ECDSA_PORT);
    inet_pton(AF_INET, HOST_ADDRESS, &address.sin_addr);
    if (connect(socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        close(socket);
        Check(false, "C: xodk_tls_secure over a connected socket", "connect failed");
        return;
    }
    xodk_tls_authorities *authorities = xodk_tls_authorities_create();
    size_t count = 0;
    xodk_tls_authorities_load(authorities, TEST_AUTHORITY_PATH, &count);
    xodk_tls_settings settings;
    xodk_tls_settings_default(&settings);
    settings.authorities = authorities;
    xodk_tls_connection *connection = nullptr;
    xodk_tls_result result = xodk_tls_secure(socket, TEST_SERVER_NAME, &settings, &connection);
    Check(result == XODK_TLS_SUCCESS && connection != nullptr, "C: xodk_tls_secure over a connected socket", xodk_tls_describe_result(result));
    if (connection != nullptr)
        xodk_tls_close(connection);
    xodk_tls_authorities_destroy(authorities);
}

// The console as the TLS server: the PC connects to its port 80 four times, each time with a line in the clear first
// (as an FTP client's AUTH TLS), a full handshake and a resumed one with TLS 1.2 and again with TLS 1.3.
void TestServer()
{
    tls::ServerIdentity identity;
    tls::Result loaded = tls::LoadServerIdentity(identity, "D:\\certificates\\server_rsa.pem", "D:\\certificates\\server_rsa.key");
    Check(loaded == tls::Result::SUCCESS && identity.IsLoaded(), "server certificate and key loaded", tls::DescribeResult(loaded));
    tls::ServerIdentity mismatched;
    tls::Result refused = tls::LoadServerIdentity(mismatched, TEST_AUTHORITY_PATH, "D:\\certificates\\server_rsa.key");
    Check(refused == tls::Result::BAD_CERTIFICATE_DATA && !mismatched.IsLoaded(), "a key that is not the certificate's is refused",
          tls::DescribeResult(refused));
    // The same identity from the files' bytes.
    std::vector<std::byte> certificateBytes = ReadFileBytes("D:\\certificates\\server_rsa.pem");
    std::vector<std::byte> keyBytes = ReadFileBytes("D:\\certificates\\server_rsa.key");
    tls::ServerIdentity fromMemory;
    tls::Result added = tls::AddServerIdentity(fromMemory, certificateBytes, keyBytes);
    Check(added == tls::Result::SUCCESS && fromMemory.IsLoaded(), "server certificate and key from memory", tls::DescribeResult(added));
    if (loaded != tls::Result::SUCCESS)
        return;
    int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_port = htons(80);
    bool listening = listener >= 0 && bind(listener, reinterpret_cast<sockaddr *>(&any), sizeof(any)) == 0 && listen(listener, 4) == 0;
    tls::HttpResponse response;
    tls::Result asked = tls::HttpsGet(std::format("https://{}:{}/tls_client", HOST_ADDRESS, HTTPS_PORT).c_str(), TestSettings(), &response);
    if (!listening || asked != tls::Result::SUCCESS || response.body != "started\n") {
        Skip("TLS server", listening ? "host_servers.py runs without --console-server" : "port 80 could not be listened on");
        close(listener);
        return;
    }
    tls::ServerSettings settings;
    settings.identity = &identity;
    settings.timeout = std::chrono::seconds(10);
    for (int number = 0; number < 4; number++) {
        std::string check = std::format("TLS server, {} handshake with TLS 1.{}", number % 2 == 0 ? "full" : "resumed", number < 2 ? 2 : 3);
        pollfd waited{listener, POLLIN, 0};
        int client = poll(&waited, 1, 15000) == 1 ? accept(listener, nullptr, nullptr) : -1;
        char line[32] = {};
        if (client < 0 || recv(client, line, sizeof(line) - 1, 0) <= 0 || send(client, "234 go\r\n", 8, 0) != 8) {
            Check(false, check, client < 0 ? "no connection from the PC" : "no line in the clear");
            if (client >= 0)
                close(client);
            continue;
        }
        tls::Connection connection;
        tls::Result secured = tls::SecureAsServer(connection, client, settings);
        std::byte message[64];
        size_t received = 0;
        bool echoed = secured == tls::Result::SUCCESS && tls::Receive(connection, message, &received) == tls::Result::SUCCESS &&
                      tls::Send(connection, std::span(message, received)) == tls::Result::SUCCESS;
        tls::SessionInfo info = tls::GetSessionInfo(connection);
        bool expected = echoed && info.resumed == (number % 2 == 1) && std::string_view(info.version) == (number < 2 ? "TLSv1.2" : "TLSv1.3");
        Check(expected, check, std::format("{}, {} {}, resumed {}, {} ms", tls::DescribeResult(secured), info.version, info.cipherSuite,
                                           info.resumed, info.handshakeMilliseconds));
    }
    close(listener);
}

void TestFailures()
{
    tls::Connection connection;
    tls::Result result = tls::Connect(connection, HOST_ADDRESS, TLS_EXPIRED_PORT, TestSettings());
    Check(result == tls::Result::CERTIFICATE_EXPIRED, "expired certificate refused", tls::DescribeResult(result));
    tls::ClientSettings ignoreDates = TestSettings();
    ignoreDates.validityDates = tls::ValidityDates::NEVER_CHECK;
    result = tls::Connect(connection, HOST_ADDRESS, TLS_EXPIRED_PORT, ignoreDates);
    Check(result == tls::Result::SUCCESS && !tls::GetSessionInfo(connection).datesChecked, "expired certificate with dates not checked",
          tls::DescribeResult(result));
    result = tls::Connect(connection, HOST_ADDRESS, TLS_OTHER_NAME_PORT, TestSettings());
    Check(result == tls::Result::CERTIFICATE_NAME_MISMATCH, "certificate for another name refused", tls::DescribeResult(result));
    result = tls::Connect(connection, HOST_ADDRESS, TLS_UNTRUSTED_PORT, TestSettings());
    Check(result == tls::Result::CERTIFICATE_UNTRUSTED, "untrusted authority refused", tls::DescribeResult(result));
    tls::ClientSettings mozilla = TestSettings();
    mozilla.authorities = &mozillaAuthorities;
    result = tls::Connect(connection, HOST_ADDRESS, TLS13_ECDSA_PORT, mozilla);
    Check(result == tls::Result::CERTIFICATE_UNTRUSTED, "test server against Mozilla's bundle", tls::DescribeResult(result));
    tls::ClientSettings none = TestSettings();
    none.verification = tls::Verification::DO_NOT_VERIFY;
    none.authorities = nullptr;
    result = tls::Connect(connection, HOST_ADDRESS, TLS_UNTRUSTED_PORT, none);
    Check(result == tls::Result::SUCCESS, "DO_NOT_VERIFY connects anyway", tls::DescribeResult(result));
    tls::ClientSettings noAuthorities = TestSettings();
    noAuthorities.authorities = nullptr;
    result = tls::Connect(connection, HOST_ADDRESS, TLS13_ECDSA_PORT, noAuthorities);
    Check(result == tls::Result::NO_AUTHORITIES, "verification without authorities", tls::DescribeResult(result));
    result = tls::Connect(connection, HOST_ADDRESS, CLOSED_PORT, TestSettings());
    Check(result == tls::Result::CONNECTION_FAILED, "nothing listening", tls::DescribeResult(result));
    // Nothing in common: TLS 1.2 with an ECDSA P-256 server and only X25519 offered. The server's alert ends it, and the
    // next connection must work (a reset like this once stalled the console's receiving in xemu, 2026-11-27).
    tls::ClientSettings x25519Only = TestSettings();
    x25519Only.minimumVersion = tls::Version::TLS_1_2;
    x25519Only.maximumVersion = tls::Version::TLS_1_2;
    x25519Only.keyExchange = tls::KeyExchange::X25519;
    result = tls::Connect(connection, HOST_ADDRESS, TLS12_ECDSA_PORT, x25519Only);
    Check(result == tls::Result::HANDSHAKE_FAILED, "nothing in common with the server", tls::DescribeResult(result));
    result = tls::Connect(connection, HOST_ADDRESS, TLS12_ECDSA_PORT, TestSettings());
    Check(result == tls::Result::SUCCESS, "a handshake after a refused one", tls::DescribeResult(result));
    tls::ClientSettings shortWait = TestSettings();
    shortWait.timeout = std::chrono::milliseconds(500);
    result = tls::Connect(connection, HOST_ADDRESS, SILENT_PORT, shortWait);
    Check(result == tls::Result::TIMED_OUT, "a server that never answers", tls::DescribeResult(result));
}

void TestHttps()
{
    std::string base = std::format("https://{}:{}", HOST_ADDRESS, HTTPS_PORT);
    tls::HttpResponse response;
    tls::Result result = tls::HttpsGet((base + "/hello").c_str(), TestSettings(), &response);
    Check(result == tls::Result::SUCCESS && response.status == 200 && response.body == "Hello from the XODK test server.\n",
          "HTTPS GET", std::format("{}, status {}, {} bytes", tls::DescribeResult(result), response.status, response.body.size()));
    result = tls::HttpsGet((base + "/chunked").c_str(), TestSettings(), &response);
    Check(result == tls::Result::SUCCESS && response.body == "Hello from the XODK test server.\n", "HTTPS GET chunked",
          tls::DescribeResult(result));
    result = tls::HttpsGet((base + "/missing").c_str(), TestSettings(), &response);
    Check(result == tls::Result::SUCCESS && response.status == 404, "HTTPS GET 404", std::format("status {}", response.status));
    for (tls::CipherPreference cipher : {tls::CipherPreference::CHACHA20_POLY1305, tls::CipherPreference::AES_GCM}) {
        tls::ClientSettings settings = TestSettings();
        settings.cipher = cipher;
        // The server picks the cipher; TLS 1.2 with ECDSA lets the console's order decide with OpenSSL's defaults.
        auto started = std::chrono::steady_clock::now();
        result = tls::HttpsGet((base + "/big").c_str(), settings, &response);
        auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        bool intact = response.body.size() == 1024 * 1024 && static_cast<uint8_t>(response.body[300]) == 300 % 256;
        Check(result == tls::Result::SUCCESS && intact,
              std::format("HTTPS 1 MiB, {} preferred", cipher == tls::CipherPreference::AES_GCM ? "AES-GCM" : "ChaCha20-Poly1305"),
              std::format("{} ms, {:.2f} MB/s", milliseconds, milliseconds > 0 ? 1048.576 / static_cast<double>(milliseconds) : 0.0));
    }
}

// The folder the download checks write to, on the hard disk.
constexpr const char *DOWNLOAD_FOLDER = "E:\\XODK\\network_sockets";
constexpr const char *DOWNLOAD_PATH = "E:\\XODK\\network_sockets\\download.bin";
// What the PC's /big holds (host_servers.py): bytes 0 to 255 over and over, 1 MiB.
constexpr size_t BIG_BYTES = 1024 * 1024;

void TestHttpsOptions()
{
    std::string base = std::format("https://{}:{}", HOST_ADDRESS, HTTPS_PORT);
    tls::HttpResponse response;
    tls::HttpRequestOptions options;
    tls::Result result = tls::HttpsGet((base + "/redirect_twice").c_str(), TestSettings(), options, &response);
    Check(result == tls::Result::SUCCESS && response.status == 200 && response.body.size() == BIG_BYTES, "HTTPS GET follows two redirects",
          std::format("{}, status {}, {} bytes", tls::DescribeResult(result), response.status, response.body.size()));
    result = tls::HttpsGet((base + "/redirect_relative").c_str(), TestSettings(), options, &response);
    Check(result == tls::Result::SUCCESS && response.body == "Hello from the XODK test server.\n", "HTTPS GET follows a relative redirect",
          tls::DescribeResult(result));
    result = tls::HttpsGet((base + "/redirect").c_str(), TestSettings(), &response);
    Check(result == tls::Result::SUCCESS && response.status == 302, "HTTPS GET without options returns the redirect",
          std::format("status {}", response.status));
    result = tls::HttpsGet((base + "/redirect_loop").c_str(), TestSettings(), options, &response);
    Check(result == tls::Result::TOO_MANY_REDIRECTS, "a redirect loop stops", tls::DescribeResult(result));
    result = tls::HttpsGet((base + "/redirect_http").c_str(), TestSettings(), options, &response);
    Check(result == tls::Result::REDIRECT_NOT_HTTPS, "a redirect to http:// is refused", tls::DescribeResult(result));

    const tls::HttpHeader githubHeaders[] = {{"Accept", "application/vnd.github+json"}, {"X-GitHub-Api-Version", "2022-11-28"}};
    options.headers = githubHeaders;
    result = tls::HttpsGet((base + "/request_headers").c_str(), TestSettings(), options, &response);
    Check(result == tls::Result::SUCCESS && response.body == "application/vnd.github+json\nXODK\n", "a request header replaces Accept",
          std::format("{}, {:?}", tls::DescribeResult(result), response.body));
    const tls::HttpHeader brokenHeaders[] = {{"Accept", "text/plain\r\nX-Injected: yes"}};
    options.headers = brokenHeaders;
    result = tls::HttpsGet((base + "/request_headers").c_str(), TestSettings(), options, &response);
    Check(result == tls::Result::INVALID_ARGUMENT, "a header with a line break is refused", tls::DescribeResult(result));
}

void TestDownloads()
{
    namespace hash = xodk::crypto::hash;
    namespace safe_save = xodk::runtime::files::safe_save;
    std::string base = std::format("https://{}:{}", HOST_ADDRESS, HTTPS_PORT);
    std::error_code error;
    std::filesystem::create_directories(DOWNLOAD_FOLDER, error);
    std::vector<std::byte> big(BIG_BYTES);
    for (size_t index = 0; index < big.size(); index++)
        big[index] = static_cast<std::byte>(index % 256);
    hash::SHA256Digest bigDigest = hash::HashBytesSHA256(big);

    for (const char *path : {"/redirect", "/big_chunked"}) {
        uint64_t lastReceived = 0;
        uint64_t lastTotal = 0;
        unsigned int calls = 0;
        tls::DownloadSettings download;
        download.expectedSHA256 = &bigDigest;
        download.reportProgress = [&](uint64_t receivedBytes, uint64_t totalBytes) {
            lastReceived = receivedBytes;
            lastTotal = totalBytes;
            calls++;
            return true;
        };
        int status = 0;
        auto started = std::chrono::steady_clock::now();
        tls::Result result = tls::DownloadFileOverHttps((base + path).c_str(), TestSettings(), download, DOWNLOAD_PATH, &status);
        auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        hash::SHA256Digest fileDigest;
        bool fileWhole = hash::HashFileSHA256(DOWNLOAD_PATH, &fileDigest) == hash::Result::SUCCESS && fileDigest == bigDigest;
        uint64_t expectedTotal = std::string_view(path) == "/redirect" ? BIG_BYTES : 0;
        Check(result == tls::Result::SUCCESS && status == 200 && fileWhole && lastReceived == BIG_BYTES && lastTotal == expectedTotal && calls > 2,
              std::format("download 1 MiB ({}) with its SHA-256", path),
              std::format("{}, status {}, {} progress calls, last {} of {}, {} ms", tls::DescribeResult(result), status, calls, lastReceived,
                          lastTotal, milliseconds));
    }

    // The failures leave the file as it was: the download above.
    hash::SHA256Digest wrongDigest = bigDigest;
    wrongDigest[0] ^= std::byte{1};
    tls::DownloadSettings wrong;
    wrong.expectedSHA256 = &wrongDigest;
    tls::Result result = tls::DownloadFileOverHttps((base + "/hello").c_str(), TestSettings(), wrong, DOWNLOAD_PATH);
    hash::SHA256Digest fileDigest;
    bool kept = hash::HashFileSHA256(DOWNLOAD_PATH, &fileDigest) == hash::Result::SUCCESS && fileDigest == bigDigest;
    Check(result == tls::Result::CHECKSUM_MISMATCH && kept, "a wrong SHA-256 keeps the old file", tls::DescribeResult(result));

    tls::DownloadSettings stopping;
    stopping.reportProgress = [](uint64_t receivedBytes, uint64_t) {
        return receivedBytes < BIG_BYTES / 4;
    };
    result = tls::DownloadFileOverHttps((base + "/big").c_str(), TestSettings(), stopping, DOWNLOAD_PATH);
    kept = hash::HashFileSHA256(DOWNLOAD_PATH, &fileDigest) == hash::Result::SUCCESS && fileDigest == bigDigest;
    Check(result == tls::Result::STOPPED && kept, "a stopped download keeps the old file", tls::DescribeResult(result));

    int status = 0;
    result = tls::DownloadFileOverHttps((base + "/missing").c_str(), TestSettings(), tls::DownloadSettings{}, DOWNLOAD_PATH, &status);
    Check(result == tls::Result::HTTP_ERROR_STATUS && status == 404, "a 404 is an error status",
          std::format("{}, status {}", tls::DescribeResult(result), status));
    std::string leftover;
    bool noLeftover = safe_save::ReadFileContents(safe_save::MakeTemporaryPath(DOWNLOAD_PATH).c_str(), &leftover) == safe_save::Result::FILE_NOT_FOUND;
    Check(noLeftover, "no temporary file left behind", "");
}

// A public test file on GitHub (github.com/inventer-dev/speed-test-files, MIT), stored with Git LFS: its raw URL
// answers 302 to media.githubusercontent.com, and its LFS pointer gives its size and SHA-256.
constexpr const char *GITHUB_TEST_FILE_URL = "https://github.com/inventer-dev/speed-test-files/raw/main/1MB.bin";
constexpr const char *GITHUB_TEST_FILE_SHA256 = "sha256:30e14955ebf1352266dc2ff8067e68104607e750abb9d3b36582b8af909fcb58";
constexpr const char *GITHUB_API_URL = "https://api.github.com/repos/inventer-dev/speed-test-files";

// Whether result means the internet is out of reach (xemu without it), so the check is skipped.
bool IsUnreachable(tls::Result result)
{
    return result == tls::Result::UNKNOWN_HOST || result == tls::Result::CONNECTION_FAILED || result == tls::Result::TIMED_OUT ||
           result == tls::Result::NETWORK_DOWN;
}

void TestGitHub()
{
    namespace hash = xodk::crypto::hash;
    std::error_code error;
    std::filesystem::create_directories(DOWNLOAD_FOLDER, error);
    tls::ClientSettings settings;
    settings.authorities = &mozillaAuthorities;
    tls::HttpRequestOptions options;
    const tls::HttpHeader githubHeaders[] = {{"Accept", "application/vnd.github+json"}};
    options.headers = githubHeaders;
    tls::HttpResponse response;
    tls::Result result = tls::HttpsGet(GITHUB_API_URL, settings, options, &response);
    if (IsUnreachable(result)) {
        Skip("GitHub's API", std::format("{} (no internet through xemu?)", tls::DescribeResult(result)));
        return;
    }
    Check(result == tls::Result::SUCCESS && response.status == 200 && response.body.find("\"full_name\"") != std::string::npos,
          "GitHub's API with its Accept header", std::format("{}, status {}, {} bytes", tls::DescribeResult(result), response.status,
                                                              response.body.size()));

    hash::SHA256Digest expected;
    bool parsed = hash::ParseDigestHex(GITHUB_TEST_FILE_SHA256, &expected);
    uint64_t lastReceived = 0;
    uint64_t lastTotal = 0;
    tls::DownloadSettings download;
    download.expectedSHA256 = &expected;
    download.reportProgress = [&](uint64_t receivedBytes, uint64_t totalBytes) {
        lastReceived = receivedBytes;
        lastTotal = totalBytes;
        return true;
    };
    int status = 0;
    auto started = std::chrono::steady_clock::now();
    result = tls::DownloadFileOverHttps(GITHUB_TEST_FILE_URL, settings, download, DOWNLOAD_PATH, &status);
    auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    Check(parsed && result == tls::Result::SUCCESS && status == 200 && lastReceived == BIG_BYTES && lastTotal == BIG_BYTES,
          "a 1 MiB file from GitHub through its redirect, SHA-256 checked",
          std::format("{}, status {}, {} of {} bytes, {} ms", tls::DescribeResult(result), status, lastReceived, lastTotal, milliseconds));
}

void TestRealSite()
{
    tls::ClientSettings settings;
    settings.authorities = &mozillaAuthorities;
    tls::HttpResponse response;
    auto started = std::chrono::steady_clock::now();
    tls::Result result = tls::HttpsGet("https://example.com/", settings, &response);
    auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    if (IsUnreachable(result)) {
        Skip("HTTPS to example.com", std::format("{} (no internet through xemu?)", tls::DescribeResult(result)));
        return;
    }
    Check(result == tls::Result::SUCCESS && response.status == 200 && response.body.find("Example Domain") != std::string::npos,
          "HTTPS to example.com with Mozilla's bundle",
          std::format("{}, status {}, {} bytes, {} ms", tls::DescribeResult(result), response.status, response.body.size(), milliseconds));
}

}  // namespace

void TestTls()
{
    TestRandom();
    TestAuthorities();
    if (!HostServersReachable()) {
        Skip("TLS to the PC", "host_servers.py is not running");
    } else {
        TestHandshakes();
        TestSecureByName();
        TestApplicationProtocol();
        TestPins();
        TestSecureFromC();
        TestServer();
        TestFailures();
        TestHttps();
        TestHttpsOptions();
        TestDownloads();
    }
    TestRealSite();
    TestGitHub();
}

}  // namespace tests::network
