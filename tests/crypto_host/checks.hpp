// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the crypto host test's files share: the checks' report lines (main.cpp), RSA's checks (rsa_checks.cpp) and the
// switch of the random bytes RSA gets in this test (host_platform.cpp).

#pragma once

#include <string>

namespace tests::crypto_host {

// A check's line: "crypto_host: PASS name", or FAIL (counted) with what it got and what was wanted.
void Check(const std::string &name, const std::string &got, const std::string &wanted);
void Check(const std::string &name, bool passed);

// RSA with a public key against the openssl command.
void TestRSA();

// Makes the random generator RSA draws from fail, as one that could not be seeded does, or work again.
void SetRandomFailure(bool fails);

}  // namespace tests::crypto_host
