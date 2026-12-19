// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The controller port on the console's front a USB device is plugged into, through any hubs (a controller's own, and
// the console's internal hub on later revisions): what the pad driver and the memory unit driver report.

#pragma once

#include "input/usb/usb_host.h"

namespace xodk::input::usb {

// The front port (1 to 4) the chain device is on starts at; 0 when it cannot be told.
[[nodiscard]] int GetFrontPort(UDEV_T *device);

// The device plugged into that front port (device itself, or a hub it is behind, such as a controller's); null when
// it cannot be told.
[[nodiscard]] UDEV_T *GetFrontPortDevice(UDEV_T *device);

// The hub device's own USB device that device is plugged into; null for a device on the root hub.
[[nodiscard]] UDEV_T *GetParentDevice(UDEV_T *device);

}  // namespace xodk::input::usb
