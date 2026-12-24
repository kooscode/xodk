// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2004 Craig Edwards
// SPDX-FileCopyrightText: 2006 Richard Osborne
// SPDX-FileCopyrightText: 2017-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2022-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The running title and the titles it starts: where its image came from, its sections, the data it was launched with,
// launching another title or the dashboard, rebooting and switching off. The C API is <xodk/title/title.h>.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace xodk::title {

// How the running title was started (the kernel's launch data types).
enum class LaunchKind : uint32_t {
    BY_TITLE = 0,         // another title launched it, maybe with data (GetLaunchData)
    BY_DASHBOARD = 2,     // the dashboard, or a cold boot
    UNKNOWN = 0xFFFFFFFF, // the launch data could not be read
};

// Why a title sends the user to the dashboard; the dashboard opens the matching page.
enum class DashboardPage : uint32_t {
    MAIN = 0,
    ERROR = 1,
    SAVED_GAMES = 2,
    SETTINGS = 3,
    MUSIC = 4,
    NETWORK = 6,
};

// The size of the data one title can hand the next (LaunchTitle).
inline constexpr size_t LAUNCH_DATA_BYTES = 3072;

// The whole launch data page the kernel hands from one title to the next: its header (the launch type, the title ID
// of the title that wrote it, the path launched, flags) and the LAUNCH_DATA_BYTES of data at its end.
inline constexpr size_t LAUNCH_PAGE_BYTES = 4096;

// The longest title name the image's certificate holds, in UTF-16 code units.
inline constexpr size_t TITLE_NAME_CHARACTERS = 40;

// The running title's ID, from its image's certificate (XODK_TITLE_ID in its Makefile): the dashboard keeps the title's
// saves in E:\UDATA\ under this number in hexadecimal (<xodk/console/saves.hpp>).
[[nodiscard]] uint32_t GetTitleId();

// The running title's name, from its image's certificate (XODK_TITLE in its Makefile), in UTF-16 as stored there; at
// most TITLE_NAME_CHARACTERS long.
[[nodiscard]] std::u16string GetTitleName();

// Copies the kernel path of the running title's image ("\Device\CdRom0\default.xbe") into path, which holds size bytes.
// Returns false when it does not fit.
[[nodiscard]] bool GetImagePath(char *path, size_t size);

// One section of the running title's image: its name, where it is loaded and how many bytes it has there.
struct Section {
    const char *name;
    void *address;
    size_t size;
};

// The running title's section called name, or nothing when it has none.
[[nodiscard]] std::optional<Section> FindSection(const char *name);

// How the running title was started; data points to the LAUNCH_DATA_BYTES another title passed (BY_TITLE).
[[nodiscard]] LaunchKind GetLaunchData(const uint8_t **data);

// Starts the title at path (a drive path, "E:\Apps\Player\default.xbe", or a kernel path), passing it data
// (LAUNCH_DATA_BYTES, or null). Returns false, with the title still running, when the path's drive is not mapped or
// no file is there.
[[nodiscard]] bool LaunchTitle(const char *path, const void *data);

// What LaunchTitle writes into the launch data page for the title it starts, for a dashboard or a launcher that must
// start a title as another program would have: the two header fields the title started reads back (GetLaunchData gives
// the type, CopyLaunchPage the whole page with the type in its first four bytes and the title ID in the next four) and
// the data.
struct LaunchPage {
    uint32_t launchDataType;  // the kernel's launch data type: LaunchKind's values, or another the title started knows
    uint32_t titleId;         // the title ID the page names as the one that launched it
    const void *data;         // size bytes for the start of the page's data area, the rest of it zero; null for none
    size_t size;              // at most LAUNCH_DATA_BYTES
};

// Starts the title at path as LaunchTitle(path, data) does (the same paths, exit steps and quick reboot), with page's
// launch type and title ID in the launch data page in place of BY_TITLE and the running title's ID. Returns false,
// with the title still running, when page.size is more than LAUNCH_DATA_BYTES, the path's drive is not mapped or no
// file is there.
[[nodiscard]] bool LaunchTitle(const char *path, const LaunchPage &page);

// The same, with a way back: the running title's own path goes with the launch (in the launch data page's spare
// room, not in data), so the title started can come back to it with ReturnToCaller. For a menu that starts tools.
[[nodiscard]] bool LaunchTitleAndReturn(const char *path, const void *data);

// A copy of the launch data page the kernel handed this title, LAUNCH_PAGE_BYTES long; empty when it was handed none.
// For a title started in place of another (a menu shown before a title) that then starts it as it was meant to be
// started, with RelaunchWithPage.
[[nodiscard]] std::vector<uint8_t> CopyLaunchPage();

// Puts page (LAUNCH_PAGE_BYTES, as CopyLaunchPage gave it) back as the launch data page unchanged, its launch type,
// title ID, path and data included, runs the exit steps and quick-reboots, so the kernel starts what page names.
// Returns false, with the title still running, when page is not LAUNCH_PAGE_BYTES long or there is no memory for it.
[[nodiscard]] bool RelaunchWithPage(std::span<const uint8_t> page);

// The kernel path of the title that started this one with LaunchTitleAndReturn; empty when it was started any other
// way (by the kernel at power-on, by a dashboard, by LaunchTitle).
[[nodiscard]] std::string GetCallerPath();

// Starts the title that started this one with LaunchTitleAndReturn, after the exit steps; when there is none, or its
// file is gone, opens the dashboard instead. Does not return.
[[noreturn]] void ReturnToCaller();

// --- Disc images

// What mounting or unmounting a disc image did (MountDiscImage, UnmountDiscImage).
enum class DiscImageResult : uint32_t {
    SUCCESS = 0,
    INVALID_PATH = 1,  // the path names no drive or kernel folder, or is too long
    NOT_FOUND = 2,     // no image file at the path
    NO_DEVICE = 3,     // the kernel has no virtual disc device (stock kernels; OXOS has one)
    FAILED = 4,        // the device refused the image (not a disc image, or a part missing)
};

// A short description of result, for logs and messages.
[[nodiscard]] const char *DescribeDiscImageResult(DiscImageResult result);

// Makes the image at path the console's disc (\Device\CdRom0), through the kernel's virtual disc device
// (\Device\CdRom1, the interface NKPatcher's virtual drive defined): an XISO or a full disc dump (.iso) or a CCI
// image (.cci), any form of path LaunchTitle takes. Of a split image name the first part ("Game.1.iso"): "Game.2.iso"
// beside it is added. A mount replaces the one before it and lasts through the quick reboot into the disc's title.
[[nodiscard]] DiscImageResult MountDiscImage(const char *path);

// The drive is the console's disc again.
[[nodiscard]] DiscImageResult UnmountDiscImage();

// Starts the disc's title (\Device\CdRom0\default.xbe) as the drive starts one, on a disc CheckDisc finds a title on
// or after MountDiscImage: the launch data names no launching title, so a launcher carrying a game's certificate does
// not look like the game itself relaunching. Does not return.
[[noreturn]] void LaunchDisc();

// What is in the console's drive (CheckDisc).
enum class DiscState : uint32_t {
    TITLE = 0,         // an Xbox title: LaunchDisc launches it
    DVD_MOVIE = 1,     // a DVD movie
    UNKNOWN_DISC = 2,  // a disc that is neither (an audio CD, a PC disc)
    NO_DISC = 3,       // the tray is empty
    NOT_READY = 4,     // the drive is not ready yet; try again in a moment
    UNREADABLE = 5,    // the drive cannot recognize the disc
    READ_ERROR = 6,    // a read error, after the drive's retries
};

// A short description of state, for logs and messages.
[[nodiscard]] const char *DescribeDiscState(DiscState state);

// What is in the console's drive (\Device\CdRom0), from opening the disc's default.xbe: the kernel reads, checks and
// mounts the disc on that open, and its answer tells a title disc from a video DVD, an audio CD or an empty tray. Takes
// as long as the drive needs to start the disc.
[[nodiscard]] DiscState CheckDisc();

// How many times the drive's tray changed (opened, closed, a disc found or taken out) since the console started, from
// the system controller: no disc is read. A new count means CheckDisc's answer may have changed, so a screen that
// shows what is in the drive checks the disc again only then. Each call can be a system controller transaction, so
// ask every second or two (XODK Dash asks every 2 s on a thread of its own), never every frame.
[[nodiscard]] uint32_t GetTrayChangeCount();

// --- XBE files

// The title name in the XBE at xbePath (its certificate's), as UTF-8; empty when the file is not an XBE or names no
// title.
[[nodiscard]] std::string ReadTitleName(const char *xbePath);

// UTF-16 text (at most characters units, or up to a 0) as UTF-8: the form XBE names and save names take.
[[nodiscard]] std::string ConvertUtf16ToUtf8(const uint16_t *text, size_t characters);

// --- Leaving the title

// A step run just before the title ends: before LaunchTitle, LaunchDisc and LaunchDashboard start the next title, and
// before Reboot and PowerOff. The SDK's parts that hold hardware register theirs (the gamepad events stop the USB host),
// so the next title finds it stopped; a title registers its own the same way. Steps run once, the last added first.
using ExitStep = void (*)();

// Adds step (at most 16 steps; a step added twice runs once).
void AddExitStep(ExitStep step);

// Runs the exit steps now and forgets them. The launch and power calls do this themselves.
void RunExitSteps();

// --- The dashboard and the power

// Ends the running title and opens the dashboard at page. Does not return.
[[noreturn]] void LaunchDashboard(DashboardPage page);

// Restarts the console from its boot animation. Does not return.
[[noreturn]] void Reboot();

// A quick reboot: the kernel starts again without the boot animation and runs what the launch data page names (the
// dashboard when it names nothing). Does not return.
[[noreturn]] void QuickReboot();

// Resets the console through its system management controller at once, as a reset button would: everything starts
// again from the BIOS. Abrupt: the kernel's own shutdown does not run, so files are not flushed and a disk the kernel
// marks while it is in use (OXOS's exFAT) is left marked and checked at the next power-on. Prefer Reboot, which goes
// through the kernel. Does not return.
[[noreturn]] void ResetConsole();

// Switches the console off, as its power button does. Does not return.
[[noreturn]] void PowerOff();

}  // namespace xodk::title
