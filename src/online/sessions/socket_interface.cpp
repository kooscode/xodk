// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The interface between a network stack's sockets and the associations of "online/sessions/socket_interface.h": each
// IP packet the stack sends goes to the association its destination names, each packet of an association goes to the
// stack as an IP packet from the association's secure address, and a lost association resets the stack's connections
// through it.

#include "online/sessions/socket_interface.h"

namespace xodk::online::sessions {

namespace {

// A TCP header without options, as its data offset byte says it, and the flags of a reset that acknowledges.
constexpr uint8_t TCP_PLAIN_DATA_OFFSET = 0x50;
constexpr uint8_t TCP_FLAG_RESET = 0x04;
constexpr uint8_t TCP_FLAG_ACKNOWLEDGEMENT = 0x10;

}  // namespace

SocketInterface::SocketInterface(Peers *peers, SocketStack *stack) : peers(peers), stack(stack)
{
    peers->SetPeerHandler(this);
}

SocketInterface::~SocketInterface()
{
    peers->SetPeerHandler(nullptr);
}

// --- From the stack

Result SocketInterface::SendPacket(std::span<const std::byte> ipPacket)
{
    SocketPacket packet;
    Result read = ReadSocketPacket(ipPacket, &packet);
    Result sent = read == Result::SUCCESS ? peers->Send(packet.destination, packet.content) : read;
    if (sent == Result::SUCCESS)
        sentPacketCount++;
    else
        refusedPacketCount++;
    if (sent == Result::HOST_UNREACHABLE && packet.content.transport == gateway::Transport::TCP)
        stack->ResetConnections(packet.destination);
    return sent;
}

// --- To the stack

void SocketInterface::HandlePeerPacket(const SecureAddress &from, const gateway::OpenedPacket &packet)
{
    size_t size = 0;
    if (!BuildSocketPacket(from, packet.content, nextIdentification, packetBuffer, &size)) {
        droppedPacketCount++;
        return;
    }
    nextIdentification++;
    deliveredPacketCount++;
    stack->DeliverPacket(std::span(packetBuffer).first(size));
}

void SocketInterface::HandlePeerLost(const SecureAddress &address)
{
    stack->ResetConnections(address);
}

void SocketInterface::DeliverReset(const SecureAddress &remote, uint16_t remotePort, uint16_t localPort, uint32_t expectedSequenceNumber,
                                   uint32_t sentSequenceNumber)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::TCP;
    content.sourcePort = remotePort;
    content.destinationPort = localPort;
    content.tcp.sequenceNumber = expectedSequenceNumber;
    content.tcp.acknowledgementNumber = sentSequenceNumber;
    content.tcp.dataOffset = TCP_PLAIN_DATA_OFFSET;
    content.tcp.flags = TCP_FLAG_RESET | TCP_FLAG_ACKNOWLEDGEMENT;
    // Its own buffer: the stack asks for resets while a packet of an association may still lie in the other one.
    std::array<std::byte, IP_HEADER_BYTES + TCP_HEADER_BYTES> reset;
    size_t size = 0;
    if (!BuildSocketPacket(remote, content, nextIdentification, reset, &size))
        return;
    nextIdentification++;
    deliveredPacketCount++;
    stack->DeliverPacket(std::span(reset).first(size));
}

// --- For logs and tests

uint32_t SocketInterface::GetSentPacketCount() const
{
    return sentPacketCount;
}

uint32_t SocketInterface::GetRefusedPacketCount() const
{
    return refusedPacketCount;
}

uint32_t SocketInterface::GetDeliveredPacketCount() const
{
    return deliveredPacketCount;
}

uint32_t SocketInterface::GetDroppedPacketCount() const
{
    return droppedPacketCount;
}

}  // namespace xodk::online::sessions
