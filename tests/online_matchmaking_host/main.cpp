// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The matchmaking service's client (src/online/matchmaking) on the build machine, against a simulated matchmaking
// service (simulated_matchmaking.h) behind the sign-in's simulated service: every message's bytes in both directions,
// the attribute limits, search results of every shape, the service's refusals, replies that are cut short or late,
// and the sessions a console may update. Each check prints "online_matchmaking_host: PASS name" or
// "online_matchmaking_host: FAIL name" with what it got; the exit status is the number of failures.

#include "online/matchmaking/matchmaking.h"
#include "simulated_matchmaking.h"

constexpr char SUITE_NAME[] = "online_matchmaking_host";
#include "service_test.h"

namespace {

void Check(const std::string &name, matchmaking::Result got, matchmaking::Result wanted)
{
    Check(name, matchmaking::DescribeResult(got), matchmaking::DescribeResult(wanted));
}

void Check(const std::string &name, matchmaking::BuildResult got, matchmaking::BuildResult wanted)
{
    Check(name, matchmaking::DescribeBuildResult(got), matchmaking::DescribeBuildResult(wanted));
}

void Check(const std::string &name, logon::Result got, logon::Result wanted)
{
    Check(name, logon::DescribeResult(got), logon::DescribeResult(wanted));
}

using matchmaking::Attribute;

constexpr uint32_t ATTRIBUTE_MAP = 0x00100001;     // a string
constexpr uint32_t ATTRIBUTE_SKILL = 0x00000002;   // an integer
constexpr uint32_t ATTRIBUTE_RULES = 0x00200003;   // a blob

Attribute MakeInteger(uint32_t id, uint64_t value, bool changed = true)
{
    Attribute attribute;
    attribute.id = id;
    attribute.integer = value;
    attribute.changed = changed;
    return attribute;
}

Attribute MakeString(uint32_t id, std::string_view text, bool changed = true)
{
    Attribute attribute;
    attribute.id = id;
    attribute.text = text;
    attribute.changed = changed;
    return attribute;
}

Attribute MakeBlob(uint32_t id, std::span<const std::byte> blob, bool changed = true)
{
    Attribute attribute;
    attribute.id = id;
    attribute.blob = blob;
    attribute.changed = changed;
    return attribute;
}

// --- The requests' messages

// A create with an attribute of every type, an update with the changed ones alone, a delete and a search, byte for
// byte; and the attributes that cannot be sent.
void TestRequestMessages()
{
    Check("a new session's id field for a moderate NAT", Dump(matchmaking::MakeNewSessionId(2)), "2000000000000000");
    Check("for a strict one", Dump(matchmaking::MakeNewSessionId(3)), "3000000000000000");

    Bytes rules = MakeRun(3, 0xA1);
    std::array<Attribute, 4> attributes = {MakeString(ATTRIBUTE_MAP, "Dust"), MakeInteger(ATTRIBUTE_SKILL, 0x1122334455667788),
                                           MakeBlob(ATTRIBUTE_RULES, rules), MakeInteger(matchmaking::ATTRIBUTE_NULL | 4, 99)};
    matchmaking::SessionMessage message;
    message.sessionId = matchmaking::MakeNewSessionId(1);
    message.titleId = 0x4D530064;
    message.hostAddress = MakeArray<36>(0x30);
    message.slots = {.publicOpen = 7, .privateOpen = 2, .publicFilled = 1, .privateFilled = 3};
    message.attributes = attributes;
    std::array<std::byte, 512> buffer;
    size_t size = 0;
    Check("a create message is built", matchmaking::BuildSessionMessage(message, buffer, &size), matchmaking::BuildResult::SUCCESS);
    // The length; the id field; the title; the host's address; the open public, open private, filled public and filled
    // private slots; the attribute count; four offsets; then the string with its NUL counted, the integer, the blob and
    // the null.
    Check("the create message", Dump(std::span(buffer).first(size)),
          std::string("7c000000" "1000000000000000" "6400534d") + Dump(MakeArray<36>(0x30)) + "07000000" "02000000" "01000000" "03000000" "04000000" +
              "58000000" "63000000" "6f000000" "78000000" + "01001000" "0500" "4475737400" + "02000000" "8877665544332211" + "03002000" "0300" "a1a2a3" +
              "0400f000");
    Check("whose first word is its length", size, 0x7C);

    attributes[0].changed = false;
    attributes[2].changed = false;
    message.sessionId = MakeArray<8>(0x81);
    message.changedOnly = true;
    Check("an update message is built", matchmaking::BuildSessionMessage(message, buffer, &size), matchmaking::BuildResult::SUCCESS);
    Check("the update message: the session's id and the changed attributes alone", Dump(std::span(buffer).first(size)),
          std::string("60000000" "8182838485868788" "6400534d") + Dump(MakeArray<36>(0x30)) + "07000000" "02000000" "01000000" "03000000" "02000000" +
              "50000000" "5c000000" + "02000000" "8877665544332211" + "0400f000");
    message.attributes = {};
    Check("a message without attributes is built", matchmaking::BuildSessionMessage(message, buffer, &size), matchmaking::BuildResult::SUCCESS);
    Check("and is its fixed part", size == 0x48 && ReadLittleEndian<uint32_t>(buffer, 0) == 0x48 && ReadLittleEndian<uint32_t>(buffer, 0x44) == 0);

    std::array<std::byte, matchmaking::DELETE_MESSAGE_BYTES> deleteMessage;
    matchmaking::BuildDeleteMessage(MakeArray<8>(0x81), 0x4D530064, deleteMessage);
    Check("the delete message", Dump(deleteMessage), "10000000" "8182838485868788" "6400534d");

    std::array<Attribute, 3> parameters = {MakeInteger(matchmaking::ATTRIBUTE_INTEGER, 5), MakeString(matchmaking::ATTRIBUTE_STRING, "Dust"),
                                           MakeInteger(matchmaking::ATTRIBUTE_NULL, 0)};
    matchmaking::SearchMessage search;
    search.titleId = 0x4D530064;
    search.procedureIndex = 3;
    search.consoleAddress = MakeArray<36>(0x30);
    search.userCount = 2;
    search.natType = 1;
    search.parameters = parameters;
    Check("a search message is built", matchmaking::BuildSearchMessage(search, buffer, &size), matchmaking::BuildResult::SUCCESS);
    Check("the search message", Dump(std::span(buffer).first(size)),
          std::string("5f000000" "6400534d" "03000000") + Dump(MakeArray<36>(0x30)) + "0200" "0100" "03000000" + "44000000" "50000000" "5b000000" +
              "00000000" "0500000000000000" + "00001000" "0500" "4475737400" + "0000f000");

    // The service's limits (400 characters, 800 bytes) are the service's to refuse: the console sends what fits a
    // message, whose lengths are 16 bits wide.
    std::string beyondService(1000, 'a');
    std::array<Attribute, 1> one = {MakeString(ATTRIBUTE_MAP, beyondService)};
    message.attributes = one;
    message.changedOnly = false;
    Bytes large(70000);
    Check("a string beyond the service's limit is built", matchmaking::BuildSessionMessage(message, large, &size), matchmaking::BuildResult::SUCCESS);
    std::string longest(65534, 'a');
    one[0] = MakeString(ATTRIBUTE_MAP, longest);
    Check("a string of 65534 bytes and its NUL", matchmaking::BuildSessionMessage(message, large, &size), matchmaking::BuildResult::SUCCESS);
    std::string tooLong(65535, 'a');
    one[0] = MakeString(ATTRIBUTE_MAP, tooLong);
    Check("a string whose length does not fit 16 bits", matchmaking::BuildSessionMessage(message, large, &size), matchmaking::BuildResult::STRING_TOO_LONG);
    Bytes blobMost = MakeRun(65535, 0);
    Bytes blobOver = MakeRun(65536, 0);
    one[0] = MakeBlob(ATTRIBUTE_RULES, blobMost);
    Check("a blob of 65535 bytes", matchmaking::BuildSessionMessage(message, large, &size), matchmaking::BuildResult::SUCCESS);
    one[0] = MakeBlob(ATTRIBUTE_RULES, blobOver);
    Check("a blob of 65536 bytes", matchmaking::BuildSessionMessage(message, large, &size), matchmaking::BuildResult::BLOB_TOO_LONG);
    one[0] = MakeInteger(0x00300005, 1);
    Check("an id whose type bits name no type", matchmaking::BuildSessionMessage(message, large, &size), matchmaking::BuildResult::INVALID_DATA_TYPE);
    one[0] = MakeInteger(ATTRIBUTE_SKILL, 1);
    Check("a buffer one byte short", matchmaking::BuildSessionMessage(message, std::span(large).first(0x48 + 4 + 12 - 1), &size),
          matchmaking::BuildResult::BUFFER_TOO_SMALL);
    Check("and nothing is reported as built", size, 0);
    Check("a buffer shorter than the fixed part", matchmaking::BuildSearchMessage(search, std::span(large).first(0x37), &size),
          matchmaking::BuildResult::BUFFER_TOO_SMALL);
}

// --- The replies

simulated::StoredSession MakeStoredSession(uint8_t fill)
{
    simulated::StoredSession session;
    session.sessionId = Bytes(8, static_cast<std::byte>(fill));
    session.key = Bytes(16, static_cast<std::byte>(fill + 1));
    session.hostAddress = Bytes(36, static_cast<std::byte>(fill + 2));
    session.slots = {.publicOpen = 4, .privateOpen = 3, .publicFilled = 2, .privateFilled = 1};
    return session;
}

std::string DescribeAttribute(const matchmaking::SearchResult &result, size_t index)
{
    matchmaking::ResultAttribute attribute;
    if (!matchmaking::ReadResultAttribute(result, index, &attribute))
        return "unreadable";
    switch (attribute.type) {
    case matchmaking::ATTRIBUTE_INTEGER:
        return "integer " + std::to_string(attribute.integer);
    case matchmaking::ATTRIBUTE_STRING:
        return "string " + std::string(attribute.text);
    case matchmaking::ATTRIBUTE_BLOB:
        return "blob " + Dump(attribute.blob);
    default:
        return "null";
    }
}

// Lists a reply's results: each session's first id byte, its slots and its attributes.
std::string ListResults(std::span<const std::byte> reply, size_t maximumResults)
{
    std::string list;
    matchmaking::SearchResultReader reader(reply, maximumResults);
    matchmaking::SearchResult result;
    while (reader.ReadNext(&result)) {
        list += Dump(std::span(result.sessionId).first(1)) + " slots " + std::to_string(result.slots.publicOpen) + std::to_string(result.slots.privateOpen) +
                std::to_string(result.slots.publicFilled) + std::to_string(result.slots.privateFilled) + ":";
        for (size_t index = 0; index < result.attributeCount; index++)
            list += " " + DescribeAttribute(result, index);
        list += "\n";
    }
    return list;
}

// The reply of a create, the size of a search's reply buffer, and search replies of every shape.
void TestReplies()
{
    matchmaking::SessionInfo info;
    Bytes created = MakeRun(24, 0x10);
    Check("a create's reply names the session's id and key", matchmaking::ParseSessionReply(created, &info) && info.hasSession &&
                                                               Dump(info.sessionId) == "1011121314151617" &&
                                                               Dump(info.key) == "18191a1b1c1d1e1f2021222324252627");
    Check("an empty reply names no session", matchmaking::ParseSessionReply({}, &info) && !info.hasSession);
    Check("a reply of 23 bytes is too short", !matchmaking::ParseSessionReply(std::span(created).first(23), &info) && !info.hasSession);
    Bytes longer = MakeRun(40, 0x10);
    Check("bytes after the key are not read", matchmaking::ParseSessionReply(longer, &info) && Dump(info.key) == "18191a1b1c1d1e1f2021222324252627");

    std::array<matchmaking::ResultColumn, 3> columns = {matchmaking::ResultColumn{matchmaking::ATTRIBUTE_INTEGER, 0},
                                                       matchmaking::ResultColumn{matchmaking::ATTRIBUTE_STRING, 32},
                                                       matchmaking::ResultColumn{matchmaking::ATTRIBUTE_BLOB, 100}};
    Check("the reply buffer of a search without columns", matchmaking::GetSearchReplyBytes(10, {}), 92 + 10 * 84);
    Check("with an integer, a string of 32 and a blob of 100", matchmaking::GetSearchReplyBytes(25, columns),
          92 + 25 * (84 + 16 + (10 + 64) + (10 + 100)));

    simulated::StoredSession first = MakeStoredSession(0x81);
    first.attributes = {{ATTRIBUTE_SKILL, 42, {}}, {ATTRIBUTE_MAP, 0, ToBytes("Dust")}, {ATTRIBUTE_RULES, 0, MakeRun(2, 0xB1)},
                        {matchmaking::ATTRIBUTE_NULL | 9, 0, {}}};
    simulated::StoredSession second = MakeStoredSession(0x91);
    Bytes firstRecord = simulated::MatchService::MakeRecord(first);
    Bytes secondRecord = simulated::MatchService::MakeRecord(second);
    Check("a record with four attributes, byte for byte", Dump(firstRecord),
          std::string("86000000" "8181818181818181") + Dump(Bytes(36, std::byte{0x83})) +
              Dump(Bytes(16, std::byte{0x82})) + "04000000" "03000000" "02000000" "01000000" "04000000" + "64000000" "70000000" "7a000000" "82000000" +
              "00000000" "2a00000000000000" + "00001000" "0400" "44757374" + "00002000" "0200" "b1b2" + "0000f000");
    Bytes reply(12, std::byte{0xEE});
    reply.insert(reply.end(), firstRecord.begin(), firstRecord.end());
    reply.insert(reply.end(), secondRecord.begin(), secondRecord.end());
    std::string firstLine = "81 slots 4321: integer 42 string Dust blob b1b2 null\n";
    std::string secondLine = "91 slots 4321:\n";
    Check("two records of different lengths", ListResults(reply, 50), firstLine + secondLine);
    Check("the first twelve bytes are not read, whatever they hold", reply[0] == std::byte{0xEE});
    Check("no more records than asked for", ListResults(reply, 1), firstLine);
    Check("a reply of twelve bytes has no record", ListResults(std::span(reply).first(12), 50), "");
    Check("nor has a shorter one", ListResults(std::span(reply).first(5), 50), "");
    Check("nor an empty one", ListResults({}, 50), "");
    Check("a second record cut short ends the list without a fault", ListResults(std::span(reply).first(reply.size() - 1), 50), firstLine);
    Check("83 bytes left are no record", ListResults(std::span(reply).first(12 + firstRecord.size() + 83), 50), firstLine);
    Bytes overrun = reply;
    WriteLittleEndian<uint32_t>(overrun, 12 + firstRecord.size(), 85);
    Check("a record that says it is longer than what is left ends the list", ListResults(overrun, 50), firstLine);
    Bytes zeroLength = reply;
    WriteLittleEndian<uint32_t>(zeroLength, 12, 0);
    std::string fixedPart = "81 slots 4321: unreadable unreadable unreadable unreadable\n";
    Check("a record that says its length is 0 counts again until the results asked for are reached, its attributes out of reach",
          ListResults(zeroLength, 3), fixedPart + fixedPart + fixedPart);
    Bytes typed = firstRecord;
    WriteLittleEndian<uint32_t>(typed, 0x64, 0x00000002);
    Bytes typedReply(12, std::byte{0});
    typedReply.insert(typedReply.end(), typed.begin(), typed.end());
    Check("an attribute whose id is more than a type is not read", ListResults(typedReply, 1),
          "81 slots 4321: unreadable string Dust blob b1b2 null\n");
    Bytes padded = firstRecord;
    padded.resize(padded.size() + 7, std::byte{0});
    WriteLittleEndian<uint32_t>(padded, 0, static_cast<uint32_t>(padded.size()));
    Bytes steps(12, std::byte{0});
    steps.insert(steps.end(), padded.begin(), padded.end());
    steps.insert(steps.end(), secondRecord.begin(), secondRecord.end());
    Check("the record's own length steps to the next", ListResults(steps, 50), firstLine + secondLine);

    // Attributes that point outside their record are not read.
    matchmaking::SearchResultReader reader(reply, 1);
    matchmaking::SearchResult result;
    Check("a record is read", reader.ReadNext(&result) && result.attributeCount == 4 && Dump(result.key) == Dump(Bytes(16, std::byte{0x82})) &&
                                  Dump(result.hostAddress) == Dump(Bytes(36, std::byte{0x83})));
    Check("an attribute past the count is not read", DescribeAttribute(result, 4), "unreadable");
    Bytes wild = firstRecord;
    WriteLittleEndian<uint32_t>(wild, 84, 0x84);
    WriteLittleEndian<uint32_t>(wild, 88, 5000);
    WriteLittleEndian<uint16_t>(wild, 0x7A + 4, 20);
    WriteLittleEndian<uint32_t>(wild, 0x50, 1000);
    Bytes wildReply(12, std::byte{0});
    wildReply.insert(wildReply.end(), wild.begin(), wild.end());
    matchmaking::SearchResultReader wildReader(wildReply, 1);
    Check("a record with wild offsets is read", wildReader.ReadNext(&result));
    Check("an attribute whose id crosses the record's end", DescribeAttribute(result, 0), "unreadable");
    Check("an offset outside the record", DescribeAttribute(result, 1), "unreadable");
    Check("a blob whose length runs past the record's end", DescribeAttribute(result, 2), "unreadable");
    Check("an attribute that fits is still read", DescribeAttribute(result, 3), "null");
    Check("a count larger than the offsets the record has room for", DescribeAttribute(result, 500), "unreadable");
}

// --- The client over a sign-in

constexpr size_t REQUEST_BUFFER_BYTES = 2048;

// A signed-in console with the matchmaking service behind its gateway, and the client.
struct MatchRun {
    MatchRun() : logon(console.world.GetInterfaces()), transport(&logon, &console.world.environment), client(&logon, &transport, requestBuffer)
    {
        console.wanted = {logon::SERVICE_MATCHMAKING};
        console.server.answer = [this](const simulated::SeenCall &request) {
            return service.Answer(request);
        };
    }

    void Step()
    {
        console.StepFrame(logon, &transport, [this](Milliseconds now) {
            static_cast<void>(client.Update(now));
        });
    }

    // Runs frames until the request has ended, 40 s at most. Returns how long that took.
    Milliseconds Finish()
    {
        Milliseconds start = console.world.now;
        for (int frame = 0; frame < 400 && client.GetResult() == matchmaking::Result::RUNNING; frame++)
            Step();
        return console.world.now - start;
    }

    [[nodiscard]] matchmaking::Result Create(std::span<const Attribute> attributes = {})
    {
        if (client.StartCreate(slots, attributes, console.world.now) == matchmaking::Result::RUNNING)
            static_cast<void>(Finish());
        return client.GetResult();
    }

    SignedInConsole console;
    simulated::MatchService service;
    std::array<std::byte, REQUEST_BUFFER_BYTES> requestBuffer{};
    logon::Logon logon;
    services::ServiceTransport transport;
    matchmaking::Matchmaking client;
    matchmaking::Slots slots = {.publicOpen = 7, .privateOpen = 2, .publicFilled = 1, .privateFilled = 0};
};

// A session's whole life: created, found by a search, updated, found by its id, deleted.
void TestSessionLife()
{
    MatchRun run;
    World &world = run.console.world;
    Check("a client without a request is idle", run.client.GetResult(), matchmaking::Result::IDLE);
    Check("before the sign-in no request starts", run.client.StartCreate(run.slots, {}, world.now), matchmaking::Result::NOT_SIGNED_IN);
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("with the matchmaking service behind its gateway", run.logon.GetService(logon::SERVICE_MATCHMAKING).reachable);

    Bytes rules = MakeRun(3, 0xA1);
    std::array<Attribute, 3> attributes = {MakeString(ATTRIBUTE_MAP, "Dust"), MakeInteger(ATTRIBUTE_SKILL, 40), MakeBlob(ATTRIBUTE_RULES, rules)};
    Check("a create starts", run.client.StartCreate(run.slots, attributes, world.now), matchmaking::Result::RUNNING);
    Check("a second request while it runs is refused", run.client.StartCreate(run.slots, {}, world.now), matchmaking::Result::BUSY);
    Check("and leaves it running", run.client.GetResult(), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("the create is done", run.client.GetResult(), matchmaking::Result::DONE);
    Check("with code 0", Hex(run.client.GetCode()), "0x00000000");

    Check("one request reached the service", run.console.server.requests.size(), 1);
    const simulated::SeenCall call = run.console.server.requests[0];
    Check("at the matchmaking service's port", call.port, 3006);
    Check("its request line", call.requestLine, "POST /xmatch/xmatchhost.srf HTTP/1.0");
    Check("its headers name service 6", call.headers.size() == 3 ? call.headers[0] + "|" + call.headers[1] : "", "User-Agent: 6/1.00.5849|Content-type: xon/6");
    const simulated::SeenMatchMessage created = run.service.seen[0];
    Check("the message's first word is its length", created.length, created.whole.size());
    Check("the title's id", Hex(created.titleId), Hex(TITLE_ID));
    const gateway::ConsoleDescription &description = run.logon.GetConsoleDescription();
    Check("the NAT type is the sign-in's, open with one gateway", Dump(created.sessionId), "1000000000000000");
    Check("the host's address: own address, public address and port, Ethernet address, identification", Dump(created.consoleAddress),
          "c0a80132" "cb007109" "9cbb" "0050f2123456" + Dump(description.identification));
    Check("the slots in the order open public, open private, filled public, filled private", Dump(std::span(created.whole).subspan(0x34, 16)),
          "07000000" "02000000" "01000000" "00000000");
    Check("three attributes behind three offsets", created.offsets.size() == 3 && created.offsets[0] == 0x48 + 12 && created.attributes.size() == 3);
    Check("the string with its NUL", created.attributes[0].id == ATTRIBUTE_MAP && Dump(created.attributes[0].bytes) == "4475737400");
    Check("the integer and the blob", created.attributes[1].integer == 40 && Dump(created.attributes[2].bytes) == "a1a2a3");

    matchmaking::SessionInfo session = run.client.GetSession();
    Check("the service's id and key for the session", session.hasSession && Dump(session.sessionId) == Dump(run.service.sessions[0].sessionId) &&
                                                          Dump(session.key) == Dump(run.service.sessions[0].key));
    Check("the console may update the session", run.client.IsKeptSession(session.sessionId));

    // A search finds it.
    std::array<matchmaking::ResultColumn, 3> columns = {matchmaking::ResultColumn{matchmaking::ATTRIBUTE_STRING, 32},
                                                       matchmaking::ResultColumn{matchmaking::ATTRIBUTE_INTEGER, 0},
                                                       matchmaking::ResultColumn{matchmaking::ATTRIBUTE_BLOB, 16}};
    Bytes searchReply(matchmaking::GetSearchReplyBytes(10, columns));
    std::array<Attribute, 2> parameters = {MakeInteger(matchmaking::ATTRIBUTE_INTEGER, 30), MakeInteger(matchmaking::ATTRIBUTE_NULL, 0)};
    Check("a search starts", run.client.StartSearch(1, parameters, 10, searchReply, world.now), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("the search is done", run.client.GetResult(), matchmaking::Result::DONE);
    const simulated::SeenMatchMessage searched = run.service.seen[1];
    Check("the search went to the search path", searched.path, "/xmatch/xmatchclient.srf");
    Check("with the title, the query's number, the console's address", searched.titleId == TITLE_ID && searched.procedureIndex == 1 &&
                                                                         searched.consoleAddress == created.consoleAddress);
    Check("the users on the console, the guest included, and the NAT type", searched.userCount == 3 && searched.natType == 1);
    Check("the parameters with their types as ids", searched.attributes.size() == 2 && searched.attributes[0].id == 0 &&
                                                        searched.attributes[0].integer == 30 && searched.attributes[1].id == matchmaking::ATTRIBUTE_NULL);
    matchmaking::SearchResultReader results = run.client.GetResults();
    matchmaking::SearchResult result;
    Check("one session is found", results.ReadNext(&result));
    Check("the session's id, key and host", result.sessionId == session.sessionId && result.key == session.key &&
                                                Dump(result.hostAddress) == Dump(created.consoleAddress));
    Check("its slots", result.slots.publicOpen == 7 && result.slots.privateOpen == 2 && result.slots.publicFilled == 1 && result.slots.privateFilled == 0);
    Check("its attributes", DescribeAttribute(result, 0) + ", " + DescribeAttribute(result, 1) + ", " + DescribeAttribute(result, 2),
          std::string("string Dust\0", 12) + ", integer 40, blob a1a2a3");
    Check("and no second session", !results.ReadNext(&result));

    // An update sends the counters and the changed attributes.
    attributes[0].changed = false;
    attributes[1] = MakeInteger(ATTRIBUTE_SKILL, 55);
    attributes[2].changed = false;
    matchmaking::Slots fuller = {.publicOpen = 5, .privateOpen = 2, .publicFilled = 3, .privateFilled = 0};
    Check("an update starts", run.client.StartUpdate(session.sessionId, fuller, attributes, world.now), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("the update is done", run.client.GetResult(), matchmaking::Result::DONE);
    const simulated::SeenMatchMessage updated = run.service.seen[2];
    Check("the update names the session", Dump(updated.sessionId), Dump(session.sessionId));
    Check("carries the new counters", updated.slots.publicOpen == 5 && updated.slots.publicFilled == 3);
    Check("and the one changed attribute", updated.attributes.size() == 1 && updated.attributes[0].id == ATTRIBUTE_SKILL &&
                                               updated.attributes[0].integer == 55);
    Check("its reply names the session again", run.client.GetSession().hasSession && run.client.GetSession().sessionId == session.sessionId);

    // Found by its id: one integer parameter with id 0, no attributes back.
    Check("a search by id starts", run.client.StartFind(session.sessionId, world.now), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("the search by id is done", run.client.GetResult(), matchmaking::Result::DONE);
    const simulated::SeenMatchMessage found = run.service.seen[3];
    Check("its query number is all ones", Hex(found.procedureIndex), "0xFFFFFFFF");
    Check("its one parameter is the id as an integer with id 0", found.attributes.size() == 1 && found.attributes[0].id == 0 &&
                                                                     found.attributes[0].integer == ReadLittleEndian<uint64_t>(session.sessionId, 0));
    results = run.client.GetResults();
    Check("the session is found with its new counters and no attributes", results.ReadNext(&result) && result.sessionId == session.sessionId &&
                                                                              result.slots.publicOpen == 5 && result.attributeCount == 0);

    // Deleted.
    Check("a delete starts", run.client.StartDelete(session.sessionId, world.now), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("the delete is done", run.client.GetResult(), matchmaking::Result::DONE);
    const simulated::SeenMatchMessage deleted = run.service.seen[4];
    Check("the delete went to the delete path", deleted.path, "/xmatch/xmatchhostdelete.srf");
    Check("as 16 bytes: the length, the id, the title", Dump(deleted.whole), "10000000" + Dump(session.sessionId) + "6400534d");
    Check("the service has no session left", run.service.sessions.empty());
    Check("the console no longer keeps the session", !run.client.IsKeptSession(session.sessionId));
    Check("an update of it is refused", run.client.StartUpdate(session.sessionId, fuller, attributes, world.now), matchmaking::Result::UNKNOWN_SESSION);
    Check("with the code for an invalid session, and no request", Hex(run.client.GetCode()) + " " + std::to_string(run.service.seen.size()),
          "0x80155100 5");
    Check("a second delete of it is refused the same way", run.client.StartDelete(session.sessionId, world.now) == matchmaking::Result::UNKNOWN_SESSION &&
                                                               run.client.GetCode() == 0x80155100 && run.service.seen.size() == 5);
    Check("a search by id finds nothing now", run.client.StartFind(session.sessionId, world.now), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    results = run.client.GetResults();
    Check("and is done without a result", run.client.GetResult() == matchmaking::Result::DONE && !results.ReadNext(&result));
    Check("the gateway refused no packet", world.gateway.refusedPackets, 0);
    Check("the sign-in is still established", run.logon.GetResult(), logon::Result::ESTABLISHED);
}

// A search for one session by its id with the reply in the caller's buffer.
void TestFindBuffer()
{
    MatchRun run;
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("a session is created", run.Create(), matchmaking::Result::DONE);
    matchmaking::SessionId id = run.client.GetSession().sessionId;
    Bytes small(matchmaking::HOST_REPLY_BYTES - 1);
    Check("a find with a buffer under the least", run.client.StartFind(id, small, run.console.world.now), matchmaking::Result::REQUEST_TOO_LARGE);
    Bytes reply(matchmaking::HOST_REPLY_BYTES);
    Check("a find with a buffer of the caller's starts", run.client.StartFind(id, reply, run.console.world.now), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    matchmaking::SearchResultReader results = run.client.GetResults();
    matchmaking::SearchResult found;
    Check("and finds the session", run.client.GetResult() == matchmaking::Result::DONE && results.ReadNext(&found) && found.sessionId == id);
    Check("whose record lies in that buffer", found.record.data() >= reply.data() && found.record.data() < reply.data() + reply.size());
    Check("it asked for the session by the find's query number", run.service.seen.back().procedureIndex, matchmaking::PROCEDURE_FIND_FROM_ID);
}

// The console keeps the ids of the last four sessions it created or updated.
void TestKeptSessions()
{
    MatchRun run;
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    std::vector<matchmaking::SessionId> ids;
    for (int index = 0; index < 5; index++) {
        Check("session " + std::to_string(index + 1) + " is created", run.Create(), matchmaking::Result::DONE);
        ids.push_back(run.client.GetSession().sessionId);
    }
    Check("after five creates the first session is no longer kept", !run.client.IsKeptSession(ids[0]) && run.client.IsKeptSession(ids[1]) &&
                                                                        run.client.IsKeptSession(ids[4]));
    Check("an update of the second starts", run.client.StartUpdate(ids[1], run.slots, {}, run.console.world.now), matchmaking::Result::RUNNING);
    static_cast<void>(run.Finish());
    Check("and is done", run.client.GetResult(), matchmaking::Result::DONE);
    Check("another create", run.Create(), matchmaking::Result::DONE);
    Check("drops the third, not the second that was just updated", !run.client.IsKeptSession(ids[2]) && run.client.IsKeptSession(ids[1]) &&
                                                                       run.client.IsKeptSession(ids[3]));
}

// What a request cannot be started with, and every way a request fails.
void TestFailures()
{
    {
        MatchRun run;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        std::array<Attribute, 1> attributes = {MakeInteger(0x00500001, 1)};
        Check("an id without a type", run.client.StartCreate(run.slots, attributes, run.console.world.now), matchmaking::Result::INVALID_ATTRIBUTE);
        Check("has its code", Hex(run.client.GetCode()), "0x80155102");
        Bytes large = MakeRun(700, 0);
        std::array<Attribute, 3> many = {MakeBlob(ATTRIBUTE_RULES, large), MakeBlob(ATTRIBUTE_RULES + 1, large), MakeBlob(ATTRIBUTE_RULES + 2, large)};
        Check("a message larger than the request buffer", run.client.StartCreate(run.slots, many, run.console.world.now),
              matchmaking::Result::REQUEST_TOO_LARGE);
        Check("nothing was sent", run.console.server.segments.empty());
    }
    {
        MatchRun run;
        run.service.status = 500;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a reply with status 500", run.Create(), matchmaking::Result::SERVICE_FAILED);
        Check("is a server error", Hex(run.client.GetCode()), "0x8015511E");
        Check("no session is named or kept", !run.client.GetSession().hasSession);
        Check("the sign-in goes on", run.logon.GetResult(), logon::Result::ESTABLISHED);
    }
    {
        MatchRun run;
        run.service.status = 500;
        run.service.extraHeaders = {"X-Err: 80155101"};
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a failure the service names", run.Create(), matchmaking::Result::SERVICE_FAILED);
        Check("is the request's code", Hex(run.client.GetCode()), "0x80155101");
    }
    {
        MatchRun run;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a session is created", run.Create(), matchmaking::Result::DONE);
        matchmaking::SessionId id = run.client.GetSession().sessionId;
        run.service.sessions.clear();
        Check("an update of a session the service has lost", run.client.StartUpdate(id, run.slots, {}, run.console.world.now), matchmaking::Result::RUNNING);
        static_cast<void>(run.Finish());
        Check("fails with the service's code", run.client.GetResult() == matchmaking::Result::SERVICE_FAILED && run.client.GetCode() == 0x80155100);
    }
    {
        MatchRun run;
        run.service.emptyHostReply = true;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a create answered without a body", run.Create(), matchmaking::Result::DONE);
        Check("names no session", !run.client.GetSession().hasSession);
    }
    {
        MatchRun run;
        run.service.alterBody = [](Bytes *body) {
            body->resize(23);
        };
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a create's reply of 23 bytes", run.Create(), matchmaking::Result::REPLY_REFUSED);
        Check("is a server error", Hex(run.client.GetCode()), "0x8015511E");
    }
    {
        MatchRun run;
        run.service.alterBody = [](Bytes *body) {
            body->clear();
        };
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Bytes reply(1000);
        Check("a search starts", run.client.StartSearch(1, {}, 10, reply, run.console.world.now), matchmaking::Result::RUNNING);
        static_cast<void>(run.Finish());
        Check("a search answered without a body fails", run.client.GetResult(), matchmaking::Result::SERVICE_FAILED);
        Check("as a server error", Hex(run.client.GetCode()), "0x8015511E");
        matchmaking::SearchResult result;
        matchmaking::SearchResultReader results = run.client.GetResults();
        Check("and has no results", !results.ReadNext(&result));
    }
    {
        MatchRun run;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a session is created", run.Create(), matchmaking::Result::DONE);
        Bytes small(279);
        Check("a search with a reply buffer under 280 bytes is refused", run.client.StartSearch(1, {}, 10, small, run.console.world.now),
              matchmaking::Result::REQUEST_TOO_LARGE);
        for (int index = 0; index < 3; index++)
            Check("another session is created", run.Create(), matchmaking::Result::DONE);
        Bytes reply(280);
        Check("a search with a reply buffer of 280 bytes starts", run.client.StartSearch(1, {}, 10, reply, run.console.world.now),
              matchmaking::Result::RUNNING);
        static_cast<void>(run.Finish());
        Check("a reply longer than its buffer is cut and the search is done", run.client.GetResult() == matchmaking::Result::DONE &&
                                                                                  run.client.GetCall().IsReplyCut());
        matchmaking::SearchResultReader results = run.client.GetResults();
        matchmaking::SearchResult result;
        int whole = 0;
        while (results.ReadNext(&result))
            whole++;
        Check("its results are the records that lie whole inside the buffer", whole, (280 - 12) / 84);
    }
    {
        MatchRun run;
        run.console.server.answer = nullptr;
        run.console.server.closeAfterReply = false;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a create starts", run.client.StartCreate(run.slots, {}, run.console.world.now), matchmaking::Result::RUNNING);
        Milliseconds elapsed = run.Finish();
        Check("a service that does not reply fails the request", run.client.GetResult(), matchmaking::Result::REQUEST_FAILED);
        Check("after 30 s with the time-out's code", std::to_string(elapsed.count()) + " " + Hex(run.client.GetCode()), "30100 0x800705B4");
        Check("the sign-in goes on", run.logon.GetResult(), logon::Result::ESTABLISHED);
    }
    {
        MatchRun run;
        run.console.server.silent = true;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Bytes reply(1000);
        Check("a search starts", run.client.StartSearch(1, {}, 10, reply, run.console.world.now), matchmaking::Result::RUNNING);
        Milliseconds elapsed = run.Finish();
        Check("a port that does not answer fails the request after 20 s", std::to_string(elapsed.count()) + " " + Hex(run.client.GetCode()),
              "20100 0x8007274C");
    }
    {
        MatchRun run;
        run.console.wanted.clear();
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a sign-in that did not ask for matchmaking", run.Create(), matchmaking::Result::SERVICE_UNAVAILABLE);
        Check("sends no request", run.console.server.segments.empty());
    }
    {
        MatchRun run;
        Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
        Check("a create starts", run.client.StartCreate(run.slots, {}, run.console.world.now), matchmaking::Result::RUNNING);
        run.client.Cancel();
        Check("a cancelled request leaves the client idle", run.client.GetResult(), matchmaking::Result::IDLE);
        Check("and the next one starts", run.Create(), matchmaking::Result::DONE);
    }
}

// The service's delay between requests of one kind holds the next of that kind back, not one of another kind.
void TestDelay()
{
    MatchRun run;
    run.service.extraHeaders = {"X-Delay: 2000"};
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("a session is created", run.Create(), matchmaking::Result::DONE);
    size_t requests = run.console.server.requests.size();
    Bytes reply(1000);
    Check("a search right after it starts", run.client.StartSearch(1, {}, 10, reply, run.console.world.now), matchmaking::Result::RUNNING);
    Milliseconds elapsed = run.Finish();
    Check("and is not held back by the create's delay", elapsed.count() < 1000 && run.console.server.requests.size() == requests + 1);
    Check("a second create starts", run.client.StartCreate(run.slots, {}, run.console.world.now), matchmaking::Result::RUNNING);
    for (int frame = 0; frame < 5; frame++)
        run.Step();
    Check("inside the delay it is not sent", run.console.server.requests.size(), requests + 1);
    elapsed = run.Finish();
    Check("once the delay has passed it is sent and answered", run.client.GetResult() == matchmaking::Result::DONE &&
                                                                   run.console.server.requests.size() == requests + 2);
    run.service.extraHeaders = {"X-Delay: 60000", "X-DelayFlags: 22"};
    Bytes found(1000);
    Check("a search is answered with the fail flag", run.client.StartSearch(1, {}, 10, found, run.console.world.now) == matchmaking::Result::RUNNING &&
                                                         run.Finish().count() > 0 && run.client.GetResult() == matchmaking::Result::DONE);
    Check("the next search inside the delay fails", run.client.StartSearch(1, {}, 10, found, run.console.world.now), matchmaking::Result::THROTTLED);
    Check("with the throttle's code", Hex(run.client.GetCode()), "0x80150011");
}

// Frames with a client that has nothing under way make no heap allocation.
void TestSteadyFrames()
{
    MatchRun run;
    Check("the sign-in is established", run.console.SignIn(run.logon), logon::Result::ESTABLISHED);
    Check("a session is created", run.Create(), matchmaking::Result::DONE);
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
    TestSessionLife();
    TestKeptSessions();
    TestFindBuffer();
    TestFailures();
    TestDelay();
    TestSteadyFrames();
    std::printf("online_matchmaking_host: done, %d passed, %d failed\n", checks - failures, failures);
    return failures;
}
