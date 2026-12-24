// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What RSA needs of the platform besides Mbed TLS's arithmetic: its mutexes and random bytes. In a title both come
// from the network area's TLS code (console_platform.cpp); the host tests bring their own.

#pragma once

#include <cstddef>
#include <span>

namespace xodk::crypto::rsa {

// Makes Mbed TLS's mutexes work, once (thread-safe): an RSA key holds one, which every operation on it locks.
void StartMutexes();

// Fills output from the SDK's random generator, seeding it first; false when it could not be seeded.
[[nodiscard]] bool FillRandomBytes(std::span<std::byte> output);

}  // namespace xodk::crypto::rsa
