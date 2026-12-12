// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The current directory, full paths and the temporary folder (GetCurrentDirectory, SetCurrentDirectory, GetFullPathName,
// GetTempPath, A and W), and the resolution of a path to a full one that the C runtime's file functions and the wide
// file functions share. Paths resolve as Microsoft's "Naming Files, Paths, and Namespaces" describes Win32 paths:
// "D:\folder\file"; "\folder\file" on the current directory's drive; "D:file" and "file" relative to the current
// directory (that of D: being its root when the current directory is on another drive). '/' separates folders as well
// as '\', repeated separators count as one, and "." and ".." are taken out. Kernel paths ("\Device\...", "\??\...") and
// "\\" paths are kept as they are.

#include "runtime/win32/win32.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include "runtime/kernel/kernel.h"
#include <windows.h>

using xodk::runtime::win32::ConvertWidePath;
using xodk::runtime::win32::ResolvePath;

namespace {

// "D:\": the drive letter, ':' and the separator every full drive path starts with.
constexpr size_t ROOT_LENGTH = 3;

bool IsSeparator(char character)
{
    return character == '\\' || character == '/';
}

// Copies text into buffer (size bytes), as the A getters return a path: the length without the terminator, or the size
// needed with it when buffer is too small (or null).
DWORD CopyNarrow(const char *text, LPSTR buffer, DWORD size)
{
    size_t length = strlen(text);
    if (buffer == nullptr || size <= length)
        return static_cast<DWORD>(length + 1);
    memcpy(buffer, text, length + 1);
    return static_cast<DWORD>(length);
}

// The same for the W getters: text (UTF-8) goes into buffer (size characters) as UTF-16.
DWORD CopyWide(const char *text, LPWSTR buffer, DWORD size)
{
    int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (needed == 0)
        return 0;
    if (buffer == nullptr || size < static_cast<DWORD>(needed))
        return static_cast<DWORD>(needed);
    if (MultiByteToWideChar(CP_UTF8, 0, text, -1, buffer, static_cast<int>(size)) == 0)
        return 0;
    return static_cast<DWORD>(needed - 1);
}

// --- The current directory

// The current directory: a full drive path, always ending in '\'. Written through StoreCurrentDirectory and read through
// CopyCurrentDirectory, under directoryLock.
char currentDirectory[MAX_PATH] = "D:\\";
LONG directoryLock;

void LockDirectory()
{
    while (__atomic_exchange_n(&directoryLock, 1, __ATOMIC_ACQUIRE) != 0) {
        // The holder only copies the path.
        NtYieldExecution();
    }
}

void UnlockDirectory()
{
    __atomic_store_n(&directoryLock, 0, __ATOMIC_RELEASE);
}

// Copies the current directory into copy (MAX_PATH bytes) and returns its length.
size_t CopyCurrentDirectory(char *copy)
{
    LockDirectory();
    size_t length = strlen(currentDirectory);
    memcpy(copy, currentDirectory, length + 1);
    UnlockDirectory();
    return length;
}

// Makes directory (a full drive path ending in '\') the current directory.
void StoreCurrentDirectory(const char *directory)
{
    LockDirectory();
    memcpy(currentDirectory, directory, strlen(directory) + 1);
    UnlockDirectory();
}

// The current directory as GetCurrentDirectory shows it, without its last '\' unless it is a drive's root, in
// directory (MAX_PATH bytes).
void CopyShownCurrentDirectory(char *directory)
{
    size_t length = CopyCurrentDirectory(directory);
    if (length > ROOT_LENGTH)
        directory[length - 1] = '\0';
}

// --- Resolving

// Whether path is a kernel path or a "\\" path, which are kept as they are.
bool IsRawPath(const char *path)
{
    return strncmp(path, "\\??\\", 4) == 0 || strncmp(path, "\\Device", 7) == 0 || (IsSeparator(path[0]) && IsSeparator(path[1]));
}

// Writes path into result (MAX_PATH bytes) with '\' separators; false with ERROR_FILENAME_EXCED_RANGE when it does not fit.
bool CopyWithBackslashes(const char *path, char *result)
{
    size_t length = strlen(path);
    if (length >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    for (size_t index = 0; index <= length; index++)
        result[index] = IsSeparator(path[index]) ? '\\' : path[index];
    return true;
}

// Writes the full drive path text ("D:\..." with '\' separators) into result (MAX_PATH bytes) without "." and ".."
// components or repeated separators; a closing separator stays. False with ERROR_FILENAME_EXCED_RANGE when it does not fit.
bool NormalizeFullPath(const char *text, char *result)
{
    memcpy(result, text, ROOT_LENGTH);
    size_t length = ROOT_LENGTH;
    const char *next = text + ROOT_LENGTH;
    // Each component is written followed by '\'.
    while (*next != '\0') {
        const char *end = next;
        while (*end != '\0' && *end != '\\')
            end++;
        size_t componentLength = static_cast<size_t>(end - next);
        bool isDot = componentLength == 1 && next[0] == '.';
        bool isDotDot = componentLength == 2 && next[0] == '.' && next[1] == '.';
        if (isDotDot && length > ROOT_LENGTH) {
            length--;
            while (result[length - 1] != '\\')
                length--;
        } else if (componentLength > 0 && !isDot && !isDotDot) {
            if (length + componentLength + 1 >= MAX_PATH) {
                SetLastError(ERROR_FILENAME_EXCED_RANGE);
                return false;
            }
            memcpy(result + length, next, componentLength);
            length += componentLength;
            result[length++] = '\\';
        }
        next = *end == '\0' ? end : end + 1;
    }
    size_t textLength = strlen(text);
    bool closingSeparator = text[textLength - 1] == '\\';
    if (!closingSeparator && length > ROOT_LENGTH)
        length--;
    result[length] = '\0';
    return true;
}

}  // namespace

namespace xodk::runtime::win32 {

bool ResolvePath(const char *path, char *result)
{
    if (path == nullptr || path[0] == '\0') {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return false;
    }
    if (IsRawPath(path))
        return CopyWithBackslashes(path, result);

    // The path joined to what it is relative to, before "." and ".." are taken out.
    char joined[2 * MAX_PATH];
    char directory[MAX_PATH];
    size_t directoryLength = CopyCurrentDirectory(directory);
    const char *rest = path;
    size_t length = 0;
    if (isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':') {
        bool onCurrentDrive = toupper(static_cast<unsigned char>(path[0])) == toupper(static_cast<unsigned char>(directory[0]));
        if (IsSeparator(path[2]) || !onCurrentDrive) {
            joined[0] = path[0];
            joined[1] = ':';
            joined[2] = '\\';
            length = ROOT_LENGTH;
        } else {
            memcpy(joined, directory, directoryLength);
            length = directoryLength;
        }
        rest = path + 2;
    } else if (IsSeparator(path[0])) {
        memcpy(joined, directory, ROOT_LENGTH);
        length = ROOT_LENGTH;
    } else {
        memcpy(joined, directory, directoryLength);
        length = directoryLength;
    }
    size_t restLength = strlen(rest);
    if (length + restLength >= sizeof(joined)) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    for (size_t index = 0; index <= restLength; index++)
        joined[length + index] = IsSeparator(rest[index]) ? '\\' : rest[index];
    return NormalizeFullPath(joined, result);
}

bool ConvertWidePath(LPCWSTR path, char *fullPath)
{
    if (path == nullptr) {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return false;
    }
    char narrow[MAX_PATH];
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, narrow, sizeof(narrow), nullptr, nullptr) == 0) {
        SetLastError(GetLastError() == ERROR_INSUFFICIENT_BUFFER ? ERROR_FILENAME_EXCED_RANGE : ERROR_INVALID_NAME);
        return false;
    }
    return ResolvePath(narrow, fullPath);
}

}  // namespace xodk::runtime::win32

// --- The current directory's calls

extern "C" DWORD GetCurrentDirectoryA(DWORD bufferLength, LPSTR buffer)
{
    char directory[MAX_PATH];
    CopyShownCurrentDirectory(directory);
    return CopyNarrow(directory, buffer, bufferLength);
}

extern "C" DWORD GetCurrentDirectoryW(DWORD bufferLength, LPWSTR buffer)
{
    char directory[MAX_PATH];
    CopyShownCurrentDirectory(directory);
    return CopyWide(directory, buffer, bufferLength);
}

// The folder must exist (ERROR_DIRECTORY for a file) and be on a drive: kernel paths are not taken (ERROR_INVALID_NAME).
extern "C" BOOL SetCurrentDirectoryA(LPCSTR path)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return FALSE;
    if (!isalpha(static_cast<unsigned char>(resolved[0])) || resolved[1] != ':') {
        SetLastError(ERROR_INVALID_NAME);
        return FALSE;
    }
    DWORD attributes = GetFileAttributesA(resolved);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        SetLastError(ERROR_DIRECTORY);
        return FALSE;
    }
    size_t length = strlen(resolved);
    if (resolved[length - 1] != '\\') {
        if (length + 2 > MAX_PATH) {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return FALSE;
        }
        resolved[length++] = '\\';
        resolved[length] = '\0';
    }
    StoreCurrentDirectory(resolved);
    return TRUE;
}

extern "C" BOOL SetCurrentDirectoryW(LPCWSTR path)
{
    char narrow[MAX_PATH];
    if (!ConvertWidePath(path, narrow))
        return FALSE;
    return SetCurrentDirectoryA(narrow);
}

// --- Full paths

// The path need not exist. filePart, when given, points at the last component in buffer, or is null when the path ends
// in a separator.
extern "C" DWORD GetFullPathNameA(LPCSTR path, DWORD bufferLength, LPSTR buffer, LPSTR *filePart)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return 0;
    DWORD length = CopyNarrow(resolved, buffer, bufferLength);
    if (filePart != nullptr && length < bufferLength) {
        char *lastSeparator = strrchr(buffer, '\\');
        *filePart = lastSeparator != nullptr && lastSeparator[1] != '\0' ? lastSeparator + 1 : nullptr;
    }
    return length;
}

extern "C" DWORD GetFullPathNameW(LPCWSTR path, DWORD bufferLength, LPWSTR buffer, LPWSTR *filePart)
{
    char resolved[MAX_PATH];
    if (!ConvertWidePath(path, resolved))
        return 0;
    DWORD length = CopyWide(resolved, buffer, bufferLength);
    if (filePart != nullptr && length != 0 && length < bufferLength) {
        wchar_t *lastSeparator = wcsrchr(buffer, L'\\');
        *filePart = lastSeparator != nullptr && lastSeparator[1] != L'\0' ? lastSeparator + 1 : nullptr;
    }
    return length;
}

// --- The temporary folder

namespace {

// The folder for temporary files, with its closing '\', in folder (MAX_PATH bytes): the TMP or TEMP environment variable
// when the title set one, else Z:\ when the title mapped Z: (the hard disk's cache partitions are not mapped at start),
// else the current directory, D:\ (the title's own folder) at start.
bool FindTemporaryFolder(char *folder)
{
    constexpr const char *FOLDER_VARIABLES[] = {"TMP", "TEMP"};
    for (const char *name : FOLDER_VARIABLES) {
        const char *value = getenv(name);
        if (value == nullptr || value[0] == '\0')
            continue;
        if (!ResolvePath(value, folder))
            return false;
        size_t length = strlen(folder);
        if (folder[length - 1] != '\\') {
            if (length + 2 > MAX_PATH) {
                SetLastError(ERROR_FILENAME_EXCED_RANGE);
                return false;
            }
            folder[length] = '\\';
            folder[length + 1] = '\0';
        }
        return true;
    }
    constexpr char CACHE_DRIVE[] = "Z:\\";
    DWORD attributes = GetFileAttributesA(CACHE_DRIVE);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        memcpy(folder, CACHE_DRIVE, sizeof(CACHE_DRIVE));
        return true;
    }
    CopyCurrentDirectory(folder);
    return true;
}

}  // namespace

extern "C" DWORD GetTempPathA(DWORD bufferLength, LPSTR buffer)
{
    char folder[MAX_PATH];
    if (!FindTemporaryFolder(folder))
        return 0;
    return CopyNarrow(folder, buffer, bufferLength);
}

extern "C" DWORD GetTempPathW(DWORD bufferLength, LPWSTR buffer)
{
    char folder[MAX_PATH];
    if (!FindTemporaryFolder(folder))
        return 0;
    return CopyWide(folder, buffer, bufferLength);
}
