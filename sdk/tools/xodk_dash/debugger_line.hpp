// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The debugger's line under the logo ("DEBUGGER: oxos-gdb.local / 192.0.2.10") and its transports on the console card,
// from what the dash knows of oxos_gdb: its status line from the kernel (OXOS's extension interface 1.2: "NAME.local
// ADDRESS:PORT" once it has an address, "NAME.local" before, "serial" without the network transport), its own bits in
// the extension list (extensions.hpp), or, from an older kernel, its settings file's name and fixed address. Plain text
// in and out, so it is tested on the PC (tests/xodk_dash_host). The texts are views and the line is written into a
// string the caller keeps: the screen asks several times a second and must not allocate for it.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace dash::debugger_line {

inline constexpr uint16_t DEFAULT_PORT = 2159;

// What the line is made from; the texts are the caller's and must outlive what is made from them.
struct Facts {
    bool loaded;                     // oxos_gdb runs for this launch (or is turned on, on a kernel that tells no more)
    std::string_view statusText;     // its status line from the kernel, empty when none
    std::string_view name;           // its settings' name without ".local" ("oxos-gdb")
    std::string_view staticAddress;  // its settings' static_ip ("A.B.C.D", maybe with more after it), empty for DHCP
    uint32_t ownBits = 0;            // its own bits in the extension list (extensions::GDB_*), 0 when none
    bool cableOut = false;           // the network card has no cable: an address it reports is not reachable
};

// The debugger's transports, for the console card. The address is a part of the facts' texts.
struct Transports {
    std::string_view address;       // where gdb finds it on the LAN ("192.0.2.10", ":PORT" when not 2159), else empty
    bool serial = false;            // the serial transport is on
    bool serialHost = false;        // a PC talks on the serial port (its SERIAL_HOST bit), or gdb is attached over it
    bool attached = false;          // gdb is attached
    std::string_view attachedOver;  // "LAN" or "SERIAL" while attached, empty when the kernel does not tell
};

// The line, written into line (which keeps its room from call to call): "DEBUGGER: DISABLED" when it is not loaded;
// else "DEBUGGER: NAME.local / ADDRESS" (":PORT" when not 2159), "DEBUGGER: NAME.local" until it has an address, or
// "DEBUGGER: SERIAL"; with the cable out, "DEBUGGER: SERIAL" when its serial transport is on, else "DEBUGGER: NO CABLE".
void Describe(const Facts &facts, std::string &line);

// Its transports: the address from the status line (none with the cable out; from an older kernel, the fixed address
// while the network transport may run), the serial transport from its bit (or a status line of "serial"), whether a PC
// talks on the serial port, and which one gdb is attached over (its ON_NETWORK and ON_SERIAL bits; with one transport,
// that one).
[[nodiscard]] Transports DescribeTransports(const Facts &facts);

// The address alone from a static_ip value, as a part of it: "192.0.2.10/24 gateway 192.0.2.1" gives "192.0.2.10".
[[nodiscard]] std::string_view FirstAddress(std::string_view value);

// OXOS's version from the text its kernel export 445 points at ("0.6.6", "0.6.6-S", "DEV"), or empty when it is not one
// (a kernel's export at an ordinal it gave another meaning). A version is 1 to 31 letters,
// digits, '.', '-' or '+', ended by a NUL within its 32 bytes, and starts with a letter or a digit.
[[nodiscard]] std::string ReadOxosVersion(const char *text);

}  // namespace dash::debugger_line
