// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2020 Kosmas Raptis
// SPDX-FileCopyrightText: 2021 GXTX
// SPDX-FileCopyrightText: 2026 XODK contributors

// Drives, folders and volumes: mapping drive letters to devices and partitions, listing the mapped drives and a folder's
// entries, a drive's free and total space, and formatting a partition as FATX. A title starts with D: mapped to its own folder. Files themselves are read
// and written with the C and C++ libraries (fopen, std::fstream) by drive path, "E:\Saves\slot1.bin". The C API is
// <xodk/console/storage.h>.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace xodk::console::storage {

// The cluster size FormatFATXVolume uses when given 0: 16 KB, as the dashboard formats.
inline constexpr uint32_t DEFAULT_CLUSTER_BYTES = 16384;

// Whether driveLetter ('A' to 'Z', either case) is mapped to a device.
[[nodiscard]] bool IsDriveMounted(char driveLetter);

// The letters of the mapped drives in order, "CDE" when C:, D: and E: are mapped.
[[nodiscard]] std::string GetMountedDriveLetters();

// Maps driveLetter to devicePath, a kernel object path ("\Device\Harddisk0\Partition1\"). Fails if the letter is taken.
[[nodiscard]] bool MountDrive(char driveLetter, const char *devicePath);

// Removes driveLetter's mapping.
[[nodiscard]] bool UnmountDrive(char driveLetter);

// The kernel object path driveLetter is mapped to ("\Device\Harddisk0\Partition1", D: of a title in a folder
// "\Device\Harddisk0\Partition1\Apps\Demo"); empty when the letter is not mapped.
[[nodiscard]] std::string GetDriveTarget(char driveLetter);

// What the start-up did to D:, to show when a title's own file does not open: "D: is \Device\...\folder", "D: is the
// disc", or why D: could not be mapped.
[[nodiscard]] const char *DescribeTitleDrive();

// Writes an empty FATX file system to volumePath ("\Device\Harddisk0\Partition6"), with clusters of bytesPerCluster
// (0: DEFAULT_CLUSTER_BYTES; at least one page). Everything on the volume is lost.
[[nodiscard]] bool FormatFATXVolume(const char *volumePath, uint32_t bytesPerCluster);

// The space of the volume a drive is on, in bytes.
struct DriveSpace {
    uint64_t freeBytes;   // what new files can still take
    uint64_t totalBytes;  // the volume's size, in whole clusters
    uint32_t clusterBytes;  // a cluster: a file takes a whole number of them on the disk
};

// The free and total space of the volume path is on: a drive ("E:" or "E:\") or a folder on it ("E:\UDATA"). Empty
// when the drive is not mapped, the folder does not exist or the volume cannot be read.
[[nodiscard]] std::optional<DriveSpace> GetDriveSpace(const char *path);

// Maps the hard disk's partitions that exist to their usual letters, where the letter is still free: E: (partition 1),
// C: (2), X:, Y:, Z: (the caches, 3 to 5), F: (6) and G: (7). A partition the kernel does not have, or cannot mount
// (no file system it knows), is left out. Returns the letters of every hard disk drive mapped afterwards, "CEFXYZ".
[[nodiscard]] std::string MountHardDiskDrives();

// The name of the file system the volume path is on: "FATX" on a stock hard disk, "exFAT" on an OXOS exFAT disk (newer
// OXOS names it so; older OXOS, or its show_exfat_as_fatx setting, reports "FATX" but takes names of up to 255
// characters where FATX takes 42, which tells it apart), or
// what the driver reports for other volumes ("GDFX" for a disc in xemu). Empty when it cannot be told. On an exFAT
// disk, C:, E: and F: are folders of one volume and share its free space; X:, Y: and Z: report the retail cache size.
[[nodiscard]] std::string GetFileSystemName(const char *path);

// One entry of a folder: a file or a folder in it.
struct DirectoryEntry {
    std::string name; // the entry's own name, without the folder's path
    uint64_t size;    // in bytes; 0 for a folder
    bool isDirectory;
    bool isReadOnly;
    bool isHidden;
    int64_t lastWriteTime;  // when it was last written, in seconds since 1970 (UTC); 0 when the file system has no time
};

enum class ListResult : uint32_t {
    SUCCESS = 0,
    NOT_FOUND = 1,     // the folder (or its drive) does not exist
    NOT_A_FOLDER = 2,  // the path names a file
    FAILED = 3,        // the device could not be read
};

[[nodiscard]] const char *DescribeListResult(ListResult result);

// The entries of the folder at path ("E:\Saves", with or without a closing backslash; "C:\" for a drive's top), in the
// order the file system keeps them, without "." and "..". entries is replaced; on failure it is left empty.
[[nodiscard]] ListResult ListDirectory(const char *path, std::vector<DirectoryEntry> *entries);

// Deletes the file or folder at path ("E:\Saves\old") and, for a folder, everything in it. False when something
// could not be deleted (what could be is gone) or path does not exist; a drive's top folder is never deleted.
[[nodiscard]] bool DeleteTree(const char *path);

}  // namespace xodk::console::storage
