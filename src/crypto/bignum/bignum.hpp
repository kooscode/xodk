// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Arithmetic on numbers too large for a register, as key exchanges need it: base to the power of exponent, modulo
// modulus (a Diffie-Hellman public value or shared secret). Mbed TLS's big numbers inside, its names private. The C API
// is <xodk/crypto/bignum.h>.
//
// Built for the PC as well, for the host tests.

#pragma once

#include <cstddef>
#include <span>

namespace xodk::crypto::bignum {

// The largest modulus, in bytes (4096 bits).
inline constexpr size_t MAXIMUM_MODULUS_BYTES = 512;

// result = base ^ exponent mod modulus. Each number is its bytes with the most significant first, of any length
// (leading zeros allowed); result is as long as modulus, padded with zeros in front. False when modulus is even, zero
// or longer than MAXIMUM_MODULUS_BYTES, result is not modulus's length, or there is no memory. The time it takes
// depends on the numbers. About 0.1 s for a 1024-bit modulus and exponent on the console.
[[nodiscard]] bool ComputeModularPower(std::span<const std::byte> base, std::span<const std::byte> exponent, std::span<const std::byte> modulus,
                                       std::span<std::byte> result);

}  // namespace xodk::crypto::bignum
