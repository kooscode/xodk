// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/title/title.hpp>: the running title and the titles it starts. Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum xodk_title_launch_kind {
    XODK_TITLE_LAUNCH_KIND_BY_TITLE = 0,
    XODK_TITLE_LAUNCH_KIND_BY_DASHBOARD = 2,
    XODK_TITLE_LAUNCH_KIND_UNKNOWN = 0xFFFFFFFF,
} xodk_title_launch_kind;

typedef enum xodk_title_dashboard_page {
    XODK_TITLE_DASHBOARD_PAGE_MAIN = 0,
    XODK_TITLE_DASHBOARD_PAGE_ERROR = 1,
    XODK_TITLE_DASHBOARD_PAGE_SAVED_GAMES = 2,
    XODK_TITLE_DASHBOARD_PAGE_SETTINGS = 3,
    XODK_TITLE_DASHBOARD_PAGE_MUSIC = 4,
    XODK_TITLE_DASHBOARD_PAGE_NETWORK = 6,
} xodk_title_dashboard_page;

typedef enum xodk_title_disc_image_result {
    XODK_TITLE_DISC_IMAGE_SUCCESS = 0,
    XODK_TITLE_DISC_IMAGE_INVALID_PATH = 1,
    XODK_TITLE_DISC_IMAGE_NOT_FOUND = 2,
    XODK_TITLE_DISC_IMAGE_NO_DEVICE = 3,
    XODK_TITLE_DISC_IMAGE_FAILED = 4,
} xodk_title_disc_image_result;

typedef enum xodk_title_disc_state {
    XODK_TITLE_DISC_STATE_TITLE = 0,
    XODK_TITLE_DISC_STATE_DVD_MOVIE = 1,
    XODK_TITLE_DISC_STATE_UNKNOWN_DISC = 2,
    XODK_TITLE_DISC_STATE_NO_DISC = 3,
    XODK_TITLE_DISC_STATE_NOT_READY = 4,
    XODK_TITLE_DISC_STATE_UNREADABLE = 5,
    XODK_TITLE_DISC_STATE_READ_ERROR = 6,
} xodk_title_disc_state;

#define XODK_TITLE_LAUNCH_DATA_BYTES 3072
#define XODK_TITLE_LAUNCH_PAGE_BYTES 4096
#define XODK_TITLE_NAME_CHARACTERS 40

// One section of the running title's image (xodk::title::Section).
typedef struct xodk_title_section {
    const char *name;
    void *address;
    size_t size;
} xodk_title_section;

uint32_t xodk_title_get_id(void);
// Writes the title's UTF-16 name and a terminator into name (XODK_TITLE_NAME_CHARACTERS + 1 units); returns its length.
size_t xodk_title_get_name(uint16_t *name);
bool xodk_title_get_image_path(char *path, size_t size);
bool xodk_title_find_section(const char *name, xodk_title_section *section);
xodk_title_launch_kind xodk_title_get_launch_data(const uint8_t **data);
bool xodk_title_launch(const char *path, const void *data);
// LaunchTitle with a LaunchPage: the launch with launch_data_type and title_id in the launch data page's header and size
// bytes of launch_data (null for none) at the start of its data area; false, with the title still running, when size is
// more than XODK_TITLE_LAUNCH_DATA_BYTES or no file is at xbe_path.
bool xodk_title_launch_with_page(const char *xbe_path, uint32_t launch_data_type, uint32_t title_id, const void *launch_data, size_t size);
__attribute__((noreturn)) void xodk_title_launch_dashboard(xodk_title_dashboard_page page);
const char *xodk_title_describe_disc_image_result(xodk_title_disc_image_result result);
xodk_title_disc_image_result xodk_title_mount_disc_image(const char *path);
xodk_title_disc_image_result xodk_title_unmount_disc_image(void);
const char *xodk_title_describe_disc_state(xodk_title_disc_state state);
xodk_title_disc_state xodk_title_check_disc(void);
uint32_t xodk_title_get_tray_change_count(void);
// CopyLaunchPage: copies the launch data page this title was handed into page (XODK_TITLE_LAUNCH_PAGE_BYTES); false when
// it was handed none.
bool xodk_title_copy_launch_page(uint8_t *page);
// RelaunchWithPage: page (XODK_TITLE_LAUNCH_PAGE_BYTES) handed on unchanged; returns only on failure.
bool xodk_title_relaunch_with_page(const uint8_t *page);
__attribute__((noreturn)) void xodk_title_launch_disc(void);
// The XBE's title name as UTF-8 in name (size bytes, NUL-terminated); false when it names none.
bool xodk_title_read_title_name(const char *xbe_path, char *name, size_t size);
// LaunchTitleAndReturn: the launch with the caller's path noted for xodk_title_return_to_caller.
bool xodk_title_launch_title_and_return(const char *path, const void *data);
// The caller's kernel path in path (size bytes); false when this title has no caller.
bool xodk_title_get_caller_path(char *path, size_t size);
__attribute__((noreturn)) void xodk_title_return_to_caller(void);
typedef void (*xodk_title_exit_step)(void);
void xodk_title_add_exit_step(xodk_title_exit_step step);
void xodk_title_run_exit_steps(void);
__attribute__((noreturn)) void xodk_title_reboot(void);
__attribute__((noreturn)) void xodk_title_quick_reboot(void);
__attribute__((noreturn)) void xodk_title_reset_console(void);
__attribute__((noreturn)) void xodk_title_power_off(void);

#ifdef __cplusplus
}
#endif
