// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A TCP connection's client end (RFC 9293) whose segments travel as protected packets (online/services/services.h):
// the packet carries the ports, the sequence and acknowledgement numbers, the data-offset and flags bytes and the
// window; there is no checksum, and a header's options are the first bytes of the packet's data. The console names
// 1304 bytes as its largest segment in the SYN's only option. What is not acknowledged goes out again after the
// retransmission time-out (a base of 3 s at first and of what the measured round trips give afterwards, at least 1 s,
// doubled by each repeat of a segment within 1 s to 8 s). A segment that is not acknowledged after five sends, and a
// connection that is not open 20 s after its first SYN, have timed out. What is on its way at once is held to the
// peer's window and to a congestion window (RFC 5681), and the fourth acknowledgement in a row that frees nothing sends
// the oldest segment again at once. What the peer sends is acknowledged at once when it is two segments, was pushed or
// came out of order, and within 200 ms otherwise.

#include "online/services/services.h"

#include <algorithm>

namespace xodk::online::services {

namespace {

constexpr uint8_t OPTION_END = 0;
constexpr uint8_t OPTION_NO_OPERATION = 1;
constexpr uint8_t OPTION_SEGMENT_SIZE = 2;
constexpr size_t SEGMENT_SIZE_OPTION_BYTES = 4;
constexpr size_t PLAIN_HEADER_BYTES = 20;

// True when sequence number first comes before second, in the 32-bit circle of RFC 9293 section 3.4.
bool IsBefore(uint32_t first, uint32_t second)
{
    return static_cast<int32_t>(first - second) < 0;
}

// The bytes of options a header with this data-offset byte has, or -1 for an offset below a plain header's.
int GetOptionBytes(uint8_t dataOffset)
{
    int headerBytes = (dataOffset >> 4) * 4;
    return headerBytes < static_cast<int>(PLAIN_HEADER_BYTES) ? -1 : headerBytes - static_cast<int>(PLAIN_HEADER_BYTES);
}

// The largest segment the peer takes, from the options of its SYN: what its maximum-segment-size option says, or the
// default without one.
size_t ReadSegmentSize(std::span<const std::byte> options)
{
    size_t position = 0;
    while (position < options.size()) {
        uint8_t kind = std::to_integer<uint8_t>(options[position]);
        if (kind == OPTION_END)
            break;
        if (kind == OPTION_NO_OPERATION) {
            position++;
            continue;
        }
        if (position + 1 >= options.size())
            break;
        size_t length = std::to_integer<uint8_t>(options[position + 1]);
        if (length < 2 || position + length > options.size())
            break;
        if (kind == OPTION_SEGMENT_SIZE && length == SEGMENT_SIZE_OPTION_BYTES)
            return static_cast<size_t>(std::to_integer<unsigned>(options[position + 2]) << 8 | std::to_integer<unsigned>(options[position + 3]));
        position += length;
    }
    return DEFAULT_SEGMENT_BYTES;
}

}  // namespace

const char *DescribeConnectionState(ConnectionState state)
{
    switch (state) {
    case ConnectionState::IDLE:
        return "not opened";
    case ConnectionState::CONNECTING:
        return "connecting";
    case ConnectionState::OPEN:
        return "open";
    case ConnectionState::CLOSING:
        return "closing";
    case ConnectionState::CLOSED:
        return "closed";
    case ConnectionState::REFUSED:
        return "refused";
    case ConnectionState::RESET:
        return "reset by the service";
    case ConnectionState::ABORTED:
        return "reset by the console";
    case ConnectionState::TIMED_OUT:
        return "timed out";
    case ConnectionState::LINK_DOWN:
        return "the association is gone";
    }
    return "unknown";
}

// --- Sending

// One segment. An association that is gone ends the connection; any other failure to send is a lost segment.
void Connection::SendSegment(uint32_t sequenceNumber, uint8_t flags, std::span<const std::byte> data)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::TCP;
    content.sourcePort = settings.localPort;
    content.destinationPort = settings.remotePort;
    content.tcp.sequenceNumber = sequenceNumber;
    content.tcp.acknowledgementNumber = (flags & TCP_FLAG_ACK) != 0 ? receiveNext : 0;
    content.tcp.dataOffset = (flags & TCP_FLAG_SYN) != 0 ? TCP_OFFSET_WITH_SEGMENT_SIZE : TCP_OFFSET_PLAIN;
    content.tcp.flags = flags;
    content.tcp.window = settings.receiveWindow;
    content.data = data;
    segmentCount++;
    // Every segment with the acknowledgement flag acknowledges what has arrived.
    if ((flags & TCP_FLAG_ACK) != 0) {
        acknowledgementDue = false;
        unacknowledgedReceived = 0;
    }
    if (link->SendPacket(content) == gateway::Result::INVALID_PARAMETER)
        state = ConnectionState::LINK_DOWN;
}

// The SYN, whose data is its one option: the largest segment the console takes.
void Connection::SendSynchronize()
{
    std::array<std::byte, SEGMENT_SIZE_OPTION_BYTES> option = {std::byte{OPTION_SEGMENT_SIZE}, std::byte{SEGMENT_SIZE_OPTION_BYTES},
                                                               static_cast<std::byte>(MAXIMUM_SEGMENT_BYTES >> 8),
                                                               static_cast<std::byte>(MAXIMUM_SEGMENT_BYTES & 0xFF)};
    SendSegment(settings.initialSequenceNumber, TCP_FLAG_SYN, option);
}

// count bytes of the stream from the byte with this sequence number on, pushed when they end the stream.
void Connection::SendStream(uint32_t sequenceNumber, size_t count)
{
    size_t offset = sequenceNumber - (settings.initialSequenceNumber + 1);
    size_t copied = 0;
    size_t partStart = 0;
    for (std::span<const std::byte> part : parts) {
        if (offset + copied < partStart + part.size() && copied < count) {
            size_t from = offset + copied - partStart;
            size_t take = std::min(count - copied, part.size() - from);
            std::copy_n(part.begin() + from, take, segmentBuffer.begin() + copied);
            copied += take;
        }
        partStart += part.size();
    }
    uint8_t flags = offset + count == streamBytes ? TCP_FLAG_ACK | TCP_FLAG_PSH : TCP_FLAG_ACK;
    SendSegment(sequenceNumber, flags, std::span(segmentBuffer).first(copied));
}

// Sends what the peer's window lets through of the stream not sent yet, then the FIN when the close was asked for.
// True when a segment went out, each of which acknowledges what has arrived.
bool Connection::SendPending(Milliseconds now)
{
    bool sent = false;
    uint32_t streamEnd = settings.initialSequenceNumber + 1 + static_cast<uint32_t>(streamBytes);
    // The stream goes out in segments of the segment size and a shorter last one. A segment is never split: one that
    // the peer's window and the congestion window leave no room for waits whole for an acknowledgement to make room.
    uint32_t window = std::min(peerWindow, congestionWindow);
    while (state == ConnectionState::OPEN && IsBefore(sendNext, streamEnd)) {
        size_t count = std::min<size_t>(segmentBytes, streamEnd - sendNext);
        uint32_t onItsWay = sendNext - sendUnacknowledged;
        if (onItsWay > window || window - onItsWay < count) {
            // With something unacknowledged an acknowledgement will make room; with nothing, a timer sends the segment
            // whole whatever the window says.
            if (onItsWay == 0 && !isProbing) {
                isProbing = true;
                probeSends = 0;
                probeAt = now + std::max(WINDOW_PROBE_PERIOD, std::clamp(baseTimeout, MINIMUM_RETRANSMISSION_TIMEOUT, MAXIMUM_RETRANSMISSION_TIMEOUT));
            }
            break;
        }
        isProbing = false;
        SendStream(sendNext, count);
        if (!isTiming) {
            isTiming = true;
            timedSequenceNumber = sendNext + static_cast<uint32_t>(count);
            timedAt = now;
        }
        sendNext += static_cast<uint32_t>(count);
        NoteFirstSend(sendNext, now);
        sent = true;
    }
    if (state == ConnectionState::OPEN && closeRequested && !finSent && sendNext == streamEnd) {
        SendSegment(sendNext, TCP_FLAG_FIN | TCP_FLAG_ACK, {});
        sendNext++;
        NoteFirstSend(sendNext, now);
        finSent = true;
        sent = true;
        if (state == ConnectionState::OPEN)
            state = ConnectionState::CLOSING;
    }
    if (sent && !timerArmed) {
        timerArmed = true;
        oldestSendCount = 1;
        retransmitAt = now + GetSegmentTimeout();
    }
    return sent;
}

// The connection has timed out: the peer is told with a reset when the connection was open.
void Connection::TimeOut()
{
    if (state != ConnectionState::CONNECTING)
        SendSegment(sendNext, TCP_FLAG_RST | TCP_FLAG_ACK, {});
    state = ConnectionState::TIMED_OUT;
    timerArmed = false;
}

// The segment the peer's window holds back goes out whole: the first time it then counts as sent, and after five
// sends that no acknowledgement answered the connection has timed out. The timer between the sends is the
// retransmission time-out doubled by each earlier send, between 5 s and 8 s. The congestion window stays as it is.
void Connection::SendWindowProbe(Milliseconds now)
{
    if (probeSends >= MAXIMUM_SEGMENT_SENDS) {
        TimeOut();
        return;
    }
    uint32_t streamEnd = settings.initialSequenceNumber + 1 + static_cast<uint32_t>(streamBytes);
    size_t count = std::min<size_t>(segmentBytes, streamEnd - sendUnacknowledged);
    SendStream(sendUnacknowledged, count);
    if (sendNext == sendUnacknowledged) {
        sendNext += static_cast<uint32_t>(count);
        NoteFirstSend(sendNext, now);
    } else {
        retransmissionCount++;
    }
    Milliseconds timeout = baseTimeout * (int64_t{1} << std::min<uint32_t>(probeSends, 8));
    probeSends++;
    probeAt = now + std::clamp(timeout, WINDOW_PROBE_PERIOD, MAXIMUM_RETRANSMISSION_TIMEOUT);
    timerArmed = false;
}

// A loss: the threshold becomes half of what is unacknowledged, at least two segments.
void Connection::ShrinkWindow()
{
    uint32_t segment = static_cast<uint32_t>(segmentBytes);
    congestionThreshold = std::max((sendNext - sendUnacknowledged) / 2, INITIAL_WINDOW_SEGMENTS * segment);
}

void Connection::SendAcknowledgement()
{
    SendSegment(sendNext, TCP_FLAG_ACK, {});
}

// Sends the oldest unacknowledged segment again and doubles the time-out, or gives the connection up when the segment
// has gone out as often as it may. A repeated segment's round trip says nothing, so the measurement under way is
// dropped (RFC 6298 section 3).
void Connection::Retransmit(Milliseconds now)
{
    if (oldestSendCount >= MAXIMUM_SEGMENT_SENDS) {
        TimeOut();
        return;
    }
    uint32_t streamEnd = settings.initialSequenceNumber + 1 + static_cast<uint32_t>(streamBytes);
    if (state == ConnectionState::CONNECTING)
        SendSynchronize();
    else if (IsBefore(sendUnacknowledged, streamEnd))
        SendStream(sendUnacknowledged, std::min<size_t>(segmentBytes, streamEnd - sendUnacknowledged));
    else
        SendSegment(sendUnacknowledged, TCP_FLAG_FIN | TCP_FLAG_ACK, {});
    retransmissionCount++;
    oldestSendCount++;
    isTiming = false;
    retransmitAt = now + GetSegmentTimeout();
    // After a time-out one segment at a time goes out until acknowledgements open the window again.
    if (state != ConnectionState::CONNECTING) {
        ShrinkWindow();
        congestionWindow = static_cast<uint32_t>(segmentBytes);
        idleAcknowledgements = 0;
    }
}

// --- The course of a connection

void Connection::Open(PacketLink *packetLink, const ConnectionSettings &connectionSettings, std::span<const std::byte> first,
                      std::span<const std::byte> second, Milliseconds now)
{
    *this = Connection{};
    link = packetLink;
    settings = connectionSettings;
    parts = {first, second};
    streamBytes = first.size() + second.size();
    sendUnacknowledged = settings.initialSequenceNumber;
    sendNext = settings.initialSequenceNumber + 1;
    state = ConnectionState::CONNECTING;
    SendSynchronize();
    isTiming = true;
    timedSequenceNumber = sendNext;
    timedAt = now;
    timerArmed = true;
    oldestSendCount = 1;
    retransmitAt = now + GetSegmentTimeout();
    connectDeadline = now + CONNECT_TIMEOUT;
}

bool Connection::IsOwnSegment(const gateway::PacketContent &content) const
{
    return state != ConnectionState::IDLE && content.transport == gateway::Transport::TCP && content.sourcePort == settings.remotePort &&
           content.destinationPort == settings.localPort;
}

// Takes a measured round trip into the base, in whole ticks: the first sample sets the smoothed round trip (kept
// times 8) and its deviation (kept times 4), later ones move both by the sample's distance from the mean; the base is
// the mean plus the deviation, at least 1 s.
void Connection::MeasureRoundTrip(Milliseconds roundTrip)
{
    int64_t sample = roundTrip / TIMER_TICK;
    if (!hasRoundTrip) {
        hasRoundTrip = true;
        smoothedTicks = sample == 0 ? 1 : 8 * sample;
        deviationTicks = sample == 0 ? 1 : 2 * sample;
    } else {
        int64_t distance = sample - smoothedTicks / 8;
        smoothedTicks = std::max<int64_t>(smoothedTicks + distance, 1);
        deviationTicks = std::max<int64_t>(deviationTicks - deviationTicks / 4 + (distance < 0 ? -distance : distance), 1);
    }
    baseTimeout = std::max(TIMER_TICK * (smoothedTicks / 8 + deviationTicks), MINIMUM_RETRANSMISSION_TIMEOUT);
}

// The timer of the oldest unacknowledged segment after its latest send: the base, doubled for each send before it.
Milliseconds Connection::GetSegmentTimeout() const
{
    uint32_t doublings = oldestSendCount > 0 ? oldestSendCount - 1 : 0;
    Milliseconds timeout = baseTimeout * (int64_t{1} << std::min<uint32_t>(doublings, 8));
    return std::clamp(timeout, MINIMUM_RETRANSMISSION_TIMEOUT, MAXIMUM_RETRANSMISSION_TIMEOUT);
}

// Notes when the stream up to sequenceEnd was first sent. With every place taken the newest note stretches.
void Connection::NoteFirstSend(uint32_t sequenceEnd, Milliseconds now)
{
    if (sendMarkCount > 0 && (sendMarks[sendMarkCount - 1].sentAt == now || sendMarkCount == SEND_MARKS)) {
        sendMarks[sendMarkCount - 1].sequenceEnd = sequenceEnd;
        return;
    }
    sendMarks[sendMarkCount] = SendMark{sequenceEnd, now};
    sendMarkCount++;
}

// An acknowledgement of something new: what it covers needs no repeat. The timer of what is still unacknowledged
// runs from when that was first sent.
void Connection::TakeAcknowledgement(uint32_t acknowledgementNumber, Milliseconds now)
{
    if (!IsBefore(sendUnacknowledged, acknowledgementNumber) || IsBefore(sendNext, acknowledgementNumber))
        return;
    sendUnacknowledged = acknowledgementNumber;
    // The first acknowledgement that frees a segment after a fast retransmission sets the window back to the threshold.
    if (idleAcknowledgements >= FAST_RETRANSMISSION_ACKNOWLEDGEMENTS)
        congestionWindow = congestionThreshold;
    idleAcknowledgements = 0;
    if (isTiming && !IsBefore(acknowledgementNumber, timedSequenceNumber)) {
        isTiming = false;
        MeasureRoundTrip(now - timedAt);
    }
    size_t covered = 0;
    while (covered < sendMarkCount && !IsBefore(acknowledgementNumber, sendMarks[covered].sequenceEnd))
        covered++;
    std::copy(sendMarks.begin() + covered, sendMarks.begin() + sendMarkCount, sendMarks.begin());
    sendMarkCount -= covered;
    timerArmed = sendUnacknowledged != sendNext && !isProbing;
    oldestSendCount = 1;
    Milliseconds firstSent = sendMarkCount > 0 ? sendMarks[0].sentAt : now;
    retransmitAt = firstSent + GetSegmentTimeout();
}

// Where the oldest unacknowledged segment ends: a segment of the stream, or the FIN after it.
uint32_t Connection::GetOldestSegmentEnd() const
{
    uint32_t streamEnd = settings.initialSequenceNumber + 1 + static_cast<uint32_t>(streamBytes);
    if (!IsBefore(sendUnacknowledged, streamEnd))
        return sendUnacknowledged + 1;
    return sendUnacknowledged + static_cast<uint32_t>(std::min<size_t>(segmentBytes, streamEnd - sendUnacknowledged));
}

// The connection is closed once the peer's FIN has come and the console's is acknowledged.
void Connection::FinishClose()
{
    if (state == ConnectionState::CLOSING && peerClosed && sendUnacknowledged == sendNext) {
        state = ConnectionState::CLOSED;
        timerArmed = false;
    }
}

void Connection::HandleSegment(const gateway::PacketContent &content, Milliseconds now, std::span<const std::byte> *received)
{
    *received = {};
    if (!IsActive() || !IsOwnSegment(content))
        return;
    uint8_t flags = content.tcp.flags;
    int optionBytes = GetOptionBytes(content.tcp.dataOffset);
    if (optionBytes < 0 || static_cast<size_t>(optionBytes) > content.data.size())
        return;
    std::span<const std::byte> options = content.data.first(static_cast<size_t>(optionBytes));
    std::span<const std::byte> payload = content.data.subspan(static_cast<size_t>(optionBytes));
    bool acknowledges = (flags & TCP_FLAG_ACK) != 0;

    if (state == ConnectionState::CONNECTING) {
        // Only an answer to the SYN counts: a reset refuses the connection, a SYN with the acknowledgement opens it.
        if (!acknowledges || content.tcp.acknowledgementNumber != sendNext)
            return;
        if ((flags & TCP_FLAG_RST) != 0) {
            state = ConnectionState::REFUSED;
            timerArmed = false;
            return;
        }
        if ((flags & TCP_FLAG_SYN) == 0)
            return;
        receiveNext = content.tcp.sequenceNumber + 1;
        segmentBytes = std::clamp<size_t>(ReadSegmentSize(options), 1, MAXIMUM_SEGMENT_BYTES);
        peerWindow = content.tcp.window;
        state = ConnectionState::OPEN;
        TakeAcknowledgement(content.tcp.acknowledgementNumber, now);
        // The window starts at two segments, and the threshold at the window the peer first advertised.
        uint32_t segment = static_cast<uint32_t>(segmentBytes);
        congestionWindow = INITIAL_WINDOW_SEGMENTS * segment;
        congestionThreshold = std::max<uint32_t>(peerWindow, INITIAL_WINDOW_SEGMENTS * segment);
        if (!SendPending(now))
            SendAcknowledgement();
        return;
    }

    if ((flags & TCP_FLAG_RST) != 0) {
        // A reset counts only at the sequence number expected next (RFC 9293 section 3.10.7.4).
        if (content.tcp.sequenceNumber == receiveNext) {
            state = ConnectionState::RESET;
            timerArmed = false;
        }
        return;
    }
    if ((flags & TCP_FLAG_SYN) != 0) {
        // The peer's SYN again: the acknowledgement of it was lost.
        SendAcknowledgement();
        return;
    }
    if (!acknowledges)
        return;
    bool closes = (flags & TCP_FLAG_FIN) != 0;
    bool carries = !payload.empty() || closes;
    uint32_t acknowledged = content.tcp.acknowledgementNumber;
    bool acceptable = !IsBefore(acknowledged, sendUnacknowledged) && !IsBefore(sendNext, acknowledged);
    if (acceptable) {
        uint32_t segment = static_cast<uint32_t>(segmentBytes);
        bool inFastMode = idleAcknowledgements >= FAST_RETRANSMISSION_ACKNOWLEDGEMENTS;
        // An acknowledgement frees a segment when it covers the oldest one whole; one that ends inside a segment frees
        // nothing and moves nothing.
        bool frees = sendUnacknowledged != sendNext && !IsBefore(acknowledged, GetOldestSegmentEnd());
        if (!inFastMode) {
            // Every acceptable acknowledgement opens the congestion window, whether it frees a segment or not: by a
            // segment below the threshold, by a fraction of one from it on.
            if (congestionWindow < congestionThreshold)
                congestionWindow += segment;
            else
                congestionWindow += std::max<uint32_t>(segment * segment / congestionWindow, 1);
            congestionWindow = std::min(congestionWindow, MAXIMUM_CONGESTION_WINDOW);
        }
        if (frees) {
            isProbing = false;
            TakeAcknowledgement(acknowledged, now);
        } else if (isProbing) {
            // A peer that keeps answering a held-back segment without taking it is not given up.
            if (probeSends >= MAXIMUM_SEGMENT_SENDS - 1)
                probeSends--;
        } else if (sendUnacknowledged != sendNext) {
            // The fourth acknowledgement in a row that frees nothing sends the oldest segment again at once, and each
            // one after it lets one more segment out.
            idleAcknowledgements++;
            if (idleAcknowledgements == FAST_RETRANSMISSION_ACKNOWLEDGEMENTS) {
                uint32_t streamEnd = settings.initialSequenceNumber + 1 + static_cast<uint32_t>(streamBytes);
                ShrinkWindow();
                congestionWindow = congestionThreshold + 3 * segment;
                if (IsBefore(sendUnacknowledged, streamEnd))
                    SendStream(sendUnacknowledged, std::min<size_t>(segmentBytes, streamEnd - sendUnacknowledged));
                else
                    SendSegment(sendUnacknowledged, TCP_FLAG_FIN | TCP_FLAG_ACK, {});
                retransmissionCount++;
            } else if (idleAcknowledgements > FAST_RETRANSMISSION_ACKNOWLEDGEMENTS) {
                congestionWindow = std::min(congestionWindow + segment, MAXIMUM_CONGESTION_WINDOW);
            }
        }
        peerWindow = content.tcp.window;
        // A window that has room for the held-back segment ends the probing: the segment goes out by the usual path,
        // again and at once when the timer had sent it already.
        if (isProbing && peerWindow >= GetOldestSegmentEnd() - sendUnacknowledged) {
            isProbing = false;
            if (probeSends > 0) {
                sendNext = sendUnacknowledged;
                sendMarkCount = 0;
                timerArmed = false;
            }
        }
    }

    // The peer's stream: what continues it is taken; what repeats it or leaves a gap is answered at once with the
    // acknowledgement of what has arrived, which makes the peer send the missing part.
    uint32_t known = receiveNext - content.tcp.sequenceNumber;
    bool inOrder = carries && !IsBefore(receiveNext, content.tcp.sequenceNumber) && known <= payload.size() && !peerClosed;
    if (inOrder) {
        *received = payload.subspan(known);
        receiveNext += static_cast<uint32_t>(received->size());
        unacknowledgedReceived += static_cast<uint32_t>(received->size());
        if (closes) {
            receiveNext++;
            peerClosed = true;
        }
    }
    bool sent = SendPending(now);
    if (carries && !sent) {
        // Two segments' worth, a push, the peer's close and anything out of order are acknowledged at once; the rest
        // within the delay.
        bool atOnce = !inOrder || received->empty() || closes || (flags & TCP_FLAG_PSH) != 0 ||
                      unacknowledgedReceived >= 2 * MAXIMUM_SEGMENT_BYTES;
        if (atOnce) {
            SendAcknowledgement();
        } else if (!acknowledgementDue) {
            acknowledgementDue = true;
            acknowledgeAt = now + ACKNOWLEDGEMENT_DELAY;
        }
    }
    FinishClose();
}

void Connection::Update(Milliseconds now)
{
    if (state == ConnectionState::CONNECTING && now >= connectDeadline)
        TimeOut();
    else if (IsActive() && isProbing && now >= probeAt)
        SendWindowProbe(now);
    else if (IsActive() && timerArmed && now >= retransmitAt)
        Retransmit(now);
    if (IsActive() && acknowledgementDue && now >= acknowledgeAt)
        SendAcknowledgement();
}

void Connection::Close(Milliseconds now)
{
    closeRequested = true;
    if (state == ConnectionState::OPEN)
        static_cast<void>(SendPending(now));
}

void Connection::Abort()
{
    if (!IsActive())
        return;
    if (state != ConnectionState::CONNECTING)
        SendSegment(sendNext, TCP_FLAG_RST | TCP_FLAG_ACK, {});
    state = ConnectionState::ABORTED;
    timerArmed = false;
}

ConnectionState Connection::GetState() const
{
    return state;
}

uint16_t Connection::GetLocalPort() const
{
    return settings.localPort;
}

bool Connection::IsActive() const
{
    return state == ConnectionState::CONNECTING || state == ConnectionState::OPEN || state == ConnectionState::CLOSING;
}

bool Connection::IsPeerClosed() const
{
    return peerClosed;
}

uint32_t Connection::GetSegmentCount() const
{
    return segmentCount;
}

uint32_t Connection::GetRetransmissionCount() const
{
    return retransmissionCount;
}

}  // namespace xodk::online::services
