// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The security gateway's packet layer on the build machine (src/online/gateway): a console and a test gateway run the
// key exchange and derive the same keys; the derived keys and sealed packets equal values computed independently
// (Python's hmac and OpenSSL's DES); packets of every type cross in both directions; the replay window refuses repeats
// and far jumps; sealing and opening a packet takes no memory from the heap; and every parser refuses tampered, cut
// and random input without reading past it. Each check prints
// "online_gateway_host: PASS name" or "online_gateway_host: FAIL name" with what it got; the exit status is the number
// of failures.

#include "online/gateway/gateway.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <string_view>
#include <vector>
#include <xodk/crypto/cipher.hpp>
#include <xodk/crypto/hash.hpp>

using namespace xodk::online::gateway;
using xodk::crypto::cipher::BlockCipher;
namespace hash = xodk::crypto::hash;

namespace {

int passes = 0;
int failures = 0;

// How often the process took memory from the heap: through operator new, and through the C library's malloc and
// calloc, which the Makefile has the linker route here (--wrap), so that what Mbed TLS allocates counts as well.
size_t allocationCount = 0;

}  // namespace

extern "C" void *__real_malloc(size_t size);
extern "C" void *__real_calloc(size_t count, size_t size);

extern "C" void *__wrap_malloc(size_t size)
{
    allocationCount++;
    return __real_malloc(size);
}

extern "C" void *__wrap_calloc(size_t count, size_t size)
{
    allocationCount++;
    return __real_calloc(count, size);
}

void *operator new(size_t size)
{
    void *memory = __wrap_malloc(size != 0 ? size : 1);
    if (memory == nullptr)
        throw std::bad_alloc();
    return memory;
}

void operator delete(void *memory) noexcept
{
    std::free(memory);
}

void operator delete(void *memory, size_t) noexcept
{
    std::free(memory);
}

namespace {

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    if (got == wanted) {
        passes++;
        std::printf("online_gateway_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("online_gateway_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

void Check(const std::string &name, Result got, Result wanted)
{
    Check(name, DescribeResult(got), DescribeResult(wanted));
}

using Bytes = std::vector<std::byte>;

std::string FormatHex(std::span<const std::byte> bytes)
{
    return hash::FormatDigestHex(bytes);
}

Bytes ParseHex(std::string_view text)
{
    Bytes bytes;
    for (size_t position = 0; position + 1 < text.size(); position += 2)
        bytes.push_back(static_cast<std::byte>(std::stoi(std::string(text.substr(position, 2)), nullptr, 16)));
    return bytes;
}

// A linear congruential sequence: test data and the tests' stand-in for random bytes.
class Sequence {
public:
    explicit Sequence(uint32_t seed) : value(seed) {}

    uint32_t Next()
    {
        value = value * 1103515245 + 12345;
        return value >> 16;
    }

    void Fill(std::span<std::byte> bytes)
    {
        for (std::byte &item : bytes)
            item = static_cast<std::byte>(Next());
    }

private:
    uint32_t value;
};

Bytes MakeData(size_t size, uint32_t seed)
{
    Bytes data(size);
    Sequence(seed).Fill(data);
    return data;
}

uint16_t ReadWord(std::span<const std::byte> bytes, size_t offset)
{
    return static_cast<uint16_t>(static_cast<uint16_t>(bytes[offset]) | (static_cast<uint16_t>(bytes[offset + 1]) << 8));
}

void WriteWord(std::span<std::byte> bytes, size_t offset, uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xFF);
    bytes[offset + 1] = static_cast<std::byte>(value >> 8);
}

// Adds a key-exchange entry to a message under construction.
void AppendEntry(Bytes *message, uint16_t type, std::span<const std::byte> body)
{
    size_t start = message->size();
    message->resize(start + ENTRY_HEADER_BYTES);
    WriteWord(*message, start, type);
    WriteWord(*message, start + 2, static_cast<uint16_t>(ENTRY_HEADER_BYTES + body.size()));
    message->insert(message->end(), body.begin(), body.end());
}

// --- The outer datagram

// A payload's first four bytes and its length give its kind.
void TestDatagramKinds()
{
    Bytes exchange(4);
    Check("four zero bytes are a key-exchange message", InspectDatagram(exchange).kind == DatagramKind::KEY_EXCHANGE);
    Check("three bytes are invalid", InspectDatagram(std::span(exchange).first(3)).kind == DatagramKind::INVALID);
    Bytes packet(16);
    packet[0] = std::byte{0x83};
    packet[2] = std::byte{0x34};
    DatagramHeader header = InspectDatagram(packet);
    SecurityIndex wantedIndex{};
    wantedIndex[2] = std::byte{0x34};
    Check("a protected packet's flags and index",
          header.kind == DatagramKind::PROTECTED && header.packetType == 3 && header.padBytes == 4 && header.index == wantedIndex);
    Check("a protected packet under 16 bytes is invalid", InspectDatagram(std::span(packet).first(15)).kind == DatagramKind::INVALID);
    packet[2] = std::byte{0};
    Check("index 0 with a type is a broadcast", InspectDatagram(packet).kind == DatagramKind::BROADCAST);
    packet[0] = std::byte{0x80};
    Check("index 0 with pad bytes and no type is invalid", InspectDatagram(packet).kind == DatagramKind::INVALID);
}

// The entry chain must fill the message exactly.
void TestEntryChain()
{
    Bytes chain;
    AppendEntry(&chain, 0x5886, MakeData(5, 1));
    AppendEntry(&chain, 0x5881, {});
    Check("a chain of two entries is well-formed", EntryReader::IsWellFormed(chain));
    EntryReader reader(chain);
    Entry first;
    Entry second;
    Entry third;
    Check("the entries read back", reader.ReadNext(&first) == ReadStep::ITEM && first.type == 0x5886 && first.body.size() == 5 &&
                                       reader.ReadNext(&second) == ReadStep::ITEM && second.type == 0x5881 && second.body.empty() &&
                                       reader.ReadNext(&third) == ReadStep::END);
    Check("an empty chain is well-formed", EntryReader::IsWellFormed({}));
    bool cutRefused = true;
    for (size_t size = 1; size < chain.size(); size++) {
        if (size != 9)
            cutRefused = cutRefused && !EntryReader::IsWellFormed(std::span(chain).first(size));
    }
    Check("a chain cut inside an entry is refused", cutRefused);
    WriteWord(chain, 2, 3);
    Check("an entry length under 4 is refused", !EntryReader::IsWellFormed(chain));
    WriteWord(chain, 2, 14);
    Check("an entry length past the end is refused", !EntryReader::IsWellFormed(chain));
}

// --- Diffie-Hellman

PrivateValue MakePrivateValue(uint32_t seed)
{
    PrivateValue value;
    Sequence(seed).Fill(value);
    return value;
}

// Small exponents give powers of two below the prime; two ends reach the same secret; degenerate values are refused.
void TestGroup()
{
    PrivateValue ten{};
    ten[0] = std::byte{10};
    PublicValue power;
    PublicValue wanted{};
    wanted[1] = std::byte{4};
    Check("2 to the power of 10 is 1024, least significant byte first", ComputePublicValue(ten, &power) && power == wanted);

    PrivateValue firstPrivate = MakePrivateValue(11);
    PrivateValue secondPrivate = MakePrivateValue(12);
    PublicValue firstPublic;
    PublicValue secondPublic;
    SharedSecret firstSecret;
    SharedSecret secondSecret;
    bool computed = ComputePublicValue(firstPrivate, &firstPublic) && ComputePublicValue(secondPrivate, &secondPublic) &&
                    ComputeSharedSecret(firstPrivate, secondPublic, &firstSecret) == Result::SUCCESS &&
                    ComputeSharedSecret(secondPrivate, firstPublic, &secondSecret) == Result::SUCCESS;
    Check("both ends compute the same shared secret", computed && firstSecret == secondSecret && firstPublic != secondPublic);
    Check("random public values are valid", IsValidPublicValue(firstPublic) && IsValidPublicValue(secondPublic));

    PublicValue value{};
    Check("public value 0 is refused", !IsValidPublicValue(value));
    value[0] = std::byte{1};
    Check("public value 1 is refused", !IsValidPublicValue(value));
    value[0] = std::byte{2};
    Check("public value 2 is accepted", IsValidPublicValue(value));
    // The prime's lowest and highest 64 bits are ones, so the prime minus 1 ends in 0xFE on the wire's first byte.
    Bytes prime = ParseHex("ffffffffffffffff20363aa6e9424cf4c67e5e6276b585e445c2516d6d35e14f37145ff26d0a2b301b433acdb31995ef"
                           "dd04348e79084a51229b133ba6be0b0274cc678a084e0229d11cdc808b62c6c434c26821a2da0fc9ffffffffffffffff");
    std::copy(prime.begin(), prime.end(), value.begin());
    Check("the prime is refused", !IsValidPublicValue(value));
    value[0] = std::byte{0xFE};
    Check("the prime minus 1 is refused", !IsValidPublicValue(value));
    value[0] = std::byte{0xFD};
    Check("the prime minus 2 is accepted", IsValidPublicValue(value));
    value.fill(std::byte{0xFF});
    Check("a value above the prime is refused", !IsValidPublicValue(value));
    SharedSecret secret;
    value = {};
    value[0] = std::byte{1};
    Check("no shared secret from public value 1", ComputeSharedSecret(firstPrivate, value, &secret), Result::INVALID_PUBLIC_VALUE);
}

// --- Key derivation

// The key, secret and nonces of the independently computed vectors: bytes 0..15, a secret whose first byte (0xFE) wraps
// when 2 is added, and nonces 0x10.. and 0x20...
struct ReferenceInputs {
    Bytes key;
    Bytes secret;
    Nonce initiatorNonce;
    Nonce responderNonce;
};

ReferenceInputs MakeReferenceInputs()
{
    ReferenceInputs inputs;
    for (size_t position = 0; position < 16; position++)
        inputs.key.push_back(static_cast<std::byte>(position));
    inputs.secret.push_back(std::byte{0xFE});
    for (size_t position = 1; position < GROUP_BYTES; position++)
        inputs.secret.push_back(static_cast<std::byte>((position * 7 + 3) & 0xFF));
    for (size_t position = 0; position < NONCE_BYTES; position++) {
        inputs.initiatorNonce[position] = static_cast<std::byte>(0x10 + position);
        inputs.responderNonce[position] = static_cast<std::byte>(0x20 + position);
    }
    return inputs;
}

SessionKeys DeriveReferenceKeys()
{
    ReferenceInputs inputs = MakeReferenceInputs();
    SessionKeys keys;
    if (!DeriveSessionKeys(inputs.key, inputs.secret, inputs.initiatorNonce, inputs.responderNonce, &keys))
        failures++;
    return keys;
}

// The six keys equal the values computed with Python's hmac from the same inputs.
void TestKeyDerivation()
{
    SessionKeys keys = DeriveReferenceKeys();
    Check("initiator authentication key", FormatHex(keys.initiatorToResponder.authenticationKey), "071b2062db3bedcd8debe34279c24113");
    Check("initiator cipher key, with odd parity", FormatHex(keys.initiatorToResponder.cipherKey), "610b4680a45134d94ce301b089d3f81946c88ab94f4ac419");
    Check("initiator vector base", FormatHex(keys.initiatorToResponder.vectorBase), "6495adccf8b9eedb");
    Check("responder authentication key", FormatHex(keys.responderToInitiator.authenticationKey), "e97267978e48a965dbbeb7f86906ef81");
    Check("responder cipher key, with odd parity", FormatHex(keys.responderToInitiator.cipherKey), "01c1d90dd5c2a2074a678f26312ff8510e0b5770342c8a70");
    Check("responder vector base", FormatHex(keys.responderToInitiator.vectorBase), "67d6ef003c5d238b");
    Check("DES uses the first 8 key bytes, triple DES all 24", GetCipherKey(keys.initiatorToResponder, BlockCipher::DES).size() == 8 &&
                                                                   GetCipherKey(keys.initiatorToResponder, BlockCipher::TRIPLE_DES).size() == 24);

    ReferenceInputs inputs = MakeReferenceInputs();
    SessionKeys other;
    inputs.responderNonce[7] ^= std::byte{1};
    Check("another nonce gives other keys",
          DeriveSessionKeys(inputs.key, inputs.secret, inputs.initiatorNonce, inputs.responderNonce, &other) && other != keys);
    Bytes shortSecret = MakeData(16, 3);
    Check("a 16-byte secret is taken", DeriveSessionKeys(inputs.key, shortSecret, inputs.initiatorNonce, inputs.responderNonce, &other));
    Check("an empty secret is refused", !DeriveSessionKeys(inputs.key, {}, inputs.initiatorNonce, inputs.responderNonce, &other));
    Bytes longSecret(MAXIMUM_SECRET_BYTES + 1);
    Check("a secret that is too long is refused", !DeriveSessionKeys(inputs.key, longSecret, inputs.initiatorNonce, inputs.responderNonce, &other));
}

// --- The key exchange

// One exchange between a console and a test gateway, with everything both ends hold.
struct TestExchange {
    Bytes gatewayKey;
    PrivateValue consolePrivate{};
    PrivateValue gatewayPrivate{};
    InitiatorFields initiator;
    ResponderFields responder;
    Bytes request;            // the initiator message
    Bytes response;           // the responder message
    size_t responseHeadSize = 0;  // the response without its AP-REP entry
    SessionKeys gatewayKeys;
    ExchangeChecksum subkey{};
};

// The AP-REQ size that gives the message its usual parts: an 821-byte entry and a 387-byte padding entry.
constexpr size_t TYPICAL_REQUEST_BYTES = 817;
// The AP-REP size that gives a 124-byte entry.
constexpr size_t TYPICAL_REPLY_BYTES = 120;

// The response's AP-REP stand-in (the layer treats it as opaque) and the subkey a real one would carry.
void FinishResponse(TestExchange *exchange)
{
    exchange->response.resize(exchange->responseHeadSize + ENTRY_HEADER_BYTES + TYPICAL_REPLY_BYTES);
    size_t size = exchange->responseHeadSize;
    Bytes reply = MakeData(TYPICAL_REPLY_BYTES, 77);
    if (AppendKerberosReply(reply, exchange->response, &size) != Result::SUCCESS || size != exchange->response.size())
        failures++;
    std::span<const std::byte> authenticated = std::span(exchange->response).first(exchange->responseHeadSize).subspan(EXCHANGE_MARKER_BYTES);
    exchange->subkey = ComputeExchangeChecksum(exchange->gatewayKey, authenticated);
}

// Runs the console's first half and the gateway's whole part. challenge is a challenge entry's body, or empty.
TestExchange RunExchange(uint16_t cipherChoice, std::span<const std::byte> challenge)
{
    TestExchange exchange;
    exchange.gatewayKey = MakeData(16, 21);
    exchange.consolePrivate = MakePrivateValue(22);
    exchange.gatewayPrivate = MakePrivateValue(23);

    // The console: the head, the checksum for its AP-REQ, the message.
    InitiatorFields &initiator = exchange.initiator;
    initiator.logonGateway = true;
    initiator.initiatorIndex = {std::byte{0}, std::byte{0x12}, std::byte{0x34}, std::byte{0x05}};
    Sequence(24).Fill(initiator.initiatorNonce);
    initiator.userSlots = {MakeUserSlot(0, 0), std::byte{0}, MakeUserSlot(1, 1), std::byte{0}};
    if (!ComputePublicValue(exchange.consolePrivate, &initiator.publicValue))
        failures++;
    InitiatorHead head = BuildInitiatorHead(initiator);
    ExchangeChecksum requestChecksum = ComputeExchangeChecksum(exchange.gatewayKey, head);
    Bytes apRequest = MakeData(TYPICAL_REQUEST_BYTES, 25);
    Bytes padding = MakeData(GetInitiatorPaddingBytes(apRequest.size()), 26);
    exchange.request.resize(FULL_DATAGRAM_BYTES);
    size_t requestSize = 0;
    if (BuildInitiatorMessage(head, apRequest, padding, exchange.request, &requestSize) != Result::SUCCESS)
        failures++;
    exchange.request.resize(requestSize);

    // The gateway: reads the message, checks what the AP-REQ's checksum would be, derives the keys and answers.
    InitiatorMessage received;
    if (ParseInitiatorMessage(exchange.request, &received) != Result::SUCCESS ||
        ComputeExchangeChecksum(exchange.gatewayKey, received.authenticatedBytes) != requestChecksum)
        failures++;
    ResponderFields &responder = exchange.responder;
    responder.cipherChoice = cipherChoice;
    responder.initiatorIndex = received.fields.initiatorIndex;
    responder.responderIndex = {std::byte{0}, std::byte{0xAB}, std::byte{0xCD}, std::byte{0xEF}};
    responder.initiatorNonce = received.fields.initiatorNonce;
    Sequence(27).Fill(responder.responderNonce);
    Sequence(28).Fill(responder.console.identification);
    responder.console.publicAddress = {std::byte{203}, std::byte{0}, std::byte{113}, std::byte{9}};
    responder.console.publicPort = 40123;
    responder.console.lossTimeoutSeconds = 45;
    responder.console.pulsePeriodSeconds = 5;
    responder.integrityChallenge = challenge;
    SharedSecret secret;
    if (!ComputePublicValue(exchange.gatewayPrivate, &responder.publicValue) ||
        ComputeSharedSecret(exchange.gatewayPrivate, received.fields.publicValue, &secret) != Result::SUCCESS ||
        !DeriveSessionKeys(exchange.gatewayKey, secret, responder.initiatorNonce, responder.responderNonce, &exchange.gatewayKeys))
        failures++;
    exchange.response.resize(4096);
    if (BuildResponderHead(responder, exchange.gatewayKeys.responderToInitiator, exchange.response, &exchange.responseHeadSize) != Result::SUCCESS)
        failures++;
    FinishResponse(&exchange);
    return exchange;
}

// The console's second half on a response: the parse, then the completion with the AP-REP's subkey.
Result ReceiveResponse(const TestExchange &exchange, std::span<const std::byte> response, const ExchangeChecksum &subkey, Association *association)
{
    ResponderMessage message;
    Result parsed = ParseResponderMessage(response, exchange.initiator.initiatorIndex, exchange.initiator.initiatorNonce,
                                          exchange.initiator.logonGateway, &message);
    if (parsed != Result::SUCCESS)
        return parsed;
    return CompleteExchange(message, exchange.gatewayKey, exchange.consolePrivate, subkey, association);
}

Result ReceiveResponse(const TestExchange &exchange, Association *association)
{
    return ReceiveResponse(exchange, exchange.response, exchange.subkey, association);
}

// The initiator message has the size and the clear layout of a real one: 4 + 24 + 100 + 821 + 387 = 1336 bytes.
void TestInitiatorLayout()
{
    TestExchange exchange = RunExchange(CIPHER_CHOICE_TRIPLE_DES, {});
    std::span<const std::byte> request = exchange.request;
    Check("the initiator message is 1336 bytes", std::to_string(request.size()), "1336");
    Check("it starts with four zero bytes", InspectDatagram(request).kind == DatagramKind::KEY_EXCHANGE);
    Check("initiator entry: type 0x5802, length 24, at offset 4", ReadWord(request, 0x004) == 0x5802 && ReadWord(request, 0x006) == 24);
    Check("zero word at 0x008, sign-in flag 1 at 0x00A", ReadWord(request, 0x008) == 0 && ReadWord(request, 0x00A) == 1);
    Check("the initiator's index at 0x00C", std::ranges::equal(request.subspan(0x00C, 4), exchange.initiator.initiatorIndex));
    Check("the nonce at 0x010", std::ranges::equal(request.subspan(0x010, 8), exchange.initiator.initiatorNonce));
    Check("the user slots at 0x018", FormatHex(request.subspan(0x018, 4)), "20006100");
    Check("public-value entry: type 0x5880, length 100, at 0x01C", ReadWord(request, 0x01C) == 0x5880 && ReadWord(request, 0x01E) == 100);
    Check("the public value at 0x020", std::ranges::equal(request.subspan(0x020, 96), exchange.initiator.publicValue));
    Check("AP-REQ entry: type 0x5882, length 821, at 0x080", ReadWord(request, 0x080) == 0x5882 && ReadWord(request, 0x082) == 821);
    Check("the AP-REQ at 0x084", std::ranges::equal(request.subspan(0x084, TYPICAL_REQUEST_BYTES), MakeData(TYPICAL_REQUEST_BYTES, 25)));
    size_t paddingOffset = 0x084 + TYPICAL_REQUEST_BYTES;
    Check("padding entry: type 0x5886, length 387, to the end", ReadWord(request, paddingOffset) == 0x5886 && ReadWord(request, paddingOffset + 2) == 387 &&
                                                                    paddingOffset + 387 == request.size());

    InitiatorMessage parsed;
    Check("a gateway reads it back", ParseInitiatorMessage(request, &parsed), Result::SUCCESS);
    Check("with every field", parsed.fields.logonGateway && parsed.fields.initiatorIndex == exchange.initiator.initiatorIndex &&
                                  parsed.fields.initiatorNonce == exchange.initiator.initiatorNonce &&
                                  parsed.fields.userSlots == exchange.initiator.userSlots &&
                                  parsed.fields.publicValue == exchange.initiator.publicValue && parsed.apRequest.size() == TYPICAL_REQUEST_BYTES &&
                                  parsed.paddingBytes == 383 && parsed.authenticatedBytes.size() == INITIATOR_HEAD_BYTES);

    InitiatorFields other = exchange.initiator;
    other.logonGateway = false;
    Check("another gateway's flag is 0", ReadWord(BuildInitiatorHead(other), 6) == 0);
}

// The padding entry appears only when its four header bytes fit, and the message is never cut.
void TestInitiatorSizes()
{
    InitiatorHead head = BuildInitiatorHead(RunExchange(CIPHER_CHOICE_TRIPLE_DES, {}).initiator);
    Bytes padding = MakeData(FULL_DATAGRAM_BYTES, 31);
    Bytes output(2000);
    struct Case {
        size_t requestBytes;
        size_t wantedSize;
        size_t wantedPadding;
    };
    bool sizesRight = true;
    // Up to three bytes short of the full size no padding entry fits: the message is then 1333 to 1335 bytes.
    for (Case item : {Case{1, 1336, 1199}, Case{1199, 1336, 1}, Case{1200, 1336, 0}, Case{1201, 1333, 0}, Case{1203, 1335, 0}, Case{1204, 1336, 0},
                      Case{1500, 1632, 0}}) {
        size_t size = 0;
        Bytes request = MakeData(item.requestBytes, 32);
        InitiatorMessage parsed;
        bool right = BuildInitiatorMessage(head, request, padding, output, &size) == Result::SUCCESS;
        right = right && ParseInitiatorMessage(std::span(output).first(size), &parsed) == Result::SUCCESS && parsed.apRequest.size() == item.requestBytes;
        right = right && size == item.wantedSize && parsed.paddingBytes == item.wantedPadding;
        right = right && GetInitiatorPaddingBytes(item.requestBytes) == item.wantedPadding;
        sizesRight = sizesRight && right;
    }
    Check("messages are padded to 1336 bytes where a padding entry fits", sizesRight);
    size_t size = 0;
    Bytes request = MakeData(100, 33);
    Check("too little padding is refused", BuildInitiatorMessage(head, request, std::span(padding).first(10), output, &size), Result::INVALID_PARAMETER);
    Check("an output that is too small is refused", BuildInitiatorMessage(head, request, padding, std::span(output).first(1335), &size),
          Result::BUFFER_TOO_SMALL);
    Check("an empty AP-REQ is refused", BuildInitiatorMessage(head, {}, padding, output, &size), Result::INVALID_PARAMETER);
}

// A gateway refuses initiator messages that are cut, reordered or carry a degenerate public value.
void TestInitiatorParser()
{
    TestExchange exchange = RunExchange(CIPHER_CHOICE_TRIPLE_DES, {});
    InitiatorMessage parsed;
    // Cut right after the AP-REQ entry the message is whole, only unpadded.
    size_t unpaddedSize = EXCHANGE_MARKER_BYTES + INITIATOR_HEAD_BYTES + ENTRY_HEADER_BYTES + TYPICAL_REQUEST_BYTES;
    bool cutRefused = true;
    for (size_t size = 0; size < exchange.request.size(); size++) {
        Result result = ParseInitiatorMessage(std::span(exchange.request).first(size), &parsed);
        cutRefused = cutRefused && (result == Result::SUCCESS) == (size == unpaddedSize);
    }
    Check("every initiator message cut inside an entry is refused", cutRefused);

    Bytes changed = exchange.request;
    changed[0] = std::byte{1};
    Check("a first dword that is not 0 is another kind of packet", ParseInitiatorMessage(changed, &parsed), Result::UNEXPECTED_MESSAGE);
    changed = exchange.request;
    WriteWord(changed, 0x004, 0x5800);
    Check("another first entry is another message", ParseInitiatorMessage(changed, &parsed), Result::UNEXPECTED_MESSAGE);
    changed = exchange.request;
    std::fill_n(changed.begin() + 0x020, 96, std::byte{0});
    Check("public value 0 is refused", ParseInitiatorMessage(changed, &parsed), Result::INVALID_PUBLIC_VALUE);
    changed = exchange.request;
    WriteWord(changed, 0x080, 0x5886);
    Check("a message without an AP-REQ is refused", ParseInitiatorMessage(changed, &parsed), Result::MALFORMED);
    changed = exchange.request;
    AppendEntry(&changed, ENTRY_PADDING, {});
    Check("a second padding entry is refused", ParseInitiatorMessage(changed, &parsed), Result::MALFORMED);
}

// The console and the gateway derive the same keys, and the console learns what the gateway told it.
void TestExchangeCompletes()
{
    for (uint16_t choice : {CIPHER_CHOICE_TRIPLE_DES, CIPHER_CHOICE_DES}) {
        std::string label = choice == CIPHER_CHOICE_DES ? " (DES)" : " (triple DES)";
        TestExchange exchange = RunExchange(choice, {});
        Check("the responder message is 4 + 64 + 100 + 124 = 292 bytes" + label, std::to_string(exchange.response.size()), "292");
        Association association;
        Check("the console completes the exchange" + label, ReceiveResponse(exchange, &association), Result::SUCCESS);
        Check("both ends hold the same keys" + label, association.keys == exchange.gatewayKeys);
        Check("the two directions have different keys" + label, association.keys.initiatorToResponder != association.keys.responderToInitiator);
        Check("the chosen cipher" + label, association.cipher == (choice == CIPHER_CHOICE_DES ? BlockCipher::DES : BlockCipher::TRIPLE_DES));
        const ConsoleDescription &console = association.console;
        const ConsoleDescription &sent = exchange.responder.console;
        Check("the console's description arrives" + label,
              console.identification == sent.identification && console.publicAddress == sent.publicAddress && console.publicPort == 40123 &&
                  console.lossTimeoutSeconds == 45 && console.pulsePeriodSeconds == 5 && association.responderIndex == exchange.responder.responderIndex);
    }

    TestExchange exchange = RunExchange(CIPHER_CHOICE_TRIPLE_DES, {});
    std::span<const std::byte> response = exchange.response;
    Check("responder entry: type 0x5803, length 64, cipher choice at 0x00A",
          ReadWord(response, 0x004) == 0x5803 && ReadWord(response, 0x006) == 64 && ReadWord(response, 0x00A) == 2);
    Check("indexes at 0x00C and 0x010, nonces at 0x014 and 0x01C",
          std::ranges::equal(response.subspan(0x00C, 4), exchange.initiator.initiatorIndex) &&
              std::ranges::equal(response.subspan(0x010, 4), exchange.responder.responderIndex) &&
              std::ranges::equal(response.subspan(0x014, 8), exchange.initiator.initiatorNonce) &&
              std::ranges::equal(response.subspan(0x01C, 8), exchange.responder.responderNonce));
    Check("public-value entry at 0x044, AP-REP entry of 124 bytes last",
          ReadWord(response, 0x044) == 0x5880 && ReadWord(response, 0x046) == 100 && ReadWord(response, 0x0A8) == 0x5883 && ReadWord(response, 0x0AA) == 124);
    Check("the description does not travel in clear",
          std::search(response.begin(), response.end(), exchange.responder.console.identification.begin(), exchange.responder.console.identification.end()) ==
              response.end());

    // A choice word with both bits set means DES, whose key is the first third of the triple DES key.
    exchange.responder.cipherChoice = CIPHER_CHOICE_DES | CIPHER_CHOICE_TRIPLE_DES;
    size_t size = 0;
    Association association;
    bool rebuilt = BuildResponderHead(exchange.responder, exchange.gatewayKeys.responderToInitiator, exchange.response, &size) == Result::SUCCESS;
    FinishResponse(&exchange);
    Check("a choice of both ciphers is DES", rebuilt && ReceiveResponse(exchange, &association) == Result::SUCCESS && association.cipher == BlockCipher::DES);
}

// A response that is not the expected one, or not whole, is dropped.
void TestResponderParser()
{
    TestExchange exchange = RunExchange(CIPHER_CHOICE_TRIPLE_DES, {});
    Association association;
    ResponderMessage message;
    const SecurityIndex &index = exchange.initiator.initiatorIndex;
    const Nonce &nonce = exchange.initiator.initiatorNonce;

    bool cutRefused = true;
    for (size_t size = 0; size < exchange.response.size(); size++)
        cutRefused = cutRefused && ReceiveResponse(exchange, std::span(exchange.response).first(size), exchange.subkey, &association) != Result::SUCCESS;
    Check("every cut response is refused", cutRefused);

    SecurityIndex otherIndex = index;
    otherIndex[3] ^= std::byte{1};
    Check("a response for another index is refused", ParseResponderMessage(exchange.response, otherIndex, nonce, true, &message), Result::WRONG_SECURITY_INDEX);
    Nonce otherNonce = nonce;
    otherNonce[0] ^= std::byte{1};
    Check("a response to another nonce is refused", ParseResponderMessage(exchange.response, index, otherNonce, true, &message), Result::WRONG_NONCE);

    Bytes changed = exchange.response;
    changed[0x010] = std::byte{1};
    Check("a responder index whose first byte is not 0 is refused", ParseResponderMessage(changed, index, nonce, true, &message), Result::MALFORMED);
    std::fill_n(changed.begin() + 0x010, 4, std::byte{0});
    Check("responder index 0 is refused", ParseResponderMessage(changed, index, nonce, true, &message), Result::MALFORMED);
    changed = exchange.response;
    WriteWord(changed, 0x004, 0x5801);
    Check("another first entry is another message", ParseResponderMessage(changed, index, nonce, true, &message), Result::UNEXPECTED_MESSAGE);
    changed = exchange.response;
    std::fill_n(changed.begin() + 0x048, 96, std::byte{0});
    changed[0x048] = std::byte{1};
    Check("public value 1 is refused", ParseResponderMessage(changed, index, nonce, true, &message), Result::INVALID_PUBLIC_VALUE);
    changed = exchange.response;
    WriteWord(changed, 0x044, 0x5886);
    Check("a response without a public value is refused", ParseResponderMessage(changed, index, nonce, true, &message), Result::MALFORMED);
    changed = exchange.response;
    AppendEntry(&changed, ENTRY_PADDING, MakeData(8, 41));
    Check("an AP-REP that is not the last entry is refused", ParseResponderMessage(changed, index, nonce, true, &message), Result::MALFORMED);
    changed = exchange.response;
    WriteWord(changed, 0x0A8, 0x5886);
    Check("a response without an AP-REP is refused", ParseResponderMessage(changed, index, nonce, true, &message), Result::MALFORMED);

    // A responder entry shorter than 64 bytes, and a public value of the wrong size.
    Bytes shortEntry(4);
    AppendEntry(&shortEntry, ENTRY_GATEWAY_RESPONDER, std::span(exchange.response).subspan(8, 56));
    AppendEntry(&shortEntry, ENTRY_PUBLIC_VALUE, exchange.responder.publicValue);
    AppendEntry(&shortEntry, ENTRY_KERBEROS_REPLY, MakeData(20, 42));
    Check("a responder entry under 64 bytes is refused", ParseResponderMessage(shortEntry, index, nonce, true, &message), Result::MALFORMED);
    Bytes shortValue(4);
    AppendEntry(&shortValue, ENTRY_GATEWAY_RESPONDER, std::span(exchange.response).subspan(8, 60));
    AppendEntry(&shortValue, ENTRY_PUBLIC_VALUE, std::span(exchange.responder.publicValue).first(95));
    AppendEntry(&shortValue, ENTRY_KERBEROS_REPLY, MakeData(20, 42));
    Check("a public value that is not 96 bytes is refused", ParseResponderMessage(shortValue, index, nonce, true, &message), Result::MALFORMED);

    // A longer responder entry and an unknown entry are read past; the subkey covers them.
    Bytes longer(4);
    Bytes longBody(exchange.response.begin() + 8, exchange.response.begin() + 68);
    longBody.resize(72);
    AppendEntry(&longer, ENTRY_GATEWAY_RESPONDER, longBody);
    AppendEntry(&longer, 0x58F0, MakeData(12, 43));
    AppendEntry(&longer, ENTRY_PUBLIC_VALUE, exchange.responder.publicValue);
    size_t headSize = longer.size();
    AppendEntry(&longer, ENTRY_KERBEROS_REPLY, MakeData(20, 42));
    ExchangeChecksum subkey = ComputeExchangeChecksum(exchange.gatewayKey, std::span(longer).subspan(4, headSize - 4));
    Check("a longer responder entry and an unknown entry are accepted", ReceiveResponse(exchange, longer, subkey, &association), Result::SUCCESS);
}

// A response whose authentication, cipher choice or encrypted block is wrong is dropped.
void TestResponderAuthentication()
{
    TestExchange exchange = RunExchange(CIPHER_CHOICE_TRIPLE_DES, {});
    Association association;
    ExchangeChecksum wrongSubkey = exchange.subkey;
    wrongSubkey[19] ^= std::byte{0x80};
    Check("a wrong subkey is refused", ReceiveResponse(exchange, exchange.response, wrongSubkey, &association), Result::AUTHENTICATION_FAILED);

    // Every byte from the responder entry up to the AP-REP is authenticated.
    bool flipsRefused = true;
    for (size_t position = EXCHANGE_MARKER_BYTES; position < exchange.responseHeadSize; position++) {
        Bytes changed = exchange.response;
        changed[position] ^= std::byte{0x04};
        flipsRefused = flipsRefused && ReceiveResponse(exchange, changed, exchange.subkey, &association) != Result::SUCCESS;
    }
    Check("a change to any authenticated byte is refused", flipsRefused);

    // The gateway's own mistakes, under a right subkey.
    TestExchange noCipher = exchange;
    WriteWord(noCipher.response, 0x00A, 4);
    FinishResponse(&noCipher);
    Check("a response that chooses no known cipher is refused", ReceiveResponse(noCipher, &association), Result::UNSUPPORTED_CIPHER);

    TestExchange wrongKeys = exchange;
    size_t size = 0;
    bool rebuilt = BuildResponderHead(wrongKeys.responder, wrongKeys.gatewayKeys.initiatorToResponder, wrongKeys.response, &size) == Result::SUCCESS;
    FinishResponse(&wrongKeys);
    Check("a description encrypted under other keys is refused", rebuilt ? ReceiveResponse(wrongKeys, &association) : Result::INVALID_PARAMETER,
          Result::DECRYPTION_FAILED);

    TestExchange otherKey = exchange;
    otherKey.gatewayKey[0] ^= std::byte{1};
    Check("another service key fails the authentication", ReceiveResponse(otherKey, &association), Result::AUTHENTICATION_FAILED);

    ResponderFields fields = exchange.responder;
    fields.cipherChoice = 0;
    Bytes output(400);
    Check("the builder refuses a choice of no cipher", BuildResponderHead(fields, exchange.gatewayKeys.responderToInitiator, output, &size),
          Result::INVALID_PARAMETER);
    fields = exchange.responder;
    Check("the builder refuses a small output",
          BuildResponderHead(fields, exchange.gatewayKeys.responderToInitiator, std::span(output).first(167), &size), Result::BUFFER_TOO_SMALL);
}

// An authentic response with a console-integrity challenge is refused with its own result; a forged one is only dropped.
void TestIntegrityChallenge()
{
    // The entry's body is opaque to this layer: any bytes of a valid size serve.
    Bytes challenge = MakeData(MINIMUM_CHALLENGE_BYTES, 51);
    TestExchange exchange = RunExchange(CIPHER_CHOICE_TRIPLE_DES, challenge);
    Check("the response carries a challenge entry", ReadWord(exchange.response, 0x0A8) == 0x5887 && ReadWord(exchange.response, 0x0AA) == 0x11C);
    ResponderMessage message;
    Check("the parser reports the challenge", ParseResponderMessage(exchange.response, exchange.initiator.initiatorIndex, exchange.initiator.initiatorNonce,
                                                                    true, &message) == Result::SUCCESS &&
                                                  message.hasIntegrityChallenge);
    // Another gateway than the sign-in's cannot challenge: its entry is skipped and the exchange completes.
    Check("a challenge from another gateway is no challenge",
          ParseResponderMessage(exchange.response, exchange.initiator.initiatorIndex, exchange.initiator.initiatorNonce, false, &message) ==
                  Result::SUCCESS &&
              !message.hasIntegrityChallenge);
    Association other;
    Check("and its exchange completes", CompleteExchange(message, exchange.gatewayKey, exchange.consolePrivate, exchange.subkey, &other), Result::SUCCESS);
    Association association;
    association.responderIndex = {std::byte{9}, std::byte{9}, std::byte{9}, std::byte{9}};
    Check("an authentic challenge is refused", ReceiveResponse(exchange, &association), Result::INTEGRITY_CHALLENGE_REFUSED);
    Check("and no association comes of it", association.responderIndex == SecurityIndex{std::byte{9}, std::byte{9}, std::byte{9}, std::byte{9}});
    ExchangeChecksum wrongSubkey = exchange.subkey;
    wrongSubkey[0] ^= std::byte{1};
    Check("a challenge in an unauthenticated response is only dropped", ReceiveResponse(exchange, exchange.response, wrongSubkey, &association),
          Result::AUTHENTICATION_FAILED);

    TestExchange plain = RunExchange(CIPHER_CHOICE_TRIPLE_DES, {});
    Check("a response without the entry is not refused", ReceiveResponse(plain, &association), Result::SUCCESS);

    // An entry of the challenge's type whose size no challenge has is skipped like an unknown entry: the exchange
    // completes, the entry still under the response's HMAC.
    Check("challenge sizes", IsChallengeSize(0x118) && IsChallengeSize(0x918) && !IsChallengeSize(0x110) && !IsChallengeSize(0x920) &&
                                 !IsChallengeSize(0x11C) && !IsChallengeSize(0));
    for (size_t wrongBytes : {size_t{8}, MINIMUM_CHALLENGE_BYTES - 8, MINIMUM_CHALLENGE_BYTES + 4, MAXIMUM_CHALLENGE_BYTES + 8}) {
        Bytes wrongChallenge = MakeData(wrongBytes, 52);
        TestExchange wrong = RunExchange(CIPHER_CHOICE_TRIPLE_DES, wrongChallenge);
        ResponderMessage wrongMessage;
        bool skipped = ParseResponderMessage(wrong.response, wrong.initiator.initiatorIndex, wrong.initiator.initiatorNonce, true, &wrongMessage) ==
                           Result::SUCCESS &&
                       !wrongMessage.hasIntegrityChallenge;
        Check("a challenge entry of " + std::to_string(wrongBytes) + " bytes is skipped", skipped);
        Check("and the association is established", ReceiveResponse(wrong, &association), Result::SUCCESS);
    }
}

// --- Protected packets

constexpr SecurityIndex RECEIVER_INDEX = {std::byte{0}, std::byte{0x12}, std::byte{0x34}, std::byte{0x56}};

// The TCP SYN of the independently computed packets: ports 2000 and 80, one 4-byte option as data.
PacketContent MakeSynContent(std::span<const std::byte> option)
{
    PacketContent content;
    content.transport = Transport::TCP;
    content.sourcePort = 2000;
    content.destinationPort = 80;
    content.tcp.sequenceNumber = 0x11223344;
    content.tcp.dataOffset = 0x60;
    content.tcp.flags = 0x02;
    content.tcp.window = 0x4000;
    content.data = option;
    return content;
}

bool IsSameContent(const PacketContent &first, const PacketContent &second)
{
    bool sameHeader = first.transport == second.transport && first.sourcePort == second.sourcePort && first.destinationPort == second.destinationPort &&
                      first.tcp.sequenceNumber == second.tcp.sequenceNumber && first.tcp.acknowledgementNumber == second.tcp.acknowledgementNumber &&
                      first.tcp.dataOffset == second.tcp.dataOffset && first.tcp.flags == second.tcp.flags && first.tcp.window == second.tcp.window;
    return sameHeader && std::ranges::equal(first.data, second.data) && std::ranges::equal(first.voice, second.voice);
}

Bytes Seal(const DirectionKeys &keys, BlockCipher cipher, uint32_t sequenceNumber, const PacketContent &content)
{
    Bytes packet(MAXIMUM_PACKET_BYTES);
    size_t size = 0;
    if (SealPacket(keys, cipher, RECEIVER_INDEX, sequenceNumber, content, packet, &size) != Result::SUCCESS || size != MeasureSealedPacket(content))
        failures++;
    packet.resize(size);
    return packet;
}

// Sealed packets equal the bytes computed with Python's hmac and OpenSSL's DES from the reference keys.
void TestPacketVectors()
{
    SessionKeys keys = DeriveReferenceKeys();
    Bytes option = ParseHex("02040518");
    PacketContent syn = MakeSynContent(option);
    Check("a TCP SYN under triple DES, sequence number 1", FormatHex(Seal(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, 1, syn)),
          "83123456e87c7c8b7ba1bf051122334400000000600240000100c1acf873839e11b145de");
    Check("the same with a sequence number above 16 bits", FormatHex(Seal(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, 0x00030002, syn)),
          "83123456953de57129c654061122334400000000600240000200c2ad89b562412813905d");
    Check("the same under DES, sequence number 1", FormatHex(Seal(keys.initiatorToResponder, BlockCipher::DES, 1, syn)),
          "8312345678a85413cb349f8911223344000000006002400001005706395e649541b51244");

    Bytes packet = ParseHex("83123456e87c7c8b7ba1bf051122334400000000600240000100c1acf873839e11b145de");
    ReplayWindow window;
    Bytes plain(MAXIMUM_DATA_BYTES);
    OpenedPacket opened;
    Check("the reference packet opens", OpenPacket(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, &window, packet, plain, &opened), Result::SUCCESS);
    Check("with its content", opened.packetType == 3 && opened.sequenceNumber == 1 && IsSameContent(opened.content, syn));
}

// The sizes of the packets a sign-in exchanges.
void TestPacketSizes()
{
    SessionKeys keys = DeriveReferenceKeys();
    Bytes pulse(4);
    size_t pulseSize = 0;
    PacketContent internal;
    Check("an empty pulse is a 4-byte message", BuildPulse(pulse, &pulseSize) == Result::SUCCESS && pulseSize == 4);
    internal.data = pulse;
    Bytes pulsePacket = Seal(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, 1, internal);
    Check("which travels in 4 + 8 + 12 = 24 bytes, type 0 with 4 pad bytes", pulsePacket.size() == 24 && pulsePacket[0] == std::byte{0x80});

    PacketContent acknowledgement = MakeSynContent({});
    acknowledgement.tcp.dataOffset = 0x50;
    acknowledgement.tcp.flags = 0x10;
    Bytes ackPacket = Seal(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, 2, acknowledgement);
    Check("a TCP segment without data is 4 + 16 + 12 = 32 bytes, type 3", ackPacket.size() == 32 && ackPacket[0] == std::byte{0x03});
    Check("its header travels in clear: ports, then the flags byte at offset 17", FormatHex(std::span(ackPacket).subspan(4, 4)) == "07d00050" &&
                                                                                      ackPacket[17] == std::byte{0x10});

    Bytes option = ParseHex("02040518");
    Bytes synPacket = Seal(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, 3, MakeSynContent(option));
    Check("a TCP SYN with one option is 4 + 8 + 12 + 12 = 36 bytes, 4 pad bytes", synPacket.size() == 36 && synPacket[0] == std::byte{0x83});
    Check("its clear data offset reads 0x60 and its flags 0x02", synPacket[20] == std::byte{0x60} && synPacket[21] == std::byte{0x02});

    Bytes segment = MakeData(MAXIMUM_DATA_BYTES, 61);
    PacketContent full = MakeSynContent(segment);
    Check("a full TCP segment is 4 + 1304 + 16 + 12 = 1336 bytes",
          Seal(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, 4, full).size() == FULL_DATAGRAM_BYTES);

    Bytes tooMuch(MAXIMUM_DATA_BYTES + 1);
    PacketContent oversized = MakeSynContent(tooMuch);
    Bytes output(MAXIMUM_PACKET_BYTES);
    size_t size = 0;
    Check("more than 1304 data bytes are refused",
          SealPacket(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, RECEIVER_INDEX, 1, oversized, output, &size), Result::INVALID_PARAMETER);
    PacketContent voiceOnTCP = MakeSynContent({});
    voiceOnTCP.voice = option;
    Check("voice on a TCP packet is refused",
          SealPacket(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, RECEIVER_INDEX, 1, voiceOnTCP, output, &size), Result::INVALID_PARAMETER);
    Check("an output that is too small is refused",
          SealPacket(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, RECEIVER_INDEX, 1, full, std::span(output).first(1335), &size),
          Result::BUFFER_TOO_SMALL);
    SecurityIndex badIndex = RECEIVER_INDEX;
    badIndex[0] = std::byte{1};
    Check("an index whose first byte is not 0 is refused", SealPacket(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, badIndex, 1, full, output, &size),
          Result::INVALID_PARAMETER);
}

// One end of an association in the tests: its sending keys and counter, the peer's keys and its replay window.
struct Endpoint {
    DirectionKeys sendKeys;
    DirectionKeys receiveKeys;
    uint32_t nextSequenceNumber = 1;
    ReplayWindow window;
};

// Sends content from one end to the other; true when it arrives unchanged with wantedType.
bool Deliver(Endpoint *sender, Endpoint *receiver, BlockCipher cipher, const PacketContent &content, uint8_t wantedType)
{
    Bytes packet = Seal(sender->sendKeys, cipher, sender->nextSequenceNumber, content);
    PacketLayout layout;
    if (MeasurePacket(packet, &layout) != Result::SUCCESS || layout.packetType != wantedType || layout.dataBytes != content.data.size() ||
        layout.voiceBytes != content.voice.size() || layout.sequenceLow != (sender->nextSequenceNumber & 0xFFFF))
        return false;
    Bytes plain(MAXIMUM_DATA_BYTES);
    OpenedPacket opened;
    if (OpenPacket(receiver->receiveKeys, cipher, &receiver->window, packet, plain, &opened) != Result::SUCCESS)
        return false;
    bool same = opened.packetType == wantedType && opened.sequenceNumber == sender->nextSequenceNumber && IsSameContent(opened.content, content);
    sender->nextSequenceNumber++;
    return same;
}

// Packets of all sixteen types and of every data length cross in both directions under both ciphers.
void TestPacketRoundTrips()
{
    SessionKeys keys = DeriveReferenceKeys();
    for (BlockCipher cipher : {BlockCipher::TRIPLE_DES, BlockCipher::DES}) {
        std::string label = cipher == BlockCipher::DES ? " (DES)" : " (triple DES)";
        Endpoint console{keys.initiatorToResponder, keys.responderToInitiator, 1, {}};
        Endpoint gateway{keys.responderToInitiator, keys.initiatorToResponder, 1, {}};
        Bytes data = MakeData(MAXIMUM_DATA_BYTES, 71);
        Bytes voice = MakeData(200, 72);

        // Port pairs for no port bytes, one each and two each.
        constexpr uint16_t PORTS[3][2] = {{1000, 1000}, {1000, 1255}, {999, 1256}};
        bool typesRight = true;
        for (uint8_t width = 0; width < 3; width++) {
            for (size_t dataBytes : {0u, 1u, 3u, 4u, 5u, 7u, 8u, 9u, 12u, 13u, 16u, 100u, 1097u, 1104u}) {
                PacketContent content = MakeSynContent(std::span(data).first(dataBytes));
                content.sourcePort = PORTS[width][0];
                content.destinationPort = PORTS[width][1];
                content.tcp.acknowledgementNumber = 0xA1B2C3D4;
                typesRight = typesRight && Deliver(&console, &gateway, cipher, content, 1 + width);
                typesRight = typesRight && Deliver(&gateway, &console, cipher, content, 1 + width);
                content.transport = Transport::UDP;
                content.tcp = TCPFields{};
                typesRight = typesRight && Deliver(&console, &gateway, cipher, content, 4 + width);
                typesRight = typesRight && Deliver(&gateway, &console, cipher, content, 4 + width);
                content.transport = Transport::VDP;
                typesRight = typesRight && Deliver(&console, &gateway, cipher, content, 13 + width);
                content.voice = voice;
                typesRight = typesRight && Deliver(&gateway, &console, cipher, content, dataBytes == 0 ? 10 + width : 7 + width);
            }
        }
        Check("TCP, UDP and VDP packets with ports of every width arrive unchanged" + label, typesRight);

        bool lengthsRight = true;
        PacketContent internal;
        for (size_t dataBytes = 0; dataBytes <= 64; dataBytes++) {
            internal.data = std::span(data).first(dataBytes);
            lengthsRight = lengthsRight && Deliver(&console, &gateway, cipher, internal, 0);
        }
        internal.data = data;
        lengthsRight = lengthsRight && Deliver(&gateway, &console, cipher, internal, 0);
        Check("internal packets of every length arrive unchanged" + label, lengthsRight);

        // The two directions do not open each other's packets.
        Bytes packet = Seal(console.sendKeys, cipher, console.nextSequenceNumber, internal);
        Bytes plain(MAXIMUM_DATA_BYTES);
        OpenedPacket opened;
        ReplayWindow fresh;
        Check("a packet does not open under the other direction's keys" + label, OpenPacket(console.receiveKeys, cipher, &fresh, packet, plain, &opened),
              Result::AUTHENTICATION_FAILED);
        Check("a plain buffer that is too small is refused" + label,
              OpenPacket(gateway.receiveKeys, cipher, &gateway.window, packet, std::span(plain).first(MAXIMUM_DATA_BYTES - 8), &opened),
              Result::BUFFER_TOO_SMALL);
    }
}

// A title's packets are sealed and opened once each: neither takes memory from the heap, for any transport, either
// cipher, a full packet or an empty one.
void TestPacketHeapUse()
{
    SessionKeys keys = DeriveReferenceKeys();
    Bytes data = MakeData(MAXIMUM_DATA_BYTES, 73);
    Bytes voice = MakeData(64, 74);
    Bytes packet(MAXIMUM_PACKET_BYTES);
    Bytes plain(MAXIMUM_DATA_BYTES);
    const SecurityIndex index = {std::byte{0}, std::byte{0x12}, std::byte{0x34}, std::byte{0x02}};
    uint32_t sequenceNumber = 1;
    ReplayWindow window;
    bool crossed = true;
    size_t before = allocationCount;
    for (BlockCipher cipher : {BlockCipher::DES, BlockCipher::TRIPLE_DES}) {
        for (Transport transport : {Transport::INTERNAL, Transport::UDP, Transport::TCP, Transport::VDP}) {
            for (size_t dataBytes : {size_t{0}, size_t{5}, MAXIMUM_DATA_BYTES - voice.size()}) {
                PacketContent content;
                content.transport = transport;
                content.sourcePort = transport == Transport::INTERNAL ? 0 : 3000;
                content.destinationPort = transport == Transport::INTERNAL ? 0 : 1000;
                content.data = std::span(data).first(dataBytes);
                if (transport == Transport::VDP)
                    content.voice = voice;
                size_t size = 0;
                OpenedPacket opened;
                crossed = crossed && SealPacket(keys.initiatorToResponder, cipher, index, sequenceNumber, content, packet, &size) == Result::SUCCESS;
                crossed = crossed && OpenPacket(keys.initiatorToResponder, cipher, &window, std::span(packet).first(size), plain, &opened) ==
                                         Result::SUCCESS;
                crossed = crossed && opened.content.data.size() == dataBytes;
                sequenceNumber++;
            }
        }
    }
    size_t allocations = allocationCount - before;
    Check("packets of every transport are sealed and opened under both ciphers", crossed);
    Check("without a heap allocation", std::to_string(allocations), "0");
    Check("the counter counts", allocationCount > 0);
}

// The tag as the format defines it, computed here without the layer: for a packet whose bytes after the encrypted part
// are only the sequence number and the tag.
void WriteReferenceTag(const DirectionKeys &keys, uint32_t sequenceNumber, std::span<std::byte> packet)
{
    Bytes input;
    for (uint32_t shift : {0u, 8u, 16u, 24u})
        input.push_back(static_cast<std::byte>((sequenceNumber >> shift) & 0xFF));
    input.insert(input.end(), packet.begin(), packet.begin() + 4);
    input.insert(input.end(), packet.begin() + 4, packet.end() - 12);
    hash::SHA1Digest digest = hash::ComputeHMACSHA1(keys.authenticationKey, input);
    std::copy_n(digest.begin(), TAG_BYTES, packet.end() - TAG_BYTES);
}

// Pad bytes that the embedded header does not replace must decrypt to zero, even under a right tag.
void TestZeroPadding()
{
    SessionKeys keys = DeriveReferenceKeys();
    const DirectionKeys &direction = keys.initiatorToResponder;
    Bytes data = ParseHex("0102030405a1a2a3");
    PacketContent content;
    content.transport = Transport::UDP;
    content.sourcePort = BASE_PORT;
    content.destinationPort = BASE_PORT;
    content.data = data;
    Bytes packet = Seal(direction, BlockCipher::TRIPLE_DES, 1, content);
    Bytes plain(MAXIMUM_DATA_BYTES);
    OpenedPacket opened;
    ReplayWindow window;
    // The same packet declared as 5 data bytes and 3 pad bytes, with the tag that belongs to it.
    packet[0] = std::byte{0x04 | (3 << 5)};
    WriteReferenceTag(direction, 1, packet);
    Check("pad bytes that are not zero are refused", OpenPacket(direction, BlockCipher::TRIPLE_DES, &window, packet, plain, &opened),
          Result::DECRYPTION_FAILED);
    // With zero bytes there, the rewritten packet is what the layer builds itself.
    Bytes zeroPadded = ParseHex("0102030405000000");
    content.data = zeroPadded;
    packet = Seal(direction, BlockCipher::TRIPLE_DES, 1, content);
    packet[0] = std::byte{0x04 | (3 << 5)};
    WriteReferenceTag(direction, 1, packet);
    content.data = std::span(zeroPadded).first(5);
    Check("the reference tag is the layer's tag", packet == Seal(direction, BlockCipher::TRIPLE_DES, 1, content));
    Check("and zero pad bytes are accepted", OpenPacket(direction, BlockCipher::TRIPLE_DES, &window, packet, plain, &opened) == Result::SUCCESS &&
                                                 opened.content.data.size() == 5);
}

// A changed or cut packet never opens, and does not use up its sequence number.
void TestPacketTampering()
{
    SessionKeys keys = DeriveReferenceKeys();
    const DirectionKeys &direction = keys.responderToInitiator;
    Bytes data = MakeData(21, 81);
    Bytes voice = MakeData(9, 82);
    Bytes plain(MAXIMUM_DATA_BYTES);
    OpenedPacket opened;

    PacketContent tcp = MakeSynContent(data);
    PacketContent vdp;
    vdp.transport = Transport::VDP;
    vdp.sourcePort = 1001;
    vdp.destinationPort = 1002;
    vdp.data = data;
    vdp.voice = voice;
    PacketContent internal;
    internal.data = data;
    for (const PacketContent &content : {tcp, vdp, internal}) {
        std::string label = content.transport == Transport::TCP ? " (TCP)" : content.transport == Transport::VDP ? " (VDP)" : " (internal)";
        Bytes packet = Seal(direction, BlockCipher::TRIPLE_DES, 5, content);
        ReplayWindow window;
        bool refused = true;
        for (size_t position = 0; position < packet.size(); position++) {
            for (uint8_t bit = 0; bit < 8; bit++) {
                Bytes changed = packet;
                changed[position] ^= static_cast<std::byte>(1 << bit);
                refused = refused && OpenPacket(direction, BlockCipher::TRIPLE_DES, &window, changed, plain, &opened) != Result::SUCCESS;
            }
        }
        Check("every single-bit change is refused" + label, refused);
        bool cutRefused = true;
        for (size_t size = 0; size < packet.size(); size++) {
            std::span<const std::byte> cut = std::span(packet).first(size);
            cutRefused = cutRefused && OpenPacket(direction, BlockCipher::TRIPLE_DES, &window, cut, plain, &opened) != Result::SUCCESS;
        }
        Check("every cut packet is refused" + label, cutRefused);
        Bytes longer = packet;
        longer.push_back(std::byte{0});
        Check("a packet with a byte added is refused" + label,
              OpenPacket(direction, BlockCipher::TRIPLE_DES, &window, longer, plain, &opened) != Result::SUCCESS);
        Check("the untouched packet still opens afterwards" + label, OpenPacket(direction, BlockCipher::TRIPLE_DES, &window, packet, plain, &opened),
              Result::SUCCESS);
    }

    PacketLayout layout;
    Bytes typed(16);
    typed[0] = std::byte{0x10};
    typed[1] = std::byte{1};
    Check("packet types 16 and above are refused", MeasurePacket(typed, &layout), Result::MALFORMED);
    typed[0] = std::byte{0x20};
    Check("pad bytes without encrypted data are refused", MeasurePacket(typed, &layout), Result::MALFORMED);
    typed[0] = std::byte{0x03};
    Check("a TCP packet shorter than its header is refused", MeasurePacket(typed, &layout), Result::MALFORMED);
    typed.resize(16 + 7);
    typed[0] = std::byte{0x00};
    Check("an encrypted part that is not whole blocks is refused", MeasurePacket(typed, &layout), Result::MALFORMED);
    Bytes huge(MAXIMUM_PACKET_BYTES + 1);
    huge[1] = std::byte{1};
    Check("a packet above the largest size is refused", MeasurePacket(huge, &layout), Result::MALFORMED);
    Bytes exchange(64);
    Check("a key-exchange message is not a protected packet", MeasurePacket(exchange, &layout), Result::UNEXPECTED_MESSAGE);
}

// --- The replay window

// Opens the packet with this sequence number, as its sender would have sealed it.
Result OpenNumbered(const DirectionKeys &keys, ReplayWindow *window, uint32_t sequenceNumber)
{
    Bytes pulse(4);
    size_t pulseSize = 0;
    if (BuildPulse(pulse, &pulseSize) != Result::SUCCESS)
        failures++;
    PacketContent content;
    content.data = pulse;
    Bytes packet = Seal(keys, BlockCipher::TRIPLE_DES, sequenceNumber, content);
    Bytes plain(MAXIMUM_DATA_BYTES);
    OpenedPacket opened;
    Result result = OpenPacket(keys, BlockCipher::TRIPLE_DES, window, packet, plain, &opened);
    if (result == Result::SUCCESS && opened.sequenceNumber != sequenceNumber)
        failures++;
    return result;
}

// Repeats are refused, late packets inside the window accepted once, and the window follows the newest packet.
void TestReplayWindow()
{
    DirectionKeys keys = DeriveReferenceKeys().initiatorToResponder;
    ReplayWindow window;
    Check("the first packet has sequence number 1", OpenNumbered(keys, &window, 1), Result::SUCCESS);
    Check("its repeat is refused", OpenNumbered(keys, &window, 1), Result::REPLAYED);
    Check("packets may arrive out of order", OpenNumbered(keys, &window, 5) == Result::SUCCESS && OpenNumbered(keys, &window, 3) == Result::SUCCESS &&
                                                 OpenNumbered(keys, &window, 2) == Result::SUCCESS);
    Check("and each only once", OpenNumbered(keys, &window, 3) == Result::REPLAYED && OpenNumbered(keys, &window, 5) == Result::REPLAYED);
    Check("number 31 is the window's last entry", OpenNumbered(keys, &window, 31) == Result::SUCCESS && window.GetBase() == 0);
    Check("number 40 moves the window to end at it", OpenNumbered(keys, &window, 40) == Result::SUCCESS && window.GetBase() == 9);
    Check("accepted numbers stay refused after the move",
          OpenNumbered(keys, &window, 31) == Result::REPLAYED && OpenNumbered(keys, &window, 40) == Result::REPLAYED);
    Check("a number the window still holds is accepted late", OpenNumbered(keys, &window, 30), Result::SUCCESS);
    Check("numbers before the window are refused", OpenNumbered(keys, &window, 5) != Result::SUCCESS && OpenNumbered(keys, &window, 8) != Result::SUCCESS);
    Check("a jump of 4096 past the base is accepted", OpenNumbered(keys, &window, 9 + 4096) == Result::SUCCESS && window.GetBase() == 9 + 4096 - 31);
    Check("a jump of 4097 is refused", OpenNumbered(keys, &window, window.GetBase() + 4097), Result::OUTSIDE_WINDOW);
    Check("a jump past the whole window forgets the old entries",
          OpenNumbered(keys, &window, window.GetBase() + 31) == Result::REPLAYED && OpenNumbered(keys, &window, window.GetBase() + 30) == Result::SUCCESS);

    // Only the low half of the sequence number travels: the receiver rebuilds the high half across 0xFFFF.
    ReplayWindow longRun;
    bool carried = true;
    for (uint32_t sequenceNumber = 1; sequenceNumber <= 0x10000 + 40; sequenceNumber += 13)
        carried = carried && OpenNumbered(keys, &longRun, sequenceNumber) == Result::SUCCESS;
    Check("the sequence number carries into its high half", carried && longRun.GetBase() > 0x10000 - 31);
    Check("rebuilt numbers: at, above and below the base's low half",
          longRun.RebuildSequenceNumber(static_cast<uint16_t>(longRun.GetBase() & 0xFFFF)) == longRun.GetBase() &&
              longRun.RebuildSequenceNumber(0xFFFF) == 0x1FFFF &&
              longRun.RebuildSequenceNumber(0) == 0x20000);

    ReplayWindow untouched;
    Check("a window check alone records nothing", untouched.CheckSequenceNumber(7) == Result::SUCCESS && untouched.CheckSequenceNumber(7) == Result::SUCCESS);
    untouched.AcceptSequenceNumber(7);
    Check("an accepted number is refused from then on", untouched.CheckSequenceNumber(7), Result::REPLAYED);
}

// --- Messages inside the tunnel

// The message frame, the delete message and the port-filter test.
void TestControlMessages()
{
    Bytes output(MAXIMUM_DATA_BYTES);
    size_t size = 0;
    ControlMessage message;
    Check("a delete message is 8 bytes", BuildDeleteMessage(DELETE_REASON_DUPLICATE_LOGON, output, &size) == Result::SUCCESS && size == 8);
    Check("its bytes", FormatHex(std::span(output).first(size)), "0053080002000000");
    uint32_t reason = 0;
    Check("it reads back", ParseControlMessage(std::span(output).first(size), &message) == Result::SUCCESS && message.type == MESSAGE_DELETE &&
                               ParseDeleteMessage(message, &reason) == Result::SUCCESS && reason == DELETE_REASON_DUPLICATE_LOGON);
    Check("a message whose length is not the data's is refused", ParseControlMessage(std::span(output).first(9), &message), Result::MALFORMED);
    Check("a message under 4 bytes is refused", ParseControlMessage(std::span(output).first(3), &message), Result::MALFORMED);
    ControlMessage shortDelete{MESSAGE_DELETE, std::span<const std::byte>(output).first(3)};
    Check("a delete message without a whole reason is refused", ParseDeleteMessage(shortDelete, &reason), Result::MALFORMED);
    ControlMessage pulse{MESSAGE_PULSE, {}};
    Check("a pulse is not a delete message", ParseDeleteMessage(pulse, &reason), Result::UNEXPECTED_MESSAGE);

    Check("a port-filter test is a 4-byte message", BuildPortFilterTest(output, &size) == Result::SUCCESS && size == 4 &&
                                                        FormatHex(std::span(output).first(4)) == "0b530400");
    Bytes body = MakeData(40, 91);
    Check("a message of any type reads back", BuildControlMessage(0x53F0, body, output, &size) == Result::SUCCESS && size == 44 &&
                                                  ParseControlMessage(std::span(output).first(size), &message) == Result::SUCCESS && message.type == 0x53F0 &&
                                                  std::ranges::equal(message.body, body));
    Bytes tooLong(MAXIMUM_MESSAGE_BODY_BYTES + 1);
    Check("a body that no packet can carry is refused", BuildControlMessage(0x53F0, tooLong, output, &size), Result::INVALID_PARAMETER);
    Check("an output that is too small is refused", BuildControlMessage(0x53F0, body, std::span(output).first(43), &size), Result::BUFFER_TOO_SMALL);

    UserSlots slots = {MakeUserSlot(2, 3), std::byte{0}, std::byte{0}, std::byte{0}};
    Check("a user slot: flags, the in-use bit, the ticket position", FormatHex(slots), "e2000000");
    Bytes request = MakeData(300, 92);
    Check("a change of users carries slots, time and AP-REQ",
          BuildUserChangeMessage(slots, 0x01DB5A2B3C4D5E6F, request, output, &size) == Result::SUCCESS && size == 4 + 4 + 8 + 300 &&
              FormatHex(std::span(output).first(16)) == "05533c01e20000006f5e4d3c2b5adb01" && std::ranges::equal(std::span(output).subspan(16, 300), request));
    Bytes reply = ParseHex("06530c006f5e4d3c2b5adb01");
    uint64_t time = 0;
    Check("its reply echoes the time", ParseControlMessage(reply, &message) == Result::SUCCESS && ParseUserChangeReply(message, &time) == Result::SUCCESS &&
                                           time == 0x01DB5A2B3C4D5E6F);
    ControlMessage shortReply{MESSAGE_USER_CHANGE_REPLY, std::span<const std::byte>(reply).subspan(4, 7)};
    Check("a reply without a whole time is ignored", ParseUserChangeReply(shortReply, &time), Result::MALFORMED);
    Bytes longReply = ParseHex("065310006f5e4d3c2b5adb01aabbccdd");
    Check("a reply longer than the time is ignored",
          ParseControlMessage(longReply, &message) == Result::SUCCESS && ParseUserChangeReply(message, &time) == Result::MALFORMED);
}

// The presence pulse carries only the fields its change bits name.
void TestPresencePulse()
{
    Bytes output(MAXIMUM_DATA_BYTES);
    size_t size = 0;
    Check("a pulse without updates is the acknowledgement alone", BuildPresencePulse(0, {}, output, &size) == Result::SUCCESS && size == 8 &&
                                                                      FormatHex(std::span(output).first(8)) == "0253080000000000");
    Bytes titleData = MakeData(20, 93);
    PresenceUpdate updates[3];
    updates[0].changeBits = PRESENCE_CHANGE_STATE;
    updates[0].userId = 0x0009000000001234;
    updates[0].stateFlags = 0x00000003;
    updates[1].changeBits = PRESENCE_CHANGE_STATE | PRESENCE_CHANGE_SESSION | PRESENCE_CHANGE_TITLE_DATA;
    updates[1].userId = 0x0009000000005678;
    updates[1].stateFlags = 0x80000001;
    Sequence(94).Fill(updates[1].sessionId);
    updates[1].titleData = titleData;
    updates[2].changeBits = PRESENCE_CHANGE_TITLE_DATA;
    updates[2].userId = 0x0009000000009ABC;
    size_t wanted = 4 + 4 + (9 + 4) + (9 + 4 + 8 + 1 + 20) + (9 + 1);
    Check("a pulse with three users' updates", BuildPresencePulse(0x1234, updates, output, &size) == Result::SUCCESS && size == wanted);
    Check("its first update's bytes", FormatHex(std::span(output).first(21)), "02534900" "34120000" "01" "3412000000000900" "03000000");

    ControlMessage message;
    bool parsed = ParseControlMessage(std::span(output).first(size), &message) == Result::SUCCESS && message.type == MESSAGE_PRESENCE_PULSE;
    PresencePulseReader reader(message.body);
    uint32_t acknowledged = 0;
    PresenceUpdate read[3];
    PresenceUpdate extra;
    parsed = parsed && reader.ReadAcknowledgement(&acknowledged) && acknowledged == 0x1234;
    for (PresenceUpdate &update : read)
        parsed = parsed && reader.ReadNext(&update) == ReadStep::ITEM;
    parsed = parsed && reader.ReadNext(&extra) == ReadStep::END;
    bool same = true;
    for (size_t user = 0; user < 3; user++) {
        same = same && read[user].changeBits == updates[user].changeBits && read[user].userId == updates[user].userId &&
               read[user].stateFlags == updates[user].stateFlags && read[user].sessionId == updates[user].sessionId &&
               std::ranges::equal(read[user].titleData, updates[user].titleData);
    }
    Check("a gateway reads the updates back", parsed && same);

    bool cutRefused = true;
    for (size_t cut = 5; cut < message.body.size(); cut++) {
        PresencePulseReader cutReader(message.body.first(cut));
        ReadStep step = cutReader.ReadAcknowledgement(&acknowledged) ? ReadStep::ITEM : ReadStep::MALFORMED;
        while (step == ReadStep::ITEM)
            step = cutReader.ReadNext(&extra);
        // A cut between two updates is a shorter, valid pulse.
        bool betweenUpdates = cut == 4 + 13 || cut == 4 + 13 + 42;
        cutRefused = cutRefused && (step == ReadStep::MALFORMED) != betweenUpdates;
    }
    Check("a pulse cut inside an update is refused", cutRefused);
    PresencePulseReader empty({});
    Check("a pulse without an acknowledgement is refused", !empty.ReadAcknowledgement(&acknowledged));

    Bytes tooLong(MAXIMUM_TITLE_DATA_BYTES + 1);
    updates[2].titleData = tooLong;
    Check("title data above 32 bytes is refused", BuildPresencePulse(0, updates, output, &size), Result::INVALID_PARAMETER);
    updates[2].titleData = {};
    updates[2].changeBits = 8;
    Check("an unknown change bit is refused", BuildPresencePulse(0, updates, output, &size), Result::INVALID_PARAMETER);
    Bytes overlong = ParseHex("00000000" "04" "0000000000000000" "21");
    overlong.resize(overlong.size() + 33);
    PresencePulseReader overlongReader(overlong);
    Check("a received title data length above 32 is refused", overlongReader.ReadAcknowledgement(&acknowledged) &&
                                                                  overlongReader.ReadNext(&extra) == ReadStep::MALFORMED);
}

// The pulse reply: a sequence number, then users with notification lists that each end in a zero word.
void TestPulseReply()
{
    // Two users: the first with a notification of index 5, version 0x000102, no extra word, and one of index 12, version
    // 0xABCDEF, three extra words; the second with none.
    Bytes body = ParseHex("2a000000"
                          "1111111111111111" "14020100" "33efcdab" "01000000" "02000000" "03000000" "00000000"
                          "2222222222222222" "00000000");
    PulseReplyReader reader(body);
    uint32_t processed = 0;
    uint64_t user = 0;
    Notification first;
    Notification second;
    Notification none;
    bool read = reader.ReadProcessedSequenceNumber(&processed) && processed == 42;
    read = read && reader.ReadUser(&user) == ReadStep::ITEM && user == 0x1111111111111111;
    read = read && reader.ReadNotification(&first) == ReadStep::ITEM && reader.ReadNotification(&second) == ReadStep::ITEM;
    read = read && reader.ReadNotification(&none) == ReadStep::END;
    read = read && reader.ReadUser(&user) == ReadStep::ITEM && user == 0x2222222222222222 && reader.ReadNotification(&none) == ReadStep::END;
    read = read && reader.ReadUser(&user) == ReadStep::END;
    Check("a pulse reply's users and notifications read back", read);

    // Bit 7 of a notification's first word is its flag: index 2, version 3, with and without it.
    Bytes flagged = ParseHex("00000000" "1111111111111111" "88030000" "00000000" "2222222222222222" "08030000" "00000000");
    PulseReplyReader flaggedReader(flagged);
    Notification withFlag;
    Notification withoutFlag;
    bool flagRead = flaggedReader.ReadProcessedSequenceNumber(&processed) && flaggedReader.ReadUser(&user) == ReadStep::ITEM &&
                    flaggedReader.ReadNotification(&withFlag) == ReadStep::ITEM && flaggedReader.ReadNotification(&none) == ReadStep::END &&
                    flaggedReader.ReadUser(&user) == ReadStep::ITEM && flaggedReader.ReadNotification(&withoutFlag) == ReadStep::ITEM;
    Check("a notification's flag is read", flagRead && withFlag.flag && withFlag.index == 2 && withFlag.version == 3 && withFlag.wordCount == 0);
    Check("and is clear without its bit", flagRead && !withoutFlag.flag && withoutFlag.index == 2 && withoutFlag.version == 3);
    Check("a notification's index, version and words", first.index == 5 && first.version == 0x000102 && first.wordCount == 0 && second.index == 12 &&
                                                           second.version == 0xABCDEF && second.wordCount == 3 && second.words[0] == 1 && second.words[2] == 3);

    PulseReplyReader shortReader(std::span(body).first(3));
    Check("a reply without a sequence number is refused", !shortReader.ReadProcessedSequenceNumber(&processed));
    PulseReplyReader cutUser(std::span(body).subspan(4, 7));
    Check("a cut user id is refused", cutUser.ReadUser(&user) == ReadStep::MALFORMED);
    PulseReplyReader cutWords(std::span(body).subspan(16, 12));
    Check("a notification cut inside its words is refused", cutWords.ReadNotification(&first) == ReadStep::MALFORMED);
    PulseReplyReader unclosed(std::span(body).subspan(12, 4));
    Check("a list without its closing zero word is refused", unclosed.ReadNotification(&first) == ReadStep::ITEM &&
                                                                 unclosed.ReadNotification(&first) == ReadStep::MALFORMED);
    // Index 13 with three extra words, and index 31: both are read; which notifications a console keeps is not the
    // reader's matter.
    Bytes beyond = ParseHex("37010000" "01000000" "02000000" "03000000" "7c020000" "00000000");
    PulseReplyReader beyondReader(beyond);
    Notification last;
    Check("a notification of any index is read", beyondReader.ReadNotification(&first) == ReadStep::ITEM && first.index == 13 && first.wordCount == 3 &&
                                                     beyondReader.ReadNotification(&last) == ReadStep::ITEM && last.index == 31 && last.version == 2 &&
                                                     beyondReader.ReadNotification(&none) == ReadStep::END);
}

// --- The NAT type test

// Each row of the decision table.
void TestNATType()
{
    NATObservations observations;
    observations.secondGatewayAvailable = true;
    observations.firstPublicPort = 40000;
    observations.secondPublicPort = 40000;
    Check("same port, no test sent yet: send one", EvaluateNATType(observations) == NATVerdict::SEND_TEST);
    observations.testsSent = 3;
    Check("three unanswered tests: send another", EvaluateNATType(observations) == NATVerdict::SEND_TEST);
    observations.testsSent = 4;
    Check("four unanswered tests: moderate", EvaluateNATType(observations) == NATVerdict::MODERATE);
    observations.testReplyReceived = true;
    Check("a test's reply came through: open", EvaluateNATType(observations) == NATVerdict::OPEN);
    observations.secondPublicPort = 40001;
    Check("the gateways saw different ports: strict", EvaluateNATType(observations) == NATVerdict::STRICT);
    observations.secondExchangeFailed = true;
    Check("the second exchange failed: open", EvaluateNATType(observations) == NATVerdict::OPEN);
    observations.secondExchangeFailed = false;
    observations.secondGatewayAvailable = false;
    Check("no second gateway: open", EvaluateNATType(observations) == NATVerdict::OPEN);
    observations.secondGatewayAvailable = true;
    observations.portMappingActive = true;
    Check("a port mapping: open", EvaluateNATType(observations) == NATVerdict::OPEN);
    observations.portMappingActive = false;
    observations.publicAddressIsLocal = true;
    Check("the public address is the console's own: open", EvaluateNATType(observations) == NATVerdict::OPEN);
    Check("verdicts have names", std::string(DescribeNATVerdict(NATVerdict::STRICT)) == "strict" && std::string(DescribeNATVerdict(NATVerdict::SEND_TEST)) ==
                                                                                                         "undecided");
}

// --- Random input

// Every parser on random bytes and on valid messages with random changes: none may read outside its input (the
// sanitizers and the library's bounds checks stop the run when one does), and no changed packet may open.
void TestRandomInput()
{
    TestExchange exchange = RunExchange(CIPHER_CHOICE_TRIPLE_DES, {});
    SessionKeys keys = DeriveReferenceKeys();
    Bytes segment = MakeData(60, 101);
    Bytes voice = MakeData(17, 102);
    PacketContent vdp;
    vdp.transport = Transport::VDP;
    vdp.sourcePort = 3000;
    vdp.destinationPort = 3001;
    vdp.data = segment;
    vdp.voice = voice;
    Bytes validPacket = Seal(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, 1, vdp);
    const Bytes *valid[] = {&exchange.request, &exchange.response, &validPacket};

    Sequence random(103);
    Bytes plain(MAXIMUM_DATA_BYTES);
    size_t opened = 0;
    size_t wrongKeys = 0;
    for (size_t round = 0; round < 60000; round++) {
        Bytes input;
        const Bytes *original = nullptr;
        if (round % 3 == 0) {
            // Random bytes of a random length, half of them with a key-exchange message's start.
            input.resize(random.Next() % 400);
            random.Fill(input);
            if (round % 2 == 0 && input.size() >= 8) {
                std::fill_n(input.begin(), 4, std::byte{0});
                WriteWord(input, 4, static_cast<uint16_t>(0x5800 + random.Next() % 10));
            }
        } else {
            // A valid message with a few bytes changed, sometimes cut.
            original = valid[round % 3 == 1 ? random.Next() % 2 : 2];
            input = *original;
            size_t changes = 1 + random.Next() % 4;
            for (size_t change = 0; change < changes; change++)
                input[random.Next() % input.size()] ^= static_cast<std::byte>(1 + random.Next() % 255);
            if (random.Next() % 4 == 0)
                input.resize(random.Next() % (input.size() + 1));
        }
        InitiatorMessage initiatorMessage;
        (void)ParseInitiatorMessage(input, &initiatorMessage);
        Association association;
        if (ReceiveResponse(exchange, input, exchange.subkey, &association) == Result::SUCCESS && association.keys != exchange.gatewayKeys)
            wrongKeys++;
        (void)InspectDatagram(input);
        PacketLayout layout;
        (void)MeasurePacket(input, &layout);
        ReplayWindow window;
        OpenedPacket packet;
        // Two changes to one byte may cancel: only an input that differs from the valid packet counts.
        if (OpenPacket(keys.initiatorToResponder, BlockCipher::TRIPLE_DES, &window, input, plain, &packet) == Result::SUCCESS &&
            (original == nullptr || input != *original))
            opened++;
        ControlMessage message;
        if (ParseControlMessage(input, &message) == Result::SUCCESS) {
            uint32_t word = 0;
            uint64_t time = 0;
            (void)ParseDeleteMessage(message, &word);
            (void)ParseUserChangeReply(message, &time);
        }
        PresencePulseReader pulseReader(input);
        PresenceUpdate update;
        uint32_t word = 0;
        if (pulseReader.ReadAcknowledgement(&word)) {
            while (pulseReader.ReadNext(&update) == ReadStep::ITEM) {
                // Until the reader reaches the end or a malformed update.
            }
        }
        PulseReplyReader replyReader(input);
        uint64_t user = 0;
        Notification notification;
        if (replyReader.ReadProcessedSequenceNumber(&word)) {
            while (replyReader.ReadUser(&user) == ReadStep::ITEM && replyReader.ReadNotification(&notification) != ReadStep::MALFORMED) {
                // Until the reader reaches the end or a malformed list.
            }
        }
    }
    Check("60000 random and changed inputs pass through every parser", true);
    Check("no changed packet opens", std::to_string(opened), "0");
    // A change inside the AP-REP stand-in, which this layer does not read, leaves a response valid; none changes the keys.
    Check("no changed response completes with other keys", std::to_string(wrongKeys), "0");
}

}  // namespace

int main()
{
    TestDatagramKinds();
    TestEntryChain();
    TestGroup();
    TestKeyDerivation();
    TestInitiatorLayout();
    TestInitiatorSizes();
    TestInitiatorParser();
    TestExchangeCompletes();
    TestResponderParser();
    TestResponderAuthentication();
    TestIntegrityChallenge();
    TestPacketVectors();
    TestPacketSizes();
    TestPacketRoundTrips();
    TestPacketHeapUse();
    TestZeroPadding();
    TestPacketTampering();
    TestReplayWindow();
    TestControlMessages();
    TestPresencePulse();
    TestPulseReply();
    TestNATType();
    TestRandomInput();
    std::printf("online_gateway_host: done, %d passed, %d failed\n", passes, failures);
    return failures;
}
