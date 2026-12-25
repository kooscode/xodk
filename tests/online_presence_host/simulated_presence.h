// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The services behind a simulated gateway, for the service requests and the presence client to run against on the
// build machine (tests/online_presence_host): the service's end of the TCP connections that travel on the
// association (TunnelServer), which collects each HTTP request and answers it through a function the test sets, and a
// presence service (PresenceService) that reads the alive request's messages and answers them from a table of users.
// Each notes what it saw for the test to look at and has switches for the ways it can fail.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "online/presence/presence.h"
#include "online/services/services.h"

namespace simulated {

using namespace xodk::online;
using Bytes = std::vector<std::byte>;

// --- The connections' other end

// A segment as the server saw it.
struct SeenSegment {
    uint16_t sourcePort = 0;
    uint16_t destinationPort = 0;
    uint32_t sequenceNumber = 0;
    uint32_t acknowledgementNumber = 0;
    uint8_t dataOffset = 0;
    uint8_t flags = 0;
    uint16_t window = 0;
    Bytes data;
};

// An HTTP request as the server collected it.
struct SeenCall {
    uint16_t port = 0;                 // the service's port it came to
    std::string requestLine;
    std::vector<std::string> headers;  // each line without its line end, in the order sent
    Bytes body;
};

// The service's end of every connection the console opens.
class TunnelServer {
public:
    // Sends a segment to the console.
    std::function<void(const gateway::PacketContent &)> send;

    // Answers a request with the bytes of an HTTP reply.
    std::function<Bytes(const SeenCall &)> answer;

    // Takes a segment from the console; false when it is no TCP segment.
    bool Handle(const gateway::PacketContent &segment);

    // Sends everything the console has not acknowledged again, on every connection.
    void Retransmit();

    // Switches.
    bool silent = false;              // no segment is answered
    int ignoredSynchronizes = 0;      // the next SYNs that get no answer
    int ignoredDataSegments = 0;      // the next segments with data that are dropped unseen
    bool ignoreCloses = false;        // the console's FINs are dropped unseen
    bool refuseConnections = false;   // a SYN is answered with a reset
    bool resetAfterRequest = false;   // the request is answered with a reset
    bool closeWithoutReply = false;   // the request is answered with a FIN alone
    bool closeAfterReply = true;      // the reply's last segment carries the FIN
    bool nameSegmentSize = true;      // the SYN's answer has a maximum-segment-size option
    uint16_t segmentSize = 1304;      // the option's value, and the size of the reply's segments
    uint16_t window = 65535;
    int lostReplySegment = 0;         // n: the reply's n-th segment is lost the first time it is sent
    bool reverseReplySegments = false;  // the reply's segments go out last first

    std::vector<SeenSegment> segments;
    std::vector<SeenCall> requests;
    int resetsSeen = 0;

private:
    struct Connection {
        uint16_t consolePort = 0;
        uint16_t servicePort = 0;
        uint32_t initialSequenceNumber = 0;
        uint32_t receiveNext = 0;
        uint32_t sendBase = 0;           // the sequence number of the reply's first byte
        uint32_t acknowledged = 0;       // the console's highest acknowledgement
        Bytes received;
        Bytes reply;
        bool answered = false;
        bool finSent = false;
        bool consoleClosed = false;
        bool lostOnce = false;
    };

    void SendSegment(const Connection &connection, uint32_t sequenceNumber, uint8_t flags, std::span<const std::byte> data, bool withOption = false);
    void SendReply(Connection *connection, uint32_t fromSequenceNumber, bool first);
    [[nodiscard]] bool TakeRequest(Connection *connection);

    std::map<uint16_t, Connection> connections;  // by the console's port
    uint32_t nextInitialSequenceNumber = 0x70000000;
};

// --- HTTP replies

// An HTTP reply's bytes: the status line, a Content-Length unless left out, the extra header lines, the body.
Bytes MakeReply(uint32_t status, const Bytes &body, const std::vector<std::string> &extraHeaders = {}, bool withContentLength = true);

// --- The presence service

// What the service knows about a user.
struct ServiceUser {
    uint32_t code = 0;
    uint32_t friendsVersion = 0;
    std::vector<presence::Friend> friends;
    uint32_t muteVersion = 0;
    std::vector<uint64_t> mutedUsers;
};

// One message of an alive request as the service read it.
struct SeenAlive {
    presence::MessageHeader header;
    uint64_t userId = 0;
    uint16_t gamertagBytes = 0;
    Bytes consoleAddress;
    Bytes sessionId;
    Bytes sessionKey;
    uint32_t friendsVersion = 0;
    uint32_t muteVersion = 0;
    uint32_t titleId = 0;
    std::string gamertag;  // with its NUL
    bool zeroesAreZero = false;  // the two runs that hold nothing are zero
    Bytes whole;
};

// A message other than an alive record as the service read it: a user's change of the friends list, or a dequeue.
struct SeenMessage {
    std::string path;
    presence::MessageHeader header;
    Bytes whole;
};

class PresenceService {
public:
    // The reply to a request, for TunnelServer::answer.
    Bytes Answer(const SeenCall &request);

    // One user's record of an alive reply: the fields, the lists asked for, then padding zero bytes.
    static Bytes MakeRecord(uint32_t requestNumber, const ServiceUser &user, bool withFriends, bool withMutedUsers, uint32_t type = RECORD_TYPE,
                            size_t padding = 0);

    // The type of a reply's record: a console does not look at it.
    static constexpr uint32_t RECORD_TYPE = 0x80000401;

    std::map<uint64_t, ServiceUser> users;

    // Switches.
    uint32_t recordType = RECORD_TYPE;
    size_t recordPadding = 0;                // zero bytes after each record's fields and lists
    uint32_t status = 200;
    std::vector<std::string> extraHeaders;   // "X-Err: 80152005"
    bool withContentLength = true;
    bool reverseRecords = false;             // the reply's records in the opposite order of the request's
    std::function<void(Bytes *)> alterBody;  // changes the reply's body before it is sent

    // The items waiting in a user's queues, each as its data, and the notification words a dequeue's reply for the
    // user carries. A dequeue takes every item of its queue.
    std::map<std::pair<uint64_t, uint16_t>, std::vector<Bytes>> queues;
    std::map<uint64_t, Bytes> notificationWords;
    uint32_t dequeueCode = 0;                 // the result a dequeue's reply names
    std::function<void(Bytes *)> alterDequeue;  // changes a dequeue's reply before it is sent
    uint32_t changeStatus = 200;              // the status of the reply to a user's change
    std::vector<std::string> changeHeaders;

    std::vector<SeenAlive> seen;
    std::vector<SeenMessage> messages;
    int requestCount = 0;

private:
    Bytes AnswerMessage(const SeenCall &request, const presence::MessageHeader &header);
};

}  // namespace simulated
