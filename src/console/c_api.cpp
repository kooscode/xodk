// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The console area's C API (src/console/*/*.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md section 8). The C enums carry the C++ enums' values, checked here.

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <xodk/console/storage.h>
#include <xodk/console/storage.hpp>
#include <xodk/console/saves.h>
#include <xodk/console/saves.hpp>
#include <xodk/console/settings.h>
#include <xodk/console/settings.hpp>
#include <xodk/console/front_panel.h>
#include <xodk/console/front_panel.hpp>
#include <xodk/console/memory_units.h>
#include <xodk/console/memory_units.hpp>
#include <xodk/console/system.h>
#include <xodk/console/system.hpp>

using namespace xodk::console;

static_assert(XODK_CONSOLE_LANGUAGE_UNKNOWN == static_cast<uint32_t>(settings::Language::UNKNOWN));
static_assert(XODK_CONSOLE_LANGUAGE_ENGLISH == static_cast<uint32_t>(settings::Language::ENGLISH));
static_assert(XODK_CONSOLE_LANGUAGE_PORTUGUESE == static_cast<uint32_t>(settings::Language::PORTUGUESE));
static_assert(XODK_CONSOLE_GAME_REGION_NORTH_AMERICA == static_cast<uint32_t>(settings::GameRegion::NORTH_AMERICA));
static_assert(XODK_CONSOLE_GAME_REGION_REST_OF_WORLD == static_cast<uint32_t>(settings::GameRegion::REST_OF_WORLD));
static_assert(static_cast<uint32_t>(XODK_CONSOLE_GAME_REGION_MANUFACTURING) == static_cast<uint32_t>(settings::GameRegion::MANUFACTURING));
static_assert(XODK_CONSOLE_TV_STANDARD_NTSC_M == static_cast<uint32_t>(settings::TvStandard::NTSC_M));
static_assert(XODK_CONSOLE_TV_STANDARD_PAL_M == static_cast<uint32_t>(settings::TvStandard::PAL_M));
static_assert(XODK_CONSOLE_SPEAKERS_SURROUND == static_cast<uint32_t>(settings::SpeakerSetting::SURROUND));
static_assert(XODK_CONSOLE_TIME_ZONE_NAME_CHARACTERS == settings::TIME_ZONE_NAME_CHARACTERS);
static_assert(sizeof(xodk_console_kernel_version) == sizeof(system::KernelVersion));
static_assert(sizeof(xodk_console_temperatures) == sizeof(system::Temperatures));
static_assert(sizeof(xodk_console_processor_times) == sizeof(system::ProcessorTimes));
static_assert(XODK_CONSOLE_DEFAULT_CLUSTER_BYTES == storage::DEFAULT_CLUSTER_BYTES);
static_assert(XODK_CONSOLE_LED_COLOR_OFF == static_cast<uint8_t>(front_panel::LedColor::OFF));
static_assert(XODK_MEMORY_UNIT_SECTOR_BYTES == memory_units::SECTOR_BYTES);
static_assert(XODK_MEMORY_UNIT_MAX_UNITS == memory_units::MAX_UNITS);
static_assert(XODK_MEMORY_UNIT_ACCESS_OUT_OF_MEMORY == static_cast<uint32_t>(memory_units::AccessResult::OUT_OF_MEMORY));
static_assert(XODK_MEMORY_UNIT_READ_FILE_FAILED == static_cast<uint32_t>(memory_units::ReadFileResult::FAILED));
static_assert(XODK_CONSOLE_LED_COLOR_GREEN == static_cast<uint8_t>(front_panel::LedColor::GREEN));
static_assert(XODK_CONSOLE_LED_COLOR_RED == static_cast<uint8_t>(front_panel::LedColor::RED));
static_assert(XODK_CONSOLE_LED_COLOR_ORANGE == static_cast<uint8_t>(front_panel::LedColor::ORANGE));
static_assert(XODK_CONSOLE_LIST_RESULT_SUCCESS == static_cast<uint32_t>(storage::ListResult::SUCCESS));
static_assert(XODK_CONSOLE_LIST_RESULT_NOT_FOUND == static_cast<uint32_t>(storage::ListResult::NOT_FOUND));
static_assert(XODK_CONSOLE_LIST_RESULT_NOT_A_FOLDER == static_cast<uint32_t>(storage::ListResult::NOT_A_FOLDER));
static_assert(XODK_CONSOLE_LIST_RESULT_FAILED == static_cast<uint32_t>(storage::ListResult::FAILED));

// Storage.

extern "C" bool xodk_console_is_drive_mounted(char drive_letter)
{
    return storage::IsDriveMounted(drive_letter);
}

extern "C" bool xodk_console_mount_drive(char drive_letter, const char *device_path)
{
    return storage::MountDrive(drive_letter, device_path);
}

extern "C" bool xodk_console_unmount_drive(char drive_letter)
{
    return storage::UnmountDrive(drive_letter);
}

extern "C" const char *xodk_console_describe_title_drive(void)
{
    return storage::DescribeTitleDrive();
}

extern "C" bool xodk_console_format_fatx_volume(const char *volume_path, uint32_t bytes_per_cluster)
{
    return storage::FormatFATXVolume(volume_path, bytes_per_cluster);
}

extern "C" size_t xodk_console_get_mounted_drive_letters(char *letters, size_t size)
{
    std::string mounted = storage::GetMountedDriveLetters();
    if (size > 0)
        snprintf(letters, size, "%s", mounted.c_str());
    return mounted.size();
}

extern "C" bool xodk_console_get_drive_space(const char *path, xodk_console_drive_space *space)
{
    std::optional<storage::DriveSpace> found = storage::GetDriveSpace(path);
    if (!found)
        return false;
    *space = xodk_console_drive_space{found->freeBytes, found->totalBytes, found->clusterBytes};
    return true;
}

extern "C" size_t xodk_console_mount_hard_disk_drives(char *letters, size_t size)
{
    std::string mapped = storage::MountHardDiskDrives();
    if (size > 0)
        std::snprintf(letters, size, "%s", mapped.c_str());
    return mapped.size();
}

extern "C" bool xodk_console_get_file_system_name(const char *path, char *name, size_t size)
{
    std::string found = storage::GetFileSystemName(path);
    if (size > 0)
        std::snprintf(name, size, "%s", found.c_str());
    return !found.empty();
}

extern "C" bool xodk_console_get_drive_target(char drive_letter, char *target, size_t size)
{
    std::string found = storage::GetDriveTarget(drive_letter);
    if (size > 0)
        std::snprintf(target, size, "%s", found.c_str());
    return !found.empty();
}

extern "C" bool xodk_console_delete_tree(const char *path)
{
    return storage::DeleteTree(path);
}

extern "C" const char *xodk_console_describe_list_result(xodk_console_list_result result)
{
    return storage::DescribeListResult(static_cast<storage::ListResult>(result));
}

// The C listing hands each entry to the visitor as it is read from the C++ list.
extern "C" xodk_console_list_result xodk_console_list_directory(const char *path, xodk_console_directory_visitor visit, void *context)
{
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult result = storage::ListDirectory(path, &entries);
    for (const storage::DirectoryEntry &entry : entries) {
        xodk_console_directory_entry visited = {entry.name.c_str(), entry.size, entry.isDirectory, entry.isReadOnly, entry.isHidden,
                                                entry.lastWriteTime};
        if (!visit(&visited, context))
            break;
    }
    return static_cast<xodk_console_list_result>(result);
}

// Memory units.

extern "C" void xodk_memory_units_start(void)
{
    memory_units::Start();
}

extern "C" size_t xodk_memory_units_list(xodk_memory_unit *units, size_t capacity)
{
    std::vector<memory_units::MemoryUnit> list = memory_units::ListMemoryUnits();
    for (size_t index = 0; index < list.size() && index < capacity; index++) {
        const memory_units::MemoryUnit &unit = list[index];
        units[index] = xodk_memory_unit{unit.id, unit.port, unit.slot, unit.sectorCount, unit.vendorId, unit.productId};
    }
    return list.size();
}

extern "C" const char *xodk_memory_unit_describe_access_result(xodk_memory_unit_access_result result)
{
    return memory_units::DescribeAccessResult(static_cast<memory_units::AccessResult>(result));
}

extern "C" const char *xodk_memory_unit_describe_read_file_result(xodk_memory_unit_read_file_result result)
{
    return memory_units::DescribeReadFileResult(static_cast<memory_units::ReadFileResult>(result));
}

extern "C" xodk_memory_unit_access_result xodk_memory_unit_read_capacity(uint32_t unit_id, uint32_t *sector_count)
{
    return static_cast<xodk_memory_unit_access_result>(memory_units::ReadCapacity(unit_id, sector_count));
}

extern "C" xodk_memory_unit_access_result xodk_memory_unit_read_sectors(uint32_t unit_id, uint32_t first_sector, uint32_t sector_count, void *buffer)
{
    return static_cast<xodk_memory_unit_access_result>(memory_units::ReadSectors(unit_id, first_sector, sector_count, buffer));
}

extern "C" xodk_memory_unit_access_result xodk_memory_unit_write_sectors(uint32_t unit_id, uint32_t first_sector, uint32_t sector_count,
                                                                         const void *buffer)
{
    return static_cast<xodk_memory_unit_access_result>(memory_units::WriteSectors(unit_id, first_sector, sector_count, buffer));
}

extern "C" xodk_console_list_result xodk_memory_unit_list_directory(uint32_t unit_id, const char *path, xodk_console_directory_visitor visit,
                                                                    void *context)
{
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult result = memory_units::ListDirectory(unit_id, path, &entries);
    for (const storage::DirectoryEntry &entry : entries) {
        xodk_console_directory_entry visited = {entry.name.c_str(), entry.size, entry.isDirectory, entry.isReadOnly, entry.isHidden,
                                                entry.lastWriteTime};
        if (!visit(&visited, context))
            break;
    }
    return static_cast<xodk_console_list_result>(result);
}

extern "C" xodk_memory_unit_read_file_result xodk_memory_unit_read_file(uint32_t unit_id, const char *path, void *buffer, size_t capacity,
                                                                        size_t *size)
{
    std::vector<uint8_t> contents;
    size_t fileSize = 0;
    memory_units::ReadFileResult result = memory_units::ReadFile(unit_id, path, capacity, &contents, &fileSize);
    // The file's size on TOO_LARGE too, so the caller can size its buffer; 0 when no file was found.
    *size = result == memory_units::ReadFileResult::SUCCESS || result == memory_units::ReadFileResult::TOO_LARGE ? fileSize : 0;
    std::copy(contents.begin(), contents.end(), static_cast<uint8_t *>(buffer));
    return static_cast<xodk_memory_unit_read_file_result>(result);
}

extern "C" const char *xodk_memory_unit_last_failure(void)
{
    return memory_units::LastFailure();
}

extern "C" const char *xodk_memory_unit_last_note(void)
{
    return memory_units::LastNote();
}

extern "C" bool xodk_memory_unit_is_layout_found_by_search(uint32_t unit_id)
{
    return memory_units::IsLayoutFoundBySearch(unit_id);
}

// Console settings.

extern "C" xodk_console_language xodk_console_get_language(void)
{
    return static_cast<xodk_console_language>(settings::GetLanguage());
}

extern "C" xodk_console_game_region xodk_console_get_game_region(void)
{
    return static_cast<xodk_console_game_region>(settings::GetGameRegion());
}

extern "C" xodk_console_tv_standard xodk_console_get_tv_standard(void)
{
    return static_cast<xodk_console_tv_standard>(settings::GetTvStandard());
}

extern "C" const char *xodk_console_get_locale_name(void)
{
    return settings::GetLocaleName();
}

extern "C" const char *xodk_console_describe_language(xodk_console_language language)
{
    return settings::DescribeLanguage(static_cast<settings::Language>(language));
}

extern "C" const char *xodk_console_describe_game_region(xodk_console_game_region region)
{
    return settings::DescribeGameRegion(static_cast<settings::GameRegion>(region));
}

extern "C" const char *xodk_console_describe_tv_standard(xodk_console_tv_standard standard)
{
    return settings::DescribeTvStandard(static_cast<settings::TvStandard>(standard));
}

extern "C" bool xodk_console_get_time_zone(xodk_console_time_zone *zone)
{
    std::optional<settings::TimeZone> found = settings::GetTimeZone();
    if (!found)
        return false;
    xodk_console_time_zone copy{};
    std::copy(std::begin(found->standardName), std::end(found->standardName), copy.standard_name);
    std::copy(std::begin(found->daylightName), std::end(found->daylightName), copy.daylight_name);
    copy.standard_offset_minutes = found->standardOffsetMinutes;
    copy.daylight_offset_minutes = found->daylightOffsetMinutes;
    copy.daylight_saving = found->daylightSaving;
    *zone = copy;
    return true;
}

extern "C" xodk_console_audio_settings xodk_console_get_audio_settings(void)
{
    settings::AudioSettings found = settings::GetAudioSettings();
    return xodk_console_audio_settings{static_cast<xodk_console_speaker_setting>(found.speakers), found.dolbyDigital, found.dts};
}

// The front panel.

extern "C" bool xodk_console_set_led(xodk_console_led_color step1, xodk_console_led_color step2, xodk_console_led_color step3, xodk_console_led_color step4)
{
    using front_panel::LedColor;
    return front_panel::SetLed(static_cast<LedColor>(step1), static_cast<LedColor>(step2), static_cast<LedColor>(step3), static_cast<LedColor>(step4));
}

extern "C" bool xodk_console_reset_led(void)
{
    return front_panel::ResetLed();
}

// Saves.

static_assert(XODK_CONSOLE_SAVE_FOLDER_CHARACTERS == saves::SAVE_FOLDER_CHARACTERS);
static_assert(XODK_CONSOLE_SAVE_RESULT_SUCCESS == static_cast<uint32_t>(saves::SaveResult::SUCCESS));
static_assert(XODK_CONSOLE_SAVE_RESULT_NO_USER_DRIVE == static_cast<uint32_t>(saves::SaveResult::NO_USER_DRIVE));
static_assert(XODK_CONSOLE_SAVE_RESULT_INVALID_NAME == static_cast<uint32_t>(saves::SaveResult::INVALID_NAME));
static_assert(XODK_CONSOLE_SAVE_RESULT_WRITE_FAILED == static_cast<uint32_t>(saves::SaveResult::WRITE_FAILED));
static_assert(XODK_CONSOLE_SAVE_RESULT_READ_FAILED == static_cast<uint32_t>(saves::SaveResult::READ_FAILED));
static_assert(XODK_CONSOLE_SAVE_RESULT_NOT_FOUND == static_cast<uint32_t>(saves::SaveResult::NOT_FOUND));

extern "C" const char *xodk_console_describe_save_result(xodk_console_save_result result)
{
    return saves::DescribeSaveResult(static_cast<saves::SaveResult>(result));
}

// Copies path into the caller's buffer; a path that does not fit fails as WRITE_FAILED.
static xodk_console_save_result CopySavePath(saves::SaveResult result, const std::string &path, char *buffer, size_t size)
{
    if (result != saves::SaveResult::SUCCESS)
        return static_cast<xodk_console_save_result>(result);
    if (path.size() + 1 > size)
        return XODK_CONSOLE_SAVE_RESULT_WRITE_FAILED;
    std::copy(path.begin(), path.end(), buffer);
    buffer[path.size()] = '\0';
    return XODK_CONSOLE_SAVE_RESULT_SUCCESS;
}

extern "C" xodk_console_save_result xodk_console_prepare_title_folder(char *path, size_t size)
{
    std::string folder;
    saves::SaveResult result = saves::PrepareTitleFolder(&folder);
    return CopySavePath(result, folder, path, size);
}

extern "C" xodk_console_save_result xodk_console_open_save(const char *name, char *path, size_t size)
{
    std::string folder;
    saves::SaveResult result = saves::OpenSave(name, &folder);
    return CopySavePath(result, folder, path, size);
}

extern "C" xodk_console_save_result xodk_console_list_saves(xodk_console_save_visitor visit, void *context)
{
    std::vector<saves::Save> found;
    saves::SaveResult result = saves::ListSaves(&found);
    for (const saves::Save &save : found) {
        xodk_console_save entry{save.name.c_str(), save.path.c_str()};
        if (!visit(&entry, context))
            break;
    }
    return static_cast<xodk_console_save_result>(result);
}

extern "C" xodk_console_save_result xodk_console_delete_save(const char *name)
{
    return static_cast<xodk_console_save_result>(saves::DeleteSave(name));
}

// The system software.

extern "C" xodk_console_kernel_version xodk_console_get_kernel_version(void)
{
    system::KernelVersion version = system::GetKernelVersion();
    return xodk_console_kernel_version{version.major, version.minor, version.build, version.qfe};
}

extern "C" size_t xodk_console_format_kernel_version(const xodk_console_kernel_version *version, char *text, size_t size)
{
    std::string formatted = system::FormatKernelVersion(system::KernelVersion{version->major, version->minor, version->build, version->qfe});
    if (size > 0)
        snprintf(text, size, "%s", formatted.c_str());
    return formatted.size();
}

extern "C" void *xodk_console_find_kernel_export(uint32_t ordinal)
{
    return system::FindKernelExport(ordinal);
}

extern "C" bool xodk_console_get_temperatures(xodk_console_temperatures *temperatures)
{
    std::optional<system::Temperatures> read = system::GetTemperatures();
    if (!read)
        return false;
    *temperatures = xodk_console_temperatures{read->cpu, read->board};
    return true;
}

extern "C" xodk_console_processor_times xodk_console_get_processor_times(void)
{
    system::ProcessorTimes times = system::GetProcessorTimes();
    return xodk_console_processor_times{times.elapsedMilliseconds, times.idleMilliseconds};
}

extern "C" float xodk_console_get_processor_use(const xodk_console_processor_times *earlier, const xodk_console_processor_times *later)
{
    return system::GetProcessorUse(system::ProcessorTimes{earlier->elapsedMilliseconds, earlier->idleMilliseconds},
                                   system::ProcessorTimes{later->elapsedMilliseconds, later->idleMilliseconds});
}
