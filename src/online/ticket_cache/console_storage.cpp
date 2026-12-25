// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The local cache files on the console's hard disk (online/ticket_cache/ticket_cache.h): LocalCache00.bin to
// LocalCache02.bin in the CACHE folder of partition 1, where every title on the console finds them, opened by their
// device path so that they do not depend on the title's drive letters. Console builds only.

#include "online/ticket_cache/ticket_cache.h"

#include <cstdio>
#include "runtime/kernel/kernel.h"
#include <windows.h>

namespace xodk::online::ticket_cache {

namespace {

// The environment tag whose titles keep a cache folder of their own.
constexpr std::string_view SERVICE_ENVIRONMENT_TAG = "GSRV";

constexpr size_t MAX_PATH_CHARACTERS = 80;

using Path = std::array<char, MAX_PATH_CHARACTERS>;

// The cache folder's device path.
Path FormatFolderPath(bool serviceEnvironment)
{
    Path path{};
    std::snprintf(path.data(), path.size(), "\\Device\\Harddisk0\\partition1\\CACHE%s", serviceEnvironment ? "GSRV" : "");
    return path;
}

// The device path of the kind's file: its number as two decimal digits.
Path FormatFilePath(bool serviceEnvironment, CacheKind kind)
{
    Path path{};
    std::snprintf(path.data(), path.size(), "%s\\LocalCache%02u.bin", FormatFolderPath(serviceEnvironment).data(), static_cast<unsigned>(kind));
    return path;
}

// Opens or creates what path names; null when the kernel refuses.
HANDLE OpenByPath(const Path &path, ACCESS_MASK access, ULONG disposition, ULONG options)
{
    ANSI_STRING name;
    RtlInitAnsiString(&name, path.data());
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    HANDLE handle;
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtCreateFile(&handle, access | SYNCHRONIZE, &attributes, &ioStatus, nullptr, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, disposition, options | FILE_SYNCHRONOUS_IO_NONALERT);
    return NT_SUCCESS(status) ? handle : nullptr;
}

}  // namespace

ConsoleCacheStorage::ConsoleCacheStorage(std::string_view environmentTag) : serviceEnvironment(environmentTag == SERVICE_ENVIRONMENT_TAG) {}

bool ConsoleCacheStorage::ReadCacheFile(CacheKind kind, std::span<std::byte> file)
{
    HANDLE handle = OpenByPath(FormatFilePath(serviceEnvironment, kind), GENERIC_READ, FILE_OPEN, FILE_NON_DIRECTORY_FILE);
    if (handle == nullptr)
        return false;
    IO_STATUS_BLOCK ioStatus;
    FILE_STANDARD_INFORMATION information;
    NTSTATUS status = NtQueryInformationFile(handle, &ioStatus, &information, sizeof(information), FileStandardInformation);
    bool read = NT_SUCCESS(status) && information.EndOfFile.QuadPart == static_cast<LONGLONG>(file.size());
    if (read) {
        LARGE_INTEGER offset;
        offset.QuadPart = 0;
        status = NtReadFile(handle, nullptr, nullptr, nullptr, &ioStatus, file.data(), static_cast<ULONG>(file.size()), &offset);
        read = NT_SUCCESS(status) && ioStatus.Information == file.size();
    }
    NtClose(handle);
    return read;
}

bool ConsoleCacheStorage::WriteCacheFile(CacheKind kind, std::span<const std::byte> file)
{
    // The folder first: opening it creates it when it is not there.
    HANDLE folder = OpenByPath(FormatFolderPath(serviceEnvironment), FILE_LIST_DIRECTORY, FILE_OPEN_IF, FILE_DIRECTORY_FILE);
    if (folder == nullptr)
        return false;
    NtClose(folder);
    HANDLE handle = OpenByPath(FormatFilePath(serviceEnvironment, kind), GENERIC_WRITE, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE);
    if (handle == nullptr)
        return false;
    IO_STATUS_BLOCK ioStatus;
    LARGE_INTEGER offset;
    offset.QuadPart = 0;
    // NtWriteFile takes a buffer that is not const; it does not write to it.
    NTSTATUS status = NtWriteFile(handle, nullptr, nullptr, nullptr, &ioStatus, const_cast<std::byte *>(file.data()), static_cast<ULONG>(file.size()),
                                  &offset);
    bool written = NT_SUCCESS(status) && ioStatus.Information == file.size();
    NtClose(handle);
    return written;
}

bool ConsoleCacheStorage::DeleteCacheFile(CacheKind kind)
{
    Path path = FormatFilePath(serviceEnvironment, kind);
    ANSI_STRING name;
    RtlInitAnsiString(&name, path.data());
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    NTSTATUS status = NtDeleteFile(&attributes);
    return NT_SUCCESS(status) || status == STATUS_OBJECT_NAME_NOT_FOUND;
}

}  // namespace xodk::online::ticket_cache
