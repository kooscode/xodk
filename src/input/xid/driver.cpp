// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2020-2025 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The XID class driver (https://xboxdevwiki.net/Xbox_Input_Devices): it claims interfaces of class 0x58, subclass 0x42,
// reads their XID descriptor, and keeps the devices in a list. Input reports are interrupt-in transfers: one read runs
// at a time per device, its completion (in the USB DPC) keeps the report, and TakeReport (or PeekReport, which leaves
// the report new) starts the next. Output reports are interrupt-out transfers, a few queued per device.

#include "input/event_queue.h"
#include "input/usb/front_port.h"
#include "input/xid/device.h"

#include <algorithm>
#include <cstring>
#include <xodk/input/xid.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::input::xid {

namespace {

constexpr uint8_t XID_INTERFACE_CLASS = 0x58;
constexpr uint8_t XID_INTERFACE_SUBCLASS = 0x42;
constexpr uint8_t GET_DESCRIPTOR_REQUEST_TYPE = 0xC1;
constexpr uint8_t GET_DESCRIPTOR_REQUEST = 0x06;
constexpr uint16_t XID_DESCRIPTOR_VALUE = 0x4200;
// The class request for the device's input report as it is now (xboxdevwiki.net, "Xbox Input Devices": GET_REPORT).
constexpr uint8_t GET_REPORT_REQUEST_TYPE = 0xA1;
constexpr uint8_t GET_REPORT_REQUEST = 0x01;
constexpr uint16_t INPUT_REPORT_VALUE = 0x0100;
constexpr uint32_t CONTROL_TIMEOUT_TICKS = 100;
// The library's endpoint attributes: an interrupt endpoint.
constexpr uint8_t INTERRUPT_ENDPOINT = EP_ATTR_TT_INT;
constexpr size_t CONNECTION_EVENT_CAPACITY = 8;

Device devices[MAX_DEVICES];
Device *deviceList = nullptr;
bool registered = false;
EventQueue<ConnectionEvent, CONNECTION_EVENT_CAPACITY> connectionEvents;

DeviceClass ClassOf(const Device &device)
{
    switch (device.descriptor.type) {
    case static_cast<uint8_t>(DeviceClass::GAME_CONTROLLER):
        return DeviceClass::GAME_CONTROLLER;
    case static_cast<uint8_t>(DeviceClass::DVD_REMOTE):
        return DeviceClass::DVD_REMOTE;
    case static_cast<uint8_t>(DeviceClass::STEEL_BATTALION):
        return DeviceClass::STEEL_BATTALION;
    default:
        return DeviceClass::UNKNOWN;
    }
}

// A free device record, cleared and appended to the list; null when all are in use.
Device *AllocateDevice()
{
    Device *device = nullptr;
    for (Device &candidate : devices) {
        if (candidate.interface == nullptr) {
            device = &candidate;
            break;
        }
    }
    if (device == nullptr)
        return nullptr;
    memset(device, 0, sizeof(*device));
    device->uniqueId = get_ticks();
    if (deviceList == nullptr) {
        deviceList = device;
        return device;
    }
    Device *last = deviceList;
    while (last->next != nullptr)
        last = last->next;
    last->next = device;
    return device;
}

void FreeDevice(Device *device)
{
    if (deviceList == device) {
        deviceList = device->next;
    } else {
        for (Device *previous = deviceList; previous != nullptr; previous = previous->next) {
            if (previous->next == device) {
                previous->next = device->next;
                break;
            }
        }
    }
    memset(device, 0, sizeof(*device));
}

void FreeTransfer(UTR_T *transfer)
{
    usbh_free_mem(transfer->buff, transfer->ep->wMaxPacketSize);
    free_utr(transfer);
}

// Asks a game controller for its input report as it is now, so what it holds is known before its first interrupt
// report (a pad sends those when something changes: a button held since before the title started would not show). A
// device that does not answer keeps no report until its first interrupt report. Sent only to an interface this driver
// claimed (class 0x58): a pad of another protocol must never get XID requests (a wired Xbox One pad sent one on a
// console stopped answering until it was plugged in again).
void RequestFirstReport(Device *device, IFACE_T *interface)
{
    auto *report = static_cast<uint8_t *>(usbh_alloc_mem(MAX_REPORT_BYTES));
    if (report == nullptr)
        return;
    uint32_t transferred = 0;
    int32_t result = usbh_ctrl_xfer(interface->udev, GET_REPORT_REQUEST_TYPE, GET_REPORT_REQUEST, INPUT_REPORT_VALUE, interface->if_num,
                                    sizeof(GamepadReport), report, &transferred, CONTROL_TIMEOUT_TICKS);
    if (result == USBH_OK && transferred >= sizeof(GamepadReport)) {
        memcpy(device->report, report, sizeof(GamepadReport));
        device->reportLength = sizeof(GamepadReport);
        device->newReport = true;
    }
    usbh_free_mem(report, MAX_REPORT_BYTES);
}

// The library's probe: claims XID interfaces.
int Probe(IFACE_T *interface)
{
    const DESC_IF_T *descriptor = interface->aif->ifd;
    if (descriptor->bInterfaceClass != XID_INTERFACE_CLASS || descriptor->bInterfaceSubClass != XID_INTERFACE_SUBCLASS)
        return USBH_ERR_NOT_MATCHED;
    Device *device = AllocateDevice();
    if (device == nullptr)
        return USBH_ERR_MEMORY_OUT;

    // The descriptor goes through DMA memory.
    auto *xidDescriptor = static_cast<Descriptor *>(usbh_alloc_mem(sizeof(Descriptor)));
    uint32_t transferred;
    int32_t result = usbh_ctrl_xfer(interface->udev, GET_DESCRIPTOR_REQUEST_TYPE, GET_DESCRIPTOR_REQUEST, XID_DESCRIPTOR_VALUE, interface->if_num,
                                    sizeof(Descriptor), reinterpret_cast<uint8_t *>(xidDescriptor), &transferred, CONTROL_TIMEOUT_TICKS);
    if (result != USBH_OK) {
        // A device without an XID descriptor (some third-party ones) is left to other drivers.
        usbh_free_mem(xidDescriptor, sizeof(Descriptor));
        FreeDevice(device);
        return USBH_ERR_NOT_MATCHED;
    }
    memcpy(&device->descriptor, xidDescriptor, sizeof(Descriptor));
    usbh_free_mem(xidDescriptor, sizeof(Descriptor));
    device->interface = interface;
    device->vendorId = interface->udev->descriptor.idVendor;
    device->productId = interface->udev->descriptor.idProduct;
    interface->context = device;
    if (ClassOf(*device) == DeviceClass::GAME_CONTROLLER)
        RequestFirstReport(device, interface);
    connectionEvents.Push(ConnectionEvent{device->uniqueId, ClassOf(*device), true});
    return USBH_OK;
}

// The library's disconnection: stops the device's transfers and frees it.
void Disconnect(IFACE_T *interface)
{
    auto *device = static_cast<Device *>(interface->context);
    for (int endpoint = 0; endpoint < interface->aif->ifd->bNumEndpoints; endpoint++)
        interface->udev->hc_driver->quit_xfer(nullptr, &interface->aif->ep[endpoint]);
    for (UTR_T *transfer : device->transfers) {
        if (transfer == nullptr)
            continue;
        usbh_quit_utr(transfer);
        FreeTransfer(transfer);
    }
    connectionEvents.Push(ConnectionEvent{device->uniqueId, ClassOf(*device), false});
    FreeDevice(device);
}

UDEV_DRV_T driver = {Probe, Disconnect, nullptr, nullptr};

// A read's completion (in the USB DPC): keeps the report.
void ReadCompleted(UTR_T *transfer)
{
    auto *device = static_cast<Device *>(transfer->context);
    if (device == nullptr)
        return;
    device->readRunning = false;
    if (transfer->status < 0 || transfer->xfer_len == 0)
        return;
    uint32_t length = std::min<uint32_t>(transfer->xfer_len, MAX_REPORT_BYTES);
    memcpy(device->report, transfer->buff, length);
    device->reportLength = length;
    device->newReport = true;
}

TransferResult ResultOf(int32_t libraryResult)
{
    switch (libraryResult) {
    case USBH_OK:
        return TransferResult::SUCCESS;
    case HID_RET_XFER_IS_RUNNING:
        return TransferResult::BUSY;
    case USBH_ERR_DISCONNECTED:
        return TransferResult::DISCONNECTED;
    case USBH_ERR_EP_NOT_FOUND:
        return TransferResult::NO_ENDPOINT;
    case USBH_ERR_MEMORY_OUT:
        return TransferResult::OUT_OF_MEMORY;
    case USBH_ERR_NOT_SUPPORTED:
        return TransferResult::NOT_SUPPORTED;
    default:
        return TransferResult::FAILED;
    }
}

// Queues an interrupt transfer on the device's first interrupt endpoint in direction: a read (completion called with
// the report), or a write of size bytes of data. Finished transfers on the endpoint are freed first; a second read on
// an endpoint whose read still runs is refused.
int32_t QueueInterruptTransfer(Device *device, uint8_t direction, const void *data, size_t size, void (*completion)(UTR_T *))
{
    IFACE_T *interface = device->interface;
    if (interface == nullptr || interface->udev == nullptr)
        return USBH_ERR_DISCONNECTED;
    EP_INFO_T *endpoint = usbh_iface_find_ep(interface, 0, direction | INTERRUPT_ENDPOINT);
    if (endpoint == nullptr)
        return USBH_ERR_EP_NOT_FOUND;

    for (UTR_T *&transfer : device->transfers) {
        if (transfer == nullptr || transfer->ep == nullptr || transfer->ep->bEndpointAddress != endpoint->bEndpointAddress)
            continue;
        if (direction == EP_ADDR_DIR_IN && transfer->bIsTransferDone == 0)
            return HID_RET_XFER_IS_RUNNING;
        if (transfer->bIsTransferDone) {
            FreeTransfer(transfer);
            transfer = nullptr;
        }
    }
    UTR_T **slot = nullptr;
    for (UTR_T *&transfer : device->transfers) {
        if (transfer == nullptr) {
            slot = &transfer;
            break;
        }
    }
    if (slot == nullptr)
        return USBH_ERR_MEMORY_OUT;

    UTR_T *transfer = alloc_utr(interface->udev);
    if (transfer == nullptr)
        return USBH_ERR_MEMORY_OUT;
    transfer->context = device;
    transfer->ep = endpoint;
    bool shortWrite = direction == EP_ADDR_DIR_OUT && size < endpoint->wMaxPacketSize;
    transfer->data_len = shortWrite ? static_cast<uint32_t>(size) : endpoint->wMaxPacketSize;
    transfer->xfer_len = 0;
    transfer->func = completion;
    transfer->buff = static_cast<uint8_t *>(usbh_alloc_mem(endpoint->wMaxPacketSize));
    if (transfer->buff == nullptr) {
        free_utr(transfer);
        return USBH_ERR_MEMORY_OUT;
    }
    if (direction == EP_ADDR_DIR_OUT)
        memcpy(transfer->buff, data, transfer->data_len);
    int32_t result = usbh_int_xfer(transfer);
    if (result != USBH_OK) {
        FreeTransfer(transfer);
        return result;
    }
    *slot = transfer;
    return USBH_OK;
}

}  // namespace

const char *DescribeTransferResult(TransferResult result)
{
    switch (result) {
    case TransferResult::SUCCESS:
        return "done";
    case TransferResult::BUSY:
        return "a transfer is still running, or the queue is full";
    case TransferResult::DISCONNECTED:
        return "the device is gone";
    case TransferResult::NO_ENDPOINT:
        return "the device has no such endpoint";
    case TransferResult::OUT_OF_MEMORY:
        return "out of USB memory";
    case TransferResult::NOT_SUPPORTED:
        return "the device does not take this report";
    case TransferResult::FAILED:
        return "the transfer failed";
    }
    return "unknown result";
}

void RegisterDriver()
{
    if (registered)
        return;
    usbh_register_driver(&driver);
    registered = true;
}

bool NextConnectionEvent(ConnectionEvent *event)
{
    return connectionEvents.Pop(event);
}

Device *FirstDevice()
{
    return deviceList;
}

Device *NextDevice(const Device *device)
{
    return device->next;
}

Device *FindDevice(uint32_t uniqueId)
{
    for (Device *device = deviceList; device != nullptr; device = device->next) {
        if (device->uniqueId == uniqueId)
            return device;
    }
    return nullptr;
}

DeviceClass GetClass(const Device *device)
{
    return ClassOf(*device);
}

DeviceType GetType(const Device *device)
{
    if (device->descriptor.length == 0)
        return DeviceType::UNKNOWN;
    auto kind = static_cast<uint16_t>((device->descriptor.type << 8) | device->descriptor.subType);
    switch (static_cast<DeviceType>(kind)) {
    case DeviceType::DUKE:
    case DeviceType::CONTROLLER_S:
    case DeviceType::WHEEL:
    case DeviceType::ARCADE_STICK:
    case DeviceType::DVD_REMOTE:
    case DeviceType::STEEL_BATTALION:
        return static_cast<DeviceType>(kind);
    default:
        return DeviceType::UNKNOWN;
    }
}

uint16_t GetVendorId(const Device *device)
{
    return device->vendorId;
}

uint16_t GetProductId(const Device *device)
{
    return device->productId;
}

uint32_t GetUniqueId(const Device *device)
{
    return device->uniqueId;
}

int GetPort(const Device *device)
{
    if (device == nullptr || device->interface == nullptr)
        return 0;
    return usb::GetFrontPort(device->interface->udev);
}

size_t TakeReport(Device *device, void *buffer, size_t size)
{
    size_t length = 0;
    bool startRead = false;
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    if (device->newReport) {
        length = std::min<size_t>(device->reportLength, size);
        memcpy(buffer, device->report, length);
        device->newReport = false;
    }
    if (!device->readRunning) {
        device->readRunning = true;
        startRead = true;
    }
    KfLowerIrql(previous);
    if (startRead && QueueInterruptTransfer(device, EP_ADDR_DIR_IN, nullptr, 0, ReadCompleted) != USBH_OK)
        device->readRunning = false;
    return length;
}

size_t PeekReport(Device *device, void *buffer, size_t size)
{
    bool startRead = false;
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    size_t length = std::min<size_t>(device->reportLength, size);
    memcpy(buffer, device->report, length);
    if (!device->readRunning) {
        device->readRunning = true;
        startRead = true;
    }
    KfLowerIrql(previous);
    if (startRead && QueueInterruptTransfer(device, EP_ADDR_DIR_IN, nullptr, 0, ReadCompleted) != USBH_OK)
        device->readRunning = false;
    return length;
}

TransferResult Write(Device *device, const void *report, size_t size)
{
    return ResultOf(QueueInterruptTransfer(device, EP_ADDR_DIR_OUT, report, size, nullptr));
}

TransferResult Rumble(Device *device, uint16_t leftMotor, uint16_t rightMotor)
{
    if (ClassOf(*device) != DeviceClass::GAME_CONTROLLER)
        return TransferResult::NOT_SUPPORTED;
    RumbleReport report = {0, sizeof(RumbleReport), leftMotor, rightMotor};
    return Write(device, &report, sizeof(report));
}

}  // namespace xodk::input::xid
