// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What Live runs on, on the console (live/services.h): the kernel's stored records, the online area's datagrams, name
// look-ups, clock and ticket cache files (online/logon/logon.h, online/ticket_cache/ticket_cache.h), the network as
// the console's settings start it with the consoles' sessions on its thread (online/sessions/console_stack.h), and
// the debug output. The names of the service's servers are asked of the DNS
// servers the network runs with: the ones the console's network settings name, else DHCP's. Console builds only.

#include "live/services.h"

#include <algorithm>
#include <chrono>
#include <new>
#include <optional>
#include <xodk/debug/output.hpp>
#include <xodk/network/network.hpp>
#include "network/stack_thread.h"
#include "online/sessions/console_stack.h"

namespace xodk::live {

namespace keys = online::keys;
namespace logon = online::logon;
namespace sessions = online::sessions;
namespace ticket_cache = online::ticket_cache;

namespace {

// What a sign-in runs on, beside the console's stored records and cache files.
struct ConsoleServices {
    logon::ConsoleTransport transport;
    logon::ConsoleResolver resolver;
    logon::ConsoleEnvironment environment;
};

// Made by the first OpenServices; null before it and after CloseServices.
ConsoleServices *consoleServices = nullptr;

// The sessions on the network stack, from StartSessionStack to StopSessionStack; null otherwise.
sessions::ConsoleStack *sessionStack = nullptr;

// The network's lock while the title's thread holds it for Live, and how many LockServices stand. Only the thread
// that calls Live touches the two.
std::optional<network::StackLock> servicesLock;
int servicesLockDepth = 0;
// When the lock was taken, and the longest it has been held since ResetLockTimes.
std::chrono::steady_clock::time_point servicesLockTaken;
std::chrono::microseconds longestServicesLockHold{0};

}  // namespace

keys::ConsoleAccess &GetConsoleAccess()
{
    return keys::GetConsoleAccess();
}

// The cache files are those of the running title's environment.
ticket_cache::CacheStorage &GetCacheStorage()
{
    static ticket_cache::ConsoleCacheStorage storage(keys::GetConsoleAccess().ReadTitleIdentity().environmentTag.data());
    return storage;
}

Result OpenServices(logon::Interfaces *interfaces)
{
    if (!network::IsStarted() && network::Initialize(nullptr) != network::InitializeResult::SUCCESS)
        return Result::NO_NETWORK;
    if (consoleServices == nullptr)
        consoleServices = new (std::nothrow) ConsoleServices;
    if (consoleServices == nullptr)
        return Result::OUT_OF_MEMORY;
    interfaces->transport = &consoleServices->transport;
    interfaces->resolver = &consoleServices->resolver;
    interfaces->environment = &consoleServices->environment;
    interfaces->console = &keys::GetConsoleAccess();
    interfaces->ticketCache = &GetCacheStorage();
    return Result::SUCCESS;
}

void CloseServices()
{
    delete consoleServices;
    consoleServices = nullptr;
}

void LockServices()
{
    if (servicesLockDepth == 0) {
        servicesLock.emplace();
        servicesLockTaken = std::chrono::steady_clock::now();
    }
    servicesLockDepth++;
}

void UnlockServices()
{
    servicesLockDepth--;
    if (servicesLockDepth > 0)
        return;
    auto held = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - servicesLockTaken);
    longestServicesLockHold = std::max(longestServicesLockHold, held);
    servicesLock.reset();
}

LockTimes GetLockTimes()
{
    return {longestServicesLockHold, network::GetLongestStackThreadWait()};
}

NetworkThreadStack GetNetworkThreadStack()
{
    network::StackThreadUse use = network::GetStackThreadUse();
    return {use.deepestBytes, use.stackBytes};
}

void ResetLockTimes()
{
    longestServicesLockHold = std::chrono::microseconds{0};
    network::ResetLongestStackThreadWait();
}

Result StartSessionStack(logon::Logon *logon, sessions::Peers *peers, sessions::Quality *quality)
{
    if (sessionStack != nullptr)
        return Result::SUCCESS;
    if (consoleServices == nullptr)
        return Result::FAILED;
    sessionStack = new (std::nothrow) sessions::ConsoleStack({logon, &consoleServices->transport, peers, quality});
    if (sessionStack == nullptr)
        return Result::OUT_OF_MEMORY;
    if (sessionStack->Start())
        return Result::SUCCESS;
    StopSessionStack();
    return Result::FAILED;
}

void StopSessionStack()
{
    delete sessionStack;
    sessionStack = nullptr;
}

logon::Milliseconds GetFrameTime()
{
    return sessions::ConsoleStack::GetTime();
}

uint64_t GetSystemTime()
{
    return logon::ConsoleEnvironment().GetSystemTime();
}

void WriteLogLine(const char *line)
{
    debug::output::Print("%s\n", line);
}

}  // namespace xodk::live
