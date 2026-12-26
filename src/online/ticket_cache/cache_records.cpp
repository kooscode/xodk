// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The entries of the two ticket caches (online/ticket_cache/ticket_cache.h), integers little-endian.
//
// A combined ticket's index data, 56 bytes, of which the first 40 are its key:
//     0x00  machine id (8)                       0x28  the ticket's start, FILETIME (8)
//     0x08  four user ids, ascending (32)        0x30  the ticket's end (8)
// and its record, 0x4B8 bytes:
//     0x000  client name as text (64)            0x090  session key, encrypted (16)
//     0x040  client realm (24)                   0x0A0  check of the session key (20)
//     0x058  realm of the TGS request (24)       0x0B4  ticket length (4)
//     0x070  32 bytes of 0                       0x0B8  ticket (1024)
//
// A service ticket's index data, 116 bytes, of which the first 100 are its key:
//     0x00  machine id (8)                       0x30  number of service ids (4)
//     0x08  four user ids (32)                   0x34  the service ids in their slots (48)
//     0x28  title id (4)                         0x64  the ticket's start (8)
//     0x2C  title version (4)                    0x6C  the ticket's end (8)
// and its record, 0x528 bytes:
//     0x000  gateway address, network order (4)  0x078  ports of the twelve first slots (24); compact list: results
//     0x004  bandwidth word (4)                         of the four extra slots (16)
//     0x008  compact list: ports of the twelve   0x090  client name as text (64)
//            first slots (24)                    0x0D0  client realm (24)
//     0x020  compact list: ports of the four     0x0E8  realm of the TGS request (24)
//            extra slots (8)                     0x100  gateway key, encrypted (16)
//     0x028  result of each user (16)            0x110  check of the gateway key (20)
//     0x038  flags of each user (16)             0x124  ticket length (4)
//     0x048  results of the twelve first         0x128  ticket (1024)
//            slots (48)
//
// A client name as text is its type in decimal, then each of its strings, each with its NUL, and one more NUL.

#include "online/ticket_cache/ticket_cache.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include "online/byte_fields.h"

namespace xodk::online::ticket_cache {

// --- Fields both records share

namespace {

constexpr size_t NAME_TEXT_BYTES = 64;

// Offsets in both kinds of index data.
constexpr size_t INDEX_MACHINE_OFFSET = 0x00;
constexpr size_t INDEX_USERS_OFFSET = 0x08;

// Where the ticket's part starts in each record: the names, the session key and the ticket follow in the same order.
constexpr size_t COMBINED_GRANT_OFFSET = 0x000;
constexpr size_t SERVICE_GRANT_OFFSET = 0x090;

// Offsets in the ticket's part.
constexpr size_t GRANT_NAME_OFFSET = 0x00;
constexpr size_t GRANT_CLIENT_REALM_OFFSET = 0x40;
constexpr size_t GRANT_REQUEST_REALM_OFFSET = 0x58;
constexpr size_t GRANT_KEY_OFFSET = 0x70;
constexpr size_t GRANT_CHECK_OFFSET = 0x80;
constexpr size_t GRANT_TICKET_LENGTH_OFFSET = 0x94;
constexpr size_t GRANT_TICKET_OFFSET = 0x98;

// The combined record holds 32 bytes of 0 between the realms and the key.
constexpr size_t COMBINED_KEY_SHIFT = 0x20;

static_assert(COMBINED_GRANT_OFFSET + GRANT_TICKET_OFFSET + COMBINED_KEY_SHIFT + kerberos::MAX_TICKET_BYTES == COMBINED_RECORD_BYTES);
static_assert(SERVICE_GRANT_OFFSET + GRANT_TICKET_OFFSET + kerberos::MAX_TICKET_BYTES == SERVICE_RECORD_BYTES);

void WriteOwners(const TicketOwners &owners, std::span<std::byte> indexData)
{
    WriteLittleEndian<uint64_t>(indexData, INDEX_MACHINE_OFFSET, owners.machineId);
    for (size_t index = 0; index < kerberos::MAX_USERS; index++)
        WriteLittleEndian<uint64_t>(indexData, INDEX_USERS_OFFSET + index * sizeof(uint64_t), owners.userIds[index]);
}

TicketOwners ReadOwners(std::span<const std::byte> indexData)
{
    TicketOwners owners;
    owners.machineId = ReadLittleEndian<uint64_t>(indexData, INDEX_MACHINE_OFFSET);
    for (size_t index = 0; index < kerberos::MAX_USERS; index++)
        owners.userIds[index] = ReadLittleEndian<uint64_t>(indexData, INDEX_USERS_OFFSET + index * sizeof(uint64_t));
    return owners;
}

// A client name as the record's text; false when it does not fit.
bool WriteNameText(const kerberos::PrincipalName &name, std::span<std::byte, NAME_TEXT_BYTES> text)
{
    std::array<char, NAME_TEXT_BYTES> buffer{};
    std::to_chars_result typeEnd = std::to_chars(buffer.data(), buffer.data() + buffer.size(), name.type);
    if (typeEnd.ec != std::errc{})
        return false;
    // Past the type's NUL.
    size_t used = static_cast<size_t>(typeEnd.ptr - buffer.data()) + 1;
    for (size_t index = 0; index < name.componentCount; index++) {
        size_t length = GetTextLength(name.components[index]);
        // An empty string would read as the end of the name.
        if (length == 0 || used + length + 1 >= buffer.size())
            return false;
        std::memcpy(buffer.data() + used, name.components[index].data(), length);
        used += length + 1;
    }
    // The closing NUL is the byte at used, which the zeroed buffer has.
    if (used >= buffer.size())
        return false;
    std::memcpy(text.data(), buffer.data(), buffer.size());
    return true;
}

bool ParseNameText(std::span<const std::byte> text, kerberos::PrincipalName *name)
{
    *name = kerberos::PrincipalName{};
    std::array<char, NAME_TEXT_BYTES> buffer;
    std::memcpy(buffer.data(), text.data(), buffer.size());
    // Every string ends inside the field.
    if (buffer.back() != '\0')
        return false;
    size_t typeLength = std::strlen(buffer.data());
    std::from_chars_result typeEnd = std::from_chars(buffer.data(), buffer.data() + typeLength, name->type);
    if (typeLength == 0 || typeEnd.ec != std::errc{} || typeEnd.ptr != buffer.data() + typeLength)
        return false;
    size_t used = typeLength + 1;
    while (used < buffer.size() && buffer[used] != '\0') {
        size_t length = std::strlen(buffer.data() + used);
        if (name->componentCount == kerberos::MAX_NAME_COMPONENTS || length >= kerberos::NAME_COMPONENT_BYTES)
            return false;
        std::memcpy(name->components[name->componentCount].data(), buffer.data() + used, length);
        name->componentCount++;
        used += length + 1;
    }
    return true;
}

// Writes the ticket's part of a record at offset: names, realms, the protected session key and the ticket. keyShift is
// the gap the record has before the key.
Result WriteGrant(const kerberos::TicketGrant &grant, const kerberos::Realm &requestRealm, std::span<const keys::AccountKey> userKeys,
                  const keys::ConsoleKey &hardDiskKey, std::span<std::byte> record, size_t offset, size_t keyShift)
{
    if (grant.ticketBytes == 0 || grant.ticketBytes > kerberos::MAX_TICKET_BYTES)
        return Result::DOES_NOT_FIT;
    if (!WriteNameText(grant.clientName, record.subspan(offset + GRANT_NAME_OFFSET).first<NAME_TEXT_BYTES>()))
        return Result::DOES_NOT_FIT;
    WriteField(record, offset + GRANT_CLIENT_REALM_OFFSET, grant.clientRealm);
    WriteField(record, offset + GRANT_REQUEST_REALM_OFFSET, requestRealm);
    kerberos::StoredSessionKey stored = kerberos::ProtectSessionKey(grant.sessionKey, userKeys, hardDiskKey);
    WriteField(record, offset + keyShift + GRANT_KEY_OFFSET, stored.encrypted);
    WriteField(record, offset + keyShift + GRANT_CHECK_OFFSET, stored.check);
    WriteLittleEndian<uint32_t>(record, offset + keyShift + GRANT_TICKET_LENGTH_OFFSET, static_cast<uint32_t>(grant.ticketBytes));
    std::memcpy(record.data() + offset + keyShift + GRANT_TICKET_OFFSET, grant.ticket.data(), grant.ticketBytes);
    return Result::SUCCESS;
}

Result ParseGrant(std::span<const std::byte> record, size_t offset, size_t keyShift, std::span<const keys::AccountKey> userKeys,
                  const keys::ConsoleKey &hardDiskKey, kerberos::TicketGrant *grant, kerberos::Realm *requestRealm)
{
    if (!ParseNameText(record.subspan(offset + GRANT_NAME_OFFSET, NAME_TEXT_BYTES), &grant->clientName))
        return Result::MALFORMED;
    ReadField(record, offset + GRANT_CLIENT_REALM_OFFSET, &grant->clientRealm);
    ReadField(record, offset + GRANT_REQUEST_REALM_OFFSET, requestRealm);
    size_t ticketBytes = ReadLittleEndian<uint32_t>(record, offset + keyShift + GRANT_TICKET_LENGTH_OFFSET);
    if (grant->clientRealm.back() != '\0' || requestRealm->back() != '\0' || ticketBytes == 0 || ticketBytes > kerberos::MAX_TICKET_BYTES)
        return Result::MALFORMED;
    kerberos::StoredSessionKey stored;
    ReadField(record, offset + keyShift + GRANT_KEY_OFFSET, &stored.encrypted);
    ReadField(record, offset + keyShift + GRANT_CHECK_OFFSET, &stored.check);
    if (!kerberos::RecoverSessionKey(stored, userKeys, hardDiskKey, &grant->sessionKey))
        return Result::KEY_CHECK_FAILED;
    std::memcpy(grant->ticket.data(), record.data() + offset + keyShift + GRANT_TICKET_OFFSET, ticketBytes);
    grant->ticketBytes = ticketBytes;
    return Result::SUCCESS;
}

}  // namespace

// --- Combined tickets

namespace {

constexpr size_t COMBINED_START_OFFSET = 0x28;
constexpr size_t COMBINED_END_OFFSET = 0x30;

static_assert(COMBINED_START_OFFSET == COMBINED_KEY_BYTES && COMBINED_END_OFFSET + sizeof(uint64_t) == COMBINED_INDEX_BYTES);

// The fields of a service ticket's index data and record.
constexpr size_t SERVICE_TITLE_ID_OFFSET = 0x28;
constexpr size_t SERVICE_TITLE_VERSION_OFFSET = 0x2C;
constexpr size_t SERVICE_COUNT_OFFSET = 0x30;
constexpr size_t SERVICE_LIST_OFFSET = 0x34;
constexpr size_t SERVICE_START_OFFSET = 0x64;
constexpr size_t SERVICE_END_OFFSET = 0x6C;

static_assert(SERVICE_LIST_OFFSET + kerberos::SERVICE_LIST_BYTES == SERVICE_KEY_BYTES && SERVICE_START_OFFSET == SERVICE_KEY_BYTES);
static_assert(SERVICE_END_OFFSET + sizeof(uint64_t) == SERVICE_INDEX_BYTES);

constexpr size_t RECORD_GATEWAY_OFFSET = 0x000;
constexpr size_t RECORD_BANDWIDTH_OFFSET = 0x004;
constexpr size_t RECORD_COMPACT_PORTS_OFFSET = 0x008;
constexpr size_t RECORD_EXTRA_PORTS_OFFSET = 0x020;
constexpr size_t RECORD_USER_RESULTS_OFFSET = 0x028;
constexpr size_t RECORD_USER_FLAGS_OFFSET = 0x038;
constexpr size_t RECORD_RESULTS_OFFSET = 0x048;
// The ports of a list of up to twelve ids, or the results of a compact list's extra slots.
constexpr size_t RECORD_PORTS_OFFSET = 0x078;

// Where the record keeps a slot's port and its result.
size_t LocatePort(bool compact, size_t slot)
{
    if (!compact)
        return RECORD_PORTS_OFFSET + slot * sizeof(uint16_t);
    if (slot < kerberos::FIRST_SERVICE_SLOTS)
        return RECORD_COMPACT_PORTS_OFFSET + slot * sizeof(uint16_t);
    return RECORD_EXTRA_PORTS_OFFSET + (slot - kerberos::FIRST_SERVICE_SLOTS) * sizeof(uint16_t);
}

size_t LocateResult(size_t slot)
{
    if (slot < kerberos::FIRST_SERVICE_SLOTS)
        return RECORD_RESULTS_OFFSET + slot * sizeof(uint32_t);
    return RECORD_PORTS_OFFSET + (slot - kerberos::FIRST_SERVICE_SLOTS) * sizeof(uint32_t);
}

// How many slots a record of either form of list keeps results for.
size_t CountSlots(bool compact)
{
    return compact ? kerberos::SERVICE_SLOTS : kerberos::FIRST_SERVICE_SLOTS;
}

void WriteServiceIndexKey(const ServiceTicket &ticket, std::span<std::byte> indexData)
{
    WriteOwners(ticket.owners, indexData);
    WriteLittleEndian<uint32_t>(indexData, SERVICE_TITLE_ID_OFFSET, ticket.titleId);
    WriteLittleEndian<uint32_t>(indexData, SERVICE_TITLE_VERSION_OFFSET, ticket.titleVersion);
    WriteLittleEndian<uint32_t>(indexData, SERVICE_COUNT_OFFSET, ticket.serviceCount);
    kerberos::WriteServiceList(ticket.services, indexData.subspan(SERVICE_LIST_OFFSET).first<kerberos::SERVICE_LIST_BYTES>());
}

}  // namespace

CombinedKey MakeCombinedKey(const TicketOwners &owners)
{
    CombinedKey key;
    WriteOwners(owners, key);
    return key;
}

ServiceKey MakeServiceKey(const ServiceTicket &ticket)
{
    ServiceKey key;
    WriteServiceIndexKey(ticket, key);
    return key;
}

Result WriteCombinedTicket(const CombinedTicket &ticket, std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey,
                           std::span<std::byte, COMBINED_INDEX_BYTES> indexData, std::span<std::byte, COMBINED_RECORD_BYTES> record)
{
    std::array<std::byte, COMBINED_RECORD_BYTES> written{};
    Result result = WriteGrant(ticket.grant, ticket.serviceRealm, userKeys, hardDiskKey, written, COMBINED_GRANT_OFFSET, COMBINED_KEY_SHIFT);
    if (result != Result::SUCCESS)
        return result;
    std::copy(written.begin(), written.end(), record.begin());
    WriteOwners(ticket.owners, indexData);
    WriteLittleEndian<uint64_t>(indexData, COMBINED_START_OFFSET, ticket.grant.startTime);
    WriteLittleEndian<uint64_t>(indexData, COMBINED_END_OFFSET, ticket.grant.endTime);
    return Result::SUCCESS;
}

Result ParseCombinedTicket(std::span<const std::byte> indexData, std::span<const std::byte> record, std::span<const keys::AccountKey> userKeys,
                           const keys::ConsoleKey &hardDiskKey, CombinedTicket *ticket)
{
    *ticket = CombinedTicket{};
    if (indexData.size() != COMBINED_INDEX_BYTES || record.size() != COMBINED_RECORD_BYTES)
        return Result::WRONG_SIZE;
    CombinedTicket read;
    Result result = ParseGrant(record, COMBINED_GRANT_OFFSET, COMBINED_KEY_SHIFT, userKeys, hardDiskKey, &read.grant, &read.serviceRealm);
    if (result != Result::SUCCESS)
        return result;
    read.owners = ReadOwners(indexData);
    read.grant.startTime = ReadLittleEndian<uint64_t>(indexData, COMBINED_START_OFFSET);
    read.grant.endTime = ReadLittleEndian<uint64_t>(indexData, COMBINED_END_OFFSET);
    *ticket = read;
    return Result::SUCCESS;
}

// --- Service tickets

Result WriteServiceTicket(const ServiceTicket &ticket, std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey,
                          std::span<std::byte, SERVICE_INDEX_BYTES> indexData, std::span<std::byte, SERVICE_RECORD_BYTES> record)
{
    std::array<std::byte, SERVICE_RECORD_BYTES> written{};
    Result result = WriteGrant(ticket.grant, ticket.requestRealm, userKeys, hardDiskKey, written, SERVICE_GRANT_OFFSET, 0);
    if (result != Result::SUCCESS)
        return result;
    WriteField(written, RECORD_GATEWAY_OFFSET, ticket.gatewayAddress);
    WriteLittleEndian<uint32_t>(written, RECORD_BANDWIDTH_OFFSET, ticket.bandwidth);
    for (size_t index = 0; index < kerberos::MAX_USERS; index++) {
        WriteLittleEndian<uint32_t>(written, RECORD_USER_RESULTS_OFFSET + index * sizeof(uint32_t), ticket.userResults[index]);
        WriteLittleEndian<uint32_t>(written, RECORD_USER_FLAGS_OFFSET + index * sizeof(uint32_t), ticket.userFlags[index]);
    }
    bool compact = ticket.services.compact;
    for (size_t slot = 0; slot < CountSlots(compact); slot++) {
        WriteLittleEndian<uint32_t>(written, LocateResult(slot), ticket.serviceResults[slot]);
        WriteLittleEndian<uint16_t>(written, LocatePort(compact, slot), ticket.servicePorts[slot]);
    }
    std::copy(written.begin(), written.end(), record.begin());
    WriteServiceIndexKey(ticket, indexData);
    WriteLittleEndian<uint64_t>(indexData, SERVICE_START_OFFSET, ticket.grant.startTime);
    WriteLittleEndian<uint64_t>(indexData, SERVICE_END_OFFSET, ticket.grant.endTime);
    return Result::SUCCESS;
}

Result ParseServiceTicket(std::span<const std::byte> indexData, std::span<const std::byte> record, std::span<const keys::AccountKey> userKeys,
                          const keys::ConsoleKey &hardDiskKey, ServiceTicket *ticket)
{
    *ticket = ServiceTicket{};
    if (indexData.size() != SERVICE_INDEX_BYTES || record.size() != SERVICE_RECORD_BYTES)
        return Result::WRONG_SIZE;
    ServiceTicket read;
    read.owners = ReadOwners(indexData);
    read.titleId = ReadLittleEndian<uint32_t>(indexData, SERVICE_TITLE_ID_OFFSET);
    read.titleVersion = ReadLittleEndian<uint32_t>(indexData, SERVICE_TITLE_VERSION_OFFSET);
    read.serviceCount = ReadLittleEndian<uint32_t>(indexData, SERVICE_COUNT_OFFSET);
    if (!kerberos::ParseServiceList(indexData.subspan(SERVICE_LIST_OFFSET).first<kerberos::SERVICE_LIST_BYTES>(), read.serviceCount, &read.services))
        return Result::MALFORMED;
    Result result = ParseGrant(record, SERVICE_GRANT_OFFSET, 0, userKeys, hardDiskKey, &read.grant, &read.requestRealm);
    if (result != Result::SUCCESS)
        return result;
    read.grant.startTime = ReadLittleEndian<uint64_t>(indexData, SERVICE_START_OFFSET);
    read.grant.endTime = ReadLittleEndian<uint64_t>(indexData, SERVICE_END_OFFSET);
    ReadField(record, RECORD_GATEWAY_OFFSET, &read.gatewayAddress);
    read.bandwidth = ReadLittleEndian<uint32_t>(record, RECORD_BANDWIDTH_OFFSET);
    for (size_t index = 0; index < kerberos::MAX_USERS; index++) {
        read.userResults[index] = ReadLittleEndian<uint32_t>(record, RECORD_USER_RESULTS_OFFSET + index * sizeof(uint32_t));
        read.userFlags[index] = ReadLittleEndian<uint32_t>(record, RECORD_USER_FLAGS_OFFSET + index * sizeof(uint32_t));
    }
    bool compact = read.services.compact;
    for (size_t slot = 0; slot < CountSlots(compact); slot++) {
        read.serviceResults[slot] = ReadLittleEndian<uint32_t>(record, LocateResult(slot));
        read.servicePorts[slot] = ReadLittleEndian<uint16_t>(record, LocatePort(compact, slot));
    }
    *ticket = read;
    return Result::SUCCESS;
}

}  // namespace xodk::online::ticket_cache
