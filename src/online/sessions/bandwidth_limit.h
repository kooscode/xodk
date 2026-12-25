// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The limit an online service sets on what a title sends to other consoles. The reply that grants a sign-in its
// services carries one word for it (logon::Logon::GetBandwidthLimit): a rate in bits per second and the length of the
// longest burst. A console holds one allowance for all its associations with other consoles and for both kinds of
// socket, as line time: each packet of a title's TCP or UDP socket costs the time its IP datagram and 26 bytes of
// framing take on a line of that rate, and one millisecond more; the time is given back as it passes, never more of
// it than the burst. A packet that would take the line beyond the burst is dropped where it would leave, after it was
// sealed, and costs nothing; the socket that sent it is told nothing. What the console's own stack sends (pulses and
// the other messages between two stacks, key exchanges, quality probes) and what travels to the sign-in's gateway is
// neither tested nor counted.
//
//     sessions::BandwidthLimit limit;
//     limit.Set(logon.GetBandwidthLimit(), tick);         // at each sign-in
//     if (limit.TakePacket(ipDatagramBytes, tick))        // tick: a millisecond clock that wraps at 32 bits
//         ... the datagram leaves ...

#pragma once

#include <cstddef>
#include <cstdint>

namespace xodk::online::sessions {

// The rate a sign-in's bandwidth word sets, in bits per second: the word with its low byte cleared, kept between
// MINIMUM_BANDWIDTH_RATE and MAXIMUM_BANDWIDTH_RATE; 0, for a word whose upper three bytes are 0, is no limit at all.
inline constexpr uint32_t MINIMUM_BANDWIDTH_RATE = 4000;
inline constexpr uint32_t MAXIMUM_BANDWIDTH_RATE = 100'000'000;

[[nodiscard]] uint32_t GetBandwidthRate(uint32_t word);

// The longest burst the word allows, in milliseconds of line time: its low byte in seconds, at least one.
[[nodiscard]] uint32_t GetBandwidthBurst(uint32_t word);

class BandwidthLimit {
public:
    // Takes a sign-in's bandwidth word at tick now: the whole burst is available from then on.
    void Set(uint32_t word, uint32_t now);

    // Tests a packet whose IP datagram (the IP and UDP headers and the sealed packet) is ipBytes long, at tick now.
    // True: the packet leaves, and its line time is taken. False: the packet is to be dropped, and nothing is taken.
    // Always true without a limit.
    [[nodiscard]] bool TakePacket(size_t ipBytes, uint32_t now);

    // The rate in force, in bits per second; 0 for none.
    [[nodiscard]] uint32_t GetRate() const;

private:
    uint32_t rate = 0;       // bits per second; 0: no limit
    uint32_t burst = 0;      // milliseconds
    uint32_t busyUntil = 0;  // the tick up to which the line counts as busy
};

}  // namespace xodk::online::sessions
