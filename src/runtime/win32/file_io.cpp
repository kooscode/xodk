// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019-2021 Stefan Schmidt
// SPDX-FileCopyrightText: 2023 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// Opening, reading, writing and seeking files (CreateFileA, ReadFile, WriteFile, SetFilePointer, ...) on the kernel's
// Nt* file calls. Paths are drive paths, looked up in the kernel's \?? directory (where D: and the other drive letters
// are links), or kernel paths.

#include "runtime/win32/win32.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <xodk/profile/profile.hpp>
#include "runtime/kernel/kernel.h"
#include <windows.h>

using xodk::runtime::win32::SetLastErrorFromStatus;

namespace {

// The kernel's create disposition for a Win32 one, or false for one that is not valid with access.
bool CreateDispositionOf(DWORD disposition, DWORD access, ULONG *kernelDisposition)
{
    switch (disposition) {
    case CREATE_NEW:
        *kernelDisposition = FILE_CREATE;
        return true;
    case CREATE_ALWAYS:
        *kernelDisposition = FILE_OVERWRITE_IF;
        return true;
    case OPEN_EXISTING:
        *kernelDisposition = FILE_OPEN;
        return true;
    case OPEN_ALWAYS:
        *kernelDisposition = FILE_OPEN_IF;
        return true;
    case TRUNCATE_EXISTING:
        *kernelDisposition = FILE_OVERWRITE;
        return (access & GENERIC_WRITE) != 0;
    default:
        return false;
    }
}

// The kernel's create options for the Win32 flags.
ULONG CreateOptionsOf(DWORD flags)
{
    ULONG options = 0;
    if ((flags & FILE_FLAG_DELETE_ON_CLOSE) != 0)
        options |= FILE_DELETE_ON_CLOSE;
    if ((flags & FILE_FLAG_WRITE_THROUGH) != 0)
        options |= FILE_WRITE_THROUGH;
    if ((flags & FILE_FLAG_NO_BUFFERING) != 0)
        options |= FILE_NO_INTERMEDIATE_BUFFERING;
    if ((flags & FILE_FLAG_OVERLAPPED) == 0)
        options |= FILE_SYNCHRONOUS_IO_NONALERT;
    if ((flags & FILE_FLAG_RANDOM_ACCESS) != 0)
        options |= FILE_RANDOM_ACCESS;
    if ((flags & FILE_FLAG_SEQUENTIAL_SCAN) != 0)
        options |= FILE_SEQUENTIAL_ONLY;
    // Backup semantics are what lets a folder be opened.
    options |= (flags & FILE_FLAG_BACKUP_SEMANTICS) != 0 ? FILE_OPEN_FOR_BACKUP_INTENT : FILE_NON_DIRECTORY_FILE;
    return options;
}

enum class Direction : uint8_t {
    READ,
    WRITE,
};

NTSTATUS StartTransfer(Direction direction, HANDLE file, HANDLE event, PIO_STATUS_BLOCK ioStatus, void *buffer, DWORD size, PLARGE_INTEGER offset)
{
    if (direction == Direction::READ)
        return NtReadFile(file, event, nullptr, nullptr, ioStatus, buffer, size, offset);
    return NtWriteFile(file, event, nullptr, nullptr, ioStatus, buffer, size, offset);
}

// ReadFile and WriteFile. Reading at the end of the file succeeds with 0 bytes, as on Windows. An overlapped transfer
// keeps its status and byte count in the OVERLAPPED (GetOverlappedResult); one that completes at once reports its count.
BOOL TransferFile(Direction direction, HANDLE file, void *buffer, DWORD size, LPDWORD transferred, LPOVERLAPPED overlapped)
{
    // Without an OVERLAPPED, a null count crashes on Windows; it is caught here.
    assert(overlapped != nullptr || transferred != nullptr);
    if (transferred != nullptr)
        *transferred = 0;

    if (overlapped != nullptr) {
        LARGE_INTEGER offset;
        offset.LowPart = overlapped->Offset;
        offset.HighPart = static_cast<LONG>(overlapped->OffsetHigh);
        overlapped->Internal = static_cast<ULONG_PTR>(STATUS_PENDING);
        overlapped->InternalHigh = 0;
        auto *ioStatus = reinterpret_cast<PIO_STATUS_BLOCK>(&overlapped->Internal);
        NTSTATUS status = StartTransfer(direction, file, overlapped->hEvent, ioStatus, buffer, size, &offset);
        if (NT_SUCCESS(status) && status != STATUS_PENDING) {
            if (transferred != nullptr)
                *transferred = static_cast<DWORD>(overlapped->InternalHigh);
            return TRUE;
        }
        if (direction == Direction::READ && status == STATUS_END_OF_FILE)
            return TRUE;
        SetLastErrorFromStatus(status);
        return FALSE;
    }

    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = StartTransfer(direction, file, nullptr, &ioStatus, buffer, size, nullptr);
    if (status == STATUS_PENDING) {
        status = NtWaitForSingleObject(file, FALSE, nullptr);
        if (NT_SUCCESS(status))
            status = ioStatus.Status;
    }
    if (NT_SUCCESS(status)) {
        *transferred = ioStatus.Information;
        return TRUE;
    }
    if (direction == Direction::READ && status == STATUS_END_OF_FILE)
        return TRUE;
    // A warning (a partial transfer) still moved bytes.
    if (NT_WARNING(status))
        *transferred = ioStatus.Information;
    SetLastErrorFromStatus(status);
    return FALSE;
}

// The position distance from method's origin (FILE_BEGIN, FILE_CURRENT, FILE_END) leads to; false with the last error
// set when it cannot be found or is negative.
bool FindNewPosition(HANDLE file, LARGE_INTEGER distance, DWORD method, LARGE_INTEGER *position)
{
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = STATUS_SUCCESS;
    switch (method) {
    case FILE_CURRENT: {
        FILE_POSITION_INFORMATION current;
        status = NtQueryInformationFile(file, &ioStatus, &current, sizeof(current), FilePositionInformation);
        position->QuadPart = current.CurrentByteOffset.QuadPart + distance.QuadPart;
        break;
    }
    case FILE_END: {
        FILE_NETWORK_OPEN_INFORMATION information;
        status = NtQueryInformationFile(file, &ioStatus, &information, sizeof(information), FileNetworkOpenInformation);
        position->QuadPart = information.EndOfFile.QuadPart + distance.QuadPart;
        break;
    }
    default:
        assert(method == FILE_BEGIN);
        *position = distance;
        break;
    }
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return false;
    }
    if (position->QuadPart < 0) {
        SetLastError(ERROR_NEGATIVE_SEEK);
        return false;
    }
    return true;
}

bool SetPositionUnrecorded(HANDLE file, LARGE_INTEGER position)
{
    FILE_POSITION_INFORMATION information;
    information.CurrentByteOffset = position;
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtSetInformationFile(file, &ioStatus, &information, sizeof(information), FilePositionInformation);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return false;
    }
    return true;
}

// The file's current position after a call, for the profiler (-1 when it cannot be read).
int64_t CurrentPosition(HANDLE file)
{
    FILE_POSITION_INFORMATION information;
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtQueryInformationFile(file, &ioStatus, &information, sizeof(information), FilePositionInformation);
    return NT_SUCCESS(status) ? information.CurrentByteOffset.QuadPart : -1;
}

// Moves the file's position, recorded as a seek while the profiler records.
bool SetPosition(HANDLE file, LARGE_INTEGER position)
{
    if (!xodk::profile::RecordsFiles()) [[likely]]
        return SetPositionUnrecorded(file, position);
    const char *path = xodk::profile::PathOf(file);
    xodk::profile::BeginFile(xodk::profile::FileOperation::SEEK, path);
    bool moved = SetPositionUnrecorded(file, position);
    xodk::profile::EndFile(xodk::profile::FileOperation::SEEK, path, moved ? position.QuadPart : -1);
    if (moved)
        xodk::profile::RecordFileOffset(xodk::profile::FileOperation::SEEK, path, position.QuadPart);
    return moved;
}

// Reads or writes, recorded while the profiler records: the bytes moved, or -1 when the call failed or goes on
// overlapped.
BOOL TransferRecorded(Direction direction, HANDLE file, void *buffer, DWORD size, LPDWORD transferred, LPOVERLAPPED overlapped)
{
    if (!xodk::profile::RecordsFiles()) [[likely]]
        return TransferFile(direction, file, buffer, size, transferred, overlapped);
    auto operation = direction == Direction::READ ? xodk::profile::FileOperation::READ : xodk::profile::FileOperation::WRITE;
    const char *path = xodk::profile::PathOf(file);
    xodk::profile::BeginFile(operation, path);
    BOOL done = TransferFile(direction, file, buffer, size, transferred, overlapped);
    xodk::profile::EndFile(operation, path, done && transferred != nullptr ? static_cast<int64_t>(*transferred) : -1);
    if (done && transferred != nullptr) {
        int64_t position = overlapped == nullptr ? CurrentPosition(file) : -1;
        if (position >= 0)
            xodk::profile::RecordFileOffset(operation, path, position);
    }
    return done;
}

}  // namespace

// --- Opening

// Template files (extended attributes) do not exist on the console. Without FILE_FLAG_POSIX_SEMANTICS names are not
// case-sensitive. Like Windows, CREATE_ALWAYS and OPEN_ALWAYS leave ERROR_ALREADY_EXISTS when the file was there.
namespace {

HANDLE OpenFile(LPCSTR path, DWORD access, DWORD shareMode, DWORD disposition, DWORD flagsAndAttributes, HANDLE templateFile)
{
    assert(templateFile == nullptr);
    if (path == nullptr || path[0] == '\0') {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    // A path is data (a name from an archive, a download), so one too long is an error, not a broken assumption.
    if (strlen(path) >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return INVALID_HANDLE_VALUE;
    }
    ANSI_STRING name;
    RtlInitAnsiString(&name, path);
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, 0, ObDosDevicesDirectory(), nullptr);
    if ((flagsAndAttributes & FILE_FLAG_POSIX_SEMANTICS) == 0)
        attributes.Attributes |= OBJ_CASE_INSENSITIVE;
    ULONG kernelDisposition;
    if (!CreateDispositionOf(disposition, access, &kernelDisposition)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }
    if ((flagsAndAttributes & FILE_FLAG_DELETE_ON_CLOSE) != 0)
        access |= DELETE;

    HANDLE handle;
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtCreateFile(&handle, access | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attributes, &ioStatus, nullptr, flagsAndAttributes, shareMode,
                                   kernelDisposition, CreateOptionsOf(flagsAndAttributes));
    if (!NT_SUCCESS(status)) {
        if (status == STATUS_OBJECT_NAME_COLLISION)
            SetLastError(ERROR_FILE_EXISTS);
        else if (status == STATUS_FILE_IS_A_DIRECTORY)
            SetLastError(path[name.Length - 1] == '\\' ? ERROR_PATH_NOT_FOUND : ERROR_ACCESS_DENIED);
        else
            SetLastErrorFromStatus(status);
        return INVALID_HANDLE_VALUE;
    }
    bool existed = (disposition == CREATE_ALWAYS && ioStatus.Information == FILE_OVERWRITTEN)
                   || (disposition == OPEN_ALWAYS && ioStatus.Information == FILE_OPENED);
    SetLastError(existed ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    return handle;
}

}  // namespace

extern "C" HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD shareMode, LPSECURITY_ATTRIBUTES, DWORD disposition, DWORD flagsAndAttributes,
                              HANDLE templateFile)
{
    // While the profiler records, the open is recorded and the handle remembered with its path for its reads.
    const char *kept = xodk::profile::RecordsFiles() ? xodk::profile::KeepPath(path) : nullptr;
    if (kept == nullptr) [[likely]]
        return OpenFile(path, access, shareMode, disposition, flagsAndAttributes, templateFile);
    xodk::profile::BeginFile(xodk::profile::FileOperation::OPEN, kept);
    HANDLE handle = OpenFile(path, access, shareMode, disposition, flagsAndAttributes, templateFile);
    DWORD error = GetLastError();
    xodk::profile::EndFile(xodk::profile::FileOperation::OPEN, kept, handle == INVALID_HANDLE_VALUE ? -1 : 0);
    if (handle != INVALID_HANDLE_VALUE) {
        xodk::profile::RememberFile(handle, kept);
        xodk::profile::RecordFileOffset(xodk::profile::FileOperation::OPEN, kept, 0);
    }
    // The profiler's calls leave the open's last error as it was.
    SetLastError(error);
    return handle;
}

// --- Reading and writing

namespace {

// The zeros WriteZeros writes, a piece at a time.
constexpr DWORD ZERO_PIECE_BYTES = 4096;
const uint8_t ZEROS[ZERO_PIECE_BYTES] = {};

// Writes zeros into file from start up to end, leaving its position at end; false with the last error set.
bool WriteZeros(HANDLE file, LARGE_INTEGER start, LARGE_INTEGER end)
{
    if (!SetPosition(file, start))
        return false;
    while (start.QuadPart < end.QuadPart) {
        LONGLONG left = end.QuadPart - start.QuadPart;
        DWORD count = left < ZERO_PIECE_BYTES ? static_cast<DWORD>(left) : ZERO_PIECE_BYTES;
        DWORD written = 0;
        if (!WriteFile(file, ZEROS, count, &written, nullptr))
            return false;
        start.QuadPart += written;
    }
    return true;
}

}  // namespace

extern "C" BOOL ReadFile(HANDLE file, LPVOID buffer, DWORD size, LPDWORD bytesRead, LPOVERLAPPED overlapped)
{
    return TransferRecorded(Direction::READ, file, buffer, size, bytesRead, overlapped);
}

extern "C" BOOL WriteFile(HANDLE file, LPCVOID buffer, DWORD size, LPDWORD bytesWritten, LPOVERLAPPED overlapped)
{
    return TransferRecorded(Direction::WRITE, file, const_cast<LPVOID>(buffer), size, bytesWritten, overlapped);
}

// Ends the file at its current position, releasing the clusters after it. A file made longer reads zeros in its new
// part, as on Windows: FATX does not clear the clusters it adds (their old contents showed in xemu, 2026-11-27), so the
// zeros are written.
extern "C" BOOL SetEndOfFile(HANDLE file)
{
    IO_STATUS_BLOCK ioStatus;
    FILE_POSITION_INFORMATION position;
    NTSTATUS status = NtQueryInformationFile(file, &ioStatus, &position, sizeof(position), FilePositionInformation);
    FILE_NETWORK_OPEN_INFORMATION information;
    if (NT_SUCCESS(status))
        status = NtQueryInformationFile(file, &ioStatus, &information, sizeof(information), FileNetworkOpenInformation);
    if (NT_SUCCESS(status) && position.CurrentByteOffset.QuadPart > information.EndOfFile.QuadPart) {
        if (!WriteZeros(file, information.EndOfFile, position.CurrentByteOffset))
            return FALSE;
    }
    if (NT_SUCCESS(status)) {
        FILE_END_OF_FILE_INFORMATION end;
        end.EndOfFile = position.CurrentByteOffset;
        status = NtSetInformationFile(file, &ioStatus, &end, sizeof(end), FileEndOfFileInformation);
    }
    if (NT_SUCCESS(status)) {
        FILE_ALLOCATION_INFORMATION allocation;
        allocation.AllocationSize = position.CurrentByteOffset;
        status = NtSetInformationFile(file, &ioStatus, &allocation, sizeof(allocation), FileAllocationInformation);
    }
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return FALSE;
    }
    return TRUE;
}

// Writes what the file system still holds for file in its cache to the disk.
extern "C" BOOL FlushFileBuffers(HANDLE file)
{
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtFlushBuffersFile(file, &ioStatus);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return FALSE;
    }
    return TRUE;
}

// --- The file pointer

// Without distanceHigh, distance is a signed 32-bit offset and the new position must fit in 32 bits (as ReactOS does,
// ERROR_INVALID_PARAMETER when it does not).
extern "C" DWORD SetFilePointer(HANDLE file, LONG distance, PLONG distanceHigh, DWORD method)
{
    LARGE_INTEGER move;
    if (distanceHigh != nullptr) {
        move.LowPart = static_cast<DWORD>(distance);
        move.HighPart = *distanceHigh;
    } else {
        move.QuadPart = distance;
    }
    LARGE_INTEGER position;
    if (!FindNewPosition(file, move, method, &position))
        return INVALID_SET_FILE_POINTER;
    if (distanceHigh == nullptr && position.HighPart != 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_SET_FILE_POINTER;
    }
    if (!SetPosition(file, position))
        return INVALID_SET_FILE_POINTER;
    if (distanceHigh != nullptr)
        *distanceHigh = position.HighPart;
    return position.LowPart;
}

extern "C" BOOL SetFilePointerEx(HANDLE file, LARGE_INTEGER distance, PLARGE_INTEGER newPosition, DWORD method)
{
    LARGE_INTEGER position;
    if (!FindNewPosition(file, distance, method, &position) || !SetPosition(file, position))
        return FALSE;
    if (newPosition != nullptr)
        *newPosition = position;
    return TRUE;
}

// --- Size

extern "C" BOOL GetFileSizeEx(HANDLE file, PLARGE_INTEGER size)
{
    assert(size != nullptr);
    IO_STATUS_BLOCK ioStatus;
    FILE_NETWORK_OPEN_INFORMATION information;
    NTSTATUS status = NtQueryInformationFile(file, &ioStatus, &information, sizeof(information), FileNetworkOpenInformation);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return FALSE;
    }
    *size = information.EndOfFile;
    return TRUE;
}

extern "C" DWORD GetFileSize(HANDLE file, LPDWORD sizeHigh)
{
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size))
        return INVALID_FILE_SIZE;
    assert(sizeHigh != nullptr || size.HighPart == 0);
    if (sizeHigh != nullptr)
        *sizeHigh = static_cast<DWORD>(size.HighPart);
    return size.LowPart;
}
