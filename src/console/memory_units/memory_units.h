// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/console/memory_units.hpp>: memory units. Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <xodk/console/storage.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_MEMORY_UNIT_SECTOR_BYTES 512
#define XODK_MEMORY_UNIT_MAX_UNITS 8

// A connected unit (xodk::console::memory_units::MemoryUnit): slot is 'A', 'B' or 0; sector_count is 0 until the unit's
// size is known (xodk_memory_unit_read_capacity, or any access).
typedef struct xodk_memory_unit {
    uint32_t id;
    int port;
    char slot;
    uint32_t sector_count;
    uint16_t vendor_id;
    uint16_t product_id;
} xodk_memory_unit;

typedef enum xodk_memory_unit_access_result {
    XODK_MEMORY_UNIT_ACCESS_SUCCESS = 0,
    XODK_MEMORY_UNIT_ACCESS_NOT_CONNECTED = 1,
    XODK_MEMORY_UNIT_ACCESS_OUT_OF_RANGE = 2,
    XODK_MEMORY_UNIT_ACCESS_DEVICE_ERROR = 3,
    XODK_MEMORY_UNIT_ACCESS_TIMED_OUT = 4,
    XODK_MEMORY_UNIT_ACCESS_OUT_OF_MEMORY = 5,
} xodk_memory_unit_access_result;

typedef enum xodk_memory_unit_read_file_result {
    XODK_MEMORY_UNIT_READ_FILE_SUCCESS = 0,
    XODK_MEMORY_UNIT_READ_FILE_NOT_FOUND = 1,
    XODK_MEMORY_UNIT_READ_FILE_IS_A_FOLDER = 2,
    XODK_MEMORY_UNIT_READ_FILE_TOO_LARGE = 3,
    XODK_MEMORY_UNIT_READ_FILE_NOT_FATX = 4,
    XODK_MEMORY_UNIT_READ_FILE_FAILED = 5,
} xodk_memory_unit_read_file_result;

void xodk_memory_units_start(void);
// Writes up to capacity connected units into units; returns how many there are (which may be more than capacity). Sends
// nothing to the units and never waits: safe to call every frame. The calls below wait for the unit.
size_t xodk_memory_units_list(xodk_memory_unit *units, size_t capacity);
const char *xodk_memory_unit_describe_access_result(xodk_memory_unit_access_result result);
const char *xodk_memory_unit_describe_read_file_result(xodk_memory_unit_read_file_result result);
// Sets *sector_count to the unit's size, asking the unit when it is not known yet.
xodk_memory_unit_access_result xodk_memory_unit_read_capacity(uint32_t unit_id, uint32_t *sector_count);
xodk_memory_unit_access_result xodk_memory_unit_read_sectors(uint32_t unit_id, uint32_t first_sector, uint32_t sector_count, void *buffer);
// Raw writes: keeping the unit's FATX volume whole is the caller's responsibility.
xodk_memory_unit_access_result xodk_memory_unit_write_sectors(uint32_t unit_id, uint32_t first_sector, uint32_t sector_count,
                                                              const void *buffer);
xodk_console_list_result xodk_memory_unit_list_directory(uint32_t unit_id, const char *path, xodk_console_directory_visitor visit,
                                                         void *context);
// Reads the whole file at path into buffer (capacity bytes) and sets *size to its length; TOO_LARGE when it does not fit,
// with *size set to the file's size so a buffer that holds it can be passed again.
xodk_memory_unit_read_file_result xodk_memory_unit_read_file(uint32_t unit_id, const char *path, void *buffer, size_t capacity, size_t *size);
const char *xodk_memory_unit_last_failure(void);
const char *xodk_memory_unit_last_note(void);
bool xodk_memory_unit_is_layout_found_by_search(uint32_t unit_id);

#ifdef __cplusplus
}
#endif
