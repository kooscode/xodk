// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What two consoles share before and while they talk to each other in a session of an online service: the session's
// id and key (which the matchmaking service gives its host, and a search gives a joining console), the two keys every
// console derives from them, the table a title registers its sessions in, and the messages the consoles exchange as
// plain datagrams on the gateway's port (online/gateway/gateway.h):
//
//     key exchange       the initiator's message and the responder's answer: the session's id, each console's security
//                        parameter index and nonce, a message time that only grows, and both consoles' addresses
//                        encrypted under the session's cipher key; an HMAC-SHA1 under its authentication key closes it
//     NAT opening        asks the other console, through the gateways, to send a datagram to this console's public
//                        address, which opens the other console's NAT for what follows
//
// The keys of the association the exchange makes come from the same derivation a gateway's do (five HMAC-SHA1 values
// over a secret and the two nonces), with the session's authentication key as the HMAC key and the two console
// addresses as the secret: there is no Diffie-Hellman value between two consoles of an online session.
//
// Everything here works on byte spans the caller owns: no sockets, no clock and no random source. Every parser takes
// bytes from the network and checks each length before it reads. The stack that drives the messages is in
// online/sessions/peers.h. Built for the PC as well, for the host tests (tests/online_sessions_host).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include "online/gateway/gateway.h"
#include "online/presence/presence.h"

namespace xodk::online::sessions {

using presence::CONSOLE_ADDRESS_BYTES;
using presence::ConsoleAddress;
using presence::SESSION_ID_BYTES;
using presence::SESSION_KEY_BYTES;
using presence::SessionId;
using presence::SessionKey;

// --- Results

// What a call of the session stack answers. The numbers are the Winsock error codes the service's own network library
// gives a title for the same refusals.
enum class Result : uint32_t {
    SUCCESS = 0,
    INVALID_ARGUMENT = 10022,    // a session of a class that cannot be registered, an unregistered session, a lost address
    ALREADY_REGISTERED = 10037,  // the session's id is in the table
    WOULD_BLOCK = 10035,         // as much as may wait for an exchange waits already
    MESSAGE_TOO_LONG = 10040,    // more data and voice than one packet carries
    NO_BUFFERS = 10055,          // nothing left to hold what the call needs
    HOST_UNREACHABLE = 10065,    // the association with the console is lost
    NO_MORE_ENTRIES = 10102,     // the table is full
};

[[nodiscard]] const char *DescribeResult(Result result);

// --- A console's address

// The fields of a console address (36 bytes): the console's own IPv4 address, the address and UDP port its gateway
// sees it at (all three in network order), its Ethernet address and its online identification.
struct AddressFields {
    std::array<std::byte, 4> localAddress{};
    std::array<std::byte, 4> publicAddress{};
    uint16_t publicPort = 0;
    std::array<std::byte, 6> ethernetAddress{};
    std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> identification{};
};

[[nodiscard]] AddressFields ReadConsoleAddress(const ConsoleAddress &address);

// True for an address a console can be at: not 0.x.y.z, not 127.x.y.z, not a multicast address (224 to 239 first)
// and not 255.255.255.255. No other address is refused.
[[nodiscard]] bool IsUnicastAddress(const std::array<std::byte, 4> &address);

// --- Sessions and their keys

// The top three bits of a session id's first byte say what kind of session it is.
enum class SessionClass : uint8_t {
    SYSTEM_LINK = 0x00,   // consoles on one network, without a service
    ONLINE_PEER = 0x80,   // consoles of an online service
    TITLE_SERVER = 0xE0,  // a console and a title's server behind a gateway
    OTHER = 0xFF,         // any other bits: no session a console can register
};

[[nodiscard]] SessionClass GetSessionClass(const SessionId &sessionId);

inline constexpr size_t AUTHENTICATION_KEY_BYTES = gateway::AUTHENTICATION_KEY_BYTES;
inline constexpr size_t CIPHER_KEY_BYTES = crypto::cipher::TRIPLE_DES_KEY_BYTES;
// The part of an HMAC-SHA1 that closes a NAT-opening entry, a quality probe and its reply.
inline constexpr size_t SHORT_TAG_BYTES = 12;

// The two keys a console derives from a session's id and key: every message between the session's consoles that is
// not a packet of an association is authenticated with the first and, where it hides something, encrypted with the
// second (triple DES in CBC mode).
struct RegistrationKeys {
    std::array<std::byte, AUTHENTICATION_KEY_BYTES> authenticationKey{};
    std::array<std::byte, CIPHER_KEY_BYTES> cipherKey{};  // three DES keys with odd parity

    [[nodiscard]] bool operator==(const RegistrationKeys &other) const = default;
};

// The keys of a session: two HMAC-SHA1 values under hmacKey over the id followed by the key, the second with 1 added
// to the id's first byte. For an online session hmacKey is the session's key itself.
[[nodiscard]] RegistrationKeys DeriveRegistrationKeys(const SessionId &sessionId, const SessionKey &sessionKey, std::span<const std::byte> hmacKey);

// The first SHORT_TAG_BYTES of HMAC-SHA1 under a session's authentication key over first followed by second.
using ShortTag = std::array<std::byte, SHORT_TAG_BYTES>;
[[nodiscard]] ShortTag ComputeShortTag(const RegistrationKeys &keys, std::span<const std::byte> first, std::span<const std::byte> second);

// --- The table of registered sessions

// A console answers key exchanges and quality probes only for sessions the title registered. The table holds four
// sessions unless the title asks for another size.
inline constexpr size_t DEFAULT_KEY_TABLE_ENTRIES = 4;
inline constexpr size_t MAXIMUM_KEY_TABLE_ENTRIES = 16;

struct RegisteredKey {
    SessionId sessionId{};
    RegistrationKeys keys;
};

class KeyTable {
public:
    // capacity is limited to MAXIMUM_KEY_TABLE_ENTRIES.
    explicit KeyTable(size_t capacity = DEFAULT_KEY_TABLE_ENTRIES);

    // Registers an online session: INVALID_ARGUMENT for a session of any other class, ALREADY_REGISTERED for an id that
    // is in the table, NO_MORE_ENTRIES for a full table. System-link and title-server sessions, which the service's own
    // library registers as well, are not built: they are refused like the classes that library refuses.
    [[nodiscard]] Result Register(const SessionId &sessionId, const SessionKey &sessionKey);

    // Takes a session out of the table: INVALID_ARGUMENT when it is not there.
    [[nodiscard]] Result Unregister(const SessionId &sessionId);

    // The registration of a session; null when it is not registered. The pointer holds until the session is
    // unregistered.
    [[nodiscard]] const RegisteredKey *Find(const SessionId &sessionId) const;

    [[nodiscard]] size_t GetCount() const;
    [[nodiscard]] size_t GetCapacity() const;

private:
    std::array<RegisteredKey, MAXIMUM_KEY_TABLE_ENTRIES> entries{};
    std::array<bool, MAXIMUM_KEY_TABLE_ENTRIES> used{};
    size_t capacity;
};

// --- The key exchange between two consoles

inline constexpr uint16_t ENTRY_PEER_INITIATOR = 0x5800;
inline constexpr uint16_t ENTRY_PEER_RESPONDER = 0x5801;
inline constexpr uint16_t ENTRY_NAT_REQUEST = 0x5804;
inline constexpr uint16_t ENTRY_NAT_REPLY = 0x5805;
inline constexpr uint16_t ENTRY_QUALITY_PROBE = 0x5806;
inline constexpr uint16_t ENTRY_QUALITY_REPLY = 0x5807;
inline constexpr uint16_t ENTRY_AUTHENTICATION = 0x5881;  // an HMAC-SHA1 over the entries before it

inline constexpr size_t PEER_EXCHANGE_ENTRY_BYTES = 128;
inline constexpr size_t AUTHENTICATION_ENTRY_BYTES = gateway::ENTRY_HEADER_BYTES + crypto::hash::SHA1_DIGEST_BYTES;
// The UDP payload of either message of an online session: the four zero bytes, the exchange entry, the HMAC entry.
inline constexpr size_t PEER_EXCHANGE_DATAGRAM_BYTES = gateway::EXCHANGE_MARKER_BYTES + PEER_EXCHANGE_ENTRY_BYTES + AUTHENTICATION_ENTRY_BYTES;
inline constexpr size_t EXCHANGE_VECTOR_BYTES = 8;

using gateway::Nonce;
using gateway::SecurityIndex;

struct ExchangeFields {
    bool isResponse = false;         // the responder's answer; else the initiator's message
    SessionId sessionId{};
    SecurityIndex initiatorIndex{};  // the index the responder must put on packets to the initiator
    SecurityIndex responderIndex{};  // zero in the initiator's message
    Nonce initiatorNonce{};
    Nonce responderNonce{};          // zero in the initiator's message
    uint64_t messageTime = 0;        // one more for every key-exchange message a console sends
    std::array<std::byte, EXCHANGE_VECTOR_BYTES> vector{};  // random, new for every send: where the addresses' encryption starts
    ConsoleAddress initiatorAddress{};
    ConsoleAddress responderAddress{};
};

// Either message of the exchange into output (PEER_EXCHANGE_DATAGRAM_BYTES): the fields in the clear, the two
// addresses encrypted as one run under the session's cipher key, and the HMAC entry over the exchange entry as it
// travels.
[[nodiscard]] gateway::Result BuildExchangeMessage(const ExchangeFields &fields, const RegistrationKeys &keys, std::span<std::byte> output,
                                                   size_t *size);

// A received message's clear part. The addresses are zero until OpenExchangeMessage has run.
struct ExchangeMessage {
    ExchangeFields fields;
    std::span<const std::byte> authenticatedBytes;  // from the first entry up to the last entry, inside the datagram
    std::span<const std::byte> lastEntry;           // the whole last entry, inside the datagram
    std::span<const std::byte> sealedAddresses;     // inside the datagram
};

// Reads the clear fields of a key-exchange datagram whose first entry is an initiator's or a responder's of at least
// PEER_EXCHANGE_ENTRY_BYTES. MALFORMED for a broken entry chain or a shorter entry, UNEXPECTED_MESSAGE for another
// first entry.
[[nodiscard]] gateway::Result ParseExchangeMessage(std::span<const std::byte> datagram, ExchangeMessage *message);

// Checks the message under the session's keys and decrypts its addresses into message->fields: the last entry is an
// HMAC entry of AUTHENTICATION_ENTRY_BYTES and holds the HMAC of authenticatedBytes (AUTHENTICATION_FAILED otherwise).
[[nodiscard]] gateway::Result OpenExchangeMessage(const RegistrationKeys &keys, ExchangeMessage *message);

// The keys of the association an exchange makes: the gateway layer's derivation under the session's authentication
// key, with the initiator's address followed by the responder's as the secret.
[[nodiscard]] bool DerivePeerKeys(const RegistrationKeys &keys, const ConsoleAddress &initiatorAddress, const ConsoleAddress &responderAddress,
                                  const Nonce &initiatorNonce, const Nonce &responderNonce, gateway::SessionKeys *sessionKeys);

// Packets between two consoles are encrypted with single DES, under the first eight bytes of a direction's cipher key.
inline constexpr crypto::cipher::BlockCipher PEER_CIPHER = crypto::cipher::BlockCipher::DES;

// --- NAT opening

inline constexpr size_t NAT_ENTRY_BYTES = 46;
// The data of the message that carries a request through the gateways: the other console's online identification,
// then the entry.
inline constexpr size_t FORWARD_BODY_BYTES = gateway::ONLINE_IDENTIFICATION_BYTES + NAT_ENTRY_BYTES;
inline constexpr size_t FORWARD_MESSAGE_BYTES = gateway::MESSAGE_HEADER_BYTES + FORWARD_BODY_BYTES;
inline constexpr size_t NAT_REPLY_DATAGRAM_BYTES = gateway::EXCHANGE_MARKER_BYTES + NAT_ENTRY_BYTES;

// The purpose is read bit by bit: a reply with the quality bit belongs to a lookup whatever its other bit says.
inline constexpr uint16_t NAT_PURPOSE_KEY_EXCHANGE = 1;
inline constexpr uint16_t NAT_PURPOSE_QUALITY = 2;

struct NATEntry {
    bool isReply = false;     // sent back by the console that was asked, as a plain datagram
    uint16_t purpose = 0;
    SessionId sessionId{};
    Nonce exchangeId{};       // the initiator's nonce of a key exchange, or the id of a quality lookup
    std::array<std::byte, 4> reference{};  // the initiator's index of a key exchange, or the target's number in a lookup
    std::array<std::byte, 4> publicAddress{};  // where the asking console's gateway sees it
    uint16_t publicPort = 0;
};

// The entry alone (NAT_ENTRY_BYTES), with its tag under the session's authentication key.
[[nodiscard]] gateway::Result BuildNATEntry(const NATEntry &entry, const RegistrationKeys &keys, std::span<std::byte> output, size_t *size);

// The message that asks the sign-in's gateway to pass a request on (FORWARD_MESSAGE_BYTES): the header, the other
// console's identification and the entry.
[[nodiscard]] gateway::Result BuildForwardMessage(const std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> &target, const NATEntry &entry,
                                                  const RegistrationKeys &keys, std::span<std::byte> output, size_t *size);

// The reply as a datagram (NAT_REPLY_DATAGRAM_BYTES): the four zero bytes and the entry.
[[nodiscard]] gateway::Result BuildNATReply(const NATEntry &entry, const RegistrationKeys &keys, std::span<std::byte> output, size_t *size);

// The reply to a request as the asked console sends it: the four zero bytes, then the request's entry whole (with
// anything that followed its tag), its type changed to a reply's, the two bytes after its length set to 0, and a new
// tag over the entry as it then is. BUFFER_TOO_SMALL when output does not hold it.
[[nodiscard]] gateway::Result BuildNATReplyFromRequest(std::span<const std::byte> wholeRequest, const RegistrationKeys &keys,
                                                       std::span<std::byte> output, size_t *size);

// Reads an entry's fields without its tag: MALFORMED for fewer than NAT_ENTRY_BYTES, UNEXPECTED_MESSAGE for another
// type.
[[nodiscard]] gateway::Result ParseNATEntry(std::span<const std::byte> wholeEntry, NATEntry *entry);

// True when the entry's tag is right under the session's keys.
[[nodiscard]] bool IsNATEntryAuthentic(std::span<const std::byte> wholeEntry, const RegistrationKeys &keys);

// --- Timing between two consoles

// Either message of the exchange is sent again every second, nine times; the association is lost a second after the
// last repeat.
inline constexpr uint32_t PEER_REPEAT_PERIOD_SECONDS = 1;
inline constexpr uint32_t PEER_REPEAT_COUNT = 9;
// An empty pulse goes out when nothing was sent for this long, and the association is lost when nothing valid arrived
// for the loss time-out.
inline constexpr uint32_t PEER_PULSE_PERIOD_SECONDS = 20;
inline constexpr uint32_t PEER_LOSS_TIMEOUT_SECONDS = 130;

}  // namespace xodk::online::sessions
