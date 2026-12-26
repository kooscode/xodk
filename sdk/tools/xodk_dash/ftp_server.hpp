// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The FTP server: the console's drives for any FTP client, on port 21 with any user name and password, up to
// MAX_SESSIONS clients at once, passive and active data connections; SITE commands to start titles, reboot, switch off
// and (on OXOS) format the disk; and the discovery answer on UDP port 2161 that XODK's and OXOS's deploy tools find the
// console by. It starts the network first, with the console's settings, and keeps trying until it has an address.

#pragma once

#include <cstdint>
#include <string>

namespace dash::ftp {

inline constexpr uint16_t CONTROL_PORT = 21;
// A datagram starting "OXOS?" to this port (a broadcast) is answered "oxos_ftp MAC IP" (MAC as aa:bb:cc:dd:ee:ff, the
// network card's), so a PC finds the console; OXOS's debugger's MAC is the same with bit 0 of the last byte set.
inline constexpr uint16_t DISCOVERY_PORT = 2161;
inline constexpr int MAX_SESSIONS = 8;

enum class NetworkState : uint8_t {
    STARTING,       // the network is being started (DHCP: waiting up to 10 seconds for an address)
    RETRYING,       // the last start failed; another follows
    RUNNING,        // the console has its address and the server listens
    SERVER_FAILED,  // the network runs, but the server cannot listen on port 21 (detail says why)
    STOPPED,        // stopped for a launch
};

struct NetworkStatus {
    NetworkState state;
    bool manualAddress;  // the console's settings give a fixed address (else DHCP)
    int attempt;         // the start being made, or that last failed, counted from 1
    std::string detail;  // why the last start failed, in a few words for the screen ("DHCP TIMED OUT"); kept while it retries
};

// Starts the network and the server on threads of their own.
void Start();

// Closes every socket the server has open, so the threads end, then stops the network: what a launch does first, so the
// next title finds the network card stopped.
void Stop();

// Stops the server and the network as Stop does, then starts them again: the console's network settings changed.
void Restart();

// The network's state alone, and its whole status into status, whose detail's string is reused (the screen reads both
// several times a second and must not allocate for them).
[[nodiscard]] NetworkState GetNetworkState();
void ReadNetworkStatus(NetworkStatus &status);

}  // namespace dash::ftp
