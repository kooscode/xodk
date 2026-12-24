// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/network/tls.hpp>: TLS client connections and HTTPS GET. Each function calls its C++ twin; read the
// C++ header for what they do (certificates, the console's clock, randomness).

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum xodk_tls_result {
    XODK_TLS_SUCCESS,
    XODK_TLS_TIMED_OUT,
    XODK_TLS_CLOSED,
    XODK_TLS_NETWORK_DOWN,
    XODK_TLS_UNKNOWN_HOST,
    XODK_TLS_CONNECTION_FAILED,
    XODK_TLS_CERTIFICATE_UNTRUSTED,
    XODK_TLS_CERTIFICATE_NAME_MISMATCH,
    XODK_TLS_CERTIFICATE_EXPIRED,
    XODK_TLS_NO_AUTHORITIES,
    XODK_TLS_FILE_UNREADABLE,
    XODK_TLS_BAD_CERTIFICATE_DATA,
    XODK_TLS_HANDSHAKE_FAILED,
    XODK_TLS_NO_RANDOMNESS,
    XODK_TLS_OUT_OF_MEMORY,
    XODK_TLS_INVALID_ARGUMENT,
    XODK_TLS_PROTOCOL_ERROR,
    XODK_TLS_FAILED,
    XODK_TLS_TOO_MANY_REDIRECTS,
    XODK_TLS_REDIRECT_NOT_HTTPS,
    XODK_TLS_HTTP_ERROR_STATUS,
    XODK_TLS_WRITE_FAILED,
    XODK_TLS_CHECKSUM_MISMATCH,
    XODK_TLS_STOPPED,
    XODK_TLS_CERTIFICATE_PIN_MISMATCH,
} xodk_tls_result;

const char *xodk_tls_describe_result(xodk_tls_result result);

// Where XODK_CA_BUNDLE = yes puts Mozilla's bundle on the title's disc.
#define XODK_TLS_DISC_CA_BUNDLE_PATH "D:\\ca_bundle.pem"

// --- Certificate authorities

typedef struct xodk_tls_authorities xodk_tls_authorities;

xodk_tls_authorities *xodk_tls_authorities_create(void);
void xodk_tls_authorities_destroy(xodk_tls_authorities *authorities);
xodk_tls_result xodk_tls_authorities_load(xodk_tls_authorities *authorities, const char *path, size_t *count);

// --- Settings

typedef enum xodk_tls_validity_dates {
    XODK_TLS_CHECK_DATES_WHEN_CLOCK_SET,
    XODK_TLS_ALWAYS_CHECK_DATES,
    XODK_TLS_NEVER_CHECK_DATES,
} xodk_tls_validity_dates;

typedef struct xodk_tls_settings {
    const xodk_tls_authorities *authorities;
    bool verify;                              // false: for tests only
    xodk_tls_validity_dates validity_dates;
    uint32_t timeout_milliseconds;            // for each wait; 0: as long as it takes
    const char *application_protocol;         // offered with ALPN, "http/1.1" say; NULL: none
    const uint8_t *pinned_certificate;        // 32 bytes: the SHA-256 the server's DER certificate must have; NULL: any
    const uint8_t *pinned_public_key;         // 32 bytes: the SHA-256 its SubjectPublicKeyInfo must have; NULL: any
} xodk_tls_settings;

// The C++ defaults: verify, dates when the clock is set, 30 seconds, no ALPN protocol, no pins.
void xodk_tls_settings_default(xodk_tls_settings *settings);

// --- Connections

typedef struct xodk_tls_connection xodk_tls_connection;

// Makes the TLS handshake as the client over socket, a connected TCP socket (a descriptor of <sys/socket.h>), which the
// connection then owns and closes, even when the handshake fails. The certificate must be host_name's (a name or an
// address; it is also the name sent to the server). connection gets a new connection on success, null otherwise.
xodk_tls_result xodk_tls_secure(int socket, const char *host_name, const xodk_tls_settings *settings, xodk_tls_connection **connection);
// Where the generator keeps its seed between runs: a file path, or NULL for none. Call before the first TLS use; the
// default is xodk_random_seed.bin in the title's save folder (E:\UDATA\<title ID>\).
void xodk_tls_set_random_seed_file(const char *path);
// size random bytes from the generator TLS uses, seeding it first; false when it could not be seeded.
bool xodk_tls_generate_random(void *buffer, size_t size);

// connection gets a new connection on success, null otherwise.
xodk_tls_result xodk_tls_connect(const char *host_name, uint16_t port, const xodk_tls_settings *settings, xodk_tls_connection **connection);
xodk_tls_result xodk_tls_send(xodk_tls_connection *connection, const void *data, size_t length, size_t *sent);
xodk_tls_result xodk_tls_receive(xodk_tls_connection *connection, void *buffer, size_t length, size_t *received);
// The SHA-256 of the server's certificate and of its public key (32 bytes each), as the settings pin them.
bool xodk_tls_get_certificate_fingerprints(const xodk_tls_connection *connection, uint8_t certificate[32], uint8_t public_key[32]);
// Closes and frees the connection.
void xodk_tls_close(xodk_tls_connection *connection);

// --- Servers

// A server's certificate chain and private key, with the sessions its clients may resume.
typedef struct xodk_tls_server_identity xodk_tls_server_identity;

// identity gets a new identity on success (free it with xodk_tls_server_identity_destroy), null otherwise. The files
// are PEM or DER; the key is not encrypted.
xodk_tls_result xodk_tls_server_identity_load(const char *certificate_path, const char *key_path, xodk_tls_server_identity **identity);
// The same from memory: the certificate (or chain) and the key as PEM text or DER bytes.
xodk_tls_result xodk_tls_server_identity_add(const void *certificate, size_t certificate_size, const void *key, size_t key_size,
                                             xodk_tls_server_identity **identity);
void xodk_tls_server_identity_destroy(xodk_tls_server_identity *identity);

// Makes the TLS handshake as the server over socket, a connected TCP socket (from accept(), or one already used in the
// clear), which the connection then owns. connection gets a new connection on success, null otherwise.
// timeout_milliseconds is for each wait. resumed (or NULL) gets whether the client resumed an earlier session.
xodk_tls_result xodk_tls_secure_as_server(int socket, const xodk_tls_server_identity *identity, uint32_t timeout_milliseconds,
                                          xodk_tls_connection **connection, bool *resumed);

// --- HTTPS

// GETs url; body gets the body (zero-terminated, free it with xodk_tls_free), body_length its length.
xodk_tls_result xodk_tls_https_get(const char *url, const xodk_tls_settings *settings, int *status, char **body, size_t *body_length);
void xodk_tls_free(void *memory);

// A header line a request adds ("Accept", "application/vnd.github+json"); one named User-Agent or Accept replaces XODK's.
typedef struct xodk_tls_http_header {
    const char *name;
    const char *value;
} xodk_tls_http_header;

typedef struct xodk_tls_request_options {
    const xodk_tls_http_header *headers;
    size_t header_count;
    uint8_t most_redirects;  // redirects followed to https:// URLs; 0 returns the redirect itself
} xodk_tls_request_options;

// No headers, 5 redirects.
void xodk_tls_request_options_default(xodk_tls_request_options *options);

// xodk_tls_https_get with the request's headers and redirects as options say.
xodk_tls_result xodk_tls_https_get_with_options(const char *url, const xodk_tls_settings *settings, const xodk_tls_request_options *options,
                                                int *status, char **body, size_t *body_length);

// --- Downloads

// Called as a download's body arrives (total_bytes 0 when the server did not say); returning false stops it.
typedef bool (*xodk_tls_download_progress)(uint64_t received_bytes, uint64_t total_bytes, void *context);

typedef struct xodk_tls_download_settings {
    xodk_tls_request_options request;
    xodk_tls_download_progress report_progress;  // or NULL
    void *progress_context;                       // passed to report_progress
    const uint8_t *expected_sha256;               // XODK_HASH_SHA256_DIGEST_BYTES bytes (<xodk/crypto/hash.h>), or NULL for no check
} xodk_tls_download_settings;

// The request's defaults, no progress function, no SHA-256 check.
void xodk_tls_download_settings_default(xodk_tls_download_settings *download);

// GETs url and saves the body as the file at path, streamed through a temporary file beside it, which replaces path only when the body
// arrived whole with the expected SHA-256. status (or NULL) gets the last response's status.
xodk_tls_result xodk_tls_download_file_over_https(const char *url, const xodk_tls_settings *settings, const xodk_tls_download_settings *download,
                                                  const char *path, int *status);

#ifdef __cplusplus
}
#endif
