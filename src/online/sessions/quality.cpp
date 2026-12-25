// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The two ends of "online/sessions/quality.h": a host's listeners, which match the probes of a pair, queue a reply
// for each and send the replies at the listener's rate; and a searcher's lookups, which walk each host through
// contact, NAT opening, probes and the data request, pace what they send, and work the figures out when a host is
// done with.

#include "online/sessions/quality.h"

#include <algorithm>
#include "online/gateway/bytes.h"

namespace xodk::online::sessions {

namespace {

constexpr Milliseconds PROBE_TIMEOUT{PROBE_TIMEOUT_SECONDS * 1000};
// A slot waits this long for the second packet of a pair, and a queued reply three times as long for its turn.
constexpr Milliseconds SLOT_PAIR_TIME{2000};
constexpr Milliseconds SLOT_QUEUE_TIME{6000};
// How far ahead of the clock the pacing lets a sender run.
constexpr Milliseconds PACING_BURST{200};

// What each send counts as, in bits.
constexpr uint32_t REPLY_PAIR_BITS = 2 * REPLY_BITS;
constexpr uint32_t PROBE_PAIR_BITS = 2 * PROBE_BITS;
constexpr uint32_t NAT_REQUEST_BITS = 1136;
constexpr size_t BLOCK_BYTES = crypto::cipher::DES_BLOCK_BYTES;

// The difference of two times or durations, which stops at 0 and at the largest value a field carries.
uint32_t Subtract(uint64_t from, uint64_t amount)
{
    return from > amount ? static_cast<uint32_t>(std::min<uint64_t>(from - amount, UINT32_MAX)) : 0;
}

}  // namespace

Quality::Quality(Peers *peers, const PeerInterfaces &interfaces) : peers(peers), interfaces(interfaces)
{
    peers->SetQualityHandler(this);
}

Quality::~Quality()
{
    peers->SetQualityHandler(nullptr);
}

uint32_t Quality::LimitRate(uint32_t bitsPerSecond, uint32_t whenZero)
{
    if (bitsPerSecond == 0)
        return whenZero;
    return std::clamp(bitsPerSecond, MINIMUM_BANDWIDTH, MAXIMUM_BANDWIDTH);
}

// --- The listener

Quality::Listener *Quality::FindListener(const SessionId &sessionId)
{
    for (Listener &listener : listeners) {
        if (listener.used && listener.sessionId == sessionId)
            return &listener;
    }
    return nullptr;
}

Result Quality::Listen(const SessionId &sessionId, std::span<const std::byte> data, uint32_t bitsPerSecond, uint32_t flags)
{
    if (peers->GetKeys().Find(sessionId) == nullptr)
        return Result::INVALID_ARGUMENT;
    Listener *listener = FindListener(sessionId);
    if ((flags & LISTEN_RELEASE) != 0) {
        if (listener != nullptr)
            *listener = Listener{};
        return Result::SUCCESS;
    }
    if (listener == nullptr) {
        auto free = std::find_if(listeners.begin(), listeners.end(), [](const Listener &candidate) {
            return !candidate.used;
        });
        if (free == listeners.end())
            return Result::NO_BUFFERS;
        listener = &*free;
        *listener = Listener{};
        listener->used = true;
        listener->sessionId = sessionId;
    }
    if ((flags & LISTEN_SET_RATE) != 0)
        listener->bitsPerSecond = LimitRate(bitsPerSecond, MINIMUM_BANDWIDTH);
    if ((flags & LISTEN_SET_DATA) != 0) {
        listener->dataBytes = std::min(data.size(), listener->data.size());
        std::copy_n(data.begin(), listener->dataBytes, listener->data.begin());
    }
    if ((flags & LISTEN_ENABLE) != 0)
        listener->enabled = true;
    else if ((flags & LISTEN_DISABLE) != 0)
        listener->enabled = false;
    return Result::SUCCESS;
}

void Quality::HandleKeyUnregistered(const SessionId &sessionId)
{
    Listener *listener = FindListener(sessionId);
    if (listener != nullptr)
        *listener = Listener{};
}

// A slot that waits for a pair's second packet for more than two seconds is free again, and so is a reply that has
// waited for its turn for more than six.
void Quality::AgeSlots(Listener *listener, Milliseconds now)
{
    for (Slot &slot : listener->slots) {
        bool expired = (slot.state == SlotState::WAITING && now - slot.tick > SLOT_PAIR_TIME) ||
                       (slot.state == SlotState::QUEUED && now - slot.tick > SLOT_QUEUE_TIME);
        if (expired)
            slot.state = SlotState::FREE;
    }
}

void Quality::QueueSlot(Listener *listener, Slot *slot)
{
    slot->state = SlotState::QUEUED;
    slot->queueOrder = listener->nextQueueOrder++;
}

// A probe for a session this console listens for, with the right tag and this console's own address inside. The
// second packet of a pair completes the slot its first packet took; a first packet or a data request takes a slot
// only with a probe number above the one the slot answered last.
void Quality::HandleProbe(std::span<const std::byte> entryAndRest, const logon::Endpoint &from, uint64_t receivedMicroseconds, Milliseconds now)
{
    ProbeFields fields;
    if (ParseProbe(entryAndRest, &fields) != gateway::Result::SUCCESS) {
        droppedCount++;
        return;
    }
    const RegisteredKey *key = peers->GetKeys().Find(fields.sessionId);
    Listener *listener = FindListener(fields.sessionId);
    ConsoleAddress target{};
    if (key == nullptr || listener == nullptr || !IsProbeAuthentic(entryAndRest, key->keys) ||
        !OpenProbeTarget(key->keys, fields.lookupId, fields.sealedTarget, &target) || target != peers->GetOwnAddress()) {
        droppedCount++;
        return;
    }
    Slot *slot = nullptr;
    for (Slot &candidate : listener->slots) {
        if (candidate.hasIds && candidate.lookupId == fields.lookupId && candidate.targetIndex == fields.targetIndex)
            slot = &candidate;
    }
    if ((fields.flags & PROBE_SECOND) != 0) {
        bool completes = slot != nullptr && slot->state == SlotState::WAITING && slot->probeNumber == fields.probeNumber &&
                         now - slot->tick <= SLOT_PAIR_TIME;
        if (!completes) {
            droppedCount++;
            return;
        }
        slot->secondReceived = receivedMicroseconds;
        slot->from = from;
        QueueSlot(listener, slot);
        return;
    }

    AgeSlots(listener, now);
    // A repeat, or a packet older than what the slot has seen.
    if (slot != nullptr && fields.probeNumber <= slot->probeNumber) {
        droppedCount++;
        return;
    }
    if (slot == nullptr) {
        // The free slot that was used longest ago.
        for (Slot &candidate : listener->slots) {
            if (candidate.state == SlotState::FREE && (slot == nullptr || candidate.tick < slot->tick))
                slot = &candidate;
        }
        if (slot == nullptr) {
            droppedCount++;
            return;
        }
    }
    *slot = Slot{};
    slot->hasIds = true;
    slot->lookupId = fields.lookupId;
    slot->targetIndex = fields.targetIndex;
    slot->probeNumber = fields.probeNumber;
    slot->tick = now;
    slot->firstReceived = receivedMicroseconds;
    slot->isDataRequest = (fields.flags & PROBE_DATA_REQUEST) != 0;
    if (!slot->isDataRequest) {
        slot->state = SlotState::WAITING;
        return;
    }
    slot->from = from;
    QueueSlot(listener, slot);
}

// The replies whose turn has come, in the order they were queued, as far as the listener's rate allows: a send may
// run up to 200 ms ahead of the clock, and each one moves the next by the time its bits take at the rate.
void Quality::SendReplies(Listener *listener, Milliseconds now)
{
    for (;;) {
        Slot *next = nullptr;
        for (Slot &slot : listener->slots) {
            if (slot.state == SlotState::QUEUED && (next == nullptr || slot.queueOrder < next->queueOrder))
                next = &slot;
        }
        if (next == nullptr)
            return;
        listener->nextSend = std::max(listener->nextSend, now);
        if (listener->nextSend > now + PACING_BURST)
            return;
        bool isPair = !next->isDataRequest && listener->enabled;
        size_t paddedBytes = (listener->dataBytes + BLOCK_BYTES - 1) / BLOCK_BYTES * BLOCK_BYTES;
        uint64_t bits = isPair ? REPLY_PAIR_BITS : REPLY_BITS + 8 * paddedBytes;
        SendSlotReply(listener, next);
        listener->nextSend += Milliseconds(bits * 1000 / listener->bitsPerSecond);
    }
}

// An enabled listener answers a pair with a pair: each reply says how long its probe was held, the second also how far
// apart the two probes arrived and whether the listener has data. A data request, and any probe to a disabled
// listener, gets the one reply that carries the data.
void Quality::SendSlotReply(Listener *listener, Slot *slot)
{
    const RegisteredKey *key = peers->GetKeys().Find(listener->sessionId);
    slot->state = SlotState::FREE;
    if (key == nullptr)
        return;
    uint64_t now = interfaces.environment->GetMicroseconds();
    QualityReplyFields fields;
    fields.lookupId = slot->lookupId;
    fields.targetIndex = slot->targetIndex;
    fields.probeNumber = slot->probeNumber;
    size_t size = 0;
    if (!slot->isDataRequest && listener->enabled) {
        fields.heldMicroseconds = Subtract(now, slot->firstReceived);
        if (BuildQualityReply(fields, {}, key->keys, sendBuffer, &size) != gateway::Result::SUCCESS)
            return;
        peers->SendDatagram(slot->from, std::span(sendBuffer).first(size));
        fields.flags = static_cast<uint8_t>(REPLY_SECOND | (listener->dataBytes == 0 ? REPLY_NO_DATA : 0));
        fields.heldMicroseconds = Subtract(now, slot->secondReceived);
        fields.gapMicroseconds = Subtract(slot->secondReceived, slot->firstReceived);
        if (BuildQualityReply(fields, {}, key->keys, sendBuffer, &size) != gateway::Result::SUCCESS)
            return;
        peers->SendDatagram(slot->from, std::span(sendBuffer).first(size));
        sentReplyCount += 2;
        return;
    }
    fields.flags = static_cast<uint8_t>(REPLY_DATA | (listener->enabled ? 0 : REPLY_DISABLED));
    fields.heldMicroseconds = Subtract(now, slot->firstReceived);
    if (BuildQualityReply(fields, std::span(listener->data).first(listener->dataBytes), key->keys, sendBuffer, &size) != gateway::Result::SUCCESS)
        return;
    peers->SendDatagram(slot->from, std::span(sendBuffer).first(size));
    sentReplyCount++;
}

// --- The lookup

Result Quality::StartLookup(std::span<const LookupTarget> targets, uint32_t probes, uint32_t bitsPerSecond, LookupHandle *handle)
{
    *handle = NO_LOOKUP;
    auto free = std::find_if(lookups.begin(), lookups.end(), [](const Lookup &candidate) {
        return !candidate.used;
    });
    if (free == lookups.end() || targets.size() > MAXIMUM_LOOKUP_TARGETS)
        return Result::NO_BUFFERS;
    Lookup &lookup = *free;
    lookup = Lookup{};
    lookup.used = true;
    interfaces.environment->FillRandom(lookup.lookupId);
    lookup.probesWanted = std::min(probes, MAXIMUM_PROBES);
    lookup.probeBudget = lookup.probesWanted == 0 ? 0 : lookup.probesWanted + EXTRA_PROBES;
    lookup.bitsPerSecond = LimitRate(bitsPerSecond, DEFAULT_LOOKUP_RATE);
    lookup.targetCount = targets.size();
    for (size_t index = 0; index < targets.size(); index++)
        BeginTarget(&lookup, &lookup.targets[index], targets[index], peers->GetCurrentTime());
    *handle = static_cast<LookupHandle>(free - lookups.begin());
    return Result::SUCCESS;
}

// Where a host starts: done with at once when it cannot be probed (not an online session, this console itself, no
// sign-in, an address without its parts); with probes to its own address when both consoles share a public address;
// else with a first contact at its public address.
void Quality::BeginTarget(Lookup *lookup, Target *target, const LookupTarget &wanted, Milliseconds now)
{
    *target = Target{};
    target->address = wanted.address;
    target->sessionId = wanted.sessionId;
    target->keys = DeriveRegistrationKeys(wanted.sessionId, wanted.sessionKey, wanted.sessionKey);
    target->deadline = now;
    AddressFields fields = ReadConsoleAddress(wanted.address);
    bool sealed = SealProbeTarget(target->keys, lookup->lookupId, wanted.address, &target->sealed);
    if (GetSessionClass(wanted.sessionId) != SessionClass::ONLINE_PEER || !sealed) {
        FinishTarget(target);
        return;
    }
    if (fields.ethernetAddress == interfaces.transport->GetEthernetAddress()) {
        // The console's own session: what its own listener would answer, without a datagram.
        const Listener *listener = FindListener(wanted.sessionId);
        if (listener == nullptr || peers->GetKeys().Find(wanted.sessionId) == nullptr) {
            FinishTarget(target);
            return;
        }
        QualityInfo &info = target->info;
        info.flags = static_cast<uint8_t>(INFO_COMPLETE | INFO_TARGET_CONTACTED | (listener->enabled ? 0 : INFO_TARGET_DISABLED));
        if (listener->dataBytes != 0) {
            info.flags |= INFO_DATA_RECEIVED;
            info.dataBytes = static_cast<uint16_t>(listener->dataBytes);
            info.data = listener->data;
        }
        info.probesSent = static_cast<uint8_t>(lookup->probesWanted);
        info.probesReceived = static_cast<uint8_t>(lookup->probesWanted);
        info.upstreamBitsPerSecond = MAXIMUM_BANDWIDTH;
        info.downstreamBitsPerSecond = MAXIMUM_BANDWIDTH;
        return;
    }
    const std::array<std::byte, 4> noAddress{};
    if (!peers->IsSignedIn() || fields.localAddress == noAddress || fields.publicAddress == noAddress || fields.publicPort == 0) {
        FinishTarget(target);
        return;
    }
    if (fields.publicAddress == interfaces.logon->GetConsoleDescription().publicAddress) {
        target->endpoint = logon::Endpoint{fields.localAddress, gateway::GATEWAY_PORT};
        EnterState(lookup, target, lookup->probesWanted > 0 ? TargetState::PROBES : TargetState::DATA_REQUEST);
        return;
    }
    target->endpoint = logon::Endpoint{fields.publicAddress, fields.publicPort};
    EnterState(lookup, target, TargetState::CONTACT);
}

// Tries count the entries into one state in a row. Every state but the last sends something, in its turn.
void Quality::EnterState(Lookup *lookup, Target *target, TargetState state)
{
    target->tries = state == target->state ? target->tries + 1 : 0;
    target->state = state;
    if (state == TargetState::DONE) {
        target->waitsToSend = false;
        FinishTarget(target);
        return;
    }
    QueueSend(lookup, target);
}

void Quality::QueueSend(Lookup *lookup, Target *target)
{
    if (target->waitsToSend)
        return;
    target->waitsToSend = true;
    target->queueOrder = lookup->nextQueueOrder++;
}

// One host at a time, in the order they queued, at the lookup's rate (paced like a listener's replies). A host starts
// its time-out when its send has gone out.
void Quality::SendTargets(Lookup *lookup, Milliseconds now)
{
    for (;;) {
        Target *next = nullptr;
        for (size_t index = 0; index < lookup->targetCount; index++) {
            Target &target = lookup->targets[index];
            if (target.waitsToSend && (next == nullptr || target.queueOrder < next->queueOrder))
                next = &target;
        }
        if (next == nullptr)
            return;
        // Without the sign-in nothing can be asked of a host of an online session.
        if (!peers->IsSignedIn()) {
            EnterState(lookup, next, TargetState::DONE);
            continue;
        }
        lookup->nextSend = std::max(lookup->nextSend, now);
        if (lookup->nextSend > now + PACING_BURST)
            return;
        bool isPair = next->state == TargetState::PROBES || (next->state != TargetState::DATA_REQUEST && lookup->probesWanted > 0);
        uint64_t bits = isPair ? PROBE_PAIR_BITS : PROBE_BITS;
        if (next->state == TargetState::NAT_OPENING)
            bits += NAT_REQUEST_BITS;
        SendTarget(lookup, next, now);
        lookup->nextSend += Milliseconds(bits * 1000 / lookup->bitsPerSecond);
    }
}

void Quality::SendTarget(Lookup *lookup, Target *target, Milliseconds now)
{
    target->waitsToSend = false;
    target->deadline = now + PROBE_TIMEOUT;
    if (target->state == TargetState::NAT_OPENING) {
        // The host is asked, through the two gateways, to send a datagram here; the probe goes with the request.
        const gateway::ConsoleDescription &console = interfaces.logon->GetConsoleDescription();
        NATEntry entry;
        entry.purpose = NAT_PURPOSE_QUALITY;
        entry.sessionId = target->sessionId;
        entry.exchangeId = lookup->lookupId;
        gateway::WriteLittleEndian32(entry.reference, static_cast<uint32_t>(target - lookup->targets.data()));
        entry.publicAddress = console.publicAddress;
        entry.publicPort = console.publicPort;
        std::array<std::byte, FORWARD_MESSAGE_BYTES> message;
        size_t size = 0;
        gateway::PacketContent content;
        content.transport = gateway::Transport::INTERNAL;
        if (BuildForwardMessage(ReadConsoleAddress(target->address).identification, entry, target->keys, message, &size) == gateway::Result::SUCCESS) {
            content.data = std::span(message).first(size);
            if (interfaces.logon->SendPacket(content) == gateway::Result::SUCCESS)
                sentNATRequestCount++;
        }
    }
    bool dataRequest = target->state == TargetState::DATA_REQUEST || (target->state != TargetState::PROBES && lookup->probesWanted == 0);
    SendProbe(lookup, target, dataRequest);
}

// A pair goes out back to back under one probe number, the time taken just before; a data request is one datagram.
// The number is the count of probes sent to the host before this one.
void Quality::SendProbe(Lookup *lookup, Target *target, bool dataRequest)
{
    ProbeFields fields;
    fields.lookupId = lookup->lookupId;
    fields.targetIndex = static_cast<uint16_t>(target - lookup->targets.data());
    fields.probeNumber = static_cast<uint8_t>(target->probesSent);
    fields.sessionId = target->sessionId;
    fields.sealedTarget = target->sealed;
    fields.flags = dataRequest ? PROBE_DATA_REQUEST : 0;
    size_t size = 0;
    if (!dataRequest && target->probesSent < target->records.size()) {
        target->records[target->probesSent] = ProbeRecord{};
        target->records[target->probesSent].sentAt = interfaces.environment->GetMicroseconds();
    }
    if (BuildProbe(fields, target->keys, sendBuffer, &size) == gateway::Result::SUCCESS) {
        peers->SendDatagram(target->endpoint, std::span(sendBuffer).first(size));
        sentProbeCount++;
    }
    if (!dataRequest) {
        fields.flags = PROBE_SECOND;
        if (BuildProbe(fields, target->keys, sendBuffer, &size) == gateway::Result::SUCCESS) {
            peers->SendDatagram(target->endpoint, std::span(sendBuffer).first(size));
            sentProbeCount++;
        }
    }
    target->probesSent++;
    target->info.probesSent = static_cast<uint8_t>(std::min<uint32_t>(target->probesSent, UINT8_MAX));
}

// Two seconds without what a state waits for: a contact that got no answer asks for the NAT to be opened; the request
// and the data request are sent four times in all; probes go on while pairs are left and the host has answered a pair
// before or has had fewer than four in a row unanswered.
void Quality::HandleTimeout(Lookup *lookup, Target *target)
{
    switch (target->state) {
    case TargetState::CONTACT:
        EnterState(lookup, target, TargetState::NAT_OPENING);
        break;
    case TargetState::NAT_OPENING:
    case TargetState::DATA_REQUEST:
        EnterState(lookup, target, target->tries < PROBE_RETRIES ? target->state : TargetState::DONE);
        break;
    case TargetState::PROBES: {
        bool again = target->probesSent < lookup->probeBudget && (target->everComplete || target->tries < PROBE_RETRIES);
        EnterState(lookup, target, again ? TargetState::PROBES : TargetState::DONE);
        break;
    }
    case TargetState::DONE:
        break;
    }
}

// A pair came back whole, whichever probe number it answers: the host's time-out is off and the host sends again at
// once. The next pair goes out while fewer pairs than wanted are whole and the budget lasts; then the host's data is
// asked for (again, when it was asked for already), unless the host said that it has none.
void Quality::AdvanceAfterPair(Lookup *lookup, Target *target, bool hostHasNoData)
{
    if (target->state == TargetState::DONE)
        return;
    if (target->pairsComplete < lookup->probesWanted && target->probesSent < lookup->probeBudget) {
        EnterState(lookup, target, TargetState::PROBES);
        return;
    }
    EnterState(lookup, target, hostHasNoData ? TargetState::DONE : TargetState::DATA_REQUEST);
}

// A reply, checked in this order: its lengths, the lookup and the host it names, its kind against what the lookup
// asked for, its tag, and for a pair's reply its probe number against what was sent.
void Quality::HandleReply(std::span<const std::byte> entryAndRest, const logon::Endpoint &from, uint64_t receivedMicroseconds, Milliseconds now)
{
    static_cast<void>(now);
    QualityReply reply;
    if (ParseQualityReply(entryAndRest, &reply) != gateway::Result::SUCCESS) {
        droppedCount++;
        return;
    }
    const QualityReplyFields &fields = reply.fields;
    auto found = std::find_if(lookups.begin(), lookups.end(), [&fields](const Lookup &candidate) {
        return candidate.used && candidate.lookupId == fields.lookupId;
    });
    bool carriesData = (fields.flags & REPLY_DATA) != 0;
    if (found == lookups.end() || fields.targetIndex >= found->targetCount || found->targets[fields.targetIndex].state == TargetState::DONE ||
        (!carriesData && found->probesWanted == 0)) {
        droppedCount++;
        return;
    }
    Lookup *lookup = &*found;
    Target *target = &lookup->targets[fields.targetIndex];
    size_t dataBytes = 0;
    if (OpenQualityReply(reply, target->keys, dataBuffer, &dataBytes) != gateway::Result::SUCCESS ||
        (!carriesData && (fields.probeNumber >= lookup->probeBudget || fields.probeNumber >= target->probesSent ||
                          fields.probeNumber >= target->records.size()))) {
        droppedCount++;
        return;
    }
    QualityInfo &info = target->info;
    if (carriesData) {
        // The reply with the host's data ends the host, whatever state it was in.
        info.flags |= INFO_TARGET_CONTACTED;
        if ((fields.flags & REPLY_DISABLED) != 0)
            info.flags |= INFO_TARGET_DISABLED;
        if (dataBytes != 0) {
            info.flags |= INFO_DATA_RECEIVED;
            info.dataBytes = static_cast<uint16_t>(dataBytes);
            std::copy_n(dataBuffer.begin(), dataBytes, info.data.begin());
        }
        EnterState(lookup, target, TargetState::DONE);
        return;
    }

    ProbeRecord &record = target->records[fields.probeNumber];
    uint32_t sinceSend = Subtract(receivedMicroseconds, record.sentAt);
    if ((fields.flags & REPLY_SECOND) == 0) {
        if (record.hasFirst)
            return;
        record.hasFirst = true;
        record.firstReceived = receivedMicroseconds;
        record.firstSample = Subtract(sinceSend, fields.heldMicroseconds);
        return;
    }
    if (record.hasSecond)
        return;
    record.hasSecond = true;
    record.upstreamGap = fields.gapMicroseconds;
    record.secondSample = Subtract(Subtract(sinceSend, fields.heldMicroseconds), record.upstreamGap);
    // A second reply without its first gives no gap on the way back and does not make the pair whole.
    if (!record.hasFirst)
        return;
    record.downstreamGap = Subtract(receivedMicroseconds, record.firstReceived);
    record.secondSample = Subtract(record.secondSample, record.downstreamGap);
    target->pairsComplete++;
    target->everComplete = true;
    target->endpoint = from;
    info.flags |= INFO_TARGET_CONTACTED;
    info.probesReceived = static_cast<uint8_t>(std::min<uint32_t>(target->pairsComplete, UINT8_MAX));
    AdvanceAfterPair(lookup, target, (fields.flags & REPLY_NO_DATA) != 0);
}

// The host answered the request to open its NAT: where its datagram came from is where the probes go from now on.
void Quality::HandleNATReply(const NATEntry &entry, std::span<const std::byte> wholeEntry, const logon::Endpoint &from, Milliseconds now)
{
    static_cast<void>(now);
    auto found = std::find_if(lookups.begin(), lookups.end(), [&entry](const Lookup &candidate) {
        return candidate.used && candidate.lookupId == entry.exchangeId;
    });
    uint32_t targetIndex = gateway::ReadLittleEndian32(entry.reference);
    if (found == lookups.end() || targetIndex >= found->targetCount) {
        droppedCount++;
        return;
    }
    Lookup *lookup = &*found;
    Target *target = &lookup->targets[targetIndex];
    if (target->state != TargetState::NAT_OPENING || entry.sessionId != target->sessionId || !IsNATEntryAuthentic(wholeEntry, target->keys)) {
        droppedCount++;
        return;
    }
    target->endpoint = from;
    target->waitsToSend = false;
    bool probes = lookup->probesWanted > 0 && target->probesSent < lookup->probeBudget;
    EnterState(lookup, target, probes ? TargetState::PROBES : TargetState::DATA_REQUEST);
}

// The figures of a host that is done with: the round trips from every sample that is not 0, the bandwidth each way from
// the gaps between a pair's packets, and the bandwidth towards the host capped by the sign-in's limit. Without a
// whole pair: no round trip and no bandwidth.
void Quality::FinishTarget(Target *target)
{
    target->state = TargetState::DONE;
    QualityInfo &info = target->info;
    info.flags |= INFO_COMPLETE;
    info.minimumRoundTripMilliseconds = NO_ROUND_TRIP;
    info.medianRoundTripMilliseconds = NO_ROUND_TRIP;
    info.upstreamBitsPerSecond = 0;
    info.downstreamBitsPerSecond = 0;
    if (target->pairsComplete == 0)
        return;
    size_t recordCount = std::min<size_t>(target->probesSent, target->records.size());
    size_t count = 0;
    for (size_t index = 0; index < recordCount; index++) {
        sampleBuffer[count++] = target->records[index].firstSample;
        sampleBuffer[count++] = target->records[index].secondSample;
    }
    SummarizeRoundTrips(std::span(sampleBuffer).first(count), &info.minimumRoundTripMilliseconds, &info.medianRoundTripMilliseconds);
    for (size_t index = 0; index < recordCount; index++)
        sampleBuffer[index] = target->records[index].upstreamGap;
    info.upstreamBitsPerSecond = EstimateBandwidth(std::span(sampleBuffer).first(recordCount), PROBE_BITS);
    for (size_t index = 0; index < recordCount; index++)
        sampleBuffer[index] = target->records[index].downstreamGap;
    info.downstreamBitsPerSecond = EstimateBandwidth(std::span(sampleBuffer).first(recordCount), REPLY_BITS);
    // The sign-in's bandwidth word: its upper 24 bits are a limit in bits per second, 0 for none.
    uint32_t limit = interfaces.logon->GetBandwidthLimit() >> 8;
    if (limit != 0)
        info.upstreamBitsPerSecond = std::min(info.upstreamBitsPerSecond, std::clamp(limit, MINIMUM_BANDWIDTH, MAXIMUM_BANDWIDTH));
}

size_t Quality::GetPendingCount(LookupHandle handle) const
{
    if (handle >= lookups.size() || !lookups[handle].used)
        return 0;
    const Lookup &lookup = lookups[handle];
    return static_cast<size_t>(std::count_if(lookup.targets.begin(), lookup.targets.begin() + lookup.targetCount, [](const Target &target) {
        return target.state != TargetState::DONE;
    }));
}

const QualityInfo *Quality::GetInfo(LookupHandle handle, size_t targetIndex) const
{
    if (handle >= lookups.size() || !lookups[handle].used || targetIndex >= lookups[handle].targetCount)
        return nullptr;
    return &lookups[handle].targets[targetIndex].info;
}

void Quality::ReleaseLookup(LookupHandle handle)
{
    if (handle < lookups.size())
        lookups[handle].used = false;
}

// --- What arrives, and each frame

void Quality::HandleQualityEntry(uint16_t type, std::span<const std::byte> entryAndRest, const logon::Endpoint &from, uint64_t receivedMicroseconds,
                                 Milliseconds now)
{
    if (type == ENTRY_QUALITY_PROBE)
        HandleProbe(entryAndRest, from, receivedMicroseconds, now);
    else
        HandleReply(entryAndRest, from, receivedMicroseconds, now);
}

void Quality::Update(Milliseconds now)
{
    for (Listener &listener : listeners) {
        if (listener.used)
            SendReplies(&listener, now);
    }
    for (Lookup &lookup : lookups) {
        if (!lookup.used)
            continue;
        for (size_t index = 0; index < lookup.targetCount; index++) {
            Target &target = lookup.targets[index];
            if (target.state != TargetState::DONE && !target.waitsToSend && now >= target.deadline)
                HandleTimeout(&lookup, &target);
        }
        SendTargets(&lookup, now);
    }
}

uint32_t Quality::GetSentProbeCount() const
{
    return sentProbeCount;
}

uint32_t Quality::GetSentReplyCount() const
{
    return sentReplyCount;
}

uint32_t Quality::GetSentNATRequestCount() const
{
    return sentNATRequestCount;
}

uint32_t Quality::GetDroppedCount() const
{
    return droppedCount;
}

}  // namespace xodk::online::sessions
