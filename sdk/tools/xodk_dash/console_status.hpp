// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the dash tells about the console: its name, the kernel, OXOS's network debugger, and the drives' free space.
// The main thread refreshes it every few seconds; the FTP server reads it for SITE INFO.

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "extensions.hpp"

namespace dash::console_status {

// OXOS's debugger (oxos_gdb), as the dash can see it: from its entry in the kernel's extension list (extensions.hpp),
// or, on a kernel without one, from the files on C:. A probe of gdb's port would not do: the debugger keeps the newest
// connection, so it would take the place of the gdb attached.
enum class DebuggerState : uint8_t {
    NONE,       // no oxos_gdb.xos (no entry, or not INSTALLED)
    DISABLED,   // there, but oxos_extensions.ini does not turn it on
    FAILED,     // turned on, but it did not load (failure says why)
    INSTALLED,  // a kernel without the list: turned on (or offering the card's frame interface), state unknown
    WAITING,    // LOADED, no gdb attached
    CONNECTED,  // LOADED, gdb attached
};

// SITE INFO's name for a state: none, disabled, failed, installed (also WAITING) or connected.
[[nodiscard]] const char *NameDebuggerState(DebuggerState state);

// Where the debugger is turned on.
inline constexpr const char *EXTENSIONS_SETTINGS_PATH = "C:\\OXOS\\oxos_extensions.ini";

struct Debugger {
    DebuggerState state;
    std::string name;  // the debug name the debugger answers to on the LAN (mDNS NAME.local)
    uint16_t port;     // the TCP port gdb connects to
    bool waitForGdb;   // titles stop at their start until gdb attaches (its WAIT_FOR_GDB bit, else wait_for_gdb = yes)
    std::string staticAddress;  // its own address when set ("A.B.C.D[/BITS] [gateway G]"), empty for DHCP
    std::string failure;        // FAILED: why, in words
    std::string statusText;     // its status line from the kernel (OXOS 1.2: "NAME.local ADDRESS:PORT"), empty when none
    uint32_t ownBits;           // its own bits in the extension list (extensions::GDB_*), 0 when none

    bool operator==(const Debugger &other) const = default;
};

// Where the debugger's own network settings are changed (the dash only shows them).
inline constexpr const char *DEBUGGER_SETTINGS_PATH = "C:\\OXOS\\extensions\\oxos_gdb.ini";

struct DriveSpace {
    char letter;
    uint64_t freeBytes;
    uint64_t totalBytes;

    bool operator==(const DriveSpace &other) const = default;
};

struct ConsoleStatus {
    std::string consoleName;  // the debugger's name on the LAN ("oxos-gdb.local") when it is turned on, else empty
    std::string kernel;       // "OXOS 0.6.1-S" on an OXOS that tells its version, else "1.0.5838.1" (" (OXOS)" after it on OXOS)
    std::string oxosVersion;  // OXOS's own version ("0.6.1-S"), empty when the kernel does not tell it
    bool oxosKernel;          // the kernel has OXOS's own exports (SITE FORMAT-EXFAT and DELETE-ALL-PARTITIONS)
    Debugger debugger;
    bool extensionsReported;  // the kernel reports its extensions (else extensions is what the files on C: say)
    std::vector<extensions::Extension> extensions;
    std::vector<DriveSpace> drives;  // C, E, F and G, those that are mapped

    bool operator==(const ConsoleStatus &other) const = default;
};

// Reads everything again (the debugger's settings file, the extensions, the drives' free space) and takes it as the
// status when it differs from the last one: the main thread calls it at the start.
void Refresh();

// Calls Refresh every few seconds on a thread of its own, so the main thread reads no file and allocates nothing for
// it in a frame; the status and its revision change only when something did.
void StartRefreshing();

// Reads the kernel's extension list again (cheap, no side effects), and with it the debugger's state: the main thread
// calls it every frame, so gdb attaching and detaching show at once.
void RefreshExtensions();

[[nodiscard]] ConsoleStatus Get();

// The same into status, whose strings and lists are reused: the screen takes a changed status (a drive's free space
// during an upload) without allocating once its copy has grown.
void Read(ConsoleStatus &status);

// The debugger's state alone.
[[nodiscard]] DebuggerState GetDebuggerState();

// A number that changes each time the status does: a screen keeps its copy of Get until it changes.
[[nodiscard]] uint32_t GetRevision();

// The OXOS kernel exports SITE FORMAT-EXFAT and SITE DELETE-ALL-PARTITIONS call: null on
// other kernels.
inline constexpr uint32_t OXOS_FORMAT_DISK_ORDINAL = 400;
inline constexpr uint32_t OXOS_DELETE_ALL_PARTITIONS_ORDINAL = 401;

// OXOS's own version: a data export (oxos_version_text), the address of its NUL-terminated text ("0.6.5" for a release,
// "0.6.5-S" for a serial build, "DEV" or "DEV-S" for a local one); not there on other kernels and older OXOS builds. Its
// text is still checked before it is shown (debugger_line::ReadOxosVersion).
inline constexpr uint32_t OXOS_KERNEL_VERSION_ORDINAL = 445;

}  // namespace dash::console_status
