// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RSA's platform on the build machine (src/crypto/rsa/platform.h), in place of the title's
// (src/crypto/rsa/console_platform.cpp): Mbed TLS's mutexes on C11 mutexes and random bytes from the operating
// system, which a check can make fail.

#include "crypto/rsa/platform.h"

#include <mutex>
#include <unistd.h>

#include <mbedtls/threading.h>

#include "checks.hpp"

namespace {

// --- Mutexes

void InitializeMutex(mbedtls_threading_mutex_t *mutex)
{
    mutex->valid = mtx_init(&mutex->mutex, mtx_plain) == thrd_success ? 1 : 0;
}

void FreeMutex(mbedtls_threading_mutex_t *mutex)
{
    if (mutex->valid == 0)
        return;
    mtx_destroy(&mutex->mutex);
    mutex->valid = 0;
}

int LockMutex(mbedtls_threading_mutex_t *mutex)
{
    if (mutex->valid == 0 || mtx_lock(&mutex->mutex) != thrd_success)
        return MBEDTLS_ERR_THREADING_MUTEX_ERROR;
    return 0;
}

int UnlockMutex(mbedtls_threading_mutex_t *mutex)
{
    if (mutex->valid == 0 || mtx_unlock(&mutex->mutex) != thrd_success)
        return MBEDTLS_ERR_THREADING_MUTEX_ERROR;
    return 0;
}

std::once_flag settingMutexes;

void SetMutexes()
{
    mbedtls_threading_set_alt(InitializeMutex, FreeMutex, LockMutex, UnlockMutex);
}

// --- Random bytes

// getentropy gives at most 256 bytes a call.
constexpr size_t ENTROPY_REQUEST_BYTES = 256;

bool randomFails = false;

}  // namespace

namespace tests::crypto_host {

void SetRandomFailure(bool fails)
{
    randomFails = fails;
}

}  // namespace tests::crypto_host

namespace xodk::crypto::rsa {

void StartMutexes()
{
    std::call_once(settingMutexes, SetMutexes);
}

bool FillRandomBytes(std::span<std::byte> output)
{
    if (randomFails)
        return false;
    while (!output.empty()) {
        size_t count = output.size() < ENTROPY_REQUEST_BYTES ? output.size() : ENTROPY_REQUEST_BYTES;
        if (getentropy(output.data(), count) != 0)
            return false;
        output = output.subspan(count);
    }
    return true;
}

}  // namespace xodk::crypto::rsa
