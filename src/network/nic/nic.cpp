// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2022 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The NIC driver: receive and transmit descriptor rings in contiguous memory, the NIC's interrupt handled in a DPC
// (link changes, received frames handed to the callback, sent buffers given back), and the transmit ring's free
// descriptors counted by a kernel semaphore so that senders wait for room. When a debugger on the console owns the card
// and offers its frame interface, the driver programs nothing and frames go through the interface (shared_card.h).

#include "network/nic/nic_registers.h"
#include "network/nic/shared_card.h"

#include <atomic>
#include <cassert>
#include <cstdlib>
#include <initializer_list>
#include <xodk/debug/output.hpp>
#include <xodk/network/nic.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::network::nic {

namespace {

// The NIC's interrupt line.
constexpr ULONG NIC_INTERRUPT_LINE = 4;

// A receive descriptor whose buffer address is this has no buffer.
constexpr uint32_t NO_BUFFER = 0;

// A ring descriptor as the NIC reads it.
struct [[gnu::packed]] Descriptor {
    uint32_t physicalAddress;
    uint16_t length;
    uint16_t flags;
};

static_assert(sizeof(Descriptor) == 8);

// What a transmit descriptor's buffer came with.
struct TransmitRecord {
    void *address;
    size_t length;
    TransmitCallback callback;
    void *context;
};

std::atomic<bool> running = false;
// Frames go through a debugger's frame interface (shared_card.h) instead of the card's rings.
bool sharedWithDebugger = false;
uint8_t macAddress[6];
uint32_t linkSpeed;
KDPC dpc;
KINTERRUPT interrupt;
ReceiveCallback receiveCallback;
LinkCallback linkCallback;

volatile Descriptor *receiveRing;
volatile Descriptor *transmitRing;
size_t receiveRingSize;
size_t transmitRingSize;
// The next receive descriptor to look at, the next one a released buffer goes into.
size_t receiveHead;
std::atomic<size_t> receiveTail;
// The oldest pending transmit descriptor, the next free one, and how many are pending.
size_t transmitHead;
std::atomic<size_t> transmitTail;
std::atomic<size_t> transmitPending;
KSEMAPHORE transmitFree;
TransmitRecord *transmitRecords;
uint8_t *receiveBuffers;
// Virtual minus physical address of the receive buffers.
uint32_t receiveVirtualOffset;

volatile uint32_t &Register(uint32_t offset)
{
    return *reinterpret_cast<volatile uint32_t *>(NIC_REGISTERS + offset);
}

void Delay(LONGLONG hundredsOfNanoseconds)
{
    LARGE_INTEGER interval;
    interval.QuadPart = -hundredsOfNanoseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

constexpr LONGLONG TEN_MICROSECONDS = 100;
constexpr LONGLONG FIFTY_MICROSECONDS = 500;

void DisableInterrupts()
{
    Register(REGISTER_INTERRUPT_MASK) = 0;
}

void EnableInterrupts()
{
    Register(REGISTER_INTERRUPT_MASK) = INTERRUPTS_ENABLED;
}

uint32_t PhysicalOfReceiveBuffer(void *buffer)
{
    auto address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buffer));
    return address == 0 ? 0 : address - receiveVirtualOffset;
}

void *ReceiveBufferAt(uint32_t physicalAddress)
{
    return physicalAddress == 0 ? nullptr : reinterpret_cast<void *>(physicalAddress + receiveVirtualOffset);
}

// Hands the received frames to the callback; frames with errors go straight back to the NIC.
void HandleReceived()
{
    while (receiveRing[receiveHead].physicalAddress != NO_BUFFER) {
        volatile Descriptor &descriptor = receiveRing[receiveHead];
        uint16_t flags = descriptor.flags;
        // The NIC still owns it.
        if ((flags & RECEIVE_AVAILABLE) != 0)
            break;
        bool usable = (flags & RECEIVE_DESCRIPTOR_VALID) != 0 && (flags & RECEIVE_ERRORS) == 0;
        if (usable) {
            uint16_t length = descriptor.length;
            if ((flags & RECEIVE_SUBTRACT_ONE) != 0 && length > 0)
                length--;
            void *buffer = ReceiveBufferAt(descriptor.physicalAddress);
            descriptor.physicalAddress = NO_BUFFER;
            receiveCallback(buffer, length);
        } else {
            ReleaseReceiveBuffer(ReceiveBufferAt(descriptor.physicalAddress));
        }
        receiveHead = (receiveHead + 1) % receiveRingSize;
    }
}

// Gives back the buffers the NIC has sent and frees their descriptors.
void HandleTransmitted()
{
    LONG freed = 0;
    while (transmitPending > 0) {
        if ((transmitRing[transmitHead].flags & TRANSMIT_VALID) != 0) {
            // Not sent yet: kick the transmitter so that it is.
            Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_KICK;
            break;
        }
        TransmitRecord &record = transmitRecords[transmitHead];
        // Buffers are locked while the NIC reads them.
        MmLockUnlockBufferPages(record.address, record.length, TRUE);
        if (record.callback != nullptr) {
            record.callback(record.context);
            record.callback = nullptr;
        }
        freed++;
        transmitHead = (transmitHead + 1) % transmitRingSize;
        transmitPending--;
    }
    KeReleaseSemaphore(&transmitFree, IO_NETWORK_INCREMENT, freed, FALSE);
}

// Reads the link's speed and duplex from the PHY; on a change, restarts the transfers and tells the callback.
void HandleLinkChange(uint32_t miiStatus, bool starting)
{
    uint32_t linkState = PhyGetLinkState(starting ? FALSE : TRUE);
    bool changed = (miiStatus & MII_LINK_CHANGE) != 0;
    if (changed)
        PauseTransfers();
    linkSpeed = (linkState & XNET_ETHERNET_LINK_10MBPS) != 0 ? LINK_SPEED_10MBPS : LINK_SPEED_100MBPS;
    if ((linkState & XNET_ETHERNET_LINK_FULL_DUPLEX) != 0)
        Register(REGISTER_DUPLEX_MODE) &= ~DUPLEX_MODE_HALF;
    else
        Register(REGISTER_DUPLEX_MODE) |= DUPLEX_MODE_HALF;
    if (changed) {
        ResumeTransfers();
        if (linkCallback != nullptr)
            linkCallback((linkState & XNET_ETHERNET_LINK_ACTIVE) != 0);
    }
}

void HandleInterrupts()
{
    for (;;) {
        uint32_t status = Register(REGISTER_INTERRUPT_STATUS);
        uint32_t miiStatus = Register(REGISTER_MII_STATUS);
        if (status == 0 && miiStatus == 0)
            break;
        // The link is read before the interrupt is acknowledged, so that reading it does not raise another.
        if ((status & INTERRUPT_LINK) != 0)
            HandleLinkChange(miiStatus, false);
        Register(REGISTER_MII_STATUS) = miiStatus;
        Register(REGISTER_INTERRUPT_STATUS) = status;
        if ((status & INTERRUPT_RECEIVE_ANY) != 0)
            HandleReceived();
        if ((status & INTERRUPT_TRANSMIT_ANY) != 0)
            HandleTransmitted();
        if ((status & INTERRUPT_RECEIVE_NO_BUFFER) != 0)
            Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_GET;
    }
}

// The service routine masks the NIC's interrupts and leaves the work to the DPC, which unmasks them.
BOOLEAN NTAPI ServiceInterrupt(PKINTERRUPT, PVOID)
{
    DisableInterrupts();
    KeInsertQueueDpc(&dpc, nullptr, nullptr);
    return TRUE;
}

void NTAPI RunDeferredWork(PKDPC, PVOID, PVOID, PVOID)
{
    HandleInterrupts();
    EnableInterrupts();
}

void FreeRings(void *descriptors)
{
    if (descriptors != nullptr)
        MmFreeContiguousMemory(descriptors);
    if (receiveBuffers != nullptr)
        MmFreeContiguousMemory(receiveBuffers);
    free(transmitRecords);
    receiveBuffers = nullptr;
    transmitRecords = nullptr;
}

// Resets the NIC's transfer engine: the reset with the disable bit, read back, at least 10 microseconds, then the
// disable bit alone. Both rings' next entries go back to the first.
void ResetRingPositions()
{
    Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_DISABLE | TRANSFER_RESET;
    [[maybe_unused]] volatile uint32_t readBack = Register(REGISTER_TRANSFER_CONTROL);
    Delay(TEN_MICROSECONDS);
    Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_DISABLE;
    Delay(TEN_MICROSECONDS);
}

// Resets the NIC and sets its fixed registers: address, filters, timings, rings.
void ResetController()
{
    PauseTransfers();
    // The reset with the disable bit returns both rings' places to their first entries; the reset alone does not, so a
    // card a previous title used would keep receiving into its old entry (OXOS's NIC requirements, 2026-11-28).
    ResetRingPositions();
    for (uint32_t offset : {REGISTER_MII_MASK, REGISTER_INTERRUPT_MASK, REGISTER_WAKE_UP_FLAGS, REGISTER_POLLING_CONTROL,
                            REGISTER_TRANSMIT_RING_ADDRESS, REGISTER_RECEIVE_RING_ADDRESS, REGISTER_TRANSMIT_POLL, REGISTER_LINK_SPEED})
        Register(offset) = 0;
    // Acknowledges whatever status is pending.
    Register(REGISTER_INTERRUPT_STATUS) = INTERRUPT_ALL;
    for (uint32_t offset : {REGISTER_TRANSMITTER_STATUS, REGISTER_RECEIVER_STATUS, REGISTER_MII_STATUS})
        Register(offset) = Register(offset);

    Register(REGISTER_MAC_ADDRESS_LOW) = macAddress[0] | (macAddress[1] << 8) | (macAddress[2] << 16) | (static_cast<uint32_t>(macAddress[3]) << 24);
    Register(REGISTER_MAC_ADDRESS_HIGH) = macAddress[4] | (macAddress[5] << 8);
    Register(REGISTER_MULTICAST_ADDRESS_LOW) = MULTICAST_MASK_LOW_NONE;
    Register(REGISTER_MULTICAST_ADDRESS_HIGH) = MULTICAST_MASK_HIGH_NONE;
    Register(REGISTER_MULTICAST_MASK_LOW) = MULTICAST_MASK_LOW_NONE;
    Register(REGISTER_MULTICAST_MASK_HIGH) = MULTICAST_MASK_HIGH_NONE;
    Register(REGISTER_OFFLOAD_CONFIGURATION) = OFFLOAD_NORMAL;
    Register(REGISTER_PACKET_FILTER) = PACKET_FILTER_OWN_ADDRESS;
    Register(REGISTER_DUPLEX_MODE) = DUPLEX_MODE_FORCE_HALF;
    // A pseudo-random slot time makes collisions with other stations less likely.
    Register(REGISTER_SLOT_TIME) = (static_cast<uint32_t>(rand() % 0xFF) & SLOT_TIME_RANDOM_MASK) | SLOT_TIME_10_100_FULL;
    Register(REGISTER_TRANSMIT_DEFERRAL) = TRANSMIT_DEFERRAL_10_100;
    Register(REGISTER_RECEIVE_DEFERRAL) = RECEIVE_DEFERRAL_DEFAULT;
    Register(REGISTER_RECEIVE_WATERMARK) = WATERMARK_DEFAULT;
    Register(REGISTER_TRANSMIT_WATERMARK) = WATERMARK_DEFAULT;

    // The NIC takes each ring's size less one.
    Register(REGISTER_TRANSMIT_RING_ADDRESS) = MmGetPhysicalAddress(const_cast<Descriptor *>(transmitRing));
    Register(REGISTER_RECEIVE_RING_ADDRESS) = MmGetPhysicalAddress(const_cast<Descriptor *>(receiveRing));
    Register(REGISTER_RING_SIZES) = ((receiveRingSize - 1) << RING_SIZES_RECEIVE_SHIFT) | (transmitRingSize - 1);
}

}  // namespace

const char *DescribeStartResult(StartResult result)
{
    switch (result) {
    case StartResult::SUCCESS:
        return "started";
    case StartResult::OUT_OF_MEMORY:
        return "not enough contiguous memory for the NIC's rings";
    case StartResult::NO_MAC_ADDRESS:
        return "the EEPROM has no ethernet address";
    case StartResult::TRANSCEIVER_FAILED:
        return "the ethernet transceiver did not start";
    case StartResult::INTERRUPT_TAKEN:
        return "another driver has the NIC's interrupt";
    case StartResult::ALREADY_RUNNING:
        return "the NIC is already running";
    }
    return "unknown result";
}

const uint8_t *GetMacAddress()
{
    return macAddress;
}

StartResult Start(size_t receiveBufferCount, ReceiveCallback received, size_t transmitQueueSize, LinkCallback linkChanged)
{
    if (running)
        return StartResult::ALREADY_RUNNING;
    assert(received != nullptr);
    assert(receiveBufferCount > 1);
    receiveCallback = received;
    linkCallback = linkChanged;
    receiveRingSize = receiveBufferCount;
    transmitRingSize = transmitQueueSize;

    // A debugger that owns the card offers its frame interface in the processor block.
    switch (FindDebuggerInterface()) {
    case DebuggerInterface::OFFERED: {
        // Shared and running before the first frame can arrive, so that its buffer comes back to the shared card.
        sharedWithDebugger = true;
        running = true;
        SharedCardStart shared = StartSharedCard(receiveBufferCount, received, transmitQueueSize, macAddress);
        if (shared == SharedCardStart::STARTED)
            return StartResult::SUCCESS;
        sharedWithDebugger = false;
        running = false;
        if (shared == SharedCardStart::OUT_OF_MEMORY)
            return StartResult::OUT_OF_MEMORY;
        break;
    }
    case DebuggerInterface::UNRECOGNISED:
        debug::output::Print("network: the processor block's frame interface slot holds no interface; the title takes the card\n");
        break;
    case DebuggerInterface::NONE:
        break;
    }

    ULONG type;
    if (!NT_SUCCESS(ExQueryNonVolatileSetting(XC_FACTORY_ETHERNET_ADDR, &type, macAddress, sizeof(macAddress), nullptr)))
        return StartResult::NO_MAC_ADDRESS;

    size_t descriptorBytes = (receiveRingSize + transmitRingSize) * sizeof(Descriptor);
    void *descriptors = MmAllocateContiguousMemoryEx(descriptorBytes, 0, 0xFFFFFFFF, 0, PAGE_READWRITE);
    transmitRecords = static_cast<TransmitRecord *>(calloc(transmitRingSize, sizeof(TransmitRecord)));
    receiveBuffers = static_cast<uint8_t *>(MmAllocateContiguousMemoryEx(receiveRingSize * RECEIVE_BUFFER_BYTES, 0, 0xFFFFFFFF, 0, PAGE_READWRITE));
    if (descriptors == nullptr || transmitRecords == nullptr || receiveBuffers == nullptr) {
        FreeRings(descriptors);
        return StartResult::OUT_OF_MEMORY;
    }
    RtlZeroMemory(descriptors, descriptorBytes);
    receiveRing = static_cast<volatile Descriptor *>(descriptors);
    transmitRing = receiveRing + receiveRingSize;
    receiveHead = 0;
    receiveTail = 0;
    transmitHead = 0;
    transmitTail = 0;
    transmitPending = 0;
    receiveVirtualOffset = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(receiveBuffers)) - MmGetPhysicalAddress(receiveBuffers);
    ResetController();

    // The PHY (transceiver) on MII address 1.
    Register(REGISTER_ADAPTER_CONTROL) = (1 << ADAPTER_PHY_SHIFT) | ADAPTER_PHY_VALID;
    Register(REGISTER_MII_SPEED) = MII_SPEED_BIT8 | MII_DELAY;
    Register(REGISTER_MII_MASK) = MII_LINK_CHANGE;
    Delay(FIFTY_MICROSECONDS);
    if (PhyInitialize(FALSE, nullptr) != STATUS_SUCCESS) {
        FreeRings(descriptors);
        return StartResult::TRANSCEIVER_FAILED;
    }
    Register(REGISTER_ADAPTER_CONTROL) |= ADAPTER_RUNNING;
    Delay(FIFTY_MICROSECONDS);

    KIRQL irql;
    ULONG vector = HalGetInterruptVector(NIC_INTERRUPT_LINE, &irql);
    KeInitializeInterrupt(&interrupt, ServiceInterrupt, nullptr, vector, irql, LevelSensitive, TRUE);
    KeInitializeDpc(&dpc, RunDeferredWork, nullptr);
    KeInitializeSemaphore(&transmitFree, static_cast<LONG>(transmitRingSize), static_cast<LONG>(transmitRingSize));
    HandleLinkChange(0, true);

    // Running before the receive ring is filled (ReleaseReceiveBuffer checks it) and the interrupt connected.
    [[maybe_unused]] bool wasRunning = running.exchange(true);
    assert(!wasRunning);
    for (size_t index = 0; index < receiveRingSize; index++)
        ReleaseReceiveBuffer(receiveBuffers + index * RECEIVE_BUFFER_BYTES);
    if (KeConnectInterrupt(&interrupt) == FALSE) {
        Stop();
        return StartResult::INTERRUPT_TAKEN;
    }
    EnableInterrupts();
    ResumeTransfers();
    return StartResult::SUCCESS;
}

void Stop()
{
    if (!running)
        return;
    if (sharedWithDebugger) {
        StopSharedCard();
        sharedWithDebugger = false;
        running = false;
        return;
    }
    // Masked and disconnected with interrupts off: a DPC queued by the service routine would otherwise unmask the NIC
    // after the handler is gone, and the next title would take its interrupt.
    __asm__ __volatile__("cli" ::: "memory");
    DisableInterrupts();
    Register(REGISTER_INTERRUPT_STATUS) = INTERRUPT_ALL;
    KeDisconnectInterrupt(&interrupt);
    KeRemoveQueueDpc(&dpc);
    DisableInterrupts();
    __asm__ __volatile__("sti" ::: "memory");

    PauseTransfers();
    [[maybe_unused]] bool wasRunning = running.exchange(false);
    assert(wasRunning);

    // The pending transmit buffers (oldest to newest) go back to their senders.
    for (size_t index = transmitHead; index != transmitTail; index = (index + 1) % transmitRingSize) {
        if (transmitRecords[index].callback != nullptr)
            transmitRecords[index].callback(transmitRecords[index].context);
    }
    // Wakes the senders waiting for descriptors; they see the NIC stopped.
    KeReleaseSemaphore(&transmitFree, IO_NETWORK_INCREMENT, static_cast<LONG>(transmitPending), FALSE);

    // Leaves the rings' places at their first entries, so the next title finds the card as after a cold boot.
    ResetRingPositions();
    DisableInterrupts();
    Register(REGISTER_INTERRUPT_STATUS) = INTERRUPT_ALL;
    FreeRings(const_cast<Descriptor *>(receiveRing));
}

void ResumeTransfers()
{
    if (sharedWithDebugger) {
        ResumeSharedCard();
        return;
    }
    Register(REGISTER_LINK_SPEED) = linkSpeed | LINK_SPEED_FORCE;
    Register(REGISTER_TRANSMITTER_CONTROL) |= TRANSMITTER_START;
    Register(REGISTER_RECEIVER_CONTROL) |= RECEIVER_START;
    Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_KICK | TRANSFER_GET;
}

void PauseTransfers()
{
    if (sharedWithDebugger) {
        PauseSharedCard();
        return;
    }
    Register(REGISTER_RECEIVER_CONTROL) &= ~RECEIVER_START;
    Register(REGISTER_TRANSMITTER_CONTROL) &= ~TRANSMITTER_START;
    // Lets the descriptors in flight finish (up to half a second), then stops DMA and waits for it to idle.
    for (int attempt = 0; attempt < 50000; attempt++) {
        bool busy = (Register(REGISTER_RECEIVER_STATUS) & RECEIVER_BUSY) != 0 || (Register(REGISTER_TRANSMITTER_STATUS) & TRANSMITTER_BUSY) != 0;
        if (!busy)
            break;
        Delay(TEN_MICROSECONDS);
    }
    Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_DISABLE;
    for (int attempt = 0; attempt < 10000; attempt++) {
        if ((Register(REGISTER_TRANSFER_CONTROL) & TRANSFER_IDLE) != 0)
            break;
        Delay(FIFTY_MICROSECONDS);
    }
    Register(REGISTER_TRANSFER_CONTROL) = 0;
}

// Takes one descriptor waiting, then the rest without waiting; when the rest are not free at once, gives them all back
// and starts over, so that two senders cannot each hold part of what they need.
bool ReserveTransmitBuffers(size_t count)
{
    assert(count > 0 && count <= MAX_BUFFERS_PER_PACKET);
    if (!running)
        return false;
    if (sharedWithDebugger)
        return ReserveSharedTransmit(count);
    LARGE_INTEGER limit;
    limit.QuadPart = -static_cast<LONGLONG>(TRANSMIT_WAIT_MILLISECONDS) * 10000;
    for (;;) {
        if (KeWaitForSingleObject(&transmitFree, Executive, KernelMode, FALSE, &limit) == STATUS_TIMEOUT)
            return false;
        if (!running)
            return false;
        size_t taken = 1;
        bool retry = false;
        while (taken < count) {
            LARGE_INTEGER noWait;
            noWait.QuadPart = 0;
            NTSTATUS status = KeWaitForSingleObject(&transmitFree, Executive, KernelMode, FALSE, &noWait);
            if (NT_SUCCESS(status) && status != STATUS_TIMEOUT) {
                taken++;
                continue;
            }
            KeReleaseSemaphore(&transmitFree, IO_NETWORK_INCREMENT, static_cast<LONG>(taken), FALSE);
            if (status != STATUS_TIMEOUT)
                return false;
            // Lets the other sender finish before trying again.
            LARGE_INTEGER pause;
            pause.QuadPart = -TEN_MICROSECONDS;
            KeDelayExecutionThread(UserMode, FALSE, &pause);
            retry = true;
            break;
        }
        if (!running)
            return false;
        if (!retry)
            return true;
    }
}

// The first descriptor is marked valid last, so that the NIC never sees part of a packet.
void SubmitTransmitBuffers(const TransmitBuffer *buffers, size_t count)
{
    assert(count > 0 && count <= MAX_BUFFERS_PER_PACKET);
    if (!running)
        return;
    if (sharedWithDebugger) {
        SubmitSharedTransmit(buffers, count);
        return;
    }
    for (size_t index = 0; index < count; index++) {
        [[maybe_unused]] auto start = reinterpret_cast<uintptr_t>(buffers[index].address);
        assert((start >> 12) == ((start + buffers[index].length - 1) >> 12));
    }
    // The descriptors are reserved (ReserveTransmitBuffers), so the ring cannot overrun.
    size_t first = transmitTail;
    while (!transmitTail.compare_exchange_weak(first, (first + count) % transmitRingSize)) {
        // first now holds the current tail; try again from it.
    }
    for (size_t index = 0; index < count; index++) {
        size_t slot = (first + index) % transmitRingSize;
        const TransmitBuffer &buffer = buffers[index];
        transmitRecords[slot] = TransmitRecord{buffer.address, buffer.length, buffer.callback, buffer.context};
        MmLockUnlockBufferPages(buffer.address, buffer.length, FALSE);
        transmitRing[slot].physicalAddress = MmGetPhysicalAddress(buffer.address);
        transmitRing[slot].length = static_cast<uint16_t>(buffer.length - 1);
        transmitRing[slot].flags = index != 0 ? TRANSMIT_VALID : 0;
    }
    transmitRing[(first + count - 1) % transmitRingSize].flags |= TRANSMIT_LAST_PACKET;
    transmitPending += count;
    transmitRing[first].flags |= TRANSMIT_VALID;
    Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_KICK;
}

void ReleaseReceiveBuffer(void *buffer)
{
    assert(buffer != nullptr);
    if (!running)
        return;
    if (sharedWithDebugger) {
        ReleaseSharedReceiveBuffer(buffer);
        return;
    }
    size_t slot = receiveTail;
    while (!receiveTail.compare_exchange_weak(slot, (slot + 1) % receiveRingSize)) {
        // slot now holds the current tail; try again from it.
    }
    receiveRing[slot].flags = 0;
    receiveRing[slot].physicalAddress = PhysicalOfReceiveBuffer(buffer);
    receiveRing[slot].length = static_cast<uint16_t>(RECEIVE_BUFFER_BYTES);
    receiveRing[slot].flags = RECEIVE_AVAILABLE;
    Register(REGISTER_TRANSFER_CONTROL) = TRANSFER_GET;
}

bool IsLinkUp()
{
    return (PhyGetLinkState(FALSE) & XNET_ETHERNET_LINK_ACTIVE) != 0;
}

}  // namespace xodk::network::nic
