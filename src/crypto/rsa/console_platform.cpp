// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RSA's platform in a title (platform.h): Mbed TLS's mutexes as TLS sets them (src/network/tls/mbedtls_platform.cpp)
// and the random generator TLS runs on (src/network/tls/random.cpp), so the title has one generator and one seed
// file.

#include "crypto/rsa/platform.h"

#include "network/tls/mbedtls_platform.h"

#include <xodk/network/tls.hpp>

namespace xodk::crypto::rsa {

void StartMutexes()
{
    network::tls::StartMbedTlsMutexes();
}

bool FillRandomBytes(std::span<std::byte> output)
{
    return network::tls::GenerateRandom(output) == network::tls::Result::SUCCESS;
}

}  // namespace xodk::crypto::rsa
