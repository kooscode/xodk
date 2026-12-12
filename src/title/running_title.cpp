// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2022-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The running title: its ID and name (the certificate in the XBE header the kernel maps at 0x10000), the path its image
// was loaded from (the kernel's XeImageFileName), its section headers, and the launch data page the title before it left.

#include "title/title_private.h"

#include <cstring>
#include "runtime/kernel/kernel.h"
#include <xodk/title/title.hpp>
#include <windows.h>

namespace xodk::title {

uint32_t GetTitleId()
{
    return CURRENT_XBE_HEADER->CertificateHeader->TitleID;
}

// The certificate's name is zero-padded to its full length.
std::u16string GetTitleName()
{
    const XBE_CERTIFICATE_HEADER *certificate = CURRENT_XBE_HEADER->CertificateHeader;
    std::u16string name;
    for (size_t index = 0; index < TITLE_NAME_CHARACTERS && certificate->TitleName[index] != 0; index++)
        name.push_back(static_cast<char16_t>(certificate->TitleName[index]));
    return name;
}

bool GetImagePath(char *path, size_t size)
{
    size_t length = XeImageFileName->Length;
    if (length + 1 > size)
        return false;
    memcpy(path, XeImageFileName->Buffer, length);
    path[length] = '\0';
    return true;
}

std::optional<Section> FindSection(const char *name)
{
    const XBE_FILE_HEADER *header = CURRENT_XBE_HEADER;
    for (DWORD index = 0; index < header->NumberOfSections; index++) {
        const XBE_SECTION_HEADER *section = &header->PointerToSectionTable[index];
        if (strcmp(name, section->SectionName) == 0)
            return Section{section->SectionName, reinterpret_cast<void *>(section->VirtualAddress), section->VirtualSize};
    }
    return std::nullopt;
}

PLAUNCH_DATA_PAGE GetLaunchPage()
{
    if (LaunchDataPage != nullptr)
        return LaunchDataPage;
    // Started without one (a cold boot or the dashboard): a new, empty page that says so.
    auto *page = static_cast<PLAUNCH_DATA_PAGE>(MmAllocateContiguousMemory(LAUNCH_PAGE_BYTES));
    if (page == nullptr)
        return nullptr;
    memset(page, 0, LAUNCH_PAGE_BYTES);
    page->Header.dwLaunchDataType = LDT_FROM_DASHBOARD;
    // Kept across a quick reboot before the kernel is told of it: the kernel trusts LaunchDataPage through any quick
    // reboot, and one that freed the page while it still pointed there read freed memory (bug check 0x1E).
    MmPersistContiguousMemory(page, LAUNCH_PAGE_BYTES, TRUE);
    LaunchDataPage = page;
    return page;
}

LaunchKind GetLaunchData(const uint8_t **data)
{
    *data = nullptr;
    PLAUNCH_DATA_PAGE page = GetLaunchPage();
    if (page == nullptr)
        return LaunchKind::UNKNOWN;
    *data = page->LaunchData;
    return static_cast<LaunchKind>(page->Header.dwLaunchDataType);
}

void Reboot()
{
    RunExitSteps();
    HalReturnToFirmware(HalRebootRoutine);
    __builtin_unreachable();
}

void QuickReboot()
{
    RunExitSteps();
    HalReturnToFirmware(HalQuickRebootRoutine);
    __builtin_unreachable();
}

void ResetConsole()
{
    // The SMC's power register (0x02): 0x01 resets the console (xboxdevwiki.net, "PIC").
    constexpr UCHAR SMC_WRITE_ADDRESS = 0x20;
    constexpr UCHAR SMC_POWER_REGISTER = 0x02;
    constexpr ULONG SMC_RESET = 0x01;
    RunExitSteps();
    static_cast<void>(HalWriteSMBusValue(SMC_WRITE_ADDRESS, SMC_POWER_REGISTER, FALSE, SMC_RESET));
    for (;;) {
        Sleep(1000);
    }
}

void PowerOff()
{
    // The kernel asks the system management controller to switch the power off and returns; the power goes within
    // moments, so the thread waits for it.
    RunExitSteps();
    HalInitiateShutdown();
    for (;;) {
        Sleep(1000);
    }
}

}  // namespace xodk::title
