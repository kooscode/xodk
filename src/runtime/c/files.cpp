// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C runtime's files: the POSIX-named functions picolibc's stdio and ports call (open, read, write, lseek, close,
// stat, unlink, rename, mkdir, chdir, getcwd, pathconf, ...) and their MSVC names (_open, _get_osfhandle, _findfirst, ...; in
// include/io.h and include/direct.h), on the Win32 subset's files.
//
// A file descriptor indexes a table of NT file handles and the network's sockets (descriptors.h); 0, 1 and 2 are the
// console: stdin reads end of file, stdout and stderr go to the kernel's debug output. Paths are Win32 paths (D:\data\file.txt) or relative to the current
// directory, which starts as D:\, the title's own folder; '/' separates folders as well as '\', "." and ".." are taken
// out (the Win32 subset's ResolvePath and current directory, src/runtime/win32/paths.cpp, which the wide Win32 file
// functions share). Narrow paths are UTF-8; the wide ones (_wopen, _wfopen) are converted to it. What a title cannot do
// on the console (fork, pipes, terminals) fails with ENOSYS or ENOTTY.

#include <direct.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include "runtime/c/descriptors.h"
#include "runtime/kernel/kernel.h"
#include "runtime/win32/win32.h"
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <xodk/profile/profile.hpp>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/times.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>
#include <windows.h>

// --- Errors

namespace {

// The errno for a Win32 error code.
int ErrnoOf(DWORD error)
{
    switch (error) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_BAD_PATHNAME:
        case ERROR_INVALID_NAME:
            return ENOENT;
        case ERROR_ALREADY_EXISTS:
        case ERROR_FILE_EXISTS:
            return EEXIST;
        case ERROR_ACCESS_DENIED:
        case ERROR_NOT_LOCKED:
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return EACCES;
        case ERROR_INVALID_HANDLE:
            return EBADF;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
            return ENOMEM;
        case ERROR_DIR_NOT_EMPTY:
            return ENOTEMPTY;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            return ENOSPC;
        case ERROR_CALL_NOT_IMPLEMENTED:
        case ERROR_NOT_SUPPORTED:
            return ENOSYS;
        case ERROR_DIRECTORY:
            return ENOTDIR;
        case ERROR_NEGATIVE_SEEK:
            return EINVAL;
        case ERROR_FILENAME_EXCED_RANGE:
            return ENAMETOOLONG;
        case ERROR_NO_UNICODE_TRANSLATION:
            return EILSEQ;
        default:
            return EINVAL;
    }
}

// Sets errno from the last Win32 error and returns -1, the failure value of the POSIX functions.
int FailWithLastError()
{
    errno = ErrnoOf(GetLastError());
    return -1;
}

int Fail(int number)
{
    errno = number;
    return -1;
}

}  // namespace

// --- The current directory and paths

namespace {

// Writes path as a full Win32 path into result (MAX_PATH bytes); false with errno set when it is empty (ENOENT) or does
// not fit (ENAMETOOLONG).
bool ResolvePath(const char *path, char *result)
{
    if (xodk::runtime::win32::ResolvePath(path, result))
        return true;
    errno = ErrnoOf(GetLastError());
    return false;
}

}  // namespace

extern "C" int chdir(const char *path)
{
    return SetCurrentDirectoryA(path) ? 0 : FailWithLastError();
}

extern "C" char *getcwd(char *buffer, size_t size)
{
    char directory[MAX_PATH];
    DWORD length = GetCurrentDirectoryA(sizeof(directory), directory);
    if (buffer == nullptr) {
        size = size > length ? size : length + 1;
        buffer = static_cast<char *>(malloc(size));
        if (buffer == nullptr) {
            errno = ENOMEM;
            return nullptr;
        }
    } else if (size <= length) {
        errno = ERANGE;
        return nullptr;
    }
    memcpy(buffer, directory, length + 1);
    return buffer;
}

extern "C" int mkdir(const char *path, mode_t)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    return CreateDirectoryA(resolved, nullptr) ? 0 : FailWithLastError();
}

extern "C" int rmdir(const char *path)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    return RemoveDirectoryA(resolved) ? 0 : FailWithLastError();
}

extern "C" int unlink(const char *path)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    return DeleteFileA(resolved) ? 0 : FailWithLastError();
}

// Replaces to if it exists, as POSIX rename does.
extern "C" int rename(const char *from, const char *to)
{
    char resolvedFrom[MAX_PATH];
    char resolvedTo[MAX_PATH];
    if (!ResolvePath(from, resolvedFrom) || !ResolvePath(to, resolvedTo))
        return -1;
    if (MoveFileA(resolvedFrom, resolvedTo))
        return 0;
    if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS)
        return FailWithLastError();
    if (!DeleteFileA(resolvedTo))
        return FailWithLastError();
    return MoveFileA(resolvedFrom, resolvedTo) ? 0 : FailWithLastError();
}

extern "C" int access(const char *path, int mode)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    DWORD attributes = GetFileAttributesA(resolved);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return FailWithLastError();
    if ((mode & W_OK) != 0 && (attributes & FILE_ATTRIBUTE_READONLY) != 0)
        return Fail(EACCES);
    return 0;
}

// --- File status

namespace {

// The kernel's file times count 100 ns units since 1601; time_t counts seconds since 1970.
time_t TimeOf(const FILETIME &time)
{
    constexpr long long TICKS_TO_1970 = 116'444'736'000'000'000LL;
    long long ticks = (static_cast<long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    return static_cast<time_t>((ticks - TICKS_TO_1970) / 10'000'000);
}

void FillStatus(struct stat *status, DWORD attributes, DWORD sizeHigh, DWORD sizeLow, const FILETIME &created,
                const FILETIME &accessed, const FILETIME &written)
{
    memset(status, 0, sizeof(*status));
    bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    bool readOnly = (attributes & FILE_ATTRIBUTE_READONLY) != 0;
    status->st_mode = (directory ? S_IFDIR | 0111 : S_IFREG) | (readOnly ? 0444 : 0666);
    status->st_nlink = 1;
    status->st_size = static_cast<off_t>((static_cast<unsigned long long>(sizeHigh) << 32) | sizeLow);
    status->st_atime = TimeOf(accessed);
    status->st_mtime = TimeOf(written);
    status->st_ctime = TimeOf(created);
    status->st_blksize = 16384;
    status->st_blocks = (status->st_size + 511) / 512;
}

}  // namespace

extern "C" int stat(const char *__restrict path, struct stat *__restrict status)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(resolved, GetFileExInfoStandard, &data))
        return FailWithLastError();
    FillStatus(status, data.dwFileAttributes, data.nFileSizeHigh, data.nFileSizeLow, data.ftCreationTime,
               data.ftLastAccessTime, data.ftLastWriteTime);
    return 0;
}

extern "C" int lstat(const char *__restrict path, struct stat *__restrict status)
{
    // There are no symbolic links.
    return stat(path, status);
}

// --- The descriptor table

namespace {

// The most files a title has open at once, the console's three included.
constexpr int DESCRIPTOR_COUNT = 256;
constexpr int CONSOLE_DESCRIPTORS = 3;

// A file (handle) or one of the network's sockets (networkSocket); flags are open's (O_NONBLOCK for a socket).
struct Descriptor {
    HANDLE handle;
    int networkSocket;
    int flags;
    bool used;
    bool socket;
};

Descriptor descriptors[DESCRIPTOR_COUNT];

// Guards the table's slots (not the files: concurrent reads of one descriptor are the caller's business).
LONG tableLock;

void LockTable()
{
    while (__atomic_exchange_n(&tableLock, 1, __ATOMIC_ACQUIRE) != 0) {
        // The holder only fills or clears a slot.
        NtYieldExecution();
    }
}

void UnlockTable()
{
    __atomic_store_n(&tableLock, 0, __ATOMIC_RELEASE);
}

// Puts handle in a free slot; returns its descriptor, or -1 (errno EMFILE) when the table is full.
int AddDescriptor(HANDLE handle, int flags)
{
    LockTable();
    for (int descriptor = CONSOLE_DESCRIPTORS; descriptor < DESCRIPTOR_COUNT; descriptor++) {
        if (!descriptors[descriptor].used) {
            descriptors[descriptor] = {handle, -1, flags, true, false};
            UnlockTable();
            return descriptor;
        }
    }
    UnlockTable();
    errno = EMFILE;
    return -1;
}

// The network's operations on its sockets (SetSocketOperations).
const xodk::runtime::c::SocketOperations *socketOperations;

// The open file behind descriptor, or null (errno EBADF). Console descriptors and sockets have no file.
Descriptor *FileOf(int descriptor)
{
    if (descriptor < CONSOLE_DESCRIPTORS || descriptor >= DESCRIPTOR_COUNT || !descriptors[descriptor].used || descriptors[descriptor].socket) {
        errno = EBADF;
        return nullptr;
    }
    return &descriptors[descriptor];
}

// The open socket behind descriptor, or null (errno not set).
Descriptor *SocketOf(int descriptor)
{
    if (descriptor < CONSOLE_DESCRIPTORS || descriptor >= DESCRIPTOR_COUNT || !descriptors[descriptor].used || !descriptors[descriptor].socket)
        return nullptr;
    return &descriptors[descriptor];
}

bool IsConsole(int descriptor)
{
    return descriptor >= 0 && descriptor < CONSOLE_DESCRIPTORS;
}

// Sets a socket blocking or not, through the network, and keeps the flag for fcntl's F_GETFL.
int SetSocketNonBlocking(Descriptor *socket, bool nonBlocking)
{
    if (socketOperations->setNonBlocking(socket->networkSocket, nonBlocking) != 0)
        return -1;
    socket->flags = nonBlocking ? socket->flags | O_NONBLOCK : socket->flags & ~O_NONBLOCK;
    return 0;
}

// Writes length bytes to the kernel's debug output, in pieces DbgPrint takes.
void WriteToDebugOutput(const char *text, size_t length)
{
    xodk::profile::detail::WriteLog(text, length);
    char piece[257];
    while (length > 0) {
        size_t count = length < sizeof(piece) - 1 ? length : sizeof(piece) - 1;
        memcpy(piece, text, count);
        piece[count] = '\0';
        DbgPrint("%s", piece);
        text += count;
        length -= count;
    }
}

}  // namespace

// --- Opening and closing

extern "C" int open(const char *path, int flags, ...)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;

    DWORD access = 0;
    switch (flags & O_ACCMODE) {
        case O_RDONLY:
            access = GENERIC_READ;
            break;
        case O_WRONLY:
            access = GENERIC_WRITE;
            break;
        default:
            access = GENERIC_READ | GENERIC_WRITE;
            break;
    }

    DWORD disposition = OPEN_EXISTING;
    if ((flags & O_CREAT) != 0 && (flags & O_EXCL) != 0)
        disposition = CREATE_NEW;
    else if ((flags & O_CREAT) != 0 && (flags & O_TRUNC) != 0)
        disposition = CREATE_ALWAYS;
    else if ((flags & O_CREAT) != 0)
        disposition = OPEN_ALWAYS;
    else if ((flags & O_TRUNC) != 0)
        disposition = TRUNCATE_EXISTING;

    HANDLE handle = CreateFileA(resolved, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, disposition,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return FailWithLastError();
    int descriptor = AddDescriptor(handle, flags);
    if (descriptor < 0)
        CloseHandle(handle);
    return descriptor;
}

namespace {

// Converts the wide text to UTF-8 in narrow (size bytes); false with errno set when it is not UTF-16 (EILSEQ) or does
// not fit (ENAMETOOLONG).
bool ConvertToUTF8(const wchar_t *text, char *narrow, int size)
{
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, narrow, size, nullptr, nullptr) != 0)
        return true;
    errno = GetLastError() == ERROR_INSUFFICIENT_BUFFER ? ENAMETOOLONG : EILSEQ;
    return false;
}

}  // namespace

// open with a wide-character path, converted to UTF-8.
extern "C" int _wopen(const wchar_t *path, int flags, ...)
{
    char narrow[MAX_PATH];
    if (!ConvertToUTF8(path, narrow, sizeof(narrow)))
        return -1;
    return open(narrow, flags);
}

// fopen with a wide-character path and mode, converted to UTF-8.
extern "C" FILE *_wfopen(const wchar_t *path, const wchar_t *mode)
{
    char narrowPath[MAX_PATH];
    // A mode is a few letters ("r+b", "wx").
    char narrowMode[16];
    if (!ConvertToUTF8(path, narrowPath, sizeof(narrowPath)) || !ConvertToUTF8(mode, narrowMode, sizeof(narrowMode)))
        return nullptr;
    return fopen(narrowPath, narrowMode);
}

extern "C" int creat(const char *path, mode_t mode)
{
    return open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
}

// --- stdio's open modes

// The stdio flags (__SRD, __SWR) of an fopen mode, with the open flags it stores through openFlags; 0 and EINVAL for a
// mode that is not one. It replaces picolibc's (libc/stdio/sflags.c, which fopen, freopen and fdopen call) to add C11's
// exclusive mode: "x" after "w" or "w+" fails the open when the file exists (EEXIST). "b" and other letters are ignored.
extern "C" int __stdio_flags(const char *mode, int *openFlags)
{
    int stdioFlags = 0;
    int flags = 0;
    switch (mode[0]) {
        case 'r':
            stdioFlags = __SRD;
            flags = O_RDONLY;
            break;
        case 'w':
            stdioFlags = __SWR;
            flags = O_WRONLY | O_CREAT | O_TRUNC;
            break;
        case 'a':
            stdioFlags = __SWR;
            flags = O_WRONLY | O_CREAT | O_APPEND;
            break;
        default:
            errno = EINVAL;
            return 0;
    }
    for (const char *letter = mode + 1; *letter != '\0'; letter++) {
        if (*letter == '+') {
            stdioFlags |= __SRD | __SWR;
            flags = (flags & ~O_ACCMODE) | O_RDWR;
        } else if (*letter == 'x' && mode[0] == 'w') {
            flags |= O_EXCL;
        }
    }
    *openFlags = flags;
    return stdioFlags;
}

extern "C" int close(int descriptor)
{
    if (IsConsole(descriptor))
        return 0;
    LockTable();
    if (Descriptor *socket = SocketOf(descriptor); socket != nullptr) {
        int networkSocket = socket->networkSocket;
        socket->used = false;
        UnlockTable();
        return socketOperations->close(networkSocket);
    }
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr) {
        UnlockTable();
        return -1;
    }
    HANDLE handle = file->handle;
    file->used = false;
    UnlockTable();
    return CloseHandle(handle) ? 0 : FailWithLastError();
}

// --- Reading, writing, seeking

extern "C" ssize_t read(int descriptor, void *buffer, size_t length)
{
    if (descriptor == STDIN_FILENO)
        return 0;
    if (Descriptor *socket = SocketOf(descriptor); socket != nullptr)
        return socketOperations->read(socket->networkSocket, buffer, length);
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    DWORD done = 0;
    if (!ReadFile(file->handle, buffer, static_cast<DWORD>(length), &done, nullptr))
        return FailWithLastError();
    return static_cast<ssize_t>(done);
}

extern "C" ssize_t write(int descriptor, const void *buffer, size_t length)
{
    if (descriptor == STDOUT_FILENO || descriptor == STDERR_FILENO) {
        WriteToDebugOutput(static_cast<const char *>(buffer), length);
        return static_cast<ssize_t>(length);
    }
    if (Descriptor *socket = SocketOf(descriptor); socket != nullptr)
        return socketOperations->write(socket->networkSocket, buffer, length);
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    if ((file->flags & O_APPEND) != 0) {
        LARGE_INTEGER zero = {};
        if (!SetFilePointerEx(file->handle, zero, nullptr, FILE_END))
            return FailWithLastError();
    }
    DWORD done = 0;
    if (!WriteFile(file->handle, buffer, static_cast<DWORD>(length), &done, nullptr))
        return FailWithLastError();
    return static_cast<ssize_t>(done);
}

extern "C" off_t lseek(int descriptor, off_t offset, int origin)
{
    if (IsConsole(descriptor))
        return Fail(ESPIPE);
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    DWORD method = origin == SEEK_SET ? FILE_BEGIN : origin == SEEK_CUR ? FILE_CURRENT : FILE_END;
    LARGE_INTEGER distance;
    distance.QuadPart = offset;
    LARGE_INTEGER position;
    if (!SetFilePointerEx(file->handle, distance, &position, method))
        return FailWithLastError();
    return static_cast<off_t>(position.QuadPart);
}

extern "C" long long _lseeki64(int descriptor, long long offset, int origin)
{
    if (IsConsole(descriptor))
        return Fail(ESPIPE);
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    DWORD method = origin == SEEK_SET ? FILE_BEGIN : origin == SEEK_CUR ? FILE_CURRENT : FILE_END;
    LARGE_INTEGER distance;
    distance.QuadPart = offset;
    LARGE_INTEGER position;
    if (!SetFilePointerEx(file->handle, distance, &position, method))
        return FailWithLastError();
    return position.QuadPart;
}

extern "C" int fstat(int descriptor, struct stat *status)
{
    if (IsConsole(descriptor)) {
        memset(status, 0, sizeof(*status));
        status->st_mode = S_IFCHR | 0666;
        return 0;
    }
    if (SocketOf(descriptor) != nullptr) {
        memset(status, 0, sizeof(*status));
        status->st_mode = S_IFSOCK | 0666;
        return 0;
    }
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    BY_HANDLE_FILE_INFORMATION information;
    if (!GetFileInformationByHandle(file->handle, &information))
        return FailWithLastError();
    FillStatus(status, information.dwFileAttributes, information.nFileSizeHigh, information.nFileSizeLow,
               information.ftCreationTime, information.ftLastAccessTime, information.ftLastWriteTime);
    return 0;
}

extern "C" int ftruncate(int descriptor, off_t length)
{
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    LARGE_INTEGER position;
    position.QuadPart = length;
    if (!SetFilePointerEx(file->handle, position, nullptr, FILE_BEGIN) || !SetEndOfFile(file->handle))
        return FailWithLastError();
    return 0;
}

extern "C" int fsync(int descriptor)
{
    if (IsConsole(descriptor))
        return 0;
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    return FlushFileBuffers(file->handle) ? 0 : FailWithLastError();
}

// POSIX pathconf: only _PC_NAME_MAX, the longest name the volume path is on takes (FATX 42, exFAT 255; its
// FileFsAttributeInformation). path is a file or folder that exists.
extern "C" long pathconf(const char *path, int name)
{
    if (name != _PC_NAME_MAX) {
        errno = EINVAL;
        return -1;
    }
    HANDLE handle = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return FailWithLastError();
    // The attributes, then the file system's name: room for 32 characters.
    alignas(FILE_FS_ATTRIBUTE_INFORMATION) unsigned char buffer[sizeof(FILE_FS_ATTRIBUTE_INFORMATION) + 32];
    auto *information = reinterpret_cast<FILE_FS_ATTRIBUTE_INFORMATION *>(buffer);
    IO_STATUS_BLOCK ioStatus;
    NTSTATUS status = NtQueryVolumeInformationFile(handle, &ioStatus, information, sizeof(buffer), FileFsAttributeInformation);
    CloseHandle(handle);
    if (!NT_SUCCESS(status))
        return Fail(EIO);
    return information->MaximumComponentNameLength;
}

extern "C" int isatty(int descriptor)
{
    // The console's descriptors are not terminals either: there is no keyboard behind stdin.
    if (IsConsole(descriptor) || SocketOf(descriptor) != nullptr || FileOf(descriptor) != nullptr)
        errno = ENOTTY;
    return 0;
}

extern "C" int fcntl(int descriptor, int command, ...)
{
    if (IsConsole(descriptor))
        return command == F_GETFL ? (descriptor == STDIN_FILENO ? O_RDONLY : O_WRONLY) : 0;
    if (Descriptor *socket = SocketOf(descriptor); socket != nullptr) {
        if (command != F_SETFL)
            return command == F_GETFL ? socket->flags : 0;
        va_list arguments;
        va_start(arguments, command);
        int flags = va_arg(arguments, int);
        va_end(arguments);
        return SetSocketNonBlocking(socket, (flags & O_NONBLOCK) != 0);
    }
    Descriptor *file = FileOf(descriptor);
    if (file == nullptr)
        return -1;
    switch (command) {
        case F_GETFL:
            return file->flags;
        case F_SETFL: {
            va_list arguments;
            va_start(arguments, command);
            int flags = va_arg(arguments, int);
            va_end(arguments);
            file->flags = (file->flags & O_ACCMODE) | (flags & ~O_ACCMODE);
            return 0;
        }
        case F_GETFD:
        case F_SETFD:
            return 0;
        default:
            return Fail(EINVAL);
    }
}

// ioctl: FIONBIO and FIONREAD for sockets; files and the console have no requests.
extern "C" int ioctl(int descriptor, unsigned long request, void *argument)
{
    Descriptor *socket = SocketOf(descriptor);
    if (socket == nullptr)
        return Fail(IsConsole(descriptor) || FileOf(descriptor) != nullptr ? ENOTTY : EBADF);
    if (request == FIONBIO) {
        if (argument == nullptr)
            return Fail(EFAULT);
        return SetSocketNonBlocking(socket, *static_cast<const int *>(argument) != 0);
    }
    return socketOperations->control(socket->networkSocket, request, argument);
}

// --- Sockets in the table

namespace xodk::runtime::c {

void SetSocketOperations(const SocketOperations *operations)
{
    socketOperations = operations;
}

int AddSocketDescriptor(int networkSocket)
{
    LockTable();
    for (int descriptor = CONSOLE_DESCRIPTORS; descriptor < DESCRIPTOR_COUNT; descriptor++) {
        if (!descriptors[descriptor].used) {
            descriptors[descriptor] = {INVALID_HANDLE_VALUE, networkSocket, O_RDWR, true, true};
            UnlockTable();
            return descriptor;
        }
    }
    UnlockTable();
    errno = EMFILE;
    return -1;
}

int NetworkSocketOf(int descriptor)
{
    if (Descriptor *socket = SocketOf(descriptor); socket != nullptr)
        return socket->networkSocket;
    errno = IsConsole(descriptor) || FileOf(descriptor) != nullptr ? ENOTSOCK : EBADF;
    return -1;
}

bool IsOpenDescriptor(int descriptor)
{
    return IsConsole(descriptor) || (descriptor >= 0 && descriptor < DESCRIPTOR_COUNT && descriptors[descriptor].used);
}

bool IsNonBlockingSocket(int descriptor)
{
    Descriptor *socket = SocketOf(descriptor);
    return socket != nullptr && (socket->flags & O_NONBLOCK) != 0;
}

}  // namespace xodk::runtime::c

// --- What a title cannot do

extern "C" int dup(int)
{
    return Fail(ENOSYS);
}

extern "C" int dup2(int, int)
{
    return Fail(ENOSYS);
}

extern "C" int pipe(int[2])
{
    return Fail(ENOSYS);
}

extern "C" pid_t fork(void)
{
    return Fail(ENOSYS);
}

extern "C" int execve(const char *, char *const[], char *const[])
{
    return Fail(ENOSYS);
}

extern "C" pid_t waitpid(pid_t, int *, int)
{
    return Fail(ECHILD);
}

extern "C" pid_t getpid(void)
{
    return 1;
}

extern "C" uid_t getuid(void)
{
    return 0;
}

extern "C" int sigprocmask(int, const sigset_t *, sigset_t *old)
{
    if (old != nullptr)
        memset(old, 0, sizeof(*old));
    return 0;
}

extern "C" int tcgetattr(int, struct termios *)
{
    return Fail(ENOTTY);
}

extern "C" int tcsetattr(int, int, const struct termios *)
{
    return Fail(ENOTTY);
}

// --- MSVC names

extern "C" intptr_t _get_osfhandle(int descriptor)
{
    Descriptor *file = FileOf(descriptor);
    return file != nullptr ? reinterpret_cast<intptr_t>(file->handle) : -1;
}

extern "C" int _open_osfhandle(intptr_t handle, int flags)
{
    return AddDescriptor(reinterpret_cast<HANDLE>(handle), flags);
}

extern "C" int _getdrive(void)
{
    char directory[MAX_PATH];
    GetCurrentDirectoryA(sizeof(directory), directory);
    char drive = directory[0];
    return (drive >= 'a' ? drive - 'a' : drive - 'A') + 1;
}

extern "C" int _chdrive(int drive)
{
    char root[] = {static_cast<char>('A' + drive - 1), ':', '\\', '\0'};
    return chdir(root);
}

// --- Finding files

namespace {

void FillFindData(struct _finddata_t *data, const WIN32_FIND_DATAA &found)
{
    data->attrib = found.dwFileAttributes;
    data->time_create = TimeOf(found.ftCreationTime);
    data->time_access = TimeOf(found.ftLastAccessTime);
    data->time_write = TimeOf(found.ftLastWriteTime);
    data->size = found.nFileSizeLow;
    strncpy(data->name, found.cFileName, sizeof(data->name) - 1);
    data->name[sizeof(data->name) - 1] = '\0';
}

}  // namespace

extern "C" intptr_t _findfirst(const char *pattern, struct _finddata_t *data)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(pattern, resolved))
        return -1;
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(resolved, &found);
    if (search == INVALID_HANDLE_VALUE)
        return FailWithLastError();
    FillFindData(data, found);
    return reinterpret_cast<intptr_t>(search);
}

extern "C" int _findnext(intptr_t search, struct _finddata_t *data)
{
    WIN32_FIND_DATAA found;
    if (!FindNextFileA(reinterpret_cast<HANDLE>(search), &found))
        return FailWithLastError();
    FillFindData(data, found);
    return 0;
}

extern "C" int _findclose(intptr_t search)
{
    return FindClose(reinterpret_cast<HANDLE>(search)) ? 0 : FailWithLastError();
}

// --- Directories read entry by entry

namespace {

// What follows a DIR in its allocation: the search over the directory (INVALID_HANDLE_VALUE: none open, as for an
// empty directory), whether an entry found by the search waits in the DIR's dirent to be returned, and the pattern the
// search was made with, for rewinddir. picolibc's DIR has no place for them.
struct DirectorySearch {
    HANDLE search;
    bool entryWaits;
    char pattern[MAX_PATH];
};

DirectorySearch *SearchOf(DIR *directory)
{
    return reinterpret_cast<DirectorySearch *>(directory + 1);
}

void FillEntry(struct dirent *entry, const WIN32_FIND_DATAA &found)
{
    entry->d_ino = 0;
    entry->d_type = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? DT_DIR : DT_REG;
    strncpy(entry->d_name, found.cFileName, sizeof(entry->d_name) - 1);
    entry->d_name[sizeof(entry->d_name) - 1] = '\0';
}

// Starts the search at the directory's first entry; false with errno set when the directory cannot be read. A directory
// with nothing in it has no search and no entry.
bool StartSearch(DIR *directory)
{
    DirectorySearch *search = SearchOf(directory);
    WIN32_FIND_DATAA found;
    search->search = FindFirstFileA(search->pattern, &found);
    search->entryWaits = search->search != INVALID_HANDLE_VALUE;
    if (search->entryWaits) {
        FillEntry(&directory->dirent, found);
        return true;
    }
    DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES)
        return true;
    errno = ErrnoOf(error);
    return false;
}

}  // namespace

extern "C" DIR *opendir(const char *path)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return nullptr;
    DWORD attributes = GetFileAttributesA(resolved);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        FailWithLastError();
        return nullptr;
    }
    size_t length = strlen(resolved);
    bool separated = length > 0 && (resolved[length - 1] == '\\' || resolved[length - 1] == '/');
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || length + 3 > MAX_PATH) {
        errno = (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ? ENOTDIR : ENAMETOOLONG;
        return nullptr;
    }
    auto *directory = static_cast<DIR *>(calloc(1, sizeof(DIR) + sizeof(DirectorySearch)));
    if (directory == nullptr) {
        errno = ENOMEM;
        return nullptr;
    }
    directory->fd = -1;
    snprintf(SearchOf(directory)->pattern, MAX_PATH, separated ? "%s*" : "%s\\*", resolved);
    if (!StartSearch(directory)) {
        free(directory);
        return nullptr;
    }
    return directory;
}

// The next entry, or null at the end (errno as it was) or on an error (errno set). The entry is the DIR's own: the next
// call overwrites it.
extern "C" struct dirent *readdir(DIR *directory)
{
    DirectorySearch *search = SearchOf(directory);
    if (search->entryWaits) {
        search->entryWaits = false;
        return &directory->dirent;
    }
    if (search->search == INVALID_HANDLE_VALUE)
        return nullptr;
    WIN32_FIND_DATAA found;
    if (!FindNextFileA(search->search, &found)) {
        DWORD error = GetLastError();
        if (error != ERROR_NO_MORE_FILES)
            errno = ErrnoOf(error);
        return nullptr;
    }
    FillEntry(&directory->dirent, found);
    return &directory->dirent;
}

extern "C" void rewinddir(DIR *directory)
{
    DirectorySearch *search = SearchOf(directory);
    if (search->search != INVALID_HANDLE_VALUE)
        FindClose(search->search);
    int saved = errno;
    if (!StartSearch(directory))
        errno = saved;
}

extern "C" int closedir(DIR *directory)
{
    DirectorySearch *search = SearchOf(directory);
    if (search->search != INVALID_HANDLE_VALUE)
        FindClose(search->search);
    free(directory);
    return 0;
}

// --- Space, times, attributes and length by path

extern "C" int statvfs(const char *__restrict path, struct statvfs *__restrict status)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    // The drive's root: "E:\".
    char root[4] = {resolved[0], ':', '\\', '\0'};
    DWORD sectorsPerCluster = 0;
    DWORD bytesPerSector = 0;
    DWORD freeClusters = 0;
    DWORD totalClusters = 0;
    if (resolved[1] != ':') {
        errno = ENOENT;
        return -1;
    }
    if (!GetDiskFreeSpaceA(root, &sectorsPerCluster, &bytesPerSector, &freeClusters, &totalClusters))
        return FailWithLastError();
    *status = {};
    status->f_bsize = sectorsPerCluster * bytesPerSector;
    status->f_frsize = status->f_bsize;
    status->f_blocks = totalClusters;
    status->f_bfree = freeClusters;
    status->f_bavail = freeClusters;
    status->f_namemax = NAME_MAX;
    return 0;
}

namespace {

// The kernel's file time for a time_t (the reverse of TimeOf) with microseconds past it.
FILETIME FileTimeOf(time_t seconds, long microseconds)
{
    constexpr long long TICKS_TO_1970 = 116'444'736'000'000'000LL;
    long long ticks = static_cast<long long>(seconds) * 10'000'000 + static_cast<long long>(microseconds) * 10 + TICKS_TO_1970;
    return FILETIME{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
}

// Sets path's last access and last write times (a file or a directory).
int SetTimes(const char *path, const FILETIME &accessed, const FILETIME &written)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    HANDLE file = CreateFileA(resolved, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return FailWithLastError();
    bool set = SetFileTime(file, nullptr, &accessed, &written);
    DWORD error = GetLastError();
    CloseHandle(file);
    if (!set) {
        errno = ErrnoOf(error);
        return -1;
    }
    return 0;
}

FILETIME FileTimeNow()
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return now;
}

}  // namespace

// times null: both become the time now.
extern "C" int utime(const char *path, const struct utimbuf *times)
{
    if (times == nullptr)
        return SetTimes(path, FileTimeNow(), FileTimeNow());
    return SetTimes(path, FileTimeOf(times->actime, 0), FileTimeOf(times->modtime, 0));
}

extern "C" int utimes(const char *path, const struct timeval times[2])
{
    if (times == nullptr)
        return SetTimes(path, FileTimeNow(), FileTimeNow());
    return SetTimes(path, FileTimeOf(times[0].tv_sec, times[0].tv_usec), FileTimeOf(times[1].tv_sec, times[1].tv_usec));
}

// The console's file systems keep one permission, read-only: mode without the owner's write bit sets it, with it
// clears it.
extern "C" int chmod(const char *path, mode_t mode)
{
    char resolved[MAX_PATH];
    if (!ResolvePath(path, resolved))
        return -1;
    DWORD attributes = GetFileAttributesA(resolved);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return FailWithLastError();
    DWORD changed = (mode & S_IWUSR) != 0 ? attributes & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY) : attributes | FILE_ATTRIBUTE_READONLY;
    if (changed != attributes && !SetFileAttributesA(resolved, changed))
        return FailWithLastError();
    return 0;
}

extern "C" int truncate(const char *path, off_t length)
{
    int descriptor = open(path, O_WRONLY);
    if (descriptor < 0)
        return -1;
    int result = ftruncate(descriptor, length);
    int saved = errno;
    close(descriptor);
    errno = saved;
    return result;
}
