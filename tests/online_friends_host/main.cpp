// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// One user's friends list kept current (src/online/presence/friends.h) on the build machine, against the simulated
// presence service (tests/online_presence_host/simulated_presence.h) behind the sign-in's simulated service: every
// message's bytes, a dequeue's reply with the items of every queue and each way it can be malformed, what each item
// does to the list, the order the queues are emptied in, the wait after a failed dequeue, and the user's own changes
// with their local checks. Each check prints "online_friends_host: PASS name" or "online_friends_host: FAIL name"
// with what it got; the exit status is the number of failures.

#include "online/presence/friends.h"
#include "online/presence/list_cache.h"
#include "simulated_presence.h"

constexpr char SUITE_NAME[] = "online_friends_host";
#include "service_test.h"

namespace {

void Check(const std::string &name, presence::ChangeResult got, presence::ChangeResult wanted)
{
    Check(name, presence::DescribeChangeResult(got), presence::DescribeChangeResult(wanted));
}

void Check(const std::string &name, logon::Result got, logon::Result wanted)
{
    Check(name, logon::DescribeResult(got), logon::DescribeResult(wanted));
}

constexpr uint64_t ALPHA = 0x0009000000000101;
constexpr uint64_t BETA = 0x0009000000000102;
constexpr uint64_t GAMMA = 0x0009000000000103;
constexpr uint64_t DELTA = 0x0009000000000104;

template <typename Value>
void Append(Bytes *bytes, Value value)
{
    size_t offset = bytes->size();
    bytes->resize(offset + sizeof(Value));
    WriteLittleEndian<Value>(*bytes, offset, value);
}

void AppendBytes(Bytes *bytes, std::span<const std::byte> more)
{
    bytes->insert(bytes->end(), more.begin(), more.end());
}

// A number as its bytes travel, in hexadecimal.
template <typename Value>
std::string DumpLittleEndian(Value value)
{
    std::array<std::byte, sizeof(Value)> bytes;
    WriteLittleEndian<Value>(bytes, 0, value);
    return Dump(bytes);
}

// The data of a list change, a presence item, an invite and an invite's answer as a service sends them.
Bytes MakeChange(uint32_t version, uint64_t userId, uint16_t operation, uint32_t code, std::string_view gamertag)
{
    Bytes data;
    Append<uint32_t>(&data, version);
    Append<uint64_t>(&data, userId);
    Append<uint16_t>(&data, operation);
    Append<uint32_t>(&data, code);
    Append<uint16_t>(&data, static_cast<uint16_t>(gamertag.size()));
    AppendBytes(&data, ToBytes(gamertag));
    return data;
}

Bytes MakePresence(uint64_t userId, uint32_t titleId, uint32_t flags, std::span<const std::byte> session, std::span<const std::byte> firstBlock,
                   std::span<const std::byte> secondBlock)
{
    Bytes data;
    Append<uint64_t>(&data, userId);
    Append<uint32_t>(&data, titleId);
    Append<uint32_t>(&data, flags);
    AppendBytes(&data, session);
    Append<uint16_t>(&data, static_cast<uint16_t>(firstBlock.size()));
    Append<uint16_t>(&data, static_cast<uint16_t>(secondBlock.size()));
    AppendBytes(&data, firstBlock);
    AppendBytes(&data, secondBlock);
    return data;
}

Bytes MakeInvite(uint64_t userId, std::span<const std::byte> session, uint32_t titleId, uint64_t time)
{
    Bytes data;
    Append<uint64_t>(&data, userId);
    AppendBytes(&data, session);
    Append<uint32_t>(&data, titleId);
    Append<uint64_t>(&data, time);
    return data;
}

Bytes MakeAnswer(uint64_t userId, uint16_t answer)
{
    Bytes data;
    Append<uint64_t>(&data, userId);
    data.resize(data.size() + 16, std::byte{0xEE});
    Append<uint16_t>(&data, answer);
    return data;
}

// The notification that names the queues with items, as its two words.
Bytes MakeQueueWords(uint32_t version, uint32_t flags)
{
    Bytes words;
    Append<uint32_t>(&words, 1 | version << 8);
    Append<uint32_t>(&words, flags);
    return words;
}

// A dequeue reply around items: the header, the user and queue, a result, the counts, the words, the items.
Bytes MakeDequeueReply(uint16_t queue, uint32_t code, const Bytes &words, const std::vector<Bytes> &items)
{
    Bytes body;
    Append<uint64_t>(&body, 0x0009000000000002);
    Append<uint16_t>(&body, queue);
    Append<uint32_t>(&body, code);
    body.resize(body.size() + 6, std::byte{0xEE});
    Append<uint16_t>(&body, static_cast<uint16_t>(items.size()));
    body.resize(body.size() + 4, std::byte{0xEE});
    Append<uint32_t>(&body, static_cast<uint32_t>(words.size() / 4));
    AppendBytes(&body, words);
    for (const Bytes &item : items) {
        Append<uint32_t>(&body, 0x77);
        Append<uint16_t>(&body, static_cast<uint16_t>(item.size()));
        AppendBytes(&body, item);
    }
    Bytes reply(32);
    WriteLittleEndian<uint32_t>(reply, 0, 8);
    WriteLittleEndian<uint32_t>(reply, 4, static_cast<uint32_t>(body.size()));
    AppendBytes(&reply, body);
    return reply;
}

std::string DescribeEntry(const presence::FriendEntry &entry)
{
    char state[16];
    std::snprintf(state, sizeof(state), "%08X", static_cast<unsigned>(entry.state));
    return std::string(entry.gamertag.data()) + ":" + state;
}

std::string ListEntries(std::span<const presence::FriendEntry> entries)
{
    std::string list;
    for (const presence::FriendEntry &entry : entries)
        list += DescribeEntry(entry) + " ";
    return list;
}

const std::array<std::byte, 20> IDENTIFICATION = MakeArray<20>(0xA0);
const presence::MessageSender SENDER = {7, IDENTIFICATION, 0x0009000000000002};
const std::string HEAD_TAIL = "07000000" + Dump(IDENTIFICATION) + "0200000000000900";

// --- The messages

void TestMessages()
{
    std::array<std::byte, presence::MAXIMUM_CHANGE_MESSAGE_BYTES> buffer;
    size_t size = 0;
    presence::BuildUserMessage(presence::MESSAGE_FRIEND_REQUEST, SENDER, ALPHA, buffer, &size);
    Check("a friend request: the header, the sender, the target, a zero word", Dump(std::span(buffer).first(size)),
          "ec030000" "12000000" + HEAD_TAIL + "0101000000000900" "0000");
    presence::BuildUserMessage(presence::MESSAGE_FRIEND_REMOVE, SENDER, ALPHA, buffer, &size);
    Check("a removal", Dump(std::span(buffer).first(size)), "ed030000" "10000000" + HEAD_TAIL + "0101000000000900");
    presence::BuildUserMessage(presence::MESSAGE_FRIEND_ACCEPT, SENDER, ALPHA, buffer, &size);
    Check("an acceptance", Dump(std::span(buffer).first(size)), "ee030000" "10000000" + HEAD_TAIL + "0101000000000900");
    presence::BuildDeclineMessage(SENDER, ALPHA, false, buffer, &size);
    Check("a decline", Dump(std::span(buffer).first(size)), "ef030000" "14000000" + HEAD_TAIL + "0101000000000900" "00000000");
    presence::BuildDeclineMessage(SENDER, ALPHA, true, buffer, &size);
    Check("a decline for good", Dump(std::span(buffer).first(size)), "ef030000" "14000000" + HEAD_TAIL + "0101000000000900" "01000000");
    presence::BuildUserMessage(presence::MESSAGE_MUTE_ADD, SENDER, ALPHA, buffer, &size);
    Check("a mute", Dump(std::span(buffer).first(size)), "f0030000" "10000000" + HEAD_TAIL + "0101000000000900");
    presence::BuildUserMessage(presence::MESSAGE_MUTE_REMOVE, SENDER, ALPHA, buffer, &size);
    Check("the end of a mute", Dump(std::span(buffer).first(size)), "f1030000" "10000000" + HEAD_TAIL + "0101000000000900");
    std::array<uint64_t, 2> invited = {ALPHA, BETA};
    presence::BuildInviteMessage(SENDER, 0x4D530064, MakeArray<8>(0x31), invited, buffer, &size);
    Check("an invite of two friends: the title, the session, the count, the friends", Dump(std::span(buffer).first(size)),
          "f2030000" "26000000" + HEAD_TAIL + "6400534d" "3132333435363738" "0200" "0101000000000900" "0201000000000900");
    presence::BuildRevokeMessage(SENDER, MakeArray<8>(0x31), std::span(invited).first(1), buffer, &size);
    Check("the end of one friend's invite", Dump(std::span(buffer).first(size)),
          "f3030000" "1a000000" + HEAD_TAIL + "3132333435363738" "0100" "0101000000000900");
    presence::BuildRevokeMessage(SENDER, MakeArray<8>(0x31), {}, buffer, &size);
    Check("the end of every invite", Dump(std::span(buffer).first(size)), "f3030000" "12000000" + HEAD_TAIL + "3132333435363738" "0000");
    presence::BuildInviteAnswerMessage(SENDER, ALPHA, MakeArray<8>(0x31), true, buffer, &size);
    Check("the acceptance of an invite", Dump(std::span(buffer).first(size)),
          "f4030000" "1a000000" + HEAD_TAIL + "0101000000000900" "3132333435363738" "0100");
    presence::BuildInviteAnswerMessage(SENDER, ALPHA, MakeArray<8>(0x31), false, buffer, &size);
    Check("its refusal ends in a zero word", Dump(std::span(buffer).subspan(0x38, 2)), "0000");
    std::array<std::byte, presence::DEQUEUE_MESSAGE_BYTES> dequeue;
    presence::BuildDequeueMessage(SENDER, 3, dequeue);
    Check("a dequeue: the user, the queue, zero, 20 items and 2048 bytes at most", Dump(dequeue),
          "08000000" "14000000" + HEAD_TAIL + "0300" "00000000" "1400" "00080000");
}

// Reads a dequeue reply and lists its items, ending in how the walk ended.
std::string ListDequeue(std::span<const std::byte> reply, uint16_t queue)
{
    presence::DequeueReplyReader reader(reply);
    presence::DequeueHead head;
    presence::DequeueStep headStep = reader.ReadHead(&head);
    if (headStep != presence::DequeueStep::ITEM)
        return headStep == presence::DequeueStep::REFUSED ? "refused" : "overflow in the head";
    if (head.queue != queue)
        return "another queue";
    std::string list = std::to_string(head.itemCount) + " items, words " + Dump(head.words) + "\n";
    presence::QueueItem item;
    presence::DequeueStep step = reader.ReadItem(&item);
    while (step == presence::DequeueStep::ITEM) {
        char line[400];
        std::snprintf(line, sizeof(line), "user %llX v%u op %u code %08X tag %s title %08X flags %08X session %s data %s time %llu %s\n",
                      static_cast<unsigned long long>(item.userId & 0xFFFF), static_cast<unsigned>(item.listVersion),
                      static_cast<unsigned>(item.operation), static_cast<unsigned>(item.code), item.gamertag.data(), static_cast<unsigned>(item.titleId),
                      static_cast<unsigned>(item.stateFlags), Dump(std::span(item.sessionId).first(2)).c_str(),
                      item.stateDataTooLong ? "too long" : Dump(std::span(item.stateData).first(item.stateDataBytes)).c_str(),
                      static_cast<unsigned long long>(item.inviteTime), item.accepted ? "accepted" : "-");
        list += line;
        step = reader.ReadItem(&item);
    }
    return list + (step == presence::DequeueStep::END ? "end" : "overflow");
}

void TestDequeueReply()
{
    Bytes session = MakeRun(8, 0x31);
    Bytes words = MakeQueueWords(5, 0x04);
    Bytes change = MakeChange(9, ALPHA, 3, 0, "Alpha");
    Check("a list change's data, byte for byte", Dump(change), "09000000" "0101000000000900" "0300" "00000000" "0500" "416c706861");
    Check("a reply with two list changes", ListDequeue(MakeDequeueReply(0, 0, words, {change, MakeChange(10, BETA, 2, 0x80152003, "SixteenCharsLong")}), 0),
          "2 items, words 0105000004000000\n"
          "user 101 v9 op 3 code 00000000 tag Alpha title 00000000 flags 00000000 session 0000 data  time 0 -\n"
          "user 102 v10 op 2 code 80152003 tag SixteenCharsLong title 00000000 flags 00000000 session 0000 data  time 0 -\nend");
    Check("the same layout in the other change queue", ListDequeue(MakeDequeueReply(1, 0, {}, {change}), 1).ends_with("end"));
    Bytes presenceItem = MakePresence(ALPHA, 0x4D530064, 0xFC00001B, session, MakeRun(3, 0xB1), MakeRun(2, 0xC1));
    Check("a presence item: the state data is the second block, then the first", ListDequeue(MakeDequeueReply(2, 0, {}, {presenceItem}), 2),
          "1 items, words \nuser 101 v0 op 0 code 00000000 tag  title 4D530064 flags FC00001B session 3132 data c1c2b1b2b3 time 0 -\nend");
    Check("blocks of 24 and 8 bytes give 32 bytes of state data",
          ListDequeue(MakeDequeueReply(2, 0, {}, {MakePresence(ALPHA, 1, 1, session, MakeRun(24, 0x40), MakeRun(8, 0x10))}), 2)
                  .find("data " + Dump(MakeRun(8, 0x10)) + Dump(MakeRun(24, 0x40))) != std::string::npos);
    Check("a first block of 25 bytes marks the item to be skipped",
          ListDequeue(MakeDequeueReply(2, 0, {}, {MakePresence(ALPHA, 1, 1, session, MakeRun(25, 0), {})}), 2).find("too long") != std::string::npos);
    Check("a second block of 9 bytes as well",
          ListDequeue(MakeDequeueReply(2, 0, {}, {MakePresence(ALPHA, 1, 1, session, {}, MakeRun(9, 0))}), 2).find("too long") != std::string::npos);
    Check("an invite", ListDequeue(MakeDequeueReply(3, 0, {}, {MakeInvite(BETA, session, 0x4D530064, 123456789)}), 3),
          "1 items, words \nuser 102 v0 op 0 code 00000000 tag  title 4D530064 flags 00000000 session 3132 data  time 123456789 -\nend");
    Check("an invite's answers", ListDequeue(MakeDequeueReply(4, 0, {}, {MakeAnswer(ALPHA, 0), MakeAnswer(BETA, 7)}), 4),
          "2 items, words \nuser 101 v0 op 0 code 00000000 tag  title 00000000 flags 00000000 session 0000 data  time 0 -\n"
          "user 102 v0 op 0 code 00000000 tag  title 00000000 flags 00000000 session 0000 data  time 0 accepted\nend");
    Check("a reply without items", ListDequeue(MakeDequeueReply(0, 0, words, {}), 0), "0 items, words 0105000004000000\nend");

    Bytes good = MakeDequeueReply(0, 0, words, {change});
    Check("a reply of 0x3D bytes", ListDequeue(std::span(good).first(0x3D), 0), "overflow in the head");
    Bytes wrongLength = good;
    WriteLittleEndian<uint32_t>(wrongLength, 4, static_cast<uint32_t>(good.size() - 33));
    Check("a header length that is not the reply's", ListDequeue(wrongLength, 0), "overflow in the head");
    Check("a failure as the reply's result", ListDequeue(MakeDequeueReply(0, 0x80150008, words, {change}), 0), "refused");
    Bytes manyWords = good;
    WriteLittleEndian<uint32_t>(manyWords, 0x3A, 1000);
    Check("more notification words than the reply holds", ListDequeue(manyWords, 0), "overflow in the head");
    Bytes trailing = good;
    trailing.push_back(std::byte{0});
    WriteLittleEndian<uint32_t>(trailing, 4, static_cast<uint32_t>(trailing.size() - 32));
    Check("a byte after the last item", ListDequeue(trailing, 0).ends_with("overflow"));
    Bytes fewer = good;
    WriteLittleEndian<uint16_t>(fewer, 0x34, 2);
    Check("fewer items than counted", ListDequeue(fewer, 0).ends_with("overflow"));
    Check("a list change whose data is one byte longer than its gamertag needs",
          ListDequeue(MakeDequeueReply(0, 0, {}, {MakeChange(9, ALPHA, 3, 0, "Alpha"), [] {
                                                      Bytes longer = MakeChange(9, ALPHA, 3, 0, "Alpha");
                                                      longer.push_back(std::byte{0});
                                                      return longer;
                                                  }()}),
                      0)
              .ends_with("overflow"));
    Check("a list change with an empty gamertag is read: the list refuses it",
          ListDequeue(MakeDequeueReply(0, 0, {}, {MakeChange(9, ALPHA, 3, 0, "")}), 0).ends_with("end"));
    Check("so is one with a gamertag of 17 bytes",
          ListDequeue(MakeDequeueReply(0, 0, {}, {MakeChange(9, ALPHA, 3, 0, "SeventeenCharLong")}), 0).ends_with("end"));
    Bytes shortInvite = MakeInvite(BETA, session, 1, 1);
    shortInvite.pop_back();
    Check("an invite one byte short", ListDequeue(MakeDequeueReply(3, 0, {}, {shortInvite}), 3).ends_with("overflow"));
    Bytes longAnswer = MakeAnswer(ALPHA, 1);
    longAnswer.push_back(std::byte{0});
    Check("an answer one byte long", ListDequeue(MakeDequeueReply(4, 0, {}, {longAnswer}), 4).ends_with("overflow"));
    Check("an item of a queue that has no layout", ListDequeue(MakeDequeueReply(6, 0, {}, {change}), 6).ends_with("overflow"));
}

// --- The list

presence::Friend MakeFriend(uint64_t userId, std::string_view gamertag, presence::FriendStatus status)
{
    presence::Friend entry;
    entry.userId = userId;
    entry.status = status;
    std::memcpy(entry.gamertag.data(), gamertag.data(), gamertag.size());
    return entry;
}

presence::QueueItem ReadOne(uint16_t queue, const Bytes &data)
{
    Bytes reply = MakeDequeueReply(queue, 0, {}, {data});
    presence::DequeueReplyReader reader(reply);
    presence::DequeueHead head;
    presence::QueueItem item;
    if (reader.ReadHead(&head) != presence::DequeueStep::ITEM || reader.ReadItem(&item) != presence::DequeueStep::ITEM)
        failures++;
    return item;
}

std::string ListAll(const presence::FriendList &list)
{
    std::string text;
    for (const presence::FriendEntry &entry : list.GetAllEntries())
        text += (entry.version == presence::VERSION_HIDDEN ? "(" + DescribeEntry(entry) + ") " : DescribeEntry(entry) + " ");
    return text;
}

void TestList()
{
    presence::SessionId none{};
    presence::SessionId own = MakeArray<8>(0x51);
    Bytes theirs = MakeRun(8, 0x31);
    std::array<presence::Friend, 3> start = {MakeFriend(ALPHA, "Alpha", presence::FriendStatus::FRIEND),
                                             MakeFriend(BETA, "Beta", presence::FriendStatus::REQUEST_RECEIVED),
                                             MakeFriend(GAMMA, "Gamma", presence::FriendStatus::REQUEST_SENT)};
    presence::FriendList list;
    list.Reset(start, 5, 0x4D530064);
    Check("a list from an alive reply: the request received, the request sent, the friend", ListEntries(list.GetEntries()),
          "Beta:80000000 Gamma:40000000 Alpha:00000000 ");
    Check("its version", list.GetVersion(), 5);

    // Changes of the list.
    Check("a confirmation is applied", list.Apply(1, ReadOne(1, MakeChange(6, GAMMA, 3, 0, "Gamma")), none), 0);
    Check("the request sent becomes a friend and the version goes up by one", ListEntries(list.GetEntries()) + std::to_string(list.GetVersion()),
          "Beta:80000000 Alpha:00000000 Gamma:00000000 6");
    Check("a change that failed changes nothing", list.Apply(0, ReadOne(0, MakeChange(7, DELTA, 1, 0x80152003, "Delta")), none) == 0 &&
                                                      list.GetEntries().size() == 3 && list.GetVersion() == 6);
    static_cast<void>(list.Apply(0, ReadOne(0, MakeChange(7, DELTA, 2, 0, "Delta")), none));
    Check("a request received adds an entry; the list's version goes up by one, whatever the change's", ListEntries(list.GetEntries()) +
                                                                                                         std::to_string(list.GetVersion()),
          "Beta:80000000 Delta:80000000 Alpha:00000000 Gamma:00000000 7");
    Check("a change older than the entry counts as made", list.Apply(0, ReadOne(0, MakeChange(3, DELTA, 1, 0, "Delta")), none), 0);
    Check("and changes nothing", list.Find(DELTA)->state == presence::FRIEND_RECEIVED_REQUEST && list.Find(DELTA)->version == 7 &&
                                     list.GetVersion() == 7);
    static_cast<void>(list.Apply(1, ReadOne(1, MakeChange(8, BETA, 4, 0, "Beta")), none));
    static_cast<void>(list.Apply(1, ReadOne(1, MakeChange(9, DELTA, 5, 0, "Delta")), none));
    Check("both removals take their entries out", ListAll(list) + std::to_string(list.GetVersion()), "Alpha:00000000 Gamma:00000000 9");
    static_cast<void>(list.Apply(1, ReadOne(1, MakeChange(2, GAMMA, 4, 0, "Gamma")), none));
    Check("a removal older than the entry does nothing", list.Find(GAMMA) != nullptr && list.GetVersion() == 9);
    static_cast<void>(list.Apply(1, ReadOne(1, MakeChange(0, BETA, 3, 0, "Beta")), none));
    Check("a change with version 0 counts as any other: the list's version goes up", list.Find(BETA) != nullptr && list.GetVersion() == 10);
    static_cast<void>(list.Apply(1, ReadOne(1, MakeChange(0xFFFFFFFE, DELTA, 3, 0, "Delta")), none));
    Check("a change under a mark is applied and leaves the list's version", list.Find(DELTA) != nullptr && list.GetVersion() == 10);
    Check("an operation that is none changes nothing", list.Apply(1, ReadOne(1, MakeChange(11, ALPHA, 0, 0, "Alpha")), none) == 0 &&
                                                         list.GetVersion() == 10);
    Check("an operation that does not exist is an invalid argument", Hex(list.Apply(1, ReadOne(1, MakeChange(11, ALPHA, 6, 0, "Alpha")), none)),
          "0x80070057");
    Check("an add without a gamertag is one too", Hex(list.Apply(1, ReadOne(1, MakeChange(11, 0x0009000000000555, 3, 0, "")), none)), "0x80070057");
    Check("and an add with a gamertag of 17 bytes", Hex(list.Apply(1, ReadOne(1, MakeChange(11, 0x0009000000000555, 3, 0, "SeventeenCharLong")), none)),
          "0x80070057");
    Check("and an add for user 0", Hex(list.Apply(1, ReadOne(1, MakeChange(11, 0, 3, 0, "Nobody")), none)), "0x80070057");

    // Presence: the low 26 bits of the flags; the request bits stay.
    static_cast<void>(list.Apply(0, ReadOne(0, MakeChange(12, DELTA, 2, 0, "Delta")), none));
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(DELTA, 0x4D530064, 0xFFFFFF13, theirs, MakeRun(2, 0xB1), {})), none));
    const presence::FriendEntry *delta = list.Find(DELTA);
    Check("presence replaces the low 26 bits and adds its high ones; the received invite goes, with no invite of that session", Hex(delta->state),
          "0xF7FFFF13");
    Check("the title, the session and the state data, and leaves the entry's version", delta->titleId == 0x4D530064 &&
                                                                                           Dump(delta->sessionId) == Dump(theirs) &&
                                                                                           delta->stateDataBytes == 2 && delta->version == 12);
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(DELTA, 0x4D530064, 0x01, theirs, MakeRun(25, 0), {})), none));
    Check("an item with a block that is too long is skipped", Hex(list.Find(DELTA)->state), "0xF7FFFF13");
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(DELTA, 0x4D530064, 0x01, Bytes(8), {}, {})), none));
    Check("a later item cannot clear a high bit by leaving it out", Hex(list.Find(DELTA)->state), "0xF4000001");
    list.Find(DELTA)->state &= ~(presence::FRIEND_SENT_INVITE | presence::FRIEND_INVITE_ACCEPTED | presence::FRIEND_INVITE_REJECTED);
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(DELTA, 0x4D530064, 0x08000001, Bytes(8), {}, {})), none));
    Check("a received invite from an item without a session stays, with no invite before it", Hex(list.Find(DELTA)->state), "0xC8000001");
    list.Find(DELTA)->state &= ~presence::FRIEND_RECEIVED_INVITE;

    // A user who is not in the list: a hidden entry, last, out of a title's sight.
    size_t shownBefore = list.GetEntries().size();
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(0x0009000000000999, 7, 0x01, theirs, {}, {})), none));
    Check("presence of a user who is not in the list makes a hidden entry", list.Find(0x0009000000000999) != nullptr &&
                                                                               list.Find(0x0009000000000999)->version == presence::VERSION_HIDDEN);
    Check("which sorts last and which a title does not see", list.GetAllEntries().back().userId == 0x0009000000000999 &&
                                                                 list.GetEntries().size() == shownBefore);
    static_cast<void>(list.Apply(0, ReadOne(0, MakeChange(13, 0x0009000000000999, 3, 0, "Late")), none));
    Check("a change of the list for that user makes it an ordinary entry", list.Find(0x0009000000000999)->version == 13 &&
                                                                              list.GetEntries().size() == shownBefore + 1);
    list.Hide(GAMMA);
    Check("an entry the user removed is hidden, not deleted, and the list's version stays", list.Find(GAMMA)->version == presence::VERSION_HIDDEN &&
                                                                                                list.GetAllEntries().back().userId == GAMMA &&
                                                                                                list.GetVersion() == 12 + 0 &&
                                                                                                list.GetEntries().size() == shownBefore);
    static_cast<void>(list.Apply(1, ReadOne(1, MakeChange(20, GAMMA, 4, 0, "Gamma")), none));
    Check("the service's removal then deletes it", list.Find(GAMMA) == nullptr);

    // Invites.
    static_cast<void>(list.Apply(3, ReadOne(3, MakeInvite(ALPHA, theirs, 0x4D530064, 777)), none));
    const presence::FriendEntry *alpha = list.Find(ALPHA);
    Check("an invite marks the friend, with its time, session and title", (alpha->state & presence::FRIEND_RECEIVED_INVITE) != 0 &&
                                                                              alpha->inviteTime == 777 && Dump(alpha->inviteSession) == Dump(theirs) &&
                                                                              alpha->titleId == 0x4D530064);
    Check("and puts the friend first", list.GetEntries()[0].userId, ALPHA);
    size_t before = list.GetAllEntries().size();
    static_cast<void>(list.Apply(3, ReadOne(3, MakeInvite(0x0009000000000777, theirs, 1, 1)), none));
    Check("an invite from a user who is not in the list is dropped", list.GetAllEntries().size(), before);
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(ALPHA, 0x4D530064, 0x13, MakeRun(8, 0x61), {}, {})), none));
    Check("the invite ends when the friend is in another session", (list.Find(ALPHA)->state & presence::FRIEND_RECEIVED_INVITE) == 0);
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(ALPHA, 0x4D530064, 0x13, theirs, {}, {})), none));
    Check("and holds again when the friend is back in the invite's session", (list.Find(ALPHA)->state & presence::FRIEND_RECEIVED_INVITE) != 0);
    list.Find(ALPHA)->state |= presence::FRIEND_SENT_INVITE;
    static_cast<void>(list.Apply(4, ReadOne(4, MakeAnswer(ALPHA, 1)), none));
    Check("an accepted invite marks the friend", (list.Find(ALPHA)->state & presence::FRIEND_INVITE_ACCEPTED) != 0);
    static_cast<void>(list.Apply(4, ReadOne(4, MakeAnswer(ALPHA, 0)), none));
    Check("a later refusal adds its mark and clears nothing", (list.Find(ALPHA)->state & (presence::FRIEND_INVITE_ACCEPTED |
                                                                                           presence::FRIEND_INVITE_REJECTED)) ==
                                                                  (presence::FRIEND_INVITE_ACCEPTED | presence::FRIEND_INVITE_REJECTED));
    static_cast<void>(list.Apply(2, ReadOne(2, MakePresence(ALPHA, 0x4D530064, 0x13, std::span<const std::byte>(own), {}, {})), own));
    Check("a friend in the user's own session has no invite bits left", Hex(list.Find(ALPHA)->state & presence::FRIEND_INVITE_BITS), "0x00000000");

    // The order a title shows.
    presence::FriendList shown;
    std::array<presence::Friend, 8> mixed = {MakeFriend(1, "zed", presence::FriendStatus::FRIEND), MakeFriend(2, "Yak", presence::FriendStatus::FRIEND),
                                             MakeFriend(3, "sent", presence::FriendStatus::REQUEST_SENT),
                                             MakeFriend(4, "Got", presence::FriendStatus::REQUEST_RECEIVED),
                                             MakeFriend(5, "abe", presence::FriendStatus::FRIEND), MakeFriend(6, "Bob", presence::FriendStatus::FRIEND),
                                             MakeFriend(7, "carl", presence::FriendStatus::FRIEND), MakeFriend(8, "Dee", presence::FriendStatus::FRIEND)};
    shown.Reset(mixed, 1, 0x4D530064);
    shown.Find(1)->state |= presence::STATE_ONLINE | presence::STATE_PLAYING;
    shown.Find(1)->titleId = 0x4D530064;
    shown.Find(2)->state |= presence::STATE_ONLINE | presence::STATE_PLAYING;
    shown.Find(2)->titleId = 9;
    shown.Find(5)->state |= presence::FRIEND_RECEIVED_INVITE;
    shown.Find(6)->state |= presence::FRIEND_SENT_INVITE;
    shown.Find(7)->state |= presence::FRIEND_INVITE_ACCEPTED;
    shown.Find(8)->state |= presence::STATE_ONLINE | presence::STATE_ONLINE_CLEARED;
    shown.Sort();
    std::string order;
    for (const presence::FriendEntry &entry : shown.GetEntries())
        order += std::string(entry.gamertag.data()) + " ";
    Check("an invite received, one accepted, one sent, a request received, one sent, online in this title, online elsewhere, offline", order,
          "abe carl Bob Got sent zed Yak Dee ");
    std::array<presence::Friend, 3> offline = {MakeFriend(1, "carl", presence::FriendStatus::FRIEND), MakeFriend(2, "Bea", presence::FriendStatus::FRIEND),
                                               MakeFriend(3, "al", presence::FriendStatus::FRIEND)};
    shown.Reset(offline, 1, 1);
    order.clear();
    for (const presence::FriendEntry &entry : shown.GetEntries())
        order += std::string(entry.gamertag.data()) + " ";
    Check("a group by gamertag without regard to case", order, "al Bea carl ");

    // What a title reads of an entry.
    presence::FriendEntry stored;
    stored.state = presence::STATE_ONLINE | presence::STATE_ONLINE_CLEARED | presence::STATE_PLAYING | presence::FRIEND_SENT_INVITE;
    stored.titleId = 5;
    stored.inviteTime = 9;
    Check("a friend who appears offline reads as without state", Hex(presence::MakeFriendView(stored).state), "0x04000000");
    Check("and without a title", presence::MakeFriendView(stored).titleId, 0);
    stored.state |= presence::FRIEND_RECEIVED_INVITE;
    Check("unless an invite of the friend's stands: then only the mark is taken off", Hex(presence::MakeFriendView(stored).state), "0x0C000003");
    stored.state = presence::STATE_PLAYING | presence::FRIEND_RECEIVED_INVITE | presence::FRIEND_RECEIVED_REQUEST;
    presence::FriendEntry view = presence::MakeFriendView(stored);
    Check("a friend who is not online reads without state, invite, title or time", Hex(view.state) + " " + std::to_string(view.titleId) + " " +
                                                                                         std::to_string(view.inviteTime),
          "0x80000000 0 0");

    // A full list.
    std::vector<presence::Friend> hundred;
    for (uint64_t index = 0; index < 100; index++)
        hundred.push_back(MakeFriend(1000 + index, "Friend", presence::FriendStatus::FRIEND));
    presence::FriendList full;
    full.Reset(hundred, 1, 1);
    Check("an add to a full list fails", Hex(full.Apply(0, ReadOne(0, MakeChange(2, 5000, 2, 0, "New")), none)), "0x80004005");
    Check("and changes nothing, the list's version included", full.GetAllEntries().size() == 100 && full.Find(5000) == nullptr &&
                                                                  full.GetVersion() == 1);
    static_cast<void>(full.Apply(2, ReadOne(2, MakePresence(6000, 7, 0x01, theirs, {}, {})), none));
    Check("presence of a stranger is dropped by a full list", full.Find(6000) == nullptr);
    full.Hide(1050);
    Check("with a hidden entry the add takes its place", full.Apply(0, ReadOne(0, MakeChange(2, 5000, 2, 0, "New")), none) == 0 &&
                                                             full.GetAllEntries().size() == 100 && full.Find(5000) != nullptr &&
                                                             full.Find(1050) == nullptr);
}

// --- The client over a sign-in

// A signed-in console whose users are alive, and the first user's friends list (port 1): Alpha, a friend, and Beta, who
// asked to be one.
struct FriendsRun {
    FriendsRun()
        : logon(console.world.GetInterfaces()), transport(&logon, &console.world.environment), client(&logon, &transport, &console.world.environment),
          friends(&logon, &transport, &client, 1)
    {
        console.server.answer = [this](const simulated::SeenCall &request) {
            return service.Answer(request);
        };
        simulated::ServiceUser &user = service.users[console.first.userId];
        user.friendsVersion = 5;
        user.friends = {MakeFriend(ALPHA, "Alpha", presence::FriendStatus::FRIEND), MakeFriend(BETA, "Beta", presence::FriendStatus::REQUEST_RECEIVED)};
        user.muteVersion = 2;
        user.mutedUsers = {0x0009000000000201};
        service.users[console.second.userId] = simulated::ServiceUser{};
    }

    void Step()
    {
        console.StepFrame(logon, &transport, [this](Milliseconds now) {
            static_cast<void>(client.Update(now));
            friends.Update(now);
        });
    }

    void Run(Milliseconds duration)
    {
        for (Milliseconds elapsed{0}; elapsed < duration; elapsed += FRAME)
            Step();
    }

    // Signs in, tells the service about the users and starts keeping the list.
    [[nodiscard]] bool Begin()
    {
        if (console.SignIn(logon) != logon::Result::ESTABLISHED || client.Start(console.world.now) != presence::Result::RUNNING)
            return false;
        for (int frame = 0; frame < 50 && client.GetResult() == presence::Result::RUNNING; frame++)
            Step();
        return client.GetResult() == presence::Result::ALIVE && friends.Start();
    }

    // Puts items in a queue of the user and has the gateway name the queues with items in its pulse replies.
    void Queue(uint16_t queue, std::vector<Bytes> items, uint32_t version, uint32_t flags)
    {
        std::vector<Bytes> &waiting = service.queues[{console.first.userId, queue}];
        waiting.insert(waiting.end(), items.begin(), items.end());
        Bytes notifications(8);
        WriteLittleEndian<uint64_t>(notifications, 0, console.first.userId);
        Bytes words = MakeQueueWords(version, flags);
        notifications.insert(notifications.end(), words.begin(), words.end());
        notifications.resize(notifications.size() + 4, std::byte{0});
        console.world.gateway.pulseNotifications = notifications;
    }

    // Runs frames until a change has ended, 40 s at most.
    presence::ChangeResult FinishChange()
    {
        for (int frame = 0; frame < 400 && friends.GetChangeResult() == presence::ChangeResult::RUNNING; frame++)
            Step();
        return friends.GetChangeResult();
    }

    [[nodiscard]] const simulated::SeenMessage &LastMessage() const
    {
        return service.messages.back();
    }

    SignedInConsole console;
    simulated::PresenceService service;
    logon::Logon logon;
    services::ServiceTransport transport;
    presence::Presence client;
    presence::Friends friends;
};

// The list starts as the alive reply gave it and follows the queues: the gateway names a queue with items, the client
// fetches them, the reply's words clear the queue's flag.
void TestQueues()
{
    FriendsRun run;
    World &world = run.console.world;
    Check("before the users are alive the list cannot be kept", !run.friends.Start());
    Check("the users are alive and the list is kept", run.Begin());
    Check("the list starts as the alive reply gave it, requests first", ListEntries(run.friends.GetFriends()), "Beta:80000000 Alpha:00000000 ");
    Check("with the reply's version and muted users", run.friends.GetListVersion() == 5 && run.friends.GetMutedUsers().size() == 1);
    Check("a new list counts as changed, once", run.friends.TakeChanged() && !run.friends.TakeChanged());
    run.Run(Milliseconds(6000));
    Check("without a queue flag nothing is fetched", run.friends.GetDequeueCount(), 0);

    // Queue 1 holds a change; the reply's words (a newer version, no flags) clear the flag.
    run.Queue(1, {MakeChange(6, GAMMA, 3, 0, "Gamma")}, 3, 0x02);
    run.service.notificationWords[run.console.first.userId] = MakeQueueWords(4, 0);
    run.Run(Milliseconds(6000));
    world.gateway.pulseNotifications.clear();
    Check("a queue flag makes the client fetch that queue once", run.friends.GetDequeueCount(), 1);
    const simulated::SeenMessage dequeue = run.LastMessage();
    Check("the dequeue goes to the notification path", dequeue.path, "/xpnfront/xnotification.srf");
    Check("as a message of type 8 for the user and the queue, 20 items and 2048 bytes at most", Dump(std::span(dequeue.whole).subspan(0x20)),
          DumpLittleEndian(run.console.first.userId) + "0100" "00000000" "1400" "00080000");
    Check("its number follows the alive records'", dequeue.header.requestNumber, 3);
    Check("with the console's identification", Dump(dequeue.header.identification), Dump(run.logon.GetConsoleDescription().identification));
    Check("the item is applied and the list is sorted", ListEntries(run.friends.GetFriends()), "Beta:80000000 Alpha:00000000 Gamma:00000000 ");
    Check("the list's version goes up and the list counts as changed", run.friends.GetListVersion() == 6 && run.friends.TakeChanged());
    Check("the reply's words cleared the flag", run.client.GetNotifications(1).GetQueueFlags(), 0);
    run.Run(Milliseconds(6000));
    Check("and nothing more is fetched", run.friends.GetDequeueCount(), 1);

    // Several queues: requests, other changes, invites, answers, presence, one dequeue after another.
    Bytes session = MakeRun(8, 0x31);
    run.Queue(0, {MakeChange(7, DELTA, 2, 0, "Delta")}, 5, 0x1F);
    run.Queue(1, {MakeChange(8, BETA, 3, 0, "Beta")}, 5, 0x1F);
    run.Queue(2, {MakePresence(ALPHA, TITLE_ID, 0x13, session, MakeRun(2, 0xB1), {})}, 5, 0x1F);
    run.Queue(3, {MakeInvite(ALPHA, session, TITLE_ID, 777)}, 5, 0x1F);
    run.Queue(4, {MakeAnswer(GAMMA, 1)}, 5, 0x1F);
    // Each reply's words name the queues that still hold items.
    size_t messagesBefore = run.service.messages.size();
    const std::array<uint32_t, 5> remaining = {0x1E, 0x1C, 0x14, 0x04, 0x00};
    for (size_t round = 0; round < remaining.size(); round++) {
        run.service.notificationWords[run.console.first.userId] = MakeQueueWords(6 + static_cast<uint32_t>(round), remaining[round]);
        uint32_t applied = run.friends.GetAppliedItemCount();
        for (int frame = 0; frame < 100 && run.friends.GetAppliedItemCount() == applied; frame++)
            run.Step();
        world.gateway.pulseNotifications.clear();
    }
    std::string order;
    for (size_t index = messagesBefore; index < run.service.messages.size(); index++)
        order += std::to_string(ReadLittleEndian<uint16_t>(run.service.messages[index].whole, 0x28)) + " ";
    Check("the queues are emptied in the order requests, changes, invites, answers, presence", order, "0 1 3 4 2 ");
    Check("every item was applied", run.friends.GetAppliedItemCount(), 6);
    Check("the list after them: the inviter, the friend who accepted, the request, the friend", ListEntries(run.friends.GetFriends()),
          "Alpha:08000013 Gamma:10000000 Delta:80000000 Beta:00000000 ");
    Check("no dequeue failed", run.friends.GetFailedDequeueCount(), 0);
    Check("the sign-in is still established", run.logon.GetResult(), logon::Result::ESTABLISHED);
}

// A dequeue that fails is not repeated for 30 s.
void TestDequeueFailures()
{
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        run.service.alterDequeue = [](Bytes *reply) {
            reply->push_back(std::byte{0});
        };
        run.Queue(0, {MakeChange(6, GAMMA, 2, 0, "Gamma")}, 3, 0x01);
        run.Run(Milliseconds(6000));
        Check("a reply with a byte after its items fails the dequeue", run.friends.GetFailedDequeueCount() == 1 && run.friends.GetDequeueCount() == 1);
        Check("as an overflow", Hex(run.friends.GetLastDequeueCode()), "0x80150001");
        Check("the list is as it was", ListEntries(run.friends.GetFriends()), "Beta:80000000 Alpha:00000000 ");
        run.service.alterDequeue = nullptr;
        run.service.queues[{run.console.first.userId, 0}] = {MakeChange(6, GAMMA, 2, 0, "Gamma")};
        run.service.notificationWords[run.console.first.userId] = MakeQueueWords(4, 0);
        run.Run(Milliseconds(20000));
        Check("the flag still set, no second dequeue goes out for 30 s", run.friends.GetDequeueCount(), 1);
        run.Run(Milliseconds(12000));
        Check("after them it does", run.friends.GetDequeueCount() == 2 && run.friends.GetFailedDequeueCount() == 1);
        Check("and its item is applied", ListEntries(run.friends.GetFriends()), "Beta:80000000 Gamma:80000000 Alpha:00000000 ");
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        run.service.dequeueCode = 0x80150008;
        run.Queue(0, {MakeChange(6, GAMMA, 2, 0, "Gamma")}, 3, 0x01);
        run.Run(Milliseconds(6000));
        Check("a failure inside the reply fails the dequeue", run.friends.GetFailedDequeueCount() == 1 && run.friends.GetLastDequeueCode() == 0x80150007);
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        run.service.status = 500;
        run.Queue(0, {MakeChange(6, GAMMA, 2, 0, "Gamma")}, 3, 0x01);
        run.Run(Milliseconds(6000));
        Check("a status other than 200 fails the dequeue as an internal error", run.friends.GetFailedDequeueCount() == 1 &&
                                                                                    run.friends.GetLastDequeueCode() == 0x80150007);
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        run.Queue(1, {MakeChange(6, GAMMA, 3, 0, "Gamma"), MakeChange(7, DELTA, 9, 0, "Delta"), MakeChange(8, BETA, 4, 0, "Beta")}, 3, 0x02);
        run.Run(Milliseconds(6000));
        Check("a change that cannot be made, followed by one that can, does not fail the dequeue", run.friends.GetFailedDequeueCount(), 0);
        Check("the changes around it were applied", ListEntries(run.friends.GetFriends()), "Alpha:00000000 Gamma:00000000 ");
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        run.Queue(1, {MakeChange(6, GAMMA, 3, 0, "Gamma"), MakeChange(8, BETA, 4, 0, "Beta"), MakeChange(7, DELTA, 9, 0, "Delta")}, 3, 0x02);
        run.Run(Milliseconds(6000));
        Check("as the last change of a reply it fails the dequeue", run.friends.GetFailedDequeueCount() == 1 &&
                                                                        run.friends.GetLastDequeueCode() == 0x80070057);
        Check("with every change before it applied", ListEntries(run.friends.GetFriends()), "Alpha:00000000 Gamma:00000000 ");
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        Bytes theirs = MakeRun(8, 0x31);
        run.service.alterDequeue = [](Bytes *reply) {
            WriteLittleEndian<uint64_t>(*reply, 0x20, 0x0009000000000ABC);
        };
        run.Queue(1, {MakeChange(6, GAMMA, 3, 0, "Gamma")}, 3, 0x02);
        run.Run(Milliseconds(6000));
        Check("a reply with items for another user is refused as an internal error", run.friends.GetFailedDequeueCount() == 1 &&
                                                                                          run.friends.GetLastDequeueCode() == 0x80150007);
        Check("and changes nothing in this user's list or notifications", run.friends.GetAppliedItemCount() == 0 &&
                                                                              ListEntries(run.friends.GetFriends()) == "Beta:80000000 Alpha:00000000 " &&
                                                                              run.client.GetNotifications(1).GetQueueFlags() == 0x02);
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        run.service.extraHeaders = {"X-Err: 1500F0"};
        run.Queue(1, {MakeChange(6, GAMMA, 3, 0, "Gamma")}, 3, 0x02);
        run.Run(Milliseconds(6000));
        Check("a reply with a success code other than 0 is not read: an overflow", run.friends.GetFailedDequeueCount() == 1 &&
                                                                                        run.friends.GetLastDequeueCode() == 0x80150001 &&
                                                                                        run.friends.GetAppliedItemCount() == 0);
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        Bytes theirs = MakeRun(8, 0x31);
        Bytes longInvite = MakeInvite(ALPHA, theirs, TITLE_ID, 777);
        longInvite.resize(88, std::byte{0x55});
        run.Queue(3, {longInvite, MakeInvite(BETA, theirs, TITLE_ID, 778)}, 3, 0x08);
        run.Run(Milliseconds(6000));
        Check("an invite of 88 bytes fails the dequeue as an overflow", run.friends.GetFailedDequeueCount() == 1 &&
                                                                            run.friends.GetLastDequeueCode() == 0x80150001);
        Check("after its first 28 bytes were applied as an invite; the item after it is not read", ListEntries(run.friends.GetFriends()),
              "Alpha:08000000 Beta:80000000 ");
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        Bytes theirs = MakeRun(8, 0x31);
        Bytes shortInvite = MakeInvite(ALPHA, theirs, TITLE_ID, 777);
        shortInvite.resize(27);
        run.Queue(3, {shortInvite}, 3, 0x08);
        run.Run(Milliseconds(6000));
        Check("an invite of 27 bytes fails the dequeue before anything is applied", run.friends.GetFailedDequeueCount() == 1 &&
                                                                                        run.friends.GetLastDequeueCode() == 0x80150001 &&
                                                                                        ListEntries(run.friends.GetFriends()) ==
                                                                                            "Beta:80000000 Alpha:00000000 ");
    }
    {
        FriendsRun run;
        Check("the list is kept", run.Begin());
        run.friends.Stop();
        run.Queue(0, {MakeChange(6, GAMMA, 2, 0, "Gamma")}, 3, 0x01);
        run.Run(Milliseconds(6000));
        Check("a list that is not kept fetches nothing", run.friends.GetDequeueCount() == 0 && run.client.GetNotifications(1).GetQueueFlags() == 1);
    }
}

// The user's own changes: the local checks, the messages, and what each does to the list at once.
void TestChanges()
{
    FriendsRun run;
    Milliseconds &now = run.console.world.now;
    Check("without a kept list a change is refused", run.friends.RequestFriend(GAMMA, now), presence::ChangeResult::NOT_KEPT);
    Check("with its code", Hex(run.friends.GetChangeCode()), "0x8015200C");
    Check("the list is kept", run.Begin());

    Check("a request to oneself is refused", run.friends.RequestFriend(run.console.first.userId, now), presence::ChangeResult::REFUSED);
    Check("with its code", Hex(run.friends.GetChangeCode()), "0x8015200A");
    Check("a request to a friend is refused", run.friends.RequestFriend(ALPHA, now), presence::ChangeResult::REFUSED);
    Check("with its code", Hex(run.friends.GetChangeCode()), "0x80152007");
    Check("an answer for a user who is not in the list is refused", run.friends.AcceptRequest(GAMMA, now), presence::ChangeResult::REFUSED);
    Check("with its code", Hex(run.friends.GetChangeCode()), "0x80152008");
    Check("nothing was sent for them", run.service.messages.empty());

    Check("a request starts", run.friends.RequestFriend(GAMMA, now), presence::ChangeResult::RUNNING);
    Check("a second change while it runs is refused", run.friends.MuteUser(DELTA, now), presence::ChangeResult::BUSY);
    Check("the request is taken", run.FinishChange(), presence::ChangeResult::DONE);
    Check("it went to the presence path", run.LastMessage().path, "/xpnfront/xpresence.srf");
    Check("as a friend request for the user", Dump(std::span(run.LastMessage().whole).subspan(0x20)),
          DumpLittleEndian(run.console.first.userId) + DumpLittleEndian(GAMMA) + "0000");
    Check("its type and number", run.LastMessage().header.type == 0x3EC && run.LastMessage().header.requestNumber == 3);
    Check("the list waits for the service's word", ListEntries(run.friends.GetFriends()), "Beta:80000000 Alpha:00000000 ");

    // The service's word comes through the queue; then the answer to one's own request is refused.
    run.Queue(0, {MakeChange(6, GAMMA, 1, 0, "Gamma")}, 3, 0x01);
    run.service.notificationWords[run.console.first.userId] = MakeQueueWords(4, 0);
    run.Run(Milliseconds(6000));
    run.console.world.gateway.pulseNotifications.clear();
    Check("the request shows as sent", ListEntries(run.friends.GetFriends()), "Beta:80000000 Gamma:40000000 Alpha:00000000 ");
    Check("an answer to a request the user sent is refused", run.friends.AcceptRequest(GAMMA, now), presence::ChangeResult::REFUSED);
    Check("with its code", Hex(run.friends.GetChangeCode()), "0x80152004");
    Check("so is a decline of it", run.friends.DeclineRequest(GAMMA, false, now) == presence::ChangeResult::REFUSED &&
                                       run.friends.GetChangeCode() == 0x80152004);

    Check("an acceptance starts", run.friends.AcceptRequest(BETA, now), presence::ChangeResult::RUNNING);
    Check("and is taken", run.FinishChange(), presence::ChangeResult::DONE);
    Check("as message 0x3EE for the requester", run.LastMessage().header.type == 0x3EE &&
                                                    Dump(std::span(run.LastMessage().whole).subspan(0x28)) == DumpLittleEndian(BETA));
    Check("the entry stays a request until the service confirms", ListEntries(run.friends.GetFriends()),
          "Beta:80000000 Gamma:40000000 Alpha:00000000 ");

    static_cast<void>(run.friends.TakeChanged());
    Check("a removal starts", run.friends.RemoveFriend(ALPHA, now), presence::ChangeResult::RUNNING);
    Check("the entry leaves the title's sight at once", ListEntries(run.friends.GetFriends()) + (run.friends.TakeChanged() ? "changed" : "unchanged"),
          "Beta:80000000 Gamma:40000000 changed");
    Check("and the removal is taken", run.FinishChange() == presence::ChangeResult::DONE && run.LastMessage().header.type == 0x3ED);

    Check("a decline for good starts", run.friends.DeclineRequest(BETA, true, now), presence::ChangeResult::RUNNING);
    Check("the entry leaves the list at once", ListEntries(run.friends.GetFriends()), "Gamma:40000000 ");
    Check("and the decline is taken, with its block word", run.FinishChange() == presence::ChangeResult::DONE &&
                                                               Dump(std::span(run.LastMessage().whole).subspan(0x28)) ==
                                                                   DumpLittleEndian(BETA) + "01000000");

    Check("a mute starts", run.friends.MuteUser(DELTA, now), presence::ChangeResult::RUNNING);
    Check("and is taken", run.FinishChange() == presence::ChangeResult::DONE && run.LastMessage().header.type == 0x3F0);
    Check("the user is muted", run.friends.GetMutedUsers().size() == 2 && run.friends.GetMutedUsers()[1] == DELTA);
    Check("the mute list's version is one above the sign-in's, and the change is told once",
          run.friends.GetMuteVersion() == 3 && run.friends.TakeMuteChanged() && !run.friends.TakeMuteChanged());
    Check("the end of a mute", run.friends.UnmuteUser(0x0009000000000201, now) == presence::ChangeResult::RUNNING &&
                                   run.FinishChange() == presence::ChangeResult::DONE && run.LastMessage().header.type == 0x3F1);
    Check("takes the user off the muted ones", run.friends.GetMutedUsers().size() == 1 && run.friends.GetMutedUsers()[0] == DELTA);
    Check("and makes the version one higher", run.friends.GetMuteVersion(), 4);
    Check("the end of a mute that was none", run.friends.UnmuteUser(GAMMA, now) == presence::ChangeResult::RUNNING &&
                                                 run.FinishChange() == presence::ChangeResult::DONE);
    Check("leaves the list without a version", run.friends.GetMuteVersion() == 0 && run.friends.GetMutedUsers().size() == 1);
    bool allTaken = true;
    for (uint64_t index = 1; index < presence::MAXIMUM_MUTED_USERS; index++)
        allTaken = allTaken && run.friends.MuteUser(0x0009000000010000 + index, now) == presence::ChangeResult::RUNNING &&
                   run.FinishChange() == presence::ChangeResult::DONE;
    Check("249 more mutes fill the list", allTaken && run.friends.GetMutedUsers().size() == presence::MAXIMUM_MUTED_USERS);
    Check("one more is sent and taken", run.friends.MuteUser(0x0009000000020000, now) == presence::ChangeResult::RUNNING &&
                                            run.FinishChange() == presence::ChangeResult::DONE);
    Check("the 25 oldest gave way to it", run.friends.GetMutedUsers().size() == 226 && run.friends.GetMutedUsers()[0] == 0x0009000000010000 + 25 &&
                                              run.friends.GetMutedUsers().back() == 0x0009000000020000);

    // Failures of a change.
    run.service.changeHeaders = {"X-Err: 80152003"};
    Check("a change the service refuses", run.friends.MuteUser(ALPHA, now) == presence::ChangeResult::RUNNING &&
                                              run.FinishChange() == presence::ChangeResult::SERVICE_FAILED);
    Check("has the service's code and changes nothing", run.friends.GetChangeCode() == 0x80152003 && run.friends.GetMutedUsers().size() == 226);
    Check("the version stands at one for each change the service took", run.friends.GetMuteVersion(), 250);
    run.service.changeHeaders.clear();
    run.service.changeStatus = 503;
    Check("a status other than 200 is a plain failure", run.friends.MuteUser(ALPHA, now) == presence::ChangeResult::RUNNING &&
                                                            run.FinishChange() == presence::ChangeResult::SERVICE_FAILED &&
                                                            run.friends.GetChangeCode() == 0x80004005);
    run.service.changeStatus = 200;
    Check("the sign-in is still established", run.logon.GetResult(), logon::Result::ESTABLISHED);
}

// Invites: sent to friends only, answered, ended.
void TestInvites()
{
    FriendsRun run;
    Milliseconds &now = run.console.world.now;
    Check("the list is kept", run.Begin());
    presence::SessionId session = MakeArray<8>(0x51);
    std::array<uint64_t, 3> wanted = {BETA, ALPHA, GAMMA};
    Check("the user is in a session", run.client.SetUserState(1, presence::STATE_ONLINE | presence::STATE_PLAYING, session, {}));
    Check("an invite of a friend, a requester and a stranger starts", run.friends.InviteFriends(session, wanted, now), presence::ChangeResult::RUNNING);
    Check("and is taken", run.FinishChange(), presence::ChangeResult::DONE);
    Check("it names the title, the session and the one friend", Dump(std::span(run.LastMessage().whole).subspan(0x28)),
          DumpLittleEndian(static_cast<uint32_t>(TITLE_ID)).substr(0, 8) + "5152535455565758" "0100" + DumpLittleEndian(ALPHA));
    Check("the friend is marked as invited and sorts before the request", ListEntries(run.friends.GetFriends()),
          "Alpha:04000000 Beta:80000000 ");
    size_t messages = run.service.messages.size();
    Check("an invite of nobody who is a friend is done without a message",
          run.friends.InviteFriends(session, std::span(wanted).first(1), now) == presence::ChangeResult::DONE && run.service.messages.size() == messages);
    presence::SessionId other = MakeArray<8>(0x71);
    Check("the end of the invites to a session the user is not in is done without a message",
          run.friends.RevokeInvites(other, {}, now) == presence::ChangeResult::DONE && run.service.messages.size() == messages);
    Check("so is the end of the invite of a friend who has none",
          run.friends.RevokeInvites(session, std::span(wanted).first(1), now) == presence::ChangeResult::DONE && run.service.messages.size() == messages);
    Check("the end of every invite", run.friends.RevokeInvites(session, {}, now) == presence::ChangeResult::RUNNING &&
                                         run.FinishChange() == presence::ChangeResult::DONE &&
                                         Dump(std::span(run.LastMessage().whole).subspan(0x28)) == "5152535455565758" "0000");
    Check("clears the friend's mark", ListEntries(run.friends.GetFriends()), "Beta:80000000 Alpha:00000000 ");
    Check("a second invite starts and is taken", run.friends.InviteFriends(session, wanted, now) == presence::ChangeResult::RUNNING &&
                                                     run.FinishChange() == presence::ChangeResult::DONE);

    // An invite from the friend arrives and is accepted: the user's own invites end.
    Bytes theirs = MakeRun(8, 0x31);
    run.Queue(3, {MakeInvite(ALPHA, theirs, TITLE_ID, 777)}, 3, 0x08);
    run.service.notificationWords[run.console.first.userId] = MakeQueueWords(4, 0);
    run.Run(Milliseconds(6000));
    run.console.world.gateway.pulseNotifications.clear();
    Check("an invite from the friend arrives", ListEntries(run.friends.GetFriends()), "Alpha:0C000000 Beta:80000000 ");
    Check("its acceptance starts", run.friends.AnswerInvite(ALPHA, true, now), presence::ChangeResult::RUNNING);
    Check("and is taken", run.FinishChange(), presence::ChangeResult::DONE);
    Check("it names the inviter, the invite's session and yes", Dump(std::span(run.LastMessage().whole).subspan(0x28)),
          DumpLittleEndian(ALPHA) + "3132333435363738" "0100");
    Check("the friend's invite is answered and the user's own invites have ended", ListEntries(run.friends.GetFriends()),
          "Beta:80000000 Alpha:00000000 ");
    messages = run.service.messages.size();
    Check("a second answer has nothing to answer", run.friends.AnswerInvite(ALPHA, false, now) == presence::ChangeResult::DONE &&
                                                       run.service.messages.size() == messages);
    Check("a third invite starts and is taken", run.friends.InviteFriends(session, wanted, now) == presence::ChangeResult::RUNNING &&
                                                    run.FinishChange() == presence::ChangeResult::DONE);
    Check("the user leaves the session", run.client.SetUserState(1, presence::STATE_ONLINE, presence::SessionId{}, {}));
    run.Run(Milliseconds(100));
    Check("which ends the user's invites", ListEntries(run.friends.GetFriends()), "Beta:80000000 Alpha:00000000 ");
    Check("an answer to a user who is not in the list is refused", run.friends.AnswerInvite(GAMMA, false, now) == presence::ChangeResult::REFUSED &&
                                                                       run.friends.GetChangeCode() == 0x80152008);

    // An invite from a friend who runs another title: its acceptance needs the record on the hard disk first, which
    // is the caller's to write, and is then sent like any other.
    Check("an invite to this title needs no record", !run.friends.NeedsAcceptRecord(ALPHA));
    Bytes elsewhere = MakeRun(8, 0x41);
    run.Queue(3, {MakeInvite(ALPHA, elsewhere, 0x4D530099, 888)}, 5, 0x08);
    run.service.notificationWords[run.console.first.userId] = MakeQueueWords(6, 0);
    run.Run(Milliseconds(6000));
    run.console.world.gateway.pulseNotifications.clear();
    const presence::FriendEntry *inviter = run.friends.FindFriend(ALPHA);
    Check("an invite to another title arrives", inviter != nullptr && inviter->titleId == 0x4D530099 && inviter->inviteTime == 888);
    Check("its acceptance needs the record", run.friends.NeedsAcceptRecord(ALPHA) && !run.friends.NeedsAcceptRecord(BETA) &&
                                                 !run.friends.NeedsAcceptRecord(GAMMA));
    Check("the acceptance starts and is taken", run.friends.AnswerInvite(ALPHA, true, now) == presence::ChangeResult::RUNNING &&
                                                    run.FinishChange() == presence::ChangeResult::DONE);
    Check("it names the inviter, the invite's session and yes", Dump(std::span(run.LastMessage().whole).subspan(0x28)),
          DumpLittleEndian(ALPHA) + "4142434445464748" "0100");
    Check("an answered invite needs no record", !run.friends.NeedsAcceptRecord(ALPHA));
}

// While the fetching is off the queues stay as they are and the user's own changes still travel; switched on again,
// the queue is emptied.
void TestFetching()
{
    FriendsRun run;
    Milliseconds &now = run.console.world.now;
    Check("the list is kept", run.Begin());
    Check("a kept list is fetched", run.friends.IsKept() && run.friends.IsFetching());
    run.friends.SetFetching(false);
    run.Queue(1, {MakeChange(6, GAMMA, 3, 0, "Gamma")}, 3, 0x02);
    run.service.notificationWords[run.console.first.userId] = MakeQueueWords(4, 0);
    run.Run(Milliseconds(6000));
    Check("with the fetching off no dequeue is sent", run.friends.GetDequeueCount() == 0 && run.friends.GetFriends().size() == 2);
    Check("a change still starts and is taken", run.friends.MuteUser(DELTA, now) == presence::ChangeResult::RUNNING &&
                                                    run.FinishChange() == presence::ChangeResult::DONE);
    run.friends.SetFetching(true);
    run.Run(Milliseconds(6000));
    Check("switched on again, the queue's item reaches the list", run.friends.GetDequeueCount() == 1 && run.friends.GetFriends().size() == 3);
    run.friends.Stop();
    Check("a list that is not kept is not fetched", !run.friends.IsKept() && !run.friends.IsFetching());
}

// A request by gamertag: its message, the checks before it in their order, and its outcome, which is the next list
// change of the kind "request sent" or the end of its 60 seconds.
void TestNameRequest()
{
    std::array<std::byte, presence::MAXIMUM_CHANGE_MESSAGE_BYTES> buffer{};
    size_t size = 0;
    presence::MessageSender sender;
    sender.requestNumber = 7;
    sender.userId = 0x0009000000000002;
    presence::BuildNameRequestMessage(sender, "Gamma Ray", buffer, &size);
    Check("the message is 70 bytes of type 0x416 with a length field of 0x26",
          size == 0x46 && Dump(std::span(buffer).first(12)) == "16040000" "26000000" "07000000");
    Check("the sender, no target, no flags, no message block, the gamertag in 16 bytes", Dump(std::span(buffer).subspan(0x20, 0x26)),
          "0200000000000900" "0000000000000000" "00000000" "0000" "47616d6d6120526179" "00000000000000");

    FriendsRun run;
    Milliseconds &now = run.console.world.now;
    Check("before the list is kept a request by gamertag is refused", run.friends.RequestFriendByGamertag("Gamma", now) == presence::ChangeResult::NOT_KEPT &&
                                                                          run.friends.GetNameRequestCode() == presence::CODE_NO_TASK);
    Check("an empty name is refused before that", run.friends.RequestFriendByGamertag("", now) == presence::ChangeResult::REFUSED &&
                                                      run.friends.GetNameRequestCode() == presence::CODE_INVALID_ARGUMENT);
    Check("the list is kept", run.Begin());
    Check("a name of sixteen characters is refused", run.friends.RequestFriendByGamertag("Sixteen Letters!", now) == presence::ChangeResult::REFUSED &&
                                                         run.friends.GetNameRequestCode() == presence::CODE_INVALID_ARGUMENT);
    run.friends.SetFetching(false);
    Check("with the fetching off it is refused: its outcome could not arrive",
          run.friends.RequestFriendByGamertag("Gamma", now) == presence::ChangeResult::NOT_KEPT);
    run.friends.SetFetching(true);
    Check("the user's own gamertag, in any case", run.friends.RequestFriendByGamertag("PLAYER one", now) == presence::ChangeResult::REFUSED &&
                                                      run.friends.GetNameRequestCode() == presence::CODE_SELF);
    Check("a friend's gamertag, in any case", run.friends.RequestFriendByGamertag("alpha", now) == presence::ChangeResult::REFUSED &&
                                                  run.friends.GetNameRequestCode() == presence::CODE_USER_ALREADY_EXISTS);
    Check("the gamertag of a user whose request waits", run.friends.RequestFriendByGamertag("Beta", now) == presence::ChangeResult::REFUSED &&
                                                            run.friends.GetNameRequestCode() == presence::CODE_USER_ALREADY_EXISTS);
    size_t messages = run.service.messages.size();

    Check("a request by gamertag starts", run.friends.RequestFriendByGamertag("Gamma", now), presence::ChangeResult::RUNNING);
    Check("a second request by gamertag meanwhile is refused", run.friends.RequestFriendByGamertag("Delta", now), presence::ChangeResult::BUSY);
    Check("another change of the user's goes on beside it", run.friends.MuteUser(DELTA, now) == presence::ChangeResult::RUNNING &&
                                                                run.FinishChange() == presence::ChangeResult::DONE &&
                                                                run.friends.GetNameRequestResult() == presence::ChangeResult::RUNNING);
    run.Run(Milliseconds(3000));
    const simulated::SeenMessage &named = run.service.messages[messages];
    Check("the service got the message, and the mute after it", run.service.messages.size() == messages + 2 && named.header.type == 0x416 &&
                                                                    Text(std::span(named.whole).subspan(0x36, 5)) == "Gamma");
    Check("its reply does not end the request", run.friends.GetNameRequestResult(), presence::ChangeResult::RUNNING);
    run.Queue(1, {MakeChange(6, GAMMA, 1, 0, "Gamma")}, 3, 0x02);
    run.service.notificationWords[run.console.first.userId] = MakeQueueWords(4, 0);
    run.Run(Milliseconds(6000));
    Check("the list change that reports the request sent ends it", run.friends.GetNameRequestResult() == presence::ChangeResult::DONE &&
                                                                       run.friends.GetNameRequestCode() == 0);
    Check("and leaves the result of the user's other changes alone", run.friends.GetChangeResult(), presence::ChangeResult::DONE);
    Check("and the user shows in the list, asked", ListEntries(run.friends.GetFriends()), "Beta:80000000 Gamma:40000000 Alpha:00000000 ");
    // A service may hand the same item out again while the request stands.
    static_cast<void>(run.friends.TakeChanged());
    run.Queue(1, {MakeChange(6, GAMMA, 1, 0, "Gamma")}, 21, 0x02);
    run.service.notificationWords[run.console.first.userId] = MakeQueueWords(22, 0);
    uint32_t applied = run.friends.GetAppliedItemCount();
    run.Run(Milliseconds(6000));
    Check("the same item again is read", run.friends.GetAppliedItemCount(), applied + 1);
    Check("and changes neither the list nor the ended request",
          !run.friends.TakeChanged() && run.friends.GetNameRequestResult() == presence::ChangeResult::DONE &&
              ListEntries(run.friends.GetFriends()) == "Beta:80000000 Gamma:40000000 Alpha:00000000 ");

    // The service's refusals come as the item's code; the item for whatever user ends the request.
    const std::pair<uint32_t, uint32_t> refusals[] = {
        {presence::CODE_ITEM_NO_SUCH_USER, presence::CODE_USER_NOT_FOUND},
        {presence::CODE_ITEM_USER_EXISTS, presence::CODE_USER_ALREADY_EXISTS},
        {0x80152003, 0x80152003}};
    uint32_t version = 23;
    for (const auto &[itemCode, wantedCode] : refusals) {
        bool started = run.friends.RequestFriendByGamertag("Nobody", now) == presence::ChangeResult::RUNNING;
        run.Queue(0, {MakeChange(7, 0, 1, itemCode, "")}, version, 0x01);
        run.service.notificationWords[run.console.first.userId] = MakeQueueWords(version + 1, 0);
        version += 2;
        run.Run(Milliseconds(6000));
        Check("a refusal in the item is the request's failure, with the service's code for it",
              started && run.friends.GetNameRequestResult() == presence::ChangeResult::SERVICE_FAILED && run.friends.GetNameRequestCode() == wantedCode);
        Check("and the dequeue that brought it did not fail", run.friends.GetFailedDequeueCount(), 0);
    }
    Check("the list is as it was", ListEntries(run.friends.GetFriends()), "Beta:80000000 Gamma:40000000 Alpha:00000000 ");

    Milliseconds asked = now;
    Check("a request whose outcome never comes starts", run.friends.RequestFriendByGamertag("Silent", now), presence::ChangeResult::RUNNING);
    run.Run(Milliseconds(59900));
    Check("it waits for 60 seconds", run.friends.GetNameRequestResult() == presence::ChangeResult::RUNNING && now - asked < presence::NAME_REQUEST_LIMIT);
    run.Run(Milliseconds(300));
    Check("and then ends as timed out", run.friends.GetNameRequestResult() == presence::ChangeResult::REQUEST_FAILED &&
                                            run.friends.GetNameRequestCode() == presence::CODE_TIMED_OUT);
    run.service.changeStatus = 503;
    Check("a request whose message the service answers with another status than 200 starts", run.friends.RequestFriendByGamertag("Silent", now),
          presence::ChangeResult::RUNNING);
    run.Run(Milliseconds(3000));
    Check("and ends at once as a server error", run.friends.GetNameRequestResult() == presence::ChangeResult::SERVICE_FAILED &&
                                                    Hex(run.friends.GetNameRequestCode()) == "0x8015000A");
    run.service.changeStatus = 200;
    Check("after it a plain change is taken", run.friends.MuteUser(DELTA, now) == presence::ChangeResult::RUNNING &&
                                                  run.FinishChange() == presence::ChangeResult::DONE);
}

// --- The lists and the accepted invite on the hard disk

const keys::ConsoleKey DISK_KEY = MakeArray<16>(0x01);

presence::FriendEntry MakeEntry(uint64_t userId, std::string_view gamertag, uint32_t state, uint32_t version)
{
    presence::FriendEntry entry;
    entry.userId = userId;
    std::copy(gamertag.begin(), gamertag.end(), entry.gamertag.begin());
    entry.state = state;
    entry.version = version;
    return entry;
}

// A friend's record, the two lists' records and their files: the layouts other titles read, a list that is stored
// under version 0 when an entry is hidden, what a sign-in takes back, and eight users a file.
void TestListCache()
{
    using ticket_cache::CacheKind;
    presence::FriendEntry friendEntry = MakeEntry(ALPHA, "Alpha", presence::FRIEND_RECEIVED_INVITE | presence::STATE_ONLINE, 7);
    friendEntry.inviteTime = 0x0102030405060708;
    friendEntry.sessionId = MakeArray<8>(0x31);
    friendEntry.titleId = 0x4D530099;
    friendEntry.stateDataBytes = 3;
    friendEntry.stateData[0] = std::byte{0xA1};
    friendEntry.stateData[2] = std::byte{0xA3};
    friendEntry.inviteSession = MakeArray<8>(0x61);
    std::array<std::byte, presence::FRIEND_RECORD_BYTES> friendRecord;
    presence::WriteFriendRecord(friendEntry, friendRecord);
    Check("a friend's record: id, no flags, gamertag, state, invite time, session, title, state data",
          Dump(std::span(friendRecord).first(0x38)),
          "0101000000000900" "00000000" "416c706861" "0000000000000000000000" "01000008" "0807060504030201" "3132333435363738" "9900534d" "03a100a3");
    Check("and zeros to its end", std::all_of(friendRecord.begin() + 0x38, friendRecord.end(), [](std::byte value) {
        return value == std::byte{0};
    }));
    presence::FriendEntry read = presence::ReadFriendRecord(friendRecord);
    Check("the record reads back", read.userId == ALPHA && std::string(read.gamertag.data()) == "Alpha" && read.state == friendEntry.state &&
                                       read.inviteTime == friendEntry.inviteTime && read.sessionId == friendEntry.sessionId &&
                                       read.titleId == friendEntry.titleId && read.stateDataBytes == 3 && read.stateData == friendEntry.stateData);

    std::vector<presence::FriendEntry> entries = {friendEntry, MakeEntry(BETA, "Beta", presence::FRIEND_RECEIVED_REQUEST, 8),
                                                  MakeEntry(GAMMA, "Gamma", presence::FRIEND_SENT_REQUEST, 9)};
    auto record = std::make_unique<std::array<std::byte, ticket_cache::FRIENDS_RECORD_BYTES>>();
    presence::BuildFriendsRecord(0x0009000000000002, 9, entries, *record);
    Check("a friends record: the user, the version, the count, 34 zeros", Dump(std::span(*record).first(0x30)),
          "0200000000000900" "09000000" "0300" + std::string(68, '0'));
    Check("each entry is 116 bytes: the friend's record", std::ranges::equal(std::span(*record).subspan(0x30, 86), std::span(friendRecord)));
    Check("the session of the friend's last invite at 0x68 and the entry's version at 0x70", Dump(std::span(*record).subspan(0x30 + 0x68, 12)),
          "6162636465666768" "07000000");
    Check("the second entry follows", Dump(std::span(*record).subspan(0x30 + 116, 8)), DumpLittleEndian(BETA));
    presence::CachedFriends cached;
    Check("the record is parsed", presence::ParseFriendsRecord(*record, &cached));
    Check("each entry with the list version that last set it", cached.friends[0].version == 7 && cached.friends[1].version == 8 &&
                                                                   cached.friends[2].version == 9);
    Check("into the friends and the requests that stand, without what each friend was doing",
          cached.version == 9 && cached.count == 3 && cached.friends[0].userId == ALPHA && cached.friends[0].status == presence::FriendStatus::FRIEND &&
              cached.friends[1].status == presence::FriendStatus::REQUEST_RECEIVED && cached.friends[2].status == presence::FriendStatus::REQUEST_SENT &&
              std::string(cached.friends[2].gamertag.data()) == "Gamma");
    entries.push_back(MakeEntry(DELTA, "", presence::STATE_ONLINE, presence::VERSION_HIDDEN));
    presence::BuildFriendsRecord(0x0009000000000002, 9, entries, *record);
    Check("a list with a hidden entry is stored under version 0, the entry with its mark",
          ReadLittleEndian<uint32_t>(*record, 8) == 0 && ReadLittleEndian<uint16_t>(*record, 12) == 4 &&
              ReadLittleEndian<uint32_t>(*record, 0x30 + 3 * 116 + 0x70) == presence::VERSION_HIDDEN);
    Check("and parses without it", presence::ParseFriendsRecord(*record, &cached) && cached.version == 0 && cached.count == 3);
    WriteLittleEndian<uint16_t>(*record, 12, 101);
    Check("a record that names more entries than a list has is refused", !presence::ParseFriendsRecord(*record, &cached) && cached.count == 0);

    std::array<uint64_t, 2> muted = {0x0009000000000201, 0x0009000000000202};
    auto mutedRecord = std::make_unique<std::array<std::byte, ticket_cache::MUTED_USERS_RECORD_BYTES>>();
    presence::BuildMutedUsersRecord(0x0009000000000002, 4, muted, *mutedRecord);
    Check("a mute record: the user, the version, the count", Dump(std::span(*mutedRecord).first(14)), "0200000000000900" "04000000" "0200");
    Check("then 16 bytes a user", Dump(std::span(*mutedRecord).subspan(0x30, 32)),
          DumpLittleEndian(muted[0]) + "0000000000000000" + DumpLittleEndian(muted[1]) + "0000000000000000");
    presence::CachedMutedUsers cachedMuted;
    Check("the mute record is parsed", presence::ParseMutedUsersRecord(*mutedRecord, &cachedMuted) && cachedMuted.version == 4 &&
                                           cachedMuted.count == 2 && cachedMuted.users[1] == muted[1]);

    // The files.
    ticket_cache::MemoryCacheStorage storage;
    std::array<uint64_t, 4> users = {0x0009000000000002, 0, 0x0009000012345678, 0x0009000000000777};
    std::array<presence::CachedFriends, 4> loaded;
    std::array<presence::CachedMutedUsers, 4> loadedMuted;
    presence::LoadCachedLists(storage, DISK_KEY, users, loaded, loadedMuted);
    Check("without files no list is stored", loaded[0].version == 0 && loaded[0].count == 0 && loadedMuted[2].version == 0 &&
                                                 storage.GetFile(CacheKind::FRIENDS_LIST).empty());
    entries.pop_back();
    Check("a user's friends are stored", presence::StoreCachedFriends(storage, DISK_KEY, users[0], 9, entries));
    Check("another user's friends are stored", presence::StoreCachedFriends(storage, DISK_KEY, users[2], 3, std::span(entries).first(1)));
    Check("a user's muted users are stored", presence::StoreCachedMutedUsers(storage, DISK_KEY, users[2], 4, muted));
    const std::vector<std::byte> &file = storage.GetFile(CacheKind::FRIENDS_LIST);
    Check("the friends file is 193 sectors, the mute file 73", file.size() == 98816 && storage.GetFile(CacheKind::MUTED_USERS).size() == 37376);
    Check("the friends file's header: 8 slots, no recent item, 12 bytes of index data, 8 of key, records of 0x2D80, the next stamp 3",
          Dump(std::span(file).first(24)), "08000000" "00000000" "0c000000" "08000000" "802d0000" "03000000");
    Check("the first index entry follows the header: mark, stamp 1, the user, the version", Dump(std::span(file).subspan(24, 17)),
          "2b" "01000000" "0200000000000900" "09000000");
    Check("the second one follows it", Dump(std::span(file).subspan(41, 17)), "2b" "02000000" "7856341200000900" "03000000");
    Check("the first record starts in the second sector: mark, then the record", Dump(std::span(file).subspan(512, 13)),
          "2b" "0200000000000900" "09000000");
    Check("and ends with its mark 24 sectors of payload on", file[512 * 24 + 499] == std::byte{0x2B} && file[512 * 25] == std::byte{0x2B});
    Check("the files are caches of their kinds",
          ticket_cache::CheckCacheFile(CacheKind::FRIENDS_LIST, DISK_KEY, file) == ticket_cache::Result::SUCCESS &&
              ticket_cache::CheckCacheFile(CacheKind::MUTED_USERS, DISK_KEY, storage.GetFile(CacheKind::MUTED_USERS)) == ticket_cache::Result::SUCCESS);
    presence::LoadCachedLists(storage, DISK_KEY, users, loaded, loadedMuted);
    Check("a sign-in gets each user's lists back", loaded[0].version == 9 && loaded[0].count == 3 && loaded[2].version == 3 && loaded[2].count == 1 &&
                                                       loaded[1].count == 0 && loaded[3].version == 0 && loadedMuted[2].version == 4 &&
                                                       loadedMuted[2].count == 2 && loadedMuted[0].version == 0);
    Check("a later list of the first user replaces the stored one", presence::StoreCachedFriends(storage, DISK_KEY, users[0], 10, std::span(entries).first(2)));
    presence::LoadCachedLists(storage, DISK_KEY, users, loaded, loadedMuted);
    Check("in its slot", loaded[0].version == 10 && loaded[0].count == 2 && loaded[2].version == 3 &&
                             storage.GetFile(CacheKind::FRIENDS_LIST)[58] == std::byte{0x2A});
    for (uint64_t user = 1; user <= 7; user++)
        static_cast<void>(presence::StoreCachedFriends(storage, DISK_KEY, 0x0009000000005000 + user, 1, std::span(entries).first(1)));
    presence::LoadCachedLists(storage, DISK_KEY, users, loaded, loadedMuted);
    Check("a ninth user takes the place of the one stored longest ago", loaded[0].version == 10 && loaded[2].version == 0);
    // A byte of the first user's record: its sector's signature no longer holds.
    storage.GetFile(CacheKind::FRIENDS_LIST)[512 + 100] ^= std::byte{1};
    presence::LoadCachedLists(storage, DISK_KEY, users, loaded, loadedMuted);
    Check("a list whose record is damaged reads as not stored", loaded[0].version == 0 && loaded[0].count == 0);
    storage.GetFile(CacheKind::MUTED_USERS)[30] ^= std::byte{1};
    presence::LoadCachedLists(storage, DISK_KEY, users, loaded, loadedMuted);
    Check("a file whose index is damaged holds no list", loadedMuted[2].version == 0);
    Check("and the next store makes it anew", presence::StoreCachedMutedUsers(storage, DISK_KEY, users[0], 1, std::span(muted).first(1)));
    presence::LoadCachedLists(storage, DISK_KEY, users, loaded, loadedMuted);
    Check("with that store's user alone", loadedMuted[0].version == 1 && loadedMuted[0].count == 1 && loadedMuted[2].version == 0);
}

// The record of an accepted invite: its layout, one invite for all titles, handed out once to the title it is for,
// within 15 minutes.
void TestAcceptedInvite()
{
    using ticket_cache::CacheKind;
    presence::AcceptedInvite invite;
    invite.acceptedBy = 0x0009000000000002;
    invite.inviter = MakeEntry(ALPHA, "Alpha", presence::FRIEND_RECEIVED_INVITE | presence::STATE_ONLINE | presence::STATE_PLAYING, 7);
    invite.inviter.titleId = 0x4D530099;
    invite.inviter.sessionId = MakeArray<8>(0x41);
    invite.inviter.inviteTime = 888;
    invite.acceptTime = 0x01DC5A0000000000;
    invite.userIds = {0x0009000012345678, 0x0009000000000002, 0x0009000012345678, 0};
    invite.userFlags = {0, 0, 1, 0};
    std::array<std::byte, ticket_cache::ACCEPTED_INVITE_INDEX_BYTES> record;
    presence::BuildAcceptedInviteRecord(invite, record);
    Check("the record: the title the invite is for, 0, the user who accepted", Dump(std::span(record).first(16)), "9900534d" "00000000" "0200000000000900");
    std::array<std::byte, presence::FRIEND_RECORD_BYTES> friendRecord;
    presence::WriteFriendRecord(invite.inviter, friendRecord);
    Check("the inviting friend's record at 0x10", std::ranges::equal(std::span(record).subspan(0x10, 86), std::span(friendRecord)));
    Check("two zeros, the accept time, then the four users with their flags", Dump(std::span(record).subspan(0x66, 0x3A)),
          "0000" "00000000005adc01" "7856341200000900" "00000000" "0200000000000900" "00000000" "7856341200000900" "01000000" + std::string(24, '0'));
    Check("and 128 zeros", std::all_of(record.begin() + 0xA0, record.end(), [](std::byte value) {
        return value == std::byte{0};
    }));

    ticket_cache::MemoryCacheStorage storage;
    presence::AcceptedInvite taken;
    constexpr uint64_t SECOND = 10'000'000;
    Check("without a file there is no invite", !presence::TakeAcceptedInvite(storage, DISK_KEY, 0x4D530099, invite.acceptTime, &taken));
    Check("an accepted invite is stored", presence::StoreAcceptedInvite(storage, DISK_KEY, invite));
    const std::vector<std::byte> &file = storage.GetFile(CacheKind::ACCEPTED_INVITE);
    Check("the file is one sector", file.size(), 512);
    Check("its header: 1 slot, no recent item, 288 bytes of index data, 8 of key, no record, the next stamp 2", Dump(std::span(file).first(24)),
          "01000000" "00000000" "20010000" "08000000" "00000000" "02000000");
    Check("the entry follows the header: mark, stamp 1, the record", Dump(std::span(file).subspan(24, 13)), "2b" "01000000" "9900534d" "00000000");
    Check("another title finds none and leaves it", !presence::TakeAcceptedInvite(storage, DISK_KEY, TITLE_ID, invite.acceptTime + SECOND, &taken) &&
                                                        storage.GetFile(CacheKind::ACCEPTED_INVITE)[24] == std::byte{0x2B});
    Check("the title it is for gets it 899 seconds later",
          presence::TakeAcceptedInvite(storage, DISK_KEY, 0x4D530099, invite.acceptTime + 899 * SECOND, &taken));
    Check("as it was stored", taken.acceptedBy == invite.acceptedBy && taken.inviter.userId == ALPHA && taken.inviter.sessionId == invite.inviter.sessionId &&
                                  taken.inviter.titleId == 0x4D530099 && taken.inviter.state == invite.inviter.state && taken.acceptTime == invite.acceptTime &&
                                  taken.userIds == invite.userIds && taken.userFlags == invite.userFlags);
    Check("once", !presence::TakeAcceptedInvite(storage, DISK_KEY, 0x4D530099, invite.acceptTime + 899 * SECOND, &taken) &&
                      storage.GetFile(CacheKind::ACCEPTED_INVITE)[24] == std::byte{0x2A});
    static_cast<void>(presence::StoreAcceptedInvite(storage, DISK_KEY, invite));
    Check("an invite accepted 900 seconds ago is too old",
          !presence::TakeAcceptedInvite(storage, DISK_KEY, 0x4D530099, invite.acceptTime + 900 * SECOND, &taken));
    Check("and is gone", !presence::TakeAcceptedInvite(storage, DISK_KEY, 0x4D530099, invite.acceptTime + SECOND, &taken));
    static_cast<void>(presence::StoreAcceptedInvite(storage, DISK_KEY, invite));
    Check("an accept time after now is too old", !presence::TakeAcceptedInvite(storage, DISK_KEY, 0x4D530099, invite.acceptTime - SECOND, &taken));
    static_cast<void>(presence::StoreAcceptedInvite(storage, DISK_KEY, invite));
    presence::AcceptedInvite second = invite;
    second.inviter.titleId = TITLE_ID;
    static_cast<void>(presence::StoreAcceptedInvite(storage, DISK_KEY, second));
    Check("a second accepted invite replaces the first, whatever its title",
          !presence::TakeAcceptedInvite(storage, DISK_KEY, 0x4D530099, invite.acceptTime + SECOND, &taken) &&
              presence::TakeAcceptedInvite(storage, DISK_KEY, TITLE_ID, invite.acceptTime + SECOND, &taken));
}

// The lists a console holds from an earlier sign-in: the alive request names their versions, the reply leaves an
// unchanged list out, and the list is then the one the console held.
void TestCachedLists()
{
    FriendsRun run;
    std::array<presence::Friend, 2> held = {MakeFriend(GAMMA, "Gamma", presence::FriendStatus::FRIEND),
                                            MakeFriend(DELTA, "Delta", presence::FriendStatus::REQUEST_SENT)};
    held[0].version = 3;
    std::array<uint64_t, 1> heldMuted = {0x0009000000000333};
    // The friends list is current (version 5); the mute list is not (the service has version 2).
    run.client.SetCachedLists(1, 5, held, 1, heldMuted);
    Check("the list is kept", run.Begin());
    Check("the request named the versions", run.service.seen.size() >= 1 && run.service.seen.back().friendsVersion == 5 &&
                                                run.service.seen.back().muteVersion == 1);
    Check("the friends list the reply left out is the one the console held", ListEntries(run.friends.GetFriends()), "Delta:40000000 Gamma:00000000 ");
    Check("an entry the console held is as old as its record says, one without a version as old as the list",
          run.friends.FindFriend(GAMMA)->version == 3 && run.friends.FindFriend(DELTA)->version == 5);
    Check("the mute list the reply sent replaces the one it held", run.friends.GetMutedUsers().size() == 1 &&
                                                                       run.friends.GetMutedUsers()[0] == 0x0009000000000201 &&
                                                                       run.friends.GetMuteVersion() == 2);
}

// Frames in which no queue holds anything make no heap allocation.
void TestSteadyFrames()
{
    FriendsRun run;
    Check("the list is kept", run.Begin());
    run.Run(Milliseconds(5500));
    size_t allocations = 0;
    for (int frame = 0; frame < 20; frame++) {
        size_t before = allocationCount;
        run.transport.Update(run.console.world.now);
        static_cast<void>(run.logon.Update(run.console.world.now));
        static_cast<void>(run.client.Update(run.console.world.now));
        run.friends.Update(run.console.world.now);
        allocations += allocationCount - before;
        run.console.world.Advance(FRAME);
    }
    Check("twenty frames with a kept list make no heap allocation", allocations, 0);
    Check("the counter counts", allocationCount > 0);
}

}  // namespace

int main()
{
    TestMessages();
    TestDequeueReply();
    TestList();
    TestQueues();
    TestDequeueFailures();
    TestChanges();
    TestInvites();
    TestFetching();
    TestNameRequest();
    TestListCache();
    TestAcceptedInvite();
    TestCachedLists();
    TestSteadyFrames();
    std::printf("online_friends_host: done, %d passed, %d failed\n", checks - failures, failures);
    return failures;
}
