// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The memory unit driver and its API. A memory unit is a USB mass-storage device (interface class 8) that speaks the
// bulk-only transport of the USB Mass Storage Class Bulk-Only Transport specification, revision 1.0: a 31-byte command
// block on the bulk OUT endpoint, the data on bulk IN or OUT, a 13-byte status on bulk IN. As the dashboard's driver
// does, every class-8 interface is taken whatever its subclass, and only READ CAPACITY(10), READ(10) and WRITE(10) are
// sent (no INQUIRY or TEST UNIT READY, which memory units need not answer); a failed command is followed by the
// specification's reset recovery (Bulk-Only Mass Storage Reset, then clearing both endpoints' halts). Transfers run in
// the USB host's DPC; the calls here wait for them on the title's thread.

#include <xodk/console/memory_units.hpp>

#include "console/memory_units/fatx_volume.h"
#include "input/usb/front_port.h"
#include "input/usb/usb_host.h"
#include "runtime/kernel/kernel.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <windows.h>

namespace xodk::console::memory_units {

namespace {

// --- Units

constexpr uint8_t MASS_STORAGE_CLASS = 0x08;
constexpr uint8_t BULK_ONLY_PROTOCOL = 0x50;

// A connected unit: its interface, its bulk endpoints, and what READ CAPACITY gave.
struct Unit {
    IFACE_T *interface;      // null for a free record
    EP_INFO_T *bulkIn;
    EP_INFO_T *bulkOut;
    uint32_t id;             // MemoryUnit::id
    uint32_t sectorCount;    // 0 until READ CAPACITY answered
    uint32_t nextTag;        // the next command block's tag
    FATXVolume::Layout layout; // the FATX layout found on it (sectorsPerCluster 0 until a volume opened)
};

Unit units[MAX_UNITS];
uint32_t lastId = 0;     // the id the last unit got
std::string lastFailure; // LastFailure()
std::string lastNote;    // LastNote()

Unit *FindUnit(uint32_t id)
{
    for (Unit &unit : units) {
        if (unit.interface != nullptr && unit.id == id)
            return &unit;
    }
    return nullptr;
}

// The library's probe: takes class-8 interfaces with a bulk endpoint each way.
int Probe(IFACE_T *interface)
{
    const DESC_IF_T *descriptor = interface->aif->ifd;
    if (descriptor->bInterfaceClass != MASS_STORAGE_CLASS)
        return USBH_ERR_NOT_MATCHED;
    if (descriptor->bInterfaceProtocol != BULK_ONLY_PROTOCOL && descriptor->bInterfaceProtocol != 0)
        return USBH_ERR_NOT_MATCHED;
    EP_INFO_T *bulkIn = usbh_iface_find_ep(interface, 0, EP_ADDR_DIR_IN | EP_ATTR_TT_BULK);
    EP_INFO_T *bulkOut = usbh_iface_find_ep(interface, 0, EP_ADDR_DIR_OUT | EP_ATTR_TT_BULK);
    if (bulkIn == nullptr || bulkOut == nullptr)
        return USBH_ERR_NOT_MATCHED;
    Unit *unit = nullptr;
    for (Unit &candidate : units) {
        if (candidate.interface == nullptr) {
            unit = &candidate;
            break;
        }
    }
    if (unit == nullptr)
        return USBH_ERR_MEMORY_OUT;
    *unit = Unit{interface, bulkIn, bulkOut, ++lastId, 0, 1};
    interface->context = unit;
    return USBH_OK;
}

// The library's disconnection: stops the unit's transfers and frees its record.
void Disconnect(IFACE_T *interface)
{
    auto *unit = static_cast<Unit *>(interface->context);
    for (int endpoint = 0; endpoint < interface->aif->ifd->bNumEndpoints; endpoint++)
        interface->udev->hc_driver->quit_xfer(nullptr, &interface->aif->ep[endpoint]);
    if (unit != nullptr)
        *unit = Unit{};
}

UDEV_DRV_T driver = {Probe, Disconnect, nullptr, nullptr};

// --- Transfers

// How long one transfer may take before it is given up.
constexpr DWORD TRANSFER_TIMEOUT_MS = 5000;
// The most data one command moves: 32 sectors fit the USB host's transfer memory comfortably.
constexpr uint32_t MAX_COMMAND_SECTORS = 32;
// usbh_ctrl_xfer counts in 10 ms ticks.
constexpr uint32_t CONTROL_TIMEOUT_TICKS = 100;

// A transfer's completion: the library has set bIsTransferDone, which the waiting thread watches.
void TransferDone(UTR_T *)
{
    // Nothing more: the caller polls the flag.
}

// Runs one bulk transfer of length bytes through the DMA memory buffer on endpoint and waits for it. A stalled
// endpoint's halt is cleared before returning.
AccessResult BulkTransfer(Unit &unit, EP_INFO_T *endpoint, uint8_t *buffer, uint32_t length, uint32_t *transferred)
{
    *transferred = 0;
    UTR_T *transfer = alloc_utr(unit.interface->udev);
    if (transfer == nullptr)
        return AccessResult::OUT_OF_MEMORY;
    transfer->ep = endpoint;
    transfer->buff = buffer;
    transfer->data_len = length;
    transfer->xfer_len = 0;
    transfer->func = TransferDone;
    if (usbh_bulk_xfer(transfer) != USBH_OK) {
        free_utr(transfer);
        return AccessResult::DEVICE_ERROR;
    }
    DWORD start = GetTickCount();
    while (transfer->bIsTransferDone == 0) {
        if (GetTickCount() - start > TRANSFER_TIMEOUT_MS) {
            usbh_quit_utr(transfer);
            free_utr(transfer);
            return AccessResult::TIMED_OUT;
        }
        Sleep(1);
    }
    int status = transfer->status;
    *transferred = transfer->xfer_len;
    free_utr(transfer);
    if (status == USBH_ERR_STALL) {
        usbh_clear_halt(unit.interface->udev, endpoint->bEndpointAddress);
        return AccessResult::DEVICE_ERROR;
    }
    return status < 0 ? AccessResult::DEVICE_ERROR : AccessResult::SUCCESS;
}

// --- Bulk-only commands

constexpr uint32_t COMMAND_SIGNATURE = 0x43425355; // "USBC"
constexpr uint32_t STATUS_SIGNATURE = 0x53425355;  // "USBS"
constexpr uint8_t DIRECTION_IN = 0x80;
constexpr uint8_t RESET_REQUEST_TYPE = 0x21;       // class request to the interface
constexpr uint8_t BULK_ONLY_RESET = 0xFF;
// The SCSI commands' operation codes: READ CAPACITY(10), READ(10), WRITE(10).
constexpr uint8_t SCSI_READ_CAPACITY = 0x25;
constexpr uint8_t SCSI_READ = 0x28;
constexpr uint8_t SCSI_WRITE = 0x2A;

struct [[gnu::packed]] CommandBlockWrapper {
    uint32_t signature;
    uint32_t tag;
    uint32_t dataLength;
    uint8_t flags;
    uint8_t lun;
    uint8_t commandLength;
    uint8_t command[16];
};

struct [[gnu::packed]] CommandStatusWrapper {
    uint32_t signature;
    uint32_t tag;
    uint32_t residue;
    uint8_t status;
};

static_assert(sizeof(CommandBlockWrapper) == 31);
static_assert(sizeof(CommandStatusWrapper) == 13);

// The specification's reset recovery: the class reset, then both endpoints' halts cleared.
void ResetRecovery(Unit &unit)
{
    uint32_t transferred;
    usbh_ctrl_xfer(unit.interface->udev, RESET_REQUEST_TYPE, BULK_ONLY_RESET, 0, unit.interface->if_num, 0, nullptr, &transferred,
                   CONTROL_TIMEOUT_TICKS);
    usbh_clear_halt(unit.interface->udev, unit.bulkIn->bEndpointAddress);
    usbh_clear_halt(unit.interface->udev, unit.bulkOut->bEndpointAddress);
}

// The first sector a READ(10) or WRITE(10) names.
uint32_t SectorOf(const uint8_t *command)
{
    return (uint32_t{command[2]} << 24) | (uint32_t{command[3]} << 16) | (uint32_t{command[4]} << 8) | command[5];
}

// Sends the command block command (commandLength bytes), moves length bytes of data in or out of data, and reads the
// status. Data goes through DMA memory the library allocates.
AccessResult RunCommand(Unit &unit, const uint8_t *command, uint8_t commandLength, bool dataIn, void *data, uint32_t length)
{
    auto *block = static_cast<uint8_t *>(usbh_alloc_mem(64));
    auto *dataBuffer = length > 0 ? static_cast<uint8_t *>(usbh_alloc_mem(static_cast<int>(length))) : nullptr;
    if (block == nullptr || (length > 0 && dataBuffer == nullptr)) {
        if (block != nullptr)
            usbh_free_mem(block, 64);
        return AccessResult::OUT_OF_MEMORY;
    }
    CommandBlockWrapper wrapper{};
    wrapper.signature = COMMAND_SIGNATURE;
    wrapper.tag = unit.nextTag++;
    wrapper.dataLength = length;
    wrapper.flags = dataIn ? DIRECTION_IN : 0;
    wrapper.commandLength = commandLength;
    memcpy(wrapper.command, command, commandLength);
    memcpy(block, &wrapper, sizeof(wrapper));
    uint32_t transferred;
    AccessResult result = BulkTransfer(unit, unit.bulkOut, block, sizeof(wrapper), &transferred);
    // The data counts only when all of it moved: a failed or short data stage still ends with a status, which is read,
    // but the command fails, so a caller never takes a buffer the unit did not fill for data.
    bool dataComplete = length == 0;
    uint32_t transferredData = 0;
    if (result == AccessResult::SUCCESS && length > 0) {
        if (!dataIn)
            memcpy(dataBuffer, data, length);
        result = BulkTransfer(unit, dataIn ? unit.bulkIn : unit.bulkOut, dataBuffer, length, &transferred);
        transferredData = transferred;
        dataComplete = result == AccessResult::SUCCESS && transferred == length;
        if (result == AccessResult::DEVICE_ERROR)
            result = AccessResult::SUCCESS;
    }
    if (result == AccessResult::SUCCESS) {
        result = BulkTransfer(unit, unit.bulkIn, block, sizeof(CommandStatusWrapper), &transferred);
        // A status endpoint that stalled once is read again (the specification's error handling).
        if (result == AccessResult::DEVICE_ERROR)
            result = BulkTransfer(unit, unit.bulkIn, block, sizeof(CommandStatusWrapper), &transferred);
    }
    if (result == AccessResult::SUCCESS) {
        CommandStatusWrapper status;
        memcpy(&status, block, sizeof(status));
        bool valid = transferred == sizeof(status) && status.signature == STATUS_SIGNATURE && status.tag == wrapper.tag;
        if (!valid || status.status != 0 || status.residue != 0 || !dataComplete) {
            result = AccessResult::DEVICE_ERROR;
            char text[160];
            std::snprintf(text, sizeof(text), "command %02x at sector %lu: data %lu of %lu bytes, status %s %u residue %lu", command[0],
                          static_cast<unsigned long>(SectorOf(command)), static_cast<unsigned long>(dataComplete ? length : transferredData),
                          static_cast<unsigned long>(length), valid ? "valid" : "not valid", status.status, static_cast<unsigned long>(status.residue));
            lastFailure = text;
        } else if (dataIn && length > 0) {
            memcpy(data, dataBuffer, length);
        }
        if (!valid || status.status == 2) // a phase error or a status that makes no sense needs the reset
            ResetRecovery(unit);
    } else if (result != AccessResult::OUT_OF_MEMORY) {
        char text[96];
        std::snprintf(text, sizeof(text), "command %02x at sector %lu: no status (%s)", command[0], static_cast<unsigned long>(SectorOf(command)),
                      DescribeAccessResult(result));
        lastFailure = text;
        ResetRecovery(unit);
    }
    usbh_free_mem(block, 64);
    if (dataBuffer != nullptr)
        usbh_free_mem(dataBuffer, static_cast<int>(length));
    return result;
}

// READ CAPACITY(10): the unit's sector count, kept when it has 512-byte sectors.
AccessResult SendReadCapacity(Unit &unit)
{
    uint8_t command[10] = {SCSI_READ_CAPACITY};
    uint8_t answer[8] = {};
    AccessResult result = RunCommand(unit, command, sizeof(command), true, answer, sizeof(answer));
    if (result != AccessResult::SUCCESS)
        return result;
    uint32_t lastSector = (uint32_t{answer[0]} << 24) | (uint32_t{answer[1]} << 16) | (uint32_t{answer[2]} << 8) | answer[3];
    uint32_t sectorBytes = (uint32_t{answer[4]} << 24) | (uint32_t{answer[5]} << 16) | (uint32_t{answer[6]} << 8) | answer[7];
    if (sectorBytes != SECTOR_BYTES || lastSector == UINT32_MAX)
        return AccessResult::DEVICE_ERROR;
    unit.sectorCount = lastSector + 1;
    return AccessResult::SUCCESS;
}

// READ(10) or WRITE(10) of count sectors (at most MAX_COMMAND_SECTORS) from first.
AccessResult TransferSectors(Unit &unit, bool read, uint32_t first, uint32_t count, void *data)
{
    uint8_t operation = read ? SCSI_READ : SCSI_WRITE;
    uint8_t command[10] = {operation, 0,
                           static_cast<uint8_t>(first >> 24), static_cast<uint8_t>(first >> 16), static_cast<uint8_t>(first >> 8), static_cast<uint8_t>(first),
                           0, static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count), 0};
    return RunCommand(unit, command, sizeof(command), read, data, count * SECTOR_BYTES);
}

// A unit whose size is known: while it is not, READ CAPACITY is sent (a unit may need a moment after it is configured),
// a few times in each call. Null when the unit is gone or did not answer; *result says which.
Unit *ReadyUnit(uint32_t id, AccessResult *result = nullptr)
{
    constexpr int MAX_CAPACITY_TRIES = 5;
    AccessResult last = AccessResult::NOT_CONNECTED;
    Unit *unit = FindUnit(id);
    if (unit != nullptr) {
        last = AccessResult::SUCCESS;
        for (int tries = 0; unit->sectorCount == 0 && tries < MAX_CAPACITY_TRIES; tries++) {
            last = SendReadCapacity(*unit);
            if (last != AccessResult::SUCCESS)
                Sleep(100);
        }
    }
    if (result != nullptr)
        *result = last;
    return unit != nullptr && unit->sectorCount != 0 ? unit : nullptr;
}

// Reads or writes sectors in commands of at most MAX_COMMAND_SECTORS. A command that fails is sent again, a few times.
AccessResult AccessSectors(uint32_t unitId, bool read, uint32_t firstSector, uint32_t sectorCount, uint8_t *buffer)
{
    AccessResult ready;
    Unit *unit = ReadyUnit(unitId, &ready);
    if (unit == nullptr)
        return ready;
    if (firstSector > unit->sectorCount || sectorCount > unit->sectorCount - firstSector)
        return AccessResult::OUT_OF_RANGE;
    while (sectorCount > 0) {
        uint32_t count = std::min(sectorCount, MAX_COMMAND_SECTORS);
        constexpr int MAX_COMMAND_TRIES = 3;
        AccessResult result = AccessResult::DEVICE_ERROR;
        for (int tries = 0; tries < MAX_COMMAND_TRIES && result == AccessResult::DEVICE_ERROR; tries++)
            result = TransferSectors(*unit, read, firstSector, count, buffer);
        if (result != AccessResult::SUCCESS)
            return result;
        firstSector += count;
        sectorCount -= count;
        buffer += count * SECTOR_BYTES;
    }
    return AccessResult::SUCCESS;
}

// --- FATX

// FATXVolume's sector reader over a unit; context holds the unit's id.
bool ReadUnitSectors(void *context, uint32_t firstSector, uint32_t sectorCount, void *buffer)
{
    uint32_t unitId = *static_cast<uint32_t *>(context);
    return AccessSectors(unitId, true, firstSector, sectorCount, static_cast<uint8_t *>(buffer)) == AccessResult::SUCCESS;
}

// Opens the unit's FATX volume with the layout found the last time, when there was one, and keeps the layout found;
// LastNote() says when it was not the usual one. unitId must outlive the volume's use (its reader reads through it).
bool OpenVolume(Unit &unit, uint32_t &unitId, FATXVolume *volume)
{
    lastNote.clear();
    if (!volume->Open(ReadUnitSectors, &unitId, unit.sectorCount, unit.layout.sectorsPerCluster != 0 ? &unit.layout : nullptr))
        return false;
    unit.layout = volume->GetLayout();
    lastNote = unit.layout.note;
    return true;
}

// Adds to LastNote() the folder slots the volume's last call skipped.
void NoteSkippedEntries(const FATXVolume &volume)
{
    if (volume.SkippedEntries() == 0)
        return;
    char text[120];
    std::snprintf(text, sizeof(text), "%lu folder slots hold no FATX entry (left by an earlier use) and are not shown",
                  static_cast<unsigned long>(volume.SkippedEntries()));
    lastNote += lastNote.empty() ? text : std::string("; ") + text;
}

}  // namespace

// --- The API

const char *DescribeAccessResult(AccessResult result)
{
    switch (result) {
    case AccessResult::SUCCESS:
        return "done";
    case AccessResult::NOT_CONNECTED:
        return "the memory unit is not connected";
    case AccessResult::OUT_OF_RANGE:
        return "past the end of the memory unit";
    case AccessResult::DEVICE_ERROR:
        return "the memory unit reported an error";
    case AccessResult::TIMED_OUT:
        return "the memory unit did not answer";
    case AccessResult::OUT_OF_MEMORY:
        return "out of USB memory";
    }
    return "unknown result";
}

const char *DescribeReadFileResult(ReadFileResult result)
{
    switch (result) {
    case ReadFileResult::SUCCESS:
        return "done";
    case ReadFileResult::NOT_FOUND:
        return "no such file";
    case ReadFileResult::IS_A_FOLDER:
        return "that is a folder";
    case ReadFileResult::TOO_LARGE:
        return "the file is too large";
    case ReadFileResult::NOT_FATX:
        return "the memory unit is not formatted";
    case ReadFileResult::FAILED:
        return "the memory unit could not be read";
    }
    return "unknown result";
}

void Start()
{
    usbh_register_driver(&driver);
}

std::vector<MemoryUnit> ListMemoryUnits()
{
    std::vector<MemoryUnit> list;
    for (Unit &unit : units) {
        if (unit.interface == nullptr)
            continue;
        UDEV_T *device = unit.interface->udev;
        MemoryUnit entry{};
        entry.id = unit.id;
        entry.port = input::usb::GetFrontPort(device);
        // A unit one hub below the device in the front port is in a controller's slot: the controller's hub has the
        // slots on its ports 2 and 3.
        UDEV_T *frontDevice = input::usb::GetFrontPortDevice(device);
        if (frontDevice != nullptr && frontDevice != device && input::usb::GetParentDevice(device) == frontDevice)
            entry.slot = device->port_num == 2 ? 'A' : device->port_num == 3 ? 'B' : 0;
        entry.sectorCount = unit.sectorCount;
        entry.vendorId = device->descriptor.idVendor;
        entry.productId = device->descriptor.idProduct;
        list.push_back(entry);
    }
    std::sort(list.begin(), list.end(), [](const MemoryUnit &a, const MemoryUnit &b) {
        return a.id < b.id;
    });
    return list;
}

AccessResult ReadCapacity(uint32_t unitId, uint32_t *sectorCount)
{
    AccessResult result;
    Unit *unit = ReadyUnit(unitId, &result);
    *sectorCount = unit != nullptr ? unit->sectorCount : 0;
    return result;
}

AccessResult ReadSectors(uint32_t unitId, uint32_t firstSector, uint32_t sectorCount, void *buffer)
{
    return AccessSectors(unitId, true, firstSector, sectorCount, static_cast<uint8_t *>(buffer));
}

AccessResult WriteSectors(uint32_t unitId, uint32_t firstSector, uint32_t sectorCount, const void *buffer)
{
    // Memory units are flash: a write erases every erase block it touches, and the sectors of a block that the command does
    // not carry read back erased (0xFF); Microsoft's 8 MB unit erases 8 KiB blocks (measured on a 1.6). So every command
    // writes a whole group of MAX_COMMAND_SECTORS aligned to its size (16 KiB, a memory unit's FATX cluster), with the
    // group's sectors the caller does not write read from the unit first.
    AccessResult ready;
    Unit *unit = ReadyUnit(unitId, &ready);
    if (unit == nullptr)
        return ready;
    if (firstSector > unit->sectorCount || sectorCount > unit->sectorCount - firstSector)
        return AccessResult::OUT_OF_RANGE;
    uint32_t unitSectors = unit->sectorCount;
    // The data is only read: it is copied into DMA memory before it is sent.
    uint8_t *source = static_cast<uint8_t *>(const_cast<void *>(buffer));
    std::vector<uint8_t> group;
    while (sectorCount > 0) {
        uint32_t groupFirst = firstSector - firstSector % MAX_COMMAND_SECTORS;
        uint32_t groupCount = std::min(MAX_COMMAND_SECTORS, unitSectors - groupFirst);
        uint32_t offset = firstSector - groupFirst;
        uint32_t count = std::min(sectorCount, groupCount - offset);
        AccessResult result = AccessResult::SUCCESS;
        if (offset == 0 && count == groupCount) {
            result = AccessSectors(unitId, false, groupFirst, groupCount, source);
        } else {
            group.resize(groupCount * SECTOR_BYTES);
            result = AccessSectors(unitId, true, groupFirst, groupCount, group.data());
            if (result == AccessResult::SUCCESS) {
                std::memcpy(group.data() + offset * SECTOR_BYTES, source, count * SECTOR_BYTES);
                result = AccessSectors(unitId, false, groupFirst, groupCount, group.data());
            }
        }
        if (result != AccessResult::SUCCESS)
            return result;
        firstSector += count;
        sectorCount -= count;
        source += count * SECTOR_BYTES;
    }
    return AccessResult::SUCCESS;
}

storage::ListResult ListDirectory(uint32_t unitId, const char *path, std::vector<storage::DirectoryEntry> *entries)
{
    entries->clear();
    Unit *unit = ReadyUnit(unitId);
    if (unit == nullptr)
        return storage::ListResult::NOT_FOUND;
    lastFailure.clear();
    FATXVolume volume;
    storage::ListResult result = OpenVolume(*unit, unitId, &volume) ? volume.ListDirectory(path, entries) : storage::ListResult::FAILED;
    NoteSkippedEntries(volume);
    if (result != storage::ListResult::SUCCESS && lastFailure.empty())
        lastFailure = volume.Problem();
    return result;
}

ReadFileResult ReadFile(uint32_t unitId, const char *path, size_t maxBytes, std::vector<uint8_t> *contents, size_t *fileSize)
{
    contents->clear();
    Unit *unit = ReadyUnit(unitId);
    if (unit == nullptr)
        return ReadFileResult::NOT_FOUND;
    lastFailure.clear();
    FATXVolume volume;
    ReadFileResult result = OpenVolume(*unit, unitId, &volume) ? volume.ReadFile(path, maxBytes, contents, fileSize) : ReadFileResult::NOT_FATX;
    NoteSkippedEntries(volume);
    if (result != ReadFileResult::SUCCESS && lastFailure.empty())
        lastFailure = volume.Problem();
    return result;
}

const char *LastFailure()
{
    return lastFailure.c_str();
}

const char *LastNote()
{
    return lastNote.c_str();
}

bool IsLayoutFoundBySearch(uint32_t unitId)
{
    Unit *unit = FindUnit(unitId);
    return unit != nullptr && unit->layout.foundBySearch;
}

}  // namespace xodk::console::memory_units
