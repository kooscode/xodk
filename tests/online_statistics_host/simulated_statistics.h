// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A statistics service for the statistics client to run against on the build machine (tests/online_statistics_host):
// it reads the write, read, enumerate and reset messages, keeps each user's entry on each board and answers reads and
// enumerations from them, a board ordered by the entries' ratings. It notes what it saw for the test to look at and
// has switches for the ways it can fail.

#pragma once

#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>
#include "online/statistics/statistics.h"
#include "simulated_presence.h"

namespace simulated {

// A stat as the service keeps it: its type and its value's bytes as they travel.
struct StoredStat {
    uint8_t type = 0;
    Bytes value;
};

struct StoredEntry {
    std::string name;      // the user's gamertag
    std::map<uint16_t, StoredStat> stats;
};

// A request as the service read it.
struct SeenStatisticsRequest {
    std::string path;
    Bytes body;
};

class StatisticsService {
public:
    // The reply to a request, for TunnelServer::answer.
    Bytes Answer(const SeenCall &request);

    // One stat as it travels: id, type, value bytes.
    static Bytes MakeStat(uint16_t id, uint8_t type, const Bytes &value);

    // The entries by title, board and user.
    std::map<std::tuple<uint32_t, uint32_t, uint64_t>, StoredEntry> entries;
    std::map<uint64_t, std::string> names;  // the gamertags an enumeration shows

    // Switches.
    uint32_t status = 200;
    std::vector<std::string> extraHeaders;
    bool reverseStats = false;               // a read's stats come in the opposite order of the request's
    std::function<void(Bytes *)> alterBody;  // changes a reply's body before it is sent

    std::vector<SeenStatisticsRequest> seen;
};

}  // namespace simulated
