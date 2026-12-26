// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests title::LaunchTitle with a LaunchPage (<xodk/title/title.hpp>) in xemu or on a console. The title launches
// itself twice: the first run checks that a page that is too large or names no file is refused, then launches with
// launch type 2 and a title ID of its choice; the second run checks what the kernel handed it (GetLaunchData,
// CopyLaunchPage) and launches through the C interface with launch type 0, another title ID and a few bytes of data;
// the third run checks those. Each check prints "title_launch_page: PASS|FAIL <check> (<detail>)" to the debug output,
// then "title_launch_page: done, P passed, F failed"; the counts go from run to run in the launch data.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>
#include <xodk.h>
#include <xodk.hpp>

namespace title = xodk::title;

namespace {

// The launch data each run hands the next: the mark, the run it starts, and the checks counted so far.
struct RunData {
    char mark[24];
    uint32_t run;
    int32_t passed;
    int32_t failed;
};

constexpr char MARK[24] = "title_launch_page run";

// The header fields the runs launch with.
constexpr uint32_t SECOND_RUN_TYPE = 2;
constexpr uint32_t SECOND_RUN_TITLE_ID = 0x12345678;
constexpr uint32_t THIRD_RUN_TYPE = 0;
constexpr uint32_t THIRD_RUN_TITLE_ID = 0x9ABCDEF0;

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    xodk::debug::output::Print("title_launch_page: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

[[noreturn]] void Finish()
{
    xodk::debug::output::Print("title_launch_page: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}

RunData MakeRunData(uint32_t run)
{
    RunData data{};
    std::memcpy(data.mark, MARK, sizeof(MARK));
    data.run = run;
    data.passed = passed;
    data.failed = failed;
    return data;
}

// Checks the launch data page this run was handed: its launch type (through GetLaunchData and in the page's first
// four bytes), the title ID in its next four, and that the data area is zero from dataBytes on.
void CheckLaunchPage(uint32_t expectedType, uint32_t expectedTitleId, size_t dataBytes)
{
    const uint8_t *data = nullptr;
    auto kind = static_cast<uint32_t>(title::GetLaunchData(&data));
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%lu, expected %lu", static_cast<unsigned long>(kind), static_cast<unsigned long>(expectedType));
    Report(kind == expectedType, "GetLaunchData gives the launch type", detail);

    std::vector<uint8_t> page = title::CopyLaunchPage();
    Report(page.size() == title::LAUNCH_PAGE_BYTES, "the launch data page is there", "");
    if (page.size() != title::LAUNCH_PAGE_BYTES)
        return;
    uint32_t type = 0;
    uint32_t titleId = 0;
    std::memcpy(&type, page.data(), sizeof(type));
    std::memcpy(&titleId, page.data() + sizeof(type), sizeof(titleId));
    std::snprintf(detail, sizeof(detail), "%lu, expected %lu", static_cast<unsigned long>(type), static_cast<unsigned long>(expectedType));
    Report(type == expectedType, "the page holds the launch type", detail);
    std::snprintf(detail, sizeof(detail), "0x%08lX, expected 0x%08lX", static_cast<unsigned long>(titleId), static_cast<unsigned long>(expectedTitleId));
    Report(titleId == expectedTitleId, "the page holds the title ID", detail);

    const uint8_t *area = page.data() + title::LAUNCH_PAGE_BYTES - title::LAUNCH_DATA_BYTES;
    size_t nonZero = 0;
    for (size_t index = dataBytes; index < title::LAUNCH_DATA_BYTES; index++)
        nonZero += area[index] != 0 ? 1 : 0;
    std::snprintf(detail, sizeof(detail), "%lu bytes not zero after the first %lu", static_cast<unsigned long>(nonZero),
                  static_cast<unsigned long>(dataBytes));
    Report(nonZero == 0, "the data area is zero past the data", detail);
}

// The first run: the refusals, then the launch with a type and a title ID.
void RunFirst(const char *path)
{
    std::vector<uint8_t> tooLarge(title::LAUNCH_DATA_BYTES + 1);
    title::LaunchPage oversized{SECOND_RUN_TYPE, SECOND_RUN_TITLE_ID, tooLarge.data(), tooLarge.size()};
    Report(!title::LaunchTitle(path, oversized), "a page with more data than the data area is refused", "the title still runs");
    Report(!xodk_title_launch_with_page(path, SECOND_RUN_TYPE, SECOND_RUN_TITLE_ID, tooLarge.data(), tooLarge.size()),
           "the C interface refuses it too", "");
    title::LaunchPage nowhere{SECOND_RUN_TYPE, SECOND_RUN_TITLE_ID, nullptr, 0};
    Report(!title::LaunchTitle("D:\\no_such_title.xbe", nowhere), "a path with no file is refused", "the title still runs");

    RunData data = MakeRunData(2);
    title::LaunchPage page{SECOND_RUN_TYPE, SECOND_RUN_TITLE_ID, &data, sizeof(data)};
    static_cast<void>(title::LaunchTitle(path, page));
    Report(false, "the launch with a page starts the second run", "LaunchTitle returned");
}

// The second run: the page as launched, then the launch through the C interface.
void RunSecond(const char *path)
{
    CheckLaunchPage(SECOND_RUN_TYPE, SECOND_RUN_TITLE_ID, sizeof(RunData));
    RunData data = MakeRunData(3);
    static_cast<void>(xodk_title_launch_with_page(path, THIRD_RUN_TYPE, THIRD_RUN_TITLE_ID, &data, sizeof(data)));
    Report(false, "the C interface starts the third run", "xodk_title_launch_with_page returned");
}

}  // namespace

int main()
{
    char path[256];
    if (!title::GetImagePath(path, sizeof(path))) {
        Report(false, "the title's own path", "GetImagePath failed");
        Finish();
    }
    const uint8_t *launchData = nullptr;
    static_cast<void>(title::GetLaunchData(&launchData));
    RunData handed{};
    if (launchData != nullptr)
        std::memcpy(&handed, launchData, sizeof(handed));
    bool relaunched = std::memcmp(handed.mark, MARK, sizeof(MARK)) == 0;
    if (!relaunched) {
        xodk::debug::output::Print("title_launch_page: start\n");
        RunFirst(path);
        Finish();
    }
    passed = handed.passed;
    failed = handed.failed;
    if (handed.run == 2) {
        RunSecond(path);
        Finish();
    }
    CheckLaunchPage(THIRD_RUN_TYPE, THIRD_RUN_TITLE_ID, sizeof(RunData));
    Report(title::GetCallerPath().empty(), "a launch with a page names no caller", "");
    Finish();
}
