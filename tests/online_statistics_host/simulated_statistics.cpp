// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The simulated statistics service (simulated_statistics.h).

#include "simulated_statistics.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace simulated {

namespace {

using namespace xodk::online::statistics;

template <typename Value>
void AppendLittleEndian(Bytes *bytes, Value value)
{
    size_t offset = bytes->size();
    bytes->resize(offset + sizeof(Value));
    WriteLittleEndian<Value>(*bytes, offset, value);
}

void Append(Bytes *bytes, const Bytes &more)
{
    bytes->insert(bytes->end(), more.begin(), more.end());
}

// The bytes a stat's value takes in a request, from its type and, for a string, its length byte.
size_t GetValueBytes(std::span<const std::byte> value, uint8_t type)
{
    switch (type) {
    case 1:
        return 4;
    case 2:
    case 3:
        return 8;
    case 4:
        return value.empty() ? 0 : 1 + std::to_integer<size_t>(value[0]);
    default:
        return 0;
    }
}

int64_t GetRating(const StoredEntry &entry)
{
    auto rating = entry.stats.find(STAT_RATING);
    return rating != entry.stats.end() && rating->second.value.size() == 8 ? static_cast<int64_t>(ReadLittleEndian<uint64_t>(rating->second.value, 0)) : 0;
}

}  // namespace

Bytes StatisticsService::MakeStat(uint16_t id, uint8_t type, const Bytes &value)
{
    Bytes stat;
    AppendLittleEndian<uint16_t>(&stat, id);
    stat.push_back(static_cast<std::byte>(type));
    Append(&stat, value);
    return stat;
}

Bytes StatisticsService::Answer(const SeenCall &request)
{
    SeenStatisticsRequest record;
    record.path = request.requestLine.substr(5, request.requestLine.find(' ', 5) - 5);
    record.body = request.body;
    seen.push_back(record);
    std::span<const std::byte> body = request.body;
    Bytes reply;
    if (record.path == WRITE_PATH) {
        size_t position = 0;
        while (position + 20 <= body.size()) {
            uint32_t titleId = ReadLittleEndian<uint32_t>(body, position);
            uint64_t userId = ReadLittleEndian<uint64_t>(body, position + 4);
            uint32_t board = ReadLittleEndian<uint32_t>(body, position + 12);
            uint32_t count = ReadLittleEndian<uint32_t>(body, position + 16);
            position += 20;
            StoredEntry &entry = entries[{titleId, board, userId}];
            entry.name = names[userId];
            for (uint32_t index = 0; index < count && position + 3 <= body.size(); index++) {
                uint16_t id = ReadLittleEndian<uint16_t>(body, position);
                uint8_t type = std::to_integer<uint8_t>(body[position + 2]);
                size_t valueBytes = GetValueBytes(body.subspan(position + 3), type);
                entry.stats[id] = StoredStat{type, Bytes(body.begin() + static_cast<ptrdiff_t>(position + 3),
                                                         body.begin() + static_cast<ptrdiff_t>(position + 3 + valueBytes))};
                position += 3 + valueBytes;
            }
        }
    } else if (record.path == READ_PATH) {
        size_t position = 0;
        while (position + 20 <= body.size()) {
            uint32_t titleId = ReadLittleEndian<uint32_t>(body, position);
            uint64_t userId = ReadLittleEndian<uint64_t>(body, position + 4);
            uint32_t board = ReadLittleEndian<uint32_t>(body, position + 12);
            uint32_t count = ReadLittleEndian<uint32_t>(body, position + 16);
            position += 20;
            AppendLittleEndian<uint64_t>(&reply, userId);
            AppendLittleEndian<uint32_t>(&reply, board);
            auto entry = entries.find({titleId, board, userId});
            std::vector<Bytes> stats;
            for (uint32_t index = 0; index < count && position + 2 <= body.size(); index++) {
                uint16_t id = ReadLittleEndian<uint16_t>(body, position);
                position += 2;
                bool known = entry != entries.end() && entry->second.stats.count(id) != 0;
                stats.push_back(known ? MakeStat(id, entry->second.stats[id].type, entry->second.stats[id].value) : MakeStat(id, 0, {}));
            }
            if (reverseStats)
                std::reverse(stats.begin(), stats.end());
            for (const Bytes &stat : stats)
                Append(&reply, stat);
        }
    } else if (record.path == ENUMERATE_PATH && body.size() >= 0x19) {
        uint32_t titleId = ReadLittleEndian<uint32_t>(body, 0);
        uint32_t board = ReadLittleEndian<uint32_t>(body, 4);
        bool aroundUser = body[0x10] != std::byte{0};
        uint32_t pageSize = ReadLittleEndian<uint32_t>(body, 0x11);
        uint32_t statCount = ReadLittleEndian<uint32_t>(body, 0x15);
        std::vector<std::pair<uint64_t, const StoredEntry *>> ranked;
        for (const auto &[key, entry] : entries) {
            if (std::get<0>(key) == titleId && std::get<1>(key) == board)
                ranked.push_back({std::get<2>(key), &entry});
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto &first, const auto &second) {
            return GetRating(*first.second) > GetRating(*second.second);
        });
        size_t first = 0;
        if (aroundUser) {
            uint64_t userId = ReadLittleEndian<uint64_t>(body, 8);
            while (first < ranked.size() && ranked[first].first != userId)
                first++;
        } else {
            first = ReadLittleEndian<uint32_t>(body, 8) > 0 ? ReadLittleEndian<uint32_t>(body, 8) - 1 : 0;
        }
        size_t shown = first < ranked.size() ? std::min<size_t>(pageSize, ranked.size() - first) : 0;
        AppendLittleEndian<uint32_t>(&reply, static_cast<uint32_t>(ranked.size()));
        AppendLittleEndian<uint32_t>(&reply, static_cast<uint32_t>(shown));
        AppendLittleEndian<uint32_t>(&reply, statCount);
        for (size_t index = first; index < first + shown; index++) {
            const StoredEntry &entry = *ranked[index].second;
            auto nickname = entry.stats.find(STAT_NICKNAME);
            Bytes nicknameBytes;
            if (nickname != entry.stats.end() && !nickname->second.value.empty())
                nicknameBytes.assign(nickname->second.value.begin() + 1, nickname->second.value.end());
            AppendLittleEndian<uint64_t>(&reply, ranked[index].first);
            AppendLittleEndian<uint32_t>(&reply, static_cast<uint32_t>(index + 1));
            AppendLittleEndian<uint64_t>(&reply, static_cast<uint64_t>(GetRating(entry)));
            reply.push_back(static_cast<std::byte>(entry.name.size()));
            reply.push_back(static_cast<std::byte>(nicknameBytes.size()));
            for (char character : entry.name)
                reply.push_back(static_cast<std::byte>(character));
            Append(&reply, nicknameBytes);
            for (uint32_t stat = 0; stat < statCount && 0x19 + 2 * (stat + 1) <= body.size(); stat++) {
                uint16_t id = ReadLittleEndian<uint16_t>(body, 0x19 + 2 * stat);
                auto known = entry.stats.find(id);
                Append(&reply, known != entry.stats.end() ? MakeStat(id, known->second.type, known->second.value) : MakeStat(id, 0, {}));
            }
        }
    } else if (record.path == RESET_PATH && body.size() >= 16) {
        uint32_t titleId = ReadLittleEndian<uint32_t>(body, 0);
        uint64_t userId = ReadLittleEndian<uint64_t>(body, 4);
        uint32_t board = ReadLittleEndian<uint32_t>(body, 12);
        std::erase_if(entries, [&](const auto &item) {
            return std::get<0>(item.first) == titleId && std::get<2>(item.first) == userId && (board == 0 || std::get<1>(item.first) == board);
        });
    }
    if (alterBody)
        alterBody(&reply);
    return MakeReply(status, reply, extraHeaders);
}

}  // namespace simulated
