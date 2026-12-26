// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Measuring the connection to a session's host before joining it. A host that listens answers probes for its session;
// a console that searched sends them to the hosts it found, with nothing but each result's address, id and key, and
// gets for each host a round-trip time, an estimate of the bandwidth each way and the block of data the host's title
// publishes (a map's name, a player count: whatever the title put there).
//
//     probe            a pair of datagrams sent back to back, or a single request for the host's data. It carries the
//                      lookup's id, the host's number in the lookup, a probe number that rises, the session's id, the
//                      host's address encrypted under the session's cipher key, and a tag under its authentication key
//     reply            to a pair, a pair: each says how long the host held its probe, the second also how far apart
//                      the two probes arrived; to a data request (or to anything, from a listener that is disabled),
//                      one reply with the data, encrypted
//
// The time between the two probes of a pair as they arrive gives the bandwidth towards the host, the time between the
// two replies the bandwidth back, and the round trip is the time to a reply less the time the host held the probe.
// Both ends pace what they send to a rate in bits per second. A host that does not answer the first probe is asked,
// through the two gateways, to open its NAT (online/sessions/sessions.h).
//
//     sessions::Quality quality(&peers, {&logon, &transport, &environment});
//     quality.Listen(sessionId, data, 0, sessions::LISTEN_ENABLE | sessions::LISTEN_SET_DATA);        // the host
//     quality.StartLookup(targets, 8, 0, &lookup);                                                    // the searcher
//     // each frame, after peers.Update(now): quality.Update(now);
//     // quality.GetPendingCount(lookup) == 0: quality.GetInfo(lookup, index)
//
// Quality has no thread and never waits. Two lookups of eight hosts each can run at a time; a registered session has
// one listener. Not built: system-link hosts and gateway targets (both are done at once, with nothing measured). Two
// things the stock library does are not determined and are left out by name: the flag for a lookup that is partly
// complete is never set, and a direction with no measured gap between a pair's packets reads as 0 bits per second.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include "online/sessions/peers.h"

namespace xodk::online::sessions {

// --- The messages

inline constexpr size_t PROBE_ENTRY_BYTES = 78;
inline constexpr size_t PROBE_DATAGRAM_BYTES = gateway::EXCHANGE_MARKER_BYTES + PROBE_ENTRY_BYTES;
inline constexpr size_t QUALITY_REPLY_ENTRY_BYTES = 39;
inline constexpr size_t SEALED_TARGET_BYTES = 40;
// The most data a listener publishes.
inline constexpr size_t MAXIMUM_QUALITY_DATA_BYTES = 256;
inline constexpr size_t MAXIMUM_QUALITY_REPLY_BYTES = gateway::EXCHANGE_MARKER_BYTES + QUALITY_REPLY_ENTRY_BYTES + MAXIMUM_QUALITY_DATA_BYTES;

inline constexpr uint8_t PROBE_SECOND = 0x01;        // the second datagram of a pair
inline constexpr uint8_t PROBE_DATA_REQUEST = 0x02;
inline constexpr uint8_t REPLY_SECOND = 0x01;        // the second reply of a pair
inline constexpr uint8_t REPLY_DATA = 0x04;          // the reply that carries the listener's data
inline constexpr uint8_t REPLY_NO_DATA = 0x08;       // in a pair's second reply: the listener holds no data
inline constexpr uint8_t REPLY_DISABLED = 0x10;

using SealedTarget = std::array<std::byte, SEALED_TARGET_BYTES>;

// A host's address followed by four zero bytes, encrypted under the session's cipher key with the lookup's id as the
// initialization vector. False when the cipher could not run.
[[nodiscard]] bool SealProbeTarget(const RegistrationKeys &keys, const Nonce &lookupId, const ConsoleAddress &target, SealedTarget *sealed);

// The address a probe is for; false when the four bytes after it do not decrypt to zero.
[[nodiscard]] bool OpenProbeTarget(const RegistrationKeys &keys, const Nonce &lookupId, const SealedTarget &sealed, ConsoleAddress *target);

struct ProbeFields {
    Nonce lookupId{};
    uint16_t targetIndex = 0;
    uint8_t probeNumber = 0;
    uint8_t flags = 0;
    SessionId sessionId{};
    SealedTarget sealedTarget{};
};

// A probe as a datagram (PROBE_DATAGRAM_BYTES), with its tag.
[[nodiscard]] gateway::Result BuildProbe(const ProbeFields &fields, const RegistrationKeys &keys, std::span<std::byte> output, size_t *size);

// Reads a probe from its entry and what follows it in the datagram: MALFORMED when either is shorter than a probe.
[[nodiscard]] gateway::Result ParseProbe(std::span<const std::byte> entryAndRest, ProbeFields *fields);

// True when the probe's tag is right: it covers what lies before it and anything that follows it.
[[nodiscard]] bool IsProbeAuthentic(std::span<const std::byte> entryAndRest, const RegistrationKeys &keys);

struct QualityReplyFields {
    Nonce lookupId{};
    uint16_t targetIndex = 0;
    uint8_t probeNumber = 0;
    uint8_t flags = 0;
    uint32_t heldMicroseconds = 0;  // from the probe's arrival to the reply
    uint32_t gapMicroseconds = 0;   // between the two probes of a pair, in the second reply
};

// A reply as a datagram, with data (at most MAXIMUM_QUALITY_DATA_BYTES; only in a data reply) padded with zero bytes
// to a whole number of blocks and encrypted, and its tag.
[[nodiscard]] gateway::Result BuildQualityReply(const QualityReplyFields &fields, std::span<const std::byte> data, const RegistrationKeys &keys,
                                                std::span<std::byte> output, size_t *size);

struct QualityReply {
    QualityReplyFields fields;
    uint8_t padBytes = 0;
    std::span<const std::byte> entry;       // the whole entry, inside the datagram
    std::span<const std::byte> sealedData;  // inside the datagram
};

// Reads a reply's clear part and checks its lengths: MALFORMED for an entry shorter than a reply, pad bytes without a
// data reply or more than seven, a data block that is not whole blocks, is shorter than its pad or longer than a
// listener's data can be, and any data block outside a data reply.
[[nodiscard]] gateway::Result ParseQualityReply(std::span<const std::byte> entryAndRest, QualityReply *reply);

// Checks the reply's tag and decrypts its data into data (at least sealedData's size), whose first *dataBytes bytes are
// the listener's. AUTHENTICATION_FAILED for a wrong tag.
[[nodiscard]] gateway::Result OpenQualityReply(const QualityReply &reply, const RegistrationKeys &keys, std::span<std::byte> data, size_t *dataBytes);

// --- The figures

inline constexpr uint32_t MAXIMUM_BANDWIDTH = 100'000'000;
inline constexpr uint32_t MINIMUM_BANDWIDTH = 4'000;
inline constexpr uint16_t NO_ROUND_TRIP = 0xFFFF;
// The bits a probe and a reply between consoles count as, in the pacing and in the bandwidth estimate.
inline constexpr uint32_t PROBE_BITS = 1088;
inline constexpr uint32_t REPLY_BITS = 776;

// The bandwidth a list of gaps between a pair's packets gives, each in microseconds (gaps of 0 are left out): each
// gap makes a sample of packetBits over the gap, at most 10 000 000; one or two samples give their median; three or
// more are sorted and cut into groups (a sample starts a group when it is 5 000 or more above the group's first), and
// the group that lies nearest to all the others, weighted by their sizes, gives its mean. 0 without a sample. gaps is
// used as working memory.
[[nodiscard]] uint32_t EstimateBandwidth(std::span<uint32_t> gaps, uint32_t packetBits);

// The smallest and the median of the round-trip samples that are not 0, in milliseconds (rounded, at most 0xFFFF);
// NO_ROUND_TRIP for both without one. samples is used as working memory.
void SummarizeRoundTrips(std::span<uint32_t> samples, uint16_t *minimumMilliseconds, uint16_t *medianMilliseconds);

// --- The listener

inline constexpr uint32_t LISTEN_ENABLE = 0x01;
inline constexpr uint32_t LISTEN_DISABLE = 0x02;
inline constexpr uint32_t LISTEN_SET_DATA = 0x04;
inline constexpr uint32_t LISTEN_SET_RATE = 0x08;
inline constexpr uint32_t LISTEN_RELEASE = 0x10;

inline constexpr uint32_t DEFAULT_LISTEN_RATE = 32'000;
inline constexpr uint32_t DEFAULT_LOOKUP_RATE = 64'000;
inline constexpr size_t LISTENER_SLOTS = 8;

// --- The lookup

inline constexpr size_t MAXIMUM_LOOKUPS = 2;
inline constexpr size_t MAXIMUM_LOOKUP_TARGETS = 8;
inline constexpr uint32_t MAXIMUM_PROBES = 64;
// Beyond the probes wanted, the pairs a lookup may spend on one host.
inline constexpr uint32_t EXTRA_PROBES = 5;
inline constexpr uint32_t PROBE_RETRIES = 3;
inline constexpr uint32_t PROBE_TIMEOUT_SECONDS = 2;

inline constexpr uint8_t INFO_COMPLETE = 0x01;          // the host is done with
inline constexpr uint8_t INFO_TARGET_CONTACTED = 0x02;  // the host answered
inline constexpr uint8_t INFO_TARGET_DISABLED = 0x04;   // its listener is disabled
inline constexpr uint8_t INFO_DATA_RECEIVED = 0x08;     // data and dataBytes hold the host's data

struct LookupTarget {
    ConsoleAddress address{};
    SessionId sessionId{};
    SessionKey sessionKey{};
};

struct QualityInfo {
    uint8_t flags = 0;
    uint8_t probesSent = 0;
    uint8_t probesReceived = 0;  // pairs whose two replies both arrived
    uint16_t dataBytes = 0;
    std::array<std::byte, MAXIMUM_QUALITY_DATA_BYTES> data{};
    uint16_t minimumRoundTripMilliseconds = 0;
    uint16_t medianRoundTripMilliseconds = 0;
    uint32_t upstreamBitsPerSecond = 0;    // towards the host
    uint32_t downstreamBitsPerSecond = 0;  // from the host
};

// A lookup's number, for the calls below.
using LookupHandle = size_t;
inline constexpr LookupHandle NO_LOOKUP = MAXIMUM_LOOKUPS;

class Quality final : public QualityHandler {
public:
    // The Peers and the interfaces outlive the Quality, which takes the stack's probes and replies until it is
    // destroyed.
    Quality(Peers *peers, const PeerInterfaces &interfaces);
    ~Quality() override;
    Quality(const Quality &) = delete;
    Quality &operator=(const Quality &) = delete;

    // The listener of a registered session (INVALID_ARGUMENT for one that is not). The first call makes it: no data,
    // DEFAULT_LISTEN_RATE, disabled; NO_BUFFERS when none is free. LISTEN_RELEASE frees it and nothing else is looked
    // at. Otherwise, in this order: LISTEN_SET_RATE sets the rate, limited to 4 000..100 000 000 bits per second (0
    // gives 4 000); LISTEN_SET_DATA copies data, cut to MAXIMUM_QUALITY_DATA_BYTES; LISTEN_ENABLE enables it, and
    // LISTEN_DISABLE without LISTEN_ENABLE disables it.
    [[nodiscard]] Result Listen(const SessionId &sessionId, std::span<const std::byte> data, uint32_t bitsPerSecond, uint32_t flags);

    // Starts a lookup of the targets with this many probe pairs each (at most MAXIMUM_PROBES; 0 asks for the hosts'
    // data alone) at a rate in bits per second (limited like a listener's; 0 gives DEFAULT_LOOKUP_RATE). NO_BUFFERS
    // when MAXIMUM_LOOKUPS run or there are more than MAXIMUM_LOOKUP_TARGETS targets.
    [[nodiscard]] Result StartLookup(std::span<const LookupTarget> targets, uint32_t probes, uint32_t bitsPerSecond, LookupHandle *lookup);

    // The targets of a lookup that are not done with yet; 0 for a lookup that does not run.
    [[nodiscard]] size_t GetPendingCount(LookupHandle lookup) const;

    // What is known of a target, complete once it has INFO_COMPLETE; null for a target or a lookup that does not exist.
    [[nodiscard]] const QualityInfo *GetInfo(LookupHandle lookup, size_t targetIndex) const;

    // Ends a lookup and frees its number.
    void ReleaseLookup(LookupHandle lookup);

    // One step, once a frame after Peers::Update: the replies and probes whose turn has come, and the time-outs.
    void Update(Milliseconds now);

    // For logs and tests.
    [[nodiscard]] uint32_t GetSentProbeCount() const;      // datagrams
    [[nodiscard]] uint32_t GetSentReplyCount() const;      // datagrams
    [[nodiscard]] uint32_t GetSentNATRequestCount() const;
    [[nodiscard]] uint32_t GetDroppedCount() const;        // probes and replies that failed a check

    // QualityHandler
    void HandleQualityEntry(uint16_t type, std::span<const std::byte> entryAndRest, const logon::Endpoint &from, uint64_t receivedMicroseconds,
                            Milliseconds now) override;
    void HandleNATReply(const NATEntry &entry, std::span<const std::byte> wholeEntry, const logon::Endpoint &from, Milliseconds now) override;
    void HandleKeyUnregistered(const SessionId &sessionId) override;

private:
    enum class SlotState : uint8_t {
        FREE,     // may still hold the ids of a probe it answered
        WAITING,  // the first packet of a pair came
        QUEUED,   // a reply waits for its turn
    };

    struct Slot {
        SlotState state = SlotState::FREE;
        bool hasIds = false;
        Nonce lookupId{};
        uint16_t targetIndex = 0;
        uint8_t probeNumber = 0;
        bool isDataRequest = false;
        Milliseconds tick{0};
        uint32_t queueOrder = 0;
        uint64_t firstReceived = 0;   // microseconds
        uint64_t secondReceived = 0;
        logon::Endpoint from;
    };

    struct Listener {
        bool used = false;
        SessionId sessionId{};
        bool enabled = false;
        uint32_t bitsPerSecond = DEFAULT_LISTEN_RATE;
        size_t dataBytes = 0;
        std::array<std::byte, MAXIMUM_QUALITY_DATA_BYTES> data{};
        std::array<Slot, LISTENER_SLOTS> slots{};
        uint32_t nextQueueOrder = 0;
        Milliseconds nextSend{0};
    };

    enum class TargetState : uint8_t {
        CONTACT,
        NAT_OPENING,
        PROBES,
        DATA_REQUEST,
        DONE,
    };

    // What is kept of one probe number of a target.
    struct ProbeRecord {
        uint64_t sentAt = 0;         // microseconds
        uint64_t firstReceived = 0;
        bool hasFirst = false;
        bool hasSecond = false;
        uint32_t firstSample = 0;    // round trips, microseconds
        uint32_t secondSample = 0;
        uint32_t upstreamGap = 0;
        uint32_t downstreamGap = 0;
    };

    struct Target {
        TargetState state = TargetState::DONE;
        ConsoleAddress address{};
        SessionId sessionId{};
        RegistrationKeys keys;
        SealedTarget sealed{};
        logon::Endpoint endpoint;
        uint32_t tries = 0;
        uint32_t probesSent = 0;      // pairs and data requests: the next probe's number
        uint32_t pairsComplete = 0;
        bool everComplete = false;
        bool waitsToSend = false;
        uint32_t queueOrder = 0;
        Milliseconds deadline{0};
        std::array<ProbeRecord, MAXIMUM_PROBES + EXTRA_PROBES> records{};
        QualityInfo info;
    };

    struct Lookup {
        bool used = false;
        Nonce lookupId{};
        uint32_t probesWanted = 0;
        uint32_t probeBudget = 0;
        uint32_t bitsPerSecond = DEFAULT_LOOKUP_RATE;
        size_t targetCount = 0;
        uint32_t nextQueueOrder = 0;
        Milliseconds nextSend{0};
        std::array<Target, MAXIMUM_LOOKUP_TARGETS> targets{};
    };

    [[nodiscard]] Listener *FindListener(const SessionId &sessionId);
    void HandleProbe(std::span<const std::byte> entryAndRest, const logon::Endpoint &from, uint64_t receivedMicroseconds, Milliseconds now);
    void AgeSlots(Listener *listener, Milliseconds now);
    void QueueSlot(Listener *listener, Slot *slot);
    void SendReplies(Listener *listener, Milliseconds now);
    void SendSlotReply(Listener *listener, Slot *slot);

    void HandleReply(std::span<const std::byte> entryAndRest, const logon::Endpoint &from, uint64_t receivedMicroseconds, Milliseconds now);
    void BeginTarget(Lookup *lookup, Target *target, const LookupTarget &wanted, Milliseconds now);
    void EnterState(Lookup *lookup, Target *target, TargetState state);
    void QueueSend(Lookup *lookup, Target *target);
    void SendTargets(Lookup *lookup, Milliseconds now);
    void SendTarget(Lookup *lookup, Target *target, Milliseconds now);
    void SendProbe(Lookup *lookup, Target *target, bool dataRequest);
    void HandleTimeout(Lookup *lookup, Target *target);
    void AdvanceAfterPair(Lookup *lookup, Target *target, bool hostHasNoData);
    void FinishTarget(Target *target);
    [[nodiscard]] static uint32_t LimitRate(uint32_t bitsPerSecond, uint32_t whenZero);

    Peers *peers;
    PeerInterfaces interfaces;
    std::array<Listener, MAXIMUM_KEY_TABLE_ENTRIES> listeners{};
    std::array<Lookup, MAXIMUM_LOOKUPS> lookups{};
    uint32_t sentProbeCount = 0;
    uint32_t sentReplyCount = 0;
    uint32_t sentNATRequestCount = 0;
    uint32_t droppedCount = 0;
    std::array<std::byte, MAXIMUM_QUALITY_REPLY_BYTES> sendBuffer{};
    std::array<std::byte, MAXIMUM_QUALITY_DATA_BYTES> dataBuffer{};
    std::array<uint32_t, 2 * (MAXIMUM_PROBES + EXTRA_PROBES)> sampleBuffer{};
};

}  // namespace xodk::online::sessions
