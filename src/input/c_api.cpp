// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The input area's C API (include/xodk/input/*.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md section 8). The C structures and enums carry the C++ ones' layouts and values, checked
// here; a C xodk_xid_device is the C++ xid::Device.

#include <cstddef>
#include <xodk/input/gamepad.h>
#include <xodk/input/gamepad.hpp>
#include <xodk/input/usb.h>
#include <xodk/input/usb.hpp>
#include <xodk/input/xid.h>
#include <xodk/input/xid.hpp>

using namespace xodk::input;

static_assert(sizeof(xodk_usb_device_event) == sizeof(usb::DeviceEvent));
static_assert(offsetof(xodk_usb_device_event, product_id) == offsetof(usb::DeviceEvent, productId));
static_assert(offsetof(xodk_usb_device_event, connected) == offsetof(usb::DeviceEvent, connected));
static_assert(XODK_USB_DEFAULT_HUB_POLL_INTERVAL_MS == usb::DEFAULT_HUB_POLL_INTERVAL_MS);
static_assert(sizeof(xodk_xid_connection_event) == sizeof(xid::ConnectionEvent));
static_assert(offsetof(xodk_xid_connection_event, device_class) == offsetof(xid::ConnectionEvent, deviceClass));
static_assert(offsetof(xodk_xid_connection_event, connected) == offsetof(xid::ConnectionEvent, connected));
static_assert(sizeof(xodk_xid_gamepad_report) == sizeof(xid::GamepadReport));
static_assert(XODK_XID_MAX_DEVICES == xid::MAX_DEVICES && XODK_XID_MAX_REPORT_BYTES == xid::MAX_REPORT_BYTES);
static_assert(XODK_XID_GAMEPAD_RIGHT_THUMB == xid::GAMEPAD_RIGHT_THUMB && XODK_XID_GAMEPAD_DPAD_UP == xid::GAMEPAD_DPAD_UP);
static_assert(XODK_XID_CLASS_STEEL_BATTALION == static_cast<int>(xid::DeviceClass::STEEL_BATTALION));
static_assert(XODK_XID_TYPE_STEEL_BATTALION == static_cast<int>(xid::DeviceType::STEEL_BATTALION));
static_assert(XODK_XID_TYPE_CONTROLLER_S == static_cast<int>(xid::DeviceType::CONTROLLER_S));
static_assert(XODK_XID_TRANSFER_FAILED == static_cast<int>(xid::TransferResult::FAILED));

namespace {

xid::Device *DeviceOf(xodk_xid_device *device)
{
    return reinterpret_cast<xid::Device *>(device);
}

const xid::Device *DeviceOf(const xodk_xid_device *device)
{
    return reinterpret_cast<const xid::Device *>(device);
}

xodk_xid_device *HandleOf(xid::Device *device)
{
    return reinterpret_cast<xodk_xid_device *>(device);
}

}  // namespace

// --- USB host

extern "C" void xodk_usb_start(void)
{
    usb::Start();
}

extern "C" void xodk_usb_stop(void)
{
    usb::Stop();
}

extern "C" bool xodk_usb_poll_hubs(void)
{
    return usb::PollHubs();
}

extern "C" bool xodk_usb_next_device_event(xodk_usb_device_event *event)
{
    return usb::NextDeviceEvent(reinterpret_cast<usb::DeviceEvent *>(event));
}

extern "C" void xodk_usb_set_hub_poll_interval(uint32_t milliseconds)
{
    usb::SetHubPollInterval(milliseconds);
}

extern "C" uint32_t xodk_usb_get_hub_poll_interval(void)
{
    return usb::GetHubPollInterval();
}

// --- XID

extern "C" const char *xodk_xid_describe_transfer_result(xodk_xid_transfer_result result)
{
    return xid::DescribeTransferResult(static_cast<xid::TransferResult>(result));
}

extern "C" void xodk_xid_register_driver(void)
{
    xid::RegisterDriver();
}

extern "C" bool xodk_xid_next_connection_event(xodk_xid_connection_event *event)
{
    return xid::NextConnectionEvent(reinterpret_cast<xid::ConnectionEvent *>(event));
}

extern "C" xodk_xid_device *xodk_xid_first_device(void)
{
    return HandleOf(xid::FirstDevice());
}

extern "C" xodk_xid_device *xodk_xid_next_device(const xodk_xid_device *device)
{
    return HandleOf(xid::NextDevice(DeviceOf(device)));
}

extern "C" xodk_xid_device *xodk_xid_find_device(uint32_t unique_id)
{
    return HandleOf(xid::FindDevice(unique_id));
}

extern "C" xodk_xid_device_class xodk_xid_get_class(const xodk_xid_device *device)
{
    return static_cast<xodk_xid_device_class>(xid::GetClass(DeviceOf(device)));
}

extern "C" xodk_xid_device_type xodk_xid_get_type(const xodk_xid_device *device)
{
    return static_cast<xodk_xid_device_type>(xid::GetType(DeviceOf(device)));
}

extern "C" uint16_t xodk_xid_get_vendor_id(const xodk_xid_device *device)
{
    return xid::GetVendorId(DeviceOf(device));
}

extern "C" uint16_t xodk_xid_get_product_id(const xodk_xid_device *device)
{
    return xid::GetProductId(DeviceOf(device));
}

extern "C" uint32_t xodk_xid_get_unique_id(const xodk_xid_device *device)
{
    return xid::GetUniqueId(DeviceOf(device));
}

extern "C" int xodk_xid_get_port(const xodk_xid_device *device)
{
    return xid::GetPort(DeviceOf(device));
}

extern "C" size_t xodk_xid_take_report(xodk_xid_device *device, void *buffer, size_t size)
{
    return xid::TakeReport(DeviceOf(device), buffer, size);
}

extern "C" size_t xodk_xid_peek_report(xodk_xid_device *device, void *buffer, size_t size)
{
    return xid::PeekReport(DeviceOf(device), buffer, size);
}

extern "C" xodk_xid_transfer_result xodk_xid_write(xodk_xid_device *device, const void *report, size_t size)
{
    return static_cast<xodk_xid_transfer_result>(xid::Write(DeviceOf(device), report, size));
}

extern "C" xodk_xid_transfer_result xodk_xid_rumble(xodk_xid_device *device, uint16_t left_motor, uint16_t right_motor)
{
    return static_cast<xodk_xid_transfer_result>(xid::Rumble(DeviceOf(device), left_motor, right_motor));
}

// --- Gamepad button events

static_assert(XODK_GAMEPAD_LEFT_STICK_RIGHT == static_cast<int>(gamepad::Button::LEFT_STICK_RIGHT));
static_assert(XODK_GAMEPAD_START == static_cast<int>(gamepad::Button::START));

extern "C" void xodk_gamepad_start(void)
{
    gamepad::Start();
}

extern "C" void xodk_gamepad_start_without_waiting(void)
{
    gamepad::Start(false);
}

extern "C" xodk_gamepad_button_kind xodk_gamepad_get_button_kind(xodk_gamepad_button button)
{
    return static_cast<xodk_gamepad_button_kind>(gamepad::GetButtonKind(static_cast<gamepad::Button>(button)));
}

extern "C" void xodk_gamepad_stop(void)
{
    gamepad::Stop();
}

extern "C" bool xodk_gamepad_next_button_event(xodk_gamepad_button_event *event)
{
    gamepad::ButtonEvent next{};
    if (!gamepad::NextButtonEvent(&next))
        return false;
    *event = xodk_gamepad_button_event{static_cast<xodk_gamepad_button>(next.button), next.pressed, next.port, next.repeat};
    return true;
}

extern "C" const char *xodk_gamepad_describe_button(xodk_gamepad_button button)
{
    return gamepad::DescribeButton(static_cast<gamepad::Button>(button));
}

extern "C" uint32_t xodk_gamepad_get_held_buttons(void)
{
    return gamepad::GetHeldButtons();
}

extern "C" uint32_t xodk_gamepad_get_held_buttons_on_port(int port)
{
    return gamepad::GetHeldButtons(port);
}

extern "C" bool xodk_gamepad_is_held(xodk_gamepad_button button)
{
    return gamepad::IsHeld(static_cast<gamepad::Button>(button));
}

extern "C" bool xodk_gamepad_is_held_on_port(xodk_gamepad_button button, int port)
{
    return gamepad::IsHeld(static_cast<gamepad::Button>(button), port);
}

extern "C" int xodk_gamepad_count_controllers(void)
{
    return gamepad::CountControllers();
}

extern "C" void xodk_gamepad_set_repeat(int delay_milliseconds, int interval_milliseconds)
{
    gamepad::SetRepeat(delay_milliseconds, interval_milliseconds);
}
