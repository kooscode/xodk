// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Kerberos 5 messages (RFC 4120) of an online sign-in, with the RC4-HMAC encryption type (RFC 4757) and the
// service's own pre-authentication data: a machine asks for its account, each user and then the machine get a ticket
// from the authentication service, each request chained to the ticket before it, the last ticket buys a service
// ticket that comes with the address of the security gateway, and an AP-REQ and AP-REP prove that ticket to the
// gateway. Every function here works on buffers: nothing is sent, the time, the nonces and the random confounders are
// parameters, and a parser never reads outside what it is given. Built for the PC as well (tests/online_host).
//
//     kerberos::ASRequestInput input = {.gamertag = "Player One", .realm = "USERS.EXAMPLE", .clientKey = key, ...};
//     std::array<std::byte, kerberos::MAX_MESSAGE_BYTES> datagram;
//     size_t size;
//     if (kerberos::BuildASRequest(input, datagram, &size) != kerberos::Result::SUCCESS)
//         return;
//     ... send, receive reply ...
//     kerberos::KDCReply reply;
//     kerberos::TicketGrant grant;
//     if (kerberos::ParseKDCReply(received, &reply) == kerberos::Result::SUCCESS)
//         result = kerberos::ReadTicketGrant(reply, kerberos::SelectReplyKey(input), nonces, &grant);

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include "online/keys/keys.h"

namespace xodk::online::kerberos {

// --- Results

enum class Result : uint8_t {
    SUCCESS,
    BUFFER_TOO_SMALL,        // the message does not fit the buffer
    INVALID_INPUT,           // what a builder was given breaks a limit of the message
    MALFORMED,               // not the encoding of the message asked for
    WRONG_MESSAGE,           // another protocol version or message type
    UNSUPPORTED_ENCRYPTION,  // an encryption or key type other than RC4-HMAC with a 16-byte key
    INTEGRITY_FAILED,        // the checksum of encrypted data does not match: another key, or changed data
    NONCE_MISMATCH,          // the reply answers none of the requests sent
    MISSING_DATA,            // the pre-authentication entry the reply must carry is not there
    WRONG_SIZE,              // a fixed-size record has another size
    TIME_MISMATCH,           // the reply repeats none of the request times
};

[[nodiscard]] const char *DescribeResult(Result result);

// --- Limits and fixed values

// A message is one UDP datagram to or from port 88 of the server.
inline constexpr size_t MAX_MESSAGE_BYTES = 1472;
inline constexpr uint16_t SERVER_PORT = 88;
inline constexpr uint16_t CLIENT_PORT = 1257;

// The longest ticket a client keeps.
inline constexpr size_t MAX_TICKET_BYTES = 1024;

inline constexpr int64_t PROTOCOL_VERSION = 5;
inline constexpr int32_t ENCRYPTION_RC4_HMAC = 23;
inline constexpr size_t KEY_BYTES = 16;
inline constexpr size_t CONFOUNDER_BYTES = 8;

// Encrypted data is this much longer than what it holds: a 16-byte checksum and the confounder.
inline constexpr size_t ENCRYPTION_OVERHEAD_BYTES = 24;

// kdc-options of every request: bit 15, name canonicalization.
inline constexpr uint32_t REQUEST_OPTIONS = 0x00010000;

// The till time of every request, 2037-09-13 02:48:05 UTC ("20370913024805Z" in a message).
inline constexpr uint64_t REQUEST_TILL_TIME = 0x01E99885FCBFA080;

inline constexpr size_t MAX_USERS = 4;
inline constexpr size_t MAX_REQUESTED_SERVICES = 16;

// The realm a machine asks for its account in, and the realm of the last ticket of a chain.
inline constexpr std::string_view MACHINE_ACCOUNT_REALM = "MACS.XBOX.COM";
inline constexpr std::string_view COMBINED_TICKET_REALM = "XBOX.COM";

using Key = std::array<std::byte, KEY_BYTES>;
using Confounder = std::array<std::byte, CONFOUNDER_BYTES>;

// --- Encryption (RFC 4757)

// Key usage numbers, mixed into the key of each kind of encrypted data.
inline constexpr uint32_t USAGE_TIMESTAMP = 1;
inline constexpr uint32_t USAGE_TICKET_AUTHENTICATOR = 7;
inline constexpr uint32_t USAGE_REPLY_PART = 8;
inline constexpr uint32_t USAGE_GATEWAY_AUTHENTICATOR = 11;
inline constexpr uint32_t USAGE_GATEWAY_REPLY = 12;
inline constexpr uint32_t USAGE_SERVICE_REQUEST = 1201;
inline constexpr uint32_t USAGE_SERVICE_ADDRESSES = 1202;
inline constexpr uint32_t USAGE_ACCOUNT_CREATION = 1203;

// Encrypts plain into cipher, which is exactly ENCRYPTION_OVERHEAD_BYTES longer: the HMAC-MD5 checksum, then the
// confounder and plain under RC4. False, with cipher untouched, when the sizes do not fit.
[[nodiscard]] bool EncryptMessage(const Key &key, uint32_t usage, const Confounder &confounder, std::span<const std::byte> plain,
                                  std::span<std::byte> cipher);

// Decrypts cipher into work (at least cipher.size() - 16 bytes) and checks its checksum; *plain is then the part of
// work that holds the data. False when cipher is too short or the checksum does not match.
[[nodiscard]] bool DecryptMessage(const Key &key, uint32_t usage, std::span<const std::byte> cipher, std::span<std::byte> work,
                                  std::span<const std::byte> *plain);

// The longest data ComputeKeyedChecksum takes.
inline constexpr size_t MAX_CHECKSUM_DATA_BYTES = 64;

// The HMAC-MD5 checksum of RFC 4757 section 4 over data, under key and usage. False, with checksum zeroed, when data is
// longer than MAX_CHECKSUM_DATA_BYTES.
[[nodiscard]] bool ComputeKeyedChecksum(const Key &key, uint32_t usage, std::span<const std::byte> data, Key *checksum);

// The key that protects the service's own data of one request: that checksum with usage 1026, under key, over the
// request's nonce.
[[nodiscard]] Key DeriveNonceKey(const Key &key, uint32_t nonce);

// The key a chained request's timestamp and reply are encrypted with: the same checksum with usage 1024, under the
// client's key, over the session key of the ticket the request is chained to.
[[nodiscard]] Key DeriveChainedReplyKey(const Key &clientKey, const Key &previousSessionKey);

// --- Names

inline constexpr size_t MAX_NAME_COMPONENTS = 3;
inline constexpr size_t NAME_COMPONENT_BYTES = 64;

inline constexpr int32_t NAME_TYPE_SERVICE_INSTANCE = 2;
inline constexpr int32_t NAME_TYPE_ENTERPRISE = 10;

using Realm = std::array<char, keys::REALM_BYTES>;

// A principal name: its type and its strings, each NUL-terminated.
struct PrincipalName {
    int32_t type = 0;
    size_t componentCount = 0;
    std::array<std::array<char, NAME_COMPONENT_BYTES>, MAX_NAME_COMPONENTS> components{};
};

// A name of one or two strings; one that does not fit its field is cut.
[[nodiscard]] PrincipalName MakePrincipalName(int32_t type, std::string_view first, std::string_view second = {});

// The name an account signs in under: "gamertag@domain", or the gamertag alone without a domain, every space as an
// underscore, as an enterprise name.
[[nodiscard]] PrincipalName MakeClientName(std::string_view gamertag, std::string_view domain);

// The servers a sign-in looks up.
enum class Server : uint8_t {
    MACHINE_ACCOUNTS,  // gives a machine its account
    AUTHENTICATION,    // gives the chained tickets
    TICKET_GRANTING,   // gives service tickets
};

inline constexpr size_t HOST_NAME_BYTES = 32;

// The host name of a server: "AS.XBOXLIVE.COM" for the retail service, "AS.TTTT.XBOXLIVE.COM" for a title whose
// certificate carries the environment tag TTTT. NUL-terminated and zero to the end of the array, so that two names
// compare as arrays.
[[nodiscard]] std::array<char, HOST_NAME_BYTES> FormatHostName(Server server, std::string_view environmentTag);

// --- Message parts

enum class MessageType : uint8_t {
    UNKNOWN = 0,
    AS_REQUEST = 10,
    AS_REPLY = 11,
    TGS_REQUEST = 12,
    TGS_REPLY = 13,
    AP_REQUEST = 14,
    AP_REPLY = 15,
    SERVER_ERROR = 30,
};

// What a datagram claims to be, by its first byte.
[[nodiscard]] MessageType IdentifyMessage(std::span<const std::byte> datagram);

// Pre-authentication data types.
inline constexpr int32_t PREAUTHENTICATION_TICKET = 1;               // TGS request: the AP-REQ with the ticket
inline constexpr int32_t PREAUTHENTICATION_TIMESTAMP = 2;            // AS request: the encrypted time
inline constexpr int32_t PREAUTHENTICATION_PREVIOUS_TICKET = 130;    // AS request: the ticket the request is chained to
inline constexpr int32_t PREAUTHENTICATION_PAC_REQUEST = 131;        // AS and TGS request
inline constexpr int32_t PREAUTHENTICATION_SERVICE_REQUEST = 201;    // TGS request: the services asked for, encrypted
inline constexpr int32_t PREAUTHENTICATION_SERVICE_ADDRESSES = 202;  // TGS reply: where they are, encrypted
inline constexpr int32_t PREAUTHENTICATION_ACCOUNT_CREATION = 203;   // AS reply to a machine: its new account, encrypted
inline constexpr int32_t PREAUTHENTICATION_CLIENT_PROOF = 204;       // AS request: proof of the key before any decryption
inline constexpr int32_t PREAUTHENTICATION_ECHO = 205;               // AS request: bytes an earlier error handed out
inline constexpr int32_t PREAUTHENTICATION_CLIENT_VERSION = 206;     // AS and TGS request: the library and title versions

inline constexpr size_t MAX_PREAUTHENTICATION_ENTRIES = 8;

// One entry; value points into the message it was parsed from, or at what a builder is to write.
struct PreauthenticationEntry {
    int32_t type = 0;
    std::span<const std::byte> value;
};

struct PreauthenticationList {
    std::array<PreauthenticationEntry, MAX_PREAUTHENTICATION_ENTRIES> entries{};
    size_t count = 0;
};

// The first entry of this type; null when there is none.
[[nodiscard]] const PreauthenticationEntry *FindPreauthentication(const PreauthenticationList &list, int32_t type);

// EncryptedData: cipher points into the message it was parsed from.
struct EncryptedData {
    int32_t encryptionType = 0;
    std::span<const std::byte> cipher;
};

[[nodiscard]] Result ParseEncryptedData(std::span<const std::byte> encoded, EncryptedData *data);

// Encrypts plain under key and usage and writes it as EncryptedData into buffer; *size is what was written.
[[nodiscard]] Result BuildEncryptedData(const Key &key, uint32_t usage, const Confounder &confounder, std::span<const std::byte> plain,
                                        std::span<std::byte> buffer, size_t *size);

// --- Requests to the server

inline constexpr size_t MAX_ENCRYPTION_TYPES = 4;

// An AS or TGS request as its fields. Spans point into the parsed datagram, or at what a builder is to write.
struct KDCRequest {
    MessageType type = MessageType::UNKNOWN;
    PreauthenticationList preauthentication;
    uint32_t options = 0;
    bool hasClientName = false;
    PrincipalName clientName;
    Realm realm{};
    PrincipalName serviceName;
    bool hasFromTime = false;
    uint64_t fromTime = 0;
    uint64_t tillTime = 0;
    bool hasRenewTime = false;
    uint64_t renewTime = 0;
    uint32_t nonce = 0;
    std::array<int32_t, MAX_ENCRYPTION_TYPES> encryptionTypes{};
    size_t encryptionTypeCount = 0;

    // The encoded request body. A parser sets it (a server hashes it to check a TGS request's authenticator); a
    // builder that finds it set writes it as it is instead of the fields above.
    std::span<const std::byte> body;
};

// Writes the request body of request's fields.
[[nodiscard]] Result BuildRequestBody(const KDCRequest &request, std::span<std::byte> buffer, size_t *size);

[[nodiscard]] Result BuildKDCRequest(const KDCRequest &request, std::span<std::byte> buffer, size_t *size);

[[nodiscard]] Result ParseKDCRequest(std::span<const std::byte> datagram, KDCRequest *request);

// The longest echo an error may hand out.
inline constexpr size_t MAX_ECHO_BYTES = 40;

// What an AS request is made of. A user's request names the user's realm as serviceRealm; the machine's, which ends
// the chain, COMBINED_TICKET_REALM; a machine asking for its account gives its first credentials as gamertag and key,
// no domain, and MACHINE_ACCOUNT_REALM as both realms.
struct ASRequestInput {
    std::string_view gamertag;
    std::string_view domain;
    std::string_view realm;
    Key clientKey{};
    std::string_view serviceRealm;

    // The ticket of the exchange before this one in the chain, and its session key; an empty ticket for the first.
    std::span<const std::byte> previousTicket;
    Key previousSessionKey{};

    // The bytes the last trusted error handed out, or empty.
    std::span<const std::byte> echo;

    uint32_t titleId = 0;
    uint32_t titleVersion = 0;
    uint64_t now = 0;         // FILETIME
    uint32_t nonce = 0;       // random, new for every send
    Confounder confounder{};  // random
};

// The key the reply to this request is encrypted with: the client's key, or for a chained request the key derived from
// it and the previous session key.
[[nodiscard]] Key SelectReplyKey(const ASRequestInput &input);

[[nodiscard]] Result BuildASRequest(const ASRequestInput &input, std::span<std::byte> buffer, size_t *size);

// The client proof of an AS request, 48 bytes: the time, an HMAC-SHA1 of the upper-case gamertag under the client's
// key, and a SHA-1 that binds a second HMAC to the time.
inline constexpr size_t CLIENT_PROOF_BYTES = 48;

[[nodiscard]] std::array<std::byte, CLIENT_PROOF_BYTES> MakeClientProof(const Key &clientKey, std::string_view gamertag, uint64_t now);

// The client version entry: an HMAC-SHA1 under the nonce key, then the version text with its NUL. Returns its size;
// 0 when buffer is too small. An AS request's entry is keyed with the nonce key of the client's key and nonce 0,
// whatever the request's nonce; a TGS request's with that of the ticket's session key and the request's nonce.
[[nodiscard]] size_t WriteClientVersion(const Key &nonceKey, uint32_t titleId, uint32_t titleVersion, std::span<std::byte> buffer);

// --- Tickets

// What an AS or TGS exchange leaves the client with.
struct TicketGrant {
    std::array<std::byte, MAX_TICKET_BYTES> ticket{};  // the encoded Ticket as received
    size_t ticketBytes = 0;
    Key sessionKey{};
    PrincipalName clientName;
    Realm clientRealm{};
    uint64_t startTime = 0;                            // FILETIME
    uint64_t endTime = 0;
};

// --- The service ticket request

inline constexpr size_t SERVICE_REQUEST_BYTES = 108;

// A list of service ids travels in 48 bytes, and the results that answer it in slots laid out the same way. Up to
// twelve ids take the twelve first slots, 32 bits each. Thirteen to sixteen ids take the compact form: the first twelve
// ids below 256 in the first slots, one byte each, and the others in the four extra slots, 32 bits each.
inline constexpr size_t FIRST_SERVICE_SLOTS = 12;
inline constexpr size_t EXTRA_SERVICE_SLOTS = 4;
inline constexpr size_t SERVICE_SLOTS = FIRST_SERVICE_SLOTS + EXTRA_SERVICE_SLOTS;
inline constexpr size_t SERVICE_LIST_BYTES = 48;

// Where each id of a list travels: slots 0 to firstCount - 1 and FIRST_SERVICE_SLOTS to FIRST_SERVICE_SLOTS +
// extraCount - 1 hold ids; the others are unused and 0.
struct ServiceList {
    bool compact = false;
    size_t firstCount = 0;
    size_t extraCount = 0;
    std::array<uint32_t, SERVICE_SLOTS> ids{};
};

// Lays serviceIds (ascending, no duplicates, at most MAX_REQUESTED_SERVICES) out in slots. False when the list is
// empty or too long, or when the compact form has no room: more than four ids left for the extra slots.
[[nodiscard]] bool ArrangeServiceList(std::span<const uint32_t> serviceIds, ServiceList *list);

// The slot that holds serviceId, or SERVICE_SLOTS when the list does not hold it.
[[nodiscard]] size_t FindServiceSlot(const ServiceList &list, uint32_t serviceId);

// The id that names a request's ticket ("sg/S<id>"): the first slot's, or the first extra slot's when no first slot
// is used.
[[nodiscard]] uint32_t GetNamedService(const ServiceList &list);

// The list as its 48 bytes.
void WriteServiceList(const ServiceList &list, std::span<std::byte, SERVICE_LIST_BYTES> bytes);

// The list of serviceCount ids that 48 bytes hold; false when they cannot hold that many. The compact form does not
// say how many of its one-byte slots are used: its extra slots up to the first 0 count as used, and the one-byte slots
// hold the other ids.
[[nodiscard]] bool ParseServiceList(std::span<const std::byte, SERVICE_LIST_BYTES> bytes, uint32_t serviceCount, ServiceList *list);

// The services asked for, as the encrypted entry of a TGS request carries them.
struct ServiceRequest {
    uint32_t titleId = 0;
    uint32_t titleVersion = 0;
    uint32_t gameRegion = 0;
    std::array<uint64_t, MAX_USERS> userIds{};  // ascending; unused slots 0
    uint32_t serviceCount = 0;
    std::array<uint32_t, MAX_REQUESTED_SERVICES> serviceIds{};  // ascending
};

// False, with record untouched, when the service ids cannot be arranged (ArrangeServiceList).
[[nodiscard]] bool WriteServiceRequest(const ServiceRequest &request, std::span<std::byte, SERVICE_REQUEST_BYTES> record);

// Reads a record as a server does (ParseServiceList).
[[nodiscard]] Result ParseServiceRequest(std::span<const std::byte> record, ServiceRequest *request);

struct TGSRequestInput {
    // The last ticket of the chain, with its session key and the client names its reply gave.
    const TicketGrant *combinedTicket = nullptr;

    // The realm the combined ticket was asked for in.
    std::string_view realm = COMBINED_TICKET_REALM;

    // GetNamedService of the service ids names the ticket.
    ServiceRequest services;

    uint64_t now = 0;
    uint32_t nonce = 0;
    Confounder authenticatorConfounder{};
    Confounder serviceRequestConfounder{};
};

[[nodiscard]] Result BuildTGSRequest(const TGSRequestInput &input, std::span<std::byte> buffer, size_t *size);

// --- Replies from the server

// An AS or TGS reply as its fields; spans point into the datagram.
struct KDCReply {
    MessageType type = MessageType::UNKNOWN;
    PreauthenticationList preauthentication;
    Realm clientRealm{};
    PrincipalName clientName;
    std::span<const std::byte> ticket;  // the encoded Ticket
    EncryptedData encryptedPart;
};

[[nodiscard]] Result ParseKDCReply(std::span<const std::byte> datagram, KDCReply *reply);

[[nodiscard]] Result BuildKDCReply(const KDCReply &reply, std::span<std::byte> buffer, size_t *size);

// The encrypted part of a reply, in the clear; key points into the buffer it was parsed from.
struct ReplyPart {
    int32_t keyType = 0;
    std::span<const std::byte> key;
    uint32_t nonce = 0;
    uint32_t flags = 0;
    uint64_t authenticationTime = 0;
    bool hasStartTime = false;
    uint64_t startTime = 0;
    uint64_t endTime = 0;
    Realm serviceRealm{};
    PrincipalName serviceName;
};

// replyType is AS_REPLY or TGS_REPLY: the part is tagged for its reply.
[[nodiscard]] Result BuildReplyPart(const ReplyPart &part, MessageType replyType, std::span<std::byte> buffer, size_t *size);

// Takes a part tagged for either reply.
[[nodiscard]] Result ParseReplyPart(std::span<const std::byte> plain, ReplyPart *part);

// Decrypts a reply's encrypted part with replyKey and takes what the client keeps: the ticket (at most
// MAX_TICKET_BYTES), the session key (RC4-HMAC, 16 bytes), the client's name and realm, and the ticket's start and
// end. The part's nonce must be one of nonces, the nonces of every send of the request. A reply without a start time
// starts at its authentication time (RFC 4120 section 5.4.2).
[[nodiscard]] Result ReadTicketGrant(const KDCReply &reply, const Key &replyKey, std::span<const uint32_t> nonces, TicketGrant *grant);

// --- A machine's new account

inline constexpr size_t ACCOUNT_CREATION_BYTES = 84;

// The account in the reply to a machine that asked for one: the encrypted entry is opened with the nonce key of
// clientKey and each of nonces in turn. The record's other fields are zero; the caller stores it as the machine account.
[[nodiscard]] Result ReadAccountCreation(const KDCReply &reply, const Key &clientKey, std::span<const uint32_t> nonces, keys::AccountRecord *account);

// The entry's content in the clear: machine id, name, domain, realm and key.
void WriteAccountCreation(const keys::AccountRecord &account, std::span<std::byte, ACCOUNT_CREATION_BYTES> record);

[[nodiscard]] Result ParseAccountCreation(std::span<const std::byte> record, keys::AccountRecord *account);

// --- Service addresses

inline constexpr size_t SERVICE_ADDRESSES_BYTES = 224;

// A service's result: granted, with its port behind the gateway; not answered in this reply and to be asked for
// again, together with the others answered so; or (negative) refused.
inline constexpr uint32_t SERVICE_GRANTED = 0;
inline constexpr uint32_t SERVICE_ASK_AGAIN = 1;

// True for a result that is a failure: its top bit is set.
[[nodiscard]] bool IsFailure(uint32_t result);

struct ServiceResult {
    uint32_t serviceId = 0;
    uint32_t result = 0;
    uint16_t port = 0;
};

// What a TGS reply says beside its ticket. services holds the record's entries as they are, in the layout of the
// request's list (twelve entries, or in the compact form twelve with one-byte ids and four more); the record does not
// say which are used, so a client looks its own ids up in them (MatchServiceResults). When result is a failure the
// record's other fields are not taken over and read as 0.
struct ServiceAddresses {
    uint32_t result = 0;                            // of the whole request
    std::array<uint32_t, MAX_USERS> userResults{};  // in the order of the request's user ids
    std::array<uint32_t, MAX_USERS> userFlags{};
    uint32_t bandwidth = 0;                         // upper 24 bits: bits per second; low byte: seconds of burst
    std::array<std::byte, 4> gatewayAddress{};      // IPv4, network order
    std::array<ServiceResult, SERVICE_SLOTS> services{};
};

// The addresses in a TGS reply to a request for a list in this form: the encrypted entry is opened with the nonce key
// of sessionKey (the combined ticket's) and each of nonces in turn.
[[nodiscard]] Result ReadServiceAddresses(const KDCReply &reply, const Key &sessionKey, std::span<const uint32_t> nonces, bool compact,
                                          ServiceAddresses *addresses);

void WriteServiceAddresses(const ServiceAddresses &addresses, bool compact, std::span<std::byte, SERVICE_ADDRESSES_BYTES> record);

[[nodiscard]] Result ParseServiceAddresses(std::span<const std::byte> record, bool compact, ServiceAddresses *addresses);

// One requested service's answer.
struct ServiceAnswer {
    bool answered = false;  // false: the reply has no entry for the id, and the service counts as refused
    uint32_t result = 0;
    uint16_t port = 0;
};

// The answer to each slot of the request's list: the first entry of the reply with the slot's id, looked for among the
// first list.firstCount entries (all twelve in the compact form) for a first slot and among the four extra entries for
// an extra slot. Entries with ids that were not asked for are ignored.
[[nodiscard]] std::array<ServiceAnswer, SERVICE_SLOTS> MatchServiceResults(const ServiceAddresses &addresses, const ServiceList &list);

// --- Errors from the server

// The error codes a sign-in acts on (RFC 4120 section 7.5.9).
inline constexpr int32_t ERROR_CLIENT_UNKNOWN = 6;
inline constexpr int32_t ERROR_CLIENT_REVOKED = 18;
inline constexpr int32_t ERROR_TICKET_REVOKED = 20;
inline constexpr int32_t ERROR_PREAUTHENTICATION_FAILED = 24;
inline constexpr int32_t ERROR_PREAUTHENTICATION_REQUIRED = 25;
inline constexpr int32_t ERROR_INTEGRITY_CHECK_FAILED = 31;
inline constexpr int32_t ERROR_TICKET_EXPIRED = 32;
inline constexpr int32_t ERROR_CLOCK_SKEW = 37;

// A KRB-ERROR; spans point into the datagram.
struct KDCError {
    int32_t code = 0;
    uint64_t serverTime = 0;  // FILETIME, with the microseconds
    std::span<const std::byte> text;
    std::span<const std::byte> data;
};

// The realm and the service name an error also carries are not kept: a client has no use for them.
[[nodiscard]] Result ParseKDCError(std::span<const std::byte> datagram, KDCError *error);

[[nodiscard]] Result BuildKDCError(const KDCError &error, std::string_view realm, const PrincipalName &serviceName, std::span<std::byte> buffer,
                                   size_t *size);

// True when the error answers one of the requests sent: its text is exactly the four bytes of one of nonces, lowest
// byte first. Only such an error is acted on.
[[nodiscard]] bool IsErrorTrusted(const KDCError &error, std::span<const uint32_t> nonces);

// The bytes to send back in the echo entry of the next AS request: the error's data when it is 1 to MAX_ECHO_BYTES
// long, else empty.
[[nodiscard]] std::span<const std::byte> GetErrorEcho(const KDCError &error);

// --- Proving a ticket to a service (AP-REQ and AP-REP)

// ap-options bit 2: the service must answer with an AP-REP.
inline constexpr uint32_t OPTION_MUTUAL_AUTHENTICATION = 0x20000000;

// Checksum types: RSA-MD5 over a TGS request's body, and the gateway key exchange's HMAC, which is also the type of the
// key the gateway answers with.
inline constexpr int32_t CHECKSUM_MD5 = 7;
inline constexpr int32_t CHECKSUM_KEY_EXCHANGE = -131;

// An Authenticator in the clear; checksum points into the buffer it was parsed from, or at what a builder writes.
struct Authenticator {
    Realm clientRealm{};
    PrincipalName clientName;
    bool hasChecksum = false;
    int32_t checksumType = 0;
    std::span<const std::byte> checksum;
    uint64_t clientTime = 0;  // FILETIME; sent as seconds and microseconds
    bool hasSequenceNumber = false;
    uint32_t sequenceNumber = 0;
};

[[nodiscard]] Result BuildAuthenticator(const Authenticator &authenticator, std::span<std::byte> buffer, size_t *size);

[[nodiscard]] Result ParseAuthenticator(std::span<const std::byte> plain, Authenticator *authenticator);

// An AP-REQ; spans point into the datagram.
struct APRequest {
    uint32_t options = 0;
    std::span<const std::byte> ticket;
    EncryptedData authenticator;
};

[[nodiscard]] Result ParseAPRequest(std::span<const std::byte> encoded, APRequest *request);

// Writes an AP-REQ with ticket and authenticator, the latter encrypted under key and usage.
[[nodiscard]] Result BuildAPRequest(uint32_t options, std::span<const std::byte> ticket, const Authenticator &authenticator, const Key &key,
                                    uint32_t usage, const Confounder &confounder, std::span<std::byte> buffer, size_t *size);

// The AP-REQ of the gateway key exchange: mutual authentication asked for, the service ticket, and an authenticator
// under the ticket's session key with the client names of the ticket's reply, the time now, sequence number 0 and
// checksum, the key exchange's HMAC over its own message, as a checksum of type CHECKSUM_KEY_EXCHANGE.
[[nodiscard]] Result BuildGatewayRequest(const TicketGrant &serviceTicket, std::span<const std::byte> checksum, uint64_t now,
                                         const Confounder &confounder, std::span<std::byte> buffer, size_t *size);

// The encrypted part of an AP-REP in the clear; subkey points into the buffer it was parsed from.
struct APReplyPart {
    uint64_t clientTime = 0;
    bool hasSubkey = false;
    int32_t subkeyType = 0;
    std::span<const std::byte> subkey;
    bool hasSequenceNumber = false;
    uint32_t sequenceNumber = 0;
};

// Writes an AP-REP whose part is encrypted under key and usage.
[[nodiscard]] Result BuildAPReply(const APReplyPart &part, const Key &key, uint32_t usage, const Confounder &confounder, std::span<std::byte> buffer,
                                  size_t *size);

// Checks the gateway's AP-REP and copies its subkey into subkey: the part must decrypt under gatewayKey, repeat one of
// requestTimes (the times of the AP-REQs sent, compared to the microsecond) and carry a subkey of type
// CHECKSUM_KEY_EXCHANGE and of exactly subkey.size() bytes.
[[nodiscard]] Result ReadGatewayReply(std::span<const std::byte> encoded, const Key &gatewayKey, std::span<const uint64_t> requestTimes,
                                      std::span<std::byte> subkey);

// --- Cached tickets

inline constexpr size_t SESSION_KEY_CHECK_BYTES = 20;

// A session key as a ticket cache on the hard disk holds it.
struct StoredSessionKey {
    Key encrypted{};
    std::array<std::byte, SESSION_KEY_CHECK_BYTES> check{};
};

// Protects a session key for the cache: encrypted once with a key bound to each signed-in user's account key, in the
// order of userKeys (ascending user id), then once with a key bound to the hard-disk key, so that the ticket is of use
// only on this console to these users; check is an HMAC-SHA1 of the key in the clear.
[[nodiscard]] StoredSessionKey ProtectSessionKey(const Key &sessionKey, std::span<const keys::AccountKey> userKeys,
                                                 const keys::ConsoleKey &hardDiskKey);

// Undoes ProtectSessionKey; false when the check does not match, and the cache entry is to be deleted.
[[nodiscard]] bool RecoverSessionKey(const StoredSessionKey &stored, std::span<const keys::AccountKey> userKeys, const keys::ConsoleKey &hardDiskKey,
                                     Key *sessionKey);

enum class TicketAge : uint8_t {
    FRESH,    // not past the middle of its life: used without asking the server
    AGEING,   // valid but past the middle: a new one is fetched; this one serves when that fails
    EXPIRED,  // past its end
};

[[nodiscard]] TicketAge ClassifyTicketAge(uint64_t now, uint64_t startTime, uint64_t endTime);

// True when the clock has been set (later than 2002-01-10): with an unset clock the service-ticket cache is not used.
[[nodiscard]] bool IsClockSet(uint64_t now);

inline constexpr size_t COMBINED_TICKET_CACHE_KEY_BYTES = 40;

// What a cached combined ticket is found by: the machine id, then the four user ids in ascending order, unused slots 0.
[[nodiscard]] std::array<std::byte, COMBINED_TICKET_CACHE_KEY_BYTES> MakeCombinedTicketCacheKey(uint64_t machineId,
                                                                                                const std::array<uint64_t, MAX_USERS> &userIds);

}  // namespace xodk::online::kerberos
