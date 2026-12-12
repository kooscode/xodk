// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Disc images as the console's disc, and what is in the drive (<xodk/title/title.hpp>): a request to the kernel's virtual disc device, in the
// layout disc image tools send (four bytes of part count and type, eight counted-string paths of the parts, the link
// name the image takes; 0x4C bytes), with the control codes of NKPatcher's virtual drive.

#include <cstdio>
#include <cstring>
#include <string_view>
#include "runtime/kernel/kernel.h"
#include "title/title_private.h"
#include <xodk/title/title.hpp>

namespace xodk::title {

namespace {

constexpr const char *VIRTUAL_DISC_DEVICE = "\\Device\\CdRom1";
constexpr ULONG MOUNT_CONTROL = 0x1EE7CD01;
constexpr ULONG UNMOUNT_CONTROL = 0x1EE7CD02;
// The image's type in the request: 0 a plain image (XISO or full dump), 'd' a CCI image.
constexpr UCHAR PLAIN_IMAGE = 0;
constexpr UCHAR CCI_IMAGE = 'd';
constexpr int MOST_PARTS = 8;
constexpr size_t PATH_BYTES = 300;
constexpr const char *DISC_TITLE_PATH = "\\Device\\CdRom0\\default.xbe";
// The kernel's answers to opening the disc's default.xbe (CheckDisc), as the NT status codes define them.
constexpr uint32_t NO_MEDIA_IN_DEVICE = 0xC0000013;
constexpr uint32_t NAME_NOT_FOUND = 0xC0000034;
constexpr uint32_t PATH_NOT_FOUND = 0xC000003A;
constexpr uint32_t DEVICE_NOT_READY = 0xC00000A3;
constexpr uint32_t UNRECOGNIZED_VOLUME = 0xC000014F;
constexpr uint32_t IO_DEVICE_ERROR = 0xC0000185;

struct MountRequest {
    UCHAR partCount;
    UCHAR type;
    UCHAR padding[2];
    ANSI_STRING parts[MOST_PARTS];
    ANSI_STRING link;
};
static_assert(sizeof(MountRequest) == 0x4C, "the device's request layout");

// Whether text ends with ending, letters compared without case.
bool EndsWith(std::string_view text, std::string_view ending)
{
    if (text.size() < ending.size())
        return false;
    for (size_t index = 0; index < ending.size(); index++) {
        if ((text[text.size() - ending.size() + index] | 0x20) != (ending[index] | 0x20))
            return false;
    }
    return true;
}

// Sends control (with request, or none) to the virtual disc device.
DiscImageResult SendToDevice(ULONG control, MountRequest *request)
{
    ANSI_STRING name;
    RtlInitAnsiString(&name, VIRTUAL_DISC_DEVICE);
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    HANDLE device;
    IO_STATUS_BLOCK ioStatus;
    if (!NT_SUCCESS(NtOpenFile(&device, GENERIC_READ | SYNCHRONIZE, &attributes, &ioStatus, FILE_SHARE_READ, FILE_SYNCHRONOUS_IO_NONALERT)))
        return DiscImageResult::NO_DEVICE;
    NTSTATUS status = NtDeviceIoControlFile(device, nullptr, nullptr, nullptr, &ioStatus, control, request, request != nullptr ? sizeof(*request) : 0,
                                            nullptr, 0);
    NtClose(device);
    return NT_SUCCESS(status) ? DiscImageResult::SUCCESS : DiscImageResult::FAILED;
}

}  // namespace

const char *DescribeDiscImageResult(DiscImageResult result)
{
    switch (result) {
    case DiscImageResult::SUCCESS:
        return "success";
    case DiscImageResult::INVALID_PATH:
        return "the path names no drive or is too long";
    case DiscImageResult::NOT_FOUND:
        return "no image at the path";
    case DiscImageResult::NO_DEVICE:
        return "this kernel cannot mount disc images (no virtual disc device)";
    case DiscImageResult::FAILED:
        return "the device refused the image";
    }
    return "unknown result";
}

DiscImageResult MountDiscImage(const char *path)
{
    char parts[2][PATH_BYTES];
    if (path == nullptr || !ConvertToKernelPath(path, parts[0], sizeof(parts[0])))
        return DiscImageResult::INVALID_PATH;
    if (!FileExists(parts[0]))
        return DiscImageResult::NOT_FOUND;
    MountRequest request = {};
    request.partCount = 1;
    std::string_view first = parts[0];
    // A split image's first part brings its second ("Game.1.iso" and "Game.2.iso").
    if (EndsWith(first, ".1.iso") || EndsWith(first, ".1.cci")) {
        std::memcpy(parts[1], parts[0], first.size() + 1);
        parts[1][first.size() - 5] = '2';
        if (FileExists(parts[1]))
            request.partCount = 2;
    }
    request.type = EndsWith(first, ".cci") ? CCI_IMAGE : PLAIN_IMAGE;
    for (int part = 0; part < request.partCount; part++)
        RtlInitAnsiString(&request.parts[part], parts[part]);
    RtlInitAnsiString(&request.link, "\\Device\\CdRom0");
    return SendToDevice(MOUNT_CONTROL, &request);
}

DiscImageResult UnmountDiscImage()
{
    return SendToDevice(UNMOUNT_CONTROL, nullptr);
}

const char *DescribeDiscState(DiscState state)
{
    switch (state) {
    case DiscState::TITLE:
        return "title disc";
    case DiscState::DVD_MOVIE:
        return "DVD movie";
    case DiscState::UNKNOWN_DISC:
        return "unknown disc";
    case DiscState::NO_DISC:
        return "no disc";
    case DiscState::NOT_READY:
        return "drive not ready";
    case DiscState::UNREADABLE:
        return "unrecognized disc";
    case DiscState::READ_ERROR:
        return "disc read error";
    }
    return "unknown state";
}

DiscState CheckDisc()
{
    ANSI_STRING path;
    RtlInitAnsiString(&path, DISC_TITLE_PATH);
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    HANDLE file;
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtOpenFile(&file, GENERIC_READ | SYNCHRONIZE, &attributes, &ioStatus, FILE_SHARE_READ,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (NT_SUCCESS(status)) {
        NtClose(file);
        return DiscState::TITLE;
    }
    switch (static_cast<uint32_t>(status)) {
    // A DVD movie mounts only its video part, which has no default.xbe.
    case NAME_NOT_FOUND:
        return DiscState::DVD_MOVIE;
    // An audio CD or a PC disc mounts no volume the kernel knows.
    case PATH_NOT_FOUND:
    case UNRECOGNIZED_VOLUME:
        return DiscState::UNKNOWN_DISC;
    case NO_MEDIA_IN_DEVICE:
        return DiscState::NO_DISC;
    case DEVICE_NOT_READY:
        return DiscState::NOT_READY;
    case IO_DEVICE_ERROR:
        return DiscState::READ_ERROR;
    default:
        return DiscState::UNREADABLE;
    }
}

uint32_t GetTrayChangeCount()
{
    ULONG state = 0;
    ULONG changes = 0;
    if (!NT_SUCCESS(HalReadSMCTrayState(&state, &changes)))
        return 0;
    return changes;
}

}  // namespace xodk::title
