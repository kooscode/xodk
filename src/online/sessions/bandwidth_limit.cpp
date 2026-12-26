// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The allowance of "online/sessions/bandwidth_limit.h", kept as one tick: the time up to which the line counts as
// busy. Ticks are milliseconds that wrap at 32 bits, so two of them are compared by the sign of their difference.

#include "online/sessions/bandwidth_limit.h"

#include <algorithm>

namespace xodk::online::sessions {

namespace {

// The word's parts: the rate with the low byte's bits cleared, not shifted, and the burst's seconds in the low byte.
constexpr uint32_t RATE_MASK = 0xFFFFFF00;
constexpr uint32_t BURST_MASK = 0x000000FF;
constexpr uint32_t MINIMUM_BURST_SECONDS = 1;
constexpr uint32_t MAXIMUM_BURST_SECONDS = 3600;
constexpr uint32_t MILLISECONDS_PER_SECOND = 1000;

// What a packet costs beside its IP datagram's own bytes: the framing of the line it is counted on.
constexpr uint32_t LINE_FRAMING_BYTES = 26;
// Bits a byte times milliseconds a second: bytes times this over the rate is the line time in milliseconds.
constexpr uint32_t MILLISECOND_BITS_PER_BYTE = 8000;
// What each packet costs on top of its line time.
constexpr uint32_t PACKET_MILLISECONDS = 1;

// True when tick first is later than tick second.
bool IsLater(uint32_t first, uint32_t second)
{
    return static_cast<int32_t>(first - second) > 0;
}

}  // namespace

uint32_t GetBandwidthRate(uint32_t word)
{
    uint32_t rate = word & RATE_MASK;
    return rate == 0 ? 0 : std::clamp(rate, MINIMUM_BANDWIDTH_RATE, MAXIMUM_BANDWIDTH_RATE);
}

uint32_t GetBandwidthBurst(uint32_t word)
{
    return std::clamp(word & BURST_MASK, MINIMUM_BURST_SECONDS, MAXIMUM_BURST_SECONDS) * MILLISECONDS_PER_SECOND;
}

void BandwidthLimit::Set(uint32_t word, uint32_t now)
{
    rate = GetBandwidthRate(word);
    burst = GetBandwidthBurst(word);
    busyUntil = now;
}

// The packet's line time starts where the line becomes free, or now on an idle line: an idle line saves nothing up.
// The packet leaves when the line would then be busy for less than the burst from now on.
bool BandwidthLimit::TakePacket(size_t ipBytes, uint32_t now)
{
    if (rate == 0)
        return true;
    uint32_t start = IsLater(busyUntil, now) ? busyUntil : now;
    uint32_t cost = (static_cast<uint32_t>(ipBytes) + LINE_FRAMING_BYTES) * MILLISECOND_BITS_PER_BYTE / rate + PACKET_MILLISECONDS;
    if (static_cast<int32_t>(start + cost - now) >= static_cast<int32_t>(burst))
        return false;
    busyUntil = start + cost;
    return true;
}

uint32_t BandwidthLimit::GetRate() const
{
    return rate;
}

}  // namespace xodk::online::sessions
