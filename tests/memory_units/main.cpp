// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The memory unit API (src/console/memory_units) against a unit made by tests/memory_units/make_unit_image.py: the
// unit is found and its size read, its FATX volume's folders list and a 1 MB file in scattered clusters reads back
// byte for byte, sectors written at the end of the unit read back and are put back as they were, and reads past the
// end, of missing files and above a size limit are refused. On a console, a unit that is not the test image skips the
// checks of its files and is never written. Prints "memory_units: PASS/FAIL/SKIP ..." per check and "memory_units: done, N passed, M failed,
// K skipped".

#include "test_status.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <xodk/console/memory_units.hpp>
#include <xodk/input/usb.hpp>

using namespace xodk;
using namespace xodk::console;
namespace status = tests::status;

namespace {

// What make_unit_image.py puts on the unit: an 8 MB unit, and a 1 MB file of its byte pattern.
constexpr uint32_t UNIT_SECTORS = 8 * 1024 * 1024 / memory_units::SECTOR_BYTES;
constexpr size_t BIOS_BYTES = 1024 * 1024;
constexpr std::chrono::seconds WAIT_FOR_UNIT{20};

int passed = 0;
int failed = 0;
int skipped = 0;

void Check(bool condition, const char *what, const std::string &detail = "")
{
    if (condition)
        passed++;
    else
        failed++;
    status::Report(condition ? status::Verdict::PASS : status::Verdict::FAIL, "memory_units: %s %s (%s)\n", condition ? "PASS" : "FAIL", what,
                   detail.c_str());
}

// A check of the test image's files, skipped on a unit that does not hold it (a player's unit on a console). In xemu the
// unit is the image, and the runner fails a SKIP.
void CheckImage(bool holdsImage, bool condition, const char *what, const std::string &detail = "")
{
    if (holdsImage) {
        Check(condition, what, detail);
        return;
    }
    skipped++;
    status::Report(status::Verdict::SKIP, "memory_units: SKIP %s (not the test image: %s)\n", what, detail.c_str());
}

// The pattern make_unit_image.py fills the test file with.
uint8_t PatternByte(size_t index)
{
    return static_cast<uint8_t>(index * 7 + 3 + (index >> 12));
}

std::string Names(const std::vector<storage::DirectoryEntry> &entries)
{
    std::string names;
    for (const storage::DirectoryEntry &entry : entries)
        names += (names.empty() ? "" : ",") + entry.name + (entry.isDirectory ? "/" : "");
    return names;
}

// What each sector of got holds, in runs: "0-31 as wanted, 32-39 as before" (or "neither": not as wanted nor as before),
// and the first differing byte of the first sector that is not as wanted.
std::string DescribeSectors(const std::vector<uint8_t> &got, const std::vector<uint8_t> &wanted, const std::vector<uint8_t> &old)
{
    constexpr size_t SECTOR = memory_units::SECTOR_BYTES;
    std::string runs;
    std::string firstDifference;
    const char *runKind = nullptr;
    size_t runStart = 0;
    size_t sectors = got.size() / SECTOR;
    for (size_t sector = 0; sector <= sectors; sector++) {
        const char *kind = nullptr;
        if (sector < sectors) {
            auto at = [&](const std::vector<uint8_t> &data) {
                return data.begin() + static_cast<std::ptrdiff_t>(sector * SECTOR);
            };
            kind = std::equal(at(got), at(got) + SECTOR, at(wanted)) ? "as wanted" : std::equal(at(got), at(got) + SECTOR, at(old)) ? "as before" : "neither";
            if (kind != std::string("as wanted") && firstDifference.empty()) {
                for (size_t index = sector * SECTOR; index < (sector + 1) * SECTOR; index++) {
                    if (got[index] != wanted[index]) {
                        char text[96];
                        std::snprintf(text, sizeof(text), "; first difference at byte %zu: %02x, wanted %02x, before %02x", index, got[index], wanted[index],
                                      old[index]);
                        firstDifference = text;
                        break;
                    }
                }
            }
        }
        if (runKind != nullptr && (kind == nullptr || std::string(kind) != runKind)) {
            runs += (runs.empty() ? "" : ", ") + std::to_string(runStart) + (sector - 1 > runStart ? "-" + std::to_string(sector - 1) : "") + " " + runKind;
            runStart = sector;
        }
        if (runKind == nullptr || (kind != nullptr && std::string(kind) != runKind))
            runStart = sector;
        runKind = kind;
    }
    return "sectors " + runs + firstDifference;
}

void CheckUnit(memory_units::MemoryUnit unit)
{
    char detail[96];
    // The list sends the unit nothing; its size is asked here.
    memory_units::AccessResult capacity = memory_units::ReadCapacity(unit.id, &unit.sectorCount);
    Check(capacity == memory_units::AccessResult::SUCCESS, "the unit's size is read", memory_units::DescribeAccessResult(capacity));
    std::snprintf(detail, sizeof(detail), "port %d slot %c, %lu sectors, %04x:%04x", unit.port, unit.slot ? unit.slot : '-',
                  static_cast<unsigned long>(unit.sectorCount), unit.vendorId, unit.productId);
    Check(unit.port >= 1, "the unit's port", detail);

    // The test image: make_unit_image.py's 8 MB unit with a readme.txt in its top folder.
    std::vector<storage::DirectoryEntry> entries;
    storage::ListResult listed = memory_units::ListDirectory(unit.id, "\\", &entries);
    Check(listed == storage::ListResult::SUCCESS, "the top folder lists", std::to_string(entries.size()) + " entries: " + Names(entries));
    bool holdsImage = unit.sectorCount == UNIT_SECTORS && std::any_of(entries.begin(), entries.end(), [](const storage::DirectoryEntry &entry) {
        return entry.name == "readme.txt";
    });
    CheckImage(holdsImage, unit.sectorCount == UNIT_SECTORS, "the unit's size", detail);
    CheckImage(holdsImage, Names(entries) == "OMOS/,readme.txt", "the top folder", Names(entries));
    listed = memory_units::ListDirectory(unit.id, "\\OMOS\\BIOS", &entries);
    bool sized = entries.size() == 1 && entries[0].size == BIOS_BYTES;
    CheckImage(holdsImage, listed == storage::ListResult::SUCCESS && Names(entries) == "test 1m.bin" && sized, "a nested folder", Names(entries));

    std::vector<uint8_t> contents;
    auto start = std::chrono::steady_clock::now();
    memory_units::ReadFileResult read = memory_units::ReadFile(unit.id, "\\omos\\bios\\TEST 1M.BIN", BIOS_BYTES, &contents);
    auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    size_t wrong = contents.size() == BIOS_BYTES ? 0 : 1;
    for (size_t index = 0; index < contents.size() && wrong == 0; index++) {
        if (contents[index] != PatternByte(index))
            wrong = index + 1;
    }
    std::snprintf(detail, sizeof(detail), "%s, %zu bytes in %lu ms", memory_units::DescribeReadFileResult(read), contents.size(),
                  static_cast<unsigned long>(took));
    CheckImage(holdsImage, read == memory_units::ReadFileResult::SUCCESS && wrong == 0, "a 1 MB file in scattered clusters reads back", detail);
    size_t fileSize = 0;
    read = memory_units::ReadFile(unit.id, "\\OMOS\\BIOS\\test 1m.bin", BIOS_BYTES - 1, &contents, &fileSize);
    CheckImage(holdsImage, read == memory_units::ReadFileResult::TOO_LARGE && fileSize == BIOS_BYTES, "a file above the limit gives its size",
          std::string(memory_units::DescribeReadFileResult(read)) + ", " + std::to_string(fileSize) + " bytes");
    read = memory_units::ReadFile(unit.id, "\\OMOS\\missing.bin", BIOS_BYTES, &contents);
    Check(read == memory_units::ReadFileResult::NOT_FOUND, "a missing file", memory_units::DescribeReadFileResult(read));

    // The last 40 sectors (more than one command's 32): written, read back, then put back. Only on the test image: on
    // any other unit (a player's, on a console) they may hold part of a save, so nothing is written there.
    constexpr uint32_t COUNT = 40;
    uint32_t first = unit.sectorCount - COUNT;
    std::vector<uint8_t> original(COUNT * memory_units::SECTOR_BYTES);
    std::vector<uint8_t> written(original.size());
    std::vector<uint8_t> back(original.size());
    for (size_t index = 0; index < written.size(); index++)
        written[index] = static_cast<uint8_t>(index ^ 0x5A);
    memory_units::AccessResult result = memory_units::ReadSectors(unit.id, first, COUNT, original.data());
    Check(result == memory_units::AccessResult::SUCCESS, "reading the last sectors", memory_units::DescribeAccessResult(result));
    Check(!memory_units::IsLayoutFoundBySearch(unit.id), "a unit in the console's layout is not found by search");
    if (!holdsImage) {
        skipped++;
        status::Report(status::Verdict::SKIP, "memory_units: SKIP the writes (not the test image: nothing is written to it)\n");
    } else if (result != memory_units::AccessResult::SUCCESS) {
        // Without the sectors as they were, they could not be put back: nothing is written.
        std::printf("memory_units: nothing written, as the last sectors could not be read first\n");
    } else {
        result = memory_units::WriteSectors(unit.id, first, COUNT, written.data());
        Check(result == memory_units::AccessResult::SUCCESS, "writing them", memory_units::DescribeAccessResult(result));
        result = memory_units::ReadSectors(unit.id, first, COUNT, back.data());
        Check(result == memory_units::AccessResult::SUCCESS && back == written, "they read back as written",
              std::string(memory_units::DescribeAccessResult(result)) + ", " + DescribeSectors(back, written, original));
        if (back != written) {
            // A unit that stores its writes late reads them back after a pause.
            std::this_thread::sleep_for(std::chrono::seconds(1));
            result = memory_units::ReadSectors(unit.id, first, COUNT, back.data());
            std::printf("memory_units: read again after 1 s: %s, %s\n", memory_units::DescribeAccessResult(result),
                        DescribeSectors(back, written, original).c_str());
        }
        // One sector inside them: memory units erase whole blocks, so the sectors around it must survive the write.
        constexpr uint32_t ONE = 30;
        std::vector<uint8_t> expected = written;
        for (size_t index = 0; index < memory_units::SECTOR_BYTES; index++)
            expected[ONE * memory_units::SECTOR_BYTES + index] = static_cast<uint8_t>(index ^ 0xC3);
        result = memory_units::WriteSectors(unit.id, first + ONE, 1, expected.data() + ONE * memory_units::SECTOR_BYTES);
        if (result == memory_units::AccessResult::SUCCESS)
            result = memory_units::ReadSectors(unit.id, first, COUNT, back.data());
        Check(result == memory_units::AccessResult::SUCCESS && back == expected, "one sector written among them leaves the others",
              std::string(memory_units::DescribeAccessResult(result)) + ", " + DescribeSectors(back, expected, written));
        result = memory_units::WriteSectors(unit.id, first, COUNT, original.data());
        Check(result == memory_units::AccessResult::SUCCESS, "putting them back", memory_units::DescribeAccessResult(result));
        result = memory_units::ReadSectors(unit.id, first, COUNT, back.data());
        Check(result == memory_units::AccessResult::SUCCESS && back == original, "they are as they were",
              std::string(memory_units::DescribeAccessResult(result)) + ", " + DescribeSectors(back, original, original));
    }
    result = memory_units::ReadSectors(unit.id, unit.sectorCount - 1, 2, back.data());
    Check(result == memory_units::AccessResult::OUT_OF_RANGE, "a read past the end", memory_units::DescribeAccessResult(result));
}

}  // namespace

int main(int, char **)
{
    status::Start("memory_units", 2);
    status::Begin("waiting for a memory unit");
    input::usb::Start();
    memory_units::Start();
    std::printf("memory_units: ready\n");
    std::vector<memory_units::MemoryUnit> units;
    auto start = std::chrono::steady_clock::now();
    auto slowestList = std::chrono::steady_clock::duration::zero();
    while (units.empty() && std::chrono::steady_clock::now() - start < WAIT_FOR_UNIT) {
        input::usb::PollHubs();
        auto listStart = std::chrono::steady_clock::now();
        units = memory_units::ListMemoryUnits();
        slowestList = std::max(slowestList, std::chrono::steady_clock::now() - listStart);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    Check(units.size() == 1, "one memory unit found", std::to_string(units.size()) + " unit(s)");
    auto slowestMs = std::chrono::duration_cast<std::chrono::milliseconds>(slowestList).count();
    Check(slowestMs < 5, "listing the units never waits", "slowest list " + std::to_string(slowestMs) + " ms");
    if (units.size() == 1) {
        status::Begin("reading and writing it");
        CheckUnit(units[0]);
    }
    std::printf("memory_units: done, %d passed, %d failed, %d skipped\n", passed, failed, skipped);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
