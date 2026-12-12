// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The steps run before the title ends (title.hpp, "Leaving the title").

#include <xodk/title/title.hpp>

#include <array>
#include <cstddef>

namespace xodk::title {

namespace {

constexpr size_t MAXIMUM_EXIT_STEPS = 16;

// The steps added, in the order they were added.
std::array<ExitStep, MAXIMUM_EXIT_STEPS> exitSteps{};
size_t exitStepCount = 0;

}  // namespace

void AddExitStep(ExitStep step)
{
    if (step == nullptr || exitStepCount == MAXIMUM_EXIT_STEPS)
        return;
    for (size_t index = 0; index < exitStepCount; index++) {
        if (exitSteps[index] == step)
            return;
    }
    exitSteps[exitStepCount++] = step;
}

void RunExitSteps()
{
    // A step that launches or reboots itself must not run the list again.
    size_t count = exitStepCount;
    exitStepCount = 0;
    while (count > 0) {
        count--;
        exitSteps[count]();
    }
}

}  // namespace xodk::title
