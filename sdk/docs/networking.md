# Networking

IPv4 over the console's NIC, with DHCP or the dashboard's settings, DNS and `localhost`. Three ways in:

1. the standard POSIX socket functions;
2. Winsock's names, for Windows and XDK-era code;
3. `xodk::network` (`sockets.hpp`): move-only socket objects with timeouts on every call, and `WaitForSockets`.

## POSIX sockets

POSIX and Windows code builds without changes.

- Headers: `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`, `<arpa/inet.h>`, `<netdb.h>`, `<sys/select.h>`,
  `<poll.h>`, `<sys/ioctl.h>`.
- Functions: `socket` to `getpeername`, `select`, `poll`, `getaddrinfo`/`freeaddrinfo`/`gai_strerror`/`getnameinfo`,
  `gethostbyname`, `getservbyname`, `inet_pton`/`inet_ntop`/`inet_addr`/`inet_aton`/`inet_ntoa`, `htons` and family,
  `gethostname`.
- Options: `SO_REUSEADDR`, `SO_RCVTIMEO`/`SO_SNDTIMEO`, `SO_KEEPALIVE`, `SO_BROADCAST`, `SO_LINGER`, `SO_RCVBUF`,
  `SO_ERROR`, `TCP_NODELAY`, `TCP_KEEPIDLE`/`KEEPINTVL`/`KEEPCNT`, `IP_TTL`.
- A socket is a descriptor in the same table as files: `close`, `read`, `write`, `fcntl(F_SETFL, O_NONBLOCK)`,
  `ioctl(FIONBIO)`, `ioctl(FIONREAD)` and `fstat` work on it. `SOCK_NONBLOCK` in `socket`'s type works too.
- errno has the usual names (`EWOULDBLOCK`, `EINPROGRESS`, `ECONNREFUSED`, ...). A waiting `send` or `recv` whose
  time-out (`SO_SNDTIMEO`, `SO_RCVTIMEO`) runs out ends with `EWOULDBLOCK`, as POSIX has it; only on a socket
  connected to another console's secure address ([Xbox Live](live.md)) it ends with `ETIMEDOUT` (`WSAETIMEDOUT`), as
  the console's own network stack answers there. Every `send` on a connection the other end reset answers
  `ECONNRESET`, not only the first. `getsockname` on a socket that was never bound succeeds with no address and
  port 0, as POSIX has it, where the console's own stack answers `WSAEINVAL`.
- 127.0.0.1 is an interface of its own: what a title sends there comes back from 127.0.0.1, with a cable or without
  one. What it sends to the console's own network address comes back from that address.
- `select` and `poll` treat files and the console as always ready.

## Winsock

- `<winsock2.h>` and `<ws2tcpip.h>`: `WSAStartup`/`WSACleanup`, `WSAGetLastError`/`WSASetLastError` (errno as `WSAE`
  codes), `SOCKET`, `INVALID_SOCKET`, `SOCKET_ERROR`, `closesocket`, `ioctlsocket`, `WSAPoll`, `SO_EXCLUSIVEADDRUSE`,
  `SO_DONTLINGER`, and the socket functions with their Winsock types.
- `SO_RCVTIMEO` takes Winsock's millisecond `DWORD` as well as a `timeval`.
- They are the same functions as the POSIX ones. No `ws2_32` and no `#pragma comment(lib, ...)` needed.
- A source file includes either the POSIX socket headers or `<winsock2.h>`, not both (same functions, different types;
  the build says so).
- `fd_set` is shared: laid out as Winsock's (`fd_count`, `fd_array`) and used through the `FD_` macros as POSIX says.
  `FD_SETSIZE` (64) is how many sockets a set holds, whatever their numbers; `select` ignores its first argument.
- A failed non-blocking connect shows in `select`'s write set (POSIX) and its except set (Winsock).

## Starting and stopping

- No call needed: the first `socket()`, `getaddrinfo()`, `WSAStartup()` or TLS connection starts the network with the
  console's settings, waiting up to 10 s for DHCP.
- If it does not start: `ENETDOWN`, `EAI_AGAIN` or `WSASYSNOTREADY`; the next use tries again.
- `xodk::network::Initialize` first, for a fixed address or other DNS servers. While the network runs it returns
  `SUCCESS`; after a failure nothing is left running, so it can be called again.
- `xodk::network::Shutdown` stops it; close every socket first. `Shutdown(true)` gives a DHCP address back to the
  server first, without waiting for an answer: for a launcher whose next title asks for its own.
- `xodk::network::SetDnsServers(primary, secondary)` changes the DNS servers while the network runs, for a title
  pointed at another service's DNS; they stay over a DHCP renewal, and `ANY_ADDRESS` goes back to the server the
  network started with (the console's settings' when they name one, else DHCP's).
  `ClearNameCache()` forgets the names looked up so far. `ResolveHostThrough(server, name, &address)` asks one server
  for one name and leaves the system's servers and cache alone.
- `GetAddresses()` gives the address, mask, gateway, DNS servers, MAC address, whether a cable is in and whether the
  address came from DHCP.

## Limits

- IPv6 is parked: its types and `inet_pton`/`inet_ntop` text exist, but an `AF_INET6` socket fails with `EAFNOSUPPORT`
  and `getaddrinfo` answers IPv4 only.
- At most 32 sockets at once.
- One thread at a time per socket (any socket on any thread); closing it from another thread wakes the one waiting.
- No reverse DNS (`getnameinfo` gives numbers), no `MSG_OOB`, no `sendmsg`/`recvmsg`, no `AF_UNIX`.
- No signals: `MSG_NOSIGNAL` is accepted; nothing raises `SIGPIPE`.

## TLS and HTTPS

`xodk::network::tls` (`tls.hpp`, C: `tls.h`): TLS 1.2 and 1.3 connections as a client or a server, Mbed TLS 3.6 inside.

- `Connect(connection, "example.com", 443, settings)`, or `Secure` over a socket you connected.
- A client verifies the server's certificate chain and name against the authorities you load.
- `Send`, `Receive`, `Close`, `GetSessionInfo`.
- `HttpsGet(url, settings, &response)` fetches a whole page. With `HttpRequestOptions` it adds headers (`Accept:
  application/vnd.github+json`) and follows redirects (up to 5 by default, https only).
- `DownloadFileOverHttps(url, settings, download, path)` streams a file of any size to disk. It reports progress and
  can be stopped. It checks the SHA-256 you give before the new file replaces the old one, so `path` holds the old file
  or the whole new one.
- `xodk::crypto::hash` (`<xodk/crypto/hash.hpp>`) computes SHA-256 for other checks, and SHA-1, MD5 and HMAC
  (`ComputeHMACSHA256`, ...) for protocols and signed requests, so a title needs no Mbed TLS of its own.
  `xodk::crypto::cipher` (`<xodk/crypto/cipher.hpp>`) has DES, triple DES and RC4, and `xodk::crypto::bignum`
  (`<xodk/crypto/bignum.hpp>`) modular exponentiation, for older protocols that name them.
- `xodk::crypto::rsa` (`<xodk/crypto/rsa.hpp>`) does RSA with a public key, for a title that checks a signed file or seals a
  key for its server:
  - `PublicKey::Load` reads DER (SubjectPublicKeyInfo or PKCS #1) or PEM; `LoadNumbers` takes the modulus and exponent.
    Up to 4096 bits.
  - `VerifyPKCS1` and `VerifyPSS` check a signature over a SHA-256 or SHA-1 digest from `xodk::crypto::hash`.
  - `EncryptOAEP` (SHA-256 or SHA-1, optional label) and `EncryptPKCS1` write a ciphertext of the modulus's length. They
    draw from the generator below.
  - There are no private-key operations: no decryption, signing or key generation.

**Certificate authorities**

- The SDK ships Mozilla's root certificates as `share/certificates/mozilla_ca_bundle.pem`.
- `XODK_CA_BUNDLE := yes` in the Makefile puts it on the disc as `D:\ca_bundle.pem` (`tls::DISC_CA_BUNDLE_PATH`).
- `tls::LoadCertificateAuthorities` reads it (about 140 certificates).
- The file is MPL 2.0 (`LICENSES/MPL-2.0.txt`): a data file beside the title, never compiled in; ship it unchanged.
- A title talking to its own server can load only its own authority, from a file or memory (`AddCertificateAuthorities`).

**The clock**

- A console's clock can be wrong: one whose clock capacitor ran down starts in 2000.
- Default `ValidityDates::CHECK_WHEN_CLOCK_SET`: dates are checked only when the clock reads later than 2026-01-01.
- The chain and the name are always checked.
- `ALWAYS_CHECK` refuses expired certificates whatever the clock says; set the clock (dashboard or time server) to rely on it.

**Randomness**

- The console has no random-number hardware. XODK seeds one CTR_DRBG (AES-256) for TLS from:
  - the processor's timing jitter: the time-stamp counter around a walk over 256 KB of memory, 4096 times, through
    SHA-256, counted at one bit per 16 gaps, with a health check that refuses a stuck counter;
  - a seed file, `E:\UDATA\<title ID>\xodk_random_seed.bin`, rewritten from the generator on each run so entropy carries over;
  - the serial number, MAC address and clocks, to tell consoles apart (not secret).
- As good as the hardware allows, not a certified source. On a title's first run, with no seed file, keys rest on the
  jitter alone.
- `tls::SetRandomSeedFile` (`xodk_tls_set_random_seed_file` in C) moves or turns off the seed file. `tls::GenerateRandom` gives the
  generator's bytes to the title.

**Speed and memory**

- The Pentium III has no AES instructions: ChaCha20-Poly1305 is offered first, X25519 is the first key exchange.
- About 40 KB per connection, plus the loaded certificates (Mozilla's bundle takes about 300 KB parsed).

**Testing only:** `Verification::DO_NOT_VERIFY` turns verification off; anyone can then pretend to be the server.

**A service with a certificate of its own:** pin it. `ClientSettings::pinnedPublicKey` (the SHA-256 of the
certificate's SubjectPublicKeyInfo, as `openssl x509 -pubkey -noout | openssl pkey -pubin -outform DER | sha256sum`
prints it) or `pinnedCertificate` (of the whole DER certificate) must match, or the connection ends with
`CERTIFICATE_PIN_MISMATCH`. With `DO_NOT_VERIFY` the pin is the only check, which is how a self-signed server is
trusted. `GetCertificateFingerprints` reads both from a connection.

**A TLS server on the console:** `LoadServerIdentity(identity, certificatePath, keyPath)` reads a certificate and
its key (PEM or DER), and `SecureAsServer(connection, socket, settings)` makes the handshake as the server over a
connected socket, from `accept()` or one already used in the clear (FTP's `AUTH TLS`). Clients of one identity resume
their sessions (TLS 1.2 by session id or ticket, TLS 1.3 by ticket), so an FTPS client's data connections skip the
full handshake; `GetSessionInfo().resumed` says so.

**ALPN:** `ClientSettings::applicationProtocol` names the protocol offered; `GetSessionInfo` says which the server
chose. The HTTPS functions offer `http/1.1`.

Samples: `samples/network/https_client`, `http_server`, `lan`.
