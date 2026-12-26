// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The associations between consoles of "online/sessions/peers.h": the table and its secure addresses, the key exchange
// from either end with its repeats and its NAT opening, the packets on an established association, pulses, losses and
// the ways an association ends.

#include "online/sessions/peers.h"

#include <algorithm>
#include "online/gateway/bytes.h"

namespace xodk::online::sessions {

namespace {

constexpr Milliseconds REPEAT_PERIOD{PEER_REPEAT_PERIOD_SECONDS * 1000};
constexpr Milliseconds PULSE_PERIOD{PEER_PULSE_PERIOD_SECONDS * 1000};
constexpr Milliseconds LOSS_TIMEOUT{PEER_LOSS_TIMEOUT_SECONDS * 1000};

// A valid index of the other console: its first byte 0, the other three not all 0.
bool IsValidIndex(const SecurityIndex &index)
{
    return index[0] == std::byte{0} && (index[1] != std::byte{0} || index[2] != std::byte{0} || index[3] != std::byte{0});
}

// What a console's address in a key-exchange message must have for packets to reach it.
bool IsReachable(const AddressFields &address)
{
    return IsUnicastAddress(address.localAddress) && IsUnicastAddress(address.publicAddress) && address.publicPort != 0;
}

}  // namespace

const char *DescribeConnectStatus(ConnectStatus status)
{
    switch (status) {
    case ConnectStatus::IDLE:
        return "idle";
    case ConnectStatus::PENDING:
        return "pending";
    case ConnectStatus::CONNECTED:
        return "connected";
    case ConnectStatus::LOST:
        return "lost";
    }
    return "unknown status";
}

const char *DescribeExchangeOutcome(ExchangeOutcome outcome)
{
    switch (outcome) {
    case ExchangeOutcome::NONE:
        return "no key-exchange message has arrived";
    case ExchangeOutcome::ACCEPTED:
        return "accepted";
    case ExchangeOutcome::ANSWERED_AGAIN:
        return "answered again";
    case ExchangeOutcome::MALFORMED:
        return "dropped: malformed";
    case ExchangeOutcome::NOT_SIGNED_IN:
        return "dropped: the console is not signed in";
    case ExchangeOutcome::SESSION_NOT_REGISTERED:
        return "dropped: the session is not registered";
    case ExchangeOutcome::NO_ASSOCIATION:
        return "dropped: the index names no association";
    case ExchangeOutcome::WRONG_STATE:
        return "dropped: the association waits for no answer";
    case ExchangeOutcome::WRONG_NONCE:
        return "dropped: another exchange's nonce or session";
    case ExchangeOutcome::INVALID_INDEX:
        return "dropped: the sender's index is not a console's";
    case ExchangeOutcome::WRONG_TAG:
        return "dropped: the HMAC is wrong";
    case ExchangeOutcome::OWN_ADDRESS_DIFFERS:
        return "dropped: the address it names as this console's differs from this console's own";
    case ExchangeOutcome::SENDER_UNREACHABLE:
        return "dropped: the sender's address is not usable";
    case ExchangeOutcome::OLD_MESSAGE_TIME:
        return "dropped: its time is not later than the last one accepted";
    case ExchangeOutcome::IGNORED_AS_INITIATOR:
        return "ignored: this console stays the initiator";
    case ExchangeOutcome::NO_FREE_ASSOCIATION:
        return "dropped: no association is free";
    case ExchangeOutcome::FAILED:
        return "dropped: a key computation failed";
    }
    return "unknown outcome";
}

Peers::Peers(const PeerInterfaces &interfaces, size_t keyTableEntries) : interfaces(interfaces), keys(keyTableEntries)
{
    // The counter of the secure addresses starts at a random value, and the time of the key-exchange messages at the
    // clock's.
    std::array<std::byte, 2> counter{};
    interfaces.environment->FillRandom(counter);
    indexCounter = gateway::ReadLittleEndian16(counter);
    messageTime = interfaces.environment->GetSystemTime();
    interfaces.logon->SetDatagramHandler(this);
}

Peers::~Peers()
{
    interfaces.logon->SetDatagramHandler(nullptr);
}

// --- Sessions

Result Peers::RegisterKey(const SessionId &sessionId, const SessionKey &sessionKey)
{
    return keys.Register(sessionId, sessionKey);
}

Result Peers::UnregisterKey(const SessionId &sessionId)
{
    const RegisteredKey *key = keys.Find(sessionId);
    if (key == nullptr)
        return Result::INVALID_ARGUMENT;
    if (qualityHandler != nullptr)
        qualityHandler->HandleKeyUnregistered(sessionId);
    for (Association &association : associations) {
        if (association.state == State::FREE || association.key != key)
            continue;
        Lose(&association, true, gateway::DELETE_REASON_UNREGISTERED);
        Free(&association);
    }
    return keys.Unregister(sessionId);
}

const KeyTable &Peers::GetKeys() const
{
    return keys;
}

// --- The table

Peers::Association *Peers::FindByIndex(const SecureAddress &index)
{
    for (Association &association : associations) {
        if (association.state != State::FREE && association.localIndex == index)
            return &association;
    }
    return nullptr;
}

const Peers::Association *Peers::FindByIndex(const SecureAddress &index) const
{
    for (const Association &association : associations) {
        if (association.state != State::FREE && association.localIndex == index)
            return &association;
    }
    return nullptr;
}

Peers::Association *Peers::FindByConsole(const std::array<std::byte, 6> &ethernetAddress, const SessionId &sessionId)
{
    for (Association &association : associations) {
        if (association.state != State::FREE && association.peerEthernet == ethernetAddress && association.key->sessionId == sessionId)
            return &association;
    }
    return nullptr;
}

// A free slot, else the lost association that has been silent longest; null when neither exists.
Peers::Association *Peers::Allocate()
{
    Association *chosen = nullptr;
    for (Association &association : associations) {
        if (association.state == State::FREE) {
            chosen = &association;
            break;
        }
        if (association.state == State::LOST && (chosen == nullptr || association.lastReceived < chosen->lastReceived))
            chosen = &association;
    }
    if (chosen == nullptr)
        return nullptr;
    Free(chosen);
    AssignIndex(chosen);
    return chosen;
}

// An index is a zero byte, a counter that steps with every index made and skips 0 (its high byte first), and the slot.
void Peers::AssignIndex(Association *association)
{
    indexCounter++;
    if (indexCounter == 0)
        indexCounter++;
    size_t slot = static_cast<size_t>(association - associations.data()) + logon::FIRST_FREE_INDEX_SLOT;
    association->localIndex = {std::byte{0}, static_cast<std::byte>(indexCounter >> 8), static_cast<std::byte>(indexCounter & 0xFF),
                               static_cast<std::byte>(slot)};
}

// The slot is free again and its secure address names nothing. An association that was still in use ends here: the
// title's sockets learn of it.
void Peers::Free(Association *association)
{
    bool wasInUse = association->state != State::FREE && association->state != State::LOST;
    SecureAddress address = association->localIndex;
    DropQueue(association);
    *association = Association{};
    if (wasInUse)
        ReportLost(address);
}

void Peers::ReportLost(const SecureAddress &address)
{
    if (peerHandler != nullptr)
        peerHandler->HandlePeerLost(address);
}

bool Peers::HasKeys(const Association &association) const
{
    return association.state == State::RESPONDER_SENT || association.state == State::ESTABLISHED_SILENT || association.state == State::ESTABLISHED;
}

// The association is lost: an established one tells the other console when asked to, what waited on it is dropped,
// and its secure address stays as a lost one until the title gives it back or asks for the console again.
void Peers::Lose(Association *association, bool tellPeer, uint32_t reason)
{
    bool established = association->state == State::ESTABLISHED_SILENT || association->state == State::ESTABLISHED;
    if (tellPeer && established) {
        std::array<std::byte, gateway::MESSAGE_HEADER_BYTES + sizeof(uint32_t)> message;
        size_t size = 0;
        if (gateway::BuildDeleteMessage(reason, message, &size) == gateway::Result::SUCCESS)
            SendControl(association, std::span(message).first(size));
    }
    bool wasLost = association->state == State::LOST;
    DropQueue(association);
    association->keys = gateway::SessionKeys{};
    association->state = State::LOST;
    if (!wasLost)
        ReportLost(association->localIndex);
}

void Peers::EndAll(uint32_t reason)
{
    for (Association &association : associations) {
        if (association.state == State::FREE)
            continue;
        Lose(&association, true, reason);
        Free(&association);
    }
}

// --- Addresses

ConsoleAddress Peers::GetOwnAddress() const
{
    gateway::ConsoleDescription console;
    if (interfaces.logon->HasAssociation())
        console = interfaces.logon->GetConsoleDescription();
    return presence::MakeConsoleAddress(interfaces.transport->GetLocalAddress(), console, interfaces.transport->GetEthernetAddress());
}

Result Peers::TranslateAddress(const ConsoleAddress &address, const SessionId &sessionId, SecureAddress *secureAddress)
{
    AddressFields fields = ReadConsoleAddress(address);
    if (fields.ethernetAddress == interfaces.transport->GetEthernetAddress()) {
        *secureAddress = LOOPBACK_ADDRESS;
        return Result::SUCCESS;
    }
    const RegisteredKey *key = keys.Find(sessionId);
    if (key == nullptr || fields.publicAddress == std::array<std::byte, 4>{})
        return Result::INVALID_ARGUMENT;
    Association *association = FindByConsole(fields.ethernetAddress, sessionId);
    if (association != nullptr && association->state != State::LOST && association->peerAddress == address) {
        *secureAddress = association->localIndex;
        return Result::SUCCESS;
    }
    // A lost association is freed; one whose console has another address now is ended first, an established one with
    // a delete message. The time of the last key-exchange message accepted from the console carries over.
    uint64_t lastMessageTime = 0;
    bool hasMessageTime = false;
    if (association != nullptr) {
        lastMessageTime = association->lastMessageTime;
        hasMessageTime = association->hasMessageTime;
        Lose(association, true, gateway::DELETE_REASON_CLOSED);
        Free(association);
    }
    association = Allocate();
    if (association == nullptr)
        return Result::NO_MORE_ENTRIES;
    association->state = State::IDLE;
    association->lastMessageTime = lastMessageTime;
    association->hasMessageTime = hasMessageTime;
    association->key = key;
    association->peerAddress = address;
    association->peerEthernet = fields.ethernetAddress;
    association->lastReceived = currentTime;
    *secureAddress = association->localIndex;
    return Result::SUCCESS;
}

Result Peers::GetPeerAddress(const SecureAddress &secureAddress, ConsoleAddress *address, SessionId *sessionId) const
{
    const Association *association = FindByIndex(secureAddress);
    if (association == nullptr || association->state == State::LOST)
        return Result::INVALID_ARGUMENT;
    *address = association->peerAddress;
    *sessionId = association->key->sessionId;
    return Result::SUCCESS;
}

Result Peers::Connect(const SecureAddress &secureAddress)
{
    Association *association = FindByIndex(secureAddress);
    if (association == nullptr || association->state == State::LOST)
        return Result::INVALID_ARGUMENT;
    if (association->state == State::IDLE)
        StartExchange(association);
    return Result::SUCCESS;
}

ConnectStatus Peers::GetConnectStatus(const SecureAddress &secureAddress) const
{
    const Association *association = FindByIndex(secureAddress);
    if (association == nullptr)
        return ConnectStatus::LOST;
    switch (association->state) {
    case State::IDLE:
        return ConnectStatus::IDLE;
    case State::INITIATOR_SENT:
    case State::RESPONDER_SENT:
        return ConnectStatus::PENDING;
    case State::ESTABLISHED_SILENT:
    case State::ESTABLISHED:
        return ConnectStatus::CONNECTED;
    case State::FREE:
    case State::LOST:
        break;
    }
    return ConnectStatus::LOST;
}

Result Peers::UnregisterAddress(const SecureAddress &secureAddress)
{
    Association *association = FindByIndex(secureAddress);
    if (association == nullptr)
        return Result::INVALID_ARGUMENT;
    Lose(association, true, gateway::DELETE_REASON_UNREGISTERED);
    Free(association);
    return Result::SUCCESS;
}

bool Peers::GetAssociation(size_t slot, SecureAddress *secureAddress, ConnectStatus *status) const
{
    if (slot >= associations.size() || associations[slot].state == State::FREE)
        return false;
    *secureAddress = associations[slot].localIndex;
    *status = GetConnectStatus(associations[slot].localIndex);
    return true;
}

// --- The exchange, as the initiator

// Where the initiator's message goes: where the other console's datagrams came from once that is known; to its own
// address when both consoles are behind one public address; else to its public address and port.
logon::Endpoint Peers::GetExchangeEndpoint(const Association &association) const
{
    if (association.hasEndpoint)
        return association.endpoint;
    AddressFields peer = ReadConsoleAddress(association.peerAddress);
    if (peer.publicAddress == interfaces.logon->GetConsoleDescription().publicAddress)
        return logon::Endpoint{peer.localAddress, gateway::GATEWAY_PORT};
    return logon::Endpoint{peer.publicAddress, peer.publicPort};
}

void Peers::StartExchange(Association *association)
{
    interfaces.environment->FillRandom(association->initiatorNonce);
    association->isInitiator = true;
    association->state = State::INITIATOR_SENT;
    association->repeatsLeft = PEER_REPEAT_COUNT;
    association->nextRepeat = currentTime + REPEAT_PERIOD;
    // The time without a valid packet counts from the exchange's start: the answer to the exchange is no packet.
    association->lastReceived = currentTime;
    SendInitiatorMessage(association);
}

// The message with a new time and a new vector. Without the sign-in's association nothing is sent; the repeats still
// count.
void Peers::SendInitiatorMessage(Association *association)
{
    if (!interfaces.logon->HasAssociation())
        return;
    ExchangeFields fields;
    fields.sessionId = association->key->sessionId;
    fields.initiatorIndex = association->localIndex;
    fields.initiatorNonce = association->initiatorNonce;
    fields.messageTime = messageTime++;
    interfaces.environment->FillRandom(fields.vector);
    fields.initiatorAddress = GetOwnAddress();
    fields.responderAddress = association->peerAddress;
    size_t size = 0;
    if (BuildExchangeMessage(fields, association->key->keys, sendBuffer, &size) != gateway::Result::SUCCESS)
        return;
    SendDatagram(GetExchangeEndpoint(*association), std::span(sendBuffer).first(size));
    sentExchangeCount++;
    association->lastSent = currentTime;
}

// Asks the other console, through the sign-in's gateway, to send a datagram to this console's public address.
void Peers::SendNATRequest(Association *association)
{
    if (!interfaces.logon->HasAssociation())
        return;
    const gateway::ConsoleDescription &console = interfaces.logon->GetConsoleDescription();
    AddressFields peer = ReadConsoleAddress(association->peerAddress);
    // Two consoles behind one public address reach each other without it.
    if (peer.publicAddress == console.publicAddress)
        return;
    NATEntry entry;
    entry.purpose = NAT_PURPOSE_KEY_EXCHANGE;
    entry.sessionId = association->key->sessionId;
    entry.exchangeId = association->initiatorNonce;
    entry.reference = association->localIndex;
    entry.publicAddress = console.publicAddress;
    entry.publicPort = console.publicPort;
    std::array<std::byte, FORWARD_MESSAGE_BYTES> message;
    size_t size = 0;
    if (BuildForwardMessage(peer.identification, entry, association->key->keys, message, &size) != gateway::Result::SUCCESS)
        return;
    gateway::PacketContent content;
    content.transport = gateway::Transport::INTERNAL;
    content.data = std::span(message).first(size);
    if (interfaces.logon->SendPacket(content) == gateway::Result::SUCCESS)
        sentNATRequestCount++;
}

// --- The exchange, as the responder

// The answer with a new time and a new vector: the initiator's address as it sent it, then this console's.
void Peers::SendResponderMessage(Association *association)
{
    ExchangeFields fields;
    fields.isResponse = true;
    fields.sessionId = association->key->sessionId;
    fields.initiatorIndex = association->remoteIndex;
    fields.responderIndex = association->localIndex;
    fields.initiatorNonce = association->initiatorNonce;
    fields.responderNonce = association->responderNonce;
    fields.messageTime = messageTime++;
    interfaces.environment->FillRandom(fields.vector);
    fields.initiatorAddress = association->initiatorAddress;
    fields.responderAddress = association->responderAddress;
    size_t size = 0;
    if (BuildExchangeMessage(fields, association->key->keys, sendBuffer, &size) != gateway::Result::SUCCESS)
        return;
    SendDatagram(association->endpoint, std::span(sendBuffer).first(size));
    sentExchangeCount++;
    association->lastSent = currentTime;
}

// --- What arrives

void Peers::HandleDatagram(std::span<const std::byte> datagram, const gateway::DatagramHeader &header, const logon::Endpoint &from, Milliseconds now)
{
    // A probe's time of arrival is taken before anything else is done with it.
    uint64_t receivedMicroseconds = interfaces.environment->GetMicroseconds();
    currentTime = now;
    if (header.kind == gateway::DatagramKind::PROTECTED) {
        Association *association = FindByIndex(header.index);
        if (association != nullptr && HasKeys(*association))
            HandlePeerPacket(association, datagram, from);
        else
            droppedPacketCount++;
        return;
    }
    if (header.kind != gateway::DatagramKind::KEY_EXCHANGE)
        return;
    std::span<const std::byte> entries = datagram.subspan(gateway::EXCHANGE_MARKER_BYTES);
    gateway::EntryReader reader(entries);
    gateway::Entry first;
    if (!gateway::EntryReader::IsWellFormed(entries) || reader.ReadNext(&first) != gateway::ReadStep::ITEM) {
        droppedMessageCount++;
        return;
    }
    switch (first.type) {
    case ENTRY_PEER_INITIATOR:
    case ENTRY_PEER_RESPONDER:
        HandleExchange(datagram, from);
        break;
    case ENTRY_NAT_REPLY:
        HandleNATReply(first.whole, from);
        break;
    case ENTRY_QUALITY_PROBE:
    case ENTRY_QUALITY_REPLY:
        if (qualityHandler != nullptr)
            qualityHandler->HandleQualityEntry(first.type, entries, from, receivedMicroseconds, now);
        break;
    default:
        // A request to open a NAT counts only from the gateway's tunnel, and nothing else is a console's to answer.
        droppedMessageCount++;
        break;
    }
}

// Either message of the exchange. Every failed check drops it without an answer; what became of it is kept for a log.
void Peers::HandleExchange(std::span<const std::byte> datagram, const logon::Endpoint &from)
{
    ExchangeMessage message;
    exchangeTrace.count++;
    exchangeTrace.from = from;
    exchangeTrace.hasAddresses = false;
    exchangeTrace.ownAddress = GetOwnAddress();
    ExchangeOutcome outcome = ExchangeOutcome::MALFORMED;
    if (ParseExchangeMessage(datagram, &message) == gateway::Result::SUCCESS) {
        exchangeTrace.isResponse = message.fields.isResponse;
        if (!interfaces.logon->HasAssociation())
            outcome = ExchangeOutcome::NOT_SIGNED_IN;
        else
            outcome = message.fields.isResponse ? HandleResponderMessage(&message, from) : HandleInitiatorMessage(&message, from);
    }
    exchangeTrace.outcome = outcome;
    if (outcome != ExchangeOutcome::ACCEPTED && outcome != ExchangeOutcome::ANSWERED_AGAIN)
        droppedMessageCount++;
}

// An initiator's message, checked in this order: the session is registered; the initiator's index is a console's; the
// HMAC; the address it names as this console's equals this console's address as it is now, in every byte; the
// initiator's own address can be reached; its time is later than the last one accepted from that console.
ExchangeOutcome Peers::HandleInitiatorMessage(ExchangeMessage *message, const logon::Endpoint &from)
{
    const ExchangeFields &fields = message->fields;
    const RegisteredKey *key = keys.Find(fields.sessionId);
    if (key == nullptr)
        return ExchangeOutcome::SESSION_NOT_REGISTERED;
    if (!IsValidIndex(fields.initiatorIndex))
        return ExchangeOutcome::INVALID_INDEX;
    gateway::Result opened = OpenExchangeMessage(key->keys, message);
    if (opened != gateway::Result::SUCCESS)
        return opened == gateway::Result::AUTHENTICATION_FAILED ? ExchangeOutcome::WRONG_TAG : ExchangeOutcome::FAILED;
    ConsoleAddress ownAddress = exchangeTrace.ownAddress;
    AddressFields sender = ReadConsoleAddress(fields.initiatorAddress);
    exchangeTrace.hasAddresses = true;
    exchangeTrace.senderAddress = fields.initiatorAddress;
    exchangeTrace.namedAddress = fields.responderAddress;
    if (fields.responderAddress != ownAddress)
        return ExchangeOutcome::OWN_ADDRESS_DIFFERS;
    if (!IsReachable(sender))
        return ExchangeOutcome::SENDER_UNREACHABLE;

    // The association with the sender, by its Ethernet address and the session. The times compare as signed numbers.
    Association *association = FindByConsole(sender.ethernetAddress, fields.sessionId);
    if (association != nullptr && association->hasMessageTime &&
        static_cast<int64_t>(fields.messageTime) <= static_cast<int64_t>(association->lastMessageTime))
        return ExchangeOutcome::OLD_MESSAGE_TIME;
    if (association != nullptr && association->state == State::INITIATOR_SENT) {
        // Both consoles started an exchange: the one with the higher Ethernet address stays the initiator and ignores
        // the other's message; the other gives its own exchange up and answers, on the association it has.
        std::array<std::byte, 6> ownEthernet = interfaces.transport->GetEthernetAddress();
        if (std::lexicographical_compare(sender.ethernetAddress.begin(), sender.ethernetAddress.end(), ownEthernet.begin(), ownEthernet.end()))
            return ExchangeOutcome::IGNORED_AS_INITIATOR;
    } else if (association != nullptr && association->state == State::RESPONDER_SENT && association->initiatorNonce == fields.initiatorNonce) {
        // The message this console is answering, again: the answer goes out once more.
        association->lastMessageTime = fields.messageTime;
        association->endpoint = from;
        SendResponderMessage(association);
        return ExchangeOutcome::ANSWERED_AGAIN;
    } else if (association != nullptr && association->state != State::IDLE) {
        // An association that stands, one that answers another exchange and a lost one end without a word to the
        // other console; the new association gets a secure address of its own.
        Free(association);
        association = nullptr;
    }
    bool isNew = association == nullptr;
    if (isNew) {
        association = Allocate();
        if (association == nullptr)
            return ExchangeOutcome::NO_FREE_ASSOCIATION;
        association->peerAddress = fields.initiatorAddress;
        association->peerEthernet = sender.ethernetAddress;
    }

    // An association the title made (idle, or waiting for an answer of its own) keeps the address the title gave for
    // the console: the keys come from that one, and the answer carries it.
    gateway::SessionKeys derived;
    Nonce responderNonce{};
    interfaces.environment->FillRandom(responderNonce);
    if (!DerivePeerKeys(key->keys, association->peerAddress, ownAddress, fields.initiatorNonce, responderNonce, &derived)) {
        if (isNew)
            *association = Association{};
        return ExchangeOutcome::FAILED;
    }
    association->state = State::RESPONDER_SENT;
    association->key = key;
    association->initiatorAddress = association->peerAddress;
    association->responderAddress = ownAddress;
    association->isInitiator = false;
    association->remoteIndex = fields.initiatorIndex;
    association->initiatorNonce = fields.initiatorNonce;
    association->responderNonce = responderNonce;
    association->keys = derived;
    association->window = gateway::ReplayWindow{};
    association->nextSequenceNumber = 1;
    association->endpoint = from;
    association->hasEndpoint = true;
    association->lastMessageTime = fields.messageTime;
    association->hasMessageTime = true;
    association->repeatsLeft = PEER_REPEAT_COUNT;
    association->nextRepeat = currentTime + REPEAT_PERIOD;
    association->lastReceived = currentTime;
    SendResponderMessage(association);
    return ExchangeOutcome::ACCEPTED;
}

// An answer, checked in this order: its index names an association of this console's; its time is later than the last
// one accepted; the association waits for an answer, or took one and has received nothing since; the nonce and the
// session are the exchange's; the responder's index is a console's; the HMAC; the address it names as this console's
// equals this console's own; the responder's address can be reached.
ExchangeOutcome Peers::HandleResponderMessage(ExchangeMessage *message, const logon::Endpoint &from)
{
    const ExchangeFields &fields = message->fields;
    Association *association = FindByIndex(fields.initiatorIndex);
    if (association == nullptr || from.port == 0)
        return ExchangeOutcome::NO_ASSOCIATION;
    if (association->hasMessageTime && static_cast<int64_t>(fields.messageTime) <= static_cast<int64_t>(association->lastMessageTime))
        return ExchangeOutcome::OLD_MESSAGE_TIME;
    if (association->state != State::INITIATOR_SENT && association->state != State::ESTABLISHED_SILENT)
        return ExchangeOutcome::WRONG_STATE;
    if (!association->isInitiator || fields.initiatorNonce != association->initiatorNonce || fields.sessionId != association->key->sessionId)
        return ExchangeOutcome::WRONG_NONCE;
    if (!IsValidIndex(fields.responderIndex))
        return ExchangeOutcome::INVALID_INDEX;
    gateway::Result opened = OpenExchangeMessage(association->key->keys, message);
    if (opened != gateway::Result::SUCCESS)
        return opened == gateway::Result::AUTHENTICATION_FAILED ? ExchangeOutcome::WRONG_TAG : ExchangeOutcome::FAILED;
    exchangeTrace.hasAddresses = true;
    exchangeTrace.senderAddress = fields.responderAddress;
    exchangeTrace.namedAddress = fields.initiatorAddress;
    if (fields.initiatorAddress != exchangeTrace.ownAddress)
        return ExchangeOutcome::OWN_ADDRESS_DIFFERS;
    if (!IsReachable(ReadConsoleAddress(fields.responderAddress)))
        return ExchangeOutcome::SENDER_UNREACHABLE;

    association->lastMessageTime = fields.messageTime;
    association->hasMessageTime = true;
    // The same answer again derives nothing: the initiator only sends what waits, or a pulse, once more. Another
    // answer gives new keys; the sequence numbers go on from where they were.
    bool repeated = association->state == State::ESTABLISHED_SILENT && fields.responderNonce == association->responderNonce;
    if (!repeated) {
        gateway::SessionKeys derived;
        if (!DerivePeerKeys(association->key->keys, fields.initiatorAddress, fields.responderAddress, fields.initiatorNonce, fields.responderNonce,
                            &derived))
            return ExchangeOutcome::FAILED;
        association->initiatorAddress = fields.initiatorAddress;
        association->responderAddress = fields.responderAddress;
        association->remoteIndex = fields.responderIndex;
        association->responderNonce = fields.responderNonce;
        association->keys = derived;
        if (association->state == State::INITIATOR_SENT) {
            association->window = gateway::ReplayWindow{};
            association->nextSequenceNumber = 1;
        }
        association->state = State::ESTABLISHED_SILENT;
    }
    association->endpoint = from;
    association->hasEndpoint = true;
    SendQueueOrPulse(association);
    return ExchangeOutcome::ACCEPTED;
}

// The other console answered a request to open its NAT: its datagram's sender is where the initiator's message goes
// from now on, and at once. Checked in this order: the entry's length; a reply for a lookup goes to the lookups; the
// session is registered; the tag under that session's keys; the key-exchange bit; the index names an association of
// this console's that waits for an answer; the nonce. The address and port in the entry are not looked at.
void Peers::HandleNATReply(std::span<const std::byte> wholeEntry, const logon::Endpoint &from)
{
    NATEntry entry;
    if (ParseNATEntry(wholeEntry, &entry) != gateway::Result::SUCCESS) {
        droppedMessageCount++;
        return;
    }
    if ((entry.purpose & NAT_PURPOSE_QUALITY) != 0) {
        if (qualityHandler != nullptr)
            qualityHandler->HandleNATReply(entry, wholeEntry, from, currentTime);
        return;
    }
    const RegisteredKey *key = keys.Find(entry.sessionId);
    Association *association = FindByIndex(entry.reference);
    if (key == nullptr || !IsNATEntryAuthentic(wholeEntry, key->keys) || (entry.purpose & NAT_PURPOSE_KEY_EXCHANGE) == 0 || association == nullptr ||
        association->state != State::INITIATOR_SENT || entry.exchangeId != association->initiatorNonce) {
        droppedMessageCount++;
        return;
    }
    association->endpoint = from;
    association->hasEndpoint = true;
    SendInitiatorMessage(association);
}

// A request to open this console's NAT, passed on by the gateway: for a registered session and with the right tag it
// is sent back as a reply, with a tag of its own, straight to the public address it names. This console's own
// address plays no part: a console whose address the other holds wrongly answers all the same.
void Peers::HandleForwardedMessage(std::span<const std::byte> body, Milliseconds now)
{
    currentTime = now;
    NATEntry entry;
    if (body.size() < gateway::ONLINE_IDENTIFICATION_BYTES ||
        ParseNATEntry(body.subspan(gateway::ONLINE_IDENTIFICATION_BYTES), &entry) != gateway::Result::SUCCESS || entry.isReply) {
        droppedMessageCount++;
        return;
    }
    std::span<const std::byte> request = body.subspan(gateway::ONLINE_IDENTIFICATION_BYTES);
    const RegisteredKey *key = keys.Find(entry.sessionId);
    size_t size = 0;
    if (key == nullptr || !IsNATEntryAuthentic(request, key->keys) ||
        BuildNATReplyFromRequest(request, key->keys, sendBuffer, &size) != gateway::Result::SUCCESS) {
        droppedMessageCount++;
        return;
    }
    SendDatagram(logon::Endpoint{entry.publicAddress, entry.publicPort}, std::span(sendBuffer).first(size));
    answeredNATRequestCount++;
}

// A packet on an association that has its keys. The first valid one establishes the association and fixes where the
// other console is; a delete message ends it without an answer.
void Peers::HandlePeerPacket(Association *association, std::span<const std::byte> datagram, const logon::Endpoint &from)
{
    const gateway::DirectionKeys &incoming = association->isInitiator ? association->keys.responderToInitiator
                                                                      : association->keys.initiatorToResponder;
    gateway::OpenedPacket packet;
    if (gateway::OpenPacket(incoming, PEER_CIPHER, &association->window, datagram, plainBuffer, &packet) != gateway::Result::SUCCESS) {
        droppedPacketCount++;
        return;
    }
    association->lastReceived = currentTime;
    if (association->state != State::ESTABLISHED) {
        bool wasAnswering = association->state == State::RESPONDER_SENT;
        association->state = State::ESTABLISHED;
        association->endpoint = from;
        association->hasEndpoint = true;
        // What the responder's title sent before the initiator's first packet goes out now.
        if (wasAnswering)
            SendQueue(association);
    }
    if (packet.content.transport != gateway::Transport::INTERNAL) {
        if (peerHandler != nullptr)
            peerHandler->HandlePeerPacket(association->localIndex, packet);
        return;
    }
    gateway::ControlMessage message;
    if (gateway::ParseControlMessage(packet.content.data, &message) == gateway::Result::SUCCESS && message.type == gateway::MESSAGE_DELETE)
        Lose(association, false, 0);
}

// --- Packets

// A packet of a title's TCP or UDP socket is tested against the sign-in's bandwidth limit once it is sealed: one the
// limit drops has taken its sequence number, so the other console sees a gap, and counts as the association's last
// send. Packets with voice, whose sockets the limit exempts as a whole, and the stacks' own messages are not tested.
bool Peers::SendOnAssociation(Association *association, const gateway::PacketContent &content)
{
    const gateway::DirectionKeys &outgoing = association->isInitiator ? association->keys.initiatorToResponder
                                                                      : association->keys.responderToInitiator;
    size_t size = 0;
    if (gateway::SealPacket(outgoing, PEER_CIPHER, association->remoteIndex, association->nextSequenceNumber, content, sendBuffer, &size) !=
        gateway::Result::SUCCESS)
        return false;
    association->nextSequenceNumber++;
    association->lastSent = currentTime;
    bool isLimited = content.transport == gateway::Transport::TCP || content.transport == gateway::Transport::UDP;
    if (isLimited && !TakeBandwidth(size)) {
        limitedPacketCount++;
        return true;
    }
    SendDatagram(association->endpoint, std::span(sendBuffer).first(size));
    return true;
}

// True when a sealed packet of datagramBytes may leave under the sign-in's bandwidth limit, which takes its line
// time. The limit is the one the sign-in's latest reply set, new with each reply; its clock is read at each packet,
// so the allowance comes back as the time passes, not by the steps of Update.
bool Peers::TakeBandwidth(size_t datagramBytes)
{
    // What the datagram is on the wire beside the sealed packet: an IP header without options and a UDP header.
    constexpr size_t IP_AND_UDP_HEADER_BYTES = 28;
    constexpr uint64_t MICROSECONDS_PER_MILLISECOND = 1000;
    auto tick = static_cast<uint32_t>(interfaces.environment->GetMicroseconds() / MICROSECONDS_PER_MILLISECOND);
    uint32_t limitCount = interfaces.logon->GetBandwidthLimitCount();
    if (limitCount != appliedLimitCount) {
        appliedLimitCount = limitCount;
        bandwidthLimit.Set(interfaces.logon->GetBandwidthLimit(), tick);
    }
    return bandwidthLimit.TakePacket(IP_AND_UDP_HEADER_BYTES + datagramBytes, tick);
}

void Peers::SendControl(Association *association, std::span<const std::byte> message)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::INTERNAL;
    content.data = message;
    // A message that cannot be sealed is one more lost datagram.
    static_cast<void>(SendOnAssociation(association, content));
}

// Sends what waits on the association in the order it was handed in; true when anything did.
bool Peers::SendQueue(Association *association)
{
    size_t slot = static_cast<size_t>(association - associations.data());
    bool sent = false;
    for (;;) {
        QueuedPacket *next = nullptr;
        for (QueuedPacket &packet : queue) {
            if (packet.used && packet.slot == slot && (next == nullptr || packet.order < next->order))
                next = &packet;
        }
        if (next == nullptr)
            return sent;
        next->content.data = std::span(next->bytes).first(next->dataBytes);
        next->content.voice = std::span(next->bytes).subspan(next->dataBytes, next->voiceBytes);
        static_cast<void>(SendOnAssociation(association, next->content));
        next->used = false;
        sent = true;
    }
}

// The exchange is over for the initiator: what waited goes out, or with nothing waiting an empty pulse, so that the
// responder learns of it.
void Peers::SendQueueOrPulse(Association *association)
{
    if (SendQueue(association))
        return;
    std::array<std::byte, gateway::MESSAGE_HEADER_BYTES> pulse;
    size_t size = 0;
    if (gateway::BuildPulse(pulse, &size) == gateway::Result::SUCCESS)
        SendControl(association, std::span(pulse).first(size));
}

void Peers::DropQueue(const Association *association)
{
    size_t slot = static_cast<size_t>(association - associations.data());
    for (QueuedPacket &packet : queue) {
        if (packet.slot == slot)
            packet.used = false;
    }
}

Result Peers::Send(const SecureAddress &secureAddress, const gateway::PacketContent &content)
{
    if (content.data.size() + content.voice.size() > gateway::MAXIMUM_DATA_BYTES)
        return Result::MESSAGE_TOO_LONG;
    Association *association = FindByIndex(secureAddress);
    if (association == nullptr || association->state == State::LOST)
        return Result::HOST_UNREACHABLE;
    if (association->state == State::ESTABLISHED_SILENT || association->state == State::ESTABLISHED)
        return SendOnAssociation(association, content) ? Result::SUCCESS : Result::NO_BUFFERS;

    // The packet waits for the exchange, which an idle association starts now. It is taken while less than a send
    // buffer's bytes of its socket wait, whatever its own length.
    QueuedPacket *free = nullptr;
    size_t waitingBytes = 0;
    for (QueuedPacket &packet : queue) {
        if (!packet.used) {
            if (free == nullptr)
                free = &packet;
            continue;
        }
        if (packet.content.transport == content.transport && packet.content.sourcePort == content.sourcePort)
            waitingBytes += packet.dataBytes + packet.voiceBytes;
    }
    if (waitingBytes >= SEND_BUFFER_BYTES)
        return Result::WOULD_BLOCK;
    if (free == nullptr)
        return Result::NO_BUFFERS;
    free->used = true;
    free->slot = static_cast<size_t>(association - associations.data());
    free->order = nextQueueOrder++;
    free->content = content;
    free->dataBytes = content.data.size();
    free->voiceBytes = content.voice.size();
    std::copy(content.data.begin(), content.data.end(), free->bytes.begin());
    std::copy(content.voice.begin(), content.voice.end(), free->bytes.begin() + content.data.size());
    if (association->state == State::IDLE)
        StartExchange(association);
    return Result::SUCCESS;
}

void Peers::SetPeerHandler(PeerHandler *handler)
{
    peerHandler = handler;
}

void Peers::SetQualityHandler(QualityHandler *handler)
{
    qualityHandler = handler;
}

void Peers::SendDatagram(const logon::Endpoint &to, std::span<const std::byte> datagram)
{
    // A datagram the network does not take is one more lost datagram.
    static_cast<void>(interfaces.transport->Send(gateway::GATEWAY_PORT, to, datagram));
}

bool Peers::IsSignedIn() const
{
    return interfaces.logon->HasAssociation();
}

Milliseconds Peers::GetCurrentTime() const
{
    return currentTime;
}

// --- Each frame

void Peers::Update(Milliseconds now)
{
    currentTime = now;
    // When the sign-in ends, every association with another console ends with it; the registered sessions stay.
    bool signedIn = interfaces.logon->HasAssociation();
    if (wasSignedIn && !signedIn)
        EndAll(gateway::DELETE_REASON_CLOSED);
    wasSignedIn = signedIn;

    for (Association &association : associations) {
        bool exchanging = association.state == State::INITIATOR_SENT || association.state == State::RESPONDER_SENT;
        if (exchanging && now >= association.nextRepeat) {
            // A second after the last repeat without what the exchange waits for, the association is lost.
            if (association.repeatsLeft == 0) {
                Lose(&association, false, 0);
                continue;
            }
            association.repeatsLeft--;
            association.nextRepeat += REPEAT_PERIOD;
            if (association.state == State::INITIATOR_SENT) {
                SendInitiatorMessage(&association);
                SendNATRequest(&association);
            } else {
                SendResponderMessage(&association);
            }
            continue;
        }
        if (association.state != State::ESTABLISHED_SILENT && association.state != State::ESTABLISHED)
            continue;
        if (now - association.lastReceived >= LOSS_TIMEOUT) {
            Lose(&association, true, gateway::DELETE_REASON_CLOSED);
            continue;
        }
        if (now - association.lastSent >= PULSE_PERIOD) {
            std::array<std::byte, gateway::MESSAGE_HEADER_BYTES> pulse;
            size_t size = 0;
            if (gateway::BuildPulse(pulse, &size) == gateway::Result::SUCCESS)
                SendControl(&association, std::span(pulse).first(size));
            // A pulse that could not be sealed is not tried again before the next period.
            association.lastSent = now;
        }
    }
}

// --- For logs and tests

size_t Peers::GetAssociationCount() const
{
    return static_cast<size_t>(std::count_if(associations.begin(), associations.end(), [](const Association &association) {
        return association.state != State::FREE;
    }));
}

uint32_t Peers::GetSentExchangeCount() const
{
    return sentExchangeCount;
}

uint32_t Peers::GetSentNATRequestCount() const
{
    return sentNATRequestCount;
}

uint32_t Peers::GetDroppedMessageCount() const
{
    return droppedMessageCount;
}

uint32_t Peers::GetLimitedPacketCount() const
{
    return limitedPacketCount;
}

// The rate of the limit the next packet is tested against.
uint32_t Peers::GetBandwidthRate() const
{
    return interfaces.logon->GetBandwidthLimitCount() != appliedLimitCount ? sessions::GetBandwidthRate(interfaces.logon->GetBandwidthLimit())
                                                                           : bandwidthLimit.GetRate();
}

uint32_t Peers::GetDroppedPacketCount() const
{
    return droppedPacketCount;
}

uint32_t Peers::GetAnsweredNATRequestCount() const
{
    return answeredNATRequestCount;
}

const ExchangeTrace &Peers::GetExchangeTrace() const
{
    return exchangeTrace;
}

}  // namespace xodk::online::sessions
