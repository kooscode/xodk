// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What Mbed TLS asks of the platform (make/mbedtls/xodk_mbedtls_config.h): mutexes (MBEDTLS_THREADING_ALT, on the C
// runtime's C11 mutexes), a millisecond clock (MBEDTLS_PLATFORM_MS_TIME_ALT) and gmtime_r (MBEDTLS_PLATFORM_GMTIME_R_ALT,
// in place of the Windows gmtime_s its _WIN32 path would call), and its start in the title.

#include "network/tls/mbedtls_platform.h"

#include <chrono>
#include <ctime>
#include <mutex>
#include "network/tls/random.h"

#include <mbedtls/platform_time.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/threading.h>
#include <psa/crypto.h>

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

// --- Start

std::once_flag starting;
bool psaStarted = false;

void Start()
{
    xodk::network::tls::StartMbedTlsMutexes();
    psaStarted = psa_crypto_init() == PSA_SUCCESS;
}

}  // namespace

namespace xodk::network::tls {

void StartMbedTlsMutexes()
{
    std::call_once(settingMutexes, SetMutexes);
}

bool StartMbedTls()
{
    std::call_once(starting, Start);
    return psaStarted && StartRandom();
}

}  // namespace xodk::network::tls

// --- Time

extern "C" mbedtls_ms_time_t mbedtls_ms_time(void)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

extern "C" struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *time, struct tm *result)
{
    std::time_t converted = static_cast<std::time_t>(*time);
    return gmtime_r(&converted, result);
}
