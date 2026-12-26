// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The requests a signed-in console sends to the services behind the gateway (src/online/services) and the presence
// service's client (src/online/presence) on the build machine, against simulated services (simulated_presence.h) and,
// for the client as a whole, the sign-in's simulated service (tests/online_logon_host/simulated_service.h), with a
// clock the test moves: every message's bytes in both directions, the connection's handshake, segments, repeats and
// close, replies that are late, cut short, too long or malformed, the service's refusals, the pulses that carry a
// user's state, the gateway's notifications and the end. Each check prints "online_presence_host: PASS name" or
// "online_presence_host: FAIL name" with what it got; the exit status is the number of failures.

#include <deque>
#include "online/presence/presence.h"
#include "simulated_presence.h"

constexpr char SUITE_NAME[] = "online_presence_host";
#include "service_test.h"

namespace {

void Check(const std::string &name, services::CallResult got, services::CallResult wanted)
{
    Check(name, services::DescribeCallResult(got), services::DescribeCallResult(wanted));
}

void Check(const std::string &name, services::ConnectionState got, services::ConnectionState wanted)
{
    Check(name, services::DescribeConnectionState(got), services::DescribeConnectionState(wanted));
}

void Check(const std::string &name, presence::Result got, presence::Result wanted)
{
    Check(name, presence::DescribeResult(got), presence::DescribeResult(wanted));
}

void Check(const std::string &name, logon::Result got, logon::Result wanted)
{
    Check(name, logon::DescribeResult(got), logon::DescribeResult(wanted));
}

// --- A link between one connection and the simulated services

constexpr uint16_t PRESENCE_PORT = 3001;
constexpr uint16_t LOCAL_PORT = 50000;
constexpr uint16_t SERVICE_PORT = 3001;
constexpr uint32_t INITIAL_SEQUENCE_NUMBER = 0xFFFFFF00;
// The first sequence number the simulated services give a connection's reply.
constexpr uint32_t SERVICE_SEQUENCE_NUMBER = 0x70000001;

// A packet with its data kept.
struct OwnedPacket {
    explicit OwnedPacket(const gateway::PacketContent &packet) : content(packet), data(packet.data.begin(), packet.data.end())
    {
        content.data = data;
    }

    OwnedPacket(const OwnedPacket &other) : content(other.content), data(other.data)
    {
        content.data = data;
    }

    gateway::PacketContent content;
    Bytes data;
};

// Carries packets between the console's end and the services, a frame's worth at a time.
class MemoryLink final : public services::PacketLink {
public:
    [[nodiscard]] gateway::Result SendPacket(const gateway::PacketContent &content) override
    {
        if (down)
            return gateway::Result::INVALID_PARAMETER;
        sent.emplace_back(content);
        toServices.emplace_back(content);
        return gateway::Result::SUCCESS;
    }

    bool down = false;
    std::deque<OwnedPacket> sent;  // everything the console's end ever sent
    std::deque<OwnedPacket> toServices;
    std::deque<OwnedPacket> toConsole;
};

// A link, the services' end of its connections and the time.
struct Rig {
    Rig()
    {
        server.send = [this](const gateway::PacketContent &content) {
            link.toConsole.emplace_back(content);
        };
        server.answer = [this](const simulated::SeenCall &) {
            return reply;
        };
    }

    // Hands the services what the console's end sent.
    void RunServices()
    {
        while (!link.toServices.empty()) {
            OwnedPacket packet = link.toServices.front();
            link.toServices.pop_front();
            server.Handle(packet.content);
        }
    }

    // Hands a connection what the services sent, and collects the stream it brings.
    void Deliver(services::Connection *connection)
    {
        while (!link.toConsole.empty()) {
            OwnedPacket packet = link.toConsole.front();
            link.toConsole.pop_front();
            std::span<const std::byte> received;
            connection->HandleSegment(packet.content, now, &received);
            stream.insert(stream.end(), received.begin(), received.end());
        }
    }

    // Segments go back and forth until neither end has more to say.
    void Settle(services::Connection *connection)
    {
        for (int round = 0; round < 50 && !(link.toServices.empty() && link.toConsole.empty()); round++) {
            RunServices();
            Deliver(connection);
        }
    }

    void Deliver(services::Call *call)
    {
        while (!link.toConsole.empty()) {
            OwnedPacket packet = link.toConsole.front();
            link.toConsole.pop_front();
            static_cast<void>(call->HandlePacket(packet.content, now));
        }
    }

    void Settle(services::Call *call)
    {
        for (int round = 0; round < 50 && !(link.toServices.empty() && link.toConsole.empty()); round++) {
            RunServices();
            Deliver(call);
        }
    }

    // Runs frames for duration: the call takes a step, then the segments settle.
    services::CallResult Pump(services::Call *call, Milliseconds duration)
    {
        for (Milliseconds elapsed{0}; elapsed < duration; elapsed += FRAME) {
            static_cast<void>(call->Update(now));
            Settle(call);
            now += FRAME;
        }
        return call->GetResult();
    }

    [[nodiscard]] services::ConnectionSettings MakeSettings(uint16_t receiveWindow = 4096) const
    {
        services::ConnectionSettings settings;
        settings.localPort = LOCAL_PORT;
        settings.remotePort = SERVICE_PORT;
        settings.initialSequenceNumber = INITIAL_SEQUENCE_NUMBER;
        settings.receiveWindow = receiveWindow;
        return settings;
    }

    MemoryLink link;
    simulated::TunnelServer server;
    Bytes reply = simulated::MakeReply(200, ToBytes("ok"));
    Bytes stream;  // what a connection received
    Milliseconds now{1000};
};

// A segment as "flags sequence acknowledgement bytes", the numbers relative to the two ends' first.
std::string DescribeSegment(const gateway::PacketContent &content)
{
    std::string flags;
    if ((content.tcp.flags & services::TCP_FLAG_SYN) != 0)
        flags += "S";
    if ((content.tcp.flags & services::TCP_FLAG_FIN) != 0)
        flags += "F";
    if ((content.tcp.flags & services::TCP_FLAG_RST) != 0)
        flags += "R";
    if ((content.tcp.flags & services::TCP_FLAG_PSH) != 0)
        flags += "P";
    if ((content.tcp.flags & services::TCP_FLAG_ACK) != 0)
        flags += "A";
    uint32_t acknowledged = (content.tcp.flags & services::TCP_FLAG_ACK) != 0 ? content.tcp.acknowledgementNumber - (SERVICE_SEQUENCE_NUMBER - 1) : 0;
    return flags + " " + std::to_string(content.tcp.sequenceNumber - INITIAL_SEQUENCE_NUMBER) + " " + std::to_string(acknowledged) + " " +
           std::to_string(content.data.size());
}

// Every segment the console's end sent from index first on, one a line.
std::string ListSegments(const MemoryLink &link, size_t first = 0)
{
    std::string list;
    for (size_t index = first; index < link.sent.size(); index++)
        list += DescribeSegment(link.sent[index].content) + "\n";
    return list;
}

// --- The request's head and the reply's

// The request line and the three headers, in their order, with the service's id in lower-case hexadecimal.
void TestRequestHead()
{
    std::array<std::byte, services::MAXIMUM_REQUEST_HEAD_BYTES> head;
    size_t size = 0;
    Check("a request head is built", services::BuildRequestHead(1, "/xpnfront/xpresence.srf", 172, head, &size));
    Check("the presence service's request head", Text(std::span(head).first(size)),
          "POST /xpnfront/xpresence.srf HTTP/1.0\r\nUser-Agent: 1/1.00.5849\r\nContent-type: xon/1\r\nContent-Length: 172\r\n\r\n");
    Check("a head for service 0xAB is built", services::BuildRequestHead(0xAB, "/a", 0, head, &size));
    Check("the id is lower-case hexadecimal in both headers", Text(std::span(head).first(size)),
          "POST /a HTTP/1.0\r\nUser-Agent: ab/1.00.5849\r\nContent-type: xon/ab\r\nContent-Length: 0\r\n\r\n");
    Check("an empty path is refused", !services::BuildRequestHead(1, "", 0, head, &size) && size == 0);
    Check("a path with a space is refused", !services::BuildRequestHead(1, "/a b", 0, head, &size));
    Check("a path with a line end is refused", !services::BuildRequestHead(1, "/a\r\nX: y", 0, head, &size));
    Check("a path of 129 characters is refused", !services::BuildRequestHead(1, std::string(129, 'a'), 0, head, &size));
    Check("a path of 128 characters is built", services::BuildRequestHead(1, std::string(128, 'a'), 4000000000u, head, &size));
    Check("an output that is too small is refused", !services::BuildRequestHead(1, "/a", 0, std::span(head).first(40), &size));
}

services::HeadState ParseHead(std::string_view text, services::ReplyHead *head)
{
    Bytes bytes = ToBytes(text);
    return services::ParseReplyHead(bytes, head);
}

// The status line, the body's length and the service's three headers; a head that has not ended, and what is no head.
void TestReplyHead()
{
    services::ReplyHead head;
    Check("a whole head", ParseHead("HTTP/1.1 200 OK\r\nContent-Length: 48\r\nX-Err: 80152005\r\nX-Delay: 1500\r\nX-DelayFlags: 29\r\n\r\nbody", &head) ==
                              services::HeadState::COMPLETE);
    Check("its status", head.status, 200);
    Check("its content length", head.hasContentLength && head.contentLength == 48);
    Check("its service code", head.hasServiceCode ? Hex(head.serviceCode) : "none", "0x80152005");
    Check("its delay", head.hasDelay && head.delayMilliseconds == 1500);
    Check("its delay flags", head.hasDelayFlags && head.delayFlags == 0x29);
    Check("where its body starts", head.headBytes, 89);

    Check("header names in any case, values with spaces around",
          ParseHead("HTTP/1.0 404 Not Found\r\ncontent-length:7\r\nx-ERR:   15  \r\n\r\n", &head) == services::HeadState::COMPLETE && head.status == 404 &&
              head.contentLength == 7 && head.serviceCode == 0x15);
    Check("a head without the headers",
          ParseHead("HTTP/1.0 200 OK\r\nServer: x\r\n\r\n", &head) == services::HeadState::COMPLETE && !head.hasContentLength && !head.hasServiceCode &&
              !head.hasDelay && !head.hasDelayFlags);
    Check("a status line without a reason", ParseHead("HTTP/1.0 500\r\n\r\n", &head) == services::HeadState::COMPLETE && head.status == 500);
    Check("line feeds alone end lines", ParseHead("HTTP/1.0 200 OK\nContent-Length: 3\n\nabc", &head) == services::HeadState::COMPLETE &&
                                            head.contentLength == 3 && head.headBytes == 35);

    Check("no bytes are no head yet", ParseHead("", &head) == services::HeadState::INCOMPLETE);
    Check("a status line cut short", ParseHead("HTT", &head) == services::HeadState::INCOMPLETE);
    Check("a head without its empty line", ParseHead("HTTP/1.0 200 OK\r\nContent-Length: 4\r\n", &head) == services::HeadState::INCOMPLETE);
    Check("a head cut inside a header", ParseHead("HTTP/1.0 200 OK\r\nContent-Len", &head) == services::HeadState::INCOMPLETE);

    Check("bytes that are no status line", ParseHead("hello there\r\n\r\n", &head) == services::HeadState::MALFORMED);
    Check("and are refused before their line ends", ParseHead("hello", &head) == services::HeadState::MALFORMED);
    Check("a status of two digits", ParseHead("HTTP/1.0 20 OK\r\n\r\n", &head) == services::HeadState::MALFORMED);
    Check("a status that is no number", ParseHead("HTTP/1.0 2x0 OK\r\n\r\n", &head) == services::HeadState::MALFORMED);
    Check("a status of four digits", ParseHead("HTTP/1.0 2000 OK\r\n\r\n", &head) == services::HeadState::MALFORMED);
    Check("a content length that is no number", ParseHead("HTTP/1.0 200 OK\r\nContent-Length: 12a\r\n\r\n", &head) == services::HeadState::MALFORMED);
    Check("a negative content length", ParseHead("HTTP/1.0 200 OK\r\nContent-Length: -1\r\n\r\n", &head) == services::HeadState::MALFORMED);

    Check("a service code that is no hexadecimal number is skipped",
          ParseHead("HTTP/1.0 200 OK\r\nX-Err: 0x80150001\r\n\r\n", &head) == services::HeadState::COMPLETE && !head.hasServiceCode);
    Check("a service code of nine digits is skipped",
          ParseHead("HTTP/1.0 200 OK\r\nX-Err: 180150001\r\n\r\n", &head) == services::HeadState::COMPLETE && !head.hasServiceCode);
    Check("the longest delay", ParseHead("HTTP/1.0 200 OK\r\nX-Delay: 3600000\r\n\r\n", &head) == services::HeadState::COMPLETE && head.hasDelay &&
                                   head.delayMilliseconds == 3600000);
    Check("a longer delay is skipped", ParseHead("HTTP/1.0 200 OK\r\nX-Delay: 3600001\r\n\r\n", &head) == services::HeadState::COMPLETE && !head.hasDelay);
    Check("a negative delay is skipped", ParseHead("HTTP/1.0 200 OK\r\nX-Delay: -5\r\n\r\n", &head) == services::HeadState::COMPLETE && !head.hasDelay);
    Check("a delay is the digits its value starts with", ParseHead("HTTP/1.0 200 OK\r\nX-Delay: 12abc\r\n\r\n", &head) == services::HeadState::COMPLETE &&
                                                             head.hasDelay && head.delayMilliseconds == 12);
    Check("a delay without digits is 0", ParseHead("HTTP/1.0 200 OK\r\nX-Delay: soon\r\n\r\n", &head) == services::HeadState::COMPLETE &&
                                             head.hasDelay && head.delayMilliseconds == 0);
    Check("delay flags count only with a bit above the five that have a meaning",
          ParseHead("HTTP/1.0 200 OK\r\nX-DelayFlags: 21\r\n\r\n", &head) == services::HeadState::COMPLETE && head.hasDelayFlags &&
              head.delayFlags == 0x21);
    Check("delay flags of those five bits alone are skipped",
          ParseHead("HTTP/1.0 200 OK\r\nX-DelayFlags: 1f\r\n\r\n", &head) == services::HeadState::COMPLETE && !head.hasDelayFlags);
    Check("as are delay flags of 1", ParseHead("HTTP/1.0 200 OK\r\nX-DelayFlags: 1\r\n\r\n", &head) == services::HeadState::COMPLETE &&
                                         !head.hasDelayFlags);
}

// --- The connection

// Streams for a connection to send: one byte that is no request, and a request without a body.
const Bytes ONE_BYTE = ToBytes("x");
const Bytes SMALL_REQUEST = ToBytes("GET / HTTP/1.0\r\n\r\n");

// The SYN names the console's largest segment in its only option; the stream follows the service's answer in one
// segment that acknowledges it; the packets have the sizes of a connection through the tunnel.
void TestHandshake()
{
    Rig rig;
    services::Connection connection;
    Bytes first = ToBytes("POST / HTTP/1.0\r\n\r\n");
    Bytes second = MakeRun(40, 0x10);
    Check("a connection starts idle", connection.GetState(), services::ConnectionState::IDLE);
    connection.Open(&rig.link, rig.MakeSettings(), first, second, rig.now);
    Check("opening sends one segment", rig.link.sent.size(), 1);
    const gateway::PacketContent &synchronize = rig.link.sent[0].content;
    Check("from the local port to the service's", synchronize.transport == gateway::Transport::TCP && synchronize.sourcePort == LOCAL_PORT &&
                                                      synchronize.destinationPort == SERVICE_PORT);
    Check("the SYN: no acknowledgement, the window", DescribeSegment(synchronize) + " " + std::to_string(synchronize.tcp.window), "S 0 0 4 4096");
    Check("its acknowledgement number is zero", synchronize.tcp.acknowledgementNumber, 0);
    Check("its header is 24 bytes long", synchronize.tcp.dataOffset, 0x60);
    Check("its option names 1304 bytes", Dump(synchronize.data), "02040518");
    Check("its packet is 36 bytes", gateway::MeasureSealedPacket(synchronize), 36);
    Check("the connection is connecting", connection.GetState(), services::ConnectionState::CONNECTING);

    rig.RunServices();
    rig.Deliver(&connection);
    Check("the service's answer opens it", connection.GetState(), services::ConnectionState::OPEN);
    Check("the stream follows in one pushed segment that acknowledges the answer", ListSegments(rig.link, 1), "PA 1 1 59\n");
    const gateway::PacketContent &data = rig.link.sent[1].content;
    Check("with a plain header", data.tcp.dataOffset, 0x50);
    Check("both parts of the stream, in order", Dump(data.data), Dump(first) + Dump(second));

    rig.Settle(&connection);
    Check("the service got the request", rig.server.requests.size() == 1 && rig.server.requests[0].requestLine == "POST / HTTP/1.0" &&
                                             rig.server.requests[0].port == SERVICE_PORT);
    Check("its reply arrives in order", Text(rig.stream), Text(rig.reply));
    Check("its FIN is seen", connection.IsPeerClosed());
    Check("and acknowledged with a segment without data", ListSegments(rig.link, 2), "A 60 " + std::to_string(rig.reply.size() + 2) + " 0\n");
    Check("whose packet is 32 bytes", gateway::MeasureSealedPacket(rig.link.sent[2].content), 32);

    connection.Close(rig.now);
    Check("closing sends the FIN after the stream", ListSegments(rig.link, 3), "FA 60 " + std::to_string(rig.reply.size() + 2) + " 0\n");
    Check("the connection is closing", connection.GetState(), services::ConnectionState::CLOSING);
    rig.Settle(&connection);
    Check("the service's acknowledgement closes it", connection.GetState(), services::ConnectionState::CLOSED);
    Check("nothing was sent twice", connection.GetRetransmissionCount() == 0 && connection.GetSegmentCount() == 4);
    Check("a closed connection is not active", !connection.IsActive());
    rig.now += Milliseconds(60000);
    connection.Update(rig.now);
    Check("and sends nothing more", rig.link.sent.size(), 4);
}

std::string ListSendTimes(Rig *rig, services::Connection *connection, Milliseconds duration);

// A stream longer than a segment goes out in segments of the size the service named, within its window.
void TestSegments()
{
    {
        Rig rig;
        services::Connection connection;
        Bytes head = MakeRun(100, 0);
        Bytes body = MakeRun(2900, 100);
        connection.Open(&rig.link, rig.MakeSettings(), head, body, rig.now);
        rig.RunServices();
        rig.Deliver(&connection);
        Check("the first two segments of 3000 bytes go out at once", ListSegments(rig.link, 1), "A 1 1 1304\nA 1305 1 1304\n");
        rig.Settle(&connection);
        Check("the third follows their acknowledgement, pushed", ListSegments(rig.link, 1), "A 1 1 1304\nA 1305 1 1304\nPA 2609 1 392\n");
        Bytes sent;
        for (size_t index = 1; index < rig.link.sent.size(); index++)
            sent.insert(sent.end(), rig.link.sent[index].data.begin(), rig.link.sent[index].data.end());
        Check("carry the stream", Dump(sent), Dump(head) + Dump(body));
        Check("a full segment's packet is 1336 bytes", gateway::MeasureSealedPacket(rig.link.sent[1].content), 1336);
    }
    {
        Rig rig;
        rig.server.segmentSize = 500;
        services::Connection connection;
        Bytes body = MakeRun(1200, 0);
        connection.Open(&rig.link, rig.MakeSettings(), {}, body, rig.now);
        rig.Settle(&connection);
        Check("a service that names 500 bytes gets segments of 500", ListSegments(rig.link, 1), "A 1 1 500\nA 501 1 500\nPA 1001 1 200\n");
    }
    {
        Rig rig;
        rig.server.nameSegmentSize = false;
        services::Connection connection;
        Bytes body = MakeRun(600, 0);
        connection.Open(&rig.link, rig.MakeSettings(), body, {}, rig.now);
        rig.RunServices();
        rig.Deliver(&connection);
        Check("a service that names no size gets segments of 536", ListSegments(rig.link, 1), "A 1 1 536\nPA 537 1 64\n");
    }
    {
        Rig rig;
        rig.server.window = 700;
        rig.server.segmentSize = 500;
        rig.server.answer = nullptr;
        services::Connection connection;
        Bytes body = MakeRun(2000, 0);
        connection.Open(&rig.link, rig.MakeSettings(), body, {}, rig.now);
        rig.RunServices();
        rig.Deliver(&connection);
        Check("a window of 700 bytes lets one segment of 500 through: the next waits whole", ListSegments(rig.link, 1), "A 1 1 500\n");
        rig.Settle(&connection);
        Check("and each acknowledgement the next one", ListSegments(rig.link, 2), "A 501 1 500\nA 1001 1 500\nPA 1501 1 500\n");
    }
    {
        Rig rig;
        rig.server.window = 700;
        rig.server.answer = nullptr;
        services::Connection connection;
        Bytes body = MakeRun(2000, 0);
        connection.Open(&rig.link, rig.MakeSettings(), body, {}, rig.now);
        rig.Settle(&connection);
        Check("a window below a segment's length lets nothing through: no short segment is made to fill it", ListSegments(rig.link, 1),
              "A 1 1 0\n");
        // With nothing unacknowledged a timer sends the segment whole all the same: after 5 s, then 5 s, 6 s and 8 s
        // apart (the time-out of 1 s doubled by each send, not below 5 s), five times in all.
        rig.server.ignoredDataSegments = 100;
        Check("the whole segment goes out after 5 s and again 5 s, 5 s, 5 s and 8 s later",
              ListSendTimes(&rig, &connection, Milliseconds(29000)),
              "5000: A 1 1 1304\n10000: A 1 1 1304\n15000: A 1 1 1304\n20000: A 1 1 1304\n28000: A 1 1 1304\n");
        Check("after five sends without an answer the connection has timed out", [&] {
            static_cast<void>(ListSendTimes(&rig, &connection, Milliseconds(9000)));
            return connection.GetState() == services::ConnectionState::TIMED_OUT;
        }());
    }
    {
        Rig rig;
        rig.server.window = 700;
        rig.server.answer = nullptr;
        services::Connection connection;
        Bytes body = MakeRun(2000, 0);
        connection.Open(&rig.link, rig.MakeSettings(), body, {}, rig.now);
        rig.Settle(&connection);
        Check("a peer that takes the held-back segment when it comes gets the rest, which fits its window, at once",
              ListSendTimes(&rig, &connection, Milliseconds(11000)), "5000: A 1 1 1304\n5100: PA 1305 1 696\n");
    }
}

// Lists when each segment went out, in milliseconds from the rig's start, while frames pass for duration.
std::string ListSendTimes(Rig *rig, services::Connection *connection, Milliseconds duration)
{
    std::string list;
    size_t seen = rig->link.sent.size();
    Milliseconds start = rig->now;
    for (Milliseconds elapsed{0}; elapsed <= duration; elapsed += FRAME) {
        connection->Update(rig->now);
        for (; seen < rig->link.sent.size(); seen++)
            list += std::to_string((rig->now - start).count()) + ": " + DescribeSegment(rig->link.sent[seen].content) + "\n";
        rig->Settle(connection);
        rig->now += FRAME;
    }
    return list;
}

// A peer whose segments the test writes itself. Sequence numbers count from the peer's first data byte as 1, and
// acknowledgements from the console's first data byte as 1, as the lists of segments show them.
struct ManualPeer {
    void Send(uint8_t flags, uint32_t sequenceNumber, uint32_t acknowledgementNumber, std::span<const std::byte> data = {})
    {
        static const Bytes SEGMENT_SIZE_100 = {std::byte{2}, std::byte{4}, std::byte{0}, std::byte{100}};
        bool opens = (flags & services::TCP_FLAG_SYN) != 0;
        gateway::PacketContent content;
        content.transport = gateway::Transport::TCP;
        content.sourcePort = SERVICE_PORT;
        content.destinationPort = LOCAL_PORT;
        content.tcp.sequenceNumber = SERVICE_SEQUENCE_NUMBER - 1 + sequenceNumber;
        content.tcp.acknowledgementNumber = INITIAL_SEQUENCE_NUMBER + acknowledgementNumber;
        content.tcp.dataOffset = opens ? services::TCP_OFFSET_WITH_SEGMENT_SIZE : services::TCP_OFFSET_PLAIN;
        content.tcp.flags = flags;
        content.tcp.window = 60000;
        content.data = opens ? std::span<const std::byte>(SEGMENT_SIZE_100) : data;
        std::span<const std::byte> received;
        connection->HandleSegment(content, rig->now, &received);
        rig->link.toServices.clear();
    }

    void Acknowledge(uint32_t acknowledgementNumber)
    {
        Send(services::TCP_FLAG_ACK, 1, acknowledgementNumber);
    }

    // What the console sent since the last call.
    std::string Take()
    {
        std::string list = ListSegments(rig->link, seen);
        seen = rig->link.sent.size();
        return list;
    }

    Rig *rig;
    services::Connection *connection;
    size_t seen = 0;
};

// The congestion window: two segments at first, one more for each acknowledgement, the oldest segment again at the
// fourth acknowledgement that frees nothing, one segment after a time-out.
void TestCongestionWindow()
{
    Rig rig;
    services::Connection connection;
    ManualPeer peer{&rig, &connection};
    Bytes body = MakeRun(2000, 0);
    connection.Open(&rig.link, rig.MakeSettings(), {}, body, rig.now);
    static_cast<void>(peer.Take());
    peer.Send(services::TCP_FLAG_SYN | services::TCP_FLAG_ACK, 0, 1);
    Check("two segments follow the handshake", peer.Take(), "A 1 1 100\nA 101 1 100\n");
    peer.Acknowledge(101);
    Check("an acknowledged segment lets two more out", peer.Take(), "A 201 1 100\nA 301 1 100\n");
    peer.Acknowledge(201);
    Check("and the next one two more", peer.Take(), "A 401 1 100\nA 501 1 100\n");
    peer.Acknowledge(201);
    peer.Acknowledge(201);
    peer.Acknowledge(201);
    Check("three acknowledgements that free nothing still open the window by a segment each", peer.Take(),
          "A 601 1 100\nA 701 1 100\nA 801 1 100\n");
    peer.Acknowledge(201);
    Check("the fourth sends the oldest segment again, alone", peer.Take(), "A 201 1 100\n");
    Check("which counts as a repeat", connection.GetRetransmissionCount(), 1);
    peer.Acknowledge(201);
    Check("the next one opens the window by a segment, which leaves no room for a whole one yet", peer.Take(), "");
    peer.Acknowledge(801);
    Check("an acknowledgement that frees segments sets the window to half of what was on its way: 350 bytes, two whole segments", peer.Take(),
          "A 901 1 100\nA 1001 1 100\n");
    std::string repeats;
    for (int frame = 0; frame < 15 && repeats.empty(); frame++) {
        rig.now += FRAME;
        connection.Update(rig.now);
        repeats = peer.Take();
    }
    Check("a time-out sends the oldest segment alone", repeats, "A 801 1 100\n");
    peer.Acknowledge(901);
    Check("after it the window is one segment, then two: no room beside the two on their way", peer.Take(), "");
    peer.Acknowledge(1001);
    Check("at two segments the window opens by half a segment, 250 bytes: one whole segment more", peer.Take(), "A 1101 1 100\n");
    peer.Acknowledge(1101);
    Check("and then by 100 x 100 / 250 bytes, 290", peer.Take(), "A 1201 1 100\n");
    peer.Acknowledge(1151);
    Check("an acknowledgement that ends inside a segment opens the window like any other", peer.Take(), "A 1301 1 100\n");
    peer.Acknowledge(1151);
    peer.Acknowledge(1151);
    peer.Acknowledge(1151);
    Check("and frees nothing: the fourth of them sends the segment it ends in again", peer.Take(),
          "A 1101 1 100\nA 1401 1 100\nA 1501 1 100\n");
}

// What the peer sends is acknowledged at once when it was pushed, came out of order or is two segments long, and within
// 200 ms otherwise.
void TestAcknowledgements()
{
    Rig rig;
    services::Connection connection;
    ManualPeer peer{&rig, &connection};
    connection.Open(&rig.link, rig.MakeSettings(), ONE_BYTE, {}, rig.now);
    peer.Send(services::TCP_FLAG_SYN | services::TCP_FLAG_ACK, 0, 1);
    peer.Acknowledge(2);
    static_cast<void>(peer.Take());
    Bytes part = MakeRun(50, 0);
    peer.Send(services::TCP_FLAG_ACK, 1, 2, part);
    Check("a segment that was not pushed is not acknowledged at once", peer.Take(), "");
    rig.now += Milliseconds(100);
    connection.Update(rig.now);
    Check("nor after 100 ms", peer.Take(), "");
    rig.now += Milliseconds(100);
    connection.Update(rig.now);
    Check("but after 200 ms", peer.Take(), "A 2 51 0\n");
    connection.Update(rig.now + Milliseconds(400));
    Check("and once", peer.Take(), "");
    peer.Send(services::TCP_FLAG_ACK | services::TCP_FLAG_PSH, 51, 2, part);
    Check("a pushed segment is acknowledged at once", peer.Take(), "A 2 101 0\n");
    peer.Send(services::TCP_FLAG_ACK, 201, 2, part);
    Check("so is a segment that leaves a gap", peer.Take(), "A 2 101 0\n");
    peer.Send(services::TCP_FLAG_ACK, 51, 2, part);
    Check("and one that repeats what has arrived", peer.Take(), "A 2 101 0\n");
    Bytes full = MakeRun(services::MAXIMUM_SEGMENT_BYTES, 0);
    peer.Send(services::TCP_FLAG_ACK, 101, 2, full);
    Check("one full segment waits", peer.Take(), "");
    peer.Send(services::TCP_FLAG_ACK, 101 + static_cast<uint32_t>(full.size()), 2, full);
    Check("the second is acknowledged at once", peer.Take(), "A 2 " + std::to_string(101 + 2 * full.size()) + " 0\n");
}

// What is not acknowledged goes out again: after 3 s, then twice as long each time up to 8 s; after 1 s once a round
// trip was measured.
void TestRetransmission()
{
    {
        Rig rig;
        rig.server.silent = true;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), ONE_BYTE, {}, rig.now);
        Check("an unanswered SYN is repeated after 3 s, 6 s and 8 s", ListSendTimes(&rig, &connection, Milliseconds(19900)),
              "3000: S 0 0 4\n9000: S 0 0 4\n17000: S 0 0 4\n");
        Check("every repeat is counted", connection.GetRetransmissionCount(), 3);
        Check("the connection is still connecting", connection.GetState(), services::ConnectionState::CONNECTING);
        Check("20 s after the first SYN nothing more is sent", ListSendTimes(&rig, &connection, Milliseconds(20000)), "");
        Check("and the connection has timed out", connection.GetState(), services::ConnectionState::TIMED_OUT);
    }
    {
        // A segment that is never acknowledged: five sends, then the connection is given up with a reset.
        Rig rig;
        rig.server.ignoredDataSegments = 100;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.RunServices();
        rig.Deliver(&connection);
        Check("an unacknowledged segment is sent five times and then the connection is reset", ListSendTimes(&rig, &connection, Milliseconds(30000)),
              "1000: PA 1 1 18\n3000: PA 1 1 18\n7000: PA 1 1 18\n15000: PA 1 1 18\n23000: RA 19 1 0\n");
        Check("the connection has timed out", connection.GetState(), services::ConnectionState::TIMED_OUT);
    }
    {
        Rig rig;
        rig.server.ignoredSynchronizes = 1;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), ONE_BYTE, {}, rig.now);
        static_cast<void>(ListSendTimes(&rig, &connection, Milliseconds(3500)));
        Check("a repeated SYN that is answered opens the connection", connection.GetState(), services::ConnectionState::OPEN);
        Check("and the stream is sent once", rig.server.requests.size() == 0 && rig.link.sent.size() == 3);
    }
    {
        // The handshake's round trip is within a frame, so the time-out is at its lower bound.
        Rig rig;
        rig.server.ignoredDataSegments = 2;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.RunServices();
        rig.Deliver(&connection);
        Check("a lost data segment is repeated after 1 s and then 2 s", ListSendTimes(&rig, &connection, Milliseconds(3500)),
              "1000: PA 1 1 18\n3000: PA 1 1 18\n3100: A 19 " + std::to_string(rig.reply.size() + 2) + " 0\n");
        Check("the repeat that arrives is answered", Text(rig.stream), Text(rig.reply));
    }
    {
        // A SYN answered after 400 ms is a sample of two ticks: the base becomes three times that, 1.2 s.
        Rig rig;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.now += Milliseconds(400);
        rig.server.ignoredDataSegments = 100;
        rig.RunServices();
        rig.Deliver(&connection);
        Check("after a round trip of two ticks the segment's repeats start 1.2 s apart and double",
              ListSendTimes(&rig, &connection, Milliseconds(9000)), "1200: PA 1 1 18\n3600: PA 1 1 18\n8400: PA 1 1 18\n");
    }
    {
        // The service's reply is lost in part; what the console acknowledges makes the service send the rest again.
        Rig rig;
        rig.reply = simulated::MakeReply(200, MakeRun(3000, 7));
        rig.server.lostReplySegment = 2;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.Settle(&connection);
        Check("a reply with a lost segment arrives whole and in order", Dump(rig.stream), Dump(rig.reply));
        Check("the segment after the gap was answered at once with the acknowledgement of what had come",
              rig.link.sent[2].content.tcp.acknowledgementNumber == SERVICE_SEQUENCE_NUMBER + 1304 && rig.link.sent[2].content.data.empty());
    }
    {
        Rig rig;
        rig.reply = simulated::MakeReply(200, MakeRun(3000, 7));
        rig.server.reverseReplySegments = true;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.Settle(&connection);
        Check("a reply whose segments arrive last first, and then again, arrives whole and once", Dump(rig.stream), Dump(rig.reply));
        Check("with its FIN", connection.IsPeerClosed());
    }
    {
        // The FIN is lost: it goes again like data.
        Rig rig;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.Settle(&connection);
        connection.Close(rig.now);
        rig.link.toServices.clear();
        Check("a lost FIN is repeated", ListSendTimes(&rig, &connection, Milliseconds(1500)), "1000: FA 19 " + std::to_string(rig.reply.size() + 2) + " 0\n");
        Check("and the connection closes", connection.GetState(), services::ConnectionState::CLOSED);
    }
}

// The ways a connection ends other than in order.
void TestConnectionEnds()
{
    {
        Rig rig;
        rig.server.refuseConnections = true;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), ONE_BYTE, {}, rig.now);
        rig.Settle(&connection);
        Check("a reset in answer to the SYN refuses the connection", connection.GetState(), services::ConnectionState::REFUSED);
        rig.now += Milliseconds(10000);
        connection.Update(rig.now);
        Check("which sends nothing more", rig.link.sent.size(), 1);
    }
    {
        Rig rig;
        rig.server.resetAfterRequest = true;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.Settle(&connection);
        Check("a reset on the open connection ends it", connection.GetState(), services::ConnectionState::RESET);
    }
    {
        Rig rig;
        rig.server.answer = nullptr;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), ONE_BYTE, {}, rig.now);
        rig.Settle(&connection);
        gateway::PacketContent reset;
        reset.transport = gateway::Transport::TCP;
        reset.sourcePort = SERVICE_PORT;
        reset.destinationPort = LOCAL_PORT;
        reset.tcp.sequenceNumber = SERVICE_SEQUENCE_NUMBER + 5;
        reset.tcp.dataOffset = services::TCP_OFFSET_PLAIN;
        reset.tcp.flags = services::TCP_FLAG_RST;
        std::span<const std::byte> received;
        connection.HandleSegment(reset, rig.now, &received);
        Check("a reset at another sequence number is ignored", connection.GetState(), services::ConnectionState::OPEN);
        gateway::PacketContent other = reset;
        other.sourcePort = SERVICE_PORT + 1;
        other.tcp.sequenceNumber = SERVICE_SEQUENCE_NUMBER;
        Check("a segment from another port is not the connection's", !connection.IsOwnSegment(other));
        connection.HandleSegment(other, rig.now, &received);
        Check("and changes nothing", connection.GetState(), services::ConnectionState::OPEN);
        gateway::PacketContent datagram = reset;
        datagram.transport = gateway::Transport::UDP;
        Check("a datagram between the same ports is not the connection's", !connection.IsOwnSegment(datagram));
        gateway::PacketContent shortHeader = reset;
        shortHeader.tcp.sequenceNumber = SERVICE_SEQUENCE_NUMBER;
        shortHeader.tcp.dataOffset = 0x40;
        connection.HandleSegment(shortHeader, rig.now, &received);
        Check("a segment whose header is shorter than a header is dropped", connection.GetState(), services::ConnectionState::OPEN);
        gateway::PacketContent longOptions = shortHeader;
        longOptions.tcp.dataOffset = 0xF0;
        longOptions.tcp.flags = services::TCP_FLAG_ACK;
        longOptions.tcp.acknowledgementNumber = INITIAL_SEQUENCE_NUMBER + 2;
        Bytes few = MakeRun(8, 0);
        longOptions.data = few;
        connection.HandleSegment(longOptions, rig.now, &received);
        Check("a segment whose options are longer than its data is dropped", received.empty() && rig.link.sent.size() == 2);

        connection.Abort();
        Check("aborting sends a reset", ListSegments(rig.link, 2), "RA 2 1 0\n");
        Check("and ends the connection", connection.GetState(), services::ConnectionState::ABORTED);
        rig.RunServices();
        Check("which the service sees", rig.server.resetsSeen, 1);
    }
    {
        Rig rig;
        rig.link.down = true;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), ONE_BYTE, {}, rig.now);
        Check("a connection opened without an association ends at once", connection.GetState(), services::ConnectionState::LINK_DOWN);
    }
    {
        Rig rig;
        rig.server.answer = nullptr;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), ONE_BYTE, {}, rig.now);
        rig.Settle(&connection);
        rig.link.down = true;
        connection.Close(rig.now);
        Check("an association that ends under a connection ends it", connection.GetState(), services::ConnectionState::LINK_DOWN);
    }
    {
        // The console closes first: the service's FIN in answer closes the connection.
        Rig rig;
        rig.server.closeAfterReply = false;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        rig.Settle(&connection);
        Check("a service that leaves the connection open has not closed", !connection.IsPeerClosed() && Text(rig.stream) == Text(rig.reply));
        connection.Close(rig.now);
        rig.Settle(&connection);
        Check("the console's close is answered and the connection closes", connection.GetState(), services::ConnectionState::CLOSED);
        Check("the last segment acknowledges the service's FIN", ListSegments(rig.link, rig.link.sent.size() - 1),
              "A 20 " + std::to_string(rig.reply.size() + 2) + " 0\n");
    }
    {
        // The close is asked for before the connection is open.
        Rig rig;
        services::Connection connection;
        connection.Open(&rig.link, rig.MakeSettings(), SMALL_REQUEST, {}, rig.now);
        connection.Close(rig.now);
        rig.RunServices();
        rig.Deliver(&connection);
        Check("a close asked for early follows the stream", ListSegments(rig.link, 1), "PA 1 1 18\nFA 19 1 0\n");
    }
}

// --- A call

constexpr services::CallTarget PRESENCE_TARGET = {logon::SERVICE_PRESENCE, SERVICE_PORT, presence::PRESENCE_PATH};
constexpr services::CallSettings CALL_SETTINGS = {LOCAL_PORT, INITIAL_SEQUENCE_NUMBER};

// A request and its reply: what the service gets, and what the caller gets back.
void TestCall()
{
    Rig rig;
    rig.reply = simulated::MakeReply(200, MakeRun(48, 0x80), {"X-Delay: 250", "X-DelayFlags: 1"});
    Bytes sentReply = rig.reply;
    services::Call call;
    Bytes body = MakeRun(172, 1);
    std::array<std::byte, 256> replyBuffer;
    Check("a call that was never started", call.GetResult(), services::CallResult::IDLE);
    Check("is idle", call.IsIdle());
    Check("a call starts", call.Start(&rig.link, PRESENCE_TARGET, CALL_SETTINGS, body, replyBuffer, rig.now), services::CallResult::RUNNING);
    Check("its connection advertises a window of 16 KB in whole segments", rig.link.sent[0].content.tcp.window, 16952);
    rig.Settle(&call);
    Check("the call completes", call.GetResult(), services::CallResult::COMPLETE);
    Check("the service got one request", rig.server.requests.size(), 1);
    const simulated::SeenCall &request = rig.server.requests[0];
    Check("its request line", request.requestLine, "POST /xpnfront/xpresence.srf HTTP/1.0");
    Check("three headers", request.headers.size(), 3);
    Check("the user agent", request.headers[0], "User-Agent: 1/1.00.5849");
    Check("the content type", request.headers[1], "Content-type: xon/1");
    Check("the content length", request.headers[2], "Content-Length: 172");
    Check("the body", Dump(request.body), Dump(body));
    Check("the reply's status", call.GetReplyHead().status, 200);
    Check("the reply's body", Dump(call.GetReplyBody()), Dump(MakeRun(48, 0x80)));
    Check("the reply's delay, and no flags from a value without a high bit", call.GetReplyHead().delayMilliseconds == 250 &&
                                                                                 !call.GetReplyHead().hasDelayFlags);
    Check("a reply without a code of its own gives code 0", Hex(call.GetCode(0x80004005)), "0x00000000");
    Check("the connection closed in order", call.GetConnection().GetState(), services::ConnectionState::CLOSED);
    Check("the finished call is idle", call.IsIdle());
    std::string requestBytes = std::to_string(108 + body.size());
    std::string afterRequest = std::to_string(108 + body.size() + 1);
    std::string afterReply = std::to_string(rig.reply.size() + 2);
    Check("the whole exchange: the SYN, the request, the acknowledgement of the reply and its FIN, the console's FIN", ListSegments(rig.link),
          "S 0 0 4\nPA 1 1 " + requestBytes + "\nA " + afterRequest + " " + afterReply + " 0\nFA " + afterRequest + " " + afterReply + " 0\n");

    // The same call object again, on a new port.
    services::CallSettings next = {LOCAL_PORT + 1, 0x12345678};
    rig.reply = simulated::MakeReply(200, {});
    Check("the call object starts another request", call.Start(&rig.link, PRESENCE_TARGET, next, body, replyBuffer, rig.now),
          services::CallResult::RUNNING);
    rig.Settle(&call);
    Check("which completes with an empty body", call.GetResult() == services::CallResult::COMPLETE && call.GetReplyBody().empty());
}

// One call against a service whose reply the test sets; returns how it ended after at most 40 s.
struct CallRun {
    explicit CallRun(size_t replyBytes = 256) : replyBuffer(replyBytes) {}

    services::CallResult Run()
    {
        if (call.Start(&rig.link, PRESENCE_TARGET, CALL_SETTINGS, body, replyBuffer, rig.now) != services::CallResult::RUNNING)
            return call.GetResult();
        start = rig.now;
        for (int frame = 0; frame < 400 && call.GetResult() == services::CallResult::RUNNING; frame++)
            static_cast<void>(rig.Pump(&call, FRAME));
        return call.GetResult();
    }

    Rig rig;
    services::Call call;
    Bytes body = MakeRun(60, 1);
    Bytes replyBuffer;
    Milliseconds start{0};
};

// Replies in every shape, and the calls that get none.
void TestCallReplies()
{
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(100, 3), {}, false);
        Check("a reply without a content length ends where the service closes", run.Run(), services::CallResult::COMPLETE);
        Check("and its body is what came", Dump(run.call.GetReplyBody()), Dump(MakeRun(100, 3)));
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(100, 3), {}, false);
        run.rig.server.closeAfterReply = false;
        Check("a reply without a content length on a connection that stays open never ends", run.Run(), services::CallResult::TIMED_OUT);
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(100, 3));
        run.rig.server.closeAfterReply = false;
        Check("a reply with a content length is whole without the service's close", run.Run(), services::CallResult::COMPLETE);
        Check("the console closes the connection", run.call.GetConnection().GetState(), services::ConnectionState::CLOSED);
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(100, 3));
        run.rig.server.segmentSize = 7;
        Check("a reply in segments of seven bytes", run.Run(), services::CallResult::COMPLETE);
        Check("is put together", Dump(run.call.GetReplyBody()), Dump(MakeRun(100, 3)));
    }
    {
        CallRun run(4000);
        run.rig.reply = simulated::MakeReply(200, MakeRun(4000, 9));
        run.rig.server.lostReplySegment = 3;
        Check("a reply as long as its buffer, with a lost segment", run.Run(), services::CallResult::COMPLETE);
        Check("arrives whole", Dump(run.call.GetReplyBody()), Dump(MakeRun(4000, 9)));
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(257, 3));
        Check("a body one byte longer than the buffer", run.Run(), services::CallResult::COMPLETE);
        Check("is cut at the buffer's size", run.call.IsReplyCut() && Dump(run.call.GetReplyBody()) == Dump(MakeRun(256, 3)));
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(5000, 3));
        Check("a body of several segments more than the buffer", run.Run(), services::CallResult::COMPLETE);
        Check("is cut as well, and the call does not wait for the rest", run.call.IsReplyCut() && run.call.GetReplyBody().size() == 256 &&
                                                                             (run.rig.now - run.start).count() < 1000);
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(257, 3), {}, false);
        Check("a body without a length that outgrows the buffer", run.Run(), services::CallResult::COMPLETE);
        Check("is cut too", run.call.IsReplyCut() && Dump(run.call.GetReplyBody()) == Dump(MakeRun(256, 3)));
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(256, 3));
        Check("a body as long as the buffer is not cut", run.Run() == services::CallResult::COMPLETE && !run.call.IsReplyCut());
    }
    {
        CallRun run;
        Bytes reply = simulated::MakeReply(200, MakeRun(20, 3));
        Bytes trailing = MakeRun(30, 0x40);
        reply.insert(reply.end(), trailing.begin(), trailing.end());
        run.rig.reply = reply;
        Check("bytes after the content length", run.Run(), services::CallResult::COMPLETE);
        Check("are not part of the body", Dump(run.call.GetReplyBody()), Dump(MakeRun(20, 3)));
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(20, 3), {"X-Padding: " + std::string(1100, 'p')});
        Check("a head longer than 1024 bytes", run.Run(), services::CallResult::REPLY_TOO_LARGE);
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(200, MakeRun(200, 3), {"X-Padding: " + std::string(900, 'p')});
        Check("a head just short of 1024 bytes with the body's start behind it", run.Run(), services::CallResult::COMPLETE);
        Check("gives the whole body", Dump(run.call.GetReplyBody()), Dump(MakeRun(200, 3)));
    }
    {
        CallRun run;
        run.rig.reply = ToBytes("220 hello\r\n\r\n");
        Check("a reply that is not HTTP", run.Run(), services::CallResult::MALFORMED_REPLY);
        Check("gives the caller's failure code", Hex(run.call.GetCode(0x80004005)), "0x80004005");
    }
    {
        CallRun run;
        Bytes reply = simulated::MakeReply(200, MakeRun(100, 3));
        reply.resize(reply.size() - 40);
        run.rig.reply = reply;
        Check("a reply cut short of its content length", run.Run(), services::CallResult::CONNECTION_CLOSED);
    }
    {
        CallRun run;
        run.rig.reply = ToBytes("HTTP/1.0 200 OK\r\nContent-Le");
        Check("a reply cut short inside its head", run.Run(), services::CallResult::CONNECTION_CLOSED);
    }
    {
        CallRun run;
        run.rig.server.closeWithoutReply = true;
        Check("a connection closed without a reply", run.Run(), services::CallResult::CONNECTION_CLOSED);
    }
    {
        CallRun run;
        run.rig.server.resetAfterRequest = true;
        Check("a connection reset after the request", run.Run(), services::CallResult::CONNECTION_RESET);
    }
    {
        CallRun run;
        run.rig.server.refuseConnections = true;
        Check("a refused connection", run.Run(), services::CallResult::CONNECTION_REFUSED);
        Check("is idle at once", run.call.IsIdle());
    }
    {
        CallRun run;
        run.rig.link.down = true;
        Check("a call without an association", run.Run(), services::CallResult::LINK_DOWN);
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(500, {});
        Check("a reply with status 500", run.Run(), services::CallResult::COMPLETE);
        Check("has the code of a server error", Hex(run.call.GetCode(0)), "0x8007042A");
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(500, {}, {"X-Err: 80150011"});
        Check("a reply with status 500 and a code of its own", run.Run(), services::CallResult::COMPLETE);
        Check("has that code", Hex(run.call.GetCode(0)), "0x80150011");
    }
    {
        CallRun run;
        run.rig.reply = simulated::MakeReply(399, {});
        Check("a reply with status 399", run.Run(), services::CallResult::COMPLETE);
        Check("has code 0", Hex(run.call.GetCode(1)), "0x00000000");
    }
    {
        CallRun run;
        Check("a path that cannot be sent",
              run.call.Start(&run.rig.link, {1, SERVICE_PORT, "/a b"}, CALL_SETTINGS, run.body, run.replyBuffer, run.rig.now),
              services::CallResult::INVALID_REQUEST);
        Check("sends nothing", run.rig.link.sent.empty());
    }
}

// A call ends 30 s after its start, whatever the service did not do.
void TestCallTimeouts()
{
    {
        CallRun run;
        run.rig.server.silent = true;
        Check("a call to a silent service", run.Run(), services::CallResult::CONNECTION_TIMED_OUT);
        Check("ends 20 s after its first SYN", (run.rig.now - run.start).count(), 20100);
        Check("with the code of a connection that timed out", Hex(run.call.GetCode(0x80004005)), "0x8007274C");
        Check("after four SYNs", run.rig.link.sent.size(), 4);
        Check("and is idle", run.call.IsIdle());
    }
    {
        CallRun run;
        run.rig.server.answer = nullptr;
        run.rig.server.closeAfterReply = false;
        Check("a call whose request is taken and never answered", run.Run(), services::CallResult::TIMED_OUT);
        Check("ends after 30 s with the time-out's code", std::to_string((run.rig.now - run.start).count()) + " " + Hex(run.call.GetCode(0)),
              "30100 0x800705B4");
        run.rig.RunServices();
        Check("resets its connection", run.rig.server.resetsSeen, 1);
    }
    {
        CallRun run;
        run.rig.server.ignoredSynchronizes = 2;
        Check("a call whose first two SYNs are lost", run.Run(), services::CallResult::COMPLETE);
        Check("completes after 9 s", (run.rig.now - run.start).count(), 9100);
    }
    {
        // The reply came, the service never acknowledges the console's FIN: the connection is reset after 5 s.
        CallRun run;
        run.rig.server.closeAfterReply = false;
        run.rig.server.ignoreCloses = true;
        Check("a call completes", run.Run(), services::CallResult::COMPLETE);
        static_cast<void>(run.rig.Pump(&run.call, Milliseconds(4800)));
        Check("its connection is still closing", run.call.GetConnection().GetState(), services::ConnectionState::CLOSING);
        static_cast<void>(run.rig.Pump(&run.call, Milliseconds(400)));
        Check("and is reset 5 s after the reply", run.call.GetConnection().GetState(), services::ConnectionState::ABORTED);
        Check("the call's result stays", run.call.GetResult(), services::CallResult::COMPLETE);
    }
    {
        CallRun run;
        run.rig.server.silent = true;
        static_cast<void>(run.call.Start(&run.rig.link, PRESENCE_TARGET, CALL_SETTINGS, run.body, run.replyBuffer, run.rig.now));
        run.call.Cancel();
        Check("a cancelled call", run.call.GetResult(), services::CallResult::CANCELLED);
        Check("is idle", run.call.IsIdle());
    }
}

std::string DescribeDecision(const services::ThrottleDecision &decision)
{
    static constexpr const char *NAMES[] = {"start", "wait", "wait and cancel", "fail"};
    return std::string(NAMES[static_cast<size_t>(decision.admission)]) + " " + std::to_string(decision.wait.count());
}

services::ReplyHead MakeThrottleReply(bool hasDelay, uint32_t delay, bool hasFlags, uint32_t flags)
{
    services::ReplyHead head;
    head.hasDelay = hasDelay;
    head.delayMilliseconds = delay;
    head.hasDelayFlags = hasFlags;
    head.delayFlags = flags;
    return head;
}

// The delay a service sets between requests of one kind, and what each flag does to a request inside it.
void TestThrottle()
{
    {
        services::Throttle throttle(services::THROTTLE_FLAG_DELAY);
        Check("a kind's first request starts", DescribeDecision(throttle.Admit(Milliseconds(5000))), "start 0");
        Check("without a delay the next one starts too", DescribeDecision(throttle.Admit(Milliseconds(5000))), "start 0");
        throttle.TakeReply(MakeThrottleReply(true, 300, false, 0));
        Check("a reply sets the delay and leaves the flags", throttle.GetDelay().count() == 300 && throttle.GetFlags() == services::THROTTLE_FLAG_DELAY);
        Check("a request inside the delay waits for what is left of it", DescribeDecision(throttle.Admit(Milliseconds(5100))), "wait 200");
        Check("the one after it waits for the delay after that one's start", DescribeDecision(throttle.Admit(Milliseconds(5200))), "wait 400");
        Check("a request after the delay starts", DescribeDecision(throttle.Admit(Milliseconds(6000))), "start 0");
        throttle.TakeReply(MakeThrottleReply(false, 0, true, 0x20));
        Check("a reply sets the flags and leaves the delay", throttle.GetFlags() == 0x20 && throttle.GetDelay().count() == 300);
        Check("without a flag that acts a request inside the delay starts", DescribeDecision(throttle.Admit(Milliseconds(6100))), "start 0");
    }
    {
        // FAIL alone: the request that failed is not the kind's latest.
        services::Throttle throttle(services::THROTTLE_FLAG_FAIL);
        throttle.TakeReply(MakeThrottleReply(true, 1000, false, 0));
        Check("the first request starts", DescribeDecision(throttle.Admit(Milliseconds(0))), "start 0");
        Check("with the fail flag a request inside the delay fails", DescribeDecision(throttle.Admit(Milliseconds(400))), "fail 600");
        Check("and does not count as the kind's latest", DescribeDecision(throttle.Admit(Milliseconds(1000))), "start 0");
    }
    {
        // FAIL with DELAY: it is, with what was left of the delay as its wait.
        services::Throttle throttle(services::THROTTLE_FLAG_FAIL | services::THROTTLE_FLAG_DELAY);
        throttle.TakeReply(MakeThrottleReply(true, 1000, false, 0));
        Check("the first request starts", DescribeDecision(throttle.Admit(Milliseconds(0))), "start 0");
        Check("with fail and delay a request inside the delay fails", DescribeDecision(throttle.Admit(Milliseconds(400))), "fail 600");
        Check("and the next counts from it", DescribeDecision(throttle.Admit(Milliseconds(1500))), "fail 500");
    }
    {
        services::Throttle throttle(services::THROTTLE_FLAG_CANCEL_PREVIOUS | services::THROTTLE_FLAG_DELAY);
        throttle.TakeReply(MakeThrottleReply(true, 1000, false, 0));
        Check("the first request starts", DescribeDecision(throttle.Admit(Milliseconds(0))), "start 0");
        Check("with the cancel flag a request inside the delay waits and the one before it is cancelled",
              DescribeDecision(throttle.Admit(Milliseconds(400))), "wait and cancel 600");
    }
    {
        // Without DELAY the wait of the request before does not count.
        services::Throttle throttle(services::THROTTLE_FLAG_CANCEL_PREVIOUS);
        throttle.TakeReply(MakeThrottleReply(true, 1000, false, 0));
        static_cast<void>(throttle.Admit(Milliseconds(0)));
        Check("a request inside the delay waits", DescribeDecision(throttle.Admit(Milliseconds(400))), "wait and cancel 600");
        Check("the next counts from when that one was asked for", DescribeDecision(throttle.Admit(Milliseconds(900))), "wait and cancel 500");
    }
}

// --- The presence service's messages

constexpr std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> IDENTIFICATION = {
    std::byte{0xA0}, std::byte{0xA1}, std::byte{0xA2}, std::byte{0xA3}, std::byte{0xA4}, std::byte{0xA5}, std::byte{0xA6},
    std::byte{0xA7}, std::byte{0xA8}, std::byte{0xA9}, std::byte{0xAA}, std::byte{0xAB}, std::byte{0xAC}, std::byte{0xAD},
    std::byte{0xAE}, std::byte{0xAF}, std::byte{0xB0}, std::byte{0xB1}, std::byte{0xB2}, std::byte{0xB3}};

presence::Friend MakeFriend(uint64_t userId, std::string_view gamertag, presence::FriendStatus status)
{
    presence::Friend entry;
    entry.userId = userId;
    entry.status = status;
    std::memcpy(entry.gamertag.data(), gamertag.data(), gamertag.size());
    return entry;
}

// The header, the console address and one user's alive message, byte for byte.
void TestAliveMessage()
{
    presence::MessageHeader header;
    header.type = 0x401;
    header.bodyBytes = 0x12345678;
    header.requestNumber = 0xA1B2C3D4;
    header.identification = IDENTIFICATION;
    std::array<std::byte, presence::MESSAGE_HEADER_BYTES> headerBytes;
    presence::WriteMessageHeader(header, headerBytes);
    Check("a message header", Dump(headerBytes), "01040000" "78563412" "d4c3b2a1" "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3");
    presence::MessageHeader read;
    Check("is read back", presence::ReadMessageHeader(headerBytes, &read) && read.type == 0x401 && read.bodyBytes == 0x12345678 &&
                              read.requestNumber == 0xA1B2C3D4 && read.identification == IDENTIFICATION);
    Check("31 bytes are no header", !presence::ReadMessageHeader(std::span(headerBytes).first(31), &read));

    gateway::ConsoleDescription console;
    console.identification = IDENTIFICATION;
    console.publicAddress = {std::byte{203}, std::byte{0}, std::byte{113}, std::byte{9}};
    console.publicPort = 0x9CBB;
    presence::ConsoleAddress address = presence::MakeConsoleAddress({std::byte{192}, std::byte{168}, std::byte{1}, std::byte{50}}, console,
                                                                    {std::byte{0x00}, std::byte{0x50}, std::byte{0xF2}, std::byte{0x12},
                                                                     std::byte{0x34}, std::byte{0x56}});
    Check("a console address: own address, public address and port in network order, Ethernet address, identification", Dump(address),
          "c0a80132" "cb007109" "9cbb" "0050f2123456" "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3");

    presence::AliveUser user;
    user.userId = 0x0009000012345678;
    user.gamertag = "Second";
    user.consoleAddress = address;
    user.sessionId = MakeArray<8>(0x11);
    user.sessionKey = MakeArray<16>(0x21);
    user.friendsVersion = 0x00000102;
    user.muteVersion = 0x00000304;
    user.titleId = 0x4D530064;
    std::array<std::byte, presence::MAXIMUM_ALIVE_MESSAGE_BYTES> message;
    size_t size = 0;
    Check("an alive message is built", presence::BuildAliveMessage(7, IDENTIFICATION, user, message, &size));
    Check("as long as its fixed part and the gamertag with its NUL", size, 0x98 + 7);
    // The header (type, bytes after it, number, identification); the user's id and the gamertag's length with its NUL;
    // the console address; the session's id and key; the two list versions, eight zero bytes and the title's id; thirty
    // zero bytes; the gamertag.
    Check("the alive message", Dump(std::span(message).first(size)),
          std::string("01040000" "7f000000" "07000000" "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3") + "7856341200000900" "0700" +
              "c0a80132cb0071099cbb0050f2123456a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3" + "1112131415161718" "2122232425262728292a2b2c2d2e2f30" +
              "02010000" "04030000" "0000000000000000" "6400534d" + std::string(60, '0') + "5365636f6e6400");
    user.gamertag = "SixteenCharsLong";
    Check("a gamertag of sixteen characters", presence::BuildAliveMessage(0, IDENTIFICATION, user, message, &size) && size == 0x98 + 17);
    Check("an output one byte short is refused", !presence::BuildAliveMessage(0, IDENTIFICATION, user, std::span(message).first(0x98 + 16), &size));
    user.gamertag = "SeventeenCharLong";
    Check("a gamertag of seventeen characters is refused", !presence::BuildAliveMessage(0, IDENTIFICATION, user, message, &size) && size == 0);
    user.gamertag = "";
    Check("an empty gamertag is refused", !presence::BuildAliveMessage(0, IDENTIFICATION, user, message, &size));
}

// Reads every record of a reply and lists them, or names the step that refused it.
std::string ListReply(std::span<const std::byte> reply, std::span<const presence::AliveRequestRecord> requests)
{
    std::string list;
    presence::AliveReplyReader reader(reply, requests);
    presence::AliveReplyRecord record;
    for (;;) {
        presence::ReplyStep step = reader.ReadNext(&record);
        if (step == presence::ReplyStep::END)
            return list + "end";
        if (step == presence::ReplyStep::OVERFLOWED)
            return list + "overflow";
        if (step == presence::ReplyStep::MALFORMED)
            return list + "malformed";
        list += "request " + std::to_string(record.requestIndex) + " code " + Hex(record.code) + " friends v" + std::to_string(record.friendsVersion) +
                " x" + std::to_string(record.friendCount) + (record.hasFriends ? ":" : " (current)");
        std::span<const std::byte> entries = record.friendEntries;
        while (!entries.empty()) {
            presence::Friend entry;
            presence::ReadFriendEntry(&entries, &entry);
            list += " " + std::string(entry.gamertag.data()) + "/" + std::to_string(static_cast<int>(entry.status));
        }
        list += " muted v" + std::to_string(record.muteVersion) + " x" + std::to_string(record.mutedUserCount) + (record.hasMutedUsers ? ":" : " (current)");
        for (size_t index = 0; index < record.mutedUserEntries.size() / 8; index++)
            list += " " + std::to_string(presence::ReadMutedUser(record.mutedUserEntries, index));
        list += "\n";
    }
}

// The reply's records: as many as the request had messages, matched to them by number, with lists only for versions
// that differ; what each fault gives, and what is skipped.
void TestAliveReply()
{
    simulated::ServiceUser first;
    first.friendsVersion = 5;
    first.friends = {MakeFriend(0x0009000000000101, "Alpha", presence::FriendStatus::FRIEND),
                     MakeFriend(0x0009000000000102, "SixteenCharsLong", presence::FriendStatus::REQUEST_SENT),
                     MakeFriend(0x0009000000000103, "C", presence::FriendStatus::REQUEST_RECEIVED)};
    first.muteVersion = 2;
    first.mutedUsers = {77, 78};
    simulated::ServiceUser second;
    second.code = 0x001512F0;
    second.friendsVersion = 9;
    second.muteVersion = 4;
    std::array<presence::AliveRequestRecord, 2> requests = {presence::AliveRequestRecord{10, 0, 0}, presence::AliveRequestRecord{11, 9, 4}};
    std::array<presence::AliveRequestRecord, 1> firstAlone = {requests[0]};
    std::array<presence::AliveRequestRecord, 1> secondAlone = {requests[1]};
    std::string currentAlone = "request 0 code 0x001512F0 friends v9 x0 (current) muted v4 x0 (current)\n";

    Bytes firstRecord = simulated::PresenceService::MakeRecord(10, first, true, true);
    Bytes secondRecord = simulated::PresenceService::MakeRecord(11, second, false, false);
    Check("a record with both lists, byte for byte", Dump(std::span(firstRecord).subspan(32)),
          "00000000" "05000000" "0300" "02000000" "0200"
          "0101000000000900" "0500" "00" "416c706861"
          "0201000000000900" "1000" "01" "5369787465656e43686172734c6f6e67"
          "0301000000000900" "0100" "02" "43"
          "4d00000000000000" "4e00000000000000");
    Bytes reply = firstRecord;
    reply.insert(reply.end(), secondRecord.begin(), secondRecord.end());
    std::string both = "request 0 code 0x00000000 friends v5 x3: Alpha/0 SixteenCharsLong/1 C/2 muted v2 x2: 77 78\n";
    std::string current = "request 1 code 0x001512F0 friends v9 x0 (current) muted v4 x0 (current)\n";
    Check("two records in the request's order", ListReply(reply, requests), both + current + "end");
    Bytes reversed = secondRecord;
    reversed.insert(reversed.end(), firstRecord.begin(), firstRecord.end());
    Check("and in the other order", ListReply(reversed, requests), current + both + "end");
    Bytes typed = reply;
    WriteLittleEndian<uint32_t>(typed, 0, 0xDEADBEEF);
    Check("a record's type is not looked at", ListReply(typed, requests), both + current + "end");

    // As many records as messages: fewer is a fault, more is skipped.
    Check("an empty reply lacks the first record", ListReply({}, requests), "overflow");
    Check("a reply that lacks the second record", ListReply(firstRecord, requests), both + "overflow");
    Bytes trailing = reply;
    trailing.resize(trailing.size() + 50, std::byte{0x55});
    Check("bytes after the last record are skipped", ListReply(trailing, requests), both + current + "end");
    Bytes twice = secondRecord;
    twice.insert(twice.end(), secondRecord.begin(), secondRecord.end());
    Check("one user's record twice in place of the other's is taken", ListReply(twice, requests), current + current + "end");

    // A list whose version is the request's: its count is not read and no entries are taken.
    simulated::ServiceUser counted = second;
    counted.friends = first.friends;
    counted.mutedUsers = first.mutedUsers;
    Check("a current list's count is not read", ListReply(simulated::PresenceService::MakeRecord(11, counted, false, false), secondAlone),
          currentAlone + "end");
    Bytes wildCounts = secondRecord;
    WriteLittleEndian<uint16_t>(wildCounts, 0x28, 60000);
    WriteLittleEndian<uint16_t>(wildCounts, 0x2E, 60000);
    Check("whatever it is", ListReply(wildCounts, secondAlone), currentAlone + "end");

    // What follows the entries: skipped unless the mute list was read.
    Bytes padded = secondRecord;
    padded.resize(padded.size() + 14, std::byte{0});
    WriteLittleEndian<uint32_t>(padded, 4, 30);
    Check("both lists current: 14 bytes after the fixed fields are skipped", ListReply(padded, secondAlone), currentAlone + "end");
    std::array<presence::AliveRequestRecord, 1> muteCurrent = {presence::AliveRequestRecord{11, 0, 2}};
    Bytes friendsOnly = simulated::PresenceService::MakeRecord(11, first, true, false);
    std::string friendsLine = "request 0 code 0x00000000 friends v5 x3: Alpha/0 SixteenCharsLong/1 C/2 muted v2 x0 (current)\n";
    Check("the friends list alone", ListReply(friendsOnly, muteCurrent), friendsLine + "end");
    Bytes friendsPadded = friendsOnly;
    friendsPadded.resize(friendsPadded.size() + 14, std::byte{0});
    WriteLittleEndian<uint32_t>(friendsPadded, 4, static_cast<uint32_t>(friendsPadded.size() - 32));
    Check("the friends list alone: bytes after its entries are skipped", ListReply(friendsPadded, muteCurrent), friendsLine + "end");
    std::array<presence::AliveRequestRecord, 1> friendsCurrent = {presence::AliveRequestRecord{10, 5, 0}};
    Bytes muteOnly = simulated::PresenceService::MakeRecord(10, first, false, true);
    Check("the mute list alone", ListReply(muteOnly, friendsCurrent),
          "request 0 code 0x00000000 friends v5 x0 (current) muted v2 x2: 77 78\nend");
    Bytes mutePadded = muteOnly;
    mutePadded.resize(mutePadded.size() + 14, std::byte{0});
    WriteLittleEndian<uint32_t>(mutePadded, 4, static_cast<uint32_t>(mutePadded.size() - 32));
    Check("the mute list alone: bytes after its entries are a fault", ListReply(mutePadded, friendsCurrent), "overflow");
    Bytes bothPadded = firstRecord;
    bothPadded.resize(bothPadded.size() + 1, std::byte{0});
    WriteLittleEndian<uint32_t>(bothPadded, 4, static_cast<uint32_t>(bothPadded.size() - 32));
    Check("both lists: one byte after the entries is a fault", ListReply(bothPadded, firstAlone), "overflow");
    // The record a service sent for a user without friends, read by a console whose mute version is not the reply's.
    std::array<presence::AliveRequestRecord, 1> muteStale = {presence::AliveRequestRecord{11, 9, 7}};
    Check("14 bytes after an empty mute list are a fault", ListReply(padded, muteStale), "overflow");

    // The faults.
    Check("a reply of 31 bytes", ListReply(std::span(firstRecord).first(31), firstAlone), "overflow");
    Check("a record cut one byte short", ListReply(std::span(firstRecord).first(firstRecord.size() - 1), firstAlone), "overflow");
    Bytes unknown = firstRecord;
    WriteLittleEndian<uint32_t>(unknown, 8, 12);
    Check("a record that answers no request", ListReply(unknown, firstAlone), "overflow");
    Bytes zero = firstRecord;
    WriteLittleEndian<uint32_t>(zero, 8, 0);
    Check("a record that echoes number 0", ListReply(zero, firstAlone), "overflow");
    Bytes shortBody = secondRecord;
    shortBody.resize(32 + 15);
    WriteLittleEndian<uint32_t>(shortBody, 4, 15);
    Check("a record with 15 bytes after its header", ListReply(shortBody, secondAlone), "overflow");
    Bytes manyFriends = firstRecord;
    WriteLittleEndian<uint16_t>(manyFriends, 0x28, 101);
    Check("101 friends", ListReply(manyFriends, firstAlone), "overflow");
    Bytes manyMuted = firstRecord;
    WriteLittleEndian<uint16_t>(manyMuted, 0x2E, 251);
    Check("251 muted users", ListReply(manyMuted, firstAlone), "overflow");
    Bytes badStatus = firstRecord;
    badStatus[0x30 + 10] = std::byte{3};
    Check("a friend with status 3 is the one internal error", ListReply(badStatus, firstAlone), "malformed");
    Bytes longGamertag = firstRecord;
    WriteLittleEndian<uint16_t>(longGamertag, 0x30 + 8, 17);
    Check("a gamertag of 17 bytes", ListReply(longGamertag, firstAlone), "overflow");
    Bytes noId = firstRecord;
    WriteLittleEndian<uint64_t>(noId, 0x30, 0);
    Check("a friend without an id", ListReply(noId, firstAlone), "malformed");
    Bytes noName = simulated::PresenceService::MakeRecord(10, first, true, true);
    noName[0x30 + 11] = std::byte{0};
    Check("a friend whose gamertag starts with a NUL", ListReply(noName, firstAlone), "malformed");
    simulated::ServiceUser unnamed = first;
    unnamed.friends = {MakeFriend(0x0009000000000101, "", presence::FriendStatus::FRIEND)};
    Check("a friend with an empty gamertag", ListReply(simulated::PresenceService::MakeRecord(10, unnamed, true, true), firstAlone), "malformed");
    Bytes reserved = firstRecord;
    WriteLittleEndian<uint32_t>(reserved, 0x24, 0xFFFFFFFE);
    Check("entries under a version that stands for no list", ListReply(reserved, firstAlone), "malformed");
    simulated::ServiceUser empty;
    empty.friendsVersion = 0xFFFFFFFF;
    Check("such a version without entries is taken", ListReply(simulated::PresenceService::MakeRecord(10, empty, true, false), firstAlone),
          "request 0 code 0x00000000 friends v4294967295 x0: muted v0 x0 (current)\nend");
    simulated::ServiceUser twins = first;
    twins.friends = {first.friends[0], first.friends[0]};
    Check("the same friend twice is taken", ListReply(simulated::PresenceService::MakeRecord(10, twins, true, true), firstAlone),
          "request 0 code 0x00000000 friends v5 x2: Alpha/0 Alpha/0 muted v2 x2: 77 78\nend");
    Bytes fewerFriends = firstRecord;
    WriteLittleEndian<uint16_t>(fewerFriends, 0x28, 2);
    Check("a friends count below the entries sent, before a mute list", ListReply(fewerFriends, firstAlone), "overflow");
    Bytes moreFriends = friendsOnly;
    WriteLittleEndian<uint16_t>(moreFriends, 0x28, 4);
    Check("a friends list that runs past the record", ListReply(moreFriends, muteCurrent), "overflow");
    Bytes moreMuted = firstRecord;
    WriteLittleEndian<uint16_t>(moreMuted, 0x2E, 3);
    Check("a mute list that runs past the record", ListReply(moreMuted, firstAlone), "overflow");

    simulated::ServiceUser full;
    full.friendsVersion = 1;
    full.muteVersion = 1;
    for (uint64_t index = 0; index < 100; index++)
        full.friends.push_back(MakeFriend(1000 + index, "SixteenCharsLong", presence::FriendStatus::FRIEND));
    for (uint64_t index = 0; index < 250; index++)
        full.mutedUsers.push_back(5000 + index);
    Bytes fullRecord = simulated::PresenceService::MakeRecord(10, full, true, true);
    Check("a record with 100 friends and 250 muted users is as long as a user's share of the reply buffer",
          fullRecord.size() + 256 == presence::GetAliveReplyBytes(1));
    presence::AliveReplyReader reader(fullRecord, firstAlone);
    presence::AliveReplyRecord record;
    Check("and is read", reader.ReadNext(&record) == presence::ReplyStep::RECORD && record.friendCount == 100 && record.mutedUserCount == 250 &&
                             presence::ReadMutedUser(record.mutedUserEntries, 249) == 5249);
}

gateway::Notification MakeNotification(uint8_t index, uint32_t version, std::initializer_list<uint32_t> words, bool flag = false)
{
    gateway::Notification notification;
    notification.index = index;
    notification.version = version;
    notification.flag = flag;
    notification.wordCount = static_cast<uint8_t>(words.size());
    std::copy(words.begin(), words.end(), notification.words.begin());
    return notification;
}

// The state flags as they travel, and the console's store of the gateway's notifications.
void TestStateAndNotifications()
{
    Check("flags with ONLINE travel as they are", Hex(presence::MakeStateFlags(0x1B, 0)), "0x0000001B");
    Check("flags without ONLINE gain it and the bit beside it", Hex(presence::MakeStateFlags(0x12, 0)), "0x00000017");
    Check("the guests are counted in bits 5 and 6", Hex(presence::MakeStateFlags(0x01, 3)), "0x00000061");
    Check("whatever the title put there", Hex(presence::MakeStateFlags(0x61, 1)), "0x00000021");

    presence::NotificationSet set;
    gateway::Notification read;
    Check("an empty store: no queue holds anything, no invite", set.GetQueueFlags() == 0 && !set.HasInvite() && !set.TakeNewInvite() &&
                                                                    !set.Get(presence::NOTIFICATION_QUEUES, 1, &read));
    Check("a notification with version 0 is never taken", !set.Take(MakeNotification(0, 0, {0xFF})) && set.GetQueueFlags() == 0);
    Check("the first with a version is", set.Take(MakeNotification(0, 3, {presence::QUEUE_FRIEND_REQUESTS | presence::QUEUE_INVITES})));
    Check("the queue word", Hex(set.GetQueueFlags()), "0x00000009");
    Check("the same version again is not taken", !set.Take(MakeNotification(0, 3, {0})) && set.GetQueueFlags() == 9);
    Check("nor an older one", !set.Take(MakeNotification(0, 2, {0})));
    Check("a newer one replaces it", set.Take(MakeNotification(0, 4, {0})) && set.GetQueueFlags() == 0);
    Check("it reads back with its version", set.Get(presence::NOTIFICATION_QUEUES, 1, &read) && read.version == 4 && read.wordCount == 1);
    Check("but not as a notification of another size", !set.Get(presence::NOTIFICATION_QUEUES, 0, &read));

    Check("an invite notification", set.Take(MakeNotification(presence::NOTIFICATION_INVITE, 1, {}, true)) && set.HasInvite());
    Check("is new once", set.TakeNewInvite() && !set.TakeNewInvite() && set.GetInviteCount() == 1);
    Check("a higher counter without the flag", set.Take(MakeNotification(presence::NOTIFICATION_INVITE, 2, {})) && !set.HasInvite() &&
                                                   set.TakeNewInvite());

    // The store is 15 words: a notification's extra words lie in the words after its index.
    Check("index 11 with three extra words fits", set.Take(MakeNotification(11, 1, {1, 2, 3})));
    Check("index 12 with three does not", !set.Take(MakeNotification(12, 1, {1, 2, 3})));
    Check("index 14 without extra words fits", set.Take(MakeNotification(14, 1, {})) && set.Get(14, 0, &read));
    Check("index 15 and index 31 do not", !set.Take(MakeNotification(15, 1, {})) && !set.Take(MakeNotification(31, 1, {})) && !set.Get(31, 0, &read));
    // The version compared is that of the word now at the index, whatever put it there: here the queue word's extra
    // word (index 1), which holds 0x00000900.
    Check("the queue word is set to 0x900", set.Take(MakeNotification(0, 5, {0x00000900})));
    Check("a notification of index 1 needs a version above the 9 that word reads as", !set.Take(MakeNotification(1, 9, {})) &&
                                                                                          set.Take(MakeNotification(1, 10, {})));
    Check("and then the queue word no longer reads as it was", Hex(set.GetQueueFlags()) != "0x00000900");
}

// --- The client over a sign-in

// The signed-in console of the suite with the presence service behind its gateway.
struct Online : SignedInConsole {
    Online()
    {
        server.answer = [this](const simulated::SeenCall &request) {
            return service.Answer(request);
        };
        simulated::ServiceUser &firstUser = service.users[first.userId];
        firstUser.friendsVersion = 5;
        firstUser.friends = {MakeFriend(0x0009000000000101, "Alpha", presence::FriendStatus::FRIEND),
                             MakeFriend(0x0009000000000102, "Beta Tester", presence::FriendStatus::REQUEST_RECEIVED)};
        firstUser.muteVersion = 2;
        firstUser.mutedUsers = {0x0009000000000201};
        simulated::ServiceUser &secondUser = service.users[second.userId];
        secondUser.code = presence::CODE_USER_HAS_MESSAGE;
        secondUser.friendsVersion = 1;
        secondUser.friends = {MakeFriend(first.userId, "Player One", presence::FriendStatus::FRIEND)};
    }

    // One frame: the transport, the sign-in and the client take a step, the service answers, the time moves on.
    void Step(logon::Logon &logon, services::ServiceTransport *transport = nullptr, presence::Presence *client = nullptr)
    {
        StepFrame(logon, transport, [client](Milliseconds now) {
            if (client != nullptr)
                static_cast<void>(client->Update(now));
        });
    }

    void Run(Milliseconds duration, logon::Logon &logon, services::ServiceTransport *transport = nullptr, presence::Presence *client = nullptr)
    {
        for (Milliseconds elapsed{0}; elapsed < duration; elapsed += FRAME)
            Step(logon, transport, client);
    }

    // Starts the client and runs frames until its request has ended, 40 s at most. Returns how long that took.
    Milliseconds RunAlive(logon::Logon &logon, services::ServiceTransport &transport, presence::Presence &client)
    {
        Milliseconds start = world.now;
        if (client.Start(world.now) != presence::Result::RUNNING)
            return Milliseconds{0};
        for (int frame = 0; frame < 400 && client.GetResult() == presence::Result::RUNNING; frame++)
            Step(logon, &transport, &client);
        return world.now - start;
    }

    simulated::PresenceService service;
};

// The gateway's packets that carry a pulse, as the bytes of the pulse's body.
std::vector<std::string> ListPulses(const simulated::Gateway &gateway, size_t firstPacket = 0)
{
    std::vector<std::string> pulses;
    for (size_t index = firstPacket; index < gateway.packets.size(); index++) {
        const simulated::SeenPacket &packet = gateway.packets[index];
        if (packet.transport == gateway::Transport::INTERNAL && packet.messageType == gateway::MESSAGE_PRESENCE_PULSE)
            pulses.push_back(Dump(std::span(packet.data).subspan(gateway::MESSAGE_HEADER_BYTES)));
    }
    return pulses;
}

std::string ListFriends(std::span<const presence::Friend> friends)
{
    std::string list;
    for (const presence::Friend &entry : friends)
        list += std::string(entry.gamertag.data()) + "/" + std::to_string(static_cast<int>(entry.status)) + " ";
    return list;
}

// After the sign-in the service is told about every user that is not a guest, in one request, and each user gets the
// service's result and lists; a second request names the versions the first reply gave and gets no lists.
void TestAlive()
{
    Online online;
    World &world = online.world;
    logon::Logon logon(world.GetInterfaces());
    services::ServiceTransport transport(&logon, &world.environment);
    presence::Presence client(&logon, &transport, &world.environment);
    Check("a client that was not started is idle", client.GetResult(), presence::Result::IDLE);
    Check("before the sign-in the client cannot start", client.Start(world.now), presence::Result::NOT_SIGNED_IN);
    Check("the sign-in is established", online.SignIn(logon), logon::Result::ESTABLISHED);
    Check("with the presence service behind its gateway", logon.GetService(logon::SERVICE_PRESENCE).reachable &&
                                                              logon.GetService(logon::SERVICE_PRESENCE).port == PRESENCE_PORT);
    Check("the client starts", client.Start(world.now), presence::Result::RUNNING);
    Check("one call is under way", transport.GetActiveCallCount(), 1);
    online.Run(Milliseconds(300), logon, &transport, &client);
    Check("the service knows the users", client.GetResult(), presence::Result::ALIVE);
    Check("with code 0", Hex(client.GetCode()), "0x00000000");

    // What the service got.
    Check("one request reached the service", online.server.requests.size(), 1);
    const simulated::SeenCall &request = online.server.requests[0];
    Check("at the presence service's port", request.port, PRESENCE_PORT);
    Check("its request line", request.requestLine, "POST /xpnfront/xpresence.srf HTTP/1.0");
    Check("its headers", request.headers.size() == 3 ? request.headers[0] + "|" + request.headers[1] + "|" + request.headers[2] : "",
          "User-Agent: 1/1.00.5849|Content-type: xon/1|Content-Length: " + std::to_string(0x98 + 7 + 0x98 + 11));
    Check("it holds a message for each user that is not a guest", online.service.seen.size(), 2);
    const simulated::SeenAlive port0 = online.service.seen[0];
    const simulated::SeenAlive port1 = online.service.seen[1];
    Check("in the order of the controller ports", port0.userId == online.second.userId && port1.userId == online.first.userId);
    Check("each of type 0x401 with the length after its header", port0.header.type == 0x401 && port0.header.bodyBytes == 0x78 + 7 &&
                                                                    port1.header.type == 0x401 && port1.header.bodyBytes == 0x78 + 11);
    Check("numbered from 1, one apart", port0.header.requestNumber == 1 && port1.header.requestNumber == 2);
    const gateway::ConsoleDescription &console = logon.GetConsoleDescription();
    Check("with the console's identification from the gateway", Dump(port0.header.identification), Dump(console.identification));
    Check("the gamertags with their NUL", port0.gamertag == std::string("Second\0", 7) && port0.gamertagBytes == 7 &&
                                              port1.gamertag == std::string("Player One\0", 11) && port1.gamertagBytes == 11);
    Check("the console address: own address, public address and port, Ethernet address, identification", Dump(port0.consoleAddress),
          "c0a80132" "cb007109" "9cbb" "0050f2123456" + Dump(console.identification));
    Check("the same for both users", Dump(port1.consoleAddress), Dump(port0.consoleAddress));
    Check("the console's own session and key", Dump(port0.sessionId) + " " + Dump(port0.sessionKey),
          Dump(client.GetConsoleSessionId()) + " " + Dump(client.GetConsoleSessionKey()));
    Check("the same for both users", port1.sessionId == port0.sessionId && port1.sessionKey == port0.sessionKey);
    Check("the session's first byte has its top four bits 1000", (std::to_integer<unsigned>(port0.sessionId[0]) & 0xF0) == 0x80);
    Check("the key is not zero", port0.sessionKey != Bytes(16, std::byte{0}));
    Check("list versions of 0 without stored lists", port0.friendsVersion == 0 && port0.muteVersion == 0 && port1.friendsVersion == 0);
    Check("the title's id", Hex(port0.titleId), Hex(TITLE_ID));
    Check("zero where nothing is defined", port0.zeroesAreZero && port1.zeroesAreZero);

    // What the client got.
    const presence::UserPresence &second = client.GetUser(0);
    const presence::UserPresence &first = client.GetUser(1);
    Check("port 0's user: the service's notice, the lists' versions", second.answered && second.userId == online.second.userId &&
                                                                         second.code == presence::CODE_USER_HAS_MESSAGE && second.hasMessages &&
                                                                         second.friendsVersion == 1 && second.muteVersion == 0);
    Check("port 0's friends", ListFriends(client.GetFriends(0)), "Player One/0 ");
    Check("port 0 has muted nobody", client.GetMutedUsers(0).empty());
    Check("port 1's user", first.answered && first.userId == online.first.userId && first.code == 0 && !first.hasMessages &&
                               first.friendsVersion == 5 && first.muteVersion == 2);
    Check("port 1's friends", ListFriends(client.GetFriends(1)), "Alpha/0 Beta Tester/2 ");
    Check("port 1's muted user", client.GetMutedUsers(1).size() == 1 && client.GetMutedUsers(1)[0] == 0x0009000000000201);
    Check("the guest's port and the empty port have no user", client.GetUser(2).userId == 0 && !client.GetUser(2).answered &&
                                                                  client.GetUser(3).userId == 0 && client.GetFriends(2).empty());
    Check("a port that does not exist has no lists", client.GetFriends(4).empty() && client.GetMutedUsers(4).empty());
    online.Run(Milliseconds(300), logon, &transport, &client);
    Check("the call's connection has closed and the transport forgot the call", transport.GetActiveCallCount(), 0);
    Check("the gateway refused no packet", world.gateway.refusedPackets, 0);

    // Again: the versions of the first reply go out, the numbers go on, and no list comes back.
    Check("the client starts again", client.Start(world.now), presence::Result::RUNNING);
    online.Run(Milliseconds(300), logon, &transport, &client);
    Check("and is alive again", client.GetResult(), presence::Result::ALIVE);
    Check("the second request", online.service.seen.size(), 4);
    Check("names the versions the first reply gave", online.service.seen[2].friendsVersion == 1 && online.service.seen[2].muteVersion == 0 &&
                                                         online.service.seen[3].friendsVersion == 5 && online.service.seen[3].muteVersion == 2);
    Check("its numbers follow the first request's", online.service.seen[2].header.requestNumber == 3 && online.service.seen[3].header.requestNumber == 4);
    Check("the calls connect from port 1024 and then 1025", online.server.segments.front().sourcePort == 1024 &&
                                                                online.server.segments.back().sourcePort == 1025);
    Check("with the same session and key", online.service.seen[2].sessionId == port0.sessionId && online.service.seen[2].sessionKey == port0.sessionKey);
    Check("the versions stay", client.GetUser(1).friendsVersion == 5 && client.GetUser(1).muteVersion == 2);
    Check("a list the reply left out is the one the client held", ListFriends(client.GetFriends(1)) == "Alpha/0 Beta Tester/2 " &&
                                                                      client.GetMutedUsers(1).size() == 1);

    // Versions the title kept from an earlier run, without their lists.
    client.SetListVersions(1, 5, 1);
    Check("the client starts a third time", client.Start(world.now), presence::Result::RUNNING);
    online.Run(Milliseconds(300), logon, &transport, &client);
    Check("a kept friends version is current and an old mute version is not", client.GetFriends(1).empty() && client.GetMutedUsers(1).size() == 1 &&
                                                                                  client.GetUser(1).muteVersion == 2);

    // The records in the other order go to the same users.
    online.service.reverseRecords = true;
    client.SetListVersions(0, 0, 0);
    client.SetListVersions(1, 0, 0);
    Check("the client starts a fourth time", client.Start(world.now), presence::Result::RUNNING);
    online.Run(Milliseconds(300), logon, &transport, &client);
    Check("records in the opposite order reach their users by number", ListFriends(client.GetFriends(0)) + "| " + ListFriends(client.GetFriends(1)),
          "Player One/0 | Alpha/0 Beta Tester/2 ");
    Check("the sign-in is still established", logon.GetResult(), logon::Result::ESTABLISHED);

    // A new sign-in: the numbers start at 1 again and the console has a new session and key.
    Bytes firstSession = port0.sessionId;
    logon.SignOut();
    world.RunService();
    Check("the console signs in again", online.SignIn(logon), logon::Result::ESTABLISHED);
    size_t seenBefore = online.service.seen.size();
    Check("the client starts on the new sign-in", client.Start(world.now), presence::Result::RUNNING);
    online.Run(Milliseconds(300), logon, &transport, &client);
    Check("and is alive", client.GetResult(), presence::Result::ALIVE);
    Check("a new sign-in's messages are numbered from 1 again", online.service.seen.size() == seenBefore + 2 &&
                                                                    online.service.seen[seenBefore].header.requestNumber == 1);
    Check("and name a new session", online.service.seen[seenBefore].sessionId != firstSession &&
                                        (std::to_integer<unsigned>(online.service.seen[seenBefore].sessionId[0]) & 0xF0) == 0x80);
}

// Runs a sign-in and one alive request against a service the caller has set up.
struct AliveRun {
    AliveRun() : logon(online.world.GetInterfaces()), transport(&logon, &online.world.environment), client(&logon, &transport, &online.world.environment)
    {}

    presence::Result Run()
    {
        if (online.SignIn(logon) != logon::Result::ESTABLISHED)
            return presence::Result::NOT_SIGNED_IN;
        elapsed = online.RunAlive(logon, transport, client);
        return client.GetResult();
    }

    [[nodiscard]] std::string Codes() const
    {
        return Hex(client.GetCode()) + " " + Hex(logon.GetServiceCode());
    }

    Online online;
    logon::Logon logon;
    services::ServiceTransport transport;
    presence::Presence client;
    Milliseconds elapsed{0};
};

// Every way the alive request fails, each of which ends the sign-in, and the replies that do not fail it.
void TestAliveFailures()
{
    {
        AliveRun run;
        run.online.service.status = 500;
        Check("a reply with status 500", run.Run(), presence::Result::SERVICE_FAILED);
        Check("is a plain failure, and the sign-in ends as a service it cannot reach", run.Codes(), "0x80004005 0x80151001");
        Check("the sign-in has ended with the request's code as its detail", run.logon.GetResult() == logon::Result::PRESENCE_FAILED &&
                                                                              run.logon.GetDetailCode() == 0x80004005);
        Check("no user is answered", !run.client.GetUser(0).answered && run.client.GetFriends(0).empty());
        Check("the association stays until the title signs out", run.logon.HasAssociation());
        Check("no state is taken after the end", !run.client.SetUserState(1, presence::STATE_ONLINE, presence::SessionId{}, {}));
    }
    {
        AliveRun run;
        run.online.service.status = 404;
        run.online.service.extraHeaders = {"X-Err: 80152001"};
        Check("a busy service", run.Run(), presence::Result::SERVICE_FAILED);
        Check("ends the sign-in as servers too busy", run.Codes(), "0x80152001 0x80151003");
        Check("the service tickets stay cached", !run.online.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET).empty());
    }
    {
        AliveRun run;
        run.online.service.extraHeaders = {"X-Err: 80150008"};
        Check("status 200 with a failure code", run.Run(), presence::Result::SERVICE_FAILED);
        Check("gives the code", run.Codes(), "0x80150008 0x80151001");
    }
    {
        AliveRun run;
        run.online.service.extraHeaders = {"X-Err: 1500F0"};
        Check("status 200 with the plain success code", run.Run(), presence::Result::ALIVE);
        Check("is read like a reply without a code", run.Codes() + (run.client.GetUser(1).answered ? " answered" : " not answered"),
              "0x00000000 0x001510F0 answered");
    }
    {
        AliveRun run;
        run.online.service.extraHeaders = {"X-Err: 0"};
        Check("status 200 with code 0", run.Run(), presence::Result::ALIVE);
        Check("is read as well", run.client.GetUser(0).answered && run.client.GetUser(1).answered);
    }
    {
        // Another success code: the reply is not read and the request does not end before the sign-in's 90 seconds.
        AliveRun run;
        run.online.service.extraHeaders = {"X-Err: 159203"};
        Milliseconds signInStart = run.online.world.now;
        Check("status 200 with another success code leaves the request running", run.Run(), presence::Result::RUNNING);
        Check("held, with that code, and no record read", run.client.IsHeld() && run.client.GetCode() == 0x00159203 && !run.client.GetUser(0).answered);
        Check("the sign-in is established meanwhile", run.logon.GetResult(), logon::Result::ESTABLISHED);
        while (run.client.GetResult() == presence::Result::RUNNING && run.online.world.now - signInStart < Milliseconds(100000))
            run.online.Step(run.logon, &run.transport, &run.client);
        Check("it fails when the sign-in's 90 seconds are over", run.client.GetResult(), presence::Result::REQUEST_FAILED);
        Check("ninety seconds after the sign-in started", (run.online.world.now - signInStart).count(), 90100);
        Check("with the code of that limit, which ends the sign-in", run.Codes() + " " + Hex(run.logon.GetDetailCode()),
              "0x80151911 0x80151001 0x80151911");
    }
    {
        AliveRun run;
        run.online.service.status = 204;
        Check("a status other than 200 without a code", run.Run(), presence::Result::SERVICE_FAILED);
        Check("is a plain failure", run.Codes(), "0x80004005 0x80151001");
    }
    {
        AliveRun run;
        run.online.service.alterBody = [](Bytes *body) {
            body->clear();
        };
        Check("status 200 without a body", run.Run(), presence::Result::SERVICE_FAILED);
        Check("is a plain failure", run.Codes(), "0x80004005 0x80151001");
    }
    {
        AliveRun run;
        run.online.service.extraHeaders = {"X-Err: 80152005"};
        Bytes &serviceTickets = run.online.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET);
        Check("the service wants the tickets flushed", run.Run(), presence::Result::TICKETS_REFUSED);
        Check("which ends the sign-in as a lost connection", run.Codes(), "0x80152005 0x80151004");
        Check("the sign-in has ended", run.logon.GetResult(), logon::Result::CONNECTION_LOST);
        Check("without its association", !run.logon.HasAssociation());
        run.online.world.RunService();
        Check("the gateway was told", run.online.world.gateway.packets.back().messageType == gateway::MESSAGE_DELETE &&
                                          run.online.world.gateway.packets.back().deleteReason == 0);
        Check("the cached service tickets are deleted", serviceTickets.empty());
    }
    {
        // The same answer in one user's record.
        AliveRun run;
        run.online.service.users[run.online.first.userId].code = 0x80152005;
        Bytes &serviceTickets = run.online.world.tickets.GetFile(ticket_cache::CacheKind::SERVICE_TICKET);
        Check("tickets to flush as one user's result", run.Run(), presence::Result::TICKETS_REFUSED);
        Check("end the sign-in the same way", run.Codes() + (serviceTickets.empty() ? " deleted" : " kept"), "0x80152005 0x80151004 deleted");
        Check("the user whose record came before is answered, the user it names is not", run.client.GetUser(0).answered &&
                                                                                           !run.client.GetUser(1).answered);
    }
    {
        AliveRun run;
        run.online.service.users[run.online.second.userId].code = 0x80151006;
        Check("a failure as the first user's result", run.Run(), presence::Result::SERVICE_FAILED);
        Check("is the request's result and ends the sign-in", run.Codes(), "0x80151006 0x80151001");
        Check("no record is taken from it on", !run.client.GetUser(0).answered && !run.client.GetUser(1).answered && run.client.GetFriends(1).empty());
    }
    {
        AliveRun run;
        run.online.service.users[run.online.first.userId].code = 0x80152001;
        Check("a busy service as a user's result", run.Run(), presence::Result::SERVICE_FAILED);
        Check("ends the sign-in as servers too busy", run.Codes(), "0x80152001 0x80151003");
    }
    {
        AliveRun run;
        run.online.service.users[run.online.first.userId].code = presence::CODE_USER_REQUIRES_MANAGEMENT;
        run.online.service.users[run.online.second.userId].code = presence::CODE_USER_MESSAGES_WAITING;
        Check("an account that needs management", run.Run(), presence::Result::ALIVE);
        Check("is that user's result, with messages to fetch, and the user's lists are taken",
              Hex(run.client.GetUser(1).code) + (run.client.GetUser(1).hasMessages ? " messages " : " none ") + ListFriends(run.client.GetFriends(1)),
              "0x80151200 messages Alpha/0 Beta Tester/2 ");
        Check("messages waiting without a notice leave the user's result", Hex(run.client.GetUser(0).code) +
                                                                               (run.client.GetUser(0).hasMessages ? " messages" : " none"),
              "0x00000000 messages");
        Check("the sign-in goes on", run.logon.GetResult(), logon::Result::ESTABLISHED);
    }
    {
        AliveRun run;
        run.online.service.users[run.online.second.userId].code = 0x00001234;
        Check("any other result that is no failure", run.Run(), presence::Result::ALIVE);
        Check("is not kept", Hex(run.client.GetUser(0).code) + (run.client.GetUser(0).hasMessages ? " messages" : " none"), "0x00000000 none");
    }
    {
        AliveRun run;
        run.online.server.silent = true;
        Check("a service that does not answer", run.Run(), presence::Result::REQUEST_FAILED);
        Check("fails the request 20 s after its first SYN", run.elapsed.count(), 20100);
        Check("with the code of a connection that timed out", run.Codes(), "0x8007274C 0x80151001");
        Check("as such a call", run.client.GetCallResult(), services::CallResult::CONNECTION_TIMED_OUT);
    }
    {
        AliveRun run;
        run.online.server.answer = nullptr;
        run.online.server.closeAfterReply = false;
        Check("a service that takes the request and does not reply", run.Run(), presence::Result::REQUEST_FAILED);
        Check("fails the request after 30 s", run.elapsed.count(), 30100);
        Check("with the time-out's code", run.Codes(), "0x800705B4 0x80151001");
    }
    {
        AliveRun run;
        run.online.server.refuseConnections = true;
        Check("a port nothing listens on", run.Run(), presence::Result::REQUEST_FAILED);
        Check("is a plain failure", run.Codes(), "0x80004005 0x80151001");
        Check("as a refused connection", run.client.GetCallResult(), services::CallResult::CONNECTION_REFUSED);
    }
    {
        AliveRun run;
        run.online.service.alterBody = [](Bytes *body) {
            body->resize(body->size() - 1);
        };
        Check("a reply whose last record is cut short", run.Run(), presence::Result::REPLY_REFUSED);
        Check("is an overflow", run.Codes(), "0x80150001 0x80151001");
        Check("the record before it was taken", run.client.GetUser(0).answered && ListFriends(run.client.GetFriends(0)) == "Player One/0 " &&
                                                    !run.client.GetUser(1).answered);
    }
    {
        AliveRun run;
        run.online.service.alterBody = [](Bytes *body) {
            body->resize(32 + 16 + 12);
        };
        Check("a reply with one record for two users", run.Run(), presence::Result::REPLY_REFUSED);
        Check("is an overflow", run.Codes(), "0x80150001 0x80151001");
    }
    {
        AliveRun run;
        run.online.service.alterBody = [](Bytes *body) {
            WriteLittleEndian<uint32_t>(*body, 8, 99);
        };
        Check("a record that answers no request", run.Run(), presence::Result::REPLY_REFUSED);
        Check("is an overflow", run.Codes(), "0x80150001 0x80151001");
    }
    {
        AliveRun run;
        run.online.service.alterBody = [](Bytes *body) {
            (*body)[0x30 + 10] = std::byte{9};
        };
        Check("a friend with a status that does not exist", run.Run(), presence::Result::REPLY_REFUSED);
        Check("is an internal error", run.Codes(), "0x80150007 0x80151001");
    }
    {
        AliveRun run;
        run.online.service.alterBody = [](Bytes *body) {
            body->resize(20000, std::byte{0});
        };
        Check("a reply longer than the two users' buffer, its records whole inside it", run.Run(), presence::Result::ALIVE);
        Check("is cut at the buffer's size and read", run.client.GetCall().IsReplyCut() && run.client.GetUser(0).answered &&
                                                          run.client.GetUser(1).answered);
    }
    {
        // Records of another type, each with 14 bytes after its fields, for a console whose lists are current.
        AliveRun run;
        run.online.service.users[run.online.first.userId] = simulated::ServiceUser{};
        run.online.service.users[run.online.second.userId] = simulated::ServiceUser{};
        run.online.service.recordType = 0x44D;
        run.online.service.recordPadding = 14;
        Check("records of any type with bytes after their fields, both lists current", run.Run(), presence::Result::ALIVE);
        Check("answer their users", run.client.GetUser(0).answered && run.client.GetUser(1).answered);
        Check("the sign-in goes on", run.logon.GetResult(), logon::Result::ESTABLISHED);
    }
    {
        AliveRun run;
        run.online.service.users[run.online.first.userId] = simulated::ServiceUser{};
        run.online.service.users[run.online.second.userId] = simulated::ServiceUser{};
        run.online.service.recordPadding = 14;
        run.client.SetListVersions(0, 0, 3);
        Check("the same records for a console whose mute version is not the service's", run.Run(), presence::Result::REPLY_REFUSED);
        Check("are an overflow", run.Codes(), "0x80150001 0x80151001");
    }
    {
        AliveRun run;
        run.online.world.servers.serviceRules[logon::SERVICE_PRESENCE] = simulated::ServiceRule{.result = 0x80151101};
        run.online.wanted = {logon::SERVICE_SIGNATURE};
        Check("a sign-in that was not granted the presence service", run.Run(), presence::Result::SERVICE_UNAVAILABLE);
        Check("sends no request", run.online.server.segments.empty());
        Check("and goes on", run.logon.GetResult(), logon::Result::ESTABLISHED);
    }
    {
        // A machine alone: nobody to tell the service about.
        Online online;
        logon::Logon logon(online.world.GetInterfaces());
        services::ServiceTransport transport(&logon, &online.world.environment);
        presence::Presence client(&logon, &transport, &online.world.environment);
        logon::Request request;
        std::array<uint32_t, 1> wanted = {logon::SERVICE_PRESENCE};
        request.serviceIds = wanted;
        static_cast<void>(logon.Start(request, online.world.now));
        for (int frame = 0; frame < 1200 && logon.GetResult() == logon::Result::RUNNING; frame++)
            online.Step(logon);
        Check("a console signed in without users", logon.GetResult(), logon::Result::ESTABLISHED);
        Check("has nobody to tell the service about", client.Start(online.world.now), presence::Result::NO_USERS);
    }
}

// The request and its reply get through a network that loses and repeats datagrams.
void TestAliveDatagramFaults()
{
    {
        AliveRun run;
        Check("the sign-in is established", run.online.SignIn(run.logon), logon::Result::ESTABLISHED);
        run.online.world.network.loseEverySent = 3;
        run.online.world.network.loseEveryDelivered = 4;
        run.elapsed = run.online.RunAlive(run.logon, run.transport, run.client);
        Check("with every third datagram out and every fourth in lost the request still completes", run.client.GetResult(), presence::Result::ALIVE);
        Check("and the lists are whole", ListFriends(run.client.GetFriends(1)), "Alpha/0 Beta Tester/2 ");
        Check("it took repeats", run.elapsed.count() >= 1000);
    }
    {
        AliveRun run;
        Check("the sign-in is established", run.online.SignIn(run.logon), logon::Result::ESTABLISHED);
        run.online.world.network.duplicateSent = true;
        run.online.world.network.duplicateDelivered = true;
        run.elapsed = run.online.RunAlive(run.logon, run.transport, run.client);
        Check("with every datagram arriving twice the request completes", run.client.GetResult(), presence::Result::ALIVE);
        Check("the service saw the request once", run.online.service.requestCount, 1);
        Check("the lists are whole", ListFriends(run.client.GetFriends(1)), "Alpha/0 Beta Tester/2 ");
    }
}

// --- Pulses, state and notifications

// A user's id as it travels.
std::string DumpUserId(uint64_t userId)
{
    std::array<std::byte, 8> bytes;
    WriteLittleEndian<uint64_t>(bytes, 0, userId);
    return Dump(bytes);
}

// A user's state travels in the sign-in's pulses: at the next pulse, or at once when it decides whether others can
// join; again in every pulse until the gateway confirms it; and only what changed.
void TestState()
{
    AliveRun run;
    Online &online = run.online;
    World &world = online.world;
    Check("the users are alive", run.Run(), presence::Result::ALIVE);
    std::string firstId = DumpUserId(online.first.userId);
    std::string secondId = DumpUserId(online.second.userId);
    presence::SessionId noSession{};
    presence::SessionId session = MakeArray<8>(0x31);

    size_t seen = world.gateway.packets.size();
    online.Run(Milliseconds(6000), run.logon, &run.transport, &run.client);
    std::vector<std::string> pulses = ListPulses(world.gateway, seen);
    Check("without state a pulse acknowledges nothing and carries nothing", pulses.size() == 1 ? pulses[0] : "", "00000000");

    // A state that can wait goes with the next pulse.
    seen = world.gateway.packets.size();
    Check("a user's state is set", run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_PLAYING, noSession, {}));
    Check("and waits for a pulse", run.client.IsStatePending(1) && !run.client.IsStatePending(0));
    online.Run(Milliseconds(1000), run.logon, &run.transport, &run.client);
    Check("no pulse goes out for it at once", ListPulses(world.gateway, seen).empty());
    online.Run(Milliseconds(4500), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("the next pulse carries the user's flags", pulses.size() == 1 ? pulses[0] : "", "00000000" "01" + firstId + "03000000");
    Check("the gateway's reply confirms it", !run.client.IsStatePending(1));
    seen = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("the pulse after it carries nothing", pulses.size() == 1 ? pulses[0] : "", "00000000");

    // The same state again changes nothing.
    Check("the same state again", run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_PLAYING, noSession, {}));
    Check("is no change", !run.client.IsStatePending(1));

    // Joinable, a session and title data: at once, every field.
    seen = world.gateway.packets.size();
    Bytes titleData = MakeRun(3, 0xC1);
    Check("a joinable state with a session and title data is set",
          run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_JOINABLE, session, titleData));
    online.Run(Milliseconds(200), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("it goes out at once with flags, session and title data", pulses.size() == 1 ? pulses[0] : "",
          "00000000" "07" + firstId + "11000000" "3132333435363738" "03" "c1c2c3");

    // Only the title data changes: only it travels, and with the next pulse.
    seen = world.gateway.packets.size();
    Bytes longData = MakeRun(32, 0x40);
    Check("32 bytes of title data are set", run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_JOINABLE, session, longData));
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("only the title data travels, a pulse period after the last pulse", pulses.size() == 1 ? pulses[0] : "",
          "00000000" "04" + firstId + "20" + Dump(longData));
    Check("33 bytes of title data are refused", !run.client.SetUserState(1, presence::STATE_ONLINE, session, MakeRun(33, 0)));

    // Leaving the session goes out at once too.
    seen = world.gateway.packets.size();
    Check("the user leaves the session", run.client.SetUserState(1, presence::STATE_ONLINE, noSession, longData));
    online.Run(Milliseconds(200), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("flags and session go out at once", pulses.size() == 1 ? pulses[0] : "", "00000000" "03" + firstId + "01000000" "0000000000000000");

    // A user who appears offline, with a guest.
    seen = world.gateway.packets.size();
    Check("a user with a guest appears offline", run.client.SetUserState(0, 0, noSession, {}));
    online.Run(Milliseconds(5200), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("the flags carry both online bits and one guest", pulses.size() == 1 ? pulses[0] : "", "00000000" "01" + secondId + "25000000");
    Check("a guest has no state of its own", !run.client.SetUserState(2, presence::STATE_ONLINE, noSession, {}));
    Check("nor has an empty port", !run.client.SetUserState(3, presence::STATE_ONLINE, noSession, {}) &&
                                       !run.client.SetUserState(4, presence::STATE_ONLINE, noSession, {}));

    // A gateway that does not confirm: the state is repeated, also while other packets keep the idle pulse away.
    world.gateway.confirmPulses = false;
    seen = world.gateway.packets.size();
    Check("two users' states are set", run.client.SetUserState(0, presence::STATE_ONLINE, noSession, {}) &&
                                           run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_VOICE, noSession, longData));
    std::array<std::byte, 4> payload{};
    gateway::PacketContent datagram;
    datagram.transport = gateway::Transport::UDP;
    datagram.sourcePort = 1000;
    datagram.destinationPort = 3006;
    datagram.data = payload;
    for (int second = 0; second < 15; second++) {
        static_cast<void>(run.logon.SendPacket(datagram));
        online.Run(Milliseconds(1000), run.logon, &run.transport, &run.client);
    }
    pulses = ListPulses(world.gateway, seen);
    std::string both = "00000000" "01" + secondId + "21000000" "01" + firstId + "09000000";
    Check("unconfirmed state is repeated every pulse period, in port order, whatever else is sent",
          pulses.size() == 3 && pulses[0] == both && pulses[1] == both && pulses[2] == both);
    Check("and stays pending", run.client.IsStatePending(0) && run.client.IsStatePending(1));

    // A change while the state is unconfirmed joins it; the confirmation of the pulse that carried both clears both.
    Check("another change is set", run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_VOICE, noSession, titleData));
    world.gateway.confirmPulses = true;
    seen = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("the next pulse carries the old and the new change", pulses.size() == 1 ? pulses[0] : "",
          "00000000" "01" + secondId + "21000000" "05" + firstId + "09000000" "03" "c1c2c3");
    Check("and its confirmation ends the repeats", !run.client.IsStatePending(0) && !run.client.IsStatePending(1));
    Check("the sign-in is still established", run.logon.GetResult(), logon::Result::ESTABLISHED);
}

// Appends a 32-bit word in the order of the wire.
void AppendWord(Bytes *bytes, uint32_t word)
{
    size_t offset = bytes->size();
    bytes->resize(offset + 4);
    WriteLittleEndian<uint32_t>(*bytes, offset, word);
}

void AppendUserId(Bytes *bytes, uint64_t userId)
{
    AppendWord(bytes, static_cast<uint32_t>(userId));
    AppendWord(bytes, static_cast<uint32_t>(userId >> 32));
}

// The gateway's pulse replies bring each user's notifications; the next pulse names the packet that brought them.
void TestNotifications()
{
    AliveRun run;
    Online &online = run.online;
    World &world = online.world;
    Check("the users are alive", run.Run(), presence::Result::ALIVE);
    online.Run(Milliseconds(5500), run.logon, &run.transport, &run.client);
    Check("pulse replies without notifications are read", run.client.GetPulseReplyCount() >= 1 && run.client.GetMalformedPulseReplyCount() == 0);
    Check("and leave nothing to acknowledge", !run.client.HasPendingPulse());

    // For the first user: the queue word (index 0, one word, version 3) and an invite (index 2, its flag, version 1);
    // for a user who is not signed in here: a queue word.
    Bytes notifications;
    AppendUserId(&notifications, online.first.userId);
    AppendWord(&notifications, 0x00000301);
    AppendWord(&notifications, presence::QUEUE_FRIEND_REQUESTS | presence::QUEUE_FRIENDS_PRESENCE);
    AppendWord(&notifications, 0x00000188);
    AppendWord(&notifications, 0);
    AppendUserId(&notifications, 0x0009000000000999);
    AppendWord(&notifications, 0x00000101);
    AppendWord(&notifications, 0xFF);
    AppendWord(&notifications, 0);
    world.gateway.pulseNotifications = notifications;
    size_t seen = world.gateway.packets.size();
    uint32_t repliesBefore = run.client.GetPulseReplyCount();
    while (run.client.GetPulseReplyCount() == repliesBefore && world.gateway.packets.size() < seen + 100)
        online.Step(run.logon, &run.transport, &run.client);
    world.gateway.pulseNotifications.clear();
    uint32_t replySequenceNumber = world.gateway.packets.back().sentSequenceNumber;
    presence::NotificationSet &first = run.client.GetNotifications(1);
    Check("the user's queue word", Hex(first.GetQueueFlags()), "0x00000005");
    Check("the user's invite", first.HasInvite() && first.TakeNewInvite() && !first.TakeNewInvite());
    Check("the other port's user has none", run.client.GetNotifications(0).GetQueueFlags() == 0 && !run.client.GetNotifications(0).HasInvite());
    Check("the notifications wait to be acknowledged", run.client.HasPendingPulse());

    seen = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    std::vector<std::string> pulses = ListPulses(world.gateway, seen);
    std::array<std::byte, 4> sequenceBytes;
    WriteLittleEndian<uint32_t>(sequenceBytes, 0, replySequenceNumber);
    Check("the next pulse names the sequence number of the packet that brought them", pulses.size() == 1 ? pulses[0] : "", Dump(sequenceBytes));
    Check("which is not 0", replySequenceNumber != 0);
    seen = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("and the pulse after it names nothing", pulses.size() == 1 ? pulses[0] : "", "00000000");

    // An older version changes nothing; a newer one does.
    Bytes older;
    AppendUserId(&older, online.first.userId);
    AppendWord(&older, 0x00000201);
    AppendWord(&older, 0xFF);
    AppendWord(&older, 0);
    world.gateway.pulseNotifications = older;
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    Check("an older queue word is not taken", Hex(first.GetQueueFlags()), "0x00000005");
    Bytes newer;
    AppendUserId(&newer, online.first.userId);
    AppendWord(&newer, 0x00000401);
    AppendWord(&newer, 0);
    AppendWord(&newer, 0);
    world.gateway.pulseNotifications = newer;
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    Check("a newer one is: the queues are empty", Hex(first.GetQueueFlags()), "0x00000000");

    // A list that is cut short: what came before the cut is kept.
    Bytes cut;
    AppendUserId(&cut, online.first.userId);
    AppendWord(&cut, 0x00000501);
    AppendWord(&cut, 0x1F);
    world.gateway.pulseNotifications = cut;
    uint32_t malformedBefore = run.client.GetMalformedPulseReplyCount();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    Check("a list without its closing word keeps the notifications before the cut", Hex(first.GetQueueFlags()), "0x0000001F");
    Check("and is no malformed reply", run.client.GetMalformedPulseReplyCount(), malformedBefore);

    // Content for a user who is not signed in here is skipped, and acknowledged all the same.
    Bytes foreign;
    AppendUserId(&foreign, 0x0009000000000999);
    AppendWord(&foreign, 0x00000901);
    AppendWord(&foreign, 0x10);
    AppendWord(&foreign, 0);
    world.gateway.pulseNotifications = foreign;
    size_t seenForeign = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    world.gateway.pulseNotifications.clear();
    uint32_t foreignSequenceNumber = world.gateway.packets.back().sentSequenceNumber;
    Check("another user's notifications change nothing", Hex(first.GetQueueFlags()), "0x0000001F");
    seen = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    WriteLittleEndian<uint32_t>(sequenceBytes, 0, foreignSequenceNumber);
    Check("but the reply that brought them is named", seenForeign < seen && pulses.size() == 1 ? pulses[0] : "", Dump(sequenceBytes));

    // A body whose length is no multiple of four is no pulse reply.
    world.gateway.pulseNotifications = Bytes(2, std::byte{0x11});
    uint32_t repliesRead = run.client.GetPulseReplyCount();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    world.gateway.pulseNotifications.clear();
    Check("a reply of six bytes is dropped", run.client.GetMalformedPulseReplyCount() == malformedBefore + 1 &&
                                                 run.client.GetPulseReplyCount() == repliesRead);
    Check("and is not acknowledged", !run.client.HasPendingPulse());
    Check("the sign-in is still established", run.logon.GetResult(), logon::Result::ESTABLISHED);
}

// What confirms a state: a pulse reply that names the sequence number of the packet which carried the latest pulse
// with state, or a higher one.
void TestStateConfirmation()
{
    AliveRun run;
    Online &online = run.online;
    World &world = online.world;
    Check("the users are alive", run.Run(), presence::Result::ALIVE);
    presence::SessionId noSession{};
    Check("no pulse with state is out", run.client.GetStateSequenceNumber(), 0);

    // A gateway that names the pulse before the one it answers is always one behind.
    world.gateway.namePreviousPulse = true;
    Check("a state is set", run.client.SetUserState(1, presence::STATE_ONLINE, noSession, {}));
    size_t seen = world.gateway.packets.size();
    online.Run(Milliseconds(21000), run.logon, &run.transport, &run.client);
    std::vector<std::string> pulses = ListPulses(world.gateway, seen);
    Check("a gateway that names the pulse before gets the state in every pulse", pulses.size() == 4 && pulses[0] == pulses[3] &&
                                                                                    pulses[0].size() == 2 * (4 + 1 + 8 + 4));
    Check("and never confirms it", run.client.IsStatePending(1));
    Check("the number to reach is the last pulse's packet's", run.client.GetStateSequenceNumber(), world.gateway.packets.back().sequenceNumber);
    Check("which is the count of the packets sent", run.client.GetStateSequenceNumber(), run.logon.GetSentPacketCount());

    // A change while a pulse is out: its reply, which would have confirmed the old state, confirms nothing.
    world.gateway.namePreviousPulse = false;
    world.gateway.answerPulses = false;
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    uint32_t carried = run.client.GetStateSequenceNumber();
    Check("another change is set while the pulse is unanswered", run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_PLAYING, noSession, {}));
    Check("a change forgets the pulse that is out", carried != 0 && run.client.GetStateSequenceNumber() == 0);
    std::array<std::byte, 4> processed;
    WriteLittleEndian<uint32_t>(processed, 0, carried);
    std::array<std::byte, 8> reply;
    size_t replyBytes = 0;
    static_cast<void>(gateway::BuildControlMessage(gateway::MESSAGE_PULSE_REPLY, processed, reply, &replyBytes));
    gateway::PacketContent content;
    content.data = std::span(reply).first(replyBytes);
    world.gateway.Send(content);
    online.Run(Milliseconds(200), run.logon, &run.transport, &run.client);
    Check("the reply to the old pulse confirms nothing", run.client.IsStatePending(1));

    // A reply that names a higher number than the pulse's packet confirms.
    world.gateway.answerPulses = true;
    world.gateway.processedAhead = 1000;
    seen = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    Check("a reply that names a higher number confirms", !run.client.IsStatePending(1) && run.client.GetStateSequenceNumber() == 0);
    seen = world.gateway.packets.size();
    online.Run(Milliseconds(5000), run.logon, &run.transport, &run.client);
    pulses = ListPulses(world.gateway, seen);
    Check("after which the state is no longer sent", pulses.size() == 1 ? pulses[0] : "", "00000000");
}

// --- The end

// Stopping the client takes its state out of the pulses; the sign-in's end tells the gateway.
void TestStop()
{
    {
        AliveRun run;
        Online &online = run.online;
        World &world = online.world;
        Check("the users are alive", run.Run(), presence::Result::ALIVE);
        presence::SessionId noSession{};
        Check("a state is set", run.client.SetUserState(1, presence::STATE_ONLINE, noSession, {}));
        run.client.Stop();
        Check("a stopped client is idle", run.client.GetResult(), presence::Result::IDLE);
        Check("and has no state to send", !run.client.IsStatePending(1) && !run.client.HasPendingPulse());
        size_t seen = world.gateway.packets.size();
        online.Run(Milliseconds(6000), run.logon, &run.transport, &run.client);
        std::vector<std::string> pulses = ListPulses(world.gateway, seen);
        Check("the sign-in's pulses go on and carry nothing", pulses.size() == 1 ? pulses[0] : "", "00000000");
        run.logon.SignOut();
        world.RunService();
        Check("the sign-out tells the gateway with a delete message, reason 0",
              world.gateway.packets.back().messageType == gateway::MESSAGE_DELETE && world.gateway.packets.back().deleteReason == 0 &&
                  !world.gateway.hasAssociation);
        Check("after it the client cannot start", run.client.Start(world.now), presence::Result::NOT_SIGNED_IN);
        Check("and a state is refused", !run.client.SetUserState(1, presence::STATE_ONLINE, noSession, {}));
    }
    {
        // Stopped while the request is under way: the connection is reset.
        AliveRun run;
        Online &online = run.online;
        Check("the sign-in is established", online.SignIn(run.logon), logon::Result::ESTABLISHED);
        online.server.answer = nullptr;
        Check("the client starts", run.client.Start(online.world.now), presence::Result::RUNNING);
        online.Run(Milliseconds(500), run.logon, &run.transport, &run.client);
        run.client.Stop();
        online.Run(Milliseconds(200), run.logon, &run.transport, &run.client);
        Check("stopping under a request resets its connection", online.server.resetsSeen, 1);
        Check("the transport has no call left", run.transport.GetActiveCallCount(), 0);
    }
    {
        // The gateway drops the association under the request.
        AliveRun run;
        Online &online = run.online;
        Check("the sign-in is established", online.SignIn(run.logon), logon::Result::ESTABLISHED);
        online.server.silent = true;
        Check("the client starts", run.client.Start(online.world.now), presence::Result::RUNNING);
        online.Run(Milliseconds(500), run.logon, &run.transport, &run.client);
        online.world.gateway.SendDelete(gateway::DELETE_REASON_DUPLICATE_LOGON);
        online.Run(Milliseconds(4000), run.logon, &run.transport, &run.client);
        Check("a sign-in the gateway ended", run.logon.GetResult(), logon::Result::DUPLICATE_LOGON);
        Check("ends the request", run.client.GetResult(), presence::Result::REQUEST_FAILED);
        Check("as a lost association", run.client.GetCallResult(), services::CallResult::LINK_DOWN);
    }
}

// The service's delay between requests holds the next alive request back.
void TestAliveDelay()
{
    AliveRun run;
    Online &online = run.online;
    online.service.extraHeaders = {"X-Delay: 2000"};
    Check("the users are alive", run.Run(), presence::Result::ALIVE);
    online.Run(Milliseconds(500), run.logon, &run.transport, &run.client);
    size_t requests = online.server.requests.size();
    Milliseconds asked = online.world.now;
    Check("the client starts again", run.client.Start(online.world.now), presence::Result::RUNNING);
    online.Run(Milliseconds(1000), run.logon, &run.transport, &run.client);
    Check("inside the service's delay no request goes out", online.server.requests.size(), requests);
    while (run.client.GetResult() == presence::Result::RUNNING && online.world.now - asked < Milliseconds(10000))
        online.Step(run.logon, &run.transport, &run.client);
    Check("once it has passed the request goes out and is answered", run.client.GetResult() == presence::Result::ALIVE &&
                                                                         online.server.requests.size() == requests + 1);
    Check("two seconds after the request before it", (online.world.now - asked).count() >= 1300 && (online.world.now - asked).count() <= 1700);
}

// A service that forbids requests inside its delay: the next alive request fails without being sent.
void TestAliveThrottled()
{
    AliveRun run;
    Online &online = run.online;
    online.service.extraHeaders = {"X-Delay: 60000", "X-DelayFlags: 22"};
    Check("the users are alive", run.Run(), presence::Result::ALIVE);
    online.Run(Milliseconds(500), run.logon, &run.transport, &run.client);
    size_t requests = online.server.requests.size();
    Check("inside the delay of a service that sets the fail flag a request fails", run.client.Start(online.world.now),
          presence::Result::REQUEST_FAILED);
    Check("with the throttle's code, which ends the sign-in", run.Codes(), "0x80150011 0x80151001");
    online.Run(Milliseconds(500), run.logon, &run.transport, &run.client);
    Check("and is not sent", online.server.requests.size(), requests);
}

// --- Steady frames

// A frame of a signed-in console whose users are alive, in which nothing arrives and nothing is due, makes no heap
// allocation; nor does a frame that sets a state.
void TestSteadyFrames()
{
    AliveRun run;
    Online &online = run.online;
    World &world = online.world;
    Check("the users are alive", run.Run(), presence::Result::ALIVE);
    // To just after a pulse.
    size_t seen = world.gateway.packets.size();
    while (ListPulses(world.gateway, seen).empty())
        online.Step(run.logon, &run.transport, &run.client);
    online.Run(Milliseconds(300), run.logon, &run.transport, &run.client);
    seen = world.gateway.packets.size();
    presence::SessionId noSession{};
    size_t allocations = 0;
    for (int frame = 0; frame < 40; frame++) {
        size_t before = allocationCount;
        run.transport.Update(world.now);
        static_cast<void>(run.logon.Update(world.now));
        static_cast<void>(run.client.Update(world.now));
        if (frame == 10)
            static_cast<void>(run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_PLAYING, noSession, {}));
        allocations += allocationCount - before;
        world.Advance(FRAME);
    }
    world.RunService();
    Check("forty frames between two pulses", run.logon.GetResult() == logon::Result::ESTABLISHED && ListPulses(world.gateway, seen).empty());
    Check("make no heap allocation", allocations, 0);
    Check("the counter counts", allocationCount > 0);
}

}  // namespace

int main()
{
    TestRequestHead();
    TestReplyHead();
    TestHandshake();
    TestSegments();
    TestCongestionWindow();
    TestAcknowledgements();
    TestRetransmission();
    TestConnectionEnds();
    TestCall();
    TestCallReplies();
    TestCallTimeouts();
    TestThrottle();
    TestAliveMessage();
    TestAliveReply();
    TestStateAndNotifications();
    TestAlive();
    TestAliveFailures();
    TestAliveDatagramFaults();
    TestState();
    TestNotifications();
    TestStateConfirmation();
    TestStop();
    TestAliveDelay();
    TestAliveThrottled();
    TestSteadyFrames();
    std::printf("online_presence_host: done, %d passed, %d failed\n", checks - failures, failures);
    return failures;
}
