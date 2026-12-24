// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/console/storage.hpp>: drives and volumes. Each function calls its C++ twin and returns what it does.

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_CONSOLE_DEFAULT_CLUSTER_BYTES 16384

// One entry of a folder (xodk::console::storage::DirectoryEntry); name is valid during the visitor's call only.
typedef struct xodk_console_directory_entry {
    const char *name;
    uint64_t size;
    bool is_directory;
    bool is_read_only;
    bool is_hidden;
    int64_t last_write_time;
} xodk_console_directory_entry;

// The space of the volume a drive is on, in bytes (xodk::console::storage::DriveSpace).
typedef struct xodk_console_drive_space {
    uint64_t free_bytes;
    uint64_t total_bytes;
    uint32_t cluster_bytes;  // a file takes a whole number of clusters on the disk
} xodk_console_drive_space;

typedef enum xodk_console_list_result {
    XODK_CONSOLE_LIST_RESULT_SUCCESS = 0,
    XODK_CONSOLE_LIST_RESULT_NOT_FOUND = 1,
    XODK_CONSOLE_LIST_RESULT_NOT_A_FOLDER = 2,
    XODK_CONSOLE_LIST_RESULT_FAILED = 3,
} xodk_console_list_result;

// Called once per entry; returning false stops the listing.
typedef bool (*xodk_console_directory_visitor)(const xodk_console_directory_entry *entry, void *context);

bool xodk_console_is_drive_mounted(char drive_letter);
// Writes the mapped drives' letters ("CDE") and a terminator into letters (size bytes; 27 always fit); returns their count.
size_t xodk_console_get_mounted_drive_letters(char *letters, size_t size);
const char *xodk_console_describe_list_result(xodk_console_list_result result);
xodk_console_list_result xodk_console_list_directory(const char *path, xodk_console_directory_visitor visit, void *context);
bool xodk_console_mount_drive(char drive_letter, const char *device_path);
bool xodk_console_unmount_drive(char drive_letter);
// Writes the kernel path drive_letter is mapped to and a terminator into target (size bytes); false, leaving target
// empty, when the letter is not mapped (xodk::console::storage::GetDriveTarget).
bool xodk_console_get_drive_target(char drive_letter, char *target, size_t size);
// Deletes the file or folder at path and everything in it (xodk::console::storage::DeleteTree).
bool xodk_console_delete_tree(const char *path);
// What the start-up did to D: ("D: is \Device\...", "D: is the disc", or why it could not be mapped).
const char *xodk_console_describe_title_drive(void);
bool xodk_console_format_fatx_volume(const char *volume_path, uint32_t bytes_per_cluster);
// The free and total space of the volume path ("E:", "E:\UDATA") is on; false, leaving space as it was, when it cannot
// be told.
bool xodk_console_get_drive_space(const char *path, xodk_console_drive_space *space);
// Maps the hard disk's partitions that exist to E:, C:, X:, Y:, Z:, F: and G: where free; writes the hard disk drives'
// letters and a terminator into letters (size bytes; 8 always fit) and returns their count.
size_t xodk_console_mount_hard_disk_drives(char *letters, size_t size);
// Writes the file system name of the volume path is on ("FATX", "exFAT") and a terminator into name (size bytes);
// false, leaving name empty, when it cannot be told.
bool xodk_console_get_file_system_name(const char *path, char *name, size_t size);

#ifdef __cplusplus
}
#endif
