// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The file of a local cache (online/ticket_cache/ticket_cache.h). A file is a run of 512-byte sectors, each 500 bytes
// of payload and then the first 12 bytes of the payload's HMAC-SHA1 (RFC 2104) under the console's hard-disk key.
// Counted in payload bytes, integers little-endian, it holds:
//     0      the header, six dwords: slots, recent items, index data size, key size, record size, next stamp
//     24     the recent item, a copy of the entry used last: mark (1), slot number (4), index data, record, mark (1).
//            A kind with no recent item has none, and its index starts here
//     then   one index entry a slot: mark (1), stamp (4), index data. An entry that would cross the end of a sector's
//            payload starts at the next sector
//     then   from the next sector on, a run of whole sectors a slot, as many as hold the record and two marks (three
//            for a ticket, 24 for a friends list, 9 for a mute list): mark (1), the record, unused bytes, mark (1).
//            A kind whose record size is 0 has no such part: its file ends with the sectors of the index
// A mark of 0x2A says "free". Any other value is a counter that each write of the entry steps by one, past 0x2A: an
// item whose two marks differ, or a record whose marks are not its index entry's, was cut short while it was written
// and counts as missing.

#include "online/ticket_cache/ticket_cache.h"

#include <algorithm>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"

namespace xodk::online::ticket_cache {

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::WRONG_SIZE:
        return "wrong buffer size";
    case Result::NOT_A_CACHE:
        return "not a ticket cache file";
    case Result::MISSING:
        return "no such entry";
    case Result::DOES_NOT_FIT:
        return "a field is too long for the record";
    case Result::MALFORMED:
        return "malformed record";
    case Result::KEY_CHECK_FAILED:
        return "the session key does not decrypt";
    }
    return "unknown";
}

// --- The layout

namespace {

constexpr size_t SECTOR_SIGNATURE_BYTES = CACHE_SECTOR_BYTES - CACHE_PAYLOAD_BYTES;
constexpr size_t HEADER_BYTES = 24;
constexpr size_t HEADER_NEXT_STAMP_OFFSET = 20;
constexpr uint32_t FIRST_STAMP = 1;
// What an item holds beside its index data (and record): the recent item two marks and a slot number, an index entry
// a mark and a stamp.
constexpr size_t RECENT_ITEM_OVERHEAD_BYTES = 6;
constexpr size_t RECENT_ITEM_DATA_OFFSET = 5;
constexpr size_t INDEX_ENTRY_OVERHEAD_BYTES = 5;
constexpr size_t INDEX_ENTRY_DATA_OFFSET = 5;
// What a record area holds beside its record: a mark at each end.
constexpr size_t RECORD_AREA_OVERHEAD_BYTES = 2;
constexpr std::byte FREE_MARK{0x2A};

static_assert(SECTOR_SIGNATURE_BYTES <= crypto::hash::SHA1_DIGEST_BYTES);

// Where an item of size bytes that would start at offset does start: at the next sector when it would cross the end of
// a sector's payload.
constexpr size_t PlaceItem(size_t offset, size_t size)
{
    if (offset / CACHE_PAYLOAD_BYTES != (offset + size - 1) / CACHE_PAYLOAD_BYTES)
        return (offset / CACHE_PAYLOAD_BYTES + 1) * CACHE_PAYLOAD_BYTES;
    return offset;
}

// Where the index entry of slot starts, for a file with this many recent items and this index data size.
constexpr size_t LocateIndexEntry(size_t recentItemCount, size_t indexDataBytes, size_t recordBytes, size_t slot)
{
    size_t entryBytes = indexDataBytes + INDEX_ENTRY_OVERHEAD_BYTES;
    size_t recentBytes = recentItemCount * (indexDataBytes + recordBytes + RECENT_ITEM_OVERHEAD_BYTES);
    size_t offset = PlaceItem(HEADER_BYTES + recentBytes, entryBytes);
    for (size_t index = 0; index < slot; index++)
        offset = PlaceItem(offset + entryBytes, entryBytes);
    return offset;
}

constexpr CacheShape MakeShape(uint32_t slotCount, uint32_t recentItemCount, uint32_t indexDataBytes, uint32_t keyBytes, uint32_t recordBytes)
{
    CacheShape shape;
    shape.slotCount = slotCount;
    shape.recentItemCount = recentItemCount;
    shape.indexDataBytes = indexDataBytes;
    shape.keyBytes = keyBytes;
    shape.recordBytes = recordBytes;
    shape.firstIndexOffset = LocateIndexEntry(recentItemCount, indexDataBytes, recordBytes, 0);
    size_t indexEnd = LocateIndexEntry(recentItemCount, indexDataBytes, recordBytes, slotCount - 1) + indexDataBytes + INDEX_ENTRY_OVERHEAD_BYTES;
    shape.recordsOffset = (indexEnd + CACHE_PAYLOAD_BYTES - 1) / CACHE_PAYLOAD_BYTES * CACHE_PAYLOAD_BYTES;
    if (recordBytes != 0)
        shape.recordAreaBytes = (recordBytes + RECORD_AREA_OVERHEAD_BYTES + CACHE_PAYLOAD_BYTES - 1) / CACHE_PAYLOAD_BYTES * CACHE_PAYLOAD_BYTES;
    shape.fileBytes = (shape.recordsOffset + slotCount * shape.recordAreaBytes) / CACHE_PAYLOAD_BYTES * CACHE_SECTOR_BYTES;
    return shape;
}

constexpr CacheShape LOGON_TIMES_SHAPE = MakeShape(LOGON_TIME_SLOTS, 1, LOGON_TIME_INDEX_BYTES, LOGON_TIME_KEY_BYTES, 0);
constexpr CacheShape COMBINED_SHAPE = MakeShape(20, 1, COMBINED_INDEX_BYTES, COMBINED_KEY_BYTES, COMBINED_RECORD_BYTES);
constexpr CacheShape SERVICE_SHAPE = MakeShape(40, 1, SERVICE_INDEX_BYTES, SERVICE_KEY_BYTES, SERVICE_RECORD_BYTES);
constexpr CacheShape FRIENDS_SHAPE = MakeShape(LIST_SLOTS, 0, LIST_INDEX_BYTES, LIST_KEY_BYTES, FRIENDS_RECORD_BYTES);
constexpr CacheShape MUTED_USERS_SHAPE = MakeShape(LIST_SLOTS, 0, LIST_INDEX_BYTES, LIST_KEY_BYTES, MUTED_USERS_RECORD_BYTES);
constexpr CacheShape ACCEPTED_INVITE_SHAPE = MakeShape(1, 0, ACCEPTED_INVITE_INDEX_BYTES, ACCEPTED_INVITE_KEY_BYTES, 0);

// The sizes other clients' files have.
static_assert(LOGON_TIMES_SHAPE.firstIndexOffset == 54 && LOGON_TIMES_SHAPE.fileBytes == CACHE_SECTOR_BYTES);
static_assert(COMBINED_SHAPE.firstIndexOffset == 1294 && COMBINED_SHAPE.recordsOffset == 3000 && COMBINED_SHAPE.fileBytes == 33792);
static_assert(SERVICE_SHAPE.firstIndexOffset == 1500 && SERVICE_SHAPE.recordsOffset == 6500 && SERVICE_SHAPE.fileBytes == 68096);
static_assert(COMBINED_SHAPE.recordAreaBytes == 1500 && SERVICE_SHAPE.recordAreaBytes == 1500);
static_assert(FRIENDS_SHAPE.firstIndexOffset == 24 && FRIENDS_SHAPE.recordsOffset == 500 && FRIENDS_SHAPE.recordAreaBytes == 12000);
static_assert(FRIENDS_SHAPE.fileBytes == 98816 && FRIENDS_SHAPE.fileBytes == MAX_CACHE_FILE_BYTES);
static_assert(MUTED_USERS_SHAPE.firstIndexOffset == 24 && MUTED_USERS_SHAPE.recordsOffset == 500 && MUTED_USERS_SHAPE.recordAreaBytes == 4500);
static_assert(MUTED_USERS_SHAPE.fileBytes == 37376);
static_assert(ACCEPTED_INVITE_SHAPE.firstIndexOffset == 24 && ACCEPTED_INVITE_SHAPE.fileBytes == CACHE_SECTOR_BYTES);

// The largest index data, for buffers on the stack.
constexpr size_t MAX_INDEX_DATA_BYTES = ACCEPTED_INVITE_INDEX_BYTES;

size_t LocateIndexEntry(const CacheShape &shape, size_t slot)
{
    return LocateIndexEntry(shape.recentItemCount, shape.indexDataBytes, shape.recordBytes, slot);
}

size_t LocateRecordArea(const CacheShape &shape, size_t slot)
{
    return shape.recordsOffset + slot * shape.recordAreaBytes;
}

// The mark after this one: one more, past the value that says "free".
std::byte StepMark(std::byte mark)
{
    auto next = static_cast<std::byte>(std::to_integer<uint8_t>(mark) + 1);
    if (next == FREE_MARK)
        next = static_cast<std::byte>(std::to_integer<uint8_t>(next) + 1);
    return next;
}

}  // namespace

const CacheShape &GetCacheShape(CacheKind kind)
{
    switch (kind) {
    case CacheKind::LOGON_TIMES:
        return LOGON_TIMES_SHAPE;
    case CacheKind::COMBINED_TICKET:
        return COMBINED_SHAPE;
    case CacheKind::SERVICE_TICKET:
        return SERVICE_SHAPE;
    case CacheKind::FRIENDS_LIST:
        return FRIENDS_SHAPE;
    case CacheKind::MUTED_USERS:
        return MUTED_USERS_SHAPE;
    case CacheKind::ACCEPTED_INVITE:
        break;
    }
    return ACCEPTED_INVITE_SHAPE;
}

// --- Payload bytes and sector signatures

namespace {

// Copies payload bytes out of the file, across sector ends.
void ReadPayload(std::span<const std::byte> file, size_t offset, std::span<std::byte> bytes)
{
    size_t done = 0;
    while (done < bytes.size()) {
        size_t sector = (offset + done) / CACHE_PAYLOAD_BYTES;
        size_t within = (offset + done) % CACHE_PAYLOAD_BYTES;
        size_t count = std::min(bytes.size() - done, CACHE_PAYLOAD_BYTES - within);
        std::copy_n(file.begin() + sector * CACHE_SECTOR_BYTES + within, count, bytes.begin() + done);
        done += count;
    }
}

void WritePayload(std::span<std::byte> file, size_t offset, std::span<const std::byte> bytes)
{
    size_t done = 0;
    while (done < bytes.size()) {
        size_t sector = (offset + done) / CACHE_PAYLOAD_BYTES;
        size_t within = (offset + done) % CACHE_PAYLOAD_BYTES;
        size_t count = std::min(bytes.size() - done, CACHE_PAYLOAD_BYTES - within);
        std::copy_n(bytes.begin() + done, count, file.begin() + sector * CACHE_SECTOR_BYTES + within);
        done += count;
    }
}

std::byte ReadPayloadByte(std::span<const std::byte> file, size_t offset)
{
    return file[offset / CACHE_PAYLOAD_BYTES * CACHE_SECTOR_BYTES + offset % CACHE_PAYLOAD_BYTES];
}

void WritePayloadByte(std::span<std::byte> file, size_t offset, std::byte value)
{
    file[offset / CACHE_PAYLOAD_BYTES * CACHE_SECTOR_BYTES + offset % CACHE_PAYLOAD_BYTES] = value;
}

uint32_t ReadPayloadWord(std::span<const std::byte> file, size_t offset)
{
    std::array<std::byte, sizeof(uint32_t)> bytes;
    ReadPayload(file, offset, bytes);
    return ReadLittleEndian<uint32_t>(bytes, 0);
}

void WritePayloadWord(std::span<std::byte> file, size_t offset, uint32_t value)
{
    std::array<std::byte, sizeof(uint32_t)> bytes;
    WriteLittleEndian<uint32_t>(bytes, 0, value);
    WritePayload(file, offset, bytes);
}

// Signs the sectors that hold the payload bytes from offset on.
void SignSectors(const keys::ConsoleKey &hardDiskKey, std::span<std::byte> file, size_t offset, size_t size)
{
    for (size_t sector = offset / CACHE_PAYLOAD_BYTES; sector <= (offset + size - 1) / CACHE_PAYLOAD_BYTES; sector++) {
        std::span<std::byte> bytes = file.subspan(sector * CACHE_SECTOR_BYTES, CACHE_SECTOR_BYTES);
        crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(hardDiskKey, bytes.first(CACHE_PAYLOAD_BYTES));
        std::copy_n(digest.begin(), SECTOR_SIGNATURE_BYTES, bytes.begin() + CACHE_PAYLOAD_BYTES);
    }
}

bool AreSectorsSigned(const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> file, size_t offset, size_t size)
{
    for (size_t sector = offset / CACHE_PAYLOAD_BYTES; sector <= (offset + size - 1) / CACHE_PAYLOAD_BYTES; sector++) {
        std::span<const std::byte> bytes = file.subspan(sector * CACHE_SECTOR_BYTES, CACHE_SECTOR_BYTES);
        crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(hardDiskKey, bytes.first(CACHE_PAYLOAD_BYTES));
        if (!AreBytesEqual(std::span(digest).first(SECTOR_SIGNATURE_BYTES), bytes.subspan(CACHE_PAYLOAD_BYTES)))
            return false;
    }
    return true;
}

// The header a file of this shape starts with, but for its next stamp.
std::array<uint32_t, 5> MakeHeaderWords(const CacheShape &shape)
{
    return {shape.slotCount, shape.recentItemCount, shape.indexDataBytes, shape.keyBytes, shape.recordBytes};
}

// True when the index data at offset starts with entryKey.
bool HasKey(std::span<const std::byte> file, size_t offset, std::span<const std::byte> entryKey)
{
    std::array<std::byte, MAX_INDEX_DATA_BYTES> stored;
    std::span<std::byte> key = std::span(stored).first(entryKey.size());
    ReadPayload(file, offset, key);
    return std::ranges::equal(key, entryKey);
}

// The slot whose index entry is in use under entryKey, or the shape's slot count.
size_t FindSlot(const CacheShape &shape, std::span<const std::byte> file, std::span<const std::byte> entryKey)
{
    for (size_t slot = 0; slot < shape.slotCount; slot++) {
        size_t entry = LocateIndexEntry(shape, slot);
        if (ReadPayloadByte(file, entry) != FREE_MARK && HasKey(file, entry + INDEX_ENTRY_DATA_OFFSET, entryKey))
            return slot;
    }
    return shape.slotCount;
}

// The slot an entry with entryKey is written to. The recent item decides when it is whole and holds the key: the
// slot it names. Otherwise the index is walked in order, to its end or to the first entry in use under the key, which
// is the slot. Without one, the slot is the first free entry; and without a free entry the candidate the walk left:
// each entry whose stamp is below the smallest seen so far becomes the candidate (of two equal stamps the earlier
// entry stays), and so does an entry whose stamp is no stamp the file could have given, one not below the header's
// next stamp, after which only a later entry of that kind takes its place.
size_t ChooseSlot(const CacheShape &shape, std::span<const std::byte> file, std::span<const std::byte> entryKey)
{
    if (shape.recentItemCount != 0) {
        size_t recentBytes = shape.indexDataBytes + shape.recordBytes + RECENT_ITEM_OVERHEAD_BYTES;
        std::byte recentMark = ReadPayloadByte(file, HEADER_BYTES);
        uint32_t recentSlot = ReadPayloadWord(file, HEADER_BYTES + 1);
        if (recentMark != FREE_MARK && ReadPayloadByte(file, HEADER_BYTES + recentBytes - 1) == recentMark && recentSlot < shape.slotCount &&
            HasKey(file, HEADER_BYTES + RECENT_ITEM_DATA_OFFSET, entryKey))
            return recentSlot;
    }
    uint32_t nextStamp = ReadPayloadWord(file, HEADER_NEXT_STAMP_OFFSET);
    uint32_t smallestStamp = UINT32_MAX;
    size_t candidate = 0;
    size_t freeSlot = shape.slotCount;
    for (size_t slot = 0; slot < shape.slotCount; slot++) {
        size_t entry = LocateIndexEntry(shape, slot);
        if (ReadPayloadByte(file, entry) == FREE_MARK) {
            if (freeSlot == shape.slotCount)
                freeSlot = slot;
            continue;
        }
        if (HasKey(file, entry + INDEX_ENTRY_DATA_OFFSET, entryKey))
            return slot;
        if (freeSlot != shape.slotCount)
            continue;
        uint32_t stamp = ReadPayloadWord(file, entry + 1);
        if (stamp < smallestStamp) {
            smallestStamp = stamp;
            candidate = slot;
        } else if (stamp >= nextStamp) {
            smallestStamp = 0;
            candidate = slot;
        }
    }
    return freeSlot != shape.slotCount ? freeSlot : candidate;
}

}  // namespace

// --- The file as a whole

Result FormatCacheFile(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<std::byte> file)
{
    const CacheShape &shape = GetCacheShape(kind);
    if (file.size() != shape.fileBytes)
        return Result::WRONG_SIZE;
    std::fill(file.begin(), file.end(), std::byte{0});
    std::array<uint32_t, 5> words = MakeHeaderWords(shape);
    for (size_t index = 0; index < words.size(); index++)
        WritePayloadWord(file, index * sizeof(uint32_t), words[index]);
    WritePayloadWord(file, HEADER_NEXT_STAMP_OFFSET, FIRST_STAMP);
    if (shape.recentItemCount != 0) {
        size_t recentBytes = shape.indexDataBytes + shape.recordBytes + RECENT_ITEM_OVERHEAD_BYTES;
        WritePayloadByte(file, HEADER_BYTES, FREE_MARK);
        WritePayloadByte(file, HEADER_BYTES + recentBytes - 1, FREE_MARK);
    }
    for (size_t slot = 0; slot < shape.slotCount; slot++) {
        WritePayloadByte(file, LocateIndexEntry(shape, slot), FREE_MARK);
        if (shape.recordBytes == 0)
            continue;
        WritePayloadByte(file, LocateRecordArea(shape, slot), FREE_MARK);
        WritePayloadByte(file, LocateRecordArea(shape, slot) + shape.recordAreaBytes - 1, FREE_MARK);
    }
    SignSectors(hardDiskKey, file, 0, file.size() / CACHE_SECTOR_BYTES * CACHE_PAYLOAD_BYTES);
    return Result::SUCCESS;
}

Result CheckCacheFile(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> file)
{
    const CacheShape &shape = GetCacheShape(kind);
    if (file.size() != shape.fileBytes)
        return Result::NOT_A_CACHE;
    std::array<uint32_t, 5> words = MakeHeaderWords(shape);
    for (size_t index = 0; index < words.size(); index++) {
        if (ReadPayloadWord(file, index * sizeof(uint32_t)) != words[index])
            return Result::NOT_A_CACHE;
    }
    if (!AreSectorsSigned(hardDiskKey, file, 0, shape.recordsOffset))
        return Result::NOT_A_CACHE;
    return Result::SUCCESS;
}

// --- Entries

Result FindCacheEntry(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<const std::byte> file, std::span<const std::byte> entryKey,
                      std::span<std::byte> indexData, std::span<std::byte> record)
{
    const CacheShape &shape = GetCacheShape(kind);
    if (file.size() != shape.fileBytes || entryKey.size() != shape.keyBytes || indexData.size() != shape.indexDataBytes ||
        record.size() != shape.recordBytes)
        return Result::WRONG_SIZE;

    // The copy of the entry used last, in a kind that has one.
    if (shape.recentItemCount != 0) {
        size_t recentBytes = shape.indexDataBytes + shape.recordBytes + RECENT_ITEM_OVERHEAD_BYTES;
        std::byte recentMark = ReadPayloadByte(file, HEADER_BYTES);
        bool recentWhole = recentMark != FREE_MARK && ReadPayloadByte(file, HEADER_BYTES + recentBytes - 1) == recentMark &&
                           ReadPayloadWord(file, HEADER_BYTES + 1) < shape.slotCount;
        if (recentWhole && HasKey(file, HEADER_BYTES + RECENT_ITEM_DATA_OFFSET, entryKey)) {
            ReadPayload(file, HEADER_BYTES + RECENT_ITEM_DATA_OFFSET, indexData);
            ReadPayload(file, HEADER_BYTES + RECENT_ITEM_DATA_OFFSET + shape.indexDataBytes, record);
            return Result::SUCCESS;
        }
    }

    size_t slot = FindSlot(shape, file, entryKey);
    if (slot == shape.slotCount)
        return Result::MISSING;
    size_t entry = LocateIndexEntry(shape, slot);
    ReadPayload(file, entry + INDEX_ENTRY_DATA_OFFSET, indexData);
    if (shape.recordBytes == 0)
        return Result::SUCCESS;
    size_t area = LocateRecordArea(shape, slot);
    std::byte mark = ReadPayloadByte(file, entry);
    bool recordWhole = AreSectorsSigned(hardDiskKey, file, area, shape.recordAreaBytes) && ReadPayloadByte(file, area) == mark &&
                       ReadPayloadByte(file, area + shape.recordAreaBytes - 1) == mark;
    if (!recordWhole)
        return Result::MISSING;
    ReadPayload(file, area + 1, record);
    return Result::SUCCESS;
}

Result StoreCacheEntry(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<std::byte> file, std::span<const std::byte> indexData,
                       std::span<const std::byte> record)
{
    const CacheShape &shape = GetCacheShape(kind);
    if (file.size() != shape.fileBytes || indexData.size() != shape.indexDataBytes || record.size() != shape.recordBytes)
        return Result::WRONG_SIZE;

    size_t slot = ChooseSlot(shape, file, indexData.first(shape.keyBytes));

    // The record first, then the index entry, then the recent item: a write cut short leaves marks that differ.
    size_t entry = LocateIndexEntry(shape, slot);
    std::byte mark = StepMark(ReadPayloadByte(file, entry));
    if (shape.recordBytes != 0) {
        size_t area = LocateRecordArea(shape, slot);
        WritePayloadByte(file, area, mark);
        WritePayload(file, area + 1, record);
        WritePayloadByte(file, area + shape.recordAreaBytes - 1, mark);
        SignSectors(hardDiskKey, file, area, shape.recordAreaBytes);
    }

    uint32_t stamp = ReadPayloadWord(file, HEADER_NEXT_STAMP_OFFSET);
    WritePayloadByte(file, entry, mark);
    WritePayloadWord(file, entry + 1, stamp);
    WritePayload(file, entry + INDEX_ENTRY_DATA_OFFSET, indexData);
    WritePayloadWord(file, HEADER_NEXT_STAMP_OFFSET, stamp + 1);

    if (shape.recentItemCount != 0) {
        size_t recentBytes = shape.indexDataBytes + shape.recordBytes + RECENT_ITEM_OVERHEAD_BYTES;
        std::byte recentMark = StepMark(ReadPayloadByte(file, HEADER_BYTES));
        WritePayloadByte(file, HEADER_BYTES, recentMark);
        WritePayloadWord(file, HEADER_BYTES + 1, static_cast<uint32_t>(slot));
        WritePayload(file, HEADER_BYTES + RECENT_ITEM_DATA_OFFSET, indexData);
        WritePayload(file, HEADER_BYTES + RECENT_ITEM_DATA_OFFSET + shape.indexDataBytes, record);
        WritePayloadByte(file, HEADER_BYTES + recentBytes - 1, recentMark);
    }
    SignSectors(hardDiskKey, file, 0, shape.recordsOffset);
    return Result::SUCCESS;
}

Result DeleteCacheEntry(CacheKind kind, const keys::ConsoleKey &hardDiskKey, std::span<std::byte> file, std::span<const std::byte> entryKey)
{
    const CacheShape &shape = GetCacheShape(kind);
    if (file.size() != shape.fileBytes || entryKey.size() != shape.keyBytes)
        return Result::WRONG_SIZE;
    size_t slot = FindSlot(shape, file, entryKey);
    if (slot == shape.slotCount)
        return Result::MISSING;
    WritePayloadByte(file, LocateIndexEntry(shape, slot), FREE_MARK);
    if (shape.recentItemCount != 0 && ReadPayloadByte(file, HEADER_BYTES) != FREE_MARK && ReadPayloadWord(file, HEADER_BYTES + 1) == slot)
        WritePayloadByte(file, HEADER_BYTES, FREE_MARK);
    SignSectors(hardDiskKey, file, 0, shape.recordsOffset);
    return Result::SUCCESS;
}

}  // namespace xodk::online::ticket_cache
