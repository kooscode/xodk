// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The probe and the reply of "online/sessions/quality.h", built and read, and the arithmetic that turns a lookup's
// samples into a round-trip time and a bandwidth.

#include "online/sessions/quality.h"

#include <algorithm>
#include "online/byte_fields.h"
#include "online/gateway/bytes.h"

namespace xodk::online::sessions {

namespace {

using crypto::cipher::BlockCipher;

// Both entries, from their start: the lookup's id, the host's number, the probe's number and the flags.
constexpr size_t LOOKUP_OFFSET = 0x06;
constexpr size_t TARGET_INDEX_OFFSET = 0x0E;
constexpr size_t PROBE_NUMBER_OFFSET = 0x10;
constexpr size_t FLAGS_OFFSET = 0x11;

// The probe after them.
constexpr size_t PROBE_SESSION_OFFSET = 0x12;
constexpr size_t PROBE_TARGET_OFFSET = 0x1A;
constexpr size_t PROBE_TAG_OFFSET = 0x42;

// The reply after them.
constexpr size_t REPLY_HELD_OFFSET = 0x12;
constexpr size_t REPLY_GAP_OFFSET = 0x16;
constexpr size_t REPLY_PAD_OFFSET = 0x1A;
constexpr size_t REPLY_TAG_OFFSET = 0x1B;
constexpr size_t REPLY_DATA_OFFSET = 0x27;

constexpr size_t BLOCK_BYTES = crypto::cipher::DES_BLOCK_BYTES;
constexpr size_t TARGET_ZERO_BYTES = SEALED_TARGET_BYTES - CONSOLE_ADDRESS_BYTES;

// The bandwidth estimate: no sample above this, and a sample this far above a group's first starts the next group.
constexpr uint64_t MAXIMUM_SAMPLE = 10'000'000;
constexpr uint32_t GROUP_SPAN = 5'000;
constexpr uint32_t MICROSECONDS_IN_MILLISECOND = 1000;

// The median of sorted values: the middle one, or the mean of the two middle ones rounded down.
uint32_t GetMedian(std::span<const uint32_t> sorted)
{
    size_t middle = sorted.size() / 2;
    if (sorted.size() % 2 == 1)
        return sorted[middle];
    return static_cast<uint32_t>((static_cast<uint64_t>(sorted[middle - 1]) + sorted[middle]) / 2);
}

uint16_t ToMilliseconds(uint32_t microseconds)
{
    return static_cast<uint16_t>(std::min<uint32_t>((microseconds + MICROSECONDS_IN_MILLISECOND / 2) / MICROSECONDS_IN_MILLISECOND, NO_ROUND_TRIP));
}

}  // namespace

// --- The probe

bool SealProbeTarget(const RegistrationKeys &keys, const Nonce &lookupId, const ConsoleAddress &target, SealedTarget *sealed)
{
    SealedTarget plain{};
    std::copy(target.begin(), target.end(), plain.begin());
    return crypto::cipher::EncryptBlocks(BlockCipher::TRIPLE_DES, keys.cipherKey, lookupId, plain, *sealed);
}

bool OpenProbeTarget(const RegistrationKeys &keys, const Nonce &lookupId, const SealedTarget &sealed, ConsoleAddress *target)
{
    SealedTarget plain{};
    if (!crypto::cipher::DecryptBlocks(BlockCipher::TRIPLE_DES, keys.cipherKey, lookupId, sealed, plain))
        return false;
    std::array<std::byte, TARGET_ZERO_BYTES> zero{};
    if (!std::equal(zero.begin(), zero.end(), plain.begin() + CONSOLE_ADDRESS_BYTES))
        return false;
    std::copy_n(plain.begin(), CONSOLE_ADDRESS_BYTES, target->begin());
    return true;
}

gateway::Result BuildProbe(const ProbeFields &fields, const RegistrationKeys &keys, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (output.size() < PROBE_DATAGRAM_BYTES)
        return gateway::Result::BUFFER_TOO_SMALL;
    std::span<std::byte> datagram = output.first(PROBE_DATAGRAM_BYTES);
    std::fill(datagram.begin(), datagram.end(), std::byte{0});
    std::span<std::byte> entry = datagram.subspan(gateway::EXCHANGE_MARKER_BYTES);
    gateway::WriteLittleEndian16(entry, ENTRY_QUALITY_PROBE);
    gateway::WriteLittleEndian16(entry.subspan(2), PROBE_ENTRY_BYTES);
    WriteField(entry, LOOKUP_OFFSET, fields.lookupId);
    gateway::WriteLittleEndian16(entry.subspan(TARGET_INDEX_OFFSET), fields.targetIndex);
    entry[PROBE_NUMBER_OFFSET] = static_cast<std::byte>(fields.probeNumber);
    entry[FLAGS_OFFSET] = static_cast<std::byte>(fields.flags);
    WriteField(entry, PROBE_SESSION_OFFSET, fields.sessionId);
    WriteField(entry, PROBE_TARGET_OFFSET, fields.sealedTarget);
    ShortTag tag = ComputeShortTag(keys, entry.first(PROBE_TAG_OFFSET), {});
    std::copy(tag.begin(), tag.end(), entry.begin() + PROBE_TAG_OFFSET);
    *size = PROBE_DATAGRAM_BYTES;
    return gateway::Result::SUCCESS;
}

gateway::Result ParseProbe(std::span<const std::byte> entryAndRest, ProbeFields *fields)
{
    *fields = ProbeFields{};
    if (entryAndRest.size() < PROBE_ENTRY_BYTES || gateway::ReadLittleEndian16(entryAndRest.subspan(2)) < PROBE_ENTRY_BYTES)
        return gateway::Result::MALFORMED;
    ReadField(entryAndRest, LOOKUP_OFFSET, &fields->lookupId);
    fields->targetIndex = gateway::ReadLittleEndian16(entryAndRest.subspan(TARGET_INDEX_OFFSET));
    fields->probeNumber = std::to_integer<uint8_t>(entryAndRest[PROBE_NUMBER_OFFSET]);
    fields->flags = std::to_integer<uint8_t>(entryAndRest[FLAGS_OFFSET]);
    ReadField(entryAndRest, PROBE_SESSION_OFFSET, &fields->sessionId);
    ReadField(entryAndRest, PROBE_TARGET_OFFSET, &fields->sealedTarget);
    return gateway::Result::SUCCESS;
}

bool IsProbeAuthentic(std::span<const std::byte> entryAndRest, const RegistrationKeys &keys)
{
    if (entryAndRest.size() < PROBE_ENTRY_BYTES)
        return false;
    ShortTag tag = ComputeShortTag(keys, entryAndRest.first(PROBE_TAG_OFFSET), entryAndRest.subspan(PROBE_ENTRY_BYTES));
    return gateway::AreBytesEqual(tag, entryAndRest.subspan(PROBE_TAG_OFFSET, SHORT_TAG_BYTES));
}

// --- The reply

gateway::Result BuildQualityReply(const QualityReplyFields &fields, std::span<const std::byte> data, const RegistrationKeys &keys,
                                  std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (data.size() > MAXIMUM_QUALITY_DATA_BYTES || (!data.empty() && (fields.flags & REPLY_DATA) == 0))
        return gateway::Result::INVALID_PARAMETER;
    size_t paddedBytes = (data.size() + BLOCK_BYTES - 1) / BLOCK_BYTES * BLOCK_BYTES;
    size_t entryBytes = QUALITY_REPLY_ENTRY_BYTES + paddedBytes;
    if (output.size() < gateway::EXCHANGE_MARKER_BYTES + entryBytes)
        return gateway::Result::BUFFER_TOO_SMALL;
    std::span<std::byte> datagram = output.first(gateway::EXCHANGE_MARKER_BYTES + entryBytes);
    std::fill(datagram.begin(), datagram.end(), std::byte{0});
    std::span<std::byte> entry = datagram.subspan(gateway::EXCHANGE_MARKER_BYTES);
    gateway::WriteLittleEndian16(entry, ENTRY_QUALITY_REPLY);
    gateway::WriteLittleEndian16(entry.subspan(2), static_cast<uint16_t>(entryBytes));
    WriteField(entry, LOOKUP_OFFSET, fields.lookupId);
    gateway::WriteLittleEndian16(entry.subspan(TARGET_INDEX_OFFSET), fields.targetIndex);
    entry[PROBE_NUMBER_OFFSET] = static_cast<std::byte>(fields.probeNumber);
    entry[FLAGS_OFFSET] = static_cast<std::byte>(fields.flags);
    gateway::WriteLittleEndian32(entry.subspan(REPLY_HELD_OFFSET), fields.heldMicroseconds);
    gateway::WriteLittleEndian32(entry.subspan(REPLY_GAP_OFFSET), fields.gapMicroseconds);
    entry[REPLY_PAD_OFFSET] = static_cast<std::byte>(paddedBytes - data.size());
    std::span<std::byte> block = entry.subspan(REPLY_DATA_OFFSET, paddedBytes);
    std::copy(data.begin(), data.end(), block.begin());
    if (!block.empty() && !crypto::cipher::EncryptBlocks(BlockCipher::TRIPLE_DES, keys.cipherKey, fields.lookupId, block, block))
        return gateway::Result::COMPUTATION_FAILED;
    ShortTag tag = ComputeShortTag(keys, entry.first(REPLY_TAG_OFFSET), block);
    std::copy(tag.begin(), tag.end(), entry.begin() + REPLY_TAG_OFFSET);
    *size = datagram.size();
    return gateway::Result::SUCCESS;
}

gateway::Result ParseQualityReply(std::span<const std::byte> entryAndRest, QualityReply *reply)
{
    *reply = QualityReply{};
    if (entryAndRest.size() < QUALITY_REPLY_ENTRY_BYTES)
        return gateway::Result::MALFORMED;
    size_t entryBytes = gateway::ReadLittleEndian16(entryAndRest.subspan(2));
    if (entryBytes < QUALITY_REPLY_ENTRY_BYTES || entryBytes > entryAndRest.size())
        return gateway::Result::MALFORMED;
    std::span<const std::byte> entry = entryAndRest.first(entryBytes);
    QualityReplyFields &fields = reply->fields;
    ReadField(entry, LOOKUP_OFFSET, &fields.lookupId);
    fields.targetIndex = gateway::ReadLittleEndian16(entry.subspan(TARGET_INDEX_OFFSET));
    fields.probeNumber = std::to_integer<uint8_t>(entry[PROBE_NUMBER_OFFSET]);
    fields.flags = std::to_integer<uint8_t>(entry[FLAGS_OFFSET]);
    fields.heldMicroseconds = gateway::ReadLittleEndian32(entry.subspan(REPLY_HELD_OFFSET));
    fields.gapMicroseconds = gateway::ReadLittleEndian32(entry.subspan(REPLY_GAP_OFFSET));
    reply->padBytes = std::to_integer<uint8_t>(entry[REPLY_PAD_OFFSET]);
    reply->entry = entry;
    reply->sealedData = entry.subspan(REPLY_DATA_OFFSET);

    size_t sealedBytes = reply->sealedData.size();
    bool carriesData = (fields.flags & REPLY_DATA) != 0;
    if (!carriesData)
        return reply->padBytes == 0 && sealedBytes == 0 ? gateway::Result::SUCCESS : gateway::Result::MALFORMED;
    if (reply->padBytes >= BLOCK_BYTES || sealedBytes % BLOCK_BYTES != 0 || sealedBytes < reply->padBytes ||
        sealedBytes - reply->padBytes > MAXIMUM_QUALITY_DATA_BYTES)
        return gateway::Result::MALFORMED;
    return gateway::Result::SUCCESS;
}

gateway::Result OpenQualityReply(const QualityReply &reply, const RegistrationKeys &keys, std::span<std::byte> data, size_t *dataBytes)
{
    *dataBytes = 0;
    ShortTag tag = ComputeShortTag(keys, reply.entry.first(REPLY_TAG_OFFSET), reply.sealedData);
    if (!gateway::AreBytesEqual(tag, reply.entry.subspan(REPLY_TAG_OFFSET, SHORT_TAG_BYTES)))
        return gateway::Result::AUTHENTICATION_FAILED;
    if (reply.sealedData.empty())
        return gateway::Result::SUCCESS;
    if (data.size() < reply.sealedData.size())
        return gateway::Result::BUFFER_TOO_SMALL;
    if (!crypto::cipher::DecryptBlocks(BlockCipher::TRIPLE_DES, keys.cipherKey, reply.fields.lookupId, reply.sealedData, data))
        return gateway::Result::COMPUTATION_FAILED;
    *dataBytes = reply.sealedData.size() - reply.padBytes;
    return gateway::Result::SUCCESS;
}

// --- The figures

uint32_t EstimateBandwidth(std::span<uint32_t> gaps, uint32_t packetBits)
{
    // Each gap that is not 0 becomes a sample, in place.
    size_t count = 0;
    for (uint32_t gap : gaps) {
        if (gap == 0)
            continue;
        gaps[count] = static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(packetBits) * 1'000'000 / gap, MAXIMUM_SAMPLE));
        count++;
    }
    std::span<uint32_t> samples = gaps.first(count);
    if (samples.empty())
        return 0;
    std::sort(samples.begin(), samples.end());
    if (samples.size() <= 2)
        return GetMedian(samples);

    // The groups: where each starts, in place of a list of their own. A group's value is the mean of its samples.
    auto findGroupEnd = [samples](size_t start) {
        size_t end = start + 1;
        while (end < samples.size() && samples[end] - samples[start] < GROUP_SPAN)
            end++;
        return end;
    };
    auto computeMean = [samples](size_t start, size_t end) {
        uint64_t sum = 0;
        for (size_t index = start; index < end; index++)
            sum += samples[index];
        return static_cast<uint32_t>(sum / (end - start));
    };
    // For each group, the distance to every group weighted by that group's size; the smallest sum wins.
    auto computeSum = [&](size_t start) {
        uint32_t value = computeMean(start, findGroupEnd(start));
        uint64_t sum = 0;
        for (size_t other = 0; other < samples.size(); other = findGroupEnd(other)) {
            size_t otherEnd = findGroupEnd(other);
            uint32_t otherValue = computeMean(other, otherEnd);
            sum += static_cast<uint64_t>(otherEnd - other) * (value > otherValue ? value - otherValue : otherValue - value);
        }
        return sum;
    };
    uint64_t smallestSum = UINT64_MAX;
    size_t tiedCount = 0;
    for (size_t start = 0; start < samples.size(); start = findGroupEnd(start)) {
        uint64_t sum = computeSum(start);
        if (sum < smallestSum) {
            smallestSum = sum;
            tiedCount = 0;
        }
        if (sum == smallestSum)
            tiedCount++;
    }
    // Groups that share the smallest sum give the median of their values; they come in ascending order of value.
    uint64_t middleSum = 0;
    size_t tiedIndex = 0;
    for (size_t start = 0; start < samples.size(); start = findGroupEnd(start)) {
        if (computeSum(start) != smallestSum)
            continue;
        bool isMiddle = tiedIndex == tiedCount / 2 || (tiedCount % 2 == 0 && tiedIndex + 1 == tiedCount / 2);
        if (isMiddle)
            middleSum += computeMean(start, findGroupEnd(start));
        tiedIndex++;
    }
    return static_cast<uint32_t>(tiedCount % 2 == 1 ? middleSum : middleSum / 2);
}

void SummarizeRoundTrips(std::span<uint32_t> samples, uint16_t *minimumMilliseconds, uint16_t *medianMilliseconds)
{
    auto end = std::remove(samples.begin(), samples.end(), uint32_t{0});
    std::span<uint32_t> used = samples.first(static_cast<size_t>(end - samples.begin()));
    if (used.empty()) {
        *minimumMilliseconds = NO_ROUND_TRIP;
        *medianMilliseconds = NO_ROUND_TRIP;
        return;
    }
    std::sort(used.begin(), used.end());
    *minimumMilliseconds = ToMilliseconds(used[0]);
    *medianMilliseconds = ToMilliseconds(GetMedian(used));
}

}  // namespace xodk::online::sessions
