// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The hard disk's configuration sectors (online/keys/keys.h): the frame of a sector, the signature of the network
// configuration in sector 0 and the user account index in sector 3.
//
// A sector, 512 bytes, integers little-endian:
//     0x000  magic 0x79132568
//     0x004  two version dwords, written 1; a reader takes any non-zero value
//     0x00C  492 bytes of payload
//     0x1F8  checksum
//     0x1FC  trailer 0xAA550000

#include "online/keys/keys.h"

#include <algorithm>
#include <cstring>
#include <xodk/crypto/hash.hpp>
#include "online/byte_fields.h"

namespace xodk::online::keys {

// --- The sector frame

namespace {

constexpr uint32_t SECTOR_MAGIC = 0x79132568;
constexpr uint32_t SECTOR_TRAILER = 0xAA550000;
constexpr uint32_t SECTOR_VERSION = 1;
constexpr size_t MAGIC_OFFSET = 0x000;
constexpr size_t FIRST_VERSION_OFFSET = 0x004;
constexpr size_t SECOND_VERSION_OFFSET = 0x008;
constexpr size_t PAYLOAD_OFFSET = 0x00C;
constexpr size_t CHECKSUM_OFFSET = 0x1F8;
constexpr size_t TRAILER_OFFSET = 0x1FC;

// The first configuration sector is the disk's sector 8.
constexpr uint32_t FIRST_DISK_SECTOR = 8;

// The second set of sectors and the environment that uses it.
constexpr uint32_t SECOND_SET_OFFSET = 12;
constexpr std::string_view SECOND_SET_TAG = "GSRV";

}  // namespace

uint32_t LocateSector(uint32_t sector, std::string_view environmentTag)
{
    return environmentTag == SECOND_SET_TAG ? sector + SECOND_SET_OFFSET : sector;
}

uint64_t GetSectorByteOffset(uint32_t sectorIndex)
{
    return static_cast<uint64_t>(sectorIndex + FIRST_DISK_SECTOR) * SECTOR_BYTES;
}

uint32_t ComputeSectorChecksum(std::span<const std::byte, SECTOR_BYTES> sector)
{
    uint64_t sum = 0;
    for (size_t offset = 0; offset < SECTOR_BYTES; offset += sizeof(uint32_t)) {
        if (offset != CHECKSUM_OFFSET)
            sum += ReadLittleEndian<uint32_t>(sector, offset);
    }
    // 128 dwords carry at most 7 bits past 32, so two folds bring every carry back in.
    sum = (sum & 0xFFFFFFFF) + (sum >> 32);
    sum = (sum & 0xFFFFFFFF) + (sum >> 32);
    return ~static_cast<uint32_t>(sum);
}

Result ParseSector(std::span<const std::byte> sector, SectorPayload *payload)
{
    payload->fill(std::byte{0});
    if (sector.size() != SECTOR_BYTES)
        return Result::WRONG_SIZE;
    bool framed = ReadLittleEndian<uint32_t>(sector, MAGIC_OFFSET) == SECTOR_MAGIC && ReadLittleEndian<uint32_t>(sector, FIRST_VERSION_OFFSET) != 0 &&
                  ReadLittleEndian<uint32_t>(sector, SECOND_VERSION_OFFSET) != 0 && ReadLittleEndian<uint32_t>(sector, TRAILER_OFFSET) == SECTOR_TRAILER;
    if (!framed)
        return Result::NOT_A_SECTOR;
    if (ReadLittleEndian<uint32_t>(sector, CHECKSUM_OFFSET) != ComputeSectorChecksum(sector.first<SECTOR_BYTES>()))
        return Result::BAD_CHECKSUM;
    std::memcpy(payload->data(), sector.data() + PAYLOAD_OFFSET, SECTOR_PAYLOAD_BYTES);
    return Result::SUCCESS;
}

void BuildSector(const SectorPayload &payload, std::span<std::byte, SECTOR_BYTES> sector)
{
    WriteLittleEndian<uint32_t>(sector, MAGIC_OFFSET, SECTOR_MAGIC);
    WriteLittleEndian<uint32_t>(sector, FIRST_VERSION_OFFSET, SECTOR_VERSION);
    WriteLittleEndian<uint32_t>(sector, SECOND_VERSION_OFFSET, SECTOR_VERSION);
    std::memcpy(sector.data() + PAYLOAD_OFFSET, payload.data(), SECTOR_PAYLOAD_BYTES);
    WriteLittleEndian<uint32_t>(sector, TRAILER_OFFSET, SECTOR_TRAILER);
    WriteLittleEndian<uint32_t>(sector, CHECKSUM_OFFSET, ComputeSectorChecksum(sector));
}

// --- Network configuration
//
// The payload of sector 0:
//     0x000  0x28 bytes this code does not interpret, but for the dword at 0x14 that a reset zeroes
//     0x028  signature, 20 bytes
//     0x03C  the signed area, 0x1B0 bytes to the end of the payload; its first dword is the tag "2VBX" and its last
//            the tag "PCBX"

namespace {

constexpr size_t RESET_FIELD_OFFSET = 0x14;
constexpr size_t SIGNATURE_OFFSET = 0x28;
constexpr size_t SIGNED_AREA_OFFSET = 0x3C;
constexpr size_t SIGNED_AREA_BYTES = 0x1B0;
constexpr size_t LAST_TAG_OFFSET = 0x1E8;
constexpr uint32_t FIRST_TAG = 0x58425632;
constexpr uint32_t LAST_TAG = 0x58424350;

static_assert(SIGNED_AREA_OFFSET + SIGNED_AREA_BYTES == SECTOR_PAYLOAD_BYTES);

// The HMAC-SHA1 under the hard-disk key of the signed area followed by its first four bytes once more.
crypto::hash::SHA1Digest SignConfiguration(const SectorPayload &payload, const ConsoleKey &hardDiskKey)
{
    std::array<std::byte, SIGNED_AREA_BYTES + sizeof(uint32_t)> message;
    std::memcpy(message.data(), payload.data() + SIGNED_AREA_OFFSET, SIGNED_AREA_BYTES);
    std::memcpy(message.data() + SIGNED_AREA_BYTES, payload.data() + SIGNED_AREA_OFFSET, sizeof(uint32_t));
    return crypto::hash::ComputeHMACSHA1(hardDiskKey, message);
}

}  // namespace

bool IsNetworkConfigurationSigned(const SectorPayload &payload, const ConsoleKey &hardDiskKey)
{
    crypto::hash::SHA1Digest signature = SignConfiguration(payload, hardDiskKey);
    return AreBytesEqual(signature, std::span(payload).subspan(SIGNATURE_OFFSET, signature.size()));
}

void SignNetworkConfiguration(SectorPayload *payload, const ConsoleKey &hardDiskKey)
{
    WriteLittleEndian<uint32_t>(*payload, SIGNED_AREA_OFFSET, FIRST_TAG);
    WriteLittleEndian<uint32_t>(*payload, LAST_TAG_OFFSET, LAST_TAG);
    WriteField(*payload, SIGNATURE_OFFSET, SignConfiguration(*payload, hardDiskKey));
}

void ResetNetworkConfiguration(SectorPayload *payload, const ConsoleKey &hardDiskKey)
{
    std::fill_n(payload->begin() + SIGNED_AREA_OFFSET, SIGNED_AREA_BYTES, std::byte{0});
    WriteLittleEndian<uint32_t>(*payload, RESET_FIELD_OFFSET, 0);
    SignNetworkConfiguration(payload, hardDiskKey);
}

// --- User account index
//
// The payload of sector 3 starts with eight entries of 12 bytes: a dword that is non-zero when the slot is used, then
// the 8-byte cipher vector of the slot's record.

namespace {

constexpr size_t INDEX_ENTRY_BYTES = 12;
constexpr size_t ENTRY_VECTOR_OFFSET = 4;

}  // namespace

UserIndex ParseUserIndex(const SectorPayload &payload)
{
    UserIndex index;
    for (size_t slot = 0; slot < USER_SLOT_COUNT; slot++) {
        index[slot].inUse = ReadLittleEndian<uint32_t>(payload, slot * INDEX_ENTRY_BYTES);
        ReadField(payload, slot * INDEX_ENTRY_BYTES + ENTRY_VECTOR_OFFSET, &index[slot].vector);
    }
    return index;
}

void WriteUserIndex(const UserIndex &index, SectorPayload *payload)
{
    for (size_t slot = 0; slot < USER_SLOT_COUNT; slot++) {
        WriteLittleEndian<uint32_t>(*payload, slot * INDEX_ENTRY_BYTES, index[slot].inUse);
        WriteField(*payload, slot * INDEX_ENTRY_BYTES + ENTRY_VECTOR_OFFSET, index[slot].vector);
    }
}

}  // namespace xodk::online::keys
