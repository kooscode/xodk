// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019 Stefan Schmidt
// SPDX-FileCopyrightText: 2023 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The thread's last error, raising a structured exception, closing a handle, and the result of overlapped I/O.

#include "runtime/win32/win32.h"

#include <cstring>
#include <xodk/profile/profile.hpp>
#include "runtime/kernel/kernel.h"
#include <windows.h>

using xodk::runtime::win32::SetLastErrorFromStatus;

// --- The last error

namespace {

thread_local DWORD lastError = 0;

}  // namespace

extern "C" DWORD GetLastError(void)
{
    return lastError;
}

extern "C" void SetLastError(DWORD error)
{
    lastError = error;
}

// --- Exceptions

extern "C" VOID RaiseException(DWORD code, DWORD flags, DWORD argumentCount, const ULONG_PTR *arguments)
{
    EXCEPTION_RECORD record;
    record.ExceptionCode = code;
    record.ExceptionRecord = nullptr;
    record.ExceptionAddress = reinterpret_cast<PVOID>(RaiseException);
    record.ExceptionFlags = flags & EXCEPTION_NONCONTINUABLE;
    record.NumberParameters = 0;
    if (arguments != nullptr) {
        if (argumentCount > EXCEPTION_MAXIMUM_PARAMETERS)
            argumentCount = EXCEPTION_MAXIMUM_PARAMETERS;
        record.NumberParameters = argumentCount;
        memcpy(record.ExceptionInformation, arguments, argumentCount * sizeof(ULONG_PTR));
    }
    RtlRaiseException(&record);
}

// --- Handles and overlapped I/O

extern "C" BOOL CloseHandle(HANDLE object)
{
    xodk::profile::ForgetFile(object);
    NTSTATUS status = NtClose(object);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return FALSE;
    }
    return TRUE;
}

// The kernel keeps an overlapped request's status in Internal and its byte count in InternalHigh. A request without an
// event signals its file handle when it completes.
extern "C" BOOL GetOverlappedResult(HANDLE file, LPOVERLAPPED overlapped, LPDWORD bytesTransferred, BOOL wait)
{
    auto status = static_cast<NTSTATUS>(overlapped->Internal);
    if (status == STATUS_PENDING) {
        if (!wait) {
            SetLastError(ERROR_IO_INCOMPLETE);
            return FALSE;
        }
        HANDLE completion = overlapped->hEvent != nullptr ? overlapped->hEvent : file;
        if (WaitForSingleObject(completion, INFINITE) != WAIT_OBJECT_0) {
            SetLastError(ERROR_IO_INCOMPLETE);
            return FALSE;
        }
        status = static_cast<NTSTATUS>(overlapped->Internal);
    }
    *bytesTransferred = static_cast<DWORD>(overlapped->InternalHigh);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return FALSE;
    }
    return TRUE;
}
