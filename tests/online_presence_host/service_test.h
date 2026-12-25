// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the host suites of the online services share (tests/online_presence_host and the suites of the other
// services): the count of heap allocations, the checks and their PASS and FAIL lines, byte helpers, and a console that
// signs in against the sign-in's simulated service (tests/online_logon_host/simulated_service.h) with the simulated
// connections' other end (simulated_presence.h) behind its gateway. A suite's main.cpp, and nothing else, includes it
// after it has defined SUITE_NAME, the name its lines start with.

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>
#include <string>
#include <vector>
#include "online/byte_fields.h"
#include "online/logon/logon.h"
#include "online/services/services.h"
#include "simulated_presence.h"
#include "simulated_service.h"

using namespace xodk;
using namespace xodk::online;
using simulated::Bytes;
using simulated::World;
using services::Milliseconds;

// --- Counting heap allocations
//
// Every form of operator new counts its calls, so that a test can show that a stretch of frames made none.

namespace {

size_t allocationCount = 0;

void *AllocateCounted(size_t size)
{
    allocationCount++;
    return std::malloc(size != 0 ? size : 1);
}

}  // namespace

void *operator new(size_t size)
{
    void *memory = AllocateCounted(size);
    if (memory == nullptr)
        throw std::bad_alloc();
    return memory;
}

void *operator new[](size_t size)
{
    void *memory = AllocateCounted(size);
    if (memory == nullptr)
        throw std::bad_alloc();
    return memory;
}

void *operator new(size_t size, const std::nothrow_t &) noexcept
{
    return AllocateCounted(size);
}

void *operator new[](size_t size, const std::nothrow_t &) noexcept
{
    return AllocateCounted(size);
}

void operator delete(void *memory) noexcept
{
    std::free(memory);
}

void operator delete[](void *memory) noexcept
{
    std::free(memory);
}

void operator delete(void *memory, size_t) noexcept
{
    std::free(memory);
}

void operator delete[](void *memory, size_t) noexcept
{
    std::free(memory);
}

namespace {

// --- Checks

int failures = 0;
int checks = 0;

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    checks++;
    if (got == wanted) {
        std::printf("%s: PASS %s\n", SUITE_NAME, name.c_str());
        return;
    }
    failures++;
    std::printf("%s: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", SUITE_NAME, name.c_str(), got.c_str(), wanted.c_str());
}


[[maybe_unused]] void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

[[maybe_unused]] void Check(const std::string &name, uint64_t got, uint64_t wanted)
{
    Check(name, std::to_string(got), std::to_string(wanted));
}

[[maybe_unused]] std::string Hex(uint32_t value)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(value));
    return text;
}

// The bytes as two hexadecimal digits each.
[[maybe_unused]] std::string Dump(std::span<const std::byte> bytes)
{
    static constexpr char DIGITS[] = "0123456789abcdef";
    std::string text;
    for (std::byte value : bytes) {
        text += DIGITS[std::to_integer<unsigned>(value) >> 4];
        text += DIGITS[std::to_integer<unsigned>(value) & 0xF];
    }
    return text;
}

[[maybe_unused]] std::string Text(std::span<const std::byte> bytes)
{
    return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
}

[[maybe_unused]] Bytes ToBytes(std::string_view text)
{
    Bytes bytes;
    for (char character : text)
        bytes.push_back(static_cast<std::byte>(character));
    return bytes;
}

// count bytes that count up from first.
[[maybe_unused]] Bytes MakeRun(size_t count, uint8_t first)
{
    Bytes run(count);
    for (size_t index = 0; index < count; index++)
        run[index] = static_cast<std::byte>(first + index);
    return run;
}

template <size_t Count>
std::array<std::byte, Count> MakeArray(uint8_t first)
{
    std::array<std::byte, Count> run;
    for (size_t index = 0; index < Count; index++)
        run[index] = static_cast<std::byte>(first + index);
    return run;
}

// --- A console that signs in

constexpr Milliseconds FRAME{100};
constexpr uint32_t TITLE_ID = 0x4D530064;
constexpr uint64_t START_TIME = 0x01DC5A0000000000;
constexpr char SERIAL_NUMBER[] = "123456789012";

template <size_t Size>
std::array<char, Size> MakeTextField(std::string_view text)
{
    std::array<char, Size> field{};
    std::memcpy(field.data(), text.data(), std::min(text.size(), Size - 1));
    return field;
}

keys::AccountRecord MakeAccount(uint64_t userId, std::string_view gamertag, std::string_view realm, uint8_t keyFill)
{
    keys::AccountRecord account;
    account.userId = userId;
    account.gamertag = MakeTextField<keys::GAMERTAG_BYTES>(gamertag);
    account.domain = MakeTextField<keys::DOMAIN_BYTES>("xbox.com");
    account.realm = MakeTextField<keys::REALM_BYTES>(realm);
    account.key = MakeArray<16>(keyFill);
    return account;
}

std::string ClientNameOf(const keys::AccountRecord &account)
{
    std::string name(account.gamertag.data());
    std::replace(name.begin(), name.end(), ' ', '_');
    return name + "@" + account.domain.data();
}

logon::HostAddresses MakeAddresses(const logon::IPv4Address &address)
{
    logon::HostAddresses list;
    list.addresses[0] = address;
    list.count = 1;
    return list;
}

// A console with a machine account and two users' accounts, the sign-in's service, and behind its gateway the
// connections' other end, whose answers the suite sets (server.answer). The user with the higher id sits on port 0 and
// has a guest on port 2; port 1 holds the other.
struct SignedInConsole {
    SignedInConsole()
    {
        const keys::ConsoleKey hardDiskKey = MakeArray<16>(0x01);
        const kerberos::Key onlineKey = MakeArray<16>(0x70);
        world.console.identity.hardDiskKey = hardDiskKey;
        world.console.identity.hasSerialNumber = true;
        std::memcpy(world.console.identity.serialNumber.data(), SERIAL_NUMBER, keys::SERIAL_NUMBER_CHARACTERS);
        world.console.identity.hasOnlineKey = true;
        world.console.identity.storedOnlineKey = keys::UnwrapOnlineKey(onlineKey, hardDiskKey);
        world.console.title.titleId = TITLE_ID;
        world.console.title.titleVersion = 3;
        world.environment.systemTime = START_TIME;
        world.serviceClock = START_TIME;
        world.resolver.names["MACS.XBOXLIVE.COM"] = MakeAddresses(world.servers.machineAccountAddress);
        world.resolver.names["AS.XBOXLIVE.COM"] = MakeAddresses(world.servers.authenticationAddress);
        world.resolver.names["TGS.XBOXLIVE.COM"] = MakeAddresses(world.servers.ticketGrantingAddress);
        world.servers.titleId = TITLE_ID;
        world.servers.titleVersion = 3;
        keys::AccountRecord machine = MakeAccount(0xFA00000000001234, "SN.123456789012", "XBOX.COM", 0x90);
        if (keys::SaveMachineAccount(world.console, "", hardDiskKey, machine) != keys::Result::SUCCESS)
            failures++;
        world.servers.principals[SERIAL_NUMBER] = simulated::Principal{onlineKey, SERIAL_NUMBER};
        world.servers.principals[ClientNameOf(machine)] = simulated::Principal{machine.key, machine.gamertag.data()};
        world.servers.principals[ClientNameOf(first)] = simulated::Principal{first.key, first.gamertag.data()};
        world.servers.principals[ClientNameOf(second)] = simulated::Principal{second.key, second.gamertag.data()};
        world.gateway.service = [this](const gateway::PacketContent &content) {
            return server.Handle(content);
        };
        server.send = [this](const gateway::PacketContent &content) {
            world.gateway.Send(content);
        };
    }

    [[nodiscard]] logon::Request MakeRequest() const
    {
        logon::Request request;
        request.serviceIds = wanted;
        request.users[0] = second;
        request.users[1] = first;
        request.users[2] = second;
        request.users[2].userFlags = 1;
        return request;
    }

    // One frame: the transport, the sign-in and the service's client (stepClient, when there is one) take a step, the
    // service answers, the time moves on.
    void StepFrame(logon::Logon &logon, services::ServiceTransport *transport = nullptr, const std::function<void(Milliseconds)> &stepClient = {})
    {
        if (transport != nullptr)
            transport->Update(world.now);
        static_cast<void>(logon.Update(world.now));
        if (stepClient)
            stepClient(world.now);
        world.RunService();
        world.Advance(FRAME);
    }

    // Signs in and runs frames until the sign-in settles, two minutes at most.
    logon::Result SignIn(logon::Logon &logon)
    {
        if (logon.Start(MakeRequest(), world.now) != logon::Result::RUNNING)
            return logon.GetResult();
        for (int frame = 0; frame < 1200 && logon.GetResult() == logon::Result::RUNNING; frame++)
            StepFrame(logon);
        return logon.GetResult();
    }

    World world;
    simulated::TunnelServer server;
    keys::AccountRecord first = MakeAccount(0x0009000000000002, "Player One", "PASSPORT.NET", 0x40);
    keys::AccountRecord second = MakeAccount(0x0009000012345678, "Second", "PASSPORT.NET", 0x50);
    std::vector<uint32_t> wanted;  // the services the title asks for besides the ones users imply
};

}  // namespace
