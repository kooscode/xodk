// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RSA's platform on the build machine (src/crypto/rsa/platform.h), in place of the title's
// (src/crypto/rsa/console_platform.cpp): Mbed TLS's mutexes on the C++ library's and random bytes from the operating
// system, which a check can make fail. It uses the C++ library alone: macOS's and MinGW's C libraries have neither C11
// mutexes nor getentropy.

#include "crypto/rsa/platform.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <random>

#include <mbedtls/threading.h>

#include "checks.hpp"

namespace {

// --- Mutexes
//
// Each of Mbed TLS's mutexes is a std::mutex of its own, whose address is kept in the storage of the C11 mutex that
// XODK's Mbed TLS configuration declares (make/mbedtls/threading_alt.h). Its memory comes from malloc, not from
// operator new, which the test counts.

static_assert(sizeof(mtx_t) >= sizeof(std::mutex *), "a C11 mutex's storage holds a pointer");

std::mutex *GetMutex(const mbedtls_threading_mutex_t *mutex)
{
    std::mutex *held = nullptr;
    std::memcpy(&held, &mutex->mutex, sizeof(held));
    return held;
}

void InitializeMutex(mbedtls_threading_mutex_t *mutex)
{
    mutex->valid = 0;
    void *memory = std::malloc(sizeof(std::mutex));
    if (memory == nullptr)
        return;
    std::mutex *held = std::construct_at(static_cast<std::mutex *>(memory));
    std::memcpy(&mutex->mutex, &held, sizeof(held));
    mutex->valid = 1;
}

void FreeMutex(mbedtls_threading_mutex_t *mutex)
{
    if (mutex->valid == 0)
        return;
    std::mutex *held = GetMutex(mutex);
    std::destroy_at(held);
    std::free(held);
    mutex->valid = 0;
}

int LockMutex(mbedtls_threading_mutex_t *mutex)
{
    if (mutex->valid == 0)
        return MBEDTLS_ERR_THREADING_MUTEX_ERROR;
    GetMutex(mutex)->lock();
    return 0;
}

int UnlockMutex(mbedtls_threading_mutex_t *mutex)
{
    if (mutex->valid == 0)
        return MBEDTLS_ERR_THREADING_MUTEX_ERROR;
    GetMutex(mutex)->unlock();
    return 0;
}

std::once_flag settingMutexes;

void SetMutexes()
{
    mbedtls_threading_set_alt(InitializeMutex, FreeMutex, LockMutex, UnlockMutex);
}

// --- Random bytes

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
    // The C++ library's source of random numbers from the operating system, one value at a time.
    static std::random_device device;
    try {
        for (std::byte &each : output)
            each = static_cast<std::byte>(device() & 0xFF);
    } catch (const std::exception &) {
        return false;
    }
    return true;
}

}  // namespace xodk::crypto::rsa
