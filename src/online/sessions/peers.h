// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A console's associations with the other consoles of its sessions, beside the one its sign-in holds with the gateway
// (online/logon/logon.h): the sessions the title registered, a table of associations, the key exchange that makes one
// (online/sessions/sessions.h) run from either end, the packets that travel on it and its end.
//
// A joining console has the host's address, the session's id and its key from a search. It registers the key, asks for
// the secure address that stands for the host in that session, and connects or just sends: the first packet starts the
// exchange, and what is sent meanwhile waits on the association. The host registers the key when it creates the
// session and does nothing more: it answers the exchange by itself, and the joining console shows up as the sender of
// the first packet that arrives.
//
//     sessions::Peers peers({&logon, &transport, &environment});
//     peers.RegisterKey(sessionId, sessionKey);
//     peers.TranslateAddress(hostAddress, sessionId, &host);     // 0.x.y.z
//     peers.Send(host, content);                                  // starts the exchange; the packet waits for it
//     // each frame, after logon.Update(now): peers.Update(now);
//     // peers.GetConnectStatus(host) == sessions::ConnectStatus::CONNECTED
//
// The initiator's message goes out again every second, nine times; from the first repeat on, a request to open the
// other console's NAT travels with it through the two gateways. An association sends an empty pulse after 20 s without
// a packet of its own and is lost after 130 s without a valid one from the other console. Each console takes the
// other's address and port from the datagrams of the exchange and from the first valid packet, never later.
//
// Peers has no thread and never waits. It takes the datagrams on the gateway's port that the sign-in does not claim,
// so the sign-in must be stepped before it each frame. The table holds 30 associations. Packets that wait for an
// exchange are bounded as each socket's send buffer bounds them: a packet is taken while fewer than 16 384 bytes of
// its socket (its transport and source port) wait, whatever its own length. A title's sockets reach the associations
// through online/sessions/socket_interface.h. A title's TCP and UDP packets fall under the sign-in's bandwidth limit
// (online/sessions/bandwidth_limit.h): one that exceeds it is sealed, takes its sequence number and is dropped, and
// its Send answers SUCCESS all the same. Not built: system-link and title-server sessions.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include "online/logon/logon.h"
#include "online/sessions/bandwidth_limit.h"
#include "online/sessions/sessions.h"

namespace xodk::online::sessions {

using logon::Milliseconds;

// The address a title's sockets use for another console of a session: the console's own security parameter index of
// the association, 0.x.y.z.
using SecureAddress = gateway::SecurityIndex;

// What a console's own address in a session translates to.
inline constexpr SecureAddress LOOPBACK_ADDRESS = {std::byte{127}, std::byte{0}, std::byte{0}, std::byte{1}};

// The associations with other consoles, and the packets that can wait for exchanges at one time.
inline constexpr size_t MAXIMUM_PEER_ASSOCIATIONS = 30;
// The bytes of one socket that may wait for exchanges before its next send is refused, and the packets the pool holds.
inline constexpr size_t SEND_BUFFER_BYTES = 16384;
inline constexpr size_t MAXIMUM_QUEUED_PACKETS = 16;

// What became of a key-exchange message that arrived.
enum class ExchangeOutcome : uint8_t {
    NONE,                    // none has arrived
    ACCEPTED,                // an initiator's message was answered, or an answer established the association
    ANSWERED_AGAIN,          // the initiator's message this console was answering already: the answer went out once more
    MALFORMED,               // its entries or its exchange entry's length are not as the format requires
    NOT_SIGNED_IN,           // the console holds no association with its sign-in's gateway
    SESSION_NOT_REGISTERED,  // an initiator's message for a session the title has not registered
    NO_ASSOCIATION,          // an answer whose index names no association of this console's
    WRONG_STATE,             // an answer for an association that waits for none
    WRONG_NONCE,             // an answer to another exchange, or for another session
    INVALID_INDEX,           // the sender's index is not one a console uses
    WRONG_TAG,               // the HMAC entry is missing, misplaced or wrong
    OWN_ADDRESS_DIFFERS,     // the address the message names as this console's is not this console's current address
    SENDER_UNREACHABLE,      // the sender's address has no usable local address, public address or port
    OLD_MESSAGE_TIME,        // its time is not later than the last one accepted from the sender
    IGNORED_AS_INITIATOR,    // both consoles started an exchange and this one, with the higher Ethernet address, stays the initiator
    NO_FREE_ASSOCIATION,     // the table is full
    FAILED,                  // a key computation could not run
};

[[nodiscard]] const char *DescribeExchangeOutcome(ExchangeOutcome outcome);

// The last key-exchange message that arrived, for a log: a first run between two consoles that fails says why.
struct ExchangeTrace {
    uint32_t count = 0;              // key-exchange messages that have arrived
    bool isResponse = false;
    ExchangeOutcome outcome = ExchangeOutcome::NONE;
    logon::Endpoint from;
    bool hasAddresses = false;       // the message's tag was right and its addresses were decrypted
    ConsoleAddress senderAddress{};  // the address the sender gave as its own
    ConsoleAddress namedAddress{};   // the address it named as this console's
    ConsoleAddress ownAddress{};     // this console's address when the message arrived
};

// Where an association is, as a title sees it.
enum class ConnectStatus : uint8_t {
    IDLE = 0,       // made, nothing sent yet
    PENDING = 1,    // the exchange is under way, or answered and waiting for the initiator's first packet
    CONNECTED = 2,
    LOST = 3,       // also for an address that names no association
};

[[nodiscard]] const char *DescribeConnectStatus(ConnectStatus status);

// What takes a title's packets from other consoles, and learns of associations that end.
class PeerHandler {
public:
    virtual ~PeerHandler() = default;

    // packet's data and voice point into buffers that are valid during the call only.
    virtual void HandlePeerPacket(const SecureAddress &from, const gateway::OpenedPacket &packet) = 0;

    // The association behind address has ended, by whichever end and for whatever reason: nothing travels on it any
    // more, and a send to the address is refused. Called once for an association, after its state has changed.
    virtual void HandlePeerLost(const SecureAddress &address) = 0;
};

// What takes the datagrams and events that belong to measuring connections (online/sessions/quality.h).
class QualityHandler {
public:
    virtual ~QualityHandler() = default;

    // A probe or its reply: the entry and what follows it in the datagram, and when it arrived.
    virtual void HandleQualityEntry(uint16_t type, std::span<const std::byte> entryAndRest, const logon::Endpoint &from, uint64_t receivedMicroseconds,
                                    Milliseconds now) = 0;

    // An authentic-looking NAT-opening reply for a lookup: the handler checks its tag under the target's keys.
    virtual void HandleNATReply(const NATEntry &entry, std::span<const std::byte> wholeEntry, const logon::Endpoint &from, Milliseconds now) = 0;

    // The title unregistered a session.
    virtual void HandleKeyUnregistered(const SessionId &sessionId) = 0;
};

struct PeerInterfaces {
    logon::Logon *logon = nullptr;
    logon::Transport *transport = nullptr;
    logon::Environment *environment = nullptr;
};

class Peers final : public logon::DatagramHandler {
public:
    // The interfaces outlive the Peers, which takes the sign-in's datagrams for the consoles' sessions until it is
    // destroyed.
    explicit Peers(const PeerInterfaces &interfaces, size_t keyTableEntries = DEFAULT_KEY_TABLE_ENTRIES);
    ~Peers() override;
    Peers(const Peers &) = delete;
    Peers &operator=(const Peers &) = delete;

    // --- Sessions

    // Registers a session's id and key (KeyTable::Register).
    [[nodiscard]] Result RegisterKey(const SessionId &sessionId, const SessionKey &sessionKey);

    // Ends every association of the session, each told with a delete message, then takes the session out of the table.
    [[nodiscard]] Result UnregisterKey(const SessionId &sessionId);

    [[nodiscard]] const KeyTable &GetKeys() const;

    // --- Addresses

    // The console's own address: its public address, port and identification are zero while it is not signed in.
    [[nodiscard]] ConsoleAddress GetOwnAddress() const;

    // The secure address of a console in a session, making an idle association when there is none; nothing is sent.
    // The console's own address gives LOOPBACK_ADDRESS. INVALID_ARGUMENT for an unregistered session or an address
    // without a public address; NO_MORE_ENTRIES when every association is in use. An association is found by the
    // console's Ethernet address and the session's id: a lost one is freed and a new one made, and so is one whose
    // console address has changed in any byte.
    [[nodiscard]] Result TranslateAddress(const ConsoleAddress &address, const SessionId &sessionId, SecureAddress *secureAddress);

    // The console address and session behind a secure address: INVALID_ARGUMENT for a lost one and for one that names
    // no association.
    [[nodiscard]] Result GetPeerAddress(const SecureAddress &secureAddress, ConsoleAddress *address, SessionId *sessionId) const;

    // Starts the exchange of an idle association; INVALID_ARGUMENT for a lost one and for one that names no
    // association.
    [[nodiscard]] Result Connect(const SecureAddress &secureAddress);

    [[nodiscard]] ConnectStatus GetConnectStatus(const SecureAddress &secureAddress) const;

    // Ends an association, told with a delete message when it was established, and frees its secure address.
    [[nodiscard]] Result UnregisterAddress(const SecureAddress &secureAddress);

    // The association in a slot of the table (0 to MAXIMUM_PEER_ASSOCIATIONS - 1), for a caller that watches every
    // association, the ones other consoles started included: its secure address and where it is. False for a free
    // slot.
    [[nodiscard]] bool GetAssociation(size_t slot, SecureAddress *secureAddress, ConnectStatus *status) const;

    // --- Packets

    // Sends a title's packet to a console: at once on an established association; one that is idle starts its
    // exchange, and until the exchange is over the packet waits. WOULD_BLOCK when SEND_BUFFER_BYTES or more of the
    // same socket wait already, a socket being a transport and a source port (what a socket that does not wait
    // answers when its send buffer is full; there are no sockets here to wait on), NO_BUFFERS when the pool has no
    // packet left, MESSAGE_TOO_LONG for more data and voice than a packet carries, HOST_UNREACHABLE for a lost
    // association and for an address that names none. SUCCESS also for a TCP or UDP packet that the sign-in's
    // bandwidth limit drops: the limit is below what a socket sees.
    [[nodiscard]] Result Send(const SecureAddress &secureAddress, const gateway::PacketContent &content);

    // Who gets the packets from other consoles and learns of ended associations; null for nobody.
    void SetPeerHandler(PeerHandler *handler);

    // Who measures connections; null for nobody.
    void SetQualityHandler(QualityHandler *handler);

    // One step, once a frame after the sign-in's: repeats, pulses, losses, and the end of every association when the
    // sign-in has ended.
    void Update(Milliseconds now);

    // --- For the layer that measures connections

    // A plain datagram from the gateway's port.
    void SendDatagram(const logon::Endpoint &to, std::span<const std::byte> datagram);

    // True while the console is signed in.
    [[nodiscard]] bool IsSignedIn() const;

    [[nodiscard]] Milliseconds GetCurrentTime() const;

    // --- For logs and tests

    [[nodiscard]] size_t GetAssociationCount() const;
    [[nodiscard]] uint32_t GetSentExchangeCount() const;      // key-exchange messages sent, either kind
    [[nodiscard]] uint32_t GetSentNATRequestCount() const;    // requests handed to the sign-in's gateway
    [[nodiscard]] uint32_t GetDroppedMessageCount() const;    // key-exchange and NAT messages that failed a check
    [[nodiscard]] uint32_t GetDroppedPacketCount() const;     // packets that did not open
    [[nodiscard]] uint32_t GetLimitedPacketCount() const;     // a title's packets the bandwidth limit dropped
    [[nodiscard]] uint32_t GetBandwidthRate() const;          // the limit's rate in force, in bits per second; 0: none
    [[nodiscard]] uint32_t GetAnsweredNATRequestCount() const;  // requests to open this console's NAT that it answered
    [[nodiscard]] const ExchangeTrace &GetExchangeTrace() const;

    // logon::DatagramHandler
    void HandleDatagram(std::span<const std::byte> datagram, const gateway::DatagramHeader &header, const logon::Endpoint &from,
                        Milliseconds now) override;
    void HandleForwardedMessage(std::span<const std::byte> body, Milliseconds now) override;

private:
    enum class State : uint8_t {
        FREE,
        IDLE,
        INITIATOR_SENT,      // the initiator's message is out and repeated
        RESPONDER_SENT,      // the answer is out and repeated until the initiator's first packet
        ESTABLISHED_SILENT,  // the answer was accepted; nothing valid has arrived yet
        ESTABLISHED,
        LOST,
    };

    struct Association {
        State state = State::FREE;
        SecureAddress localIndex{};
        const RegisteredKey *key = nullptr;
        ConsoleAddress peerAddress{};
        std::array<std::byte, 6> peerEthernet{};
        ConsoleAddress initiatorAddress{};  // the two addresses the keys were derived from
        ConsoleAddress responderAddress{};
        bool isInitiator = false;
        SecurityIndex remoteIndex{};
        Nonce initiatorNonce{};
        Nonce responderNonce{};
        gateway::SessionKeys keys;
        gateway::ReplayWindow window;
        uint32_t nextSequenceNumber = 1;
        logon::Endpoint endpoint;  // where the other console's datagrams came from
        bool hasEndpoint = false;
        uint64_t lastMessageTime = 0;  // of the last key-exchange message accepted from the other console
        bool hasMessageTime = false;
        uint32_t repeatsLeft = 0;
        Milliseconds nextRepeat{0};
        Milliseconds lastSent{0};
        Milliseconds lastReceived{0};
    };

    struct QueuedPacket {
        bool used = false;
        size_t slot = 0;
        uint32_t order = 0;
        gateway::PacketContent content;
        size_t dataBytes = 0;
        size_t voiceBytes = 0;
        std::array<std::byte, gateway::MAXIMUM_DATA_BYTES> bytes{};  // the data, then the voice
    };

    [[nodiscard]] Association *FindByIndex(const SecureAddress &index);
    [[nodiscard]] const Association *FindByIndex(const SecureAddress &index) const;
    [[nodiscard]] Association *FindByConsole(const std::array<std::byte, 6> &ethernetAddress, const SessionId &sessionId);
    [[nodiscard]] Association *Allocate();
    void AssignIndex(Association *association);
    void Free(Association *association);
    void Lose(Association *association, bool tellPeer, uint32_t reason);
    void ReportLost(const SecureAddress &address);
    [[nodiscard]] bool HasKeys(const Association &association) const;

    void StartExchange(Association *association);
    void SendInitiatorMessage(Association *association);
    void SendResponderMessage(Association *association);
    void SendNATRequest(Association *association);
    [[nodiscard]] logon::Endpoint GetExchangeEndpoint(const Association &association) const;
    void HandleExchange(std::span<const std::byte> datagram, const logon::Endpoint &from);
    [[nodiscard]] ExchangeOutcome HandleInitiatorMessage(ExchangeMessage *message, const logon::Endpoint &from);
    [[nodiscard]] ExchangeOutcome HandleResponderMessage(ExchangeMessage *message, const logon::Endpoint &from);
    void HandleNATReply(std::span<const std::byte> wholeEntry, const logon::Endpoint &from);
    void HandlePeerPacket(Association *association, std::span<const std::byte> datagram, const logon::Endpoint &from);

    [[nodiscard]] bool SendOnAssociation(Association *association, const gateway::PacketContent &content);
    [[nodiscard]] bool TakeBandwidth(size_t datagramBytes);
    void SendControl(Association *association, std::span<const std::byte> message);
    bool SendQueue(Association *association);
    void SendQueueOrPulse(Association *association);
    void DropQueue(const Association *association);
    void EndAll(uint32_t reason);

    PeerInterfaces interfaces;
    PeerHandler *peerHandler = nullptr;
    QualityHandler *qualityHandler = nullptr;
    KeyTable keys;
    std::array<Association, MAXIMUM_PEER_ASSOCIATIONS> associations{};
    std::array<QueuedPacket, MAXIMUM_QUEUED_PACKETS> queue{};
    uint32_t nextQueueOrder = 0;
    uint16_t indexCounter = 0;
    uint64_t messageTime = 0;  // of the next key-exchange message
    Milliseconds currentTime{0};
    bool wasSignedIn = false;
    uint32_t sentExchangeCount = 0;
    uint32_t sentNATRequestCount = 0;
    uint32_t droppedMessageCount = 0;
    uint32_t droppedPacketCount = 0;
    uint32_t limitedPacketCount = 0;
    uint32_t answeredNATRequestCount = 0;
    BandwidthLimit bandwidthLimit;        // one for every association and both kinds of socket
    uint32_t appliedLimitCount = 0;       // the sign-in's count of bandwidth words when the limit was last set
    ExchangeTrace exchangeTrace;
    std::array<std::byte, gateway::MAXIMUM_DATA_BYTES> plainBuffer{};
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> sendBuffer{};
};

}  // namespace xodk::online::sessions
