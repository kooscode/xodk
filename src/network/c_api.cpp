// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The network area's C API (include/xodk/network/*.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md section 8). The C structures carry the C++ ones' layouts, checked here.

#include <bit>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <new>
#include <xodk/network/network.h>
#include <xodk/network/network.hpp>
#include <xodk/network/nic.h>
#include <xodk/network/nic.hpp>
#include <xodk/network/settings.h>
#include <xodk/network/settings.hpp>
#include <xodk/network/sockets.h>
#include <xodk/network/sockets.hpp>
#include <xodk/network/tls.h>
#include <xodk/network/tls.hpp>
#include <cstdlib>
#include <span>
#include <type_traits>
#include <vector>

using namespace xodk::network;

// The C socket handles are the C++ sockets: a handle's address is its socket's (standard layout, no members of its own).
struct xodk_network_tcp_listener : TcpListener {};
struct xodk_network_tcp_connection : TcpConnection {};
struct xodk_network_udp_socket : UdpSocket {};
static_assert(std::is_standard_layout_v<xodk_network_tcp_listener> && std::is_standard_layout_v<xodk_network_tcp_connection>);
static_assert(std::is_standard_layout_v<xodk_network_udp_socket> && sizeof(xodk_network_udp_socket) == sizeof(Socket));

static_assert(sizeof(xodk_network_settings) == sizeof(NetworkSettings));
static_assert(offsetof(xodk_network_settings, flags) == offsetof(NetworkSettings, flags));
static_assert(offsetof(xodk_network_settings, manual) == offsetof(NetworkSettings, manual));
static_assert(offsetof(xodk_network_settings, automatic) == offsetof(NetworkSettings, automatic));
static_assert(offsetof(xodk_network_settings, footer) == offsetof(NetworkSettings, footer));
static_assert(XODK_NETWORK_SETTINGS_MANUAL_ADDRESS == SETTINGS_MANUAL_ADDRESS && XODK_NETWORK_SETTINGS_MANUAL_DNS == SETTINGS_MANUAL_DNS);
static_assert(XODK_NETWORK_STATIC == static_cast<int>(AddressMode::STATIC) && XODK_NETWORK_DHCP == static_cast<int>(AddressMode::DHCP));
static_assert(XODK_NETWORK_INITIALIZE_NO_DHCP_ADDRESS == static_cast<int>(InitializeResult::NO_DHCP_ADDRESS));
static_assert(sizeof(xodk_ipv4_address) == sizeof(Ipv4Address) && sizeof(xodk_ipv4_settings) == sizeof(Ipv4Settings));
static_assert(offsetof(xodk_ipv4_settings, secondary_dns) == offsetof(Ipv4Settings, secondaryDns));
static_assert(sizeof(xodk_network_interface_addresses) == sizeof(InterfaceAddresses));
static_assert(offsetof(xodk_network_interface_addresses, mac_address) == offsetof(InterfaceAddresses, macAddress));
static_assert(offsetof(xodk_network_interface_addresses, link_up) == offsetof(InterfaceAddresses, linkUp));
static_assert(offsetof(xodk_network_interface_addresses, uses_dhcp) == offsetof(InterfaceAddresses, usesDhcp));
static_assert(XODK_NETWORK_FAILED == static_cast<int>(Result::FAILED) && XODK_NETWORK_CLOSED == static_cast<int>(Result::CLOSED));
static_assert(sizeof(xodk_network_endpoint) == sizeof(Endpoint) && offsetof(xodk_network_endpoint, port) == offsetof(Endpoint, port));
static_assert(sizeof(xodk_network_socket_wait) == sizeof(SocketWait) && offsetof(xodk_network_socket_wait, ready) == offsetof(SocketWait, ready));

namespace {

std::chrono::milliseconds TimeoutOf(int32_t milliseconds)
{
    return std::chrono::milliseconds(milliseconds);
}

Endpoint EndpointOf(xodk_network_endpoint endpoint)
{
    return std::bit_cast<Endpoint>(endpoint);
}

xodk_network_result ResultOf(Result result)
{
    return static_cast<xodk_network_result>(result);
}

}  // namespace
static_assert(sizeof(xodk_nic_transmit_buffer) == sizeof(nic::TransmitBuffer));
static_assert(offsetof(xodk_nic_transmit_buffer, context) == offsetof(nic::TransmitBuffer, context));
static_assert(XODK_NIC_START_INTERRUPT_TAKEN == static_cast<int>(nic::StartResult::INTERRUPT_TAKEN));
static_assert(XODK_NIC_START_ALREADY_RUNNING == static_cast<int>(nic::StartResult::ALREADY_RUNNING));
static_assert(XODK_NIC_RECEIVE_BUFFER_BYTES == nic::RECEIVE_BUFFER_BYTES && XODK_NIC_MAX_BUFFERS_PER_PACKET == nic::MAX_BUFFERS_PER_PACKET);

// --- Network

extern "C" const char *xodk_network_describe_initialize_result(xodk_network_initialize_result result)
{
    return DescribeInitializeResult(static_cast<InitializeResult>(result));
}

extern "C" xodk_network_initialize_result xodk_network_initialize(const xodk_ipv4_settings *settings)
{
    return static_cast<xodk_network_initialize_result>(Initialize(reinterpret_cast<const Ipv4Settings *>(settings)));
}

extern "C" void xodk_network_shutdown(void)
{
    Shutdown();
}

extern "C" void xodk_network_shutdown_releasing_lease(void)
{
    Shutdown(true);
}

extern "C" bool xodk_network_is_started(void)
{
    return IsStarted();
}

extern "C" char *xodk_network_format_address(xodk_ipv4_address address, char *text)
{
    std::string formatted = FormatAddress(std::bit_cast<Ipv4Address>(address));
    std::memcpy(text, formatted.c_str(), formatted.size() + 1);
    return text;
}

extern "C" bool xodk_network_parse_address(const char *text, xodk_ipv4_address *address)
{
    std::optional<Ipv4Address> parsed = ParseAddress(text);
    if (parsed)
        *address = std::bit_cast<xodk_ipv4_address>(*parsed);
    return parsed.has_value();
}

extern "C" void xodk_network_get_addresses(xodk_network_interface_addresses *addresses)
{
    *reinterpret_cast<InterfaceAddresses *>(addresses) = GetAddresses();
}

extern "C" bool xodk_network_set_dns_servers(xodk_ipv4_address primary, xodk_ipv4_address secondary)
{
    return SetDnsServers(*reinterpret_cast<Ipv4Address *>(&primary), *reinterpret_cast<Ipv4Address *>(&secondary));
}

extern "C" void xodk_network_clear_name_cache(void)
{
    ClearNameCache();
}

// --- Sockets

extern "C" const char *xodk_network_describe_result(xodk_network_result result)
{
    return DescribeResult(static_cast<Result>(result));
}

extern "C" void xodk_network_close_tcp_listener(xodk_network_tcp_listener *listener)
{
    delete listener;
}

extern "C" void xodk_network_close_tcp_connection(xodk_network_tcp_connection *connection)
{
    delete connection;
}

extern "C" void xodk_network_close_udp_socket(xodk_network_udp_socket *socket)
{
    delete socket;
}

// The open functions make the handle, and free it again when the socket does not open.
extern "C" xodk_network_result xodk_network_listen(uint16_t port, int backlog, xodk_network_tcp_listener **listener)
{
    auto *opened = new xodk_network_tcp_listener;
    Result result = Listen(*opened, port, backlog);
    *listener = result == Result::SUCCESS ? opened : nullptr;
    if (result != Result::SUCCESS)
        delete opened;
    return ResultOf(result);
}

extern "C" xodk_network_result xodk_network_accept(xodk_network_tcp_listener *listener, int32_t timeout_milliseconds,
                                                   xodk_network_tcp_connection **connection, xodk_network_endpoint *peer)
{
    auto *accepted = new xodk_network_tcp_connection;
    Result result = Accept(*listener, *accepted, reinterpret_cast<Endpoint *>(peer), TimeoutOf(timeout_milliseconds));
    *connection = result == Result::SUCCESS ? accepted : nullptr;
    if (result != Result::SUCCESS)
        delete accepted;
    return ResultOf(result);
}

extern "C" xodk_network_result xodk_network_connect(xodk_network_endpoint remote, int32_t timeout_milliseconds, xodk_network_tcp_connection **connection)
{
    auto *connected = new xodk_network_tcp_connection;
    Result result = Connect(*connected, EndpointOf(remote), TimeoutOf(timeout_milliseconds));
    *connection = result == Result::SUCCESS ? connected : nullptr;
    if (result != Result::SUCCESS)
        delete connected;
    return ResultOf(result);
}

extern "C" xodk_network_result xodk_network_send(xodk_network_tcp_connection *connection, const void *data, size_t size, size_t *sent,
                                                 int32_t timeout_milliseconds)
{
    std::span<const std::byte> bytes(static_cast<const std::byte *>(data), size);
    return ResultOf(Send(*connection, bytes, sent, TimeoutOf(timeout_milliseconds)));
}

extern "C" xodk_network_result xodk_network_receive(xodk_network_tcp_connection *connection, void *buffer, size_t size, size_t *received,
                                                    int32_t timeout_milliseconds)
{
    std::span<std::byte> bytes(static_cast<std::byte *>(buffer), size);
    return ResultOf(Receive(*connection, bytes, received, TimeoutOf(timeout_milliseconds)));
}

extern "C" xodk_network_result xodk_network_get_peer(const xodk_network_tcp_connection *connection, xodk_network_endpoint *peer)
{
    return ResultOf(GetPeer(*connection, reinterpret_cast<Endpoint *>(peer)));
}

extern "C" xodk_network_result xodk_network_bind(uint16_t port, xodk_network_udp_socket **socket)
{
    auto *bound = new xodk_network_udp_socket;
    Result result = Bind(*bound, port);
    *socket = result == Result::SUCCESS ? bound : nullptr;
    if (result != Result::SUCCESS)
        delete bound;
    return ResultOf(result);
}

extern "C" xodk_network_result xodk_network_send_to(xodk_network_udp_socket *socket, xodk_network_endpoint remote, const void *data, size_t size)
{
    std::span<const std::byte> bytes(static_cast<const std::byte *>(data), size);
    return ResultOf(SendTo(*socket, EndpointOf(remote), bytes));
}

extern "C" xodk_network_result xodk_network_receive_from(xodk_network_udp_socket *socket, void *buffer, size_t size, size_t *received,
                                                         xodk_network_endpoint *from, int32_t timeout_milliseconds)
{
    std::span<std::byte> bytes(static_cast<std::byte *>(buffer), size);
    return ResultOf(ReceiveFrom(*socket, bytes, received, reinterpret_cast<Endpoint *>(from), TimeoutOf(timeout_milliseconds)));
}

// Each entry's handle is a listener, a connection or a UDP socket, all of which are a Socket at the same address.
extern "C" xodk_network_result xodk_network_wait_for_sockets(xodk_network_socket_wait *sockets, size_t count, int32_t timeout_milliseconds)
{
    return ResultOf(WaitForSockets(std::span(reinterpret_cast<SocketWait *>(sockets), count), TimeoutOf(timeout_milliseconds)));
}

extern "C" xodk_network_result xodk_network_resolve_host(const char *name, xodk_ipv4_address *address)
{
    return ResultOf(ResolveHost(name, reinterpret_cast<Ipv4Address *>(address)));
}

extern "C" xodk_network_result xodk_network_resolve_host_through(xodk_ipv4_address server, const char *name, xodk_ipv4_address *address,
                                                                 int timeout_milliseconds)
{
    return ResultOf(ResolveHostThrough(*reinterpret_cast<Ipv4Address *>(&server), name, reinterpret_cast<Ipv4Address *>(address),
                                       std::chrono::milliseconds(timeout_milliseconds)));
}

// --- Settings

extern "C" bool xodk_network_load_settings(xodk_network_settings *settings)
{
    return LoadNetworkSettings(reinterpret_cast<NetworkSettings *>(settings));
}

extern "C" bool xodk_network_save_settings(const xodk_network_settings *settings)
{
    return SaveNetworkSettings(*reinterpret_cast<const NetworkSettings *>(settings));
}

// --- NIC

extern "C" const char *xodk_nic_describe_start_result(xodk_nic_start_result result)
{
    return nic::DescribeStartResult(static_cast<nic::StartResult>(result));
}

extern "C" xodk_nic_start_result xodk_nic_start(size_t receive_buffer_count, xodk_nic_receive_callback received, size_t transmit_queue_size,
                                                xodk_nic_link_callback link_changed)
{
    return static_cast<xodk_nic_start_result>(nic::Start(receive_buffer_count, received, transmit_queue_size, link_changed));
}

extern "C" void xodk_nic_stop(void)
{
    nic::Stop();
}

extern "C" void xodk_nic_pause_transfers(void)
{
    nic::PauseTransfers();
}

extern "C" void xodk_nic_resume_transfers(void)
{
    nic::ResumeTransfers();
}

extern "C" const uint8_t *xodk_nic_get_mac_address(void)
{
    return nic::GetMacAddress();
}

extern "C" bool xodk_nic_reserve_transmit_buffers(size_t count)
{
    return nic::ReserveTransmitBuffers(count);
}

extern "C" void xodk_nic_submit_transmit_buffers(const xodk_nic_transmit_buffer *buffers, size_t count)
{
    nic::SubmitTransmitBuffers(reinterpret_cast<const nic::TransmitBuffer *>(buffers), count);
}

extern "C" void xodk_nic_release_receive_buffer(void *buffer)
{
    nic::ReleaseReceiveBuffer(buffer);
}

extern "C" bool xodk_nic_is_link_up(void)
{
    return nic::IsLinkUp();
}

// --- TLS

namespace tls = xodk::network::tls;

// The C TLS objects are the C++ ones (standard layout, no members of their own).
struct xodk_tls_authorities : tls::CertificateAuthorities {};
struct xodk_tls_connection : tls::Connection {};
struct xodk_tls_server_identity : tls::ServerIdentity {};
static_assert(XODK_TLS_FAILED == static_cast<int>(tls::Result::FAILED));
static_assert(XODK_TLS_STOPPED == static_cast<int>(tls::Result::STOPPED));
static_assert(XODK_TLS_CERTIFICATE_PIN_MISMATCH == static_cast<int>(tls::Result::CERTIFICATE_PIN_MISMATCH));
static_assert(XODK_TLS_NEVER_CHECK_DATES == static_cast<int>(tls::ValidityDates::NEVER_CHECK));

namespace {

tls::ClientSettings ClientSettingsOf(const xodk_tls_settings *settings)
{
    tls::ClientSettings converted;
    if (settings == nullptr)
        return converted;
    converted.authorities = settings->authorities;
    converted.verification = settings->verify ? tls::Verification::VERIFY : tls::Verification::DO_NOT_VERIFY;
    converted.validityDates = static_cast<tls::ValidityDates>(settings->validity_dates);
    converted.timeout = std::chrono::milliseconds(settings->timeout_milliseconds);
    converted.applicationProtocol = settings->application_protocol;
    converted.pinnedCertificate = reinterpret_cast<const tls::SHA256Fingerprint *>(settings->pinned_certificate);
    converted.pinnedPublicKey = reinterpret_cast<const tls::SHA256Fingerprint *>(settings->pinned_public_key);
    return converted;
}

// A C request's headers as C++ ones; options stay valid while they are used.
struct RequestOptionsOf {
    std::vector<tls::HttpHeader> headers;
    tls::HttpRequestOptions options;

    explicit RequestOptionsOf(const xodk_tls_request_options *request)
    {
        if (request == nullptr)
            return;
        for (size_t index = 0; index < request->header_count; index++)
            headers.push_back(tls::HttpHeader{request->headers[index].name, request->headers[index].value});
        options.headers = headers;
        options.mostRedirects = request->most_redirects;
    }

    RequestOptionsOf(const RequestOptionsOf &) = delete;
    RequestOptionsOf &operator=(const RequestOptionsOf &) = delete;
};

// Copies response's body into memory from malloc for a C caller.
xodk_tls_result CopyBody(const tls::HttpResponse &response, char **body, size_t *body_length)
{
    *body = static_cast<char *>(std::malloc(response.body.size() + 1));
    if (*body == nullptr)
        return XODK_TLS_OUT_OF_MEMORY;
    std::memcpy(*body, response.body.data(), response.body.size());
    (*body)[response.body.size()] = '\0';
    *body_length = response.body.size();
    return XODK_TLS_SUCCESS;
}

}  // namespace

extern "C" const char *xodk_tls_describe_result(xodk_tls_result result)
{
    return tls::DescribeResult(static_cast<tls::Result>(result));
}

extern "C" xodk_tls_authorities *xodk_tls_authorities_create(void)
{
    return new (std::nothrow) xodk_tls_authorities;
}

extern "C" void xodk_tls_authorities_destroy(xodk_tls_authorities *authorities)
{
    delete authorities;
}

extern "C" xodk_tls_result xodk_tls_authorities_load(xodk_tls_authorities *authorities, const char *path, size_t *count)
{
    return static_cast<xodk_tls_result>(tls::LoadCertificateAuthorities(*authorities, path, count));
}

extern "C" void xodk_tls_settings_default(xodk_tls_settings *settings)
{
    tls::ClientSettings defaults;
    *settings = xodk_tls_settings{nullptr, true, static_cast<xodk_tls_validity_dates>(defaults.validityDates),
                                  static_cast<uint32_t>(defaults.timeout.count()), nullptr, nullptr, nullptr};
}

extern "C" xodk_tls_result xodk_tls_secure(int socket, const char *host_name, const xodk_tls_settings *settings, xodk_tls_connection **connection)
{
    *connection = new (std::nothrow) xodk_tls_connection;
    if (*connection == nullptr) {
        // Secure closes the socket on every path, as its caller is told: also on this one.
        tls::Connection unused;
        static_cast<void>(tls::Secure(unused, socket, nullptr, ClientSettingsOf(settings)));
        return XODK_TLS_OUT_OF_MEMORY;
    }
    tls::Result result = tls::Secure(**connection, socket, host_name, ClientSettingsOf(settings));
    if (result != tls::Result::SUCCESS) {
        delete *connection;
        *connection = nullptr;
    }
    return static_cast<xodk_tls_result>(result);
}

extern "C" void xodk_tls_set_random_seed_file(const char *path)
{
    tls::SetRandomSeedFile(path);
}

extern "C" bool xodk_tls_generate_random(void *buffer, size_t size)
{
    return tls::GenerateRandom(std::span(static_cast<std::byte *>(buffer), size)) == tls::Result::SUCCESS;
}

extern "C" xodk_tls_result xodk_tls_connect(const char *host_name, uint16_t port, const xodk_tls_settings *settings,
                                            xodk_tls_connection **connection)
{
    *connection = new (std::nothrow) xodk_tls_connection;
    if (*connection == nullptr)
        return XODK_TLS_OUT_OF_MEMORY;
    tls::Result result = tls::Connect(**connection, host_name, port, ClientSettingsOf(settings));
    if (result != tls::Result::SUCCESS) {
        delete *connection;
        *connection = nullptr;
    }
    return static_cast<xodk_tls_result>(result);
}

extern "C" xodk_tls_result xodk_tls_send(xodk_tls_connection *connection, const void *data, size_t length, size_t *sent)
{
    return static_cast<xodk_tls_result>(tls::Send(*connection, std::span(static_cast<const std::byte *>(data), length), sent));
}

extern "C" xodk_tls_result xodk_tls_receive(xodk_tls_connection *connection, void *buffer, size_t length, size_t *received)
{
    return static_cast<xodk_tls_result>(tls::Receive(*connection, std::span(static_cast<std::byte *>(buffer), length), received));
}

extern "C" bool xodk_tls_get_certificate_fingerprints(const xodk_tls_connection *connection, uint8_t certificate[32], uint8_t public_key[32])
{
    return tls::GetCertificateFingerprints(*connection, reinterpret_cast<tls::SHA256Fingerprint *>(certificate),
                                           reinterpret_cast<tls::SHA256Fingerprint *>(public_key));
}

extern "C" xodk_tls_result xodk_tls_server_identity_load(const char *certificate_path, const char *key_path, xodk_tls_server_identity **identity)
{
    *identity = new (std::nothrow) xodk_tls_server_identity;
    if (*identity == nullptr)
        return XODK_TLS_OUT_OF_MEMORY;
    tls::Result result = tls::LoadServerIdentity(**identity, certificate_path, key_path);
    if (result != tls::Result::SUCCESS) {
        delete *identity;
        *identity = nullptr;
    }
    return static_cast<xodk_tls_result>(result);
}

extern "C" xodk_tls_result xodk_tls_server_identity_add(const void *certificate, size_t certificate_size, const void *key, size_t key_size,
                                                        xodk_tls_server_identity **identity)
{
    *identity = new (std::nothrow) xodk_tls_server_identity;
    if (*identity == nullptr)
        return XODK_TLS_OUT_OF_MEMORY;
    tls::Result result = tls::AddServerIdentity(**identity, std::span(static_cast<const std::byte *>(certificate), certificate_size),
                                                std::span(static_cast<const std::byte *>(key), key_size));
    if (result != tls::Result::SUCCESS) {
        delete *identity;
        *identity = nullptr;
    }
    return static_cast<xodk_tls_result>(result);
}

extern "C" void xodk_tls_server_identity_destroy(xodk_tls_server_identity *identity)
{
    delete identity;
}

extern "C" xodk_tls_result xodk_tls_secure_as_server(int socket, const xodk_tls_server_identity *identity, uint32_t timeout_milliseconds,
                                                     xodk_tls_connection **connection, bool *resumed)
{
    *connection = new (std::nothrow) xodk_tls_connection;
    if (*connection == nullptr)
        return XODK_TLS_OUT_OF_MEMORY;
    tls::ServerSettings settings;
    settings.identity = identity;
    settings.timeout = std::chrono::milliseconds(timeout_milliseconds);
    tls::Result result = tls::SecureAsServer(**connection, socket, settings);
    if (resumed != nullptr)
        *resumed = tls::GetSessionInfo(**connection).resumed;
    if (result != tls::Result::SUCCESS) {
        delete *connection;
        *connection = nullptr;
    }
    return static_cast<xodk_tls_result>(result);
}

extern "C" void xodk_tls_close(xodk_tls_connection *connection)
{
    delete connection;
}

extern "C" xodk_tls_result xodk_tls_https_get(const char *url, const xodk_tls_settings *settings, int *status, char **body,
                                              size_t *body_length)
{
    *body = nullptr;
    *body_length = 0;
    tls::HttpResponse response;
    tls::Result result = tls::HttpsGet(url, ClientSettingsOf(settings), &response);
    *status = response.status;
    if (result != tls::Result::SUCCESS)
        return static_cast<xodk_tls_result>(result);
    return CopyBody(response, body, body_length);
}

extern "C" void xodk_tls_request_options_default(xodk_tls_request_options *options)
{
    *options = xodk_tls_request_options{nullptr, 0, tls::HttpRequestOptions{}.mostRedirects};
}

extern "C" xodk_tls_result xodk_tls_https_get_with_options(const char *url, const xodk_tls_settings *settings, const xodk_tls_request_options *options,
                                                           int *status, char **body, size_t *body_length)
{
    *body = nullptr;
    *body_length = 0;
    RequestOptionsOf request(options);
    tls::HttpResponse response;
    tls::Result result = tls::HttpsGet(url, ClientSettingsOf(settings), request.options, &response);
    *status = response.status;
    if (result != tls::Result::SUCCESS)
        return static_cast<xodk_tls_result>(result);
    return CopyBody(response, body, body_length);
}

extern "C" void xodk_tls_download_settings_default(xodk_tls_download_settings *download)
{
    *download = xodk_tls_download_settings{};
    xodk_tls_request_options_default(&download->request);
}

extern "C" xodk_tls_result xodk_tls_download_file_over_https(const char *url, const xodk_tls_settings *settings,
                                                             const xodk_tls_download_settings *download, const char *path, int *status)
{
    RequestOptionsOf request(download == nullptr ? nullptr : &download->request);
    tls::DownloadSettings converted;
    converted.request = request.options;
    xodk::crypto::hash::SHA256Digest expected;
    if (download != nullptr && download->expected_sha256 != nullptr) {
        std::memcpy(expected.data(), download->expected_sha256, expected.size());
        converted.expectedSHA256 = &expected;
    }
    if (download != nullptr && download->report_progress != nullptr) {
        converted.reportProgress = [download](uint64_t receivedBytes, uint64_t totalBytes) {
            return download->report_progress(receivedBytes, totalBytes, download->progress_context);
        };
    }
    return static_cast<xodk_tls_result>(tls::DownloadFileOverHttps(url, ClientSettingsOf(settings), converted, path, status));
}

extern "C" void xodk_tls_free(void *memory)
{
    std::free(memory);
}
