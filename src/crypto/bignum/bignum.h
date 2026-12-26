// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/crypto/bignum.hpp>: base to the power of exponent, modulo modulus, on numbers given as bytes. The
// function calls its C++ twin.

#pragma once

#include <stddef.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_BIGNUM_MAXIMUM_MODULUS_BYTES 512

// result = base ^ exponent mod modulus; each number most significant byte first. result gets modulus_size bytes, padded
// with zeros in front. False when modulus is even, zero or too long, or there is no memory.
bool xodk_bignum_compute_modular_power(const void *base, size_t base_size, const void *exponent, size_t exponent_size, const void *modulus,
                                       size_t modulus_size, void *result);

#ifdef __cplusplus
}
#endif
