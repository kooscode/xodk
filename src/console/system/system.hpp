// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the console's system software says about itself: the version of the kernel it runs (the kernel's XboxKrnlVersion
// export, 1.0.5838.1 for the last stock kernel), and the exports a kernel may have beyond the stock ones, found while the
// title runs; the CPU's and the board's temperatures, and how busy the CPU is. The C API is <xodk/console/system.h>.

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace xodk::console::system {

// A kernel version, as the kernel reports it.
struct KernelVersion {
    uint16_t major;
    uint16_t minor;
    uint16_t build;
    uint16_t qfe;  // the quick fix: the build's revision
};

// The running kernel's version.
[[nodiscard]] KernelVersion GetKernelVersion();

// A version as "major.minor.build.qfe": "1.0.5838.1".
[[nodiscard]] std::string FormatKernelVersion(const KernelVersion &version);

// The address of the running kernel's export with this ordinal, read from the kernel image's export table, or null
// when the kernel has none. A title links only the stock kernel's exports (the link checks it); this is how it uses an
// export another kernel adds (OXOS's own, from ordinal 400) and still runs on kernels without it.
[[nodiscard]] void *FindKernelExport(uint32_t ordinal);

// The console's temperatures, in whole degrees Celsius.
struct Temperatures {
    int cpu;    // inside the CPU
    int board;  // on the board beside the GPU (what the fan follows)
};

// Reads the temperatures from the console's sensor (the system management controller on the 1.6); nothing when neither
// answers. A read takes about a millisecond on the SMBus: read them a few times a second at most.
[[nodiscard]] std::optional<Temperatures> GetTemperatures();

// Counters from which the CPU's use is worked out: milliseconds since boot, and those the CPU spent idle. Both wrap after
// 49 days, which GetProcessorUse allows for.
struct ProcessorTimes {
    uint32_t elapsedMilliseconds;
    uint32_t idleMilliseconds;
};

// The counters now; cheap (two reads), so a title can take them every frame.
[[nodiscard]] ProcessorTimes GetProcessorTimes();

// The CPU's use between two readings in percent (0 to 100): the part of the time it was not idle, the kernel's
// interrupts and deferred calls included. Readings a second or so apart give a steady figure; the counters advance in
// whole milliseconds.
[[nodiscard]] float GetProcessorUse(const ProcessorTimes &earlier, const ProcessorTimes &later);

}  // namespace xodk::console::system
