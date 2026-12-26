// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Memory units: lists the units plugged into the controllers every frame (console::memory_units::ListMemoryUnits sends
// them nothing, so it never waits), and browses the chosen unit's FATX volume: its size (ReadCapacity), its folders
// (ListDirectory) and a file's size and first bytes (ReadFile, with the size it reports when the file is above the
// limit). The calls that talk to the unit run only when a button asks for them.
//
// Controls: D-pad up and down choose, A opens a unit, a folder or a file, B goes back up.

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
#include <xodk.hpp>

using namespace xodk;
using debug::screen::Print;
namespace gamepad = xodk::input::gamepad;
namespace memory_units = xodk::console::memory_units;
using console::storage::DirectoryEntry;
using console::storage::ListResult;

namespace {

// The most of a file read: more gives TOO_LARGE and the file's size.
constexpr size_t READ_LIMIT = 64 * 1024;
// The bytes of a file shown.
constexpr size_t SHOWN_BYTES = 64;
// The rows of a list shown at once.
constexpr size_t SHOWN_ROWS = 18;

struct State {
    std::vector<memory_units::MemoryUnit> units;  // ListMemoryUnits, each frame
    uint32_t openUnit = 0;                        // the unit being browsed, 0 for the list of units
    uint32_t sectorCount = 0;                     // its size
    std::string folder;                           // the folder listed, "\" for the top
    std::vector<DirectoryEntry> entries;          // its entries
    size_t chosen = 0;                            // the row chosen
    std::vector<std::string> message;             // what the last action gave, under the list
    bool redraw = true;
};

std::string Describe(const memory_units::MemoryUnit &unit)
{
    char text[96];
    std::snprintf(text, sizeof(text), "port %d%s%c  %04x:%04x  %s", unit.port, unit.slot != 0 ? ", slot " : "", unit.slot != 0 ? unit.slot : ' ',
                  unit.vendorId, unit.productId, unit.sectorCount != 0 ? (std::to_string(unit.sectorCount / 2048) + " MB").c_str() : "size not read yet");
    return text;
}

void Say(State &state, std::vector<std::string> lines)
{
    state.message = std::move(lines);
    state.redraw = true;
}

// Lists the open unit's folder; on failure says why, with the driver's own account (LastFailure, LastNote).
void ListFolder(State &state)
{
    ListResult listed = memory_units::ListDirectory(state.openUnit, state.folder.c_str(), &state.entries);
    state.chosen = 0;
    std::vector<std::string> lines;
    if (listed != ListResult::SUCCESS)
        lines.push_back(std::string("Listing failed: ") + console::storage::DescribeListResult(listed));
    if (*memory_units::LastFailure() != '\0')
        lines.push_back(memory_units::LastFailure());
    if (*memory_units::LastNote() != '\0')
        lines.push_back(memory_units::LastNote());
    Say(state, lines);
}

void OpenUnit(State &state, const memory_units::MemoryUnit &unit)
{
    memory_units::AccessResult sized = memory_units::ReadCapacity(unit.id, &state.sectorCount);
    if (sized != memory_units::AccessResult::SUCCESS) {
        Say(state, {std::string("The unit did not give its size: ") + memory_units::DescribeAccessResult(sized)});
        return;
    }
    state.openUnit = unit.id;
    state.folder = "\\";
    ListFolder(state);
}

void ReadChosenFile(State &state, const DirectoryEntry &entry)
{
    std::string path = state.folder + entry.name;
    std::vector<uint8_t> contents;
    size_t fileSize = 0;
    memory_units::ReadFileResult read = memory_units::ReadFile(state.openUnit, path.c_str(), READ_LIMIT, &contents, &fileSize);
    char line[128];
    if (read == memory_units::ReadFileResult::TOO_LARGE) {
        std::snprintf(line, sizeof(line), "%s: %zu bytes, above the %zu-byte limit", entry.name.c_str(), fileSize, READ_LIMIT);
        Say(state, {line});
        return;
    }
    if (read != memory_units::ReadFileResult::SUCCESS) {
        Say(state, {entry.name + ": " + memory_units::DescribeReadFileResult(read), memory_units::LastFailure()});
        return;
    }
    std::vector<std::string> lines;
    std::snprintf(line, sizeof(line), "%s: %zu bytes; the first %zu:", entry.name.c_str(), contents.size(), std::min(contents.size(), SHOWN_BYTES));
    lines.push_back(line);
    for (size_t row = 0; row < std::min(contents.size(), SHOWN_BYTES); row += 16) {
        std::string hex;
        for (size_t index = row; index < std::min(row + 16, contents.size()); index++) {
            char byte[4];
            std::snprintf(byte, sizeof(byte), "%02x ", contents[index]);
            hex += byte;
        }
        lines.push_back("  " + hex);
    }
    Say(state, lines);
}

void GoUp(State &state)
{
    if (state.folder == "\\") {
        state.openUnit = 0;
        state.chosen = 0;
        Say(state, {});
        return;
    }
    // "\Saves\Title\" -> "\Saves\"
    state.folder.pop_back();
    state.folder.erase(state.folder.rfind('\\') + 1);
    ListFolder(state);
}

void OnButton(State &state, gamepad::Button button)
{
    size_t rows = state.openUnit == 0 ? state.units.size() : state.entries.size();
    if (button == gamepad::Button::DPAD_UP && state.chosen > 0) {
        state.chosen--;
        state.redraw = true;
    } else if (button == gamepad::Button::DPAD_DOWN && state.chosen + 1 < rows) {
        state.chosen++;
        state.redraw = true;
    } else if (button == gamepad::Button::B && state.openUnit != 0) {
        GoUp(state);
    } else if (button == gamepad::Button::A && state.chosen < rows) {
        if (state.openUnit == 0) {
            OpenUnit(state, state.units[state.chosen]);
            return;
        }
        const DirectoryEntry &entry = state.entries[state.chosen];
        if (entry.isDirectory) {
            state.folder += entry.name + "\\";
            ListFolder(state);
        } else {
            ReadChosenFile(state, entry);
        }
    }
}

void Draw(const State &state)
{
    debug::screen::Clear();
    if (state.openUnit == 0) {
        Print("Memory units (A: open)\n\n");
        if (state.units.empty())
            Print("  None: plug a memory unit into a controller.\n");
        for (size_t index = 0; index < state.units.size(); index++)
            Print("%s %s\n", index == state.chosen ? ">" : " ", Describe(state.units[index]).c_str());
    } else {
        Print("Unit %lu, %lu MB: %s   (A: open, B: up)\n\n", static_cast<unsigned long>(state.openUnit),
              static_cast<unsigned long>(state.sectorCount / 2048), state.folder.c_str());
        if (state.entries.empty())
            Print("  (empty)\n");
        size_t first = state.chosen >= SHOWN_ROWS ? state.chosen - SHOWN_ROWS + 1 : 0;
        for (size_t index = first; index < state.entries.size() && index < first + SHOWN_ROWS; index++) {
            const DirectoryEntry &entry = state.entries[index];
            if (entry.isDirectory)
                Print("%s %s\\\n", index == state.chosen ? ">" : " ", entry.name.c_str());
            else
                Print("%s %-42s %10llu\n", index == state.chosen ? ">" : " ", entry.name.c_str(), static_cast<unsigned long long>(entry.size));
        }
    }
    Print("\n");
    for (const std::string &line : state.message)
        Print("%s\n", line.c_str());
}

// Whether the units listed differ from the ones shown (a unit came, went or got its size).
bool Changed(const std::vector<memory_units::MemoryUnit> &shown, const std::vector<memory_units::MemoryUnit> &now)
{
    return !std::equal(shown.begin(), shown.end(), now.begin(), now.end(), [](const auto &a, const auto &b) {
        return a.id == b.id && a.sectorCount == b.sectorCount;
    });
}

}  // namespace

int main()
{
    if (!graphics::video::SetMode(640, 480, 32, graphics::video::DEFAULT_REFRESH_HZ))
        return 1;
    // The memory unit driver joins the USB host before the first hub walk, which gamepad::Start makes.
    input::usb::Start();
    memory_units::Start();
    gamepad::Start();
    State state;
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                OnButton(state, event.button);
        }
        std::vector<memory_units::MemoryUnit> units = memory_units::ListMemoryUnits();
        if (Changed(state.units, units)) {
            state.units = std::move(units);
            state.chosen = std::min(state.chosen, state.units.empty() ? 0 : state.units.size() - 1);
            bool stillThere = std::any_of(state.units.begin(), state.units.end(), [&](const memory_units::MemoryUnit &unit) {
                return unit.id == state.openUnit;
            });
            if (state.openUnit != 0 && !stillThere) {
                state.openUnit = 0;
                Say(state, {"The unit was pulled out."});
            }
            state.redraw = true;
        }
        if (state.redraw) {
            Draw(state);
            state.redraw = false;
        }
        graphics::video::WaitForVerticalBlank();
    }
}
