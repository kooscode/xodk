// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of the big numbers (<xodk/crypto/bignum.h>): one call into the C++ twin (docs/cpp_style.md section 8).

#include <span>
#include <xodk/crypto/bignum.h>
#include <xodk/crypto/bignum.hpp>

using namespace xodk::crypto;

static_assert(XODK_BIGNUM_MAXIMUM_MODULUS_BYTES == bignum::MAXIMUM_MODULUS_BYTES);

extern "C" bool xodk_bignum_compute_modular_power(const void *base, size_t base_size, const void *exponent, size_t exponent_size,
                                                  const void *modulus, size_t modulus_size, void *result)
{
    return bignum::ComputeModularPower(std::span(static_cast<const std::byte *>(base), base_size),
                                       std::span(static_cast<const std::byte *>(exponent), exponent_size),
                                       std::span(static_cast<const std::byte *>(modulus), modulus_size),
                                       std::span(static_cast<std::byte *>(result), modulus_size));
}
