// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title area's C API (src/title/title.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md section 8). The C enums carry the C++ enums' values, checked here.

#include <algorithm>
#include <cstring>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <xodk/title/title.h>
#include <xodk/title/title.hpp>

using namespace xodk;

static_assert(XODK_TITLE_LAUNCH_DATA_BYTES == title::LAUNCH_DATA_BYTES);
static_assert(XODK_TITLE_LAUNCH_PAGE_BYTES == title::LAUNCH_PAGE_BYTES);
static_assert(XODK_TITLE_LAUNCH_KIND_BY_TITLE == static_cast<uint32_t>(title::LaunchKind::BY_TITLE));
static_assert(XODK_TITLE_LAUNCH_KIND_BY_DASHBOARD == static_cast<uint32_t>(title::LaunchKind::BY_DASHBOARD));
static_assert(XODK_TITLE_LAUNCH_KIND_UNKNOWN == static_cast<uint32_t>(title::LaunchKind::UNKNOWN));
static_assert(XODK_TITLE_DISC_IMAGE_SUCCESS == static_cast<uint32_t>(title::DiscImageResult::SUCCESS));
static_assert(XODK_TITLE_DISC_IMAGE_INVALID_PATH == static_cast<uint32_t>(title::DiscImageResult::INVALID_PATH));
static_assert(XODK_TITLE_DISC_IMAGE_NOT_FOUND == static_cast<uint32_t>(title::DiscImageResult::NOT_FOUND));
static_assert(XODK_TITLE_DISC_IMAGE_NO_DEVICE == static_cast<uint32_t>(title::DiscImageResult::NO_DEVICE));
static_assert(XODK_TITLE_DISC_IMAGE_FAILED == static_cast<uint32_t>(title::DiscImageResult::FAILED));
static_assert(XODK_TITLE_DISC_STATE_TITLE == static_cast<uint32_t>(title::DiscState::TITLE));
static_assert(XODK_TITLE_DISC_STATE_DVD_MOVIE == static_cast<uint32_t>(title::DiscState::DVD_MOVIE));
static_assert(XODK_TITLE_DISC_STATE_UNKNOWN_DISC == static_cast<uint32_t>(title::DiscState::UNKNOWN_DISC));
static_assert(XODK_TITLE_DISC_STATE_NO_DISC == static_cast<uint32_t>(title::DiscState::NO_DISC));
static_assert(XODK_TITLE_DISC_STATE_NOT_READY == static_cast<uint32_t>(title::DiscState::NOT_READY));
static_assert(XODK_TITLE_DISC_STATE_UNREADABLE == static_cast<uint32_t>(title::DiscState::UNREADABLE));
static_assert(XODK_TITLE_DISC_STATE_READ_ERROR == static_cast<uint32_t>(title::DiscState::READ_ERROR));
static_assert(XODK_TITLE_DASHBOARD_PAGE_MAIN == static_cast<uint32_t>(title::DashboardPage::MAIN));
static_assert(XODK_TITLE_DASHBOARD_PAGE_ERROR == static_cast<uint32_t>(title::DashboardPage::ERROR));
static_assert(XODK_TITLE_DASHBOARD_PAGE_SAVED_GAMES == static_cast<uint32_t>(title::DashboardPage::SAVED_GAMES));
static_assert(XODK_TITLE_DASHBOARD_PAGE_SETTINGS == static_cast<uint32_t>(title::DashboardPage::SETTINGS));
static_assert(XODK_TITLE_DASHBOARD_PAGE_MUSIC == static_cast<uint32_t>(title::DashboardPage::MUSIC));
static_assert(XODK_TITLE_DASHBOARD_PAGE_NETWORK == static_cast<uint32_t>(title::DashboardPage::NETWORK));

// The running title.

static_assert(XODK_TITLE_NAME_CHARACTERS == title::TITLE_NAME_CHARACTERS);

extern "C" uint32_t xodk_title_get_id(void)
{
    return title::GetTitleId();
}

extern "C" size_t xodk_title_get_name(uint16_t *name)
{
    std::u16string titleName = title::GetTitleName();
    std::copy(titleName.begin(), titleName.end(), name);
    name[titleName.size()] = 0;
    return titleName.size();
}

extern "C" bool xodk_title_get_image_path(char *path, size_t size)
{
    return title::GetImagePath(path, size);
}

static_assert(sizeof(xodk_title_section) == sizeof(title::Section) && offsetof(xodk_title_section, size) == offsetof(title::Section, size));

extern "C" bool xodk_title_find_section(const char *name, xodk_title_section *section)
{
    std::optional<title::Section> found = title::FindSection(name);
    if (!found)
        return false;
    *section = {found->name, found->address, found->size};
    return true;
}

extern "C" xodk_title_launch_kind xodk_title_get_launch_data(const uint8_t **data)
{
    return static_cast<xodk_title_launch_kind>(title::GetLaunchData(data));
}

extern "C" bool xodk_title_launch(const char *path, const void *data)
{
    return title::LaunchTitle(path, data);
}

extern "C" bool xodk_title_launch_with_page(const char *xbe_path, uint32_t launch_data_type, uint32_t title_id, const void *launch_data, size_t size)
{
    return title::LaunchTitle(xbe_path, title::LaunchPage{launch_data_type, title_id, launch_data, size});
}

extern "C" void xodk_title_launch_dashboard(xodk_title_dashboard_page page)
{
    title::LaunchDashboard(static_cast<title::DashboardPage>(page));
}

extern "C" const char *xodk_title_describe_disc_image_result(xodk_title_disc_image_result result)
{
    return title::DescribeDiscImageResult(static_cast<title::DiscImageResult>(result));
}

extern "C" xodk_title_disc_image_result xodk_title_mount_disc_image(const char *path)
{
    return static_cast<xodk_title_disc_image_result>(title::MountDiscImage(path));
}

extern "C" xodk_title_disc_image_result xodk_title_unmount_disc_image(void)
{
    return static_cast<xodk_title_disc_image_result>(title::UnmountDiscImage());
}

extern "C" const char *xodk_title_describe_disc_state(xodk_title_disc_state state)
{
    return title::DescribeDiscState(static_cast<title::DiscState>(state));
}

extern "C" xodk_title_disc_state xodk_title_check_disc(void)
{
    return static_cast<xodk_title_disc_state>(title::CheckDisc());
}

extern "C" void xodk_title_launch_disc(void)
{
    title::LaunchDisc();
}

extern "C" void xodk_title_reboot(void)
{
    title::Reboot();
}

extern "C" void xodk_title_power_off(void)
{
    title::PowerOff();
}

extern "C" void xodk_title_add_exit_step(xodk_title_exit_step step)
{
    title::AddExitStep(step);
}

extern "C" void xodk_title_run_exit_steps(void)
{
    title::RunExitSteps();
}

extern "C" bool xodk_title_read_title_name(const char *xbe_path, char *name, size_t size)
{
    std::string read = title::ReadTitleName(xbe_path);
    if (read.empty() || size == 0)
        return false;
    size_t length = std::min(read.size(), size - 1);
    std::memcpy(name, read.data(), length);
    name[length] = '\0';
    return true;
}

extern "C" void xodk_title_quick_reboot(void)
{
    title::QuickReboot();
}

extern "C" void xodk_title_reset_console(void)
{
    title::ResetConsole();
}

extern "C" bool xodk_title_launch_title_and_return(const char *path, const void *data)
{
    return title::LaunchTitleAndReturn(path, data);
}

extern "C" bool xodk_title_get_caller_path(char *path, size_t size)
{
    std::string caller = title::GetCallerPath();
    if (caller.empty() || size == 0 || caller.size() + 1 > size)
        return false;
    std::memcpy(path, caller.c_str(), caller.size() + 1);
    return true;
}

extern "C" void xodk_title_return_to_caller(void)
{
    title::ReturnToCaller();
}

extern "C" uint32_t xodk_title_get_tray_change_count(void)
{
    return title::GetTrayChangeCount();
}

extern "C" bool xodk_title_copy_launch_page(uint8_t *page)
{
    std::vector<uint8_t> copy = title::CopyLaunchPage();
    if (copy.empty())
        return false;
    std::memcpy(page, copy.data(), copy.size());
    return true;
}

extern "C" bool xodk_title_relaunch_with_page(const uint8_t *page)
{
    return title::RelaunchWithPage(std::span<const uint8_t>(page, title::LAUNCH_PAGE_BYTES));
}
