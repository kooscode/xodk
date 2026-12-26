// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The statistics service's client (src/online/statistics) on the build machine, against a simulated statistics
// service (simulated_statistics.h) behind the sign-in's simulated service: every message's bytes in both directions,
// the limits of a request, replies whose entries or stats are not the ones asked for, are cut short or are too many,
// the service's refusals and its delay between requests. Each check prints "online_statistics_host: PASS name" or
// "online_statistics_host: FAIL name" with what it got; the exit status is the number of failures.

#include "online/statistics/statistics.h"
#include "simulated_statistics.h"

constexpr char SUITE_NAME[] = "online_statistics_host";
#include "service_test.h"

namespace {

void Check(const std::string &name, statistics::Result got, statistics::Result wanted)
{
    Check(name, statistics::DescribeResult(got), statistics::DescribeResult(wanted));
}

void Check(const std::string &name, statistics::BuildResult got, statistics::BuildResult wanted)
{
    Check(name, statistics::DescribeBuildResult(got), statistics::DescribeBuildResult(wanted));
}

void Check(const std::string &name, logon::Result got, logon::Result wanted)
{
    Check(name, logon::DescribeResult(got), logon::DescribeResult(wanted));
}

using statistics::Stat;
using statistics::StatType;

constexpr uint16_t STAT_KILLS = 1;
constexpr uint16_t STAT_TIME = 2;
constexpr uint16_t STAT_ACCURACY = 3;
constexpr uint32_t BOARD = 7;

Stat MakeNone(uint16_t id)
{
    Stat stat;
    stat.id = id;
    return stat;
}

Stat MakeLong(uint16_t id, int32_t value)
{
    Stat stat;
    stat.id = id;
    stat.type = StatType::LONG;
    stat.integer = value;
    return stat;
}

Stat MakeLongLong(uint16_t id, int64_t value)
{
    Stat stat;
    stat.id = id;
    stat.type = StatType::LONG_LONG;
    stat.integer = value;
    return stat;
}

Stat MakeDouble(uint16_t id, double value)
{
    Stat stat;
    stat.id = id;
    stat.type = StatType::DOUBLE;
    stat.real = value;
    return stat;
}

Stat MakeString(uint16_t id, std::span<const std::byte> bytes)
{
    Stat stat;
    stat.id = id;
    stat.type = StatType::STRING;
    stat.string = bytes;
    return stat;
}

statistics::PageStart FromRank(uint32_t rank)
{
    statistics::PageStart start;
    start.firstRank = rank;
    return start;
}

statistics::PageStart AroundUser(uint64_t userId)
{
    statistics::PageStart start;
    start.aroundUser = true;
    start.userId = userId;
    return start;
}

// "Ace" as UTF-16.
const Bytes NICKNAME = {std::byte{'A'}, std::byte{0}, std::byte{'c'}, std::byte{0}, std::byte{'e'}, std::byte{0}};

std::string DescribeStat(const Stat &stat)
{
    std::string text = std::to_string(stat.id) + "=";
    switch (stat.type) {
    case StatType::NONE:
        return text + "none";
    case StatType::LONG:
        return text + "long " + std::to_string(stat.integer);
    case StatType::LONG_LONG:
        return text + "longlong " + std::to_string(stat.integer);
    case StatType::DOUBLE:
        return text + "double " + std::to_string(stat.real);
    case StatType::STRING:
        return text + "string " + Dump(stat.string);
    }
    return text + "?";
}

const char *DescribeStep(statistics::ReplyStep step)
{
    static constexpr const char *NAMES[] = {"item", "end", "truncated", "mismatched", "excessive"};
    return NAMES[static_cast<size_t>(step)];
}

// --- The requests' messages

void TestRequestMessages()
{
    std::array<Stat, 5> stats = {MakeLong(STAT_KILLS, -2), MakeLongLong(statistics::STAT_RATING, 0x0102030405060708), MakeDouble(STAT_ACCURACY, 0.5),
                                 MakeString(statistics::STAT_NICKNAME, NICKNAME), MakeNone(STAT_TIME)};
    std::array<Stat, 1> other = {MakeLong(STAT_KILLS, 9)};
    std::array<statistics::WriteEntry, 2> entries = {statistics::WriteEntry{0x0009000000000002, BOARD, stats},
                                                    statistics::WriteEntry{0x0009000012345678, 8, other}};
    std::array<std::byte, 512> buffer;
    size_t size = 0;
    Check("a write message is built", statistics::BuildWriteMessage(0x4D530064, entries, buffer, &size), statistics::BuildResult::SUCCESS);
    // Each entry: the title, the user, the board, the count, then the stats: id, type, value.
    Check("the write message", Dump(std::span(buffer).first(size)),
          std::string("6400534d" "0200000000000900" "07000000" "05000000") + "0100" "01" "feffffff" + "feff" "02" "0807060504030201" +
              "0300" "03" "000000000000e03f" + "fdff" "04" "06" "410063006500" + "0200" "00" +
              "6400534d" "7856341200000900" "08000000" "01000000" + "0100" "01" "09000000");

    std::array<uint16_t, 3> ids = {STAT_KILLS, statistics::STAT_RANK, statistics::STAT_NICKNAME};
    std::array<statistics::ReadEntry, 2> reads = {statistics::ReadEntry{0x0009000000000002, BOARD, ids},
                                                 statistics::ReadEntry{0x0009000012345678, BOARD, std::span(ids).first(1)}};
    Check("a read message is built", statistics::BuildReadMessage(0x4D530064, reads, buffer, &size), statistics::BuildResult::SUCCESS);
    Check("the read message", Dump(std::span(buffer).first(size)),
          std::string("6400534d" "0200000000000900" "07000000" "03000000") + "0100" "ffff" "fdff" + "6400534d" "7856341200000900" "07000000" "01000000" +
              "0100");

    Check("an enumeration from a rank is built",
          statistics::BuildEnumerateMessage(0x4D530064, BOARD, FromRank(11), 25, ids, buffer, &size), statistics::BuildResult::SUCCESS);
    Check("the enumeration from rank 11", Dump(std::span(buffer).first(size)),
          std::string("6400534d" "07000000") + "0b000000" "00000000" + "00" + "19000000" "03000000" + "0100" "ffff" "fdff");
    Check("an enumeration around a user is built",
          statistics::BuildEnumerateMessage(0x4D530064, BOARD, AroundUser(0x0009000012345678), 10, {}, buffer, &size),
          statistics::BuildResult::SUCCESS);
    Check("the enumeration around a user", Dump(std::span(buffer).first(size)),
          std::string("6400534d" "07000000") + "7856341200000900" + "01" + "0a000000" "00000000");

    std::array<std::byte, statistics::RESET_MESSAGE_BYTES> reset;
    statistics::BuildResetMessage(0x4D530064, 0x0009000000000002, 0, reset);
    Check("the reset message for every board", Dump(reset), "6400534d" "0200000000000900" "00000000");

    // The service's limits (20 entries, 64 stats) are the service's to refuse: the console sends what it is given.
    std::array<statistics::WriteEntry, 21> many;
    std::array<std::byte, 2048> large;
    Check("21 entries in a write are built", statistics::BuildWriteMessage(1, many, large, &size) == statistics::BuildResult::SUCCESS && size == 21 * 20);
    std::array<Stat, 65> manyStats;
    std::array<statistics::WriteEntry, 1> one = {statistics::WriteEntry{1, 1, manyStats}};
    Check("65 stats in an entry are built", statistics::BuildWriteMessage(1, one, large, &size) == statistics::BuildResult::SUCCESS &&
                                                size == 20 + 65 * 3);
    Bytes longName(256, std::byte{'a'});
    std::array<Stat, 1> named = {MakeString(statistics::STAT_NICKNAME, std::span(longName).first(255))};
    one[0].stats = named;
    Check("a nickname of 255 bytes", statistics::BuildWriteMessage(1, one, large, &size), statistics::BuildResult::SUCCESS);
    named[0] = MakeString(statistics::STAT_NICKNAME, longName);
    Check("a nickname whose length does not fit its byte", statistics::BuildWriteMessage(1, one, large, &size), statistics::BuildResult::INVALID_STAT);
    named[0] = MakeString(STAT_KILLS, NICKNAME);
    Check("a string that is not the nickname", statistics::BuildWriteMessage(1, one, large, &size), statistics::BuildResult::INVALID_STAT);
    named[0] = MakeLong(STAT_KILLS, 1);
    Check("a buffer one byte short", statistics::BuildWriteMessage(1, one, std::span(large).first(26), &size), statistics::BuildResult::BUFFER_TOO_SMALL);

    Bytes token(64, std::byte{0});
    Check("an attachment reply whose path length is 256", Hex(statistics::CheckAttachmentReply(token)), "0x00000000");
    WriteLittleEndian<uint16_t>(token, 0x1C, 256);
    Check("is taken", Hex(statistics::CheckAttachmentReply(token)), "0x00000000");
    WriteLittleEndian<uint16_t>(token, 0x1C, 257);
    Check("one with a path length of 257 is an invalid storage path", Hex(statistics::CheckAttachmentReply(token)), "0x8015C008");
    Check("a body too short to hold the length is not looked at", Hex(statistics::CheckAttachmentReply(std::span(token).first(0x1D))), "0x00000000");
    // A token of the first kind with a path of 4 bytes and a last block of 6: the count lies at 0x34 + 4 + 6.
    Bytes first(0x34 + 4 + 6 + 2, std::byte{0});
    WriteLittleEndian<uint16_t>(first, 0x00, 1);
    WriteLittleEndian<uint16_t>(first, 0x1C, 4);
    WriteLittleEndian<uint16_t>(first, 0x32 + 4, 6);
    WriteLittleEndian<uint16_t>(first, 0x34 + 4 + 6, 20);
    Check("a token of the first kind with 20 attachments", Hex(statistics::CheckAttachmentReply(first)), "0x00000000");
    WriteLittleEndian<uint16_t>(first, 0x34 + 4 + 6, 21);
    Check("with 21 it is an invalid token", Hex(statistics::CheckAttachmentReply(first)), "0x8015C005");
    WriteLittleEndian<uint16_t>(first, 0x1C, 400);
    Check("a path that pushes the token past 408 bytes is an invalid token too", Hex(statistics::CheckAttachmentReply(first)), "0x8015C005");
    // The second kind: the count lies at 0x28 + the path + the last block.
    Bytes second(0x28 + 2 + 2, std::byte{0});
    WriteLittleEndian<uint16_t>(second, 0x00, 2);
    WriteLittleEndian<uint16_t>(second, 0x1C, 2);
    WriteLittleEndian<uint16_t>(second, 0x28 + 2, 21);
    Check("a token of the second kind with 21 attachments", Hex(statistics::CheckAttachmentReply(second)), "0x8015C005");
    // Any other kind: the count is looked for at 408; the count is checked before the path.
    Bytes unknownKind(410, std::byte{0});
    WriteLittleEndian<uint16_t>(unknownKind, 0x00, 3);
    WriteLittleEndian<uint16_t>(unknownKind, 0x1C, 257);
    WriteLittleEndian<uint16_t>(unknownKind, 408, 21);
    Check("the count is checked before the path's length", Hex(statistics::CheckAttachmentReply(unknownKind)), "0x8015C005");
    WriteLittleEndian<uint16_t>(unknownKind, 408, 20);
    Check("and the path's length after it", Hex(statistics::CheckAttachmentReply(unknownKind)), "0x8015C008");

    std::array<uint16_t, 3> sized = {STAT_KILLS, statistics::STAT_NICKNAME, statistics::STAT_ATTACHMENT_PATH};
    std::array<statistics::ReadEntry, 2> sizedReads = {statistics::ReadEntry{1, 1, sized}, statistics::ReadEntry{2, 1, std::span(sized).first(1)}};
    Check("a read's reply buffer", statistics::GetReadReplyBytes(sizedReads), 256 + (12 + 11 + 68 + 773) + (12 + 11));
    Check("an enumeration's reply buffer", statistics::GetEnumerateReplyBytes(25, sized), 268 + 25 * (102 + 11 + 11 + 772));
}

// --- The replies

// Reads a read's reply to its end and lists it, ending in the step that ended it.
std::string ListRead(std::span<const std::byte> reply, std::span<const statistics::ReadEntry> entries)
{
    std::string list;
    statistics::ReadReplyReader reader(reply, entries);
    size_t index = 0;
    statistics::ReplyStep step = reader.NextEntry(&index);
    while (step == statistics::ReplyStep::ITEM) {
        list += "entry " + std::to_string(index) + ":";
        Stat stat;
        step = reader.NextStat(&stat);
        while (step == statistics::ReplyStep::ITEM) {
            list += " " + DescribeStat(stat);
            step = reader.NextStat(&stat);
        }
        list += "\n";
        if (step == statistics::ReplyStep::END)
            step = reader.NextEntry(&index);
    }
    return list + DescribeStep(step);
}

std::string ListBoard(std::span<const std::byte> reply, uint32_t pageSize, size_t statCount)
{
    statistics::EnumerateReplyReader reader(reply, pageSize, statCount);
    uint32_t boardSize = 0;
    uint32_t entryCount = 0;
    uint32_t statsPerEntry = 0;
    statistics::ReplyStep step = reader.ReadHead(&boardSize, &entryCount, &statsPerEntry);
    if (step != statistics::ReplyStep::ITEM)
        return DescribeStep(step);
    std::string list = "board of " + std::to_string(boardSize) + ", " + std::to_string(entryCount) + " entries, " + std::to_string(statsPerEntry) + " stats\n";
    statistics::BoardEntry entry;
    step = reader.NextEntry(&entry);
    while (step == statistics::ReplyStep::ITEM) {
        list += "rank " + std::to_string(entry.rank) + " " + Text(entry.name) + " rating " + std::to_string(entry.rating) + " nickname " +
                Dump(entry.nickname) + ":";
        Stat stat;
        step = reader.NextStat(&stat);
        while (step == statistics::ReplyStep::ITEM) {
            list += " " + DescribeStat(stat);
            step = reader.NextStat(&stat);
        }
        list += "\n";
        if (step == statistics::ReplyStep::END)
            step = reader.NextEntry(&entry);
    }
    return list + DescribeStep(step);
}

Bytes Join(std::initializer_list<Bytes> parts)
{
    Bytes all;
    for (const Bytes &part : parts)
        all.insert(all.end(), part.begin(), part.end());
    return all;
}

Bytes Hexadecimal(std::string_view digits)
{
    Bytes bytes;
    for (size_t index = 0; index + 1 < digits.size(); index += 2)
        bytes.push_back(static_cast<std::byte>(std::stoi(std::string(digits.substr(index, 2)), nullptr, 16)));
    return bytes;
}

void TestReplies()
{
    std::array<uint16_t, 4> ids = {STAT_KILLS, statistics::STAT_NICKNAME, STAT_ACCURACY, statistics::STAT_ATTACHMENT_PATH};
    std::array<statistics::ReadEntry, 2> entries = {statistics::ReadEntry{0x0009000000000002, BOARD, ids},
                                                   statistics::ReadEntry{0x0009000012345678, BOARD, std::span(ids).first(1)}};
    Bytes firstHead = Hexadecimal("020000000000090007000000");
    Bytes secondHead = Hexadecimal("785634120000090007000000");
    Bytes kills = Hexadecimal("010001" "2a000000");
    Bytes nickname = Hexadecimal("fdff04" "06" "410063006500");
    Bytes accuracy = Hexadecimal("030003" "000000000000e03f");
    Bytes path = Hexadecimal("fbff04" "0300" "612f62");
    Bytes none = Hexadecimal("010000");
    std::string firstLine = "entry 0: 1=long 42 65533=string 410063006500 3=double 0.500000 65531=string 612f62\n";
    Bytes reply = Join({firstHead, kills, nickname, accuracy, path, secondHead, none});
    Check("a read's reply with every type of value", ListRead(reply, entries), firstLine + "entry 1: 1=none\nend");
    Check("the stats in another order", ListRead(Join({firstHead, path, accuracy, nickname, kills, secondHead, none}), entries),
          "entry 0: 65531=string 612f62 3=double 0.500000 65533=string 410063006500 1=long 42\nentry 1: 1=none\nend");
    Check("a negative long and a long long", ListRead(Join({secondHead, Hexadecimal("010001" "feffffff")}), std::span(entries).subspan(1)),
          "entry 0: 1=long -2\nend");
    Check("a reply for no entries", ListRead({}, {}), "end");

    Check("an entry of another user", ListRead(Join({secondHead, kills}), entries), "mismatched");
    Bytes otherBoard = firstHead;
    otherBoard[8] = std::byte{9};
    Check("an entry of another board", ListRead(Join({otherBoard, kills, nickname, accuracy, path}), entries), "mismatched");
    Check("a stat that was not asked for", ListRead(Join({secondHead, accuracy}), std::span(entries).subspan(1)), "entry 0:\nmismatched");
    Check("a type that does not exist", ListRead(Join({secondHead, Hexadecimal("010005" "00000000")}), std::span(entries).subspan(1)),
          "entry 0:\nmismatched");
    Check("a string that is neither the nickname nor the path", ListRead(Join({secondHead, Hexadecimal("010004" "0141")}), std::span(entries).subspan(1)),
          "entry 0:\nmismatched");
    Check("an empty reply for one entry", ListRead({}, std::span(entries).subspan(1)), "truncated");
    Check("an entry's head cut short", ListRead(std::span(secondHead).first(11), std::span(entries).subspan(1)), "truncated");
    Check("an entry without its stat", ListRead(secondHead, std::span(entries).subspan(1)), "entry 0:\ntruncated");
    Check("a value cut short", ListRead(Join({secondHead, Hexadecimal("010001" "2a0000")}), std::span(entries).subspan(1)), "entry 0:\ntruncated");
    Check("a string cut short", ListRead(Join({firstHead, kills, Hexadecimal("fdff04" "06" "4100")}), entries), "entry 0: 1=long 42\ntruncated");
    Check("the second entry missing", ListRead(Join({firstHead, kills, nickname, accuracy, path}), entries), firstLine + "truncated");
    Check("bytes after the last entry are not read", ListRead(Join({secondHead, none, Hexadecimal("ffffff")}), std::span(entries).subspan(1)),
          "entry 0: 1=none\nend");

    // An enumeration: the head, then each entry with its name, its nickname and its stats.
    Bytes head = Hexadecimal("e8030000" "02000000" "02000000");
    Bytes firstEntry = Join({Hexadecimal("0200000000000900" "01000000" "dc05000000000000" "0a" "06"), ToBytes("Player One"), NICKNAME, kills,
                             Hexadecimal("ffff01" "01000000")});
    Bytes secondEntry = Join({Hexadecimal("7856341200000900" "02000000" "e803000000000000" "06" "00"), ToBytes("Second"), none,
                              Hexadecimal("ffff01" "02000000")});
    std::string boardLines = "board of 1000, 2 entries, 2 stats\nrank 1 Player One rating 1500 nickname 410063006500: 1=long 42 65535=long 1\n"
                             "rank 2 Second rating 1000 nickname : 1=none 65535=long 2\n";
    Bytes board = Join({head, firstEntry, secondEntry});
    Check("an enumeration's reply", ListBoard(board, 10, 2), boardLines + "end");
    Check("an empty page", ListBoard(Hexadecimal("e8030000" "00000000" "02000000"), 10, 2), "board of 1000, 0 entries, 2 stats\nend");
    Check("more entries than the page asked for", ListBoard(board, 1, 2), "excessive");
    Check("more stats an entry than were asked for", ListBoard(board, 10, 1), "excessive");
    Check("a head cut short", ListBoard(std::span(board).first(11), 10, 2), "truncated");
    Check("an entry cut short inside its stats", ListBoard(std::span(board).first(board.size() - 1), 10, 2).ends_with("truncated"));
    Check("an entry cut short inside its name", ListBoard(std::span(board).first(12 + 0x16 + 3), 10, 2), "board of 1000, 2 entries, 2 stats\nexcessive");
    Check("an entry cut short inside its fixed part", ListBoard(std::span(board).first(12 + 0x15), 10, 2), "board of 1000, 2 entries, 2 stats\nexcessive");
    Bytes longNickname = board;
    longNickname[12 + 0x15] = std::byte{64};
    Check("a nickname of 64 bytes in an entry", ListBoard(longNickname, 10, 2), "board of 1000, 2 entries, 2 stats\nexcessive");
    Bytes longName = board;
    longName[12 + 0x14] = std::byte{16};
    Check("a user's name of 16 bytes", ListBoard(longName, 10, 2), "board of 1000, 2 entries, 2 stats\nexcessive");
    Bytes team = Join({Hexadecimal("e8030000" "01000000" "00000000"), Hexadecimal("01000000000000fe" "01000000" "0000000000000000" "10" "00"),
                       ToBytes("Sixteen Letters!")});
    Check("a team's name may be longer", ListBoard(team, 10, 2),
          "board of 1000, 1 entries, 0 stats\nrank 1 Sixteen Letters! rating 0 nickname :\nend");
}

// --- The client over a sign-in

struct StatisticsRun {
    StatisticsRun() : logon(console.world.GetInterfaces()), transport(&logon, &console.world.environment), client(&logon, &transport, requestBuffer)
    {
        console.wanted = {logon::SERVICE_STATISTICS};
        console.server.answer = [this](const simulated::SeenCall &request) {
            return service.Answer(request);
        };
        service.names[console.first.userId] = "Player One";
        service.names[console.second.userId] = "Second";
    }

    void Step()
    {
        console.StepFrame(logon, &transport, [this](Milliseconds now) {
            static_cast<void>(client.Update(now));
        });
    }

    Milliseconds Finish()
    {
        Milliseconds start = console.world.now;
        for (int frame = 0; frame < 400 && client.GetResult() == statistics::Result::RUNNING; frame++)
            Step();
        return console.world.now - start;
    }

    // Writes both users' ratings and one stat each.
    [[nodiscard]] statistics::Result WriteBoth()
    {
        std::array<Stat, 3> firstStats = {MakeLongLong(statistics::STAT_RATING, 1500), MakeLong(STAT_KILLS, 42),
                                          MakeString(statistics::STAT_NICKNAME, NICKNAME)};
        std::array<Stat, 2> secondStats = {MakeLongLong(statistics::STAT_RATING, 1000), MakeDouble(STAT_ACCURACY, 0.25)};
        std::array<statistics::WriteEntry, 2> entries = {statistics::WriteEntry{console.first.userId, BOARD, firstStats},
                                                        statistics::WriteEntry{console.second.userId, BOARD, secondStats}};
        if (client.StartWrite(entries, console.world.now) == statistics::Result::RUNNING)
            static_cast<void>(Finish());
        return client.GetResult();
    }

    SignedInConsole console;
    simulated::StatisticsService service;
    std::array<std::byte, 2048> requestBuffer{};
    logon::Logon logon;
    services::ServiceTransport transport;
    statistics::Statistics client;
};

// Stats written, read back, shown on the board and reset.
void TestBoardLife()
{
    StatisticsRun run;
    World &world = run.console.world;
    Check("before the sign-in no request starts", run.client.StartReset(1, 0, world.now), statistics::Result::NOT_SIGNED_IN);
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("with the statistics service behind its gateway", run.logon.GetService(logon::SERVICE_STATISTICS).reachable);
    Check("a write is done", run.WriteBoth(), statistics::Result::DONE);
    Check("with code 0", Hex(run.client.GetCode()), "0x00000000");
    const simulated::SeenCall written = run.console.server.requests[0];
    Check("the write's request line and service", written.requestLine + "|" + written.headers[0] + "|" + written.headers[1] + "|" +
                                                      std::to_string(written.port),
          "POST /xstats/xstatsset.ashx HTTP/1.0|User-Agent: 7/1.00.5849|Content-type: xon/7|3007");
    Check("the write's first entry names the title, the user and the board", Dump(std::span(written.body).first(20)),
          "6400534d" "0200000000000900" "07000000" "03000000");

    std::array<uint16_t, 3> ids = {STAT_KILLS, statistics::STAT_RATING, STAT_TIME};
    std::array<statistics::ReadEntry, 2> reads = {statistics::ReadEntry{run.console.second.userId, BOARD, ids},
                                                 statistics::ReadEntry{run.console.first.userId, BOARD, ids}};
    Bytes reply(statistics::GetReadReplyBytes(reads));
    Check("a read starts", run.client.StartRead(reads, reply, world.now), statistics::Result::RUNNING);
    Check("a second request while it runs is refused", run.client.StartReset(1, 0, world.now), statistics::Result::BUSY);
    static_cast<void>(run.Finish());
    Check("the read is done", run.client.GetResult(), statistics::Result::DONE);
    Check("the read went to its path", run.service.seen[1].path, "/xstats/xstatsget.ashx");
    statistics::ReadReplyReader results = run.client.GetReadResults();
    std::string list;
    size_t index = 0;
    Stat stat;
    while (results.NextEntry(&index) == statistics::ReplyStep::ITEM) {
        list += "entry " + std::to_string(index) + ":";
        while (results.NextStat(&stat) == statistics::ReplyStep::ITEM)
            list += " " + DescribeStat(stat);
        list += "\n";
    }
    Check("each entry's stats, a stat the entry lacks as none", list,
          "entry 0: 1=none 65534=longlong 1000 2=none\nentry 1: 1=long 42 65534=longlong 1500 2=none\n");

    run.service.reverseStats = true;
    Check("a read whose stats come in another order", run.client.StartRead(reads, reply, world.now) == statistics::Result::RUNNING &&
                                                          run.Finish().count() > 0 && run.client.GetResult() == statistics::Result::DONE);
    run.service.reverseStats = false;

    std::array<uint16_t, 2> boardIds = {STAT_KILLS, statistics::STAT_NICKNAME};
    Bytes boardReply(statistics::GetEnumerateReplyBytes(10, boardIds));
    Check("an enumeration starts", run.client.StartEnumerate(BOARD, FromRank(1), 10, boardIds, boardReply, world.now), statistics::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("the enumeration is done", run.client.GetResult(), statistics::Result::DONE);
    Check("its request", Dump(run.service.seen[3].body), std::string("6400534d" "07000000") + "01000000" "00000000" "00" "0a000000" "02000000" "0100" "fdff");
    Check("the board in rank order", ListBoard(run.client.GetCall().GetReplyBody(), 10, 2),
          "board of 2, 2 entries, 2 stats\nrank 1 Player One rating 1500 nickname 410063006500: 1=long 42 65533=string 410063006500\n"
          "rank 2 Second rating 1000 nickname : 1=none 65533=none\nend");
    statistics::EnumerateReplyReader board = run.client.GetEnumerateResults();
    uint32_t boardSize = 0;
    uint32_t entryCount = 0;
    uint32_t statsPerEntry = 0;
    Check("the client hands the reply out for reading", board.ReadHead(&boardSize, &entryCount, &statsPerEntry) == statistics::ReplyStep::ITEM &&
                                                            boardSize == 2 && entryCount == 2 && statsPerEntry == 2);
    Check("an enumeration around a user", run.client.StartEnumerate(BOARD, AroundUser(run.console.second.userId), 1, boardIds,
                                                                    boardReply, world.now) == statistics::Result::RUNNING &&
                                              run.Finish().count() > 0 && run.client.GetResult() == statistics::Result::DONE);
    Check("starts at that user's entry", ListBoard(run.client.GetCall().GetReplyBody(), 1, 2),
          "board of 2, 1 entries, 2 stats\nrank 2 Second rating 1000 nickname : 1=none 65533=none\nend");

    Check("a reset starts", run.client.StartReset(run.console.first.userId, BOARD, world.now), statistics::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("the reset is done", run.client.GetResult(), statistics::Result::DONE);
    Check("its 16 bytes: the title, the user, the board", Dump(run.service.seen.back().body), "6400534d" "0200000000000900" "07000000");
    Check("the service has one entry left", run.service.entries.size(), 1);
    Check("the gateway refused no packet", world.gateway.refusedPackets, 0);
    Check("the sign-in is still established", run.logon.GetResult(), logon::Result::ESTABLISHED);
}

void TestFailures()
{
    {
        StatisticsRun run;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        std::array<Stat, 64> wide;
        wide.fill(MakeLongLong(STAT_TIME, 1));
        std::array<statistics::WriteEntry, 20> large;
        large.fill(statistics::WriteEntry{1, 1, wide});
        Check("a write larger than the request buffer", run.client.StartWrite(large, run.console.world.now), statistics::Result::REQUEST_TOO_LARGE);
        Check("nothing was sent", run.console.server.segments.empty());
    }
    {
        StatisticsRun run;
        run.service.status = 500;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a reply with status 500", run.WriteBoth(), statistics::Result::SERVICE_FAILED);
        Check("is a server error", Hex(run.client.GetCode()), "0x8015000A");
    }
    {
        StatisticsRun run;
        run.service.extraHeaders = {"X-Err: 80159002"};
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a failure the service names", run.WriteBoth(), statistics::Result::SERVICE_FAILED);
        Check("is the request's code", Hex(run.client.GetCode()), "0x80159002");
    }
    {
        StatisticsRun run;
        run.service.extraHeaders = {"X-Err: 159203"};
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a write that may be followed by an attachment", run.WriteBoth(), statistics::Result::DONE);
        Check("has the code that says so", Hex(run.client.GetCode()), "0x00159203");
        // With that code every reply is first read as an attachment reply.
        run.service.alterBody = [](Bytes *body) {
            body->assign(64, std::byte{0xFF});
        };
        Check("a reset answered with that code and a body whose path length is out of bounds",
              run.client.StartReset(1, 0, run.console.world.now) == statistics::Result::RUNNING && run.Finish().count() > 0 &&
                  run.client.GetResult() == statistics::Result::REPLY_REFUSED);
        Check("is an invalid storage path", Hex(run.client.GetCode()), "0x8015C008");
        run.service.alterBody = [](Bytes *body) {
            body->assign(410, std::byte{0});
        };
        Check("a reset answered with that code and 410 zero bytes, more than its buffer, is done",
              run.client.StartReset(1, 0, run.console.world.now) == statistics::Result::RUNNING && run.Finish().count() > 0 &&
                  run.client.GetResult() == statistics::Result::DONE && run.client.GetCall().IsReplyCut());
    }
    {
        StatisticsRun run;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("stats are written", run.WriteBoth(), statistics::Result::DONE);
        std::array<uint16_t, 1> ids = {STAT_KILLS};
        std::array<statistics::ReadEntry, 1> reads = {statistics::ReadEntry{run.console.first.userId, BOARD, ids}};
        Bytes reply(statistics::GetReadReplyBytes(reads));
        run.service.alterBody = [](Bytes *body) {
            (*body)[0] ^= std::byte{1};
        };
        Check("a read answered for another user", run.client.StartRead(reads, reply, run.console.world.now) == statistics::Result::RUNNING &&
                                                      run.Finish().count() > 0 && run.client.GetResult() == statistics::Result::REPLY_REFUSED);
        Check("is an internal error", Hex(run.client.GetCode()), "0x80150007");
        statistics::ReadReplyReader results = run.client.GetReadResults();
        size_t index = 0;
        Check("and has no results to read", results.NextEntry(&index) == statistics::ReplyStep::END);
        run.service.alterBody = [](Bytes *body) {
            body->resize(body->size() - 1);
        };
        Check("a read's reply cut short", run.client.StartRead(reads, reply, run.console.world.now) == statistics::Result::RUNNING &&
                                              run.Finish().count() > 0 && run.client.GetResult() == statistics::Result::REPLY_REFUSED);
        Check("is a server error", Hex(run.client.GetCode()), "0x8015000A");
        run.service.alterBody = [](Bytes *body) {
            WriteLittleEndian<uint32_t>(*body, 4, 11);
        };
        Bytes boardReply(statistics::GetEnumerateReplyBytes(10, ids));
        Check("an enumeration answered with more entries than its page",
              run.client.StartEnumerate(BOARD, FromRank(1), 10, ids, boardReply, run.console.world.now) == statistics::Result::RUNNING &&
                  run.Finish().count() > 0 && run.client.GetResult() == statistics::Result::REPLY_REFUSED);
        Check("is a plain failure", Hex(run.client.GetCode()), "0x80004005");
        run.service.alterBody = nullptr;
        Bytes small(20);
        Check("an enumeration whose reply is longer than its buffer is cut and refused when it is read",
              run.client.StartEnumerate(BOARD, FromRank(1), 10, ids, small, run.console.world.now) == statistics::Result::RUNNING &&
                  run.Finish().count() > 0 && run.client.GetResult() == statistics::Result::REPLY_REFUSED && run.client.GetCode() == 0x80004005);
    }
    {
        StatisticsRun run;
        run.console.server.answer = nullptr;
        run.console.server.closeAfterReply = false;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a reset starts", run.client.StartReset(1, 0, run.console.world.now), statistics::Result::RUNNING);
        Milliseconds elapsed = run.Finish();
        Check("a service that does not reply fails the request", run.client.GetResult(), statistics::Result::REQUEST_FAILED);
        Check("after 30 s with the time-out's code", std::to_string(elapsed.count()) + " " + Hex(run.client.GetCode()), "30100 0x800705B4");
    }
    {
        StatisticsRun run;
        run.console.wanted.clear();
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a sign-in that did not ask for statistics", run.WriteBoth(), statistics::Result::SERVICE_UNAVAILABLE);
    }
}

// The service's delay: a new request of a kind waits for it, and drops a request of the kind that still waits.
void TestDelay()
{
    StatisticsRun run;
    run.service.extraHeaders = {"X-Delay: 2000"};
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("a write is done", run.WriteBoth(), statistics::Result::DONE);
    size_t requests = run.console.server.requests.size();
    std::array<Stat, 1> stats = {MakeLong(STAT_KILLS, 1)};
    std::array<statistics::WriteEntry, 1> entry = {statistics::WriteEntry{run.console.first.userId, BOARD, stats}};
    Check("a second write starts", run.client.StartWrite(entry, run.console.world.now), statistics::Result::RUNNING);
    for (int frame = 0; frame < 5; frame++)
        run.Step();
    Check("inside the delay it is not sent", run.console.server.requests.size(), requests);
    stats[0] = MakeLong(STAT_KILLS, 2);
    Check("a third write while the second waits takes its place", run.client.StartWrite(entry, run.console.world.now), statistics::Result::RUNNING);
    Check("a read while a write waits is refused", run.client.StartRead({}, {}, run.console.world.now), statistics::Result::BUSY);
    static_cast<void>(run.Finish());
    Check("one write went out after the delay", run.client.GetResult() == statistics::Result::DONE && run.console.server.requests.size() == requests + 1);
    Check("and it was the third", Dump(std::span(run.console.server.requests.back().body).last(4)), "02000000");
    run.service.extraHeaders = {"X-Delay: 60000", "X-DelayFlags: 22"};
    Check("a reset is answered with the fail flag", run.client.StartReset(1, 0, run.console.world.now) == statistics::Result::RUNNING &&
                                                        run.Finish().count() > 0 && run.client.GetResult() == statistics::Result::DONE);
    Check("the next reset inside the delay fails", run.client.StartReset(1, 0, run.console.world.now), statistics::Result::THROTTLED);
    Check("with the throttle's code", Hex(run.client.GetCode()), "0x80150011");
}

// A write built an entry at a time sends the bytes of the same write built at once, and is refused as that one is.
void TestBuiltWrite()
{
    StatisticsRun run;
    std::array<Stat, 2> firstStats = {MakeLongLong(statistics::STAT_RATING, 1500), MakeLong(STAT_KILLS, 42)};
    std::array<Stat, 1> secondStats = {MakeDouble(STAT_ACCURACY, 0.25)};
    std::array<statistics::WriteEntry, 2> entries = {statistics::WriteEntry{run.console.first.userId, BOARD, firstStats},
                                                    statistics::WriteEntry{run.console.second.userId, BOARD, secondStats}};
    Check("before the sign-in no write can be built", run.client.BeginWrite(), statistics::Result::NOT_SIGNED_IN);
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("a write at once starts", run.client.StartWrite(entries, run.console.world.now), statistics::Result::RUNNING);
    static_cast<void>(run.Finish());
    Bytes atOnce = run.console.server.requests.back().body;
    Check("a write can be built", run.client.BeginWrite(), statistics::Result::IDLE);
    Check("its first entry is taken", run.client.AddWriteEntry(entries[0]), statistics::Result::IDLE);
    Check("and its second", run.client.AddWriteEntry(entries[1]), statistics::Result::IDLE);
    Check("it starts", run.client.SendWrite(run.console.world.now), statistics::Result::RUNNING);
    Check("while it runs no other one can be built", run.client.BeginWrite(), statistics::Result::BUSY);
    static_cast<void>(run.Finish());
    Check("and is done", run.client.GetResult(), statistics::Result::DONE);
    Check("with the bytes of the write at once", Dump(run.console.server.requests.back().body), Dump(atOnce));
    std::array<Stat, 64> manyStats;
    manyStats.fill(MakeLongLong(STAT_KILLS, 1));
    statistics::WriteEntry large{run.console.first.userId, BOARD, manyStats};
    Check("a second write can be built", run.client.BeginWrite(), statistics::Result::IDLE);
    Check("entries fit while the request buffer has room", run.client.AddWriteEntry(large) == statistics::Result::IDLE &&
                                                               run.client.AddWriteEntry(large) == statistics::Result::IDLE);
    Check("the entry that does not fit is refused", run.client.AddWriteEntry(large), statistics::Result::REQUEST_TOO_LARGE);
    Check("which is the write's result", run.client.GetResult(), statistics::Result::REQUEST_TOO_LARGE);
    Stat invalid = MakeString(STAT_KILLS, NICKNAME);
    statistics::WriteEntry refused{run.console.first.userId, BOARD, std::span(&invalid, 1)};
    Check("a stat that cannot travel is refused", run.client.BeginWrite() == statistics::Result::IDLE &&
                                                      run.client.AddWriteEntry(refused) == statistics::Result::INVALID_REQUEST);
}

void TestSteadyFrames()
{
    StatisticsRun run;
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("a write is done", run.WriteBoth(), statistics::Result::DONE);
    for (int frame = 0; frame < 5; frame++)
        run.Step();
    size_t allocations = 0;
    for (int frame = 0; frame < 20; frame++) {
        size_t before = allocationCount;
        run.transport.Update(run.console.world.now);
        static_cast<void>(run.logon.Update(run.console.world.now));
        static_cast<void>(run.client.Update(run.console.world.now));
        allocations += allocationCount - before;
        run.console.world.Advance(FRAME);
    }
    Check("twenty frames after a request make no heap allocation", allocations, 0);
    Check("the counter counts", allocationCount > 0);
}

}  // namespace

int main()
{
    TestRequestMessages();
    TestReplies();
    TestBoardLife();
    TestFailures();
    TestDelay();
    TestBuiltWrite();
    TestSteadyFrames();
    std::printf("online_statistics_host: done, %d passed, %d failed\n", checks - failures, failures);
    return failures;
}
