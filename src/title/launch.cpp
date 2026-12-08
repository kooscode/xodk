// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2004 Craig Edwards
// SPDX-FileCopyrightText: 2006 Richard Osborne
// SPDX-FileCopyrightText: 2017-2020 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2019 Jannik Vogel
// SPDX-FileCopyrightText: 2022-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// Starting another title or the dashboard: the launch data page is filled in (what to start, the data to hand it) and
// kept across a quick reboot, which the kernel ends by loading the title the page names. The kernel wants the path as
// "<device folder>;<file>"; titles give drive paths, which are converted here.

#include "title/title_private.h"

#include <cctype>
#include <cstring>
#include "runtime/kernel/kernel.h"
#include <xodk/title/title.hpp>
#include <windows.h>

namespace xodk::title {

namespace {

// The ID a launch page carries for a disc started as the drive starts one: no launching title's (LaunchDisc).
constexpr DWORD NO_LAUNCHING_TITLE = 0xFFFF0002;

// The dashboard with the online pages, which the dashboard pages from NETWORK on are in when it is installed.
constexpr const char *ONLINE_DASHBOARD_PATH = "\\Device\\Harddisk0\\Partition2\\XODash\\xonlinedash.xbe";

// The device folder of each drive letter a title path can start with.
struct DriveFolder {
    char letter;
    const char *folder;
};

constexpr DriveFolder DRIVE_FOLDERS[] = {
    {'C', "\\Device\\Harddisk0\\Partition2\\"},
    {'D', "\\??\\D:\\"},
    {'E', "\\Device\\Harddisk0\\Partition1\\"},
    {'F', "\\Device\\Harddisk0\\Partition6\\"},
    {'G', "\\Device\\Harddisk0\\Partition7\\"},
    {'X', "\\Device\\Harddisk0\\Partition3\\"},
    {'Y', "\\Device\\Harddisk0\\Partition4\\"},
    {'Z', "\\Device\\Harddisk0\\Partition5\\"},
};

// The device folder of driveLetter, or null for a letter with none.
const char *FolderOfDrive(char driveLetter)
{
    char upper = static_cast<char>(toupper(static_cast<unsigned char>(driveLetter)));
    for (const DriveFolder &drive : DRIVE_FOLDERS) {
        if (drive.letter == upper)
            return drive.folder;
    }
    return nullptr;
}

bool IsSeparator(char character)
{
    return character == '\\' || character == '/';
}

}  // namespace

bool ConvertToKernelPath(const char *path, char *kernelPath, size_t size)
{
    const char *folder = nullptr;
    const char *rest = path;
    char imageFolder[MAX_PATH];
    if (strncmp(path, "\\Device\\", 8) == 0) {
        folder = "";
    } else if ((path[0] == '\\' && path[1] == '\\' && path[2] == '.' && path[3] == '\\')
               || (path[0] == '\\' && path[1] == '?' && path[2] == '?' && path[3] == '\\')) {
        folder = FolderOfDrive(path[4]);
        rest = path + 7;
    } else if (path[0] != '\0' && path[1] == ':') {
        folder = FolderOfDrive(path[0]);
        rest = path + 3;
    } else {
        if (!GetImagePath(imageFolder, sizeof(imageFolder)))
            return false;
        char *lastSeparator = strrchr(imageFolder, '\\');
        if (lastSeparator == nullptr)
            return false;
        lastSeparator[1] = '\0';
        folder = imageFolder;
        if (path[0] == '.' && IsSeparator(path[1]))
            rest = path + 2;
        else if (IsSeparator(path[0]))
            rest = path + 1;
    }
    if (folder == nullptr)
        return false;
    size_t folderLength = strlen(folder);
    size_t restLength = strlen(rest);
    if (folderLength + restLength + 1 > size)
        return false;
    memcpy(kernelPath, folder, folderLength);
    memcpy(kernelPath + folderLength, rest, restLength + 1);
    for (char *character = kernelPath; *character != '\0'; character++) {
        if (*character == '/')
            *character = '\\';
    }
    return true;
}

bool FileExists(const char *kernelPath)
{
    ANSI_STRING path;
    RtlInitAnsiString(&path, kernelPath);
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    HANDLE file;
    IO_STATUS_BLOCK ioStatus;
    if (!NT_SUCCESS(NtOpenFile(&file, GENERIC_READ, &attributes, &ioStatus, FILE_SHARE_READ, FILE_NON_DIRECTORY_FILE)))
        return false;
    NtClose(file);
    return true;
}

namespace {

// The launch data page, emptied and kept across the next quick reboot, with launchType and the running title's
// identifier. Null when there is no memory for it.
PLAUNCH_DATA_PAGE PrepareLaunchPage(DWORD launchType)
{
    PLAUNCH_DATA_PAGE page = GetLaunchPage();
    if (page == nullptr)
        return nullptr;
    MmPersistContiguousMemory(page, LAUNCH_PAGE_BYTES, TRUE);
    memset(page, 0, LAUNCH_PAGE_BYTES);
    page->Header.dwLaunchDataType = launchType;
    page->Header.dwTitleId = CURRENT_XBE_HEADER->CertificateHeader->TitleID;
    page->Header.dwFlags = 0;
    return page;
}

// Puts the title at path (any form ConvertToKernelPath takes) into page as "<device folder>;<file>".
bool SetLaunchPath(PLAUNCH_DATA_PAGE page, const char *path)
{
    char *launchPath = page->Header.szLaunchPath;
    if (!ConvertToKernelPath(path, launchPath, sizeof(page->Header.szLaunchPath)))
        return false;
    char *lastSeparator = strrchr(launchPath, '\\');
    if (lastSeparator == nullptr)
        return false;
    *lastSeparator = ';';
    return true;
}

}  // namespace

bool LaunchTitle(const char *path, const void *data)
{
    PLAUNCH_DATA_PAGE page = PrepareLaunchPage(LDT_TITLE);
    if (page == nullptr)
        return false;
    if (!SetLaunchPath(page, path)) {
        SetLastError(ERROR_INVALID_DRIVE);
        return false;
    }
    if (data != nullptr)
        memcpy(page->LaunchData, data, LAUNCH_DATA_BYTES);
    HalReturnToFirmware(HalQuickRebootRoutine);
    return false;
}

void LaunchDisc()
{
    PLAUNCH_DATA_PAGE page = PrepareLaunchPage(LDT_TITLE);
    if (page != nullptr) {
        // Not the running title's ID: a launcher carrying a game's certificate would make the game see its own ID
        // with no data, which a game takes for a return from its own relaunch.
        page->Header.dwTitleId = NO_LAUNCHING_TITLE;
        strcpy(page->Header.szLaunchPath, "\\Device\\CdRom0;default.xbe");
        HalReturnToFirmware(HalQuickRebootRoutine);
    }
    __builtin_unreachable();
}

void LaunchDashboard(DashboardPage dashboardPage)
{
    PLAUNCH_DATA_PAGE page = PrepareLaunchPage(LDT_LAUNCH_DASHBOARD);
    if (page != nullptr) {
        auto reason = static_cast<DWORD>(dashboardPage);
        memcpy(page->LaunchData, &reason, sizeof(reason));
        // With no path, the kernel starts the dashboard it boots.
        if (dashboardPage >= DashboardPage::NETWORK && FileExists(ONLINE_DASHBOARD_PATH))
            SetLaunchPath(page, ONLINE_DASHBOARD_PATH);
    }
    HalReturnToFirmware(HalQuickRebootRoutine);
    __builtin_unreachable();
}

}  // namespace xodk::title
