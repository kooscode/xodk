// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2022 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The console's ethernet controller (the nForce MCPX NIC): a ring of receive buffers the NIC fills and hands to a
// callback, and a ring of transmit descriptors for packets of up to four buffers. lwIP runs on it through
// <xodk/network/network.hpp>; a title that wants raw ethernet frames uses it directly. The C API is
// <xodk/network/nic.h>.

#pragma once

#include <cstddef>
#include <cstdint>

namespace xodk::network::nic {

// The size of each receive buffer: more than the largest ethernet frame, and half a page, so no buffer crosses a page.
inline constexpr size_t RECEIVE_BUFFER_BYTES = 2048;

// The most buffers one transmitted packet has.
inline constexpr size_t MAX_BUFFERS_PER_PACKET = 4;

enum class StartResult : uint8_t {
    SUCCESS,
    OUT_OF_MEMORY,
    NO_MAC_ADDRESS,      // the EEPROM has no ethernet address
    TRANSCEIVER_FAILED,  // the PHY did not start
    INTERRUPT_TAKEN,     // another driver has the NIC's interrupt
    ALREADY_RUNNING,     // Start was called again before Stop; the NIC runs on as it was
};

[[nodiscard]] const char *DescribeStartResult(StartResult result);

// Called (at DPC level) with a received frame; the buffer goes back to the NIC with ReleaseReceiveBuffer.
using ReceiveCallback = void (*)(void *buffer, uint16_t length);

// Called (at DPC level) when a transmitted buffer is done with, or when Stop gives it back unsent.
using TransmitCallback = void (*)(void *context);

// Called (at DPC level) when the cable is plugged in or pulled out.
using LinkCallback = void (*)(bool linkUp);

// One buffer of a packet to transmit: it must not cross a page. callback (or null) runs when the NIC is done with it.
struct TransmitBuffer {
    void *address;
    size_t length;
    TransmitCallback callback;
    void *context;
};

// Starts the NIC with receiveBufferCount (at least 2) receive buffers and transmitQueueSize transmit descriptors.
// linkChanged (or null) hears of link changes.
[[nodiscard]] StartResult Start(size_t receiveBufferCount, ReceiveCallback received, size_t transmitQueueSize, LinkCallback linkChanged);

// Stops the NIC, gives back the queued transmit buffers through their callbacks, and frees the rings. Nothing happens
// when it is not running.
void Stop();

// Stops sending and receiving for a while: transmit packets wait, received frames are dropped.
void PauseTransfers();
void ResumeTransfers();

// The NIC's 6-byte MAC address.
[[nodiscard]] const uint8_t *GetMacAddress();

// How long a sender waits for transmit descriptors at most: a card that sends nothing any more (no link partner
// taking frames, a debugger that completes none) must not stop its sender, which holds the network stack's lock.
inline constexpr uint32_t TRANSMIT_WAIT_MILLISECONDS = 1000;

// Reserves count (1 to MAX_BUFFERS_PER_PACKET) transmit descriptors for SubmitTransmitBuffers, waiting until they are
// free, TRANSMIT_WAIT_MILLISECONDS at most. False when none came free in that time or the NIC is stopped: the packet
// is not sent. Thread-safe.
[[nodiscard]] bool ReserveTransmitBuffers(size_t count);

// Queues a packet of count reserved buffers. Thread-safe.
void SubmitTransmitBuffers(const TransmitBuffer *buffers, size_t count);

// Gives a receive buffer back to the NIC. Every buffer ReceiveCallback gets must come back. Thread-safe.
void ReleaseReceiveBuffer(void *buffer);

// Whether a cable is connected.
[[nodiscard]] bool IsLinkUp();

}  // namespace xodk::network::nic
