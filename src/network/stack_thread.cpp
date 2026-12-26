// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The network stack's thread as SDK code above the sockets uses it ("network/stack_thread.h"), on lwIP's raw
// interfaces: its core lock, UDP control blocks with a receive callback, its timeouts, and a network interface whose
// output function hands each packet to a carrier. lwIP calls every callback here with the core lock held.

#include "network/stack_thread.h"

#include <algorithm>
#include "runtime/threads/stacks.h"
#include <atomic>
#include <cstring>
#include <lwip/ip.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/priv/tcp_priv.h>
#include <lwip/prot/ip4.h>
#include <lwip/tcp.h>
#include <lwip/tcpip.h>
#include <lwip/timeouts.h>
#include <lwip/udp.h>
#include "runtime/kernel/kernel.h"

namespace xodk::network {

namespace {

// lwIP keeps an address as a 32-bit value in network order, the octets in memory as they are written.
ip_addr_t StackAddressOf(Ipv4Address value)
{
    ip4_addr_t address;
    std::memcpy(&address.addr, value.octets.data(), sizeof(address.addr));
    ip_addr_t whole;
    ip_addr_copy_from_ip4(whole, address);
    return whole;
}

Ipv4Address AddressOf(const ip_addr_t *value)
{
    Ipv4Address address = ANY_ADDRESS;
    if (value != nullptr && IP_IS_V4(value))
        std::memcpy(address.octets.data(), &ip_2_ip4(value)->addr, address.octets.size());
    return address;
}

uint32_t WordOf(Ipv4Address address)
{
    uint32_t word = 0;
    std::memcpy(&word, address.octets.data(), sizeof(word));
    return word;
}

// --- The stack's thread

// The deepest the stack's thread has been found in its stack, in bytes from the stack's base.
std::atomic<size_t> deepestStackBytes = 0;

// Notes how deep the calling thread is in its stack, when it is the stack's thread.
void NoteStackDepth()
{
    auto *thread = static_cast<PKTHREAD>(xodk_lwip_get_stack_thread());
    if (thread == nullptr || thread != KeGetCurrentThread())
        return;
    char marker = 0;
    size_t depth = static_cast<size_t>(static_cast<char *>(thread->StackBase) - &marker);
    if (depth > deepestStackBytes.load(std::memory_order_relaxed))
        deepestStackBytes.store(depth, std::memory_order_relaxed);
}

// --- The carried interface's state

// The one carried interface: lwIP's interface, the object that added it, a buffer for a packet that the stack hands
// over in several pieces, and the limit on datagrams to its subnet (network order; a mask of 0 with a limit of
// SIZE_MAX: no interface).
struct netif carriedNetif;
CarriedInterface *carriedOwner = nullptr;
constexpr size_t MAXIMUM_CARRIED_PACKET_BYTES = 1500;
std::array<std::byte, MAXIMUM_CARRIED_PACKET_BYTES> carriedPacket;
std::atomic<uint32_t> limitedSubnet = 0;
std::atomic<uint32_t> limitedMask = 0;
std::atomic<size_t> datagramLimit = SIZE_MAX;
// The interface's own address, in network order; read only while there is an interface.
std::atomic<uint32_t> carriedAddress = 0;

}  // namespace

// --- The lock

StackLock::StackLock()
{
    LOCK_TCPIP_CORE();
}

StackLock::~StackLock()
{
    UNLOCK_TCPIP_CORE();
}

bool IsStackLockHeld()
{
    return xodk_lwip_is_core_locked() != 0;
}

// --- The stack's callbacks

struct StackAccess {
    // lwIP's receive callback of a port's control block: the datagram in one piece goes to the receiver, and waits
    // in the port when the receiver leaves it or there is none.
    static void ReceiveDatagram(void *argument, struct udp_pcb *, struct pbuf *packet, const ip_addr_t *address, u16_t port)
    {
        auto *self = static_cast<StackDatagramPort *>(argument);
        Endpoint from{AddressOf(address), port};
        // A datagram in a chain of buffers (one put together from fragments) is copied into one; when there is no
        // memory for that, lwIP returns the chain and the datagram is dropped.
        if (packet->next != nullptr) {
            packet = pbuf_coalesce(packet, PBUF_RAW);
            if (packet->next != nullptr) {
                pbuf_free(packet);
                return;
            }
        }
        std::span<const std::byte> datagram(static_cast<const std::byte *>(packet->payload), packet->len);
        if (self->receiver != nullptr && self->receiver->ReceiveDatagram(datagram, from)) {
            pbuf_free(packet);
            return;
        }
        if (self->waitingCount == self->waiting.size()) {
            pbuf_free(static_cast<struct pbuf *>(self->waiting[0]));
            std::move(self->waiting.begin() + 1, self->waiting.end(), self->waiting.begin());
            std::move(self->senders.begin() + 1, self->senders.end(), self->senders.begin());
            self->waitingCount--;
        }
        self->waiting[self->waitingCount] = packet;
        self->senders[self->waitingCount] = from;
        self->waitingCount++;
    }

    // lwIP's timeout handler of a timer: the call, then the next period.
    static void ExpireTimer(void *argument)
    {
        auto *self = static_cast<StackTimer *>(argument);
        if (self->call == nullptr)
            return;
        self->call->RunPeriodicCall();
        if (self->call != nullptr)
            sys_timeout(static_cast<u32_t>(self->period.count()), ExpireTimer, self);
    }

    // lwIP's output function of the carried interface: the packet in one piece goes to the carrier.
    static err_t CarryPacket(struct netif *, struct pbuf *packet, const ip4_addr_t *)
    {
        NoteStackDepth();
        if (carriedOwner == nullptr || carriedOwner->carrier == nullptr)
            return ERR_RTE;
        std::span<const std::byte> whole(static_cast<const std::byte *>(packet->payload), packet->len);
        if (packet->next != nullptr) {
            if (packet->tot_len > carriedPacket.size())
                return ERR_VAL;
            pbuf_copy_partial(packet, carriedPacket.data(), packet->tot_len, 0);
            whole = std::span(carriedPacket).first(packet->tot_len);
        }
        switch (carriedOwner->carrier->CarryPacket(whole)) {
        case CarryResult::CARRIED:
            return ERR_OK;
        case CarryResult::NO_ROUTE:
            return ERR_RTE;
        case CarryResult::WOULD_BLOCK:
            return ERR_WOULDBLOCK;
        case CarryResult::NO_BUFFERS:
            return ERR_BUF;
        case CarryResult::REFUSED:
            break;
        }
        return ERR_VAL;
    }

    // True when the carried interface's carrier has no destination for address; false without an interface. Called
    // with the lock held.
    static bool HasNoDestination(Ipv4Address address)
    {
        return carriedOwner != nullptr && carriedOwner->carrier != nullptr && !carriedOwner->carrier->HasDestination(address);
    }

    // lwIP's set-up callback of the carried interface (netif_add): no link layer and no broadcast, so only 0.0.0.0
    // and 255.255.255.255 count as broadcast addresses on it.
    static err_t InitializeInterface(struct netif *interface)
    {
        interface->name[0] = 'c';
        interface->name[1] = 'i';
        interface->output = CarryPacket;
        interface->flags = NETIF_FLAG_LINK_UP;
        return ERR_OK;
    }
};

// --- UDP ports served on the stack's thread

StackDatagramPort::~StackDatagramPort()
{
    if (block == nullptr)
        return;
    StackLock lock;
    Close();
}

bool StackDatagramPort::Open(uint16_t port)
{
    if (block != nullptr)
        return true;
    if (!IsStarted())
        return false;
    struct udp_pcb *opened = udp_new_ip_type(IPADDR_TYPE_V4);
    if (opened == nullptr)
        return false;
    if (udp_bind(opened, IP4_ADDR_ANY, port) != ERR_OK) {
        udp_remove(opened);
        return false;
    }
    udp_recv(opened, StackAccess::ReceiveDatagram, this);
    block = opened;
    return true;
}

void StackDatagramPort::Close()
{
    if (block == nullptr)
        return;
    udp_remove(static_cast<struct udp_pcb *>(block));
    block = nullptr;
    for (size_t index = 0; index < waitingCount; index++)
        pbuf_free(static_cast<struct pbuf *>(waiting[index]));
    waitingCount = 0;
}

bool StackDatagramPort::IsOpen() const
{
    return block != nullptr;
}

void StackDatagramPort::SetReceiver(DatagramReceiver *newReceiver)
{
    receiver = newReceiver;
}

// The datagram is copied into a buffer of the stack's: the NIC sends from it after this call has returned.
bool StackDatagramPort::Send(Endpoint remote, std::span<const std::byte> datagram)
{
    NoteStackDepth();
    if (block == nullptr || datagram.size() > UINT16_MAX)
        return false;
    struct pbuf *packet = pbuf_alloc(PBUF_TRANSPORT, static_cast<u16_t>(datagram.size()), PBUF_RAM);
    if (packet == nullptr)
        return false;
    std::memcpy(packet->payload, datagram.data(), datagram.size());
    ip_addr_t address = StackAddressOf(remote.address);
    err_t sent = udp_sendto(static_cast<struct udp_pcb *>(block), packet, &address, remote.port);
    pbuf_free(packet);
    return sent == ERR_OK;
}

bool StackDatagramPort::Receive(std::span<std::byte> buffer, size_t *size, Endpoint *from)
{
    if (waitingCount == 0)
        return false;
    auto *packet = static_cast<struct pbuf *>(waiting[0]);
    *size = std::min<size_t>(packet->len, buffer.size());
    std::memcpy(buffer.data(), packet->payload, *size);
    *from = senders[0];
    pbuf_free(packet);
    std::move(waiting.begin() + 1, waiting.begin() + waitingCount, waiting.begin());
    std::move(senders.begin() + 1, senders.begin() + waitingCount, senders.begin());
    waitingCount--;
    return true;
}

// --- Calls on the stack's thread

StackTimer::~StackTimer()
{
    if (call == nullptr)
        return;
    StackLock lock;
    Stop();
}

void StackTimer::Start(PeriodicCall *newCall, std::chrono::milliseconds newPeriod)
{
    Stop();
    call = newCall;
    period = newPeriod;
    sys_timeout(static_cast<u32_t>(period.count()), StackAccess::ExpireTimer, this);
}

void StackTimer::Stop()
{
    if (call == nullptr)
        return;
    call = nullptr;
    sys_untimeout(StackAccess::ExpireTimer, this);
}

void StackTimer::Hurry()
{
    if (call == nullptr)
        return;
    sys_untimeout(StackAccess::ExpireTimer, this);
    sys_timeout(0, StackAccess::ExpireTimer, this);
}

// --- An interface whose packets the caller carries

CarriedInterface::~CarriedInterface()
{
    if (!added)
        return;
    StackLock lock;
    Remove();
}

bool CarriedInterface::Add(const CarriedInterfaceSettings &settings, PacketCarrier *newCarrier)
{
    if (added || carriedOwner != nullptr || !IsStarted() || settings.largestPacketBytes > carriedPacket.size())
        return false;
    ip_addr_t address = StackAddressOf(settings.address);
    ip_addr_t subnetMask = StackAddressOf(settings.subnetMask);
    carriedNetif = netif{};
    if (netif_add(&carriedNetif, ip_2_ip4(&address), ip_2_ip4(&subnetMask), IP4_ADDR_ANY4, nullptr, StackAccess::InitializeInterface, tcpip_input) ==
        nullptr)
        return false;
    carriedNetif.mtu = static_cast<u16_t>(settings.largestPacketBytes);
    netif_set_up(&carriedNetif);
    carrier = newCarrier;
    carriedOwner = this;
    added = true;
    limitedSubnet = WordOf(settings.address) & WordOf(settings.subnetMask);
    limitedMask = WordOf(settings.subnetMask);
    carriedAddress = WordOf(settings.address);
    datagramLimit = settings.largestDatagramBytes;
    return true;
}

void CarriedInterface::Remove()
{
    if (!added)
        return;
    datagramLimit = SIZE_MAX;
    limitedMask = 0;
    limitedSubnet = 0;
    netif_set_down(&carriedNetif);
    netif_remove(&carriedNetif);
    carriedOwner = nullptr;
    carrier = nullptr;
    added = false;
}

bool CarriedInterface::IsAdded() const
{
    return added;
}

namespace {

// An IP packet in a buffer of the stack's own, or null when it has no memory for one.
struct pbuf *CopyToStackBuffer(std::span<const std::byte> ipPacket)
{
    if (ipPacket.size() > UINT16_MAX)
        return nullptr;
    struct pbuf *packet = pbuf_alloc(PBUF_RAW, static_cast<u16_t>(ipPacket.size()), PBUF_RAM);
    if (packet != nullptr)
        std::memcpy(packet->payload, ipPacket.data(), ipPacket.size());
    return packet;
}

}  // namespace

// The packet joins the queue of the stack's thread, as a frame from the NIC does.
bool CarriedInterface::DeliverPacket(std::span<const std::byte> ipPacket)
{
    struct pbuf *packet = added ? CopyToStackBuffer(ipPacket) : nullptr;
    if (packet == nullptr)
        return false;
    if (tcpip_inpkt(packet, &carriedNetif, ip_input) != ERR_OK) {
        pbuf_free(packet);
        return false;
    }
    return true;
}

bool CarriedInterface::DeliverPacketAtOnce(std::span<const std::byte> ipPacket)
{
    struct pbuf *packet = added ? CopyToStackBuffer(ipPacket) : nullptr;
    if (packet == nullptr)
        return false;
    // The stack frees a packet it took, whatever it did with it.
    if (ip_input(packet, &carriedNetif) != ERR_OK)
        pbuf_free(packet);
    return true;
}

size_t CarriedInterface::ListConnections(Ipv4Address remote, std::span<ConnectionEnd> ends) const
{
    ip_addr_t address = StackAddressOf(remote);
    size_t count = 0;
    for (const struct tcp_pcb *connection = tcp_active_pcbs; connection != nullptr; connection = connection->next) {
        if (!ip_addr_eq(&connection->remote_ip, &address))
            continue;
        if (count < ends.size())
            ends[count] = ConnectionEnd{connection->remote_port, connection->local_port, connection->rcv_nxt, connection->snd_nxt};
        count++;
    }
    return count;
}

size_t GetDatagramLimit(Ipv4Address address)
{
    size_t limit = datagramLimit.load(std::memory_order_relaxed);
    if (limit == SIZE_MAX || (WordOf(address) & limitedMask.load(std::memory_order_relaxed)) != limitedSubnet.load(std::memory_order_relaxed))
        return SIZE_MAX;
    return limit;
}

size_t GetCarriedDatagramLimit()
{
    return datagramLimit.load(std::memory_order_relaxed);
}

// The address is tested against the subnet first, so that a socket to any other address takes no lock for this.
bool IsCarriedAddressUnreachable(Ipv4Address address)
{
    if (GetDatagramLimit(address) == SIZE_MAX)
        return false;
    StackLock lock;
    return StackAccess::HasNoDestination(address);
}

bool IsCarriedInterfaceAddress(Ipv4Address address)
{
    return datagramLimit.load(std::memory_order_relaxed) != SIZE_MAX && WordOf(address) == carriedAddress.load(std::memory_order_relaxed);
}

// --- The stack's thread

StackThreadUse GetStackThreadUse()
{
    StackThreadUse use{deepestStackBytes.load(std::memory_order_relaxed), 0};
    auto *thread = static_cast<PKTHREAD>(xodk_lwip_get_stack_thread());
    if (thread == nullptr)
        return use;
    use.stackBytes = static_cast<size_t>(static_cast<char *>(thread->StackBase) - static_cast<char *>(thread->StackLimit));
    // The thread's deepest use as the stack diagnostics read it from the filling of its stack (runtime/threads/stacks.h).
    runtime::threads::StackUse measured{};
    auto threadId = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(reinterpret_cast<PETHREAD>(thread)->UniqueThread));
    if (runtime::threads::GetStackUseOfThread(threadId, &measured))
        use.deepestBytes = std::max(use.deepestBytes, measured.usedBytes);
    return use;
}

std::chrono::microseconds GetLongestStackThreadWait()
{
    return std::chrono::microseconds(xodk_lwip_get_longest_core_wait(0));
}

void ResetLongestStackThreadWait()
{
    static_cast<void>(xodk_lwip_get_longest_core_wait(1));
}

}  // namespace xodk::network

// lwIP's hook for every IPv4 packet that arrives (lwipopts.h), called with the core lock held before the stack reads
// more than the version: true, with the packet freed, for one that arrived on another interface than the carried one
// and has a source or a destination in the carried interface's subnet. The stack would otherwise take such a packet
// from the NIC for one of its sockets, as if the carrier had delivered it.
extern "C" int xodk_lwip_filter_ip4_input(struct pbuf *packet, struct netif *input)
{
    using namespace xodk::network;
    if (carriedOwner == nullptr || input == &carriedNetif || packet->len < IP_HLEN)
        return 0;
    const auto *header = static_cast<const struct ip_hdr *>(packet->payload);
    uint32_t mask = ip4_addr_get_u32(netif_ip4_netmask(&carriedNetif));
    uint32_t subnet = ip4_addr_get_u32(netif_ip4_addr(&carriedNetif)) & mask;
    if ((header->src.addr & mask) != subnet && (header->dest.addr & mask) != subnet)
        return 0;
    pbuf_free(packet);
    return 1;
}
