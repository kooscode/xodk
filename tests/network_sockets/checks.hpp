// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the network test's parts share: the checks' report lines ("network_sockets: PASS check detail"), the PC's
// servers (host_servers.py) and the groups of checks, one per source file (each sees either the POSIX or the Winsock
// socket headers, never both).

#pragma once

#include <cstdint>
#include <string>

namespace tests::network {

// The PC as xemu's nat network shows it (or its LAN address for a console: make NETWORK_TEST_HOST=...), and the servers on it
// (host_servers.py, with --bind for the LAN).
#ifndef NETWORK_TEST_HOST
#define NETWORK_TEST_HOST "10.0.2.2"
#endif
inline constexpr const char *HOST_ADDRESS = NETWORK_TEST_HOST;
inline constexpr uint16_t ECHO_PORT = 5501;
inline constexpr uint16_t UDP_ECHO_PORT = 5502;
inline constexpr uint16_t SILENT_PORT = 5503;
// Nothing listens there: connections are refused.
inline constexpr uint16_t CLOSED_PORT = 5599;
inline constexpr uint16_t TLS13_RSA_PORT = 5510;
inline constexpr uint16_t TLS12_RSA_PORT = 5511;
inline constexpr uint16_t TLS13_ECDSA_PORT = 5512;
inline constexpr uint16_t TLS12_ECDSA_PORT = 5513;
inline constexpr uint16_t TLS_EXPIRED_PORT = 5514;
inline constexpr uint16_t TLS_OTHER_NAME_PORT = 5515;
inline constexpr uint16_t TLS_UNTRUSTED_PORT = 5516;
inline constexpr uint16_t HTTPS_PORT = 5517;
// Where the first run tells the random generator to keep its seed (main.cpp, before anything seeds it).
inline constexpr const char *RANDOM_SEED_FOLDER = "E:\\XODK\\network_sockets";
inline constexpr const char *RANDOM_SEED_PATH = "E:\\XODK\\network_sockets\\random_seed.bin";
// The name the test certificates are for.
inline constexpr const char *TEST_SERVER_NAME = "xodk-test.example";

// A check's line: PASS or FAIL (counted), INFO or SKIP.
void Check(bool passed, const std::string &check, const std::string &detail);
void Info(const std::string &check, const std::string &detail);
void Skip(const std::string &check, const std::string &detail);

// Whether the PC's echo server answers: the checks that need the PC skip without it.
[[nodiscard]] bool HostServersReachable();

// The groups of checks.
void TestPosixSockets();
void TestWinsock();
void TestTls();
void TestRSA();
void BenchmarkCryptography();

}  // namespace tests::network
