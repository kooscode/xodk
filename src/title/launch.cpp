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
#include <string>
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

// LaunchTitleAndReturn's note in the launch data page's spare room (Pad, which the kernel keeps across the quick
// reboot with the rest of the page): this mark, then the caller's kernel path, ending in a 0.
constexpr char CALLER_MARK[] = "XODK-CALLER";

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

// LaunchTitle and LaunchTitleAndReturn: the launch with contents' type, title ID and data in the page, and the caller's
// path noted when returnHere is true.
bool Launch(const char *path, const LaunchPage &contents, bool returnHere)
{
    if (contents.size > LAUNCH_DATA_BYTES) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    PLAUNCH_DATA_PAGE page = PrepareLaunchPage(contents.launchDataType);
    if (page == nullptr)
        return false;
    page->Header.dwTitleId = contents.titleId;
    if (!SetLaunchPath(page, path)) {
        SetLastError(ERROR_INVALID_DRIVE);
        return false;
    }
    // A missing XBE would reboot into the dashboard instead: it is refused here, with the title still running.
    char kernelPath[MAX_PATH];
    if (!ConvertToKernelPath(path, kernelPath, sizeof(kernelPath)) || !FileExists(kernelPath)) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return false;
    }
    if (contents.data != nullptr)
        memcpy(page->LaunchData, contents.data, contents.size);
    if (returnHere) {
        auto *note = reinterpret_cast<char *>(page->Pad);
        memcpy(note, CALLER_MARK, sizeof(CALLER_MARK));
        if (!GetImagePath(note + sizeof(CALLER_MARK), sizeof(page->Pad) - sizeof(CALLER_MARK)))
            memset(note, 0, sizeof(page->Pad));
    }
    RunExitSteps();
    HalReturnToFirmware(HalQuickRebootRoutine);
    return false;
}

}  // namespace

bool LaunchTitle(const char *path, const void *data)
{
    return Launch(path, LaunchPage{LDT_TITLE, GetTitleId(), data, LAUNCH_DATA_BYTES}, false);
}

bool LaunchTitle(const char *path, const LaunchPage &page)
{
    return Launch(path, page, false);
}

bool LaunchTitleAndReturn(const char *path, const void *data)
{
    return Launch(path, LaunchPage{LDT_TITLE, GetTitleId(), data, LAUNCH_DATA_BYTES}, true);
}

std::string GetCallerPath()
{
    // Only the page the kernel handed this title, never one made for it.
    PLAUNCH_DATA_PAGE page = LaunchDataPage;
    if (page == nullptr || page->Header.dwLaunchDataType != LDT_TITLE)
        return "";
    const auto *note = reinterpret_cast<const char *>(page->Pad);
    if (memcmp(note, CALLER_MARK, sizeof(CALLER_MARK)) != 0)
        return "";
    const char *path = note + sizeof(CALLER_MARK);
    size_t length = strnlen(path, sizeof(page->Pad) - sizeof(CALLER_MARK));
    if (length == 0 || length == sizeof(page->Pad) - sizeof(CALLER_MARK))
        return "";
    return std::string(path, length);
}

std::vector<uint8_t> CopyLaunchPage()
{
    // Only the page the kernel handed this title, never one made for it.
    if (LaunchDataPage == nullptr)
        return {};
    const auto *bytes = reinterpret_cast<const uint8_t *>(LaunchDataPage);
    return std::vector<uint8_t>(bytes, bytes + LAUNCH_PAGE_BYTES);
}

bool RelaunchWithPage(std::span<const uint8_t> page)
{
    if (page.size() != LAUNCH_PAGE_BYTES)
        return false;
    PLAUNCH_DATA_PAGE launchPage = GetLaunchPage();
    if (launchPage == nullptr)
        return false;
    MmPersistContiguousMemory(launchPage, LAUNCH_PAGE_BYTES, TRUE);
    std::memmove(launchPage, page.data(), LAUNCH_PAGE_BYTES);
    RunExitSteps();
    HalReturnToFirmware(HalQuickRebootRoutine);
    return false;
}

void ReturnToCaller()
{
    std::string caller = GetCallerPath();
    if (!caller.empty())
        static_cast<void>(LaunchTitle(caller.c_str(), nullptr));
    // No caller, or its file is gone: the dashboard.
    LaunchDashboard(DashboardPage::MAIN);
}

void LaunchDisc()
{
    PLAUNCH_DATA_PAGE page = PrepareLaunchPage(LDT_TITLE);
    if (page != nullptr) {
        // Not the running title's ID: a launcher carrying a game's certificate would make the game see its own ID
        // with no data, which a game takes for a return from its own relaunch.
        page->Header.dwTitleId = NO_LAUNCHING_TITLE;
        strcpy(page->Header.szLaunchPath, "\\Device\\CdRom0;default.xbe");
        RunExitSteps();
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
    RunExitSteps();
    HalReturnToFirmware(HalQuickRebootRoutine);
    __builtin_unreachable();
}

}  // namespace xodk::title
