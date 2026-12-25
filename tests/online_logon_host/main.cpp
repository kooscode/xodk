// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The sign-in to an online service (src/online/logon) on the build machine, against a simulated service
// (simulated_service.h) and with a clock the test moves: a first sign-in from an empty console, sign-ins from cached
// tickets, every way a server or the gateway can fail or stay silent, lost and repeated datagrams, the established
// association's pulses, loss and end, and the same association with the gateway port's datagrams handed over one by
// one and kept alive without the title's frames. Each check prints "online_logon_host: PASS name" or "online_logon_host: FAIL
// name" with what it got; the exit status is the number of failures.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"
#include "online/logon/logon.h"
#include "simulated_service.h"

using namespace xodk;
using namespace xodk::online;
using simulated::World;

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
        std::printf("online_logon_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("online_logon_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

void Check(const std::string &name, logon::Result got, logon::Result wanted)
{
    Check(name, logon::DescribeResult(got), logon::DescribeResult(wanted));
}

void Check(const std::string &name, gateway::Result got, gateway::Result wanted)
{
    Check(name, gateway::DescribeResult(got), gateway::DescribeResult(wanted));
}

void Check(const std::string &name, uint64_t got, uint64_t wanted)
{
    Check(name, std::to_string(got), std::to_string(wanted));
}

std::string Hex(uint32_t value)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(value));
    return text;
}

// --- A console, its users and the service

using logon::Milliseconds;

constexpr Milliseconds FRAME{100};
constexpr uint32_t TITLE_ID = 0x4D530064;
constexpr uint32_t TITLE_VERSION = 3;
constexpr uint64_t START_TIME = 0x01DC5A0000000000;
constexpr uint64_t FILETIME_PER_SECOND = 10'000'000;
constexpr uint64_t FILETIME_PER_HOUR = 3600 * FILETIME_PER_SECOND;
constexpr char SERIAL_NUMBER[] = "123456789012";

template <size_t Count>
std::array<std::byte, Count> MakeRun(uint8_t first)
{
    std::array<std::byte, Count> run;
    for (size_t index = 0; index < Count; index++)
        run[index] = static_cast<std::byte>(first + index);
    return run;
}

template <size_t Size>
std::array<char, Size> MakeText(std::string_view text)
{
    std::array<char, Size> field{};
    std::memcpy(field.data(), text.data(), std::min(text.size(), Size - 1));
    return field;
}

const keys::ConsoleKey HARD_DISK_KEY = MakeRun<16>(0x01);
const kerberos::Key ONLINE_KEY = MakeRun<16>(0x70);

keys::AccountRecord MakeUser(uint64_t userId, std::string_view gamertag, uint8_t keyFill)
{
    keys::AccountRecord account;
    account.userId = userId;
    account.gamertag = MakeText<keys::GAMERTAG_BYTES>(gamertag);
    account.domain = MakeText<keys::DOMAIN_BYTES>("xbox.com");
    account.realm = MakeText<keys::REALM_BYTES>("PASSPORT.NET");
    account.key = MakeRun<16>(keyFill);
    return account;
}

keys::AccountRecord MakeMachineAccount()
{
    keys::AccountRecord account;
    account.userId = 0xFA00000000001234;
    account.gamertag = MakeText<keys::GAMERTAG_BYTES>("SN.123456789012");
    account.domain = MakeText<keys::DOMAIN_BYTES>("xbox.com");
    account.realm = MakeText<keys::REALM_BYTES>("XBOX.COM");
    account.key = MakeRun<16>(0x90);
    return account;
}

// The name an account signs in under: its gamertag with underscores for spaces, and its domain.
std::string ClientNameOf(const keys::AccountRecord &account)
{
    std::string name(account.gamertag.data());
    std::replace(name.begin(), name.end(), ' ', '_');
    return name + "@" + account.domain.data();
}

logon::HostAddresses MakeAddresses(std::initializer_list<logon::IPv4Address> addresses)
{
    logon::HostAddresses list;
    for (const logon::IPv4Address &address : addresses) {
        list.addresses[list.count] = address;
        list.count++;
    }
    return list;
}

// A retail console with two users' accounts, and a service that knows the console's first credentials and the users.
// The user with the higher id sits on port 0, so that port order and ticket order differ.
struct Scenario {
    explicit Scenario(bool withMachineAccount = true)
    {
        world.console.identity.hardDiskKey = HARD_DISK_KEY;
        world.console.identity.hasSerialNumber = true;
        std::memcpy(world.console.identity.serialNumber.data(), SERIAL_NUMBER, keys::SERIAL_NUMBER_CHARACTERS);
        world.console.identity.hasOnlineKey = true;
        // RC4 undoes itself: wrapping the key is unwrapping it.
        world.console.identity.storedOnlineKey = keys::UnwrapOnlineKey(ONLINE_KEY, HARD_DISK_KEY);
        world.console.title.titleId = TITLE_ID;
        world.console.title.titleVersion = TITLE_VERSION;
        world.console.title.gameRegion = 7;
        world.environment.systemTime = START_TIME;
        world.serviceClock = START_TIME;
        world.resolver.names["MACS.XBOXLIVE.COM"] = MakeAddresses({world.servers.machineAccountAddress});
        world.resolver.names["AS.XBOXLIVE.COM"] = MakeAddresses({world.servers.authenticationAddress});
        world.resolver.names["TGS.XBOXLIVE.COM"] = MakeAddresses({world.servers.ticketGrantingAddress});
        world.servers.titleId = TITLE_ID;
        world.servers.titleVersion = TITLE_VERSION;
        world.servers.newAccount = MakeMachineAccount();
        world.servers.principals[SERIAL_NUMBER] = simulated::Principal{ONLINE_KEY, SERIAL_NUMBER};
        world.servers.principals[ClientNameOf(first)] = simulated::Principal{first.key, first.gamertag.data()};
        world.servers.principals[ClientNameOf(second)] = simulated::Principal{second.key, second.gamertag.data()};
        if (withMachineAccount)
            StoreMachineAccount(MakeMachineAccount(), true);
    }

    // Puts a machine account in the console's sector, and tells the service about it or not.
    void StoreMachineAccount(const keys::AccountRecord &account, bool knownToService)
    {
        if (keys::SaveMachineAccount(world.console, "", HARD_DISK_KEY, account) != keys::Result::SUCCESS)
            failures++;
        if (knownToService)
            world.servers.principals[ClientNameOf(account)] = simulated::Principal{account.key, account.gamertag.data()};
    }

    [[nodiscard]] logon::Request MakeRequest() const
    {
        logon::Request request;
        request.users[0] = second;
        request.users[1] = first;
        request.serviceIds = wanted;
        return request;
    }

    World world;
    keys::AccountRecord first = MakeUser(0x0009000000000002, "Player One", 0x40);
    keys::AccountRecord second = MakeUser(0x0009000012345678, "Second", 0x50);
    std::array<uint32_t, 1> wanted = {logon::SERVICE_MATCHMAKING};
};

// Runs frames for duration: the sign-in takes a step, then the service answers what it sent, then the time moves on.
// Stops at the first frame whose result is not RUNNING, unless told to run the whole time.
logon::Result Pump(logon::Logon &logon, World &world, Milliseconds duration, bool wholeTime = false)
{
    logon::Result result = logon.GetResult();
    for (Milliseconds elapsed{0}; elapsed < duration; elapsed += FRAME) {
        result = logon.Update(world.now);
        world.RunService();
        if (!wholeTime && result != logon::Result::RUNNING)
            break;
        world.Advance(FRAME);
    }
    return result;
}

// Starts a sign-in and runs it until it settles, two minutes at most.
logon::Result SignIn(logon::Logon &logon, Scenario &scenario, const logon::Request &request)
{
    logon::Result started = logon.Start(request, scenario.world.now);
    if (started != logon::Result::RUNNING)
        return started;
    return Pump(logon, scenario.world, Milliseconds(120000));
}

logon::Result SignIn(logon::Logon &logon, Scenario &scenario)
{
    return SignIn(logon, scenario, scenario.MakeRequest());
}

std::string ListServices(const kerberos::ServiceRequest &services)
{
    std::string list;
    for (uint32_t index = 0; index < services.serviceCount; index++)
        list += (index > 0 ? " " : "") + std::to_string(services.serviceIds[index]);
    return list;
}

size_t CountMessages(const simulated::Gateway &gateway, uint16_t messageType)
{
    return static_cast<size_t>(std::count_if(gateway.packets.begin(), gateway.packets.end(), [messageType](const simulated::SeenPacket &packet) {
        return packet.transport == gateway::Transport::INTERNAL && packet.messageType == messageType;
    }));
}

size_t CountDatagramsTo(const World &world, uint16_t port)
{
    return static_cast<size_t>(std::count_if(world.network.history.begin(), world.network.history.end(), [port](const simulated::Datagram &datagram) {
        return datagram.remote.port == port;
    }));
}

// --- A first sign-in

// A console without a machine account gets one, waits for it to settle, runs the chain for its users in the order of
// their ids and then for the machine, asks for the services the title named and the ones they imply, completes the key
// exchange with the gateway and reports what the service said.
void TestFirstLogon()
{
    Scenario scenario(false);
    World &world = scenario.world;
    world.servers.userFlags = {0x00010100, 0x00000200, 0, 0};
    world.servers.userResults = {0, 0x001512F0, 0, 0};
    world.servers.bandwidth = 0x0001F405;
    logon::Logon logon(world.GetInterfaces());
    Check("nothing started: signed out", logon.GetResult(), logon::Result::SIGNED_OUT);
    Check("nothing started: the idle phase", logon::DescribePhase(logon.GetPhase()), "idle");
    Check("a sign-in starts", logon.Start(scenario.MakeRequest(), world.now), logon::Result::RUNNING);
    Check("Start sends nothing", world.network.history.empty() && world.resolver.calls == 0);
    Check("a started sign-in waits for its first step", logon::DescribePhase(logon.GetPhase()), "starting");
    Check("a first sign-in is established", Pump(logon, world, Milliseconds(120000)), logon::Result::ESTABLISHED);
    Check("its phase", logon::DescribePhase(logon.GetPhase()), "established");
    Check("its code", Hex(logon.GetServiceCode()), "0x001510F0");

    const std::vector<simulated::SeenRequest> &seen = world.servers.seen;
    Check("five requests reach the Kerberos servers", seen.size(), 5);
    if (seen.size() != 5)
        return;
    Check("the names looked up", world.resolver.asked == std::vector<std::string>{"MACS.XBOXLIVE.COM", "AS.XBOXLIVE.COM", "TGS.XBOXLIVE.COM"});
    Check("each name is looked up once", world.resolver.calls, 3);
    Check("the machine account request", seen[0].server.address == world.servers.machineAccountAddress && seen[0].clientName == SERIAL_NUMBER &&
                                             seen[0].realm == "MACS.XBOX.COM" && seen[0].serviceName == "krbtgt/MACS.XBOX.COM" && !seen[0].chained);
    Check("its entries", seen[0].entryTypes, "204 206 2 131");
    Check("its proof and version entries are the server's own", seen[0].proofValid && seen[0].versionValid);
    Check("the first user's request", seen[1].server.address == world.servers.authenticationAddress && seen[1].clientName == "Player_One@xbox.com" &&
                                          seen[1].realm == "PASSPORT.NET" && seen[1].serviceName == "krbtgt/PASSPORT.NET" && !seen[1].chained);
    Check("the first user's entries", seen[1].entryTypes, "204 206 2 131");
    Check("the second user's request is chained to the first's ticket", seen[2].clientName == "Second@xbox.com" && seen[2].chained);
    Check("a chained request's entries", seen[2].entryTypes, "204 206 2 130 131");
    Check("the machine's request ends the chain", seen[3].clientName == "SN.123456789012@xbox.com" && seen[3].realm == "XBOX.COM" &&
                                                      seen[3].serviceName == "krbtgt/XBOX.COM" && seen[3].chained);
    Check("every proof and version entry checks out",
          seen[1].proofValid && seen[1].versionValid && seen[2].proofValid && seen[2].versionValid && seen[3].proofValid && seen[3].versionValid);
    Check("the new account settles for two seconds", seen[1].time - seen[0].time >= 2 * FILETIME_PER_SECOND);
    Check("the service ticket request", seen[4].server.address == world.servers.ticketGrantingAddress &&
                                            seen[4].type == kerberos::MessageType::TGS_REQUEST && seen[4].realm == "XBOX.COM" &&
                                            seen[4].serviceName == "sg/S1" && seen[4].clientName == "SN.123456789012@xbox.com");
    Check("its entries", seen[4].entryTypes, "201 206 1 131");
    Check("its version entry is under the request's nonce", seen[4].versionValid);
    Check("the services asked for: the title's and the implied ones", ListServices(seen[4].services), "1 2 6 14 15 18 20");
    Check("the title and the users in the request",
          seen[4].services.titleId == TITLE_ID && seen[4].services.titleVersion == TITLE_VERSION && seen[4].services.gameRegion == 7 &&
              seen[4].services.userIds == std::array<uint64_t, 4>{scenario.first.userId, scenario.second.userId, 0, 0});
    Check("no two requests carry the same time", seen[1].time != seen[2].time && seen[2].time != seen[3].time && seen[3].time != seen[4].time);
    Check("five datagrams went to the Kerberos servers", logon.GetKerberosDatagramCount(), 5);

    keys::AccountRecord stored;
    Check("the machine account is stored", keys::LoadMachineAccount(world.console, "", HARD_DISK_KEY, &stored) == keys::Result::SUCCESS &&
                                               stored.userId == world.servers.newAccount.userId && stored.key == world.servers.newAccount.key &&
                                               stored.gamertag == world.servers.newAccount.gamertag && stored.realm == world.servers.newAccount.realm);

    Check("one initiator message reaches the gateway", world.gateway.exchanges.size(), 1);
    if (world.gateway.exchanges.size() != 1)
        return;
    const gateway::InitiatorFields &fields = world.gateway.exchanges[0].fields;
    Check("it is padded to 1336 bytes", world.gateway.exchangeDatagrams[0].size(), gateway::FULL_DATAGRAM_BYTES);
    Check("it is the sign-in's gateway exchange", fields.logonGateway);
    Check("the user slots: each port's place in the ticket's order",
          fields.userSlots == gateway::UserSlots{gateway::MakeUserSlot(0, 1), gateway::MakeUserSlot(0, 0), std::byte{0}, std::byte{0}});
    Check("the console's index starts with a zero byte and is not zero",
          fields.initiatorIndex[0] == std::byte{0} && fields.initiatorIndex != gateway::SecurityIndex{});
    Check("the AP-REQ's authenticator names the machine and carries sequence number 0",
          std::string(world.gateway.authenticators[0].clientName.components[0].data()) == "SN.123456789012@xbox.com" &&
              world.gateway.authenticators[0].hasSequenceNumber && world.gateway.authenticators[0].sequenceNumber == 0);
    Check("the first packet is an empty pulse with sequence number 1",
          world.gateway.packets.size() == 1 && world.gateway.packets[0].sequenceNumber == 1 &&
              world.gateway.packets[0].messageType == gateway::MESSAGE_PULSE && world.gateway.packets[0].data.size() == 4);
    Check("two datagrams went to the gateway", logon.GetGatewayDatagramCount(), 2);

    Check("the association", logon.HasAssociation() && logon.GetSecureAddress() == fields.initiatorIndex);
    const gateway::ConsoleDescription &console = logon.GetConsoleDescription();
    Check("what the gateway said about the console", console.publicAddress == world.gateway.consolePublicAddress && console.publicPort == 40123 &&
                                                         console.lossTimeoutSeconds == 15 && console.pulsePeriodSeconds == 5 &&
                                                         console.identification[0] == std::byte{0xC0});
    logon::ServiceInfo matchmaking = logon.GetService(logon::SERVICE_MATCHMAKING);
    Check("a granted service", matchmaking.state == logon::ServiceState::GRANTED && matchmaking.code == 0 && matchmaking.port == 3006 &&
                                   matchmaking.gatewayAddress == world.servers.gatewayAddress && matchmaking.reachable);
    Check("seven services, in ascending order", logon.GetServices().size() == 7 && logon.GetServices()[0].serviceId == 1 &&
                                                    logon.GetServices()[6].serviceId == 20);
    logon::ServiceInfo other = logon.GetService(99);
    Check("a service that was not asked for", other.state == logon::ServiceState::NOT_REQUESTED && Hex(other.code) == "0x80151100");
    const std::array<logon::UserInfo, logon::PORT_COUNT> &users = logon.GetUsers();
    Check("port 0's user: the second in the ticket's order",
          users[0].userId == scenario.second.userId && users[0].userFlags == 0x00000200 && users[0].code == 0x001512F0);
    Check("port 1's user: the first in the ticket's order", users[1].userId == scenario.first.userId && users[1].userFlags == 0x00010100 &&
                                                                users[1].code == 0);
    Check("the empty ports", users[2].userId == 0 && users[3].userId == 0);
    Check("the bandwidth limit", Hex(logon.GetBandwidthLimit()), "0x0001F405");
    Check("the NAT type with one gateway", logon::DescribeNATType(logon.GetNATType()), "open");
    Check("both tickets are in the cache", world.tickets.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).size() == 33792 &&
                                               world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).size() == 68096);
}

// A failure code for a user in the service ticket's reply changes nothing in the sign-in's course: the sign-in is
// established, the code is kept with the user, and the user has a slot in the gateway's key exchange like the others.
void TestFlaggedUser()
{
    Scenario scenario;
    World &world = scenario.world;
    world.servers.userResults = {0x80151200, 0x80151234, 0, 0};
    world.servers.userFlags = {0x00020000, 0, 0, 0};
    logon::Logon logon(world.GetInterfaces());
    Check("a sign-in with failure codes for both users is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
    const std::array<logon::UserInfo, logon::PORT_COUNT> &users = logon.GetUsers();
    Check("the first user's code and flags are kept", Hex(users[1].code) == "0x80151200" && users[1].userFlags == 0x00020000);
    Check("the second user's code is kept", Hex(users[0].code), "0x80151234");
    Check("the service's code for the sign-in is the plain success", Hex(logon.GetServiceCode()), "0x001510F0");
    const gateway::UserSlots &slots = world.gateway.exchanges.back().fields.userSlots;
    bool usedSlots = slots[0] != std::byte{0} && slots[1] != std::byte{0};
    Check("both users have their slots in the key exchange", usedSlots && slots[2] == std::byte{0} && slots[3] == std::byte{0});
}

// The first step of a sign-in notes the console's time for each user that is not a guest in the file of sign-in times,
// before anything is sent and whatever becomes of the sign-in; a sign-in that cannot start notes nothing.
void TestLogonTimes()
{
    Scenario scenario;
    World &world = scenario.world;
    std::array<uint64_t, 2> userIds = {scenario.first.userId, scenario.second.userId};
    std::array<uint64_t, 2> times{};
    logon::Request request = scenario.MakeRequest();
    request.users[2] = scenario.first;
    request.users[2].userFlags = 1;
    world.servers.silent = true;
    world.network.ready = false;
    logon::Logon logon(world.GetInterfaces());
    Check("a sign-in without a network does not start", logon.Start(request, world.now), logon::Result::NO_NETWORK);
    static_cast<void>(logon.Update(world.now));
    Check("and notes no time", world.tickets.GetFile(ticket_cache::CacheKind::LOGON_TIMES).empty());
    world.network.ready = true;
    Check("a sign-in of two users and a guest starts", logon.Start(request, world.now), logon::Result::RUNNING);
    Check("Start notes no time", world.tickets.GetFile(ticket_cache::CacheKind::LOGON_TIMES).empty());
    uint64_t startTime = world.environment.systemTime;
    static_cast<void>(logon.Update(world.now));
    ticket_cache::LookUpLogonTimes(world.tickets, HARD_DISK_KEY, userIds, times);
    Check("the first step notes the console's time for both users", times[0] == startTime && times[1] == startTime);
    Check("before anything is sent", world.network.history.empty());
    // The file's header ends with the stamp of the next entry: two were written.
    Check("with one entry a user: the guest adds none", world.tickets.GetFile(ticket_cache::CacheKind::LOGON_TIMES)[20] == std::byte{3});
    Check("the sign-in fails for its silent servers", Pump(logon, world, Milliseconds(120000)), logon::Result::AUTHENTICATION_TIMED_OUT);
    ticket_cache::LookUpLogonTimes(world.tickets, HARD_DISK_KEY, userIds, times);
    Check("and the times stay", times[0] == startTime && times[1] == startTime);
    world.servers.silent = false;
    Check("a later sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
    ticket_cache::LookUpLogonTimes(world.tickets, HARD_DISK_KEY, userIds, times);
    Check("and notes its own, later time", times[0] > startTime && times[0] == times[1]);
}

// A caller that defers the sign-in's slow work runs it between Updates: nothing touches the disk inside a step, a
// step that waits for the work's outcome takes no further step, and a sign-in that ended meanwhile does not go on.
void TestDeferredWork()
{
    Scenario scenario(false);
    World &world = scenario.world;
    logon::Logon logon(world.GetInterfaces());
    logon.DeferSlowWork(true);
    Check("without work noted there is none to take", !logon.BeginSlowWork());
    Check("a sign-in starts", logon.Start(scenario.MakeRequest(), world.now), logon::Result::RUNNING);
    Check("Start notes no work", !logon.BeginSlowWork());
    Check("the first Update", logon.Update(world.now), logon::Result::RUNNING);
    Check("wrote nothing to the disk", world.tickets.GetFile(ticket_cache::CacheKind::LOGON_TIMES).empty());
    Check("a second Update waits for the work", logon.Update(world.now) == logon::Result::RUNNING &&
                                                    std::string(logon::DescribePhase(logon.GetPhase())) == "starting");
    Check("the work is taken once", logon.BeginSlowWork() && !logon.BeginSlowWork());
    logon.RunSlowWork();
    Check("running it notes the users' sign-in times", world.tickets.GetFile(ticket_cache::CacheKind::LOGON_TIMES).size() == 512);
    Check("and sends nothing", world.network.history.empty() && std::string(logon::DescribePhase(logon.GetPhase())) == "starting");
    logon.FinishSlowWork(world.now);
    Check("finishing it takes the sign-in to its next step", logon::DescribePhase(logon.GetPhase()), "machine account");

    // Frames of a caller that runs the work after each Update.
    int batches = 1;
    logon::Result result = logon::Result::RUNNING;
    for (int frame = 0; frame < 1200 && result == logon::Result::RUNNING; frame++) {
        result = logon.Update(world.now);
        while (logon.BeginSlowWork()) {
            logon.RunSlowWork();
            logon.FinishSlowWork(world.now);
            batches++;
        }
        result = logon.GetResult();
        world.RunService();
        world.Advance(FRAME);
    }
    Check("the sign-in is established", result, logon::Result::ESTABLISHED);
    Check("with the machine account saved and both tickets cached",
          world.tickets.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).size() == 33792 &&
              world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).size() == 68096 && world.console.sectorWrites == 1);
    // The first step, the saved account, the two cache look-ups, the stored tickets with the public value, the response.
    Check("in six batches of work or more", batches >= 6);

    // Tickets the presence service wants flushed are deleted by the work, not by the call that ends the sign-in.
    logon.EndForPresence(logon::CODE_PRESENCE_FLUSH_TICKETS);
    Check("the sign-in ended for the flush", logon.GetResult(), logon::Result::CONNECTION_LOST);
    Check("the service tickets are still there", world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).size() == 68096);
    Check("their deletion waits as work", logon.BeginSlowWork());
    logon.RunSlowWork();
    logon.FinishSlowWork(world.now);
    Check("which deletes them", world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());

    // A sign-in that is signed out while its work is taken does not go on.
    Check("a sign-in starts", logon.Start(scenario.MakeRequest(), world.now), logon::Result::RUNNING);
    static_cast<void>(logon.Update(world.now));
    Check("its first step's work is taken", logon.BeginSlowWork());
    logon.SignOut();
    logon.RunSlowWork();
    logon.FinishSlowWork(world.now);
    Check("signed out meanwhile, it stays signed out", logon.GetResult() == logon::Result::SIGNED_OUT &&
                                                           std::string(logon::DescribePhase(logon.GetPhase())) == "idle" && !logon.BeginSlowWork());
    size_t sent = world.network.history.size();
    static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
    Check("and sends nothing", world.network.history.size(), sent);
}

// --- Sign-ins from the ticket cache

// With fresh tickets in the cache a sign-in looks no name up and sends nothing to the Kerberos servers: its first
// datagram is the gateway's key exchange. Tickets past the middle of their life are fetched anew, and serve all the same
// when the servers do not answer; expired ones do not.
void TestCachedTickets()
{
    Scenario scenario(false);
    World &world = scenario.world;
    world.servers.userFlags = {0x00010100, 0, 0, 0};
    {
        logon::Logon first(world.GetInterfaces());
        Check("the sign-in that fills the cache", SignIn(first, scenario), logon::Result::ESTABLISHED);
        first.SignOut();
        world.RunService();
    }
    world.Advance(Milliseconds(60000));
    world.resolver.calls = 0;
    world.servers.seen.clear();
    world.network.history.clear();
    logon::Logon second(world.GetInterfaces());
    Check("a second sign-in is established", SignIn(second, scenario), logon::Result::ESTABLISHED);
    Check("it looks no name up", world.resolver.calls, 0);
    Check("it sends no Kerberos datagram", second.GetKerberosDatagramCount() == 0 && world.servers.seen.empty() &&
                                               CountDatagramsTo(world, kerberos::SERVER_PORT) == 0);
    Check("its first datagram is the key exchange", !world.network.history.empty() && world.network.history[0].remote.port == gateway::GATEWAY_PORT &&
                                                        world.network.history[0].remote.address == world.servers.gatewayAddress &&
                                                        world.network.history[0].bytes.size() == gateway::FULL_DATAGRAM_BYTES);
    logon::ServiceInfo matchmaking = second.GetService(logon::SERVICE_MATCHMAKING);
    Check("the cached reply's services", matchmaking.state == logon::ServiceState::GRANTED && matchmaking.port == 3006 && matchmaking.reachable);
    Check("the cached reply's user flags", second.GetUsers()[1].userFlags == 0x00010100);
    second.SignOut();
    world.RunService();

    // A title that does not want the cache gets new tickets.
    world.servers.seen.clear();
    logon::Request uncached = scenario.MakeRequest();
    uncached.useTicketCache = false;
    logon::Logon third(world.GetInterfaces());
    Check("a sign-in without the cache is established", SignIn(third, scenario, uncached), logon::Result::ESTABLISHED);
    Check("it runs the chain and the TGS exchange, with the stored machine account", world.servers.seen.size() == 4 &&
                                                                                         world.servers.seen[0].clientName == "Player_One@xbox.com");
    third.SignOut();
    world.RunService();

    // Past the middle of the tickets' day.
    world.Advance(Milliseconds(13 * 3600 * 1000));
    world.servers.seen.clear();
    logon::Logon fourth(world.GetInterfaces());
    Check("with ageing tickets the sign-in is established", SignIn(fourth, scenario), logon::Result::ESTABLISHED);
    Check("after fetching new ones", world.servers.seen.size(), 4);
    fourth.SignOut();
    world.RunService();

    // Ageing again, and the servers silent: the old tickets serve after the requests' attempts.
    world.Advance(Milliseconds(13 * 3600 * 1000));
    world.servers.seen.clear();
    world.servers.silent = true;
    Milliseconds started = world.now;
    logon::Logon fifth(world.GetInterfaces());
    Check("with ageing tickets and silent servers the sign-in is established", SignIn(fifth, scenario), logon::Result::ESTABLISHED);
    Check("after six attempts at each of the two exchanges", fifth.GetKerberosDatagramCount(), 12);
    Check("which took 24 seconds", (world.now - started).count() >= 24000 && (world.now - started).count() < 25000);
    fifth.SignOut();
    world.RunService();

    // Ageing, and the service refuses the whole request that would renew the service ticket: the refusal is discarded
    // and the cached ticket serves. A sign-in that may not use the cache ends with the service's code.
    {
        Scenario renewing;
        World &renewed = renewing.world;
        logon::Logon filling(renewed.GetInterfaces());
        Check("the cache is filled", SignIn(filling, renewing), logon::Result::ESTABLISHED);
        filling.SignOut();
        renewed.RunService();
        renewed.Advance(Milliseconds(13 * 3600 * 1000));
        renewed.servers.seen.clear();
        renewed.servers.overallResult = 0x80151002;
        logon::Logon renewal(renewed.GetInterfaces());
        Check("a refused renewal of a cached service ticket leaves the sign-in established", SignIn(renewal, renewing), logon::Result::ESTABLISHED);
        Check("after the chain and the refused request", renewed.servers.seen.size(), 4);
        Check("with the plain success as its code", Hex(renewal.GetServiceCode()), "0x001510F0");
        Check("and the cached reply's services", renewal.GetService(logon::SERVICE_MATCHMAKING).state == logon::ServiceState::GRANTED);
        renewal.SignOut();
        renewed.RunService();
        logon::Request uncached = renewing.MakeRequest();
        uncached.useTicketCache = false;
        logon::Logon refused(renewed.GetInterfaces());
        Check("the same refusal without the cache ends the sign-in", SignIn(refused, renewing, uncached), logon::Result::SERVICE_REFUSED);
        Check("with the service's code as it is", Hex(refused.GetServiceCode()), "0x80151002");
    }

    // Past the tickets' end.
    world.Advance(Milliseconds(13 * 3600 * 1000));
    logon::Logon sixth(world.GetInterfaces());
    Check("expired tickets do not serve", SignIn(sixth, scenario), logon::Result::AUTHENTICATION_TIMED_OUT);
    Check("the detail code of a silent authentication server", Hex(sixth.GetDetailCode()), "0x80151909");
    Check("which a title sees as: cannot access service", Hex(sixth.GetServiceCode()), "0x80151001");

    // A clock that was never set keeps the service ticket cache out of use.
    Scenario unset(true);
    {
        logon::Logon filling(unset.world.GetInterfaces());
        Check("the cache is filled", SignIn(filling, unset), logon::Result::ESTABLISHED);
        filling.SignOut();
        unset.world.RunService();
    }
    unset.world.servers.seen.clear();
    unset.world.servers.allowedSkew = UINT64_MAX;
    unset.world.environment.systemTime = 0x01C0000000000000;
    logon::Logon early(unset.world.GetInterfaces());
    Check("a sign-in with an unset clock", SignIn(early, unset), logon::Result::ESTABLISHED);
    Check("fetches its tickets", unset.world.servers.seen.size() >= 1);
}

// --- Requests the service library refuses at once

void TestRequests()
{
    Scenario scenario;
    World &world = scenario.world;
    logon::Logon logon(world.GetInterfaces());

    world.network.ready = false;
    Check("no network", logon.Start(scenario.MakeRequest(), world.now), logon::Result::NO_NETWORK);
    Check("its code", Hex(logon.GetServiceCode()), "0x80151000");
    world.network.ready = true;

    logon::Request request = scenario.MakeRequest();
    request.users[2] = scenario.first;
    Check("one account on two ports", logon.Start(request, world.now), logon::Result::INVALID_REQUEST);

    request = scenario.MakeRequest();
    request.users[2] = MakeUser(0x0009000000000777, "Stranger", 0x60);
    request.users[2].userFlags = 1;
    Check("a guest without its sponsor", logon.Start(request, world.now), logon::Result::NO_GUEST_ACCESS);
    Check("its code", Hex(logon.GetServiceCode()), "0x80150004");

    std::array<uint32_t, 17> tooMany = {30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46};
    request = scenario.MakeRequest();
    request.serviceIds = tooMany;
    Check("more than sixteen services", logon.Start(request, world.now), logon::Result::INVALID_REQUEST);
    request.serviceIds = std::span(tooMany).first(10);
    Check("ten services and the six a user implies fit", logon.Start(request, world.now), logon::Result::RUNNING);
    std::array<uint32_t, 2> withZero = {6, 0};
    request.serviceIds = withZero;
    Check("service id 0", logon.Start(request, world.now), logon::Result::INVALID_REQUEST);
    logon::Request empty;
    Check("no user and no service", logon.Start(empty, world.now), logon::Result::INVALID_REQUEST);

    // Start reads nothing from the disk: records that cannot be read end the sign-in at its first step.
    world.console.readFails = true;
    Check("a sign-in on a console whose records cannot be read starts", logon.Start(scenario.MakeRequest(), world.now), logon::Result::RUNNING);
    Check("and ends at its first step", logon.Update(world.now), logon::Result::STORAGE_FAILED);
    world.console.readFails = false;
    Check("a later Update changes nothing", logon.Update(world.now) == logon::Result::STORAGE_FAILED && world.network.history.empty());

    // A guest of a signed-in user: no ticket of its own, the sponsor's place in the ticket, and a guest's flags.
    request = scenario.MakeRequest();
    request.users[3] = scenario.first;
    request.users[3].userFlags = 2;
    Check("a sign-in with a guest is established", SignIn(logon, scenario, request), logon::Result::ESTABLISHED);
    Check("the guest adds no exchange", world.servers.seen.size(), 4);
    Check("the guest's slot: its number, in use, its sponsor's place",
          world.gateway.exchanges.back().fields.userSlots[3] == gateway::MakeUserSlot(2, 0));
    Check("the guest's flags", logon.GetUsers()[3].userId == scenario.first.userId && logon.GetUsers()[3].userFlags == 0x00030002);
    logon.SignOut();

    // A sign-in without users: the machine alone, and only the services the title named.
    Scenario alone;
    logon::Logon machineOnly(alone.world.GetInterfaces());
    logon::Request noUsers;
    noUsers.serviceIds = alone.wanted;
    Check("a sign-in without users is established", SignIn(machineOnly, alone, noUsers), logon::Result::ESTABLISHED);
    Check("its chain is the machine's request alone", alone.world.servers.seen.size() == 2 && !alone.world.servers.seen[0].chained &&
                                                          alone.world.servers.seen[0].clientName == "SN.123456789012@xbox.com");
    Check("its services", ListServices(alone.world.servers.seen[1].services), "6 20");
    Check("no presence service, no gateway to hold: established without an association", !machineOnly.HasAssociation() &&
                                                                                             alone.world.gateway.exchanges.empty());
    Check("without an association no packet is sent", machineOnly.SendPacket(gateway::PacketContent{}), gateway::Result::INVALID_PARAMETER);
}

// --- The machine account

void TestMachineAccount()
{
    // The machine account server stays silent: six requests, four seconds apart, each with its own nonce.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.servers.silent = true;
        logon::Logon logon(world.GetInterfaces());
        Milliseconds started = world.now;
        Check("a silent machine account server", SignIn(logon, scenario), logon::Result::MACHINE_ACCOUNT_TIMED_OUT);
        Check("after six requests", world.servers.seen.size(), 6);
        Check("24 seconds after the first, which the second frame sent", (world.now - started).count(), 24000 + FRAME.count());
        Check("its detail code", Hex(logon.GetDetailCode()), "0x80151907");
        bool spaced = true;
        std::vector<uint32_t> nonces;
        for (size_t index = 0; index < world.servers.seen.size(); index++) {
            nonces.push_back(world.servers.seen[index].nonce);
            spaced = spaced &&
                     (index == 0 || world.servers.seen[index].receivedAt - world.servers.seen[index - 1].receivedAt == 4 * FILETIME_PER_SECOND);
        }
        std::sort(nonces.begin(), nonces.end());
        Check("the requests are four seconds apart", spaced);
        Check("each has a nonce of its own", std::adjacent_find(nonces.begin(), nonces.end()) == nonces.end());
    }
    // The service refuses the console.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_PREAUTHENTICATION_FAILED;
        world.servers.errorCount = 1;
        logon::Logon logon(world.GetInterfaces());
        Check("a console the service refuses", SignIn(logon, scenario), logon::Result::MACHINE_REFUSED);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x80151905");
        Check("the server's error code", logon.GetServerErrorCode(), 24);
        Check("one request was enough", world.servers.seen.size(), 1);
    }
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.servers.errorCode = 60;
        world.servers.errorCount = 1;
        logon::Logon logon(world.GetInterfaces());
        Check("another error from the machine account server", SignIn(logon, scenario), logon::Result::MACHINE_ACCOUNT_FAILED);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x80151906");
    }
    // A console without credentials of its own: refused for the retail service, a development kit's for a title with
    // an environment of its own, whose servers have other names.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.console.identity.hasOnlineKey = false;
        logon::Logon logon(world.GetInterfaces());
        Check("no credentials and the retail service", SignIn(logon, scenario), logon::Result::MACHINE_REFUSED);
        Check("nothing was sent", world.network.history.empty() && world.resolver.calls == 0);

        std::memcpy(world.console.title.environmentTag.data(), "PART", 4);
        world.resolver.names["MACS.PART.XBOXLIVE.COM"] = MakeAddresses({world.servers.machineAccountAddress});
        world.resolver.names["AS.PART.XBOXLIVE.COM"] = MakeAddresses({world.servers.authenticationAddress});
        world.resolver.names["TGS.PART.XBOXLIVE.COM"] = MakeAddresses({world.servers.ticketGrantingAddress});
        keys::MachineCredentials kit = keys::SelectMachineCredentials(world.console.identity, world.network.ethernetAddress);
        world.servers.principals[kit.name.data()] = simulated::Principal{kit.key, kit.name.data()};
        Check("no credentials and an environment of its own", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("the names of that environment's servers", world.resolver.asked == std::vector<std::string>{"MACS.PART.XBOXLIVE.COM", "AS.PART.XBOXLIVE.COM",
                                                                                                        "TGS.PART.XBOXLIVE.COM"});
        Check("the account was asked for under the development kit's name", world.servers.seen[0].clientName == kit.name.data() &&
                                                                                world.servers.seen[0].clientName.substr(8, 2) == "99");
    }
    // A stored machine account the service does not know: a new one is asked for, once.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        keys::AccountRecord old = MakeMachineAccount();
        old.userId = 0xFA00000000000001;
        old.gamertag = MakeText<keys::GAMERTAG_BYTES>("SN.OLD");
        old.userOptions = 0x00000001;
        old.passcode = 0x01020304;
        old.stamp = 77;
        scenario.StoreMachineAccount(old, false);
        logon::Logon logon(world.GetInterfaces());
        Check("a stored machine account the service refuses", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        std::string order;
        for (const simulated::SeenRequest &request : world.servers.seen)
            order += request.clientName + (request.server.address == world.servers.machineAccountAddress ? "(new) " : " ");
        Check("the chain, a new account, the chain again",
              order, "Player_One@xbox.com Second@xbox.com SN.OLD@xbox.com 123456789012(new) Player_One@xbox.com Second@xbox.com "
                     "SN.123456789012@xbox.com SN.123456789012@xbox.com ");
        keys::AccountRecord stored;
        Check("the new account replaces the stored one's identity and keeps its other fields",
              keys::LoadMachineAccount(world.console, "", HARD_DISK_KEY, &stored) == keys::Result::SUCCESS &&
                  stored.userId == world.servers.newAccount.userId && stored.key == world.servers.newAccount.key && stored.userOptions == 1 &&
                  stored.passcode == 0x01020304 && stored.stamp == 77);
    }
    // And when the service refuses the new account as well, the sign-in fails.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_CLIENT_UNKNOWN;
        world.servers.errorCount = 2;
        world.servers.errorForClient = "SN.123456789012@xbox.com";
        scenario.StoreMachineAccount(MakeMachineAccount(), true);
        logon::Logon logon(world.GetInterfaces());
        Check("a new machine account that is refused too", SignIn(logon, scenario), logon::Result::AUTHENTICATION_FAILED);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x80151908");
    }
    // A console that cannot store the new account.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.console.writeFails = true;
        logon::Logon logon(world.GetInterfaces());
        Check("a machine account that cannot be stored", SignIn(logon, scenario), logon::Result::STORAGE_FAILED);
    }
}

// --- The authentication server

void TestAuthentication()
{
    // Silence: six requests two seconds apart, to the server's addresses in turn.
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::IPv4Address secondAddress = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{12}};
        world.resolver.names["AS.XBOXLIVE.COM"] = MakeAddresses({world.servers.authenticationAddress, secondAddress});
        world.servers.silent = true;
        logon::Logon logon(world.GetInterfaces());
        Milliseconds started = world.now;
        Check("a silent authentication server", SignIn(logon, scenario), logon::Result::AUTHENTICATION_TIMED_OUT);
        Check("after six requests", world.servers.seen.size(), 6);
        Check("12 seconds after the first, which the second frame sent", (world.now - started).count(), 12000 + FRAME.count());
        bool alternating = true;
        for (size_t index = 0; index < world.servers.seen.size(); index++)
            alternating = alternating && world.servers.seen[index].server.address == (index % 2 == 0 ? world.servers.authenticationAddress : secondAddress);
        Check("request k goes to address k modulo the count", alternating);
    }
    // A user the service does not know.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.principals.erase("Second@xbox.com");
        logon::Logon logon(world.GetInterfaces());
        Check("a user the service does not know", SignIn(logon, scenario), logon::Result::INVALID_USER);
        Check("its code", Hex(logon.GetServiceCode()), "0x80151006");
        Check("the server's error code", logon.GetServerErrorCode(), 6);
    }
    // A user with another key than the service's.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.principals["Player_One@xbox.com"].key[0] ^= std::byte{1};
        logon::Logon logon(world.GetInterfaces());
        Check("a user whose key the service refuses", SignIn(logon, scenario), logon::Result::INVALID_USER);
        Check("the server's error code", logon.GetServerErrorCode(), 24);
    }
    // An error that does not answer the request is not acted on.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_CLIENT_UNKNOWN;
        world.servers.errorCount = 1;
        world.servers.errorTrusted = false;
        logon::Logon logon(world.GetInterfaces());
        Check("an error whose text is not the request's nonce is ignored", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("and the request is sent again after its time-out", world.servers.seen.size() == 5 && world.servers.seen[1].clientName == "Player_One@xbox.com" &&
                                                                      world.servers.seen[1].receivedAt - world.servers.seen[0].receivedAt ==
                                                                          2 * FILETIME_PER_SECOND);
    }
    // A reply to a nonce no request had is dropped like a damaged datagram.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.wrongReplyNonce = true;
        logon::Logon logon(world.GetInterfaces());
        Check("replies that answer no request", SignIn(logon, scenario), logon::Result::AUTHENTICATION_TIMED_OUT);
    }
    // A datagram that cannot be sent.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.network.sendFails = true;
        logon::Logon logon(world.GetInterfaces());
        Check("a request the network refuses", SignIn(logon, scenario), logon::Result::AUTHENTICATION_FAILED);
    }
}

// --- The clock and the echo

void TestServerErrors()
{
    // A console an hour behind: the server says so, the console takes the server's time and asks again at once.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.environment.systemTime = START_TIME - FILETIME_PER_HOUR;
        logon::Logon logon(world.GetInterfaces());
        Milliseconds started = world.now;
        Check("a sign-in with a clock an hour off", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("the clock was set once", world.environment.timesSet, 1);
        Check("to the server's time", world.environment.systemTime >= world.serviceClock - FILETIME_PER_SECOND &&
                                          world.environment.systemTime <= world.serviceClock);
        Check("the request was sent again at once", world.servers.seen.size() == 5 && world.servers.seen[1].clientName == world.servers.seen[0].clientName &&
                                                        (world.now - started).count() < 2000);
        Check("with a new nonce", world.servers.seen[0].nonce != world.servers.seen[1].nonce);
    }
    // A server that never agrees with the clock: two resends at once, then the sign-in fails.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_CLOCK_SKEW;
        world.servers.errorCount = 100;
        logon::Logon logon(world.GetInterfaces());
        Milliseconds started = world.now;
        Check("a server that keeps refusing the time", SignIn(logon, scenario), logon::Result::AUTHENTICATION_FAILED);
        Check("after the request and two resends", world.servers.seen.size(), 3);
        Check("without waiting", (world.now - started).count() < 1000);
        Check("the server's error code", logon.GetServerErrorCode(), 37);
    }
    // "Pre-authentication required" hands out bytes that the next request echoes; it does not touch the clock.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_PREAUTHENTICATION_REQUIRED;
        world.servers.errorCount = 1;
        world.servers.errorData = {std::byte{0xE1}, std::byte{0xE2}, std::byte{0xE3}};
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in after pre-authentication required", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("the clock was not set", world.environment.timesSet, 0);
        Check("the first request has no echo entry", world.servers.seen[0].entryTypes == "204 206 2 131" && world.servers.seen[0].echo.empty());
        Check("the resent request echoes the error's data", world.servers.seen[1].entryTypes == "205 204 206 2 131" &&
                                                                world.servers.seen[1].echo == world.servers.errorData);
        Check("the next exchange does not", world.servers.seen[2].echo.empty());
    }
    // Another error than clock skew leaves the clock alone even when its time differs.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.environment.systemTime = START_TIME - 60 * FILETIME_PER_SECOND;
        world.servers.errorCode = 60;
        world.servers.errorCount = 1;
        logon::Logon logon(world.GetInterfaces());
        Check("a generic error from the authentication server", SignIn(logon, scenario), logon::Result::AUTHENTICATION_FAILED);
        Check("does not set the clock", world.environment.timesSet, 0);
    }
    // The TGS exchange follows clock skew too, but not pre-authentication required.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_CLOCK_SKEW;
        world.servers.errorCount = 1;
        world.servers.errorFor = kerberos::MessageType::TGS_REQUEST;
        logon::Logon logon(world.GetInterfaces());
        Check("clock skew from the ticket-granting server", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("sets the clock and has the request sent again", world.environment.timesSet == 1 && world.servers.ticketGrantingRequests == 2);
    }
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_PREAUTHENTICATION_REQUIRED;
        world.servers.errorCount = 1;
        world.servers.errorFor = kerberos::MessageType::TGS_REQUEST;
        logon::Logon logon(world.GetInterfaces());
        Check("pre-authentication required from the ticket-granting server", SignIn(logon, scenario), logon::Result::SERVICE_TICKET_FAILED);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x8015190A");
    }
}

// --- The ticket-granting server

void TestServiceTickets()
{
    // Silence.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.errorFor = kerberos::MessageType::TGS_REQUEST;
        world.servers.errorCode = 0;
        logon::Logon logon(world.GetInterfaces());
        Check("the chain runs", logon.Start(scenario.MakeRequest(), world.now) == logon::Result::RUNNING);
        // The servers fall silent once the chain's three replies are out.
        while (world.servers.seen.size() < 3) {
            static_cast<void>(logon.Update(world.now));
            world.RunService();
            world.Advance(FRAME);
        }
        world.servers.silent = true;
        Milliseconds started = world.now;
        Check("a silent ticket-granting server", Pump(logon, world, Milliseconds(60000)), logon::Result::SERVICE_TICKET_TIMED_OUT);
        Check("after six requests", world.servers.ticketGrantingRequests, 6);
        Check("in 12 seconds", (world.now - started).count() >= 12000 && (world.now - started).count() <= 12200);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x8015190B");
    }
    // The service fails the whole request: the title gets the service's code.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.overallResult = 0x80151002;
        logon::Logon logon(world.GetInterfaces());
        Check("a request the service fails as a whole", SignIn(logon, scenario), logon::Result::SERVICE_REFUSED);
        Check("the service's code", Hex(logon.GetServiceCode()), "0x80151002");
        Check("no service ticket is cached", world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
    }
    // Services refused, missing, and to be asked for again.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.serviceRules[logon::SERVICE_MATCHMAKING] = simulated::ServiceRule{.port = 4006, .askAgainFirst = true};
        world.servers.serviceRules[logon::SERVICE_NAT_DETECTION] = simulated::ServiceRule{.port = 4020, .askAgainFirst = true};
        world.servers.serviceRules[logon::SERVICE_STRING] = simulated::ServiceRule{.result = 0x80151101};
        world.servers.serviceRules[logon::SERVICE_STORAGE] = simulated::ServiceRule{.omitted = true};
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in whose services need a second request", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("two requests to the ticket-granting server", world.servers.ticketGrantingRequests, 2);
        const simulated::SeenRequest &again = world.servers.seen.back();
        Check("the second asks for the services answered ask again, together", ListServices(again.services), "6 20");
        Check("and is named for the first of them", again.serviceName, "sg/S6");
        logon::ServiceInfo matchmaking = logon.GetService(logon::SERVICE_MATCHMAKING);
        Check("a service granted by the second reply, behind another gateway",
              matchmaking.state == logon::ServiceState::GRANTED && matchmaking.port == 4006 &&
                  matchmaking.gatewayAddress == world.servers.secondGatewayAddress && !matchmaking.reachable);
        logon::ServiceInfo refused = logon.GetService(logon::SERVICE_STRING);
        Check("a refused service", refused.state == logon::ServiceState::REFUSED && Hex(refused.code) == "0x80151101" && !refused.reachable);
        logon::ServiceInfo missing = logon.GetService(logon::SERVICE_STORAGE);
        Check("a service the reply has no entry for", missing.state == logon::ServiceState::NOT_ANSWERED && !missing.reachable);
        Check("a service of the first reply", logon.GetService(logon::SERVICE_PRESENCE).reachable);
        Check("the key exchange goes to the presence service's gateway", world.network.history.back().remote.address == world.servers.gatewayAddress);
        Check("the NAT type reads as open while it is not decided", logon::DescribeNATType(logon.GetNATType()), "open");
        logon.SignOut();
        world.RunService();

        // A reply that refused a service was not cached; the second, which refused none, was.
        world.servers.seen.clear();
        world.servers.ticketGrantingRequests = 0;
        logon::Logon second(world.GetInterfaces());
        Check("the next sign-in", SignIn(second, scenario), logon::Result::ESTABLISHED);
        Check("asks for the first ticket again and no chain", world.servers.seen.size() >= 1 &&
                                                                  world.servers.seen[0].type == kerberos::MessageType::TGS_REQUEST);
    }
    // A service still to be asked for again after the second request has no answer.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.serviceRules[logon::SERVICE_MATCHMAKING] = simulated::ServiceRule{.result = kerberos::SERVICE_ASK_AGAIN};
        logon::Logon logon(world.GetInterfaces());
        Check("a service that is never answered", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("is asked for twice and no more", world.servers.ticketGrantingRequests, 2);
        Check("and has no answer", logon.GetService(logon::SERVICE_MATCHMAKING).state == logon::ServiceState::NOT_ANSWERED);
    }
    // Sixteen services travel in the compact layout and come back from it.
    {
        Scenario scenario;
        World &world = scenario.world;
        std::array<uint32_t, 10> many = {4, 7, 8, 9, 12, 13, 16, 19, 0x4D530064, 0x4D530065};
        logon::Request request = scenario.MakeRequest();
        request.serviceIds = many;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in for sixteen services", SignIn(logon, scenario, request), logon::Result::ESTABLISHED);
        Check("the services asked for", ListServices(world.servers.seen.back().services), "1 2 4 7 8 9 12 13 14 15 16 18 19 1297285220 1297285221");
        logon::ServiceInfo titleService = logon.GetService(0x4D530065);
        Check("a service of the four wide slots", titleService.state == logon::ServiceState::GRANTED &&
                                                      titleService.port == static_cast<uint16_t>(3000 + 0x4D530065) && titleService.reachable);
        Check("a service of the twelve one-byte slots", logon.GetService(19).state == logon::ServiceState::GRANTED && logon.GetService(19).port == 3019);
    }
    // The service refuses a cached combined ticket: the chain is run again.
    {
        Scenario scenario;
        World &world = scenario.world;
        {
            logon::Logon filling(world.GetInterfaces());
            Check("the cache is filled", SignIn(filling, scenario), logon::Result::ESTABLISHED);
            filling.SignOut();
            world.RunService();
        }
        static_cast<void>(world.tickets.DeleteCacheFile(ticket_cache::CacheKind::SERVICE_TICKET));
        world.servers.seen.clear();
        world.servers.errorCode = kerberos::ERROR_TICKET_EXPIRED;
        world.servers.errorCount = 1;
        world.servers.errorFor = kerberos::MessageType::TGS_REQUEST;
        logon::Logon logon(world.GetInterfaces());
        Check("a cached combined ticket the service refuses", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        std::string order;
        for (const simulated::SeenRequest &request : world.servers.seen)
            order += request.type == kerberos::MessageType::TGS_REQUEST ? "TGS " : "AS ";
        Check("the refused request, the chain, the request again", order, "TGS AS AS AS TGS ");
    }
    // The same error for a ticket that was just fetched fails the sign-in.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.errorCode = kerberos::ERROR_TICKET_EXPIRED;
        world.servers.errorCount = 1;
        world.servers.errorFor = kerberos::MessageType::TGS_REQUEST;
        logon::Logon logon(world.GetInterfaces());
        Check("a new combined ticket the service refuses", SignIn(logon, scenario), logon::Result::SERVICE_TICKET_FAILED);
    }
    // Tickets too long for a TGS request's datagram.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.servers.ticketContentBytes = 1000;
        logon::Logon logon(world.GetInterfaces());
        Check("a combined ticket too long for a request", SignIn(logon, scenario), logon::Result::REQUEST_TOO_LARGE);
        Check("its code", Hex(logon.GetServiceCode()), "0x80150008");
        Check("nothing was sent to the ticket-granting server", world.servers.ticketGrantingRequests, 0);
    }
}

// --- Names

void TestNameLookups()
{
    {
        Scenario scenario;
        World &world = scenario.world;
        world.resolver.names.erase("AS.XBOXLIVE.COM");
        logon::Logon logon(world.GetInterfaces());
        Check("a name without an address", SignIn(logon, scenario), logon::Result::NAME_LOOKUP_FAILED);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x80151903");
    }
    {
        Scenario scenario;
        World &world = scenario.world;
        world.resolver.names.erase("AS.XBOXLIVE.COM");
        world.resolver.failure = logon::LookupState::TIMED_OUT;
        logon::Logon logon(world.GetInterfaces());
        Check("a name whose look-up times out", SignIn(logon, scenario), logon::Result::NAME_LOOKUP_TIMED_OUT);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x80151904");
    }
    // A look-up that takes a while holds the sign-in up and no more.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.resolver.pendingCalls = 20;
        logon::Logon logon(world.GetInterfaces());
        Milliseconds started = world.now;
        Check("slow look-ups", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("take their time", (world.now - started).count() >= 4000);
    }
    // One that never ends runs into the limit of the whole sign-in.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.resolver.pendingForever = true;
        logon::Logon logon(world.GetInterfaces());
        Milliseconds started = world.now;
        Check("a look-up that never ends", SignIn(logon, scenario), logon::Result::TIMED_OUT);
        Check("ends the sign-in after 90 seconds", (world.now - started).count(), 90000);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x80151911");
        Check("which a title sees as: cannot access service", Hex(logon.GetServiceCode()), "0x80151001");
    }
    // A name's addresses are kept for as long as the Logon lives: a second sign-in that fetches new tickets asks the
    // servers again and looks no name up.
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        logon::Request request = scenario.MakeRequest();
        request.useTicketCache = false;
        Check("a first sign-in without the cache", SignIn(logon, scenario, request), logon::Result::ESTABLISHED);
        world.resolver.calls = 0;
        Check("a second sign-in of the same Logon", SignIn(logon, scenario, request), logon::Result::ESTABLISHED);
        Check("it fetches new tickets", logon.GetKerberosDatagramCount() > 0);
        Check("it looks no name up again", world.resolver.calls, 0);
    }
}

// --- The gateway's key exchange

void TestGatewayExchange()
{
    // A silent gateway: five sends two seconds apart, a new service ticket, five more, then the sign-in fails.
    {
        Scenario scenario;
        World &world = scenario.world;
        // The second service ticket names the service's other gateway, which is silent too.
        world.gateway.silentExchanges = 1000;
        world.secondGateway.silentExchanges = 1000;
        logon::Logon logon(world.GetInterfaces());
        Milliseconds started = world.now;
        Check("a silent gateway", SignIn(logon, scenario), logon::Result::GATEWAY_UNREACHABLE);
        Check("its detail code", Hex(logon.GetDetailCode()), "0x8015190E");
        Check("ten initiator messages", world.gateway.exchanges.size() + world.secondGateway.exchanges.size(), 10);
        world.gateway.exchanges.insert(world.gateway.exchanges.end(), world.secondGateway.exchanges.begin(), world.secondGateway.exchanges.end());
        Check("a second service ticket was fetched in between", world.servers.ticketGrantingRequests, 2);
        Check("about twenty seconds in all", (world.now - started).count() >= 20000 && (world.now - started).count() < 22000);
        if (world.gateway.exchanges.size() != 10)
            return;
        bool sameExchange = true;
        bool newRequests = true;
        for (size_t index = 1; index < 5; index++) {
            const gateway::InitiatorMessage &repeat = world.gateway.exchanges[index];
            const gateway::InitiatorMessage &original = world.gateway.exchanges[0];
            sameExchange = sameExchange && repeat.fields.initiatorIndex == original.fields.initiatorIndex &&
                           repeat.fields.initiatorNonce == original.fields.initiatorNonce && repeat.fields.publicValue == original.fields.publicValue;
            newRequests = newRequests && !std::ranges::equal(repeat.apRequest, world.gateway.exchanges[index - 1].apRequest) &&
                          world.gateway.exchangeDatagrams[index] != world.gateway.exchangeDatagrams[index - 1] &&
                          world.gateway.authenticators[index].clientTime != world.gateway.authenticators[index - 1].clientTime;
        }
        Check("a repeat keeps the index, the nonce and the public value", sameExchange);
        Check("and has a new AP-REQ, a new time and new padding", newRequests);
        Check("the second attempt is a new exchange", world.gateway.exchanges[5].fields.initiatorNonce != world.gateway.exchanges[0].fields.initiatorNonce &&
                                                          world.gateway.exchanges[5].fields.publicValue != world.gateway.exchanges[0].fields.publicValue);
    }
    // A response whose AP-REP does not vouch for it is dropped, and the repeats go on.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.gateway.corruptSubkey = true;
        logon::Logon logon(world.GetInterfaces());
        Check("the chain and the service ticket", logon.Start(scenario.MakeRequest(), world.now) == logon::Result::RUNNING);
        Check("responses with a wrong HMAC do not establish", Pump(logon, world, Milliseconds(5000)), logon::Result::RUNNING);
        Check("the initiator message is repeated", world.gateway.exchanges.size() >= 2);
        size_t corrupted = world.gateway.exchanges.size();
        world.gateway.corruptSubkey = false;
        Check("a good response does", Pump(logon, world, Milliseconds(5000)), logon::Result::ESTABLISHED);
        Check("the dropped responses are counted, the good one is not", logon.GetDroppedResponseCount(), corrupted);
    }
    {
        Scenario scenario;
        World &world = scenario.world;
        world.gateway.corruptDescription = true;
        world.secondGateway.corruptDescription = true;
        logon::Logon logon(world.GetInterfaces());
        Check("responses whose description does not decrypt", SignIn(logon, scenario), logon::Result::GATEWAY_UNREACHABLE);
    }
    // The gateway may choose single DES.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.gateway.cipherChoice = gateway::CIPHER_CHOICE_DES;
        logon::Logon logon(world.GetInterfaces());
        Check("a gateway that chooses DES", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("gets the first pulse under it", world.gateway.packets.size() == 1 && world.gateway.refusedPackets == 0);
    }
    // An integrity challenge ends the sign-in, but only from a response that is authentic.
    {
        Scenario scenario;
        World &world = scenario.world;
        world.gateway.challenge.assign(gateway::MINIMUM_CHALLENGE_BYTES, std::byte{0x5A});
        world.gateway.corruptSubkey = true;
        logon::Logon logon(world.GetInterfaces());
        Check("the chain and the service ticket", logon.Start(scenario.MakeRequest(), world.now) == logon::Result::RUNNING);
        Check("a challenge in a response that is not authentic is dropped", Pump(logon, world, Milliseconds(3000)), logon::Result::RUNNING);
        world.gateway.corruptSubkey = false;
        Check("an authentic challenge ends the sign-in", Pump(logon, world, Milliseconds(5000)), logon::Result::INTEGRITY_CHALLENGE);
        Check("which a title sees as: cannot access service", Hex(logon.GetServiceCode()), "0x80151001");
        Check("no association comes of it", !logon.HasAssociation() && world.gateway.packets.empty());
    }
    {
        Scenario scenario;
        World &world = scenario.world;
        world.gateway.challenge.assign(gateway::MINIMUM_CHALLENGE_BYTES + 4, std::byte{0x5A});
        logon::Logon logon(world.GetInterfaces());
        Check("a challenge entry of a size no challenge has is skipped", SignIn(logon, scenario), logon::Result::ESTABLISHED);
    }
}

// --- The established association

// What the packet handler of a test got.
class RecordingHandler final : public logon::PacketHandler {
public:
    void HandlePacket(const gateway::OpenedPacket &packet) override
    {
        count++;
        lastTransport = packet.content.transport;
        lastSourcePort = packet.content.sourcePort;
        lastData.assign(packet.content.data.begin(), packet.content.data.end());
    }

    int count = 0;
    gateway::Transport lastTransport = gateway::Transport::INTERNAL;
    uint16_t lastSourcePort = 0;
    std::vector<std::byte> lastData;
};

void TestAssociation()
{
    // Pulses at the gateway's period, each answered; a title's packet in between puts the next pulse off.
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        RecordingHandler handler;
        logon.SetPacketHandler(&handler);
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Milliseconds established = world.now;
        Check("an established sign-in stays so", Pump(logon, world, Milliseconds(21000), true), logon::Result::ESTABLISHED);
        Check("a pulse every five seconds", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), 4);
        Check("each is the presence pulse with nothing to acknowledge", world.gateway.packets.back().data.size() == 8 &&
                                                                            ReadLittleEndian<uint32_t>(world.gateway.packets.back().data, 4) == 0);
        Check("the pulse replies reach the packet handler", handler.count == 4 && handler.lastTransport == gateway::Transport::INTERNAL &&
                                                                handler.lastData.size() == 8);
        Check("sequence numbers step by one", world.gateway.packets.back().sequenceNumber, 5);
        Check("the sign-in outlives the loss time-out while the gateway answers", (world.now - established).count() > 15000);

        // A service's datagram through the tunnel and its echo.
        std::array<std::byte, 5> payload = {std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'}, std::byte{'o'}};
        gateway::PacketContent content;
        content.transport = gateway::Transport::UDP;
        content.sourcePort = 1000;
        content.destinationPort = 3006;
        content.data = payload;
        Check("a packet for a service is sent", logon.SendPacket(content), gateway::Result::SUCCESS);
        world.RunService();
        static_cast<void>(logon.Update(world.now));
        Check("the gateway got it", world.gateway.packets.back().transport == gateway::Transport::UDP &&
                                        std::ranges::equal(world.gateway.packets.back().data, payload));
        Check("its answer reaches the packet handler", handler.count == 5 && handler.lastTransport == gateway::Transport::UDP &&
                                                           handler.lastSourcePort == 3006 && std::ranges::equal(handler.lastData, payload));
        size_t pulses = CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE);
        static_cast<void>(Pump(logon, world, Milliseconds(4500), true));
        Check("a packet sent puts the next pulse off", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), pulses);
        static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
        Check("for one period", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), pulses + 1);

        // Signing out tells the gateway.
        logon.SignOut();
        world.RunService();
        Check("signing out sends a delete message with reason 0", world.gateway.packets.back().messageType == gateway::MESSAGE_DELETE &&
                                                                       world.gateway.packets.back().deleteReason == 0 && !world.gateway.hasAssociation);
        Check("signed out", logon.GetResult() == logon::Result::SIGNED_OUT && !logon.HasAssociation());
        size_t sent = world.network.history.size();
        Check("and stays so", Pump(logon, world, Milliseconds(10000), true), logon::Result::SIGNED_OUT);
        Check("sending nothing more", world.network.history.size(), sent);
    }
    // A gateway that falls silent: the sign-in is lost after the loss time-out it named, and says so on the wire.
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(6000), true));
        world.gateway.answerPulses = false;
        Milliseconds lastHeard = world.now;
        logon::Result result = logon::Result::ESTABLISHED;
        while (result == logon::Result::ESTABLISHED && world.now - lastHeard < Milliseconds(60000)) {
            result = logon.Update(world.now);
            world.RunService();
            world.Advance(FRAME);
        }
        Check("a gateway that falls silent", result, logon::Result::CONNECTION_LOST);
        Check("its code", Hex(logon.GetServiceCode()), "0x80151004");
        Check("after the loss time-out from the last packet", (world.now - lastHeard).count() >= 10000 && (world.now - lastHeard).count() <= 15200);
        Check("the console pulsed on until then", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE) >= 3);
        Check("and drops the association with a delete message", world.gateway.packets.back().messageType == gateway::MESSAGE_DELETE &&
                                                                     !logon.HasAssociation());
        Check("a lost sign-in stays lost", logon.Update(world.now), logon::Result::CONNECTION_LOST);
    }
    // The gateway drops the association.
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        world.gateway.SendDelete(gateway::DELETE_REASON_UNREGISTERED);
        size_t packets = world.gateway.packets.size();
        Check("a delete message from the gateway", Pump(logon, world, Milliseconds(1000)), logon::Result::CONNECTION_LOST);
        Check("gets no answer", world.gateway.packets.size(), packets);
        Check("the service ticket stays cached", !world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
    }
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        world.gateway.SendDelete(gateway::DELETE_REASON_DUPLICATE_LOGON);
        Check("a user signs in elsewhere", Pump(logon, world, Milliseconds(1000)), logon::Result::DUPLICATE_LOGON);
        Check("its code", Hex(logon.GetServiceCode()), "0x80151005");
        Check("the service tickets are forgotten", world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
        Check("the combined ticket is not", !world.tickets.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).empty());
    }
}

// A pulse source that notes what it was asked and fills the pulse with one user's flags.
class RecordingPulseSource final : public logon::PulseSource {
public:
    [[nodiscard]] bool HasPendingPulse() override
    {
        return pending;
    }

    [[nodiscard]] gateway::Result BuildPulse(uint32_t sequenceNumber, std::span<std::byte> output, size_t *size) override
    {
        sequenceNumbers.push_back(sequenceNumber);
        gateway::PresenceUpdate update;
        update.changeBits = gateway::PRESENCE_CHANGE_STATE;
        update.userId = 0x0009000000000002;
        update.stateFlags = 3;
        return gateway::BuildPresencePulse(77, {&update, 1}, output, size);
    }

    bool pending = false;
    std::vector<uint32_t> sequenceNumbers;
};

// What the services above the sign-in use of it: the pulses' content, a pulse out of turn, the accounts and the title
// as the sign-in holds them, and the end for tickets the presence service wants flushed.
// Notes what a sign-in hands on of the datagrams that are not its own.
struct RecordingDatagramHandler final : public logon::DatagramHandler {
    void HandleDatagram(std::span<const std::byte> datagram, const gateway::DatagramHeader &header, const logon::Endpoint &from, Milliseconds) override
    {
        datagrams.emplace_back(datagram.begin(), datagram.end());
        kinds.push_back(header.kind);
        senders.push_back(from);
    }

    void HandleForwardedMessage(std::span<const std::byte> body, Milliseconds) override
    {
        forwarded.emplace_back(body.begin(), body.end());
    }

    std::vector<simulated::Bytes> datagrams;
    std::vector<gateway::DatagramKind> kinds;
    std::vector<logon::Endpoint> senders;
    std::vector<simulated::Bytes> forwarded;
};

// The datagrams on the gateway's port that belong to none of the sign-in's associations, and the messages the gateway
// forwards, go to the datagram handler; the sign-in's own do not.
void TestDatagramHandler()
{
    Scenario scenario;
    World &world = scenario.world;
    logon::Logon logon(world.GetInterfaces());
    RecordingDatagramHandler handler;
    logon.SetDatagramHandler(&handler);
    Check("a sign-in is established", SignIn(logon, scenario, scenario.MakeRequest()), logon::Result::ESTABLISHED);
    static_cast<void>(Pump(logon, world, Milliseconds(5500), true));
    Check("the sign-in's own exchange and packets are not handed on", handler.datagrams.empty() && handler.forwarded.empty());

    // A key-exchange message of another console: four zero bytes and one entry of a type no gateway sends.
    logon::Endpoint console = {{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{7}}, 2345};
    simulated::Bytes exchange(4 + 8, std::byte{0});
    WriteLittleEndian<uint16_t>(exchange, 4, 0x5800);
    WriteLittleEndian<uint16_t>(exchange, 6, 8);
    world.network.Deliver(gateway::GATEWAY_PORT, console, exchange);
    // A packet for an index that is not the sign-in's.
    simulated::Bytes packet(24, std::byte{0x11});
    packet[0] = std::byte{0};
    world.network.Deliver(gateway::GATEWAY_PORT, console, packet);
    // A gateway's response that answers no exchange of the sign-in's stays with the sign-in.
    simulated::Bytes response(4 + 64, std::byte{0});
    WriteLittleEndian<uint16_t>(response, 4, gateway::ENTRY_GATEWAY_RESPONDER);
    WriteLittleEndian<uint16_t>(response, 6, 64);
    world.network.Deliver(gateway::GATEWAY_PORT, console, response);
    static_cast<void>(Pump(logon, world, Milliseconds(100), true));
    Check("another console's key-exchange message and a packet for another index are handed on", handler.datagrams.size(), 2);
    Check("as they arrived, with what kind each is and who sent it",
          handler.datagrams.size() == 2 && handler.datagrams[0] == exchange && handler.kinds[0] == gateway::DatagramKind::KEY_EXCHANGE &&
              handler.datagrams[1] == packet && handler.kinds[1] == gateway::DatagramKind::PROTECTED && handler.senders[0] == console);
    Check("the sign-in is still established", logon.GetResult(), logon::Result::ESTABLISHED);

    // A message the gateway forwards from another console.
    simulated::Bytes body(66, std::byte{0x30});
    std::array<std::byte, 128> message;
    size_t size = 0;
    Check("a forward message is built", gateway::BuildControlMessage(gateway::MESSAGE_FORWARD, body, message, &size), gateway::Result::SUCCESS);
    gateway::PacketContent content;
    content.transport = gateway::Transport::INTERNAL;
    content.data = std::span(message).first(size);
    world.gateway.Send(content);
    static_cast<void>(Pump(logon, world, Milliseconds(100), true));
    Check("the body of a message the gateway forwards is handed on", handler.forwarded.size() == 1 && handler.forwarded[0] == body);

    logon.SetDatagramHandler(nullptr);
    world.network.Deliver(gateway::GATEWAY_PORT, console, exchange);
    static_cast<void>(Pump(logon, world, Milliseconds(100), true));
    Check("without a handler they are dropped", handler.datagrams.size(), 2);
    Check("the clock for held times counts microseconds and follows the frames", world.environment.GetMicroseconds() >= 5'000'000 + 5'700'000);
}

void TestServiceHooks()
{
    Scenario scenario;
    World &world = scenario.world;
    logon::Logon logon(world.GetInterfaces());
    RecordingPulseSource source;
    logon.SetPulseSource(&source);
    logon::Request request = scenario.MakeRequest();
    request.users[2] = scenario.second;
    request.users[2].userFlags = 1;
    Check("a sign-in is established", SignIn(logon, scenario, request), logon::Result::ESTABLISHED);

    Check("the account of a port", std::string(logon.GetAccount(0).gamertag.data()), "Second");
    Check("the account of another port", logon.GetAccount(1).userId == scenario.first.userId);
    Check("a guest's account is its sponsor's", logon.GetAccount(2).userId == scenario.second.userId);
    Check("an empty port and a port that does not exist have none", logon.GetAccount(3).userId == 0 && logon.GetAccount(4).userId == 0);
    Check("the title's identity", logon.GetTitleIdentity().titleId == TITLE_ID && logon.GetTitleIdentity().titleVersion == TITLE_VERSION);
    Check("the console's addresses", logon.GetLocalAddress() == world.network.localAddress && logon.GetEthernetAddress() == world.network.ethernetAddress);

    // The periodic pulse is the source's, built for the packet's own sequence number.
    static_cast<void>(Pump(logon, world, Milliseconds(5500), true));
    Check("the pulse is the source's", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE) == 1 && source.sequenceNumbers.size() == 1);
    const simulated::SeenPacket &pulse = world.gateway.packets.back();
    Check("built for the sequence number of its packet", source.sequenceNumbers[0], pulse.sequenceNumber);
    Check("and travels as built", pulse.data.size() == 4 + 4 + 13 && ReadLittleEndian<uint32_t>(pulse.data, 4) == 77 &&
                                      ReadLittleEndian<uint32_t>(pulse.data, 17) == 3);

    // A pulse out of turn.
    static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
    logon.RequestPulse();
    static_cast<void>(Pump(logon, world, Milliseconds(200), true));
    Check("a requested pulse goes out with the next step", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), 2);
    static_cast<void>(Pump(logon, world, Milliseconds(4500), true));
    Check("once", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), 2);
    static_cast<void>(Pump(logon, world, Milliseconds(600), true));
    Check("and the next follows a period after it", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), 3);

    // Something waits for a pulse: other packets do not put it off.
    std::array<std::byte, 4> payload{};
    gateway::PacketContent content;
    content.transport = gateway::Transport::UDP;
    content.sourcePort = 1000;
    content.destinationPort = 3006;
    content.data = payload;
    for (int second = 0; second < 6; second++) {
        static_cast<void>(logon.SendPacket(content));
        static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
    }
    Check("packets sent in between put an idle pulse off", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), 3);
    source.pending = true;
    for (int second = 0; second < 6; second++) {
        static_cast<void>(logon.SendPacket(content));
        static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
    }
    Check("but not a pulse that something waits for", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE), 5);
    source.pending = false;

    // Without a source the pulse carries nothing again.
    logon.SetPulseSource(nullptr);
    static_cast<void>(Pump(logon, world, Milliseconds(5500), true));
    Check("without a source the pulse acknowledges nothing and carries nothing",
          world.gateway.packets.back().messageType == gateway::MESSAGE_PRESENCE_PULSE && world.gateway.packets.back().data.size() == 8 &&
              ReadLittleEndian<uint32_t>(world.gateway.packets.back().data, 4) == 0);

    Check("the packets sent are counted", logon.GetSentPacketCount(), world.gateway.packets.back().sequenceNumber);

    // The presence service wants the tickets flushed.
    Check("the service tickets are cached", !world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
    logon.EndForPresence(logon::CODE_PRESENCE_FLUSH_TICKETS);
    world.RunService();
    Check("tickets to flush end the sign-in", logon.GetResult(), logon::Result::CONNECTION_LOST);
    Check("with the code of a lost connection and the service's as detail", Hex(logon.GetServiceCode()) + " " + Hex(logon.GetDetailCode()),
          "0x80151004 0x80152005");
    Check("the gateway is told", world.gateway.packets.back().messageType == gateway::MESSAGE_DELETE && world.gateway.packets.back().deleteReason == 0 &&
                                     !logon.HasAssociation());
    Check("the service tickets are forgotten", world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
    Check("the combined ticket is not", !world.tickets.GetFile(ticket_cache::CacheKind::COMBINED_TICKET).empty());
    logon.EndForPresence(0x80004005);
    Check("a sign-in that has ended is not ended again", logon.GetResult(), logon::Result::CONNECTION_LOST);
}

// The other answers of the presence service that end a sign-in: the association stays until the title signs out.
void TestPresenceEnds()
{
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        logon.EndForPresence(logon::CODE_PRESENCE_SERVER_BUSY);
        Check("a busy presence service ends the sign-in", logon.GetResult(), logon::Result::SERVERS_TOO_BUSY);
        Check("with the code for busy servers", Hex(logon.GetServiceCode()) + " " + Hex(logon.GetDetailCode()), "0x80151003 0x80152001");
        Check("the service tickets stay cached", !world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
        size_t pulses = CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE);
        Check("the ended sign-in stays as it ended", Pump(logon, world, Milliseconds(11000), true), logon::Result::SERVERS_TOO_BUSY);
        Check("its association is kept alive with pulses until the title signs out",
              CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE) == pulses + 2 && logon.HasAssociation());
        logon.SignOut();
        world.RunService();
        Check("the sign-out tells the gateway", world.gateway.packets.back().messageType == gateway::MESSAGE_DELETE && !logon.HasAssociation());
    }
    {
        // The gateway falls silent under a sign-in that has ended: the association goes, the result stays.
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        logon.EndForPresence(0x80004005);
        world.gateway.answerPulses = false;
        Check("a sign-in the presence service ended keeps its result when the gateway falls silent", Pump(logon, world, Milliseconds(30000), true),
              logon::Result::PRESENCE_FAILED);
        Check("and loses its association", !logon.HasAssociation());
    }
    {
        Scenario scenario;
        logon::Logon logon(scenario.world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        logon.EndForPresence(0x80150001);
        Check("any other failure of the presence service ends the sign-in", logon.GetResult(), logon::Result::PRESENCE_FAILED);
        Check("as a service that cannot be reached", Hex(logon.GetServiceCode()) + " " + Hex(logon.GetDetailCode()), "0x80151001 0x80150001");
    }
    {
        Scenario scenario;
        logon::Logon logon(scenario.world.GetInterfaces());
        logon.EndForPresence(0x80150001);
        Check("a sign-in that was not established is not ended", logon.GetResult(), logon::Result::SIGNED_OUT);
    }
}

// --- Datagrams handed over as they arrive

// One turn of a network thread as a console has it: every datagram that waits on the gateway's port is handed to the
// sign-in at once, but a gateway's response to a key exchange, which is left for Update; then the association is kept.
void RunNetworkThread(logon::Logon &logon, World &world)
{
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> buffer;
    std::vector<simulated::Datagram> left;
    size_t size = 0;
    logon::Endpoint from;
    while (world.network.Receive(gateway::GATEWAY_PORT, buffer, &size, &from)) {
        std::span<const std::byte> datagram = std::span(buffer).first(size);
        if (logon::Logon::IsGatewayResponse(datagram))
            left.push_back(simulated::Datagram{gateway::GATEWAY_PORT, from, simulated::Bytes(datagram.begin(), datagram.end())});
        else
            logon.HandleGatewayDatagram(datagram, from, world.now);
    }
    for (const simulated::Datagram &datagram : left)
        world.network.Deliver(datagram.localPort, datagram.remote, datagram.bytes);
    logon.KeepAssociation(world.now);
}

// A sign-in whose gateway datagrams are handed over one by one, with or without the title's Update in the frame.
void TestHandedDatagrams()
{
    simulated::Bytes response(4 + 64, std::byte{0});
    WriteLittleEndian<uint16_t>(response, 4, gateway::ENTRY_GATEWAY_RESPONDER);
    WriteLittleEndian<uint16_t>(response, 6, 64);
    simulated::Bytes exchange(4 + 8, std::byte{0});
    WriteLittleEndian<uint16_t>(exchange, 4, 0x5800);
    WriteLittleEndian<uint16_t>(exchange, 6, 8);
    simulated::Bytes packet(24, std::byte{0x11});
    packet[0] = std::byte{0};
    Check("a gateway's response is told from another console's message, a packet and a datagram too short for either",
          logon::Logon::IsGatewayResponse(response) && !logon::Logon::IsGatewayResponse(exchange) && !logon::Logon::IsGatewayResponse(packet) &&
              !logon::Logon::IsGatewayResponse(std::span(response).first(3)) && !logon::Logon::IsGatewayResponse({}));

    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        RecordingHandler handler;
        RecordingDatagramHandler datagrams;
        logon.SetPacketHandler(&handler);
        logon.SetDatagramHandler(&datagrams);
        logon::Endpoint console = {{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{7}}, 2345};
        logon.HandleGatewayDatagram(exchange, console, world.now);
        Check("a datagram handed over before any sign-in is dropped", datagrams.datagrams.empty() && logon.GetResult() == logon::Result::SIGNED_OUT);

        // The sign-in: the gateway's response waits for Update, as the turn left it.
        logon::Result result = logon.Start(scenario.MakeRequest(), world.now);
        for (int frame = 0; frame < 1200 && result == logon::Result::RUNNING; frame++) {
            RunNetworkThread(logon, world);
            result = logon.Update(world.now);
            world.RunService();
            world.Advance(FRAME);
        }
        Check("a sign-in is established with its datagrams handed over", result, logon::Result::ESTABLISHED);
        Check("after one message to the gateway and no dropped response", logon.GetDroppedResponseCount() == 0 && logon.GetGatewayDatagramCount() == 2);

        // Frames with the turn and the title's Update: what a sign-in without the turn does.
        for (int frame = 0; frame < 210; frame++) {
            RunNetworkThread(logon, world);
            static_cast<void>(logon.Update(world.now));
            world.RunService();
            world.Advance(FRAME);
        }
        Check("a pulse every five seconds, each answered", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE) == 4 && handler.count == 4);
        Check("sequence numbers step by one: no pulse went out twice", world.gateway.packets.back().sequenceNumber, 5);
        world.network.Deliver(gateway::GATEWAY_PORT, console, exchange);
        world.network.Deliver(gateway::GATEWAY_PORT, console, packet);
        RunNetworkThread(logon, world);
        Check("another console's datagrams reach the datagram handler in the turn they arrive in",
              datagrams.datagrams.size() == 2 && datagrams.datagrams[0] == exchange && datagrams.senders[0] == console);

        // A title that takes no frame for twenty seconds: the turns alone keep the association.
        for (int frame = 0; frame < 200; frame++) {
            RunNetworkThread(logon, world);
            world.RunService();
            world.Advance(FRAME);
        }
        Check("without the title's Update the pulses go on and are answered", CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE) == 8 &&
                                                                               handler.count == 8);
        Check("and the sign-in is still established when the title looks again", logon.Update(world.now), logon::Result::ESTABLISHED);

        // A gateway that falls silent while the title takes no frame.
        world.gateway.answerPulses = false;
        Milliseconds lastHeard = world.now;
        while (logon.HasAssociation() && world.now - lastHeard < Milliseconds(60000)) {
            RunNetworkThread(logon, world);
            world.RunService();
            world.Advance(FRAME);
        }
        Check("the turns alone lose the association after the gateway's loss time-out", !logon.HasAssociation() &&
                                                                                        (world.now - lastHeard).count() >= 10000 &&
                                                                                        (world.now - lastHeard).count() <= 15200);
        Check("with a delete message", world.gateway.packets.back().messageType, gateway::MESSAGE_DELETE);
        Check("which the title finds as a lost connection", logon.Update(world.now), logon::Result::CONNECTION_LOST);
    }
}

// --- The NAT type

// A console behind a NAT whose NAT detection service is behind the service's second gateway.
struct DetectionScenario : Scenario {
    DetectionScenario()
    {
        world.servers.serviceRules[logon::SERVICE_NAT_DETECTION] = simulated::ServiceRule{.port = 4020, .askAgainFirst = true};
    }
};

void TestNATType()
{
    // The second gateway sees the console at another port: strict, decided by its response.
    {
        DetectionScenario scenario;
        World &world = scenario.world;
        world.secondGateway.consolePublicPort = 40999;
        logon::Logon logon(world.GetInterfaces());
        Check("not signed in the NAT type is unknown", logon::DescribeNATType(logon.GetNATType()), "unknown");
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("right after it the NAT type reads as open", logon::DescribeNATType(logon.GetNATType()), "open");
        static_cast<void>(Pump(logon, world, Milliseconds(500), true));
        Check("a key exchange with the NAT detection service's gateway follows", world.secondGateway.exchanges.size(), 1);
        Check("as a gateway that is not the sign-in's, with the same users", !world.secondGateway.exchanges[0].fields.logonGateway &&
                                                                                 world.secondGateway.exchanges[0].fields.userSlots ==
                                                                                     world.gateway.exchanges[0].fields.userSlots);
        Check("under an index of its own", world.secondGateway.exchanges[0].fields.initiatorIndex != world.gateway.exchanges[0].fields.initiatorIndex);
        Check("two gateways that see different ports: strict", logon::DescribeNATType(logon.GetNATType()), "strict");
        Check("the decision is made", !logon.IsDecidingNATType());
        Check("the second association is closed with a delete message and no test was sent",
              world.secondGateway.packets.size() == 1 && world.secondGateway.packets[0].messageType == gateway::MESSAGE_DELETE &&
                  !world.secondGateway.hasAssociation);
        Check("the sign-in goes on", Pump(logon, world, Milliseconds(6000), true), logon::Result::ESTABLISHED);
        logon.SignOut();
        world.RunService();
        Check("the next sign-in", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
        Check("keeps the decision and asks the second gateway nothing", logon.GetNATType() == logon::NATType::STRICT &&
                                                                            world.secondGateway.exchanges.size() == 1);
    }
    // The same port and no answer to four tests: moderate.
    {
        DetectionScenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Milliseconds established = world.now;
        static_cast<void>(Pump(logon, world, Milliseconds(500), true));
        Check("with the same port a port-filter test goes to the second gateway", world.secondGateway.portFilterTests == 1 && logon.IsDecidingNATType());
        Check("as a message of four bytes", world.secondGateway.packets.back().data.size() == 4 &&
                                                world.secondGateway.packets.back().messageType == gateway::MESSAGE_PORT_FILTER_TEST);
        static_cast<void>(Pump(logon, world, Milliseconds(1500), true));
        Check("no second test inside two seconds", world.secondGateway.portFilterTests, 1);
        static_cast<void>(Pump(logon, world, Milliseconds(5500), true));
        Check("four tests in all, more than two seconds apart", world.secondGateway.portFilterTests, 4);
        Check("the NAT type still reads as open", logon.GetNATType() == logon::NATType::OPEN && logon.IsDecidingNATType());
        while (logon.IsDecidingNATType() && world.now - established < Milliseconds(20000))
            static_cast<void>(Pump(logon, world, FRAME, true));
        Check("without an answer more than two seconds after the fourth: moderate", logon::DescribeNATType(logon.GetNATType()), "moderate");
        Check("a little over eight seconds after the first test", (world.now - established).count() > 8000 && (world.now - established).count() < 9500);
        Check("no fifth test", world.secondGateway.portFilterTests, 4);
        world.RunService();
        Check("the second association is closed", !world.secondGateway.hasAssociation);
        Check("the sign-in goes on", logon.GetResult(), logon::Result::ESTABLISHED);
    }
    // An answer through the first gateway's tunnel: open, and kept.
    {
        DetectionScenario scenario;
        World &world = scenario.world;
        world.secondGateway.portFilterAnswerer = &world.gateway;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
        Check("an answer through the sign-in's own gateway: open, decided after one test", logon.GetNATType() == logon::NATType::OPEN &&
                                                                                           !logon.IsDecidingNATType() &&
                                                                                           world.secondGateway.portFilterTests == 1);
        static_cast<void>(Pump(logon, world, Milliseconds(9000), true));
        Check("it stays open", logon.GetNATType() == logon::NATType::OPEN && world.secondGateway.portFilterTests == 1);
    }
    {
        DetectionScenario scenario;
        World &world = scenario.world;
        world.secondGateway.portFilterAnswerer = &world.secondGateway;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(1000), true));
        Check("an answer through the second gateway's tunnel counts as well", logon.GetNATType() == logon::NATType::OPEN &&
                                                                                  !logon.IsDecidingNATType() && world.secondGateway.portFilterTests == 1);
    }
    // A second gateway that does not answer: open, and nothing is kept.
    {
        DetectionScenario scenario;
        World &world = scenario.world;
        world.secondGateway.silentExchanges = 1000;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(12000), true));
        Check("a second gateway that never answers gets five initiator messages", world.secondGateway.exchanges.size(), 5);
        Check("and the NAT type stays open, undecided", logon.GetNATType() == logon::NATType::OPEN && !logon.IsDecidingNATType());
        Check("the sign-in goes on", logon.GetResult(), logon::Result::ESTABLISHED);
        logon.SignOut();
        world.RunService();
        world.secondGateway.silentExchanges = 0;
        world.secondGateway.consolePublicPort = 40999;
        Check("the next sign-in", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(500), true));
        Check("asks again and decides", logon::DescribeNATType(logon.GetNATType()), "strict");
    }
    // No NAT: the gateway sees the console's own address.
    {
        DetectionScenario scenario;
        World &world = scenario.world;
        world.gateway.consolePublicAddress = world.network.localAddress;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(3000), true));
        Check("a console the gateway sees at its own address asks the second gateway nothing", world.secondGateway.exchanges.empty());
        Check("and is open", logon::DescribeNATType(logon.GetNATType()), "open");
    }
    // The detection service behind the sign-in's own gateway.
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(3000), true));
        Check("one gateway for both services: nothing to compare, open", logon.GetNATType() == logon::NATType::OPEN && !logon.IsDecidingNATType() &&
                                                                             world.secondGateway.exchanges.empty());
    }
    // The sign-out ends a decision under way.
    {
        DetectionScenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        static_cast<void>(Pump(logon, world, Milliseconds(500), true));
        logon.SignOut();
        world.RunService();
        Check("a sign-out while the tests run closes the second association too", !world.secondGateway.hasAssociation && !world.gateway.hasAssociation);
        Check("and leaves the type undecided", !logon.IsDecidingNATType() && logon.GetNATType() == logon::NATType::UNKNOWN);
    }
}

// --- Lost and repeated datagrams

void TestDatagramFaults()
{
    // Every second datagram from the console and every third to it are lost.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.network.loseEverySent = 2;
        world.network.loseEveryDelivered = 3;
        // Long enough for a pulse and its reply to get through such a network.
        world.gateway.lossTimeoutSeconds = 60;
        world.secondGateway.lossTimeoutSeconds = 60;
        logon::Logon logon(world.GetInterfaces());
        Check("a sign-in over a network that loses datagrams", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("needs more requests than a clean one", logon.GetKerberosDatagramCount() > 5 && logon.GetGatewayDatagramCount() > 2);
        Check("and stays established over it", Pump(logon, world, Milliseconds(40000), true), logon::Result::ESTABLISHED);
    }
    // Every datagram arrives twice, each way.
    {
        Scenario scenario(false);
        World &world = scenario.world;
        world.network.duplicateSent = true;
        world.network.duplicateDelivered = true;
        logon::Logon logon(world.GetInterfaces());
        RecordingHandler handler;
        logon.SetPacketHandler(&handler);
        Check("a sign-in over a network that repeats datagrams", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        Check("the console sent no more than a clean sign-in does", logon.GetKerberosDatagramCount() == 5 && logon.GetGatewayDatagramCount() == 2);
        Check("it stays established", Pump(logon, world, Milliseconds(21000), true), logon::Result::ESTABLISHED);
        Check("the gateway took each packet once", world.gateway.packets.size() == 5 && world.gateway.refusedPackets == 5);
        Check("the console took each pulse reply once", handler.count, 4);
    }
    // Datagrams that are not the service's.
    {
        Scenario scenario;
        World &world = scenario.world;
        logon::Logon logon(world.GetInterfaces());
        std::vector<std::byte> noise(300, std::byte{0x6B});
        logon::Endpoint stranger{{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{7}}, 88};
        for (int count = 0; count < 3; count++) {
            world.network.Deliver(kerberos::CLIENT_PORT, stranger, noise);
            world.network.Deliver(gateway::GATEWAY_PORT, stranger, noise);
            world.network.Deliver(gateway::GATEWAY_PORT, stranger, std::span(noise).first(3));
        }
        std::vector<std::byte> tooLong(4000, std::byte{0});
        world.network.Deliver(gateway::GATEWAY_PORT, stranger, tooLong);
        Check("a sign-in among foreign datagrams", SignIn(logon, scenario), logon::Result::ESTABLISHED);
        for (int count = 0; count < 3; count++)
            world.network.Deliver(gateway::GATEWAY_PORT, stranger, noise);
        Check("which do not disturb the association either", Pump(logon, world, Milliseconds(8000), true), logon::Result::ESTABLISHED);
    }
}

// --- Heap use

// A frame of an established sign-in in which nothing arrives and nothing is due makes no heap allocation.
void TestSteadyFrames()
{
    Scenario scenario;
    World &world = scenario.world;
    logon::Logon logon(world.GetInterfaces());
    Check("a sign-in is established", SignIn(logon, scenario), logon::Result::ESTABLISHED);
    static_cast<void>(Pump(logon, world, Milliseconds(5500), true));
    size_t pulses = CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE);
    // Forty frames between two pulses.
    size_t allocations = 0;
    logon::Result result = logon::Result::ESTABLISHED;
    for (int frame = 0; frame < 40; frame++) {
        size_t before = allocationCount;
        result = logon.Update(world.now);
        allocations += allocationCount - before;
        world.Advance(FRAME);
    }
    world.RunService();
    Check("forty frames between two pulses", result == logon::Result::ESTABLISHED &&
                                                 CountMessages(world.gateway, gateway::MESSAGE_PRESENCE_PULSE) == pulses);
    Check("make no heap allocation", allocations, 0);
    Check("the counter counts", allocationCount > 0);
}

}  // namespace

int main()
{
    TestFirstLogon();
    TestFlaggedUser();
    TestLogonTimes();
    TestDeferredWork();
    TestCachedTickets();
    TestRequests();
    TestMachineAccount();
    TestAuthentication();
    TestServerErrors();
    TestServiceTickets();
    TestNameLookups();
    TestGatewayExchange();
    TestAssociation();
    TestDatagramHandler();
    TestServiceHooks();
    TestPresenceEnds();
    TestHandedDatagrams();
    TestNATType();
    TestDatagramFaults();
    TestSteadyFrames();
    std::printf("online_logon_host: done, %d passed, %d failed\n", checks - failures, failures);
    return failures;
}
