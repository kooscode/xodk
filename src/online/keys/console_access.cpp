// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The console behind online/keys/keys.h's ConsoleAccess, from the kernel: the hard-disk key and the hardware flags
// (kernel variables), the serial number and the online key (the EEPROM's factory settings), the running title's
// certificate (the XBE header the kernel maps at 0x10000), and the configuration sectors, read and written raw on
// partition 0 of the hard disk. Console builds only.

#include "online/keys/keys.h"

#include <cstring>
#include "runtime/kernel/kernel.h"
#include <windows.h>

namespace xodk::online::keys {

namespace {

// Bit 1 of the kernel's hardware flags: a development kit.
constexpr ULONG HARDWARE_FLAG_DEVELOPMENT_KIT = 0x00000002;

// Where a certificate that has one holds its environment tag; the certificate's first dword is its own size.
constexpr size_t ENVIRONMENT_TAG_OFFSET = 0x1D4;

// Partition 0, the raw area that holds the configuration sectors, for reading and writing; null when it cannot be
// opened.
HANDLE OpenConfigurationPartition()
{
    ANSI_STRING name;
    RtlInitAnsiString(&name, "\\Device\\Harddisk0\\partition0");
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    HANDLE partition;
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtOpenFile(&partition, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attributes, &ioStatus, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 FILE_SYNCHRONOUS_IO_ALERT);
    return NT_SUCCESS(status) ? partition : nullptr;
}

class KernelConsoleAccess final : public ConsoleAccess {
public:
    ConsoleIdentity ReadIdentity() override;
    TitleIdentity ReadTitleIdentity() override;
    bool ReadSector(uint32_t sectorIndex, std::span<std::byte, SECTOR_BYTES> sector) override;
    bool WriteSector(uint32_t sectorIndex, std::span<const std::byte, SECTOR_BYTES> sector) override;
};

ConsoleIdentity KernelConsoleAccess::ReadIdentity()
{
    ConsoleIdentity identity;
    static_assert(sizeof(XboxHDKey) == KEY_BYTES);
    std::memcpy(identity.hardDiskKey.data(), XboxHDKey, KEY_BYTES);
    identity.developmentKit = (XboxHardwareInfo.Flags & HARDWARE_FLAG_DEVELOPMENT_KIT) != 0;
    ULONG type = 0;
    ULONG length = 0;
    NTSTATUS status = ExQueryNonVolatileSetting(XC_FACTORY_SERIAL_NUMBER, &type, identity.serialNumber.data(), SERIAL_NUMBER_CHARACTERS, &length);
    identity.hasSerialNumber = NT_SUCCESS(status);
    status = ExQueryNonVolatileSetting(XC_FACTORY_ONLINE_KEY, &type, identity.storedOnlineKey.data(), KEY_BYTES, &length);
    identity.hasOnlineKey = NT_SUCCESS(status);
    return identity;
}

TitleIdentity KernelConsoleAccess::ReadTitleIdentity()
{
    const XBE_CERTIFICATE_HEADER *certificate = CURRENT_XBE_HEADER->CertificateHeader;
    TitleIdentity title;
    title.titleId = certificate->TitleID;
    title.titleVersion = certificate->Version;
    title.gameRegion = certificate->GameRegion;
    if (certificate->SizeOfHeader >= ENVIRONMENT_TAG_OFFSET + ENVIRONMENT_TAG_CHARACTERS)
        std::memcpy(title.environmentTag.data(), reinterpret_cast<const char *>(certificate) + ENVIRONMENT_TAG_OFFSET, ENVIRONMENT_TAG_CHARACTERS);
    return title;
}

bool KernelConsoleAccess::ReadSector(uint32_t sectorIndex, std::span<std::byte, SECTOR_BYTES> sector)
{
    if (sectorIndex >= CONFIGURATION_SECTOR_COUNT)
        return false;
    HANDLE partition = OpenConfigurationPartition();
    if (partition == nullptr)
        return false;
    LARGE_INTEGER offset;
    offset.QuadPart = static_cast<LONGLONG>(GetSectorByteOffset(sectorIndex));
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtReadFile(partition, nullptr, nullptr, nullptr, &ioStatus, sector.data(), SECTOR_BYTES, &offset);
    NtClose(partition);
    return NT_SUCCESS(status);
}

bool KernelConsoleAccess::WriteSector(uint32_t sectorIndex, std::span<const std::byte, SECTOR_BYTES> sector)
{
    if (sectorIndex >= CONFIGURATION_SECTOR_COUNT)
        return false;
    HANDLE partition = OpenConfigurationPartition();
    if (partition == nullptr)
        return false;
    // NtWriteFile takes a buffer that is not const: it writes from a copy.
    std::array<std::byte, SECTOR_BYTES> buffer;
    std::memcpy(buffer.data(), sector.data(), SECTOR_BYTES);
    LARGE_INTEGER offset;
    offset.QuadPart = static_cast<LONGLONG>(GetSectorByteOffset(sectorIndex));
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtWriteFile(partition, nullptr, nullptr, nullptr, &ioStatus, buffer.data(), SECTOR_BYTES, &offset);
    NtClose(partition);
    return NT_SUCCESS(status);
}

}  // namespace

ConsoleAccess &GetConsoleAccess()
{
    static KernelConsoleAccess console;
    return console;
}

}  // namespace xodk::online::keys
