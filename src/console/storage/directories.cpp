// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A folder's entries, the mapped drives and their space, on XODK's Win32 layer (FindFirstFileA and friends,
// GetLogicalDrives, GetDiskFreeSpaceExA).

#include <cstring>
#include <xodk/console/storage.hpp>
#include <string>
#include <windows.h>

namespace xodk::console::storage {

namespace {

// The search pattern for every entry of the folder at path: the path with a closing backslash, then "*.*" (every entry,
// with or without a dot).
std::string PatternFor(const char *path)
{
    std::string pattern = path;
    if (pattern.empty() || pattern.back() != '\\')
        pattern += '\\';
    pattern += "*.*";
    return pattern;
}

// Why a search could not start: the folder's own attributes tell a file from a missing path.
ListResult ResultForFailedSearch(const char *path)
{
    std::string folder = path;
    while (folder.size() > 3 && folder.back() == '\\')
        folder.pop_back();
    DWORD attributes = GetFileAttributesA(folder.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return ListResult::NOT_FOUND;
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
        return ListResult::NOT_A_FOLDER;
    return ListResult::FAILED;
}

// A file time (100 ns ticks since 1601, UTC) in seconds since 1970; 0 for no time.
int64_t SecondsSince1970(const FILETIME &time)
{
    constexpr uint64_t TICKS_TO_1970 = 116'444'736'000'000'000ULL;
    constexpr uint64_t TICKS_PER_SECOND = 10'000'000;
    uint64_t ticks = (static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    if (ticks <= TICKS_TO_1970)
        return 0;
    return static_cast<int64_t>((ticks - TICKS_TO_1970) / TICKS_PER_SECOND);
}

}  // namespace

std::string GetMountedDriveLetters()
{
    std::string letters;
    DWORD driveBits = GetLogicalDrives();
    for (int letter = 0; letter < 26; letter++) {
        if ((driveBits & (1u << letter)) != 0)
            letters += static_cast<char>('A' + letter);
    }
    return letters;
}

std::optional<DriveSpace> GetDriveSpace(const char *path)
{
    // A drive letter alone names the drive's top folder.
    std::string folder = path;
    if (folder.size() == 2 && folder[1] == ':')
        folder += '\\';
    ULARGE_INTEGER freeBytes;
    ULARGE_INTEGER totalBytes;
    if (!GetDiskFreeSpaceExA(folder.c_str(), &freeBytes, &totalBytes, nullptr))
        return std::nullopt;
    // The cluster's size is the drive's, asked of its top folder.
    DWORD sectorsPerCluster = 0;
    DWORD bytesPerSector = 0;
    DWORD freeClusters = 0;
    DWORD totalClusters = 0;
    char fullPath[MAX_PATH];
    char root[4] = "?:\\";
    if (GetFullPathNameA(folder.c_str(), sizeof(fullPath), fullPath, nullptr) != 0 && fullPath[1] == ':')
        root[0] = fullPath[0];
    if (!GetDiskFreeSpaceA(root, &sectorsPerCluster, &bytesPerSector, &freeClusters, &totalClusters))
        sectorsPerCluster = 0;
    return DriveSpace{freeBytes.QuadPart, totalBytes.QuadPart, sectorsPerCluster * bytesPerSector};
}

const char *DescribeListResult(ListResult result)
{
    switch (result) {
    case ListResult::SUCCESS:
        return "success";
    case ListResult::NOT_FOUND:
        return "the folder does not exist";
    case ListResult::NOT_A_FOLDER:
        return "the path is a file, not a folder";
    case ListResult::FAILED:
        return "the device could not be read";
    }
    return "unknown result";
}

ListResult ListDirectory(const char *path, std::vector<DirectoryEntry> *entries)
{
    entries->clear();
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(PatternFor(path).c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        bool nothingFound = GetLastError() == ERROR_FILE_NOT_FOUND;
        ListResult result = ResultForFailedSearch(path);
        // A folder that exists but has nothing to find is empty, which is a success.
        if (nothingFound && result == ListResult::FAILED)
            return ListResult::SUCCESS;
        return result;
    }
    do {
        if (strcmp(found.cFileName, ".") == 0 || strcmp(found.cFileName, "..") == 0)
            continue;
        bool isDirectory = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        uint64_t size = isDirectory ? 0 : (static_cast<uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
        entries->push_back({found.cFileName, size, isDirectory, (found.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0,
                            (found.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0, SecondsSince1970(found.ftLastWriteTime)});
    } while (FindNextFileA(search, &found));
    bool finished = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search);
    if (!finished) {
        entries->clear();
        return ListResult::FAILED;
    }
    return ListResult::SUCCESS;
}

bool DeleteTree(const char *path)
{
    std::string target = path;
    while (target.size() > 3 && target.back() == '\\')
        target.pop_back();
    DWORD attributes = GetFileAttributesA(target.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || target.size() <= 3)
        return false;
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
        return DeleteFileA(target.c_str()) != 0;
    std::vector<DirectoryEntry> entries;
    bool deleted = ListDirectory(target.c_str(), &entries) == ListResult::SUCCESS;
    for (const DirectoryEntry &entry : entries)
        deleted = DeleteTree((target + "\\" + entry.name).c_str()) && deleted;
    return RemoveDirectoryA(target.c_str()) != 0 && deleted;
}

}  // namespace xodk::console::storage
