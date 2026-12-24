// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2020-2025 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox input devices (XID, https://xboxdevwiki.net/Xbox_Input_Devices): pads, wheels, arcade sticks, the DVD remote's
// receiver and the Steel Battalion controller, through a USB class driver. Devices come and go when the hubs are walked
// (usb::PollHubs); a title reads their input reports and sends output reports (rumble). The C API is <xodk/input/xid.h>.
//
//     usb::Start();
//     xid::RegisterDriver();
//     ...each frame:
//     usb::PollHubs();
//     for (xid::Device *pad = xid::FirstDevice(); pad != nullptr; pad = xid::NextDevice(pad)) {
//         xid::GamepadReport report;
//         if (xid::TakeReport(pad, &report, sizeof(report)) >= sizeof(report)) ...
//     }

#pragma once

#include <cstddef>
#include <cstdint>

namespace xodk::input::xid {

// A connected device; valid until its disconnection event is taken (NextConnectionEvent).
struct Device;

// The class (XID type) and kind (class and subtype) of a device.
enum class DeviceClass : uint8_t {
    UNKNOWN = 0x00,
    GAME_CONTROLLER = 0x01,
    DVD_REMOTE = 0x03,
    STEEL_BATTALION = 0x80,
};

enum class DeviceType : uint16_t {
    UNKNOWN = 0x0000,
    DUKE = 0x0101,
    CONTROLLER_S = 0x0102,
    WHEEL = 0x0110,
    ARCADE_STICK = 0x0120,
    DVD_REMOTE = 0x0300,
    STEEL_BATTALION = 0x8001,
};

enum class TransferResult : uint8_t {
    SUCCESS,
    BUSY,           // a transfer on the endpoint is still running, or the queue is full
    DISCONNECTED,
    NO_ENDPOINT,    // the device has no such interrupt endpoint
    OUT_OF_MEMORY,
    NOT_SUPPORTED,  // the device does not take this report (rumble on a remote)
    FAILED,
};

[[nodiscard]] const char *DescribeTransferResult(TransferResult result);

// A device that came or went.
struct ConnectionEvent {
    uint32_t uniqueId;
    DeviceClass deviceClass;
    bool connected;
};

// The reports of a game controller: the input report (analog buttons 0 to 255, sticks -32768 to 32767, up positive)
// and the rumble output report (each motor 0 to 65535).
struct [[gnu::packed]] GamepadReport {
    uint8_t reportId;
    uint8_t length;
    uint16_t buttons;  // GAMEPAD_...
    uint8_t a;
    uint8_t b;
    uint8_t x;
    uint8_t y;
    uint8_t black;
    uint8_t white;
    uint8_t leftTrigger;
    uint8_t rightTrigger;
    int16_t leftStickX;
    int16_t leftStickY;
    int16_t rightStickX;
    int16_t rightStickY;
};

struct [[gnu::packed]] RumbleReport {
    uint8_t reportId;
    uint8_t length;
    uint16_t leftMotor;
    uint16_t rightMotor;
};

// The DVD remote's input report: the button's code and the milliseconds since the previous press.
struct [[gnu::packed]] RemoteReport {
    uint8_t reportId;
    uint8_t length;
    uint16_t buttonCode;
    uint16_t millisecondsSincePrevious;
};

static_assert(sizeof(GamepadReport) == 20);
static_assert(sizeof(RumbleReport) == 6);
static_assert(sizeof(RemoteReport) == 6);

// GamepadReport::buttons.
inline constexpr uint16_t GAMEPAD_DPAD_UP = 1 << 0;
inline constexpr uint16_t GAMEPAD_DPAD_DOWN = 1 << 1;
inline constexpr uint16_t GAMEPAD_DPAD_LEFT = 1 << 2;
inline constexpr uint16_t GAMEPAD_DPAD_RIGHT = 1 << 3;
inline constexpr uint16_t GAMEPAD_START = 1 << 4;
inline constexpr uint16_t GAMEPAD_BACK = 1 << 5;
inline constexpr uint16_t GAMEPAD_LEFT_THUMB = 1 << 6;
inline constexpr uint16_t GAMEPAD_RIGHT_THUMB = 1 << 7;

// The most devices the driver handles, and the longest report.
inline constexpr size_t MAX_DEVICES = 4;
inline constexpr size_t MAX_REPORT_BYTES = 32;

// Registers the XID driver with the USB host (usb::Start first). Later calls do nothing.
void RegisterDriver();

// Takes the oldest connection event; false when there is none. Up to 8 are kept; more are dropped.
[[nodiscard]] bool NextConnectionEvent(ConnectionEvent *event);

// The connected devices, in the order they came.
[[nodiscard]] Device *FirstDevice();
[[nodiscard]] Device *NextDevice(const Device *device);

// The connected device with uniqueId, or null.
[[nodiscard]] Device *FindDevice(uint32_t uniqueId);

[[nodiscard]] DeviceClass GetClass(const Device *device);
[[nodiscard]] DeviceType GetType(const Device *device);
[[nodiscard]] uint16_t GetVendorId(const Device *device);
[[nodiscard]] uint16_t GetProductId(const Device *device);
[[nodiscard]] uint32_t GetUniqueId(const Device *device);

// The controller port (1 to 4) the device is plugged into, through any hubs; 0 when it cannot be told.
[[nodiscard]] int GetPort(const Device *device);

// A game controller is asked for its input report when it is found, so the first report is there at once and shows
// what the pad holds then (a button held since before the title started); the reports after it come as the pad sends
// them.
//
// Copies the device's newest input report into buffer (size bytes at most) if one came since the last call, and keeps a
// read of the next report running. Returns the report's length, or 0 when no new report came.
[[nodiscard]] size_t TakeReport(Device *device, void *buffer, size_t size);

// Copies the device's newest input report into buffer (size bytes at most) without taking it, so a reader that watches
// a pad (an overlay waiting for a button) leaves the reports to the one that takes them: a later TakeReport still returns
// a report that is new. Keeps a read of the next report running too. Returns the report's length, or 0 before the first
// report came.
[[nodiscard]] size_t PeekReport(Device *device, void *buffer, size_t size);

// Sends an output report.
[[nodiscard]] TransferResult Write(Device *device, const void *report, size_t size);

// Sets a game controller's motors (0 to 65535 each).
[[nodiscard]] TransferResult Rumble(Device *device, uint16_t leftMotor, uint16_t rightMotor);

}  // namespace xodk::input::xid
