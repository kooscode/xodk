// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Mbed TLS's start in the title (mbedtls_platform.cpp): its mutexes, PSA, the random generator.

#pragma once

namespace xodk::network::tls {

// Sets Mbed TLS's threading hooks, once (thread-safe). Mbed TLS's mutexes do nothing until then, and a lock of one
// fails: an RSA key holds one, which every operation on it locks.
void StartMbedTlsMutexes();

// Sets Mbed TLS's threading hooks, starts PSA and seeds the random generator, once; every TLS entry point calls it
// first. False when PSA or the generator did not start.
[[nodiscard]] bool StartMbedTls();

}  // namespace xodk::network::tls
