// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The big-number arithmetic of <xodk/crypto/bignum.hpp> on Mbed TLS's (third_party/mbedtls/library/bignum.c).

#include <xodk/crypto/bignum.hpp>

#include <mbedtls/bignum.h>

namespace xodk::crypto::bignum {

namespace {

int Read(mbedtls_mpi *number, std::span<const std::byte> bytes)
{
    return mbedtls_mpi_read_binary(number, reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size());
}

}  // namespace

bool ComputeModularPower(std::span<const std::byte> base, std::span<const std::byte> exponent, std::span<const std::byte> modulus,
                         std::span<std::byte> result)
{
    if (modulus.empty() || modulus.size() > MAXIMUM_MODULUS_BYTES || result.size() != modulus.size() ||
        (modulus.back() & std::byte{1}) == std::byte{0})
        return false;
    mbedtls_mpi baseNumber;
    mbedtls_mpi exponentNumber;
    mbedtls_mpi modulusNumber;
    mbedtls_mpi power;
    mbedtls_mpi_init(&baseNumber);
    mbedtls_mpi_init(&exponentNumber);
    mbedtls_mpi_init(&modulusNumber);
    mbedtls_mpi_init(&power);
    bool computed = Read(&baseNumber, base) == 0 && Read(&exponentNumber, exponent) == 0 && Read(&modulusNumber, modulus) == 0 &&
                    mbedtls_mpi_exp_mod(&power, &baseNumber, &exponentNumber, &modulusNumber, nullptr) == 0 &&
                    mbedtls_mpi_write_binary(&power, reinterpret_cast<unsigned char *>(result.data()), result.size()) == 0;
    mbedtls_mpi_free(&baseNumber);
    mbedtls_mpi_free(&exponentNumber);
    mbedtls_mpi_free(&modulusNumber);
    mbedtls_mpi_free(&power);
    return computed;
}

}  // namespace xodk::crypto::bignum
