// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The NIC driver's shared card (src/network/nic/shared_card.cpp) against a mock debugger (mock_debugger.hpp): the
// driver finds the interface in the processor block, takes the title's MAC address from it, sends whole frames through
// it (copied, waiting while it has no room, completed from inside its call too), rebuilds received frames' headers
// (destination, EtherType bytes), drops frames while paused or when its buffers are all taken, and ends with method 8
// then 3 (method 3 alone without the version field). A refused start gives the card back (method 0) and the driver
// programs the card, as it does when the slot holds no interface; lwIP then runs over the mock (ARP and a UDP echo).
// Each check prints "nic_shared_card: PASS ..." or "FAIL ..."; the last line is "nic_shared_card: done". Runs in xemu
// with its network card (the fall-backs program it).

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <xodk.hpp>

#include "mock_debugger.hpp"
#include "test_status.hpp"

namespace status = tests::status;
namespace nic = xodk::network::nic;
namespace network = xodk::network;

namespace tests::nic_shared_card {

namespace {

int failures = 0;

void Check(bool passed, const char *check, const std::string &detail = "")
{
    if (!passed)
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "nic_shared_card: %s %s %s\n", passed ? "PASS" : "FAIL", check,
                   detail.c_str());
}

constexpr size_t RECEIVE_BUFFERS = 8;
constexpr size_t TRANSMIT_FRAMES = 4;
constexpr uint32_t IPV4_ETHER_TYPE_ARGUMENT = 0x0008;  // bytes 08 00 read little-endian

// --- The receive and transmit callbacks the raw checks give the driver

struct Received {
    std::vector<uint8_t> bytes;
    void *buffer;
};

std::vector<Received> received;
std::atomic<int> buffersDone;

void FrameReceived(void *buffer, uint16_t length)
{
    auto *bytes = static_cast<uint8_t *>(buffer);
    received.push_back(Received{std::vector<uint8_t>(bytes, bytes + length), buffer});
}

void BufferDone(void *)
{
    buffersDone++;
}

void ReleaseReceived()
{
    for (const Received &frame : received)
        nic::ReleaseReceiveBuffer(frame.buffer);
    received.clear();
}

// Sends one packet of two buffers (header and payload), its first payload byte the packet's number.
bool SendPacket(uint8_t number)
{
    static uint8_t header[14];
    static uint8_t payloads[TRANSMIT_FRAMES * 4][46];
    uint8_t *payload = payloads[number % (TRANSMIT_FRAMES * 4)];
    std::memset(header, 0xFF, 6);
    std::memcpy(header + 6, nic::GetMacAddress(), 6);
    header[12] = 0x88;
    header[13] = 0xB5;
    std::memset(payload, number, 46);
    if (!nic::ReserveTransmitBuffers(2))
        return false;
    nic::TransmitBuffer buffers[2] = {{header, sizeof(header), BufferDone, nullptr}, {payload, 46, BufferDone, nullptr}};
    nic::SubmitTransmitBuffers(buffers, 2);
    return true;
}

// --- The checks

void CheckStartAndMac()
{
    Install(MockKind::VERSION_2, 0);
    nic::StartResult started = nic::Start(RECEIVE_BUFFERS, FrameReceived, TRANSMIT_FRAMES, nullptr);
    Check(started == nic::StartResult::SUCCESS, "start on the interface", nic::DescribeStartResult(started));
    Check(MethodLog() == "1 2", "methods 1 then 2", MethodLog());
    Check(std::memcmp(nic::GetMacAddress(), MOCK_TITLE_MAC.data(), 6) == 0, "the title's MAC address from method 1");
    Check(OpenedReceiveQueue() == RECEIVE_BUFFERS && OpenedTransmitQueue() == TRANSMIT_FRAMES, "queue lengths given to method 1",
          std::to_string(OpenedReceiveQueue()) + " " + std::to_string(OpenedTransmitQueue()));
    Check(CallbacksStarted(), "the callback object given to method 2");
}

void CheckSending()
{
    buffersDone = 0;
    bool sent = SendPacket(1);
    std::vector<SentFrame> frames = TakeSentFrames();
    Check(sent && frames.size() == 1 && frames[0].bytes.size() == 60, "a packet of two buffers goes out as one frame",
          std::to_string(frames.size()) + " frames");
    if (frames.size() == 1) {
        Check(std::memcmp(frames[0].bytes.data() + 6, MOCK_TITLE_MAC.data(), 6) == 0 && frames[0].bytes[14] == 1 && frames[0].bytes[59] == 1,
              "the frame's bytes are the packet's");
        Check(frames[0].context != nullptr, "method 5 gets a context");
        Complete(frames[0].context);
    }
    Check(buffersDone == 2, "the buffers' callbacks ran", std::to_string(buffersDone.load()));

    // No room: the frames wait, then go in order after callback 2.
    SetRoom(false);
    for (uint8_t number = 10; number < 10 + TRANSMIT_FRAMES; number++)
        SendPacket(number);
    size_t whileFull = TakeSentFrames().size();
    SetRoom(true);
    SignalRoom();
    frames = TakeSentFrames();
    bool inOrder = frames.size() == TRANSMIT_FRAMES;
    for (size_t index = 0; inOrder && index < frames.size(); index++)
        inOrder = frames[index].bytes[14] == 10 + index;
    Check(whileFull == 0 && inOrder, "frames wait while method 6 answers 0 and go in order after callback 2",
          std::to_string(whileFull) + " then " + std::to_string(frames.size()));
    for (const SentFrame &frame : frames)
        Complete(frame.context);

    // A debugger that completes nothing: once every frame is taken, a send gives up after the driver's wait and
    // says so; the frames that were taken go out when the debugger is done with them.
    for (uint8_t number = 40; number < 40 + TRANSMIT_FRAMES; number++)
        SendPacket(number);
    auto waitStart = std::chrono::steady_clock::now();
    bool sentWhenFull = SendPacket(60);
    long long waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - waitStart).count();
    frames = TakeSentFrames();
    Check(!sentWhenFull && waited >= nic::TRANSMIT_WAIT_MILLISECONDS - 50 && waited < 3 * nic::TRANSMIT_WAIT_MILLISECONDS &&
              frames.size() == TRANSMIT_FRAMES,
          "with every frame taken and none completed, a send fails after the driver's wait",
          (sentWhenFull ? "sent" : "not sent") + std::string(" after ") + std::to_string(waited) + " ms, " + std::to_string(frames.size()) +
              " frames with the debugger");
    for (const SentFrame &frame : frames)
        Complete(frame.context);
    Check(SendPacket(61) && TakeSentFrames().size() == 1, "and a send goes out again once the debugger has completed them");
    for (const SentFrame &frame : TakeSentFrames())
        Complete(frame.context);

    // Completed from inside method 5: three times as many packets as frames go out without waiting for good.
    SetCompleteInside(true);
    bool allSent = true;
    for (uint8_t number = 20; number < 20 + 3 * TRANSMIT_FRAMES; number++)
        allSent = allSent && SendPacket(number);
    SetCompleteInside(false);
    frames = TakeSentFrames();
    Check(allSent && frames.size() == 3 * TRANSMIT_FRAMES, "frames completed from inside method 5", std::to_string(frames.size()));
}

void CheckReceiving()
{
    uint8_t payload[46];
    for (size_t index = 0; index < sizeof(payload); index++)
        payload[index] = static_cast<uint8_t>(index);
    Deliver(KIND_TO_TITLE, payload, sizeof(payload), IPV4_ETHER_TYPE_ARGUMENT);
    bool one = received.size() == 1 && received[0].bytes.size() == 60;
    Check(one, "a frame for the title arrives with its header", std::to_string(received.size()));
    if (one) {
        const std::vector<uint8_t> &frame = received[0].bytes;
        Check(std::memcmp(frame.data(), MOCK_TITLE_MAC.data(), 6) == 0, "its destination is the title's address");
        Check(frame[12] == 0x08 && frame[13] == 0x00, "its EtherType bytes are the frame's (08 00)");
        Check(std::memcmp(frame.data() + 14, payload, sizeof(payload)) == 0, "its payload follows the header");
    }
    ReleaseReceived();

    Deliver(KIND_BROADCAST, payload, sizeof(payload), IPV4_ETHER_TYPE_ARGUMENT);
    bool broadcast = received.size() == 1 && received[0].bytes[0] == 0xFF && received[0].bytes[5] == 0xFF;
    Check(broadcast, "a broadcast arrives to the broadcast address");
    ReleaseReceived();

    for (size_t index = 0; index < RECEIVE_BUFFERS + 2; index++)
        Deliver(KIND_TO_TITLE, payload, sizeof(payload), IPV4_ETHER_TYPE_ARGUMENT);
    Check(received.size() == RECEIVE_BUFFERS, "frames beyond the free buffers are dropped", std::to_string(received.size()));
    ReleaseReceived();
    Deliver(KIND_TO_TITLE, payload, sizeof(payload), IPV4_ETHER_TYPE_ARGUMENT);
    Check(received.size() == 1, "released buffers take frames again");
    ReleaseReceived();

    nic::PauseTransfers();
    Deliver(KIND_TO_TITLE, payload, sizeof(payload), IPV4_ETHER_TYPE_ARGUMENT);
    size_t whilePaused = received.size();
    nic::ResumeTransfers();
    Deliver(KIND_TO_TITLE, payload, sizeof(payload), IPV4_ETHER_TYPE_ARGUMENT);
    Check(whilePaused == 0 && received.size() == 1, "frames are dropped while paused");
    ReleaseReceived();
    Check(!WrongObjectSeen(), "every method got the interface object in ECX");
}

void CheckStop()
{
    nic::Stop();
    Check(MethodLog() == "1 2 8 3", "the stop calls method 8 then 3", MethodLog());
    Check(!CallbacksStarted(), "no callbacks after the stop");
    Remove();

    Install(MockKind::NO_VERSION_FIELD, 0);
    nic::StartResult started = nic::Start(RECEIVE_BUFFERS, FrameReceived, TRANSMIT_FRAMES, nullptr);
    nic::Stop();
    Check(started == nic::StartResult::SUCCESS && MethodLog() == "1 2 3", "without the version field: no method 8", MethodLog());
    Remove();
}

// The driver programs the card when the interface refuses the title (after method 0) or when the slot holds no
// interface; xemu's card then starts as usual.
void CheckFallBacks()
{
    Install(MockKind::VERSION_2, -1);
    nic::StartResult started = nic::Start(RECEIVE_BUFFERS, FrameReceived, TRANSMIT_FRAMES, nullptr);
    Check(MethodLog() == "1 0", "a refused start gives the card back (method 0)", MethodLog());
    Check(started == nic::StartResult::SUCCESS && std::memcmp(nic::GetMacAddress(), MOCK_TITLE_MAC.data(), 6) != 0,
          "then the driver programs the card", nic::DescribeStartResult(started));
    nic::Stop();
    Remove();

    Install(MockKind::WRONG_SIGNATURE, 0);
    started = nic::Start(RECEIVE_BUFFERS, FrameReceived, TRANSMIT_FRAMES, nullptr);
    Check(started == nic::StartResult::SUCCESS && MethodLog().empty(), "a slot without the signature: the driver programs the card",
          MethodLog());
    nic::Stop();
    Remove();
}

// lwIP over the interface: ARP for the mock's address, a UDP datagram echoed back.
void CheckLwip()
{
    Install(MockKind::VERSION_2, 0);
    StartResponder({10, 9, 0, 1});
    network::Ipv4Settings settings{};
    settings.mode = network::AddressMode::STATIC;
    settings.address = network::Ipv4Address{{10, 9, 0, 2}};
    settings.subnetMask = network::Ipv4Address{{255, 255, 255, 0}};
    settings.gateway = network::Ipv4Address{{10, 9, 0, 1}};
    network::InitializeResult started = network::Initialize(&settings);
    Check(started == network::InitializeResult::SUCCESS, "the network starts on the interface", network::DescribeInitializeResult(started));
    network::InterfaceAddresses addresses = network::GetAddresses();
    Check(std::memcmp(addresses.macAddress.data(), MOCK_TITLE_MAC.data(), 6) == 0, "lwIP has the title's MAC address");

    int socketHandle = socket(AF_INET, SOCK_DGRAM, 0);
    timeval timeout{3, 0};
    setsockopt(socketHandle, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = htons(7);
    peer.sin_addr.s_addr = inet_addr("10.9.0.1");
    const char message[] = "through the debugger's card";
    ssize_t sent = sendto(socketHandle, message, sizeof(message), 0, reinterpret_cast<sockaddr *>(&peer), sizeof(peer));
    char reply[64] = {};
    ssize_t got = recv(socketHandle, reply, sizeof(reply), 0);
    Check(sent == sizeof(message) && got == sizeof(message) && std::memcmp(reply, message, sizeof(message)) == 0, "a UDP datagram echoed through the mock",
          std::to_string(sent) + " sent, " + std::to_string(got) + " back");
    close(socketHandle);
    network::Shutdown();
    StopResponder();
    std::string log = MethodLog();
    Check(log.starts_with("1 2") && log.ends_with("8 3"), "the network's shutdown ends the interface", log);
    Remove();
}

}  // namespace

}  // namespace tests::nic_shared_card

int main()
{
    using namespace tests::nic_shared_card;
    status::Start("nic_shared_card", 5);
    if (!SlotWasEmpty()) {
        status::Report(status::Verdict::SKIP, "nic_shared_card: SKIP a debugger's interface is in the slot; run without one\n");
    } else {
        status::Begin("start");
        CheckStartAndMac();
        status::Begin("sending");
        CheckSending();
        status::Begin("receiving");
        CheckReceiving();
        CheckStop();
        status::Begin("fall-backs");
        CheckFallBacks();
        status::Begin("lwIP");
        CheckLwip();
    }
    std::printf("nic_shared_card: done, %d failed\n", failures);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
