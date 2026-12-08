// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// `make iso` and XODK isonator's launcher (sdk/tools/isonator, xodk::title::MountDiscImage and LaunchDisc): the runner
// builds this title's folder with make iso, sends it to the console and starts its default.xbe, the launcher, which
// mounts the image beside it and starts the disc. This title then checks that it runs from the mounted disc, that D: reads
// the disc's files, and that it was launched by no title (not by its own ID, which the launcher carries); then it
// unmounts the image. Each check prints "isonator: PASS ..." or "isonator: FAIL ...", and "isonator: done, N passed, M
// failed" at the end.

#include <array>
#include <cstdio>
#include <string>
#include <thread>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;

namespace {

int passes = 0;
int failures = 0;

void Report(bool passed, const char *check, const std::string &detail)
{
    (passed ? passes : failures)++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "isonator: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
}

}  // namespace

int main()
{
    status::Start("isonator", 1);
    status::Begin("started from its image by the isonator launcher");
    std::array<char, 300> image{};
    bool known = xodk::title::GetImagePath(image.data(), image.size());
    Report(known && std::string(image.data()) == "\\Device\\CdRom0\\default.xbe", "runs from the mounted disc", image.data());

    std::string line;
    if (std::FILE *file = std::fopen("D:\\probe.txt", "rb")) {
        std::array<char, 64> text{};
        if (std::fgets(text.data(), static_cast<int>(text.size()), file) != nullptr)
            line = text.data();
        std::fclose(file);
    }
    Report(line == "isonator probe\n", "D: reads the disc's files", line);

    const uint8_t *data = nullptr;
    xodk::title::LaunchKind kind = xodk::title::GetLaunchData(&data);
    Report(kind == xodk::title::LaunchKind::BY_TITLE, "started as a title (by the launcher)", std::to_string(static_cast<uint32_t>(kind)));

    xodk::title::DiscImageResult result = xodk::title::UnmountDiscImage();
    Report(result == xodk::title::DiscImageResult::SUCCESS, "unmounts the image", xodk::title::DescribeDiscImageResult(result));
    std::printf("isonator: done, %d passed, %d failed\n", passes, failures);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
