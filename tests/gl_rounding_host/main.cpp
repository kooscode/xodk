// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The OpenGL engine's RoundToInteger (src/engines/opengl/state/rounding.h) against std::lround, on the build machine:
// every half-integer tie and its neighbours in [-2^24, 2^24], and every 61st float in that range. Each check prints
// "gl_rounding_host: PASS name" or "gl_rounding_host: FAIL name: why"; the exit status is the number of failures.

#include "engines/opengl/state/rounding.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {

int failures = 0;

void Check(bool passed, const char *name, unsigned long long checked, unsigned long long wrong, float example)
{
    if (passed) {
        std::printf("gl_rounding_host: PASS %s (%llu values)\n", name, checked);
        return;
    }
    failures++;
    std::printf("gl_rounding_host: FAIL %s: %llu of %llu values differ, first %a\n", name, wrong, checked, static_cast<double>(example));
}

// Compares one value; counts it and keeps the first that differs.
void Compare(float value, unsigned long long &checked, unsigned long long &wrong, float &example)
{
    checked++;
    if (xodk::graphics::gl::RoundToInteger(value) != std::lround(value)) {
        if (wrong == 0)
            example = value;
        wrong++;
    }
}

constexpr float LIMIT = 16777216.0f;  // 2^24: every integer below it is a float

void TestTies()
{
    unsigned long long checked = 0;
    unsigned long long wrong = 0;
    float example = 0.0f;
    for (int32_t whole = -(1 << 23); whole < (1 << 23); whole++) {
        float tie = static_cast<float>(whole) + 0.5f;
        Compare(tie, checked, wrong, example);
        Compare(std::nextafter(tie, -LIMIT), checked, wrong, example);
        Compare(std::nextafter(tie, LIMIT), checked, wrong, example);
    }
    Check(wrong == 0, "half-integer ties and their neighbours", checked, wrong, example);
}

void TestSampled()
{
    unsigned long long checked = 0;
    unsigned long long wrong = 0;
    float example = 0.0f;
    uint32_t limitBits = 0;
    std::memcpy(&limitBits, &LIMIT, sizeof(limitBits));
    for (uint32_t bits = 0; bits <= limitBits; bits += 61) {
        for (uint32_t sign : {0u, 0x80000000u}) {
            uint32_t pattern = bits | sign;
            float value = 0.0f;
            std::memcpy(&value, &pattern, sizeof(value));
            Compare(value, checked, wrong, example);
        }
    }
    Check(wrong == 0, "every 61st float in [-2^24, 2^24]", checked, wrong, example);
}

}  // namespace

int main()
{
    TestTies();
    TestSampled();
    std::printf("gl_rounding_host: done, %d failed\n", failures);
    return failures;
}
