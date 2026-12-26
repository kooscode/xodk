// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2026 XODK contributors

// Starting the network on the console's NIC, with the IPv4 address from DHCP, set by hand, or as the console's settings
// (<xodk/network/settings.hpp>) say, and reading the addresses it got. Talking over it: <xodk/network/sockets.hpp>. The
// C API is <xodk/network/network.h>.
//
//     network::InitializeResult started = network::Initialize(nullptr);
//     network::InterfaceAddresses addresses = network::GetAddresses();
//     debug_screen::Print("%s\n", network::FormatAddress(addresses.address).c_str());

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace xodk::network {

// --- Addresses

// An IPv4 address, its octets in the order they are written (192.0.2.1 is {192, 0, 2, 1}): network order, as the
// console's settings store it.
struct Ipv4Address {
    std::array<uint8_t, 4> octets;

    friend constexpr bool operator==(const Ipv4Address &, const Ipv4Address &) = default;
};

// 0.0.0.0: no address, or (for a socket) every address the console has.
inline constexpr Ipv4Address ANY_ADDRESS{{0, 0, 0, 0}};

// The address in dotted form ("192.0.2.1").
[[nodiscard]] std::string FormatAddress(Ipv4Address address);

// The address written in dotted form, or nothing when text is not one.
[[nodiscard]] std::optional<Ipv4Address> ParseAddress(std::string_view text);

// --- Starting the network

enum class AddressMode : uint32_t {
    CONSOLE_SETTINGS,  // as the dashboard's network settings say
    DHCP,
    STATIC,
};

// The IPv4 set-up. The addresses are used for STATIC; the DNS servers, when not ANY_ADDRESS, for any mode.
struct Ipv4Settings {
    AddressMode mode;
    Ipv4Address address;
    Ipv4Address gateway;
    Ipv4Address subnetMask;
    Ipv4Address primaryDns;
    Ipv4Address secondaryDns;
};

enum class InitializeResult : uint8_t {
    SUCCESS,
    SETTINGS_UNREADABLE,  // the console's network settings could not be read
    INTERFACE_FAILED,     // the NIC did not start
    NO_DHCP_ADDRESS,      // no DHCP server answered within 10 seconds
};

[[nodiscard]] const char *DescribeInitializeResult(InitializeResult result);

// Starts the network stack and the NIC, and sets the address (settings null: the console's settings). With DHCP, waits
// up to 10 seconds for an address. On failure nothing is left running (the NIC is stopped), so a later call tries
// again from the start; while the network runs, a call returns SUCCESS and leaves the set-up as it is. Thread-safe.
// The standard socket functions (<sys/socket.h>, <netdb.h>, <winsock2.h>) call it with the console's settings on
// their first use, so a title that is happy with those needs no call at all.
[[nodiscard]] InitializeResult Initialize(const Ipv4Settings *settings);

// Stops the network: DHCP, the interface and the NIC (its interrupt and buffers). Every socket must be closed first.
// Initialize can start it again, with other settings. Nothing happens when it is not running. releaseLease also gives
// a DHCP address back to the server first (one message, no answer waited for), for a launcher whose next title asks
// for an address of its own.
void Shutdown(bool releaseLease = false);

// Whether Initialize has succeeded (and Shutdown has not run since), so sockets can be opened.
[[nodiscard]] bool IsStarted();

// --- The console's addresses

// What the network runs with; all ANY_ADDRESS before Initialize.
struct InterfaceAddresses {
    Ipv4Address address;
    Ipv4Address subnetMask;
    Ipv4Address gateway;
    Ipv4Address primaryDns;
    Ipv4Address secondaryDns;
    std::array<uint8_t, 6> macAddress;
    bool linkUp;    // a cable is connected
    bool usesDhcp;  // the address came from DHCP, not from the settings
};

[[nodiscard]] InterfaceAddresses GetAddresses();

// --- The DNS servers while the network runs

// Looks names up with these servers from now on, without a Shutdown and Initialize: for a title that is pointed at
// another service's DNS at run time. ANY_ADDRESS for one goes back to the server the network started with for it: the
// one the console's settings or Initialize's settings name, else the one DHCP gave (none with a static address and no
// server named). The servers stay over a DHCP lease's renewal, and names already looked up are forgotten
// (ClearNameCache). False when the network is not started.
[[nodiscard]] bool SetDnsServers(Ipv4Address primary, Ipv4Address secondary);

// Forgets every name looked up so far, so the next look-up of each asks the DNS servers again.
void ClearNameCache();

}  // namespace xodk::network
