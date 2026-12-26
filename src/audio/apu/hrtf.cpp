// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// The global HRTF entries: setting one from filter coefficients, or from the built-in measured filters (SONICOM,
// hrtf_filters.inc) for a direction. The table holds the right half-sphere; a source on the left takes the mirrored
// direction's filters with the ears swapped.

#include "audio/apu/driver.h"

#include <algorithm>
#include <cmath>

namespace xodk::audio::apu {

namespace {

constexpr int FILTER_TAPS = 31;

// One ear's measured filter: the taps (signed 8-bit) and that ear's delay in samples.
struct MeasuredFilter {
    uint8_t taps[FILTER_TAPS];
    uint8_t delay;
};

constexpr MeasuredFilter MEASURED_FILTERS[] = {
#include "hrtf_filters.inc"
};

constexpr int AZIMUTHS = 37;    // 0 to 180 degrees
constexpr int ELEVATIONS = 14;  // -40 to 90 degrees
constexpr int AZIMUTH_STEP = 5;
constexpr int ELEVATION_STEP = 10;
constexpr int LOWEST_ELEVATION = -40;

constexpr uint16_t FILTER_PAIRS[AZIMUTHS][ELEVATIONS] = {
#include "hrtf_index.inc"
};

static_assert(sizeof(MEASURED_FILTERS) / sizeof(MEASURED_FILTERS[0]) == 1036);

// A tap's byte for the HRIR methods.
uint32_t TapByte(int8_t tap)
{
    return static_cast<uint8_t>(tap);
}

}  // namespace

// The taps go two per ear a word (left, right, left, right); the last word has the last taps and the delay (in
// 1/512 samples, as a 16-bit value).
Result SetHrtfFilter(uint32_t index, const HrtfFilter &filter)
{
    if (index >= HRTF_ENTRIES)
        return Result::INVALID_PARAMETER;
    PioSection section;
    if (!WaitForPio(17))
        return Result::TIMED_OUT;
    WriteMethod(PIO_SET_CURRENT_HRTF_ENTRY, index);
    for (uint32_t word = 0; word < 15; word++) {
        uint32_t tap = word * 2;
        uint32_t value = TapByte(filter.left[tap]) | (TapByte(filter.right[tap]) << 8) | (TapByte(filter.left[tap + 1]) << 16)
                         | (TapByte(filter.right[tap + 1]) << 24);
        WriteMethod(PIO_SET_HRIR + word * 4, value);
    }
    uint32_t delay = static_cast<uint32_t>(filter.interauralDelay << 9) & 0xFFFF;
    WriteMethod(PIO_SET_HRIR_LAST, TapByte(filter.left[30]) | (TapByte(filter.right[30]) << 8) | (delay << 16));
    return Result::SUCCESS;
}

Result SetHrtfFilterFromAngles(uint32_t index, float azimuth, float elevation)
{
    if (index >= HRTF_ENTRIES)
        return Result::INVALID_PARAMETER;
    azimuth = std::clamp(azimuth, -180.0f, 180.0f);
    elevation = std::clamp(elevation, static_cast<float>(LOWEST_ELEVATION), 90.0f);
    // The nearest grid point: elevation in 10-degree steps, azimuth in 5-degree steps (any azimuth straight above).
    int snappedElevation = static_cast<int>(std::round(elevation / ELEVATION_STEP)) * ELEVATION_STEP;
    int snappedAzimuth = static_cast<int>(std::round(std::fabs(azimuth) / AZIMUTH_STEP)) * AZIMUTH_STEP;
    if (snappedElevation == 90)
        snappedAzimuth = 0;
    int column = std::clamp(snappedAzimuth / AZIMUTH_STEP, 0, AZIMUTHS - 1);
    int row = std::clamp((snappedElevation - LOWEST_ELEVATION) / ELEVATION_STEP, 0, ELEVATIONS - 1);
    uint16_t pair = FILTER_PAIRS[column][row];

    bool right = azimuth >= 0;
    const MeasuredFilter &leftEar = MEASURED_FILTERS[right ? pair : pair + 1];
    const MeasuredFilter &rightEar = MEASURED_FILTERS[right ? pair + 1 : pair];
    HrtfFilter filter;
    for (int tap = 0; tap < FILTER_TAPS; tap++) {
        filter.left[tap] = static_cast<int8_t>(leftEar.taps[tap]);
        filter.right[tap] = static_cast<int8_t>(rightEar.taps[tap]);
    }
    // The far ear's delay: positive delays the left ear (a source on the right), negative the right.
    filter.interauralDelay = right ? static_cast<int16_t>(leftEar.delay) : static_cast<int16_t>(-rightEar.delay);
    return SetHrtfFilter(index, filter);
}

}  // namespace xodk::audio::apu
