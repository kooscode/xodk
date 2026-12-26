// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What SDK code above the sockets uses to work on the network stack's own thread, where every packet arrives: the
// stack's lock, UDP ports whose datagrams are handed over as they arrive, calls made there at a steady period, and an
// interface whose packets the caller carries itself. The console sessions of the online area are built on it
// (online/sessions/console_stack.h).
//
// The stack runs under one lock. Its thread holds the lock while it handles what arrived and while it runs a timer;
// a socket function takes it for the time it spends in the stack. Everything this header hands a caller (a
// datagram, a periodic call, a packet to carry) is handed over with the lock held, and every function below is
// called with the lock held unless its comment says otherwise. The lock is therefore the one guard a client needs for
// its own state: what the stack's thread and the title's threads both touch is touched under a StackLock.
//
//     network::StackLock lock;              // on a title's thread; the stack's thread has it already
//     port.Send(remote, datagram);
//
// The lock nests for the thread that holds it. A thread that holds it must not call a socket function that can wait
// (a receive, an accept, a connect, a send on a full connection): what it waits for arrives through the stack, which
// stands still while the lock is held.

#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <xodk/network/sockets.hpp>

namespace xodk::network {

// --- The lock

// Holds the stack's lock from its construction to its destruction; on a thread that holds it already it changes
// nothing. Constructed without the lock or with it.
class StackLock {
public:
    StackLock();
    ~StackLock();
    StackLock(const StackLock &) = delete;
    StackLock &operator=(const StackLock &) = delete;
};

// True on a thread that holds the stack's lock. Called with the lock or without it.
[[nodiscard]] bool IsStackLockHeld();

// --- UDP ports served on the stack's thread

// What takes a port's datagrams as they arrive.
class DatagramReceiver {
public:
    virtual ~DatagramReceiver() = default;

    // A datagram that arrived on the port, on the stack's thread; datagram is valid during the call only. False
    // leaves the datagram with the port, for StackDatagramPort::Receive.
    [[nodiscard]] virtual bool ReceiveDatagram(std::span<const std::byte> datagram, Endpoint from) = 0;
};

// The stack's callbacks into the classes below (stack_thread.cpp).
struct StackAccess;

// A UDP port on every address of the console, outside the socket layer: what arrives goes to the port's receiver at
// once, and what the receiver leaves (or everything, without a receiver) waits in the port, the oldest dropped when
// MAXIMUM_WAITING_DATAGRAMS wait.
class StackDatagramPort {
public:
    static constexpr size_t MAXIMUM_WAITING_DATAGRAMS = 8;

    StackDatagramPort() = default;
    // Closes the port; called without the lock.
    ~StackDatagramPort();
    StackDatagramPort(const StackDatagramPort &) = delete;
    StackDatagramPort &operator=(const StackDatagramPort &) = delete;

    // Opens the port; false when the network is not started, another socket has the port or there is no memory.
    [[nodiscard]] bool Open(uint16_t port);
    void Close();
    [[nodiscard]] bool IsOpen() const;

    // Who gets the datagrams as they arrive; null for nobody.
    void SetReceiver(DatagramReceiver *receiver);

    // Sends one datagram from the port; false when the stack does not take it.
    [[nodiscard]] bool Send(Endpoint remote, std::span<const std::byte> datagram);

    // Takes the oldest datagram that waits in the port; false when none does. One longer than buffer is cut.
    [[nodiscard]] bool Receive(std::span<std::byte> buffer, size_t *size, Endpoint *from);

private:
    friend struct StackAccess;
    void *block = nullptr;  // the stack's control block of the port
    DatagramReceiver *receiver = nullptr;
    std::array<void *, MAXIMUM_WAITING_DATAGRAMS> waiting{};  // the stack's buffers, oldest first
    std::array<Endpoint, MAXIMUM_WAITING_DATAGRAMS> senders{};
    size_t waitingCount = 0;
};

// --- Calls on the stack's thread

class PeriodicCall {
public:
    virtual ~PeriodicCall() = default;

    // Called on the stack's thread, outside its handling of any packet.
    virtual void RunPeriodicCall() = 0;
};

// Calls a PeriodicCall on the stack's thread every period, as one of the stack's own timers, until it is stopped.
class StackTimer {
public:
    StackTimer() = default;
    // Stops the timer; called without the lock.
    ~StackTimer();
    StackTimer(const StackTimer &) = delete;
    StackTimer &operator=(const StackTimer &) = delete;

    void Start(PeriodicCall *call, std::chrono::milliseconds period);
    void Stop();

    // Has the next call come as soon as the stack's thread is done with what it handles now, instead of at the end
    // of the period; the calls after it follow at the period again. Asked for on another thread, the call comes
    // when the stack's thread next wakes, which is within a period. Nothing on a stopped timer.
    void Hurry();

private:
    friend struct StackAccess;
    PeriodicCall *call = nullptr;
    std::chrono::milliseconds period{0};
};

// --- An interface whose packets the caller carries

// What became of a packet the stack routed to a carried interface. A socket's send answers with the error beside it.
enum class CarryResult : uint8_t {
    CARRIED,
    NO_ROUTE,     // nothing behind the packet's destination: EHOSTUNREACH
    WOULD_BLOCK,  // the carrier holds as much as it may: EWOULDBLOCK
    NO_BUFFERS,   // the carrier has no room left: ENOBUFS
    REFUSED,      // a packet the carrier cannot carry: EINVAL
};

class PacketCarrier {
public:
    virtual ~PacketCarrier() = default;

    // An IPv4 packet the stack routed to the interface, in one piece; valid during the call only. Called inside the
    // stack's own sending: the carrier must not hand the stack a packet (DeliverPacket) before it returns.
    [[nodiscard]] virtual CarryResult CarryPacket(std::span<const std::byte> ipPacket) = 0;

    // True when the carrier has somewhere to carry a packet for destination, an address of the interface's subnet;
    // false for an address nothing stands behind, or nothing any more.
    [[nodiscard]] virtual bool HasDestination(Ipv4Address destination) = 0;
};

struct CarriedInterfaceSettings {
    Ipv4Address address;          // the interface's own, which sockets send from and receive at
    Ipv4Address subnetMask;       // with address: the destinations routed to the interface
    size_t largestPacketBytes;    // the largest IP packet it carries: TCP segments are sized to it, longer datagrams fragmented
    size_t largestDatagramBytes;  // the most data a UDP datagram to it may have: a longer send fails with EMSGSIZE
};

// One end of a TCP connection of the stack, as a reset from the other end must name it.
struct ConnectionEnd {
    uint16_t remotePort;
    uint16_t localPort;
    uint32_t expectedSequenceNumber;  // the next byte the stack expects from the other end
    uint32_t sentSequenceNumber;      // the next byte the stack will send
};

// A network interface of the stack beside the NIC's, without a link of its own: the stack hands the carrier every IP
// packet it routes to the interface's subnet, and takes the IP packets the carrier delivers. One exists at a time.
// While it exists, a packet that arrives on another interface with a source or a destination in its subnet is
// dropped: only the carrier speaks for those addresses, so nobody on the NIC's network can pass for one of them.
class CarriedInterface {
public:
    CarriedInterface() = default;
    // Removes the interface; called without the lock.
    ~CarriedInterface();
    CarriedInterface(const CarriedInterface &) = delete;
    CarriedInterface &operator=(const CarriedInterface &) = delete;

    // Adds the interface to the stack; false when the network is not started, an interface is carried already, or
    // the stack refuses it.
    [[nodiscard]] bool Add(const CarriedInterfaceSettings &settings, PacketCarrier *carrier);
    void Remove();
    [[nodiscard]] bool IsAdded() const;

    // Hands the stack an IPv4 packet that arrived for the interface, as if it came from a link: the stack's thread
    // handles it after what was handed over before it, so this may be called from a datagram's receiver and from a
    // carrier. False when the interface is not added or the stack has no memory or no room in its queue.
    [[nodiscard]] bool DeliverPacket(std::span<const std::byte> ipPacket);

    // The same, handled before the call returns: from a periodic call only, where the stack is inside no packet's
    // handling.
    [[nodiscard]] bool DeliverPacketAtOnce(std::span<const std::byte> ipPacket);

    // The stack's TCP connections whose other end is remote, connections being opened included, into ends; how many
    // there are in all, which may be more than ends holds.
    [[nodiscard]] size_t ListConnections(Ipv4Address remote, std::span<ConnectionEnd> ends) const;

private:
    friend struct StackAccess;
    bool added = false;
    PacketCarrier *carrier = nullptr;
};

// The most data a UDP datagram to address may have when it leaves through a carried interface; SIZE_MAX for every
// other address. Called with the lock or without it.
[[nodiscard]] size_t GetDatagramLimit(Ipv4Address address);

// The limit of the carried interface, whatever the address; SIZE_MAX while none is added. Called with the lock or
// without it.
[[nodiscard]] size_t GetCarriedDatagramLimit();

// True for an address of the carried interface's subnet that its carrier has no destination for: a socket's connect
// to it fails at once with EHOSTUNREACH, and nothing is sent. False for every other address. Called without the lock.
[[nodiscard]] bool IsCarriedAddressUnreachable(Ipv4Address address);

// True for the carried interface's own address: a socket that sends through the interface has it as its local
// address, which stands for no address of the console. Called with the lock or without it.
[[nodiscard]] bool IsCarriedInterfaceAddress(Ipv4Address address);

// --- The stack's thread

// The deepest the stack's thread has been in its stack since it started, whatever ran on it (the stack's own work,
// SDK code on the thread, and the interrupts and DPCs that arrived while it ran), and the size of that stack, in
// bytes: how much room is left. A stack that overflows stops the console without a bug check. Called with the lock
// or without it.
struct StackThreadUse {
    size_t deepestBytes;
    size_t stackBytes;
};

[[nodiscard]] StackThreadUse GetStackThreadUse();

// The longest the stack's thread has waited for the lock, which another thread held, since the last reset: how long
// the handling of a packet or a timer was put off. Called with the lock or without it.
[[nodiscard]] std::chrono::microseconds GetLongestStackThreadWait();
void ResetLongestStackThreadWait();

}  // namespace xodk::network
