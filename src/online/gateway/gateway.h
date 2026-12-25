// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The packet layer of an online service's security gateway, which a console reaches over UDP port 3074: the key
// exchange (a Diffie-Hellman exchange in the First Oakley Group of RFC 2409, bound to a Kerberos AP-REQ and AP-REP of
// RFC 4120), the keys each direction derives from it, the protected packets that follow (a design close to ESP,
// RFC 2406: a security parameter index, a sequence number with a replay window, DES or triple DES in CBC mode and a
// truncated HMAC-SHA1 of RFC 2104), the messages the two ends exchange inside the tunnel and the decision table of the
// NAT type test.
//
// Everything here works on byte spans the caller owns: no sockets, no clock and no random source. Nonces, private
// values, padding and times come in as parameters. Sealing and opening a packet take no memory from the heap; the
// Diffie-Hellman arithmetic of a key exchange takes working memory from it and gives it back before it returns. Every
// parser takes bytes from the network and checks each length before it reads.
//
// A sign-in as the console makes it:
//
//     InitiatorHead head = BuildInitiatorHead(fields);
//     ExchangeChecksum checksum = ComputeExchangeChecksum(gatewayKey, head);      // goes into the AP-REQ's authenticator
//     BuildInitiatorMessage(head, apRequest, randomBytes, datagram, &size);       // send, repeat every 2 s
//     ParseResponderMessage(received, fields.initiatorIndex, fields.initiatorNonce, &response);
//     // The caller checks response.apReply (Kerberos) and takes its subkey.
//     CompleteExchange(response, gatewayKey, privateValue, subkey, &association);
//     SealPacket(association.keys.initiatorToResponder, association.cipher, association.responderIndex, 1, pulse, ...);
//
// Built for the PC as well, for the host tests (tests/online_gateway_host).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <xodk/crypto/cipher.hpp>
#include <xodk/crypto/hash.hpp>

namespace xodk::online::gateway {

// --- Results

enum class Result : uint8_t {
    SUCCESS,
    INVALID_PARAMETER,            // a builder was given a size or a value the format cannot carry
    BUFFER_TOO_SMALL,             // the output span cannot hold the packet
    MALFORMED,                    // a length, an entry chain or a field of a received packet is not as the format requires
    UNEXPECTED_MESSAGE,           // a well-formed packet of another kind than the parser reads
    WRONG_SECURITY_INDEX,         // a response that names another exchange's security parameter index
    WRONG_NONCE,                  // a response that does not echo the initiator's nonce
    INVALID_PUBLIC_VALUE,         // a Diffie-Hellman value of 0, 1, or the prime minus 1 or more
    UNSUPPORTED_CIPHER,           // a response that chooses neither DES nor triple DES
    AUTHENTICATION_FAILED,        // an HMAC or a packet's tag does not match
    DECRYPTION_FAILED,            // decrypted bytes that must be zero are not
    REPLAYED,                     // a sequence number the replay window has already accepted
    OUTSIDE_WINDOW,               // a sequence number too far from the replay window
    COMPUTATION_FAILED,           // the modular exponentiation failed (no memory)
    INTEGRITY_CHALLENGE_REFUSED,  // an authentic response that carries a console-integrity challenge, which XODK never answers
};

[[nodiscard]] const char *DescribeResult(Result result);

// --- The outer datagram

// Both ends send from and to this UDP port.
inline constexpr uint16_t GATEWAY_PORT = 3074;
// The largest UDP payload of a TCP segment in the tunnel, and the size every initiator message is padded to.
inline constexpr size_t FULL_DATAGRAM_BYTES = 1336;
// The most data, or voice, or both together, that one protected packet carries.
inline constexpr size_t MAXIMUM_DATA_BYTES = 1304;
// The largest protected packet the format allows: the index, the data, a TCP header, voice, its count byte, the
// sequence number and the tag.
inline constexpr size_t MAXIMUM_PACKET_BYTES = 4 + MAXIMUM_DATA_BYTES + 16 + MAXIMUM_DATA_BYTES + 1 + 2 + 10;

// A security parameter index as its four bytes on the wire. The first byte of a valid one is 0: in a protected packet
// the flags byte takes its place.
using SecurityIndex = std::array<std::byte, 4>;

enum class DatagramKind : uint8_t {
    KEY_EXCHANGE,  // the first four bytes are 0: a chain of entries follows
    PROTECTED,     // a protected packet for the association the index names
    BROADCAST,     // index 0 with a packet type: a system-link broadcast, which no gateway sends
    INVALID,       // shorter than its kind's smallest packet, or index 0 with pad bytes and no packet type
};

struct DatagramHeader {
    DatagramKind kind = DatagramKind::INVALID;
    uint8_t packetType = 0;  // bits 0..4 of the flags byte (protected packets and broadcasts)
    uint8_t padBytes = 0;    // bits 5..7 of the flags byte
    SecurityIndex index{};   // the receiver's index, its first byte 0
};

// What kind of packet a UDP payload received on GATEWAY_PORT is, from its first four bytes and its length.
[[nodiscard]] DatagramHeader InspectDatagram(std::span<const std::byte> datagram);

// --- Key-exchange entries

// A key-exchange message is four zero bytes, then entries that fill the datagram exactly: a type and a length (16
// bits each, little-endian; the length counts these four bytes), then the body.
inline constexpr uint16_t ENTRY_GATEWAY_INITIATOR = 0x5802;
inline constexpr uint16_t ENTRY_GATEWAY_RESPONDER = 0x5803;
inline constexpr uint16_t ENTRY_PUBLIC_VALUE = 0x5880;
inline constexpr uint16_t ENTRY_KERBEROS_REQUEST = 0x5882;  // an AP-REQ, DER
inline constexpr uint16_t ENTRY_KERBEROS_REPLY = 0x5883;    // an AP-REP, DER
inline constexpr uint16_t ENTRY_PADDING = 0x5886;
inline constexpr uint16_t ENTRY_INTEGRITY_CHALLENGE = 0x5887;

inline constexpr size_t EXCHANGE_MARKER_BYTES = 4;
inline constexpr size_t ENTRY_HEADER_BYTES = 4;

struct Entry {
    uint16_t type = 0;
    std::span<const std::byte> body;   // without the four header bytes
    std::span<const std::byte> whole;  // with them
};

enum class ReadStep : uint8_t {
    ITEM,       // one more item was read
    END,        // nothing is left
    MALFORMED,  // what is left is not an item
};

// Walks the entries of a key-exchange message (the bytes after the four zero bytes).
class EntryReader {
public:
    explicit EntryReader(std::span<const std::byte> entries);

    // True when every entry's length is at least 4 and the entries end exactly at the end of the span: a message that
    // fails this is dropped whole.
    [[nodiscard]] static bool IsWellFormed(std::span<const std::byte> entries);

    [[nodiscard]] ReadStep ReadNext(Entry *entry);

private:
    std::span<const std::byte> rest;
};

// --- Diffie-Hellman

// The group is the First Oakley Group (RFC 2409 section 6.1): a 768-bit prime, generator 2. Private values, public
// values and the shared secret travel and are hashed as 96 bytes with the least significant byte first.
inline constexpr size_t GROUP_BYTES = 96;

using PrivateValue = std::array<std::byte, GROUP_BYTES>;
using PublicValue = std::array<std::byte, GROUP_BYTES>;
using SharedSecret = std::array<std::byte, GROUP_BYTES>;

// 2 to the power of privateValue modulo the prime. False when the exponentiation fails (no memory).
[[nodiscard]] bool ComputePublicValue(const PrivateValue &privateValue, PublicValue *publicValue);

// False for 0, 1, and the prime minus 1 or more: values that would make the shared secret predictable.
[[nodiscard]] bool IsValidPublicValue(const PublicValue &publicValue);

// peerValue to the power of privateValue modulo the prime: INVALID_PUBLIC_VALUE, COMPUTATION_FAILED or SUCCESS.
[[nodiscard]] Result ComputeSharedSecret(const PrivateValue &privateValue, const PublicValue &peerValue, SharedSecret *secret);

// --- Key derivation

inline constexpr size_t NONCE_BYTES = 8;
inline constexpr size_t AUTHENTICATION_KEY_BYTES = 16;
inline constexpr size_t VECTOR_BASE_BYTES = 8;
// The longest secret DeriveSessionKeys takes.
inline constexpr size_t MAXIMUM_SECRET_BYTES = GROUP_BYTES;

using Nonce = std::array<std::byte, NONCE_BYTES>;

// The keys of one direction of an association.
struct DirectionKeys {
    std::array<std::byte, AUTHENTICATION_KEY_BYTES> authenticationKey{};        // HMAC-SHA1 key of the packets' tags
    std::array<std::byte, crypto::cipher::TRIPLE_DES_KEY_BYTES> cipherKey{};    // three DES keys with odd parity; DES uses the first
    std::array<std::byte, VECTOR_BASE_BYTES> vectorBase{};                      // what each packet's initialization vector is made from

    [[nodiscard]] bool operator==(const DirectionKeys &other) const = default;
};

struct SessionKeys {
    DirectionKeys initiatorToResponder;
    DirectionKeys responderToInitiator;

    [[nodiscard]] bool operator==(const SessionKeys &other) const = default;
};

// The keys both ends derive: five HMAC-SHA1 values under key (for a gateway, the session key of its service ticket)
// over the secret with 0..4 added to its first byte, followed by the two nonces. False when secret is empty or longer
// than MAXIMUM_SECRET_BYTES.
[[nodiscard]] bool DeriveSessionKeys(std::span<const std::byte> key, std::span<const std::byte> secret, const Nonce &initiatorNonce,
                                     const Nonce &responderNonce, SessionKeys *keys);

// The part of a direction's cipher key that cipher uses: all 24 bytes for triple DES, the first 8 for DES.
[[nodiscard]] std::span<const std::byte> GetCipherKey(const DirectionKeys &keys, crypto::cipher::BlockCipher cipher);

// --- The initiator message (console to gateway)

inline constexpr size_t USER_SLOT_COUNT = 4;
// The bytes the AP-REQ's authenticator checksum covers: the initiator entry and the public-value entry.
inline constexpr size_t INITIATOR_HEAD_BYTES = 124;
// The longest AP-REQ or AP-REP an entry's 16-bit length can carry.
inline constexpr size_t MAXIMUM_ENTRY_BODY_BYTES = 0xFFFF - ENTRY_HEADER_BYTES;

using UserSlots = std::array<std::byte, USER_SLOT_COUNT>;
using InitiatorHead = std::array<std::byte, INITIATOR_HEAD_BYTES>;
using ExchangeChecksum = crypto::hash::SHA1Digest;

// One controller port's byte of the user slots: the low five bits of the user's flags (bits 0..1 are the guest
// number), bit 5 for a port in use, and in bits 6..7 the user's place (0..3) among the ticket's sorted users. An unused
// port's byte is 0.
[[nodiscard]] std::byte MakeUserSlot(uint8_t userFlags, uint8_t ticketPosition);

struct InitiatorFields {
    bool logonGateway = false;      // this association carries the sign-in's presence
    SecurityIndex initiatorIndex{};  // the index the gateway must put on packets to the console
    Nonce initiatorNonce{};         // random, the same in every repeat of one attempt
    UserSlots userSlots{};
    PublicValue publicValue{};
};

// The authenticated start of the message, without the four zero bytes in front.
[[nodiscard]] InitiatorHead BuildInitiatorHead(const InitiatorFields &fields);

// HMAC-SHA1 under the gateway's session key over the authenticated bytes of either message. The initiator's goes into
// its AP-REQ's authenticator as the checksum value; the responder's is the subkey of its AP-REP.
[[nodiscard]] ExchangeChecksum ComputeExchangeChecksum(std::span<const std::byte> gatewayKey, std::span<const std::byte> authenticatedBytes);

// How many random bytes the padding entry takes to bring a message with an AP-REQ of this size to
// FULL_DATAGRAM_BYTES; 0 when no padding entry fits (the message is then that long, longer, or up to three bytes
// short).
[[nodiscard]] size_t GetInitiatorPaddingBytes(size_t requestBytes);

// The whole message into output: the zero bytes, head, the AP-REQ entry and the padding entry, which takes the first
// GetInitiatorPaddingBytes(apRequest.size()) bytes of padding.
[[nodiscard]] Result BuildInitiatorMessage(const InitiatorHead &head, std::span<const std::byte> apRequest, std::span<const std::byte> padding,
                                           std::span<std::byte> output, size_t *size);

struct InitiatorMessage {
    InitiatorFields fields;
    std::span<const std::byte> authenticatedBytes;  // what the AP-REQ's checksum covers, inside the datagram
    std::span<const std::byte> apRequest;           // inside the datagram
    size_t paddingBytes = 0;
};

// Reads an initiator message as a gateway does: the initiator entry, the public-value entry (a valid value), the
// AP-REQ entry and at most one padding entry, in this order.
[[nodiscard]] Result ParseInitiatorMessage(std::span<const std::byte> datagram, InitiatorMessage *message);

// --- The responder message (gateway to console)

inline constexpr uint16_t CIPHER_CHOICE_DES = 1;
inline constexpr uint16_t CIPHER_CHOICE_TRIPLE_DES = 2;
inline constexpr size_t RESPONDER_ENTRY_BYTES = 64;
inline constexpr size_t SEALED_DESCRIPTION_BYTES = 32;
inline constexpr size_t ONLINE_IDENTIFICATION_BYTES = 20;
// A challenge entry's body: 0x118 to 0x918 bytes, a multiple of 8. An entry of the challenge's type with any other
// size is no challenge.
inline constexpr size_t MINIMUM_CHALLENGE_BYTES = 0x118;
inline constexpr size_t MAXIMUM_CHALLENGE_BYTES = 0x918;

// True for a body size a challenge can have.
[[nodiscard]] bool IsChallengeSize(size_t bodyBytes);

// What the gateway tells the console about itself, encrypted in the response.
struct ConsoleDescription {
    std::array<std::byte, ONLINE_IDENTIFICATION_BYTES> identification{};  // the last 20 bytes of the console's online address
    std::array<std::byte, 4> publicAddress{};                             // the console's IPv4 address as the gateway sees it
    uint16_t publicPort = 0;                                              // and its UDP port
    uint16_t lossTimeoutSeconds = 0;                                      // silence after which the association is lost
    uint16_t pulsePeriodSeconds = 0;                                      // how often the console sends a pulse when idle
};

struct ResponderMessage {
    uint16_t cipherChoice = 0;
    SecurityIndex initiatorIndex{};
    SecurityIndex responderIndex{};  // the index the console must put on packets to the gateway
    Nonce initiatorNonce{};
    Nonce responderNonce{};
    std::array<std::byte, SEALED_DESCRIPTION_BYTES> sealedDescription{};
    PublicValue publicValue{};
    bool hasIntegrityChallenge = false;
    std::span<const std::byte> authenticatedBytes;  // what the AP-REP's subkey must be the checksum of, inside the datagram
    std::span<const std::byte> apReply;             // inside the datagram
};

// Reads a response to the exchange that sent expectedIndex and expectedNonce, checking in the console's order: the
// responder entry's length, the echoed index, the echoed nonce, the responder's index, the public value, and the AP-REP
// as the last entry. Any failure means the datagram is dropped and the initiator message keeps being repeated. The
// caller then checks apReply as Kerberos requires and hands its subkey to CompleteExchange. An integrity challenge
// counts only from the sign-in's gateway (logonGateway) and only with a size a challenge can have; any other entry of
// its type is skipped like an unknown one.
[[nodiscard]] Result ParseResponderMessage(std::span<const std::byte> datagram, const SecurityIndex &expectedIndex, const Nonce &expectedNonce,
                                           bool logonGateway, ResponderMessage *message);

// An association whose exchange has completed.
struct Association {
    crypto::cipher::BlockCipher cipher = crypto::cipher::BlockCipher::TRIPLE_DES;
    SecurityIndex responderIndex{};
    SessionKeys keys;
    ConsoleDescription console;
};

// Finishes the exchange on the console: checks that replySubkey (the 20-byte subkey of the verified AP-REP) is the
// checksum of the response, reads the cipher choice, derives the keys from the shared secret and decrypts the console's
// description. AUTHENTICATION_FAILED, UNSUPPORTED_CIPHER, INVALID_PUBLIC_VALUE, COMPUTATION_FAILED and
// DECRYPTION_FAILED drop the response like a parse failure. INTEGRITY_CHALLENGE_REFUSED is returned only for a response
// that passed every one of those checks and carries a challenge entry: the sign-in fails then. The challenge's content
// is never read.
[[nodiscard]] Result CompleteExchange(const ResponderMessage &message, std::span<const std::byte> gatewayKey, const PrivateValue &privateValue,
                                      const ExchangeChecksum &replySubkey, Association *association);

struct ResponderFields {
    uint16_t cipherChoice = CIPHER_CHOICE_TRIPLE_DES;
    SecurityIndex initiatorIndex{};
    SecurityIndex responderIndex{};
    Nonce initiatorNonce{};
    Nonce responderNonce{};
    ConsoleDescription console;
    PublicValue publicValue{};
    std::span<const std::byte> integrityChallenge;  // a challenge entry's body as it travels, of any size, or empty for none
};

// A response as a gateway builds it, up to the AP-REP entry: the zero bytes, the responder entry with the description
// encrypted under responderKeys (the responder-to-initiator keys) and the public-value entry, then the challenge
// entry when there is one. The AP-REP's subkey is ComputeExchangeChecksum over output from EXCHANGE_MARKER_BYTES to
// *size.
[[nodiscard]] Result BuildResponderHead(const ResponderFields &fields, const DirectionKeys &responderKeys, std::span<std::byte> output, size_t *size);

// Adds the AP-REP entry to the message of *size bytes in output, which ends it.
[[nodiscard]] Result AppendKerberosReply(std::span<const std::byte> apReply, std::span<std::byte> output, size_t *size);

// --- Protected packets

inline constexpr size_t TAG_BYTES = 10;
inline constexpr size_t MINIMUM_PACKET_BYTES = 16;
// Ports from this one up to 255 above it travel as one byte, and a pair of this port as none.
inline constexpr uint16_t BASE_PORT = 1000;

// What a packet carries, which with the width of its ports gives the packet type (0..15) in its flags byte.
enum class Transport : uint8_t {
    INTERNAL,  // type 0: one message between the two stacks, no ports
    TCP,       // types 1..3
    UDP,       // types 4..6
    VDP,       // types 7..15: data and clear voice (7..9), voice only (10..12), data only (13..15)
};

// The fields of a TCP header that travel (RFC 9293 section 3.1); there is no checksum and no urgent pointer.
struct TCPFields {
    uint32_t sequenceNumber = 0;
    uint32_t acknowledgementNumber = 0;
    uint8_t dataOffset = 0;  // the header's byte 12: a 20-byte header plus the options, which are the first bytes of the data
    uint8_t flags = 0;       // the header's byte 13
    uint16_t window = 0;
};

struct PacketContent {
    Transport transport = Transport::INTERNAL;
    uint16_t sourcePort = 0;       // 0 for INTERNAL
    uint16_t destinationPort = 0;  // 0 for INTERNAL
    TCPFields tcp;                 // TCP only
    std::span<const std::byte> data;   // encrypted on the wire
    std::span<const std::byte> voice;  // VDP only; authenticated but clear on the wire
};

// A packet's size as SealPacket would make it, or 0 when content does not fit the format.
[[nodiscard]] size_t MeasureSealedPacket(const PacketContent &content);

// Builds the packet with sequence number sequenceNumber (1 for an association's first packet, one more for each one
// after it) for the receiver whose index is receiverIndex, under the sender's direction keys.
[[nodiscard]] Result SealPacket(const DirectionKeys &keys, crypto::cipher::BlockCipher cipher, const SecurityIndex &receiverIndex,
                                uint32_t sequenceNumber, const PacketContent &content, std::span<std::byte> output, size_t *size);

// The parts of a protected packet that its clear bytes and its length give, without any key.
struct PacketLayout {
    uint8_t packetType = 0;
    uint8_t padBytes = 0;
    Transport transport = Transport::INTERNAL;
    size_t portBytes = 0;          // 0, 1 or 2 for each port
    size_t headerBytes = 0;        // the embedded ports and TCP fields
    size_t encryptedBytes = 0;     // a multiple of 8: the data, zero bytes, then the first hiddenHeaderBytes of the header
    size_t hiddenHeaderBytes = 0;
    size_t dataBytes = 0;
    size_t voiceBytes = 0;
    bool hasBlockCount = false;    // a byte after the voice that counts the encrypted 8-byte blocks
    uint16_t sequenceLow = 0;      // the low half of the sequence number
};

// Checks a protected packet's length against its type and pad count. MALFORMED when they do not fit.
[[nodiscard]] Result MeasurePacket(std::span<const std::byte> datagram, PacketLayout *layout);

// The receiver's record of the sequence numbers it accepted: the 32 numbers from its base on, one bit each.
class ReplayWindow {
public:
    // The sequence number a packet with these low 16 bits has: the base's high half, one more when the low half is
    // below the base's.
    [[nodiscard]] uint32_t RebuildSequenceNumber(uint16_t sequenceLow) const;

    // OUTSIDE_WINDOW more than 4096 past the base, REPLAYED for an accepted number inside the window, else SUCCESS.
    [[nodiscard]] Result CheckSequenceNumber(uint32_t sequenceNumber) const;

    // Records a number whose packet passed every check; one past the window moves the window to end at it.
    void AcceptSequenceNumber(uint32_t sequenceNumber);

    [[nodiscard]] uint32_t GetBase() const;

private:
    uint32_t base = 0;
    uint32_t accepted = 0;  // bit n: base + n was accepted
};

struct OpenedPacket {
    uint8_t packetType = 0;
    uint32_t sequenceNumber = 0;
    PacketContent content;  // data points into the caller's plain buffer, voice into the datagram
};

// Checks and decrypts a received packet under the sender's direction keys, in the receiver's order: the sequence
// number against the window, the lengths, the tag, then the decryption into plain (at least as long as the packet's
// encrypted part; MAXIMUM_DATA_BYTES always is) and its zero bytes. Only a packet that passed everything is recorded in
// the window. The caller has found the association by the packet's index (InspectDatagram).
[[nodiscard]] Result OpenPacket(const DirectionKeys &keys, crypto::cipher::BlockCipher cipher, ReplayWindow *window,
                                std::span<const std::byte> datagram, std::span<std::byte> plain, OpenedPacket *packet);

// --- Messages inside the tunnel

// The data of an INTERNAL packet is one message: a type and a length (16 bits each, little-endian; the length counts
// these four bytes and equals the data's length), then the body. A receiver ignores types it does not know.
inline constexpr uint16_t MESSAGE_DELETE = 0x5300;                // either way: the sender drops the association
inline constexpr uint16_t MESSAGE_PULSE = 0x5301;                 // either way: nothing but a sign of life
inline constexpr uint16_t MESSAGE_PRESENCE_PULSE = 0x5302;        // console to gateway
inline constexpr uint16_t MESSAGE_FORWARD = 0x5304;               // a key-exchange message for another console
inline constexpr uint16_t MESSAGE_USER_CHANGE = 0x5305;           // console to gateway
inline constexpr uint16_t MESSAGE_USER_CHANGE_REPLY = 0x5306;     // gateway to console
inline constexpr uint16_t MESSAGE_QUALITY_PROBE = 0x5307;         // console to gateway
inline constexpr uint16_t MESSAGE_QUALITY_REPLY = 0x5308;         // gateway to console
inline constexpr uint16_t MESSAGE_PULSE_REPLY = 0x5309;           // gateway to console
inline constexpr uint16_t MESSAGE_CHALLENGE_ANSWER = 0x530A;      // console to gateway; XODK never sends it
inline constexpr uint16_t MESSAGE_PORT_FILTER_TEST = 0x530B;      // console to gateway
inline constexpr uint16_t MESSAGE_PORT_FILTER_REPLY = 0x530C;     // gateway to console

inline constexpr size_t MESSAGE_HEADER_BYTES = 4;
inline constexpr size_t MAXIMUM_MESSAGE_BODY_BYTES = MAXIMUM_DATA_BYTES - MESSAGE_HEADER_BYTES;

struct ControlMessage {
    uint16_t type = 0;
    std::span<const std::byte> body;
};

// Reads the data of an INTERNAL packet. MALFORMED when it is shorter than a header or its length field is not the
// data's length.
[[nodiscard]] Result ParseControlMessage(std::span<const std::byte> data, ControlMessage *message);

// A message of any type into output.
[[nodiscard]] Result BuildControlMessage(uint16_t type, std::span<const std::byte> body, std::span<std::byte> output, size_t *size);

// Why an association is dropped, as a delete message says it.
inline constexpr uint32_t DELETE_REASON_CLOSED = 0;           // the sign-in ended or the stack stopped
inline constexpr uint32_t DELETE_REASON_UNREGISTERED = 1;     // the title gave the address or the key back
inline constexpr uint32_t DELETE_REASON_DUPLICATE_LOGON = 2;  // from the gateway: the account signed in elsewhere

[[nodiscard]] Result BuildDeleteMessage(uint32_t reason, std::span<std::byte> output, size_t *size);

// The reason of a MESSAGE_DELETE. MALFORMED when its body is not one 32-bit word.
[[nodiscard]] Result ParseDeleteMessage(const ControlMessage &message, uint32_t *reason);

// The message a console sends when it sent nothing else for a pulse period, and first of all after the exchange when
// it has nothing queued, so that the gateway learns that the exchange completed.
[[nodiscard]] Result BuildPulse(std::span<std::byte> output, size_t *size);

inline constexpr uint8_t PRESENCE_CHANGE_STATE = 1;
inline constexpr uint8_t PRESENCE_CHANGE_SESSION = 2;
inline constexpr uint8_t PRESENCE_CHANGE_TITLE_DATA = 4;
inline constexpr size_t MAXIMUM_TITLE_DATA_BYTES = 32;

// One user's presence state in a presence pulse; changeBits says which of the fields below it travel.
struct PresenceUpdate {
    uint8_t changeBits = 0;
    uint64_t userId = 0;
    uint32_t stateFlags = 0;                // with PRESENCE_CHANGE_STATE
    std::array<std::byte, 8> sessionId{};   // with PRESENCE_CHANGE_SESSION
    std::span<const std::byte> titleData;   // with PRESENCE_CHANGE_TITLE_DATA: at most MAXIMUM_TITLE_DATA_BYTES
};

// The longest presence pulse: the header, the acknowledgement and four users with every field.
inline constexpr size_t MAXIMUM_PRESENCE_PULSE_BYTES = MESSAGE_HEADER_BYTES + 4 + USER_SLOT_COUNT * (1 + 8 + 4 + 8 + 1 + MAXIMUM_TITLE_DATA_BYTES);

// A pulse that acknowledges a pulse reply's notifications (the sequence number of the reply's packet, or 0) and
// carries the users' state that the gateway has not confirmed yet. A gateway other than the sign-in's gets 0 and no
// updates.
[[nodiscard]] Result BuildPresencePulse(uint32_t acknowledgedSequenceNumber, std::span<const PresenceUpdate> updates, std::span<std::byte> output,
                                        size_t *size);

// Walks a presence pulse's body as a gateway does.
class PresencePulseReader {
public:
    explicit PresencePulseReader(std::span<const std::byte> body);

    // First: the acknowledged sequence number. False when the body is too short for it.
    [[nodiscard]] bool ReadAcknowledgement(uint32_t *acknowledgedSequenceNumber);

    // Then each user's update; its titleData points into the body.
    [[nodiscard]] ReadStep ReadNext(PresenceUpdate *update);

private:
    std::span<const std::byte> rest;
};

inline constexpr size_t MAXIMUM_NOTIFICATION_WORDS = 3;
// One notification of a pulse reply. What each index means belongs to the presence service.
struct Notification {
    uint8_t index = 0;     // 0 to 31; which of them a console keeps is its notification store's matter
    bool flag = false;     // bit 7 of its first word; what it says depends on the index
    uint32_t version = 0;  // 24 bits; it replaces a stored notification only when larger
    uint8_t wordCount = 0;
    std::array<uint32_t, MAXIMUM_NOTIFICATION_WORDS> words{};
};

// Walks a pulse reply's body: the highest console sequence number the gateway has processed, then for each user an id
// and notifications up to a zero word.
class PulseReplyReader {
public:
    explicit PulseReplyReader(std::span<const std::byte> body);

    // First: the processed sequence number. False when the body is too short for it.
    [[nodiscard]] bool ReadProcessedSequenceNumber(uint32_t *sequenceNumber);

    // Then for each user: the id, END after the last user.
    [[nodiscard]] ReadStep ReadUser(uint64_t *userId);

    // And that user's notifications, END at the zero word that closes the list.
    [[nodiscard]] ReadStep ReadNotification(Notification *notification);

private:
    std::span<const std::byte> rest;
};

inline constexpr size_t REQUEST_TIME_BYTES = 8;

// A change of the signed-in users: the new user slots, the time of the new AP-REQ's authenticator (a 64-bit count of
// 100 ns since 1601) and the AP-REQ, made with 20 zero bytes as its checksum value. Keys, nonces and indexes stay.
[[nodiscard]] Result BuildUserChangeMessage(const UserSlots &userSlots, uint64_t requestTime, std::span<const std::byte> apRequest,
                                            std::span<std::byte> output, size_t *size);

// The time a MESSAGE_USER_CHANGE_REPLY echoes: the change is accepted when it is the time of one of the console's last
// eight requests. MALFORMED, and the message is ignored, when the body is not exactly the time.
[[nodiscard]] Result ParseUserChangeReply(const ControlMessage &message, uint64_t *requestTime);

// The message whose answer, sent by the gateway from an address the console never contacted, shows that the console's
// NAT does not filter by sender.
[[nodiscard]] Result BuildPortFilterTest(std::span<std::byte> output, size_t *size);

// --- Timing

// The initiator message is sent again every period, with the same index, nonce and public value and a new AP-REQ and
// padding, and the association is lost one period after the last repeat.
inline constexpr uint32_t EXCHANGE_REPEAT_PERIOD_SECONDS = 2;
inline constexpr uint32_t EXCHANGE_REPEAT_COUNT = 4;
// Until a response gives the association's own values.
inline constexpr uint32_t DEFAULT_LOSS_TIMEOUT_SECONDS = 130;
inline constexpr uint32_t DEFAULT_PULSE_PERIOD_SECONDS = 20;

// --- The NAT type test

inline constexpr uint32_t PORT_FILTER_TEST_COUNT = 4;
inline constexpr uint32_t PORT_FILTER_TEST_PERIOD_SECONDS = 2;

enum class NATVerdict : uint8_t {
    OPEN,
    MODERATE,
    STRICT,
    SEND_TEST,  // undecided: send a port-filter test to the second gateway and look again after a period
};

[[nodiscard]] const char *DescribeNATVerdict(NATVerdict verdict);

// What the console knows when it decides. The first gateway is the sign-in's; the second is another service's at
// another address.
struct NATObservations {
    bool publicAddressIsLocal = false;    // the first gateway saw the console's own address: no NAT
    bool portMappingActive = false;       // a UPnP port mapping is in place
    bool secondGatewayAvailable = false;  // the second service has an association, at another address than the first
    bool secondExchangeFailed = false;    // the key exchange with the second gateway was lost
    uint16_t firstPublicPort = 0;         // the console's port as each gateway reported it
    uint16_t secondPublicPort = 0;
    uint32_t testsSent = 0;               // port-filter tests sent whose period has passed
    bool testReplyReceived = false;       // a MESSAGE_PORT_FILTER_REPLY arrived
};

// The NAT type these observations give: open without a NAT, with a port mapping, or when the second gateway cannot be
// asked; strict when the two gateways saw different ports; open when a test's reply came through; moderate when
// PORT_FILTER_TEST_COUNT tests went unanswered.
[[nodiscard]] NATVerdict EvaluateNATType(const NATObservations &observations);

}  // namespace xodk::online::gateway
