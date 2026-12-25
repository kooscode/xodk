// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// How a signed-in console asks one of an online service's services for something: each request is an HTTP POST
// (RFC 9110, RFC 9112) with a binary body over a TCP connection of its own (RFC 9293) to the service's port, and the
// connection's segments travel as protected packets on the sign-in's association with the security gateway
// (online/gateway/gateway.h), which tells the services apart by the destination port. The request names no host and
// carries no credentials: the gateway knows the console and its users.
//
// The pieces, from the wire up:
//
//     Connection          one TCP connection as a client: the handshake, the request's bytes, the reply's bytes in
//                         order, retransmission, the close
//     BuildRequestHead    the request line and headers; ParseReplyHead reads the reply's
//     Call                one request and its reply over a Connection, with the 30-second limit
//     Throttle            the delay a service asks for between requests of one kind
//     ServiceTransport    the calls of one sign-in: it gives each its port and hands each the packets that are its own
//
// Nothing here waits or allocates: a title steps the transport once a frame, and every buffer is the caller's or a
// member. Connection, the HTTP functions, Call and Throttle send through the PacketLink interface and take the time as
// a parameter, so they run on the PC against a simulated service (tests/online_presence_host).
//
//     services::ServiceTransport transport(&logon, &environment);
//     services::Call call;
//     transport.StartCall(&call, logon::SERVICE_PRESENCE, "/xpnfront/xpresence.srf", body, replyBuffer, now);
//     // each frame: transport.Update(now); logon.Update(now);
//     // call.GetResult() == CallResult::COMPLETE: call.GetReplyHead(), call.GetReplyBody()

#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include "online/gateway/gateway.h"
#include "online/logon/logon.h"

namespace xodk::online::services {

using Milliseconds = std::chrono::milliseconds;

// --- The link

// What carries a connection's segments: the sign-in's association.
class PacketLink {
public:
    virtual ~PacketLink() = default;

    // Sends content as the association's next packet. INVALID_PARAMETER when there is no association.
    [[nodiscard]] virtual gateway::Result SendPacket(const gateway::PacketContent &content) = 0;
};

// --- A TCP connection inside the tunnel

// The flags of a TCP header (RFC 9293 section 3.1).
inline constexpr uint8_t TCP_FLAG_FIN = 0x01;
inline constexpr uint8_t TCP_FLAG_SYN = 0x02;
inline constexpr uint8_t TCP_FLAG_RST = 0x04;
inline constexpr uint8_t TCP_FLAG_PSH = 0x08;
inline constexpr uint8_t TCP_FLAG_ACK = 0x10;

// The data-offset byte of a header without options, and of one with the four-byte maximum-segment-size option.
inline constexpr uint8_t TCP_OFFSET_PLAIN = 0x50;
inline constexpr uint8_t TCP_OFFSET_WITH_SEGMENT_SIZE = 0x60;

// The largest segment a protected packet carries, which the console names in its SYN.
inline constexpr size_t MAXIMUM_SEGMENT_BYTES = gateway::MAXIMUM_DATA_BYTES;
// What a peer that names no size is sent (RFC 9293 section 3.7.1).
inline constexpr size_t DEFAULT_SEGMENT_BYTES = 536;

// The window the console advertises: a receive buffer of 16 KB rounded up to whole segments.
inline constexpr uint16_t RECEIVE_WINDOW = 13 * MAXIMUM_SEGMENT_BYTES;

// The retransmission time-out counts in ticks of 200 ms. Its base is 3 s before a round trip was measured and then
// follows the round trips (one segment timed at a time, a smoothed mean and deviation as in RFC 6298), never below
// 1 s; a segment's timer is the base doubled for each time the segment was sent before, within 1 s to 8 s.
inline constexpr Milliseconds TIMER_TICK{200};
inline constexpr Milliseconds INITIAL_RETRANSMISSION_TIMEOUT{3000};
inline constexpr Milliseconds MINIMUM_RETRANSMISSION_TIMEOUT{1000};
inline constexpr Milliseconds MAXIMUM_RETRANSMISSION_TIMEOUT{8000};
// The congestion window (RFC 5681): two segments at first, one more for each acknowledgement while it is below the
// threshold and a fraction of one above it; a time-out sets it to one segment, and the fourth acknowledgement in a row
// that frees nothing sends the oldest segment again without waiting for its timer.
inline constexpr uint32_t INITIAL_WINDOW_SEGMENTS = 2;
inline constexpr uint32_t MAXIMUM_CONGESTION_WINDOW = 65535;
inline constexpr uint32_t FAST_RETRANSMISSION_ACKNOWLEDGEMENTS = 4;
// What the console has received is acknowledged at once when it is two segments, was pushed, or came out of order;
// otherwise within this time.
inline constexpr Milliseconds ACKNOWLEDGEMENT_DELAY{200};

// A segment that the peer's window holds back while nothing is unacknowledged is sent whole all the same, after the
// larger of this and the retransmission time-out, and again no sooner than this.
inline constexpr Milliseconds WINDOW_PROBE_PERIOD{5000};

// A segment is sent at most this often; when its timer runs out after the last send the connection has timed out.
inline constexpr uint32_t MAXIMUM_SEGMENT_SENDS = 5;
// A connection that is not open this long after its first SYN has timed out.
inline constexpr Milliseconds CONNECT_TIMEOUT{20000};

enum class ConnectionState : uint8_t {
    IDLE,        // never opened
    CONNECTING,  // the SYN is out
    OPEN,
    CLOSING,     // the console's FIN is out; the peer's, or the acknowledgement of the console's, has not come
    CLOSED,      // both ends closed in order
    REFUSED,     // the peer answered the SYN with a reset: nothing listens on the port
    RESET,       // the peer reset the open connection
    ABORTED,     // the console reset it
    TIMED_OUT,   // a segment was sent five times without an acknowledgement, or the connection did not open in 20 s
    LINK_DOWN,   // the association is gone
};

[[nodiscard]] const char *DescribeConnectionState(ConnectionState state);

struct ConnectionSettings {
    uint16_t localPort = 0;
    uint16_t remotePort = 0;
    uint32_t initialSequenceNumber = 0;  // random
    uint16_t receiveWindow = RECEIVE_WINDOW;  // advertised unchanged in every segment: the caller takes what arrives at once
};

// One connection as its client end. It sends one stream that is known when it opens (a request) and hands the caller
// the peer's stream in order as it arrives; segments that arrive out of order are dropped and come again.
class Connection {
public:
    // Sends the SYN. first followed by second is the stream to send; both outlive the connection's use.
    void Open(PacketLink *link, const ConnectionSettings &settings, std::span<const std::byte> first, std::span<const std::byte> second,
              Milliseconds now);

    // True when content is a segment of this connection: TCP from its remote port to its local port.
    [[nodiscard]] bool IsOwnSegment(const gateway::PacketContent &content) const;

    // Takes a segment of the connection. *received is the new in-order data it brought (inside content.data, valid as
    // long as that is), empty for none.
    void HandleSegment(const gateway::PacketContent &content, Milliseconds now, std::span<const std::byte> *received);

    // Sends again what is due.
    void Update(Milliseconds now);

    // Closes in order: the FIN follows the last byte of the stream.
    void Close(Milliseconds now);

    // Ends the connection at once with a reset.
    void Abort();

    [[nodiscard]] ConnectionState GetState() const;
    [[nodiscard]] uint16_t GetLocalPort() const;

    // True while the connection has segments to exchange: CONNECTING, OPEN or CLOSING.
    [[nodiscard]] bool IsActive() const;

    // True once the peer's FIN has arrived: its stream is complete.
    [[nodiscard]] bool IsPeerClosed() const;

    // The segments sent, repeats included, for a log or a test.
    [[nodiscard]] uint32_t GetSegmentCount() const;
    [[nodiscard]] uint32_t GetRetransmissionCount() const;

private:
    void SendSegment(uint32_t sequenceNumber, uint8_t flags, std::span<const std::byte> data);
    void SendSynchronize();
    void SendStream(uint32_t sequenceNumber, size_t count);
    [[nodiscard]] bool SendPending(Milliseconds now);
    void Retransmit(Milliseconds now);
    void TakeAcknowledgement(uint32_t acknowledgementNumber, Milliseconds now);
    void MeasureRoundTrip(Milliseconds roundTrip);
    void NoteFirstSend(uint32_t sequenceEnd, Milliseconds now);
    [[nodiscard]] Milliseconds GetSegmentTimeout() const;
    void TimeOut();
    void ShrinkWindow();
    void SendWindowProbe(Milliseconds now);
    [[nodiscard]] uint32_t GetOldestSegmentEnd() const;
    void SendAcknowledgement();
    void FinishClose();

    PacketLink *link = nullptr;
    ConnectionSettings settings;
    ConnectionState state = ConnectionState::IDLE;

    // The stream to send, in two parts, and how far it got. Sequence numbers count from the initial one: the SYN takes
    // the first, the stream's bytes follow, the FIN takes one more.
    std::array<std::span<const std::byte>, 2> parts{};
    size_t streamBytes = 0;
    uint32_t sendUnacknowledged = 0;
    uint32_t sendNext = 0;
    uint32_t peerWindow = 0;
    size_t segmentBytes = DEFAULT_SEGMENT_BYTES;
    bool closeRequested = false;
    bool finSent = false;

    // How much may be on its way at once, besides what the peer's window allows.
    uint32_t congestionWindow = 0;
    uint32_t congestionThreshold = 0;
    uint32_t idleAcknowledgements = 0;  // acknowledgements in a row that freed nothing

    // The next segment waits for the peer's window with nothing unacknowledged: it goes out whole on a timer.
    bool isProbing = false;
    uint32_t probeSends = 0;
    Milliseconds probeAt{0};

    // The peer's stream, and what of it waits for an acknowledgement.
    uint32_t receiveNext = 0;
    bool peerClosed = false;
    uint32_t unacknowledgedReceived = 0;
    bool acknowledgementDue = false;
    Milliseconds acknowledgeAt{0};

    // Retransmission: when the oldest unacknowledged segment goes again, and the round trip being measured.
    bool timerArmed = false;
    Milliseconds retransmitAt{0};
    Milliseconds baseTimeout = INITIAL_RETRANSMISSION_TIMEOUT;           // after a segment's first send
    uint32_t oldestSendCount = 0;  // how often the oldest unacknowledged segment was sent
    Milliseconds connectDeadline{0};
    bool isTiming = false;
    uint32_t timedSequenceNumber = 0;
    Milliseconds timedAt{0};
    bool hasRoundTrip = false;
    int64_t smoothedTicks = 0;   // the smoothed round trip, times 8
    int64_t deviationTicks = 0;  // its deviation, times 4

    // When the stream's unacknowledged parts were first sent: up to where, and at what time, oldest first.
    struct SendMark {
        uint32_t sequenceEnd = 0;
        Milliseconds sentAt{0};
    };
    static constexpr size_t SEND_MARKS = 8;
    std::array<SendMark, SEND_MARKS> sendMarks{};
    size_t sendMarkCount = 0;

    uint32_t segmentCount = 0;
    uint32_t retransmissionCount = 0;

    // A segment's data on its way out.
    std::array<std::byte, MAXIMUM_SEGMENT_BYTES> segmentBuffer{};
};

// --- The request and the reply as HTTP

// The library version every request names after the service's id.
inline constexpr char CLIENT_VERSION[] = "1.00.5849";

inline constexpr size_t MAXIMUM_PATH_BYTES = 128;
inline constexpr size_t MAXIMUM_REQUEST_HEAD_BYTES = 256;
inline constexpr size_t MAXIMUM_REPLY_HEAD_BYTES = 1024;

// The largest delay a service may set between two requests of one kind.
inline constexpr uint32_t MAXIMUM_DELAY_MILLISECONDS = 3'600'000;
// The bits of a kind's throttle flags that have a meaning. A reply's X-DelayFlags counts only when it sets a bit
// above them.
inline constexpr uint32_t THROTTLE_FLAGS_MASK = 0x1F;

// The request line and headers of a POST with contentBytes of body: the path, the service's id in hexadecimal as the
// user agent and as the content type, and the body's length. False when the path is empty, longer than
// MAXIMUM_PATH_BYTES or holds a space or a control character, or output is too small.
[[nodiscard]] bool BuildRequestHead(uint32_t serviceId, std::string_view path, size_t contentBytes, std::span<std::byte> output, size_t *size);

struct ReplyHead {
    uint32_t status = 0;
    bool hasContentLength = false;
    size_t contentLength = 0;
    bool hasServiceCode = false;  // the X-Err header: the service's own result
    uint32_t serviceCode = 0;
    bool hasDelay = false;        // the X-Delay header: milliseconds between requests of this kind from now on
    uint32_t delayMilliseconds = 0;
    bool hasDelayFlags = false;   // an X-DelayFlags header with a bit above THROTTLE_FLAGS_MASK: this kind's flags from now on
    uint32_t delayFlags = 0;
    size_t headBytes = 0;         // the body starts here
};

enum class HeadState : uint8_t {
    INCOMPLETE,  // the empty line that ends the head has not come
    COMPLETE,
    MALFORMED,   // no HTTP status line, or a Content-Length that is no number
};

// Reads the status line and the headers of a reply from the bytes received so far. Header names compare without
// regard to case. An X-Err that is no hexadecimal number is skipped. X-Delay is read as the decimal digits its value
// starts with (none: 0) and skipped when negative or above MAXIMUM_DELAY_MILLISECONDS. X-DelayFlags is hexadecimal and
// skipped unless it sets a bit above THROTTLE_FLAGS_MASK.
[[nodiscard]] HeadState ParseReplyHead(std::span<const std::byte> bytes, ReplyHead *head);

// --- One request and its reply

// From the start of a request to the end of its reply.
inline constexpr Milliseconds CALL_TIMEOUT{30000};
// How long a finished call's connection may take to close before it is reset.
inline constexpr Milliseconds CLOSE_TIMEOUT{5000};

enum class CallResult : uint8_t {
    IDLE,                 // no request was started
    RUNNING,
    COMPLETE,             // a reply came: its status, headers and body are the answer
    INVALID_REQUEST,      // the path cannot be sent
    SERVICE_UNAVAILABLE,  // the sign-in holds no association, or the service was not granted behind its gateway
    TOO_MANY_CALLS,       // the transport runs as many calls as it can
    LINK_DOWN,            // the association ended under the call
    CONNECTION_REFUSED,   // nothing listens on the service's port
    CONNECTION_RESET,     // the service reset the connection
    CONNECTION_CLOSED,    // the service closed the connection before the reply was whole
    CONNECTION_TIMED_OUT, // the connection did not open in 20 s, or a segment got no acknowledgement in five sends
    TIMED_OUT,            // no whole reply within CALL_TIMEOUT
    REPLY_TOO_LARGE,      // the reply's head is longer than a head may be
    MALFORMED_REPLY,      // the reply is not HTTP
    CANCELLED,
};

[[nodiscard]] const char *DescribeCallResult(CallResult result);

// The code the service's own client library reports for a request that got no reply in time.
inline constexpr uint32_t CODE_TIMED_OUT = 0x800705B4;
// For a connection that timed out below the request.
inline constexpr uint32_t CODE_CONNECTION_TIMED_OUT = 0x8007274C;
// And for a reply whose status is 400 or more and that names no code of its own.
inline constexpr uint32_t CODE_SERVER_ERROR = 0x8007042A;

struct CallTarget {
    uint32_t serviceId = 0;
    uint16_t port = 0;  // the service's, behind the gateway
    std::string_view path;
};

struct CallSettings {
    uint16_t localPort = 0;
    uint32_t initialSequenceNumber = 0;
};

class Call {
public:
    // Opens the connection and sends the request as soon as it is open. body and replyBuffer outlive the call;
    // replyBuffer takes the reply's body, and a longer body is cut at the buffer's size. RUNNING, or why the call cannot
    // start. A call that is still under way is cancelled first.
    [[nodiscard]] CallResult Start(PacketLink *link, const CallTarget &target, const CallSettings &settings, std::span<const std::byte> body,
                                   std::span<std::byte> replyBuffer, Milliseconds now);

    // Takes a packet from the association; true when it was a segment of this call's connection.
    [[nodiscard]] bool HandlePacket(const gateway::PacketContent &content, Milliseconds now);

    // Sends again what is due and ends the call when its time is up. Returns GetResult.
    CallResult Update(Milliseconds now);

    // Ends the call and resets its connection.
    void Cancel();

    [[nodiscard]] CallResult GetResult() const;

    // True when nothing of the call is left on the wire: its connection has closed.
    [[nodiscard]] bool IsIdle() const;

    // After COMPLETE: the reply.
    [[nodiscard]] const ReplyHead &GetReplyHead() const;
    [[nodiscard]] std::span<const std::byte> GetReplyBody() const;

    // True when the reply's body was longer than the buffer and was cut.
    [[nodiscard]] bool IsReplyCut() const;

    // After the call ended: the code the service's own client library gives its caller. The reply's X-Err when it has
    // one; else 0 for a status below 400 and CODE_SERVER_ERROR above; CODE_TIMED_OUT for a call that timed out and
    // CODE_CONNECTION_TIMED_OUT for one whose connection did; and failureCode for a call that failed in any other way.
    [[nodiscard]] uint32_t GetCode(uint32_t failureCode) const;

    [[nodiscard]] const Connection &GetConnection() const;

    // The local port of the call's connection while the connection is active, else 0.
    [[nodiscard]] uint16_t GetActivePort() const;

private:
    void TakeReceived(std::span<const std::byte> received, Milliseconds now);
    void TakeBody(std::span<const std::byte> bytes);
    void CheckComplete(Milliseconds now);
    void Finish(CallResult ended, Milliseconds now);

    Connection connection;
    CallResult result = CallResult::IDLE;
    Milliseconds deadline{0};
    Milliseconds closeDeadline{0};

    std::array<std::byte, MAXIMUM_REQUEST_HEAD_BYTES> requestHead{};
    std::array<std::byte, MAXIMUM_REPLY_HEAD_BYTES> replyHeadBytes{};
    size_t replyHeadCount = 0;
    bool hasReplyHead = false;
    ReplyHead replyHead;
    std::span<std::byte> replyBuffer;
    size_t replyBodyBytes = 0;
    bool isReplyCut = false;
};

// --- Throttling

// A kind's throttle flags.
inline constexpr uint32_t THROTTLE_FLAG_DELAY = 0x01;            // a request inside the delay waits for its end
inline constexpr uint32_t THROTTLE_FLAG_FAIL = 0x02;             // a request inside the delay fails
inline constexpr uint32_t THROTTLE_FLAG_CANCEL_PREVIOUS = 0x04;  // a request inside the delay waits, and the one before it is cancelled

// The code of a request that failed for the throttle, and of one that was cancelled for the request after it.
inline constexpr uint32_t CODE_THROTTLED = 0x80150011;
inline constexpr uint32_t CODE_ABORTED_BY_DUPLICATE = 0x80150012;

enum class Admission : uint8_t {
    START,            // the request starts at once
    WAIT,             // the request starts after the wait
    WAIT_AND_CANCEL,  // the same, and the kind's previous request is cancelled when it is still waiting
    FAIL,             // the request fails with CODE_THROTTLED
};

struct ThrottleDecision {
    Admission admission = Admission::START;
    Milliseconds wait{0};
};

// The delay between requests of one kind to a service. Every service starts each of its kinds with flags of its own
// and no delay, with which no flag has an effect; a reply's X-Delay and X-DelayFlags replace them.
class Throttle {
public:
    explicit Throttle(uint32_t initialFlags);

    // Decides about a request of the kind that is asked for at now, and notes it as the kind's latest unless it
    // fails under flags without DELAY. What is left of the delay counts from the request before: from when it was
    // asked for, and with DELAY from the end of its own wait.
    [[nodiscard]] ThrottleDecision Admit(Milliseconds now);

    // Takes what a reply says about the kind.
    void TakeReply(const ReplyHead &head);

    [[nodiscard]] uint32_t GetFlags() const;
    [[nodiscard]] Milliseconds GetDelay() const;

private:
    uint32_t flags;
    Milliseconds delay{0};
    bool hasPrevious = false;
    Milliseconds previousStart{0};
    Milliseconds previousWait{0};
};

// --- The calls of one sign-in

inline constexpr size_t MAXIMUM_CALLS = 8;

// The local ports calls connect from: the first call of a transport takes the first, each call after it the next
// that no call of the transport still uses, and the first follows the last.
inline constexpr uint16_t FIRST_LOCAL_PORT = 1024;
inline constexpr uint16_t LAST_LOCAL_PORT = 1255;

// Carries the calls of a sign-in on its association. It is the sign-in's packet handler: a segment goes to the call it
// belongs to, and every other packet to the handler set here.
class ServiceTransport final : public logon::PacketHandler, public PacketLink {
public:
    // Both outlive the transport, which makes itself logon's packet handler.
    ServiceTransport(logon::Logon *logon, logon::Environment *environment);
    ~ServiceTransport() override;

    // Starts call toward a service the sign-in was granted behind its gateway. body and replyBuffer outlive the call,
    // and call stays where it is until it is idle or released. RUNNING, or why it cannot start.
    [[nodiscard]] CallResult StartCall(Call *call, uint32_t serviceId, std::string_view path, std::span<const std::byte> body,
                                       std::span<std::byte> replyBuffer, Milliseconds now);

    // Cancels call and forgets it: before a Call that may still be under way is destroyed.
    void Release(Call *call);

    // Steps every call. Once a frame, before the sign-in's Update, whose packets are then taken at this time.
    void Update(Milliseconds now);

    // Who gets the packets that are no call's (the gateway's own messages); null for nobody.
    void SetControlHandler(logon::PacketHandler *handler);

    [[nodiscard]] size_t GetActiveCallCount() const;

    void HandlePacket(const gateway::OpenedPacket &packet) override;
    [[nodiscard]] gateway::Result SendPacket(const gateway::PacketContent &content) override;

private:
    logon::Logon *logon;
    logon::Environment *environment;
    logon::PacketHandler *controlHandler = nullptr;
    std::array<Call *, MAXIMUM_CALLS> calls{};
    Milliseconds currentTime{0};
    uint16_t nextLocalPort = FIRST_LOCAL_PORT;
};

}  // namespace xodk::online::services
