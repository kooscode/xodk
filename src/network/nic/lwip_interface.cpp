// SPDX-License-Identifier: BSD-3-Clause
// SPDX-FileCopyrightText: 2001-2004 Swedish Institute of Computer Science
// SPDX-FileCopyrightText: 2015 Matt Borgerson
// SPDX-FileCopyrightText: 2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2022 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The NIC as an lwIP network interface (after lwIP's ethernetif skeleton). Receiving is zero-copy: each received
// buffer becomes a custom pbuf whose free function hands the buffer back to the NIC. Sending hands a packet's pbufs to
// the NIC as transmit buffers (split at page boundaries), and frees the pbuf chain when the NIC is done with it.

#include "network/nic/lwip_interface.h"

#include <cassert>
#include <cstring>
#include <lwip/etharp.h>
#include <lwip/ethip6.h>
#include <lwip/memp.h>
#include <lwip/pbuf.h>
#include <lwip/snmp.h>
#include <lwip/stats.h>
#include <lwip/tcpip.h>
#include <xodk/network/nic.hpp>

namespace xodk::network::nic {

namespace {

// The receive buffers: enough for a full TCP window.
constexpr size_t RECEIVE_BUFFER_COUNT = 64;
static_assert(RECEIVE_BUFFER_COUNT >= TCP_WND / TCP_MSS, "the receive buffers must hold a full TCP window");

constexpr uint32_t LINK_BITS_PER_SECOND = 100 * 1000 * 1000;
constexpr uint32_t PAGE_BYTES = 4096;

struct netif *interface;

// A received buffer as a pbuf.
struct ReceivedPbuf {
    struct pbuf_custom pbuf;
    void *buffer;
};

LWIP_MEMPOOL_DECLARE(RECEIVED_PBUFS, RECEIVE_BUFFER_COUNT, sizeof(ReceivedPbuf), "Zero-copy received pbufs");

void FreeReceivedPbuf(struct pbuf *pbuf)
{
    auto *received = reinterpret_cast<ReceivedPbuf *>(pbuf);
    ReleaseReceiveBuffer(received->buffer);
    LWIP_MEMPOOL_FREE(RECEIVED_PBUFS, received);
}

// The NIC's receive callback (DPC level): the frame goes to lwIP's input as a custom pbuf over the buffer.
void Received(void *buffer, uint16_t length)
{
    // lwIP's pools come from the kernel's pool (MEMP_MEM_MALLOC), which can be empty: the frame is then dropped, as a
    // frame is on a full network. Nothing here may end the title: this runs in the card's DPC.
    auto *received = static_cast<ReceivedPbuf *>(LWIP_MEMPOOL_ALLOC(RECEIVED_PBUFS));
    if (received == nullptr) {
        ReleaseReceiveBuffer(buffer);
        return;
    }
    received->pbuf.custom_free_function = FreeReceivedPbuf;
    received->buffer = buffer;
    struct pbuf *pbuf = pbuf_alloced_custom(PBUF_RAW, length + ETH_PAD_SIZE, PBUF_REF, &received->pbuf,
                                            static_cast<uint8_t *>(buffer) - ETH_PAD_SIZE, RECEIVE_BUFFER_BYTES - ETH_PAD_SIZE);
    if (interface->input(pbuf, interface) != ERR_OK)
        pbuf_free(pbuf);
}

// Runs on lwIP's thread (tcpip_try_callback): the link state as lwIP sees it.
void SetLinkState(void *linkUp)
{
    if (linkUp != nullptr)
        netif_set_link_up(interface);
    else
        netif_set_link_down(interface);
}

// The NIC's link callback (DPC level): passed to lwIP's thread through its mailbox, which takes messages from DPCs.
void LinkChanged(bool linkUp)
{
    tcpip_try_callback(SetLinkState, linkUp ? interface : nullptr);
}

void FreeSentPbuf(void *pbuf)
{
    pbuf_free(static_cast<struct pbuf *>(pbuf));
}

// lwIP's link output: up to four transmit buffers, a pbuf split in two where it crosses a page.
err_t Send(struct netif *, struct pbuf *packet)
{
#if ETH_PAD_SIZE
    pbuf_remove_header(packet, ETH_PAD_SIZE);
#endif
    TransmitBuffer buffers[MAX_BUFFERS_PER_PACKET];
    size_t count = 0;
    for (struct pbuf *part = packet; part != nullptr; part = part->next) {
        assert(part->len < PAGE_BYTES);
        if (count == MAX_BUFFERS_PER_PACKET)
            return ERR_MEM;
        auto start = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(part->payload));
        uint32_t end = start + part->len;
        buffers[count++] = TransmitBuffer{part->payload, part->len, nullptr, nullptr};
        uint32_t pageBoundary = end & ~(PAGE_BYTES - 1);
        if ((start / PAGE_BYTES) == (end / PAGE_BYTES) || end == pageBoundary)
            continue;
        if (count == MAX_BUFFERS_PER_PACKET)
            return ERR_MEM;
        buffers[count - 1].length = pageBoundary - start;
        buffers[count++] = TransmitBuffer{reinterpret_cast<void *>(pageBoundary), end - pageBoundary, nullptr, nullptr};
    }
    // The last buffer frees the chain once the NIC is done with all of it.
    buffers[count - 1].callback = FreeSentPbuf;
    buffers[count - 1].context = packet;
    // No room in the card's transmit queue within the driver's wait (or the card is stopped): the packet is not
    // sent, and a datagram socket's send fails with ENOBUFS.
    if (!ReserveTransmitBuffers(count))
        return ERR_BUF;
#if ETH_PAD_SIZE
    pbuf_add_header(packet, ETH_PAD_SIZE);
#endif
    // Kept until FreeSentPbuf, whatever lwIP does with its reference.
    pbuf_ref(packet);
    SubmitTransmitBuffers(buffers, count);
    LINK_STATS_INC(link.xmit);
    return ERR_OK;
}

}  // namespace

err_t InitializeInterface(struct netif *newInterface)
{
    LWIP_ASSERT("netif != NULL", newInterface != nullptr);
    interface = newInterface;
#if LWIP_NETIF_HOSTNAME
    newInterface->hostname = "lwip";
#endif
    MIB2_INIT_NETIF(newInterface, snmp_ifType_ethernet_csmacd, LINK_BITS_PER_SECOND);
    newInterface->name[0] = 'x';
    newInterface->name[1] = 'b';
    newInterface->output = etharp_output;
#if LWIP_IPV6
    newInterface->output_ip6 = ethip6_output;
#endif
    newInterface->linkoutput = Send;
    newInterface->mtu = 1500;
    newInterface->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;
#if LWIP_IPV6 && LWIP_IPV6_MLD
    // The all-nodes link-local multicast group must pass the NIC's filter.
    if (newInterface->mld_mac_filter != nullptr) {
        ip6_addr_t allNodes;
        ip6_addr_set_allnodes_linklocal(&allNodes);
        newInterface->mld_mac_filter(newInterface, &allNodes, NETIF_ADD_MAC_FILTER);
    }
#endif
    if (Start(RECEIVE_BUFFER_COUNT, Received, PBUF_POOL_SIZE, LinkChanged) != StartResult::SUCCESS)
        return ERR_IF;
    newInterface->hwaddr_len = ETHARP_HWADDR_LEN;
    memcpy(newInterface->hwaddr, GetMacAddress(), ETHARP_HWADDR_LEN);
    SetLinkState(IsLinkUp() ? newInterface : nullptr);
    return ERR_OK;
}

}  // namespace xodk::network::nic
