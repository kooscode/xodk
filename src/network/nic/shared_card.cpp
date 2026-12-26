// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The title's side of a debugger's frame interface (shared_card.h): the interface object and its nine methods, the
// title's callback object and its four callbacks, every one thiscall with the callee removing its arguments. Received
// frames are copied out of the debugger's buffer into the driver's own receive buffers, with their ethernet header
// rebuilt; sent packets are copied into whole frames, which wait in a queue while the debugger has no room. Behaviour
// from OXOS's clean-room network-debugging design.
//
// The debugger calls back at DISPATCH_LEVEL from its DPC, and the callbacks may call its methods again. The console has one
// processor, so raising to DISPATCH_LEVEL (DispatchLevelSection) is the lock of this file's state; no wait is ever made
// at that level, and nothing held across a call into the debugger stops it calling back.

#include "network/nic/shared_card.h"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <xodk/debug/output.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::network::nic {

namespace {

// --- The interface's layout

// The processor block's pointer in the processor control region (fs:[0x20]), and the frame interface's slot in it.
constexpr uint32_t PROCESSOR_BLOCK_IN_CONTROL_REGION = 0x20;
constexpr uint32_t FRAME_INTERFACE_SLOT = 0x24C;

constexpr uint32_t FRAME_INTERFACE_SIGNATURE = 0x58424436;
// The interface's version field counts only when the word before it is this.
constexpr uint32_t VERSION_FIELD_PRESENT = 0x58424456;
// From this version on, method 8 (wait until everything sent went out) exists.
constexpr uint32_t VERSION_WITH_FLUSH = 2;

// Bit 0 of a received frame's kind: a broadcast (0x601) rather than a frame to the title's address (0x600).
constexpr uint32_t RECEIVED_BROADCAST = 0x1;

constexpr size_t MAC_ADDRESS_BYTES = 6;
constexpr size_t ETHERNET_HEADER_BYTES = 14;
constexpr size_t MAX_PAYLOAD_BYTES = 1500;
constexpr size_t MAX_FRAME_BYTES = ETHERNET_HEADER_BYTES + MAX_PAYLOAD_BYTES;
// Where the callback object's title description holds the title's MAC address.
constexpr size_t DESCRIPTION_MAC_OFFSET = 2;

struct FrameInterface;
struct ClientCallbacks;

// The debugger's methods, in the order of its table.
struct FrameInterfaceMethods {
    // 0: the title takes the card over; the debugger's network stops for the rest of the launch.
    void (*giveUpCard)(FrameInterface *self) __attribute__((thiscall));
    // 1: the title's MAC address and whether the link is up; a negative result means no network.
    int32_t (*open)(FrameInterface *self, uint32_t receiveQueueLength, uint32_t transmitQueueLength, uint8_t *macAddress,
                    uint32_t *linkUp) __attribute__((thiscall));
    // 2: frames for the title go to callbacks from now on.
    void (*startCallbacks)(FrameInterface *self, ClientCallbacks *callbacks) __attribute__((thiscall));
    // 3: no callback after it returns; every frame sent has been completed.
    void (*stopCallbacks)(FrameInterface *self) __attribute__((thiscall));
    // 4: the debugger's own addresses (titles never call it).
    void (*describeDebugger)(FrameInterface *self, void *description) __attribute__((thiscall));
    // 5: sends a whole frame; context comes back in callback 0 once the debugger is done with the frame.
    void (*send)(FrameInterface *self, void *context, const void *frame, uint32_t length) __attribute__((thiscall));
    // 6: non-zero when there is room for a frame; after 0, callback 2 says when there is again.
    uint32_t (*hasRoom)(FrameInterface *self) __attribute__((thiscall));
    // 7: receive for another MAC address (version 1; not used).
    void (*changeAddress)(FrameInterface *self, const uint8_t *requested, uint8_t *current) __attribute__((thiscall));
    // 8: returns once everything handed to method 5 was sent and completed (version 2).
    void (*flush)(FrameInterface *self) __attribute__((thiscall));
};

struct FrameInterface {
    const FrameInterfaceMethods *methods;
    uint32_t signature;
    uint32_t versionFieldPresent;
    uint32_t version;
};

static_assert(sizeof(FrameInterfaceMethods) == 9 * 4);
static_assert(offsetof(FrameInterface, signature) == 0x4);
static_assert(offsetof(FrameInterface, version) == 0xC);

// The title's callbacks, in the order of their table.
struct ClientCallbackTable {
    // 0: the debugger is done with a frame given to method 5.
    void (*frameSent)(ClientCallbacks *self, void *context) __attribute__((thiscall));
    // 1: a frame for the title: the payload after the ethernet (and LLC/SNAP) header, the EtherType as it lies in the frame.
    void (*frameReceived)(ClientCallbacks *self, uint32_t kind, const uint8_t *payload, uint32_t length, uint32_t etherType)
        __attribute__((thiscall));
    // 2: there is room to send again after method 6 answered 0.
    void (*roomAgain)(ClientCallbacks *self) __attribute__((thiscall));
    // 3: the title's addresses into a description (its MAC address at +2).
    void (*describeTitle)(ClientCallbacks *self, uint8_t *description) __attribute__((thiscall));
};

struct ClientCallbacks {
    const ClientCallbackTable *table;
};

static_assert(sizeof(ClientCallbackTable) == 4 * 4);

// A frame being sent: the copied packet and its length.
struct Frame {
    uint8_t bytes[MAX_FRAME_BYTES];
    uint32_t length;
};

// Holds DISPATCH_LEVEL: the lock of this file's state (the file comment). Sections may nest.
class DispatchLevelSection {
public:
    DispatchLevelSection()
        : previous(KeRaiseIrqlToDpcLevel())
    {
    }

    DispatchLevelSection(const DispatchLevelSection &) = delete;
    DispatchLevelSection &operator=(const DispatchLevelSection &) = delete;

    ~DispatchLevelSection()
    {
        KfLowerIrql(previous);
    }

private:
    KIRQL previous;
};

// The debugger's interface while the shared card runs, and its version (0 without the version field).
FrameInterface *frameInterface;
uint32_t interfaceVersion;
// Frames go both ways (from the start until the stop or the title's end).
bool running = false;
// PauseSharedCard: received frames are dropped and sent ones wait.
bool paused = false;
ReceiveCallback receiveCallback;
uint8_t titleMacAddress[MAC_ADDRESS_BYTES];

// The receive buffers and the indices of the free ones (a stack).
uint8_t *receiveBuffers;
size_t receiveBufferCount;
uint16_t *freeReceiveBuffers;
size_t freeReceiveCount;

// The frames to send, the indices of the free ones (a stack) and of those waiting for the debugger's room (a ring, oldest
// first). framesFree counts the free frames, for senders to wait on.
Frame *frames;
size_t frameCount;
uint16_t *freeFrames;
size_t freeFrameCount;
uint16_t *waitingFrames;
size_t waitingHead;
size_t waitingCount;
KSEMAPHORE framesFree;

// Ends the title's side when the title ends or launches another without stopping the network.
HAL_SHUTDOWN_REGISTRATION shutdownRegistration;

FrameInterface *InterfaceInSlot()
{
    uint8_t *processorBlock;
    __asm__ __volatile__("movl %%fs:%c1, %0" : "=r"(processorBlock) : "i"(PROCESSOR_BLOCK_IN_CONTROL_REGION));
    return *reinterpret_cast<FrameInterface *volatile *>(processorBlock + FRAME_INTERFACE_SLOT);
}

void FreeBuffers()
{
    free(receiveBuffers);
    free(freeReceiveBuffers);
    free(frames);
    free(freeFrames);
    free(waitingFrames);
    receiveBuffers = nullptr;
    freeReceiveBuffers = nullptr;
    frames = nullptr;
    freeFrames = nullptr;
    waitingFrames = nullptr;
}

// --- Sending

// Hands the waiting frames to the debugger, oldest first, while it has room. A frame leaves the queue before method 5,
// so a completion from inside the call finds the state whole.
void SendWaitingFrames()
{
    DispatchLevelSection section;
    while (running && !paused && waitingCount > 0) {
        if (frameInterface->methods->hasRoom(frameInterface) == 0)
            return;
        Frame *frame = &frames[waitingFrames[waitingHead]];
        waitingHead = (waitingHead + 1) % frameCount;
        waitingCount--;
        frameInterface->methods->send(frameInterface, frame, frame->bytes, frame->length);
    }
}

// Callback 0: the frame is free again, and the next waiting one may go.
void FrameSent(ClientCallbacks *, void *context) __attribute__((thiscall));
void FrameSent(ClientCallbacks *, void *context)
{
    DispatchLevelSection section;
    auto *frame = static_cast<Frame *>(context);
    freeFrames[freeFrameCount++] = static_cast<uint16_t>(frame - frames);
    KeReleaseSemaphore(&framesFree, IO_NETWORK_INCREMENT, 1, FALSE);
    SendWaitingFrames();
}

// Callback 2: the debugger has room again.
void RoomAgain(ClientCallbacks *) __attribute__((thiscall));
void RoomAgain(ClientCallbacks *)
{
    SendWaitingFrames();
}

// --- Receiving

// Callback 1: the frame is copied into a free receive buffer behind a rebuilt ethernet header (the destination the
// title's address or the broadcast address, no source, the EtherType's bytes as they were) and handed to the receive
// callback; with no free buffer it is dropped. The debugger may reuse its buffer once this returns.
void FrameReceived(ClientCallbacks *, uint32_t kind, const uint8_t *payload, uint32_t length, uint32_t etherType) __attribute__((thiscall));
void FrameReceived(ClientCallbacks *, uint32_t kind, const uint8_t *payload, uint32_t length, uint32_t etherType)
{
    uint8_t *buffer;
    {
        DispatchLevelSection section;
        if (!running || paused || length > MAX_PAYLOAD_BYTES || freeReceiveCount == 0)
            return;
        buffer = receiveBuffers + freeReceiveBuffers[--freeReceiveCount] * RECEIVE_BUFFER_BYTES;
    }
    if ((kind & RECEIVED_BROADCAST) != 0)
        memset(buffer, 0xFF, MAC_ADDRESS_BYTES);
    else
        memcpy(buffer, titleMacAddress, MAC_ADDRESS_BYTES);
    memset(buffer + MAC_ADDRESS_BYTES, 0, MAC_ADDRESS_BYTES);
    // The EtherType arrives read little-endian from the frame's bytes: stored the same way, the bytes are the frame's.
    auto etherTypeBytes = static_cast<uint16_t>(etherType);
    memcpy(buffer + 2 * MAC_ADDRESS_BYTES, &etherTypeBytes, sizeof(etherTypeBytes));
    memcpy(buffer + ETHERNET_HEADER_BYTES, payload, length);
    receiveCallback(buffer, static_cast<uint16_t>(ETHERNET_HEADER_BYTES + length));
}

// Callback 3: the title's MAC address into the debugger's description.
void DescribeTitle(ClientCallbacks *, uint8_t *description) __attribute__((thiscall));
void DescribeTitle(ClientCallbacks *, uint8_t *description)
{
    memcpy(description + DESCRIPTION_MAC_OFFSET, titleMacAddress, MAC_ADDRESS_BYTES);
}

// The title's callback object, given to method 2.
constexpr ClientCallbackTable CALLBACK_TABLE = {FrameSent, FrameReceived, RoomAgain, DescribeTitle};
ClientCallbacks callbacks = {&CALLBACK_TABLE};

// --- Starting and stopping

// Waits until the debugger sent everything (method 8, when it has it) and stops its callbacks (method 3).
void EndCallbacks()
{
    if (interfaceVersion >= VERSION_WITH_FLUSH)
        frameInterface->methods->flush(frameInterface);
    {
        DispatchLevelSection section;
        running = false;
    }
    frameInterface->methods->stopCallbacks(frameInterface);
}

// The title ends or launches another with the network still running: the debugger must not call into it any more.
void NTAPI EndAtShutdown(PHAL_SHUTDOWN_REGISTRATION)
{
    if (running)
        EndCallbacks();
}

}  // namespace

DebuggerInterface FindDebuggerInterface()
{
    FrameInterface *offered = InterfaceInSlot();
    if (offered == nullptr)
        return DebuggerInterface::NONE;
    return offered->signature == FRAME_INTERFACE_SIGNATURE ? DebuggerInterface::OFFERED : DebuggerInterface::UNRECOGNISED;
}

SharedCardStart StartSharedCard(size_t bufferCount, ReceiveCallback received, size_t transmitQueueSize, uint8_t *macAddress)
{
    assert(!running && received != nullptr && bufferCount > 0 && transmitQueueSize > 0);
    FrameInterface *offered = InterfaceInSlot();
    receiveBufferCount = bufferCount;
    frameCount = transmitQueueSize;
    receiveBuffers = static_cast<uint8_t *>(malloc(receiveBufferCount * RECEIVE_BUFFER_BYTES));
    freeReceiveBuffers = static_cast<uint16_t *>(malloc(receiveBufferCount * sizeof(uint16_t)));
    frames = static_cast<Frame *>(malloc(frameCount * sizeof(Frame)));
    freeFrames = static_cast<uint16_t *>(malloc(frameCount * sizeof(uint16_t)));
    waitingFrames = static_cast<uint16_t *>(malloc(frameCount * sizeof(uint16_t)));
    if (receiveBuffers == nullptr || freeReceiveBuffers == nullptr || frames == nullptr || freeFrames == nullptr || waitingFrames == nullptr) {
        FreeBuffers();
        return SharedCardStart::OUT_OF_MEMORY;
    }
    for (size_t index = 0; index < receiveBufferCount; index++)
        freeReceiveBuffers[index] = static_cast<uint16_t>(index);
    freeReceiveCount = receiveBufferCount;
    for (size_t index = 0; index < frameCount; index++)
        freeFrames[index] = static_cast<uint16_t>(index);
    freeFrameCount = frameCount;
    waitingHead = 0;
    waitingCount = 0;
    KeInitializeSemaphore(&framesFree, static_cast<LONG>(frameCount), static_cast<LONG>(frameCount));

    uint32_t linkUp = 0;
    int32_t status = offered->methods->open(offered, static_cast<uint32_t>(receiveBufferCount), static_cast<uint32_t>(frameCount), macAddress, &linkUp);
    if (status < 0) {
        debug::output::Print("network: the debugger's frame interface refused the title (%ld); the title takes the card\n", static_cast<long>(status));
        FreeBuffers();
        offered->methods->giveUpCard(offered);
        return SharedCardStart::REFUSED;
    }
    frameInterface = offered;
    interfaceVersion = offered->versionFieldPresent == VERSION_FIELD_PRESENT ? offered->version : 0;
    memcpy(titleMacAddress, macAddress, MAC_ADDRESS_BYTES);
    receiveCallback = received;
    paused = false;
    // Running before the callbacks start: the first may come from the next DPC.
    running = true;
    frameInterface->methods->startCallbacks(frameInterface, &callbacks);
    shutdownRegistration.NotificationRoutine = EndAtShutdown;
    shutdownRegistration.Priority = 0;
    HalRegisterShutdownNotification(&shutdownRegistration, TRUE);
    debug::output::Print("network: sharing the card with the debugger (interface version %lu)\n", static_cast<unsigned long>(interfaceVersion));
    return SharedCardStart::STARTED;
}

void StopSharedCard()
{
    if (!running)
        return;
    HalRegisterShutdownNotification(&shutdownRegistration, FALSE);
    EndCallbacks();
    // The frames that never reached the debugger are dropped; senders waiting for a frame wake and see the card stopped.
    LONG neverSent = static_cast<LONG>(waitingCount);
    waitingCount = 0;
    if (neverSent > 0)
        KeReleaseSemaphore(&framesFree, IO_NETWORK_INCREMENT, neverSent, FALSE);
    frameInterface = nullptr;
    FreeBuffers();
}

void PauseSharedCard()
{
    DispatchLevelSection section;
    paused = true;
}

void ResumeSharedCard()
{
    {
        DispatchLevelSection section;
        paused = false;
    }
    SendWaitingFrames();
}

bool ReserveSharedTransmit(size_t count)
{
    assert(count > 0 && count <= MAX_BUFFERS_PER_PACKET);
    if (!running)
        return false;
    // A debugger that completes no frame any more leaves none free: the sender gives up after the wait.
    LARGE_INTEGER limit;
    limit.QuadPart = -static_cast<LONGLONG>(TRANSMIT_WAIT_MILLISECONDS) * 10000;
    if (KeWaitForSingleObject(&framesFree, Executive, KernelMode, FALSE, &limit) == STATUS_TIMEOUT)
        return false;
    return running;
}

// The packet's buffers are copied into a free frame (the reservation guarantees one), their callbacks run at once,
// and the frame joins the queue.
void SubmitSharedTransmit(const TransmitBuffer *buffers, size_t count)
{
    assert(count > 0 && count <= MAX_BUFFERS_PER_PACKET);
    if (!running)
        return;
    uint16_t index;
    {
        DispatchLevelSection section;
        assert(freeFrameCount > 0);
        index = freeFrames[--freeFrameCount];
    }
    Frame &frame = frames[index];
    frame.length = 0;
    for (size_t part = 0; part < count; part++) {
        size_t length = buffers[part].length;
        assert(frame.length + length <= MAX_FRAME_BYTES);
        memcpy(frame.bytes + frame.length, buffers[part].address, length);
        frame.length += static_cast<uint32_t>(length);
    }
    for (size_t part = 0; part < count; part++) {
        if (buffers[part].callback != nullptr)
            buffers[part].callback(buffers[part].context);
    }
    {
        DispatchLevelSection section;
        waitingFrames[(waitingHead + waitingCount) % frameCount] = index;
        waitingCount++;
    }
    SendWaitingFrames();
}

void ReleaseSharedReceiveBuffer(void *buffer)
{
    assert(buffer != nullptr);
    DispatchLevelSection section;
    if (!running)
        return;
    size_t index = static_cast<size_t>(static_cast<uint8_t *>(buffer) - receiveBuffers) / RECEIVE_BUFFER_BYTES;
    assert(index < receiveBufferCount);
    freeReceiveBuffers[freeReceiveCount++] = static_cast<uint16_t>(index);
}

}  // namespace xodk::network::nic
