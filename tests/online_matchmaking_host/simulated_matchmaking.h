// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A matchmaking service for the matchmaking client to run against on the build machine
// (tests/online_matchmaking_host): it reads the create, update, delete and search messages, keeps the sessions, chooses
// their ids and keys and answers a search with a record for each session of the title. It notes what it saw for the
// test to look at and has switches for the ways it can fail.

#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>
#include "online/matchmaking/matchmaking.h"
#include "simulated_presence.h"

namespace simulated {

// An attribute as the service read it or keeps it.
struct StoredAttribute {
    uint32_t id = 0;
    uint64_t integer = 0;
    Bytes bytes;  // a string's bytes as sent (with its NUL), or a blob's
};

// A message as the service read it.
struct SeenMatchMessage {
    std::string path;
    Bytes whole;
    uint32_t length = 0;
    Bytes sessionId;               // create, update, delete
    uint32_t titleId = 0;
    Bytes consoleAddress;          // create, update, search
    matchmaking::Slots slots;      // create, update
    uint32_t procedureIndex = 0;   // search
    uint16_t userCount = 0;        // search
    uint16_t natType = 0;          // search
    std::vector<uint32_t> offsets;
    std::vector<StoredAttribute> attributes;
};

struct StoredSession {
    Bytes sessionId;
    Bytes key;
    uint32_t titleId = 0;
    Bytes hostAddress;
    matchmaking::Slots slots;
    std::vector<StoredAttribute> attributes;
};

class MatchService {
public:
    // The reply to a request, for TunnelServer::answer.
    Bytes Answer(const SeenCall &request);

    // A search result's record for a session: its fixed part, the offsets and the attributes with only their type
    // bits as ids.
    static Bytes MakeRecord(const StoredSession &session);

    std::vector<StoredSession> sessions;

    // Switches.
    uint32_t status = 200;
    std::vector<std::string> extraHeaders;
    bool emptyHostReply = false;             // a create or an update is answered without a body
    std::function<void(Bytes *)> alterBody;  // changes a reply's body before it is sent

    std::vector<SeenMatchMessage> seen;

private:
    uint32_t counter = 0;
};

}  // namespace simulated
