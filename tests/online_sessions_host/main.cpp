// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests of the consoles' own sessions (src/online/sessions) on the build machine: the keys of a session and the table
// of registered sessions, the key exchange's messages and the NAT-opening entry, then two signed-in consoles that
// reach each other over a simulated network (the exchange from either end and from both at once, its repeats and the
// NAT opening through the gateways, packets both ways, pulses, losses and every way an association ends), each
// console's code also against a second console written from the formats alone (simulated_console.h), the
// measuring of a connection (the listener, the lookup, their pacing and the figures), and a stack's sockets over the
// associations: IP packets to and from the packets of an association, what waits for an exchange, the size limit,
// every way an association ends as the stack's connections see it, and the heap left alone by a packet either way.

#include <memory>
#include "online/sessions/quality.h"
#include "online/sessions/socket_interface.h"
#include "simulated_console.h"

constexpr char SUITE_NAME[] = "online_sessions_host";
#include "service_test.h"

namespace {

using logon::Endpoint;
using simulated::SimulatedConsole;

// An online session's id (its first byte's top three bits are 100) and key.
const sessions::SessionId SESSION = {std::byte{0x8A}, std::byte{0x11}, std::byte{0x22}, std::byte{0x33},
                                     std::byte{0x44}, std::byte{0x55}, std::byte{0x66}, std::byte{0x77}};
const sessions::SessionKey SESSION_KEY = MakeArray<16>(0x20);
const sessions::SessionId OTHER_SESSION = {std::byte{0x9F}, std::byte{0x01}, std::byte{0x02}, std::byte{0x03},
                                           std::byte{0x04}, std::byte{0x05}, std::byte{0x06}, std::byte{0x07}};

std::string Describe(sessions::Result result)
{
    return sessions::DescribeResult(result);
}

void Check(const std::string &name, sessions::Result got, sessions::Result wanted)
{
    Check(name, Describe(got), Describe(wanted));
}

void Check(const std::string &name, gateway::Result got, gateway::Result wanted)
{
    Check(name, std::string(gateway::DescribeResult(got)), std::string(gateway::DescribeResult(wanted)));
}

void Check(const std::string &name, sessions::ConnectStatus got, sessions::ConnectStatus wanted)
{
    Check(name, std::string(sessions::DescribeConnectStatus(got)), std::string(sessions::DescribeConnectStatus(wanted)));
}

// A console address from its parts.
sessions::ConsoleAddress MakeAddress(const logon::IPv4Address &local, const Endpoint &publicEndpoint, uint8_t ethernetLast, uint8_t identification)
{
    sessions::ConsoleAddress address{};
    std::copy(local.begin(), local.end(), address.begin());
    std::copy(publicEndpoint.address.begin(), publicEndpoint.address.end(), address.begin() + 4);
    address[8] = static_cast<std::byte>(publicEndpoint.port >> 8);
    address[9] = static_cast<std::byte>(publicEndpoint.port & 0xFF);
    address[10] = std::byte{0x00};
    address[11] = std::byte{0x50};
    address[12] = std::byte{0xF2};
    address[15] = static_cast<std::byte>(ethernetLast);
    for (size_t index = 0; index < 20; index++)
        address[16 + index] = static_cast<std::byte>(identification + index);
    return address;
}

// --- Keys

// A session's class, its two keys against the same derivation written out here, and the table's codes.
void TestKeys()
{
    Check("an id whose first byte is 0x8A is an online session", sessions::GetSessionClass(SESSION) == sessions::SessionClass::ONLINE_PEER);
    sessions::SessionId id = SESSION;
    id[0] = std::byte{0x1F};
    Check("0x1F a system-link session", sessions::GetSessionClass(id) == sessions::SessionClass::SYSTEM_LINK);
    id[0] = std::byte{0xE1};
    Check("0xE1 a title server's", sessions::GetSessionClass(id) == sessions::SessionClass::TITLE_SERVER);
    id[0] = std::byte{0xC0};
    Check("0xC0 none a console registers", sessions::GetSessionClass(id) == sessions::SessionClass::OTHER);

    // HMAC-SHA1 under the key over the id and the key, and over the same with 1 added to the first byte.
    Bytes message(SESSION.begin(), SESSION.end());
    message.insert(message.end(), SESSION_KEY.begin(), SESSION_KEY.end());
    crypto::hash::SHA1Digest first = crypto::hash::ComputeHMACSHA1(SESSION_KEY, message);
    message[0] = std::byte{0x8B};
    crypto::hash::SHA1Digest second = crypto::hash::ComputeHMACSHA1(SESSION_KEY, message);
    Bytes cipherKey(first.begin() + 16, first.end());
    cipherKey.insert(cipherKey.end(), second.begin(), second.end());
    crypto::cipher::SetDESOddParity(cipherKey);
    sessions::RegistrationKeys keys = sessions::DeriveRegistrationKeys(SESSION, SESSION_KEY, SESSION_KEY);
    Check("the authentication key is the first 16 bytes of the first value", Dump(keys.authenticationKey), Dump(std::span(first).first(16)));
    Check("the cipher key its last 4 bytes and the second value, with odd parity", Dump(keys.cipherKey), Dump(cipherKey));
    sessions::SessionId wrapping = SESSION;
    wrapping[0] = std::byte{0xFF};
    message.assign(wrapping.begin(), wrapping.end());
    message.insert(message.end(), SESSION_KEY.begin(), SESSION_KEY.end());
    first = crypto::hash::ComputeHMACSHA1(SESSION_KEY, message);
    message[0] = std::byte{0x00};
    second = crypto::hash::ComputeHMACSHA1(SESSION_KEY, message);
    cipherKey.assign(first.begin() + 16, first.end());
    cipherKey.insert(cipherKey.end(), second.begin(), second.end());
    crypto::cipher::SetDESOddParity(cipherKey);
    Check("the 1 added to a first byte of 0xFF makes it 0 and carries no further",
          Dump(sessions::DeriveRegistrationKeys(wrapping, SESSION_KEY, SESSION_KEY).cipherKey), Dump(cipherKey));

    sessions::KeyTable table;
    Check("a table holds four sessions", table.GetCapacity(), 4);
    Check("an online session is registered", table.Register(SESSION, SESSION_KEY), sessions::Result::SUCCESS);
    Check("with its keys", table.Find(SESSION) != nullptr && table.Find(SESSION)->keys == keys);
    Check("the same id again", table.Register(SESSION, SESSION_KEY), sessions::Result::ALREADY_REGISTERED);
    Check("which is Winsock's 10037", static_cast<uint32_t>(sessions::Result::ALREADY_REGISTERED), 10037);
    id[0] = std::byte{0xC5};
    Check("a session of a class no console registers", table.Register(id, SESSION_KEY), sessions::Result::INVALID_ARGUMENT);
    Check("which is 10022", static_cast<uint32_t>(sessions::Result::INVALID_ARGUMENT), 10022);
    id[0] = std::byte{0x05};
    Check("a system-link session is refused: it is not built", table.Register(id, SESSION_KEY), sessions::Result::INVALID_ARGUMENT);
    for (uint8_t number = 1; number < 4; number++) {
        id = SESSION;
        id[7] = static_cast<std::byte>(number);
        Check("another session is registered", table.Register(id, SESSION_KEY), sessions::Result::SUCCESS);
    }
    Check("a fifth session", table.Register(OTHER_SESSION, SESSION_KEY), sessions::Result::NO_MORE_ENTRIES);
    Check("which is 10102", static_cast<uint32_t>(sessions::Result::NO_MORE_ENTRIES), 10102);
    Check("a session that is not registered cannot be unregistered", table.Unregister(OTHER_SESSION), sessions::Result::INVALID_ARGUMENT);
    Check("a registered one can", table.Unregister(SESSION) == sessions::Result::SUCCESS && table.Find(SESSION) == nullptr && table.GetCount() == 3);
    Check("and its place is free again", table.Register(OTHER_SESSION, SESSION_KEY), sessions::Result::SUCCESS);
    sessions::KeyTable large(64);
    Check("a table is at most 16 sessions", large.GetCapacity(), 16);
}

// --- Messages

// The key exchange's two messages: where each field lies, what is encrypted and what the HMAC covers; a parse gives
// the fields back, and a changed byte or a wrong key fails the check.
void TestExchangeMessages()
{
    sessions::RegistrationKeys keys = sessions::DeriveRegistrationKeys(SESSION, SESSION_KEY, SESSION_KEY);
    sessions::ExchangeFields fields;
    fields.sessionId = SESSION;
    fields.initiatorIndex = {std::byte{0}, std::byte{0x12}, std::byte{0x34}, std::byte{0x05}};
    fields.initiatorNonce = MakeArray<8>(0x40);
    fields.messageTime = 0x0102030405060708;
    fields.vector = MakeArray<8>(0x60);
    fields.initiatorAddress = MakeAddress({std::byte{192}, std::byte{168}, std::byte{0}, std::byte{2}},
                                          {{std::byte{203}, std::byte{0}, std::byte{113}, std::byte{1}}, 4000}, 0x01, 0x10);
    fields.responderAddress = MakeAddress({std::byte{10}, std::byte{0}, std::byte{0}, std::byte{7}},
                                          {{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{2}}, 5000}, 0x02, 0x50);
    std::array<std::byte, 200> buffer;
    size_t size = 0;
    Check("an initiator's message is built", sessions::BuildExchangeMessage(fields, keys, buffer, &size), gateway::Result::SUCCESS);
    std::span<const std::byte> datagram = std::span(buffer).first(size);
    Check("it is 156 bytes", size, 156);
    Check("four zero bytes, then an entry of type 0x5800 and 128 bytes", Dump(datagram.first(8)), "00000000" "0058" "8000");
    Check("zero, then the session's id", Dump(datagram.subspan(8, 12)), "00000000" + Dump(SESSION));
    Check("the initiator's index, a zero responder's index, the initiator's nonce, a zero responder's nonce", Dump(datagram.subspan(0x14, 24)),
          "00123405" "00000000" "4041424344454647" "0000000000000000");
    Check("the message time, least significant byte first, and the vector", Dump(datagram.subspan(0x2C, 16)), "0807060504030201" "6061626364656667");
    Bytes addresses(fields.initiatorAddress.begin(), fields.initiatorAddress.end());
    addresses.insert(addresses.end(), fields.responderAddress.begin(), fields.responderAddress.end());
    Bytes sealed(72);
    Check("the cipher runs", crypto::cipher::EncryptBlocks(crypto::cipher::BlockCipher::TRIPLE_DES, keys.cipherKey, fields.vector, addresses, sealed));
    Check("both addresses as one run of triple DES in CBC mode from the vector", Dump(datagram.subspan(0x3C, 72)), Dump(sealed));
    crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(keys.authenticationKey, datagram.subspan(4, 128));
    Check("and an entry 0x5881 of 24 bytes with the HMAC of the exchange entry", Dump(datagram.subspan(0x84)), "8158" "1800" + Dump(digest));

    sessions::ExchangeMessage message;
    Check("the message is read", sessions::ParseExchangeMessage(datagram, &message), gateway::Result::SUCCESS);
    Check("its clear fields", !message.fields.isResponse && message.fields.sessionId == SESSION && message.fields.initiatorIndex == fields.initiatorIndex &&
                                  message.fields.initiatorNonce == fields.initiatorNonce && message.fields.messageTime == fields.messageTime &&
                                  message.fields.vector == fields.vector);
    Check("it opens under the session's keys", sessions::OpenExchangeMessage(keys, &message), gateway::Result::SUCCESS);
    Check("and gives both addresses", message.fields.initiatorAddress == fields.initiatorAddress && message.fields.responderAddress == fields.responderAddress);

    sessions::RegistrationKeys otherKeys = sessions::DeriveRegistrationKeys(OTHER_SESSION, SESSION_KEY, SESSION_KEY);
    Check("under another session's keys", sessions::OpenExchangeMessage(otherKeys, &message), gateway::Result::AUTHENTICATION_FAILED);
    for (size_t offset : {size_t{0x0C}, size_t{0x2C}, size_t{0x40}, size_t{0x90}}) {
        Bytes changed(datagram.begin(), datagram.end());
        changed[offset] ^= std::byte{0x01};
        sessions::ExchangeMessage read;
        bool refused = sessions::ParseExchangeMessage(changed, &read) != gateway::Result::SUCCESS ||
                       sessions::OpenExchangeMessage(keys, &read) == gateway::Result::AUTHENTICATION_FAILED;
        Check("a changed byte at " + std::to_string(offset) + " fails the HMAC", refused);
    }
    Bytes cut(datagram.begin(), datagram.end() - 1);
    Check("a message one byte short is no chain of entries", sessions::ParseExchangeMessage(cut, &message), gateway::Result::MALFORMED);
    Bytes shortEntry(4 + 100 + 24, std::byte{0});
    WriteLittleEndian<uint16_t>(shortEntry, 4, 0x5800);
    WriteLittleEndian<uint16_t>(shortEntry, 6, 100);
    WriteLittleEndian<uint16_t>(shortEntry, 104, 0x5881);
    WriteLittleEndian<uint16_t>(shortEntry, 106, 24);
    Check("an exchange entry of 100 bytes", sessions::ParseExchangeMessage(shortEntry, &message), gateway::Result::MALFORMED);
    Bytes other(datagram.begin(), datagram.end());
    WriteLittleEndian<uint16_t>(other, 4, 0x5802);
    Check("a gateway's entry is not a console's", sessions::ParseExchangeMessage(other, &message), gateway::Result::UNEXPECTED_MESSAGE);
    Bytes noTag(datagram.begin(), datagram.begin() + 132);
    Check("a message without its HMAC entry is read", sessions::ParseExchangeMessage(noTag, &message), gateway::Result::SUCCESS);
    Check("and fails the check", sessions::OpenExchangeMessage(keys, &message), gateway::Result::AUTHENTICATION_FAILED);

    fields.isResponse = true;
    fields.responderIndex = {std::byte{0}, std::byte{0x56}, std::byte{0x78}, std::byte{0x09}};
    fields.responderNonce = MakeArray<8>(0x70);
    Check("a responder's message is built", sessions::BuildExchangeMessage(fields, keys, buffer, &size), gateway::Result::SUCCESS);
    Check("with type 0x5801, both indexes and both nonces", Dump(std::span(buffer).subspan(4, 2)) + Dump(std::span(buffer).subspan(0x14, 24)),
          "0158" "00123405" "00567809" "4041424344454647" "7071727374757677");
    Check("a buffer of 155 bytes is too small", sessions::BuildExchangeMessage(fields, keys, std::span(buffer).first(155), &size),
          gateway::Result::BUFFER_TOO_SMALL);

    // The association's keys: the gateway layer's derivation under the authentication key over both addresses.
    gateway::SessionKeys derived;
    gateway::SessionKeys byHand;
    Check("the association's keys are derived", sessions::DerivePeerKeys(keys, fields.initiatorAddress, fields.responderAddress, fields.initiatorNonce,
                                                                         fields.responderNonce, &derived));
    Check("from the two addresses as the secret, under the session's authentication key",
          gateway::DeriveSessionKeys(keys.authenticationKey, addresses, fields.initiatorNonce, fields.responderNonce, &byHand) && derived == byHand);
}

// The NAT-opening entry in its two carriers.
void TestNATMessages()
{
    sessions::RegistrationKeys keys = sessions::DeriveRegistrationKeys(SESSION, SESSION_KEY, SESSION_KEY);
    sessions::NATEntry entry;
    entry.purpose = sessions::NAT_PURPOSE_KEY_EXCHANGE;
    entry.sessionId = SESSION;
    entry.exchangeId = MakeArray<8>(0x40);
    entry.reference = {std::byte{0}, std::byte{0x12}, std::byte{0x34}, std::byte{0x05}};
    entry.publicAddress = {std::byte{203}, std::byte{0}, std::byte{113}, std::byte{1}};
    entry.publicPort = 0x0FA0;
    std::array<std::byte, gateway::ONLINE_IDENTIFICATION_BYTES> target = MakeArray<20>(0x50);
    std::array<std::byte, 128> buffer;
    size_t size = 0;
    Check("a forward message is built", sessions::BuildForwardMessage(target, entry, keys, buffer, &size), gateway::Result::SUCCESS);
    std::span<const std::byte> message = std::span(buffer).first(size);
    Check("it is 70 bytes: a message 0x5304, the other console's identification, the entry", Dump(message.first(24)),
          "0453" "4600" + Dump(target));
    std::span<const std::byte> whole = message.subspan(24);
    Check("the entry: type 0x5804, 46 bytes, purpose 1, the session, the nonce, the index, the public address and port in network order",
          Dump(whole.first(0x22)), "0458" "2e00" "0000" "0100" + Dump(SESSION) + "4041424344454647" "00123405" "cb007101" "0fa0");
    Bytes tagged(whole.begin(), whole.begin() + 0x22);
    crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(keys.authenticationKey, tagged);
    Check("and the first 12 bytes of the HMAC of what lies before them", Dump(whole.subspan(0x22)), Dump(std::span(digest).first(12)));
    sessions::NATEntry read;
    Check("the entry is read", sessions::ParseNATEntry(whole, &read), gateway::Result::SUCCESS);
    Check("with its fields", !read.isReply && read.purpose == 1 && read.sessionId == SESSION && read.exchangeId == entry.exchangeId &&
                                 read.reference == entry.reference && read.publicAddress == entry.publicAddress && read.publicPort == 0x0FA0);
    Check("its tag is right", sessions::IsNATEntryAuthentic(whole, keys));
    Bytes changed(whole.begin(), whole.end());
    changed[0x1C] ^= std::byte{1};
    Check("a changed address is not", !sessions::IsNATEntryAuthentic(changed, keys));
    Bytes longer(whole.begin(), whole.end());
    longer.push_back(std::byte{0x99});
    Check("bytes after the tag are covered by it", !sessions::IsNATEntryAuthentic(longer, keys));
    Check("45 bytes are no entry", sessions::ParseNATEntry(whole.first(45), &read), gateway::Result::MALFORMED);

    entry.isReply = true;
    Check("a reply is built", sessions::BuildNATReply(entry, keys, buffer, &size), gateway::Result::SUCCESS);
    Check("as a datagram of 50 bytes: four zero bytes and the entry with type 0x5805",
          size == 50 && Dump(std::span(buffer).first(8)) == "00000000" "0558" "2e00");
    Check("whose tag covers the reply's own type", sessions::IsNATEntryAuthentic(std::span(buffer).subspan(4, 46), keys) &&
                                                       Dump(std::span(buffer).subspan(4 + 0x22, 12)) != Dump(whole.subspan(0x22)));
}

// --- Two consoles

// Notes the packets a console's title gets from other consoles.
struct ReceivedPacket {
    sessions::SecureAddress from{};
    gateway::Transport transport = gateway::Transport::INTERNAL;
    uint16_t sourcePort = 0;
    uint16_t destinationPort = 0;
    Bytes data;
};

struct Recorder final : public sessions::PeerHandler {
    void HandlePeerPacket(const sessions::SecureAddress &from, const gateway::OpenedPacket &packet) override
    {
        ReceivedPacket received;
        received.from = from;
        received.transport = packet.content.transport;
        received.sourcePort = packet.content.sourcePort;
        received.destinationPort = packet.content.destinationPort;
        received.data.assign(packet.content.data.begin(), packet.content.data.end());
        packets.push_back(received);
    }

    void HandlePeerLost(const sessions::SecureAddress &address) override
    {
        lost.push_back(address);
    }

    std::vector<ReceivedPacket> packets;
    std::vector<sessions::SecureAddress> lost;
};

// The console's datagrams on their way to the simulated network. While it holds them, a datagram goes into a buffer of
// its own instead and nothing is allocated: for the checks that count a send's heap allocations.
struct Wire final : public logon::Transport {
    explicit Wire(simulated::MemoryNetwork *network) : network(network) {}

    [[nodiscard]] bool IsNetworkReady() override
    {
        return network->IsNetworkReady();
    }

    [[nodiscard]] logon::IPv4Address GetLocalAddress() override
    {
        return network->GetLocalAddress();
    }

    [[nodiscard]] std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> GetEthernetAddress() override
    {
        return network->GetEthernetAddress();
    }

    [[nodiscard]] bool Send(uint16_t localPort, const Endpoint &remote, std::span<const std::byte> datagram) override
    {
        if (!holds)
            return network->Send(localPort, remote, datagram);
        std::copy(datagram.begin(), datagram.end(), held.begin());
        heldBytes = datagram.size();
        heldCount++;
        return true;
    }

    [[nodiscard]] bool Receive(uint16_t localPort, std::span<std::byte> buffer, size_t *size, Endpoint *from) override
    {
        return network->Receive(localPort, buffer, size, from);
    }

    simulated::MemoryNetwork *network;
    bool holds = false;
    std::array<std::byte, gateway::MAXIMUM_PACKET_BYTES> held{};
    size_t heldBytes = 0;
    int heldCount = 0;
};

// One TCP connection a test's stack says it has, for the resets of a lost association.
struct StackConnection {
    sessions::SecureAddress remote{};
    uint16_t remotePort = 0;
    uint16_t localPort = 0;
    uint32_t expectedSequenceNumber = 0;
    uint32_t sentSequenceNumber = 0;
};

// The network stack a test puts behind a console's socket interface: it notes the IP packets it is handed and the
// addresses whose connections it is told to reset, and answers with the resets of the connections it was given. While
// it holds packets, one goes into a buffer of its own and nothing is allocated.
struct TestStack final : public sessions::SocketStack {
    void DeliverPacket(std::span<const std::byte> ipPacket) override
    {
        if (!holds) {
            packets.emplace_back(ipPacket.begin(), ipPacket.end());
            return;
        }
        std::copy(ipPacket.begin(), ipPacket.end(), held.begin());
        heldBytes = ipPacket.size();
        heldCount++;
    }

    void ResetConnections(const sessions::SecureAddress &remote) override
    {
        resets.push_back(remote);
        for (const StackConnection &connection : connections) {
            if (connection.remote == remote)
                sockets->DeliverReset(remote, connection.remotePort, connection.localPort, connection.expectedSequenceNumber,
                                      connection.sentSequenceNumber);
        }
    }

    sessions::SocketInterface *sockets = nullptr;
    std::vector<Bytes> packets;
    std::vector<sessions::SecureAddress> resets;
    std::vector<StackConnection> connections;
    bool holds = false;
    std::array<std::byte, sessions::MAXIMUM_IP_PACKET_BYTES> held{};
    size_t heldBytes = 0;
    int heldCount = 0;
};

// One console: its sign-in against a service of its own, and the session stack on it.
struct Party {
    explicit Party(uint8_t number)
        : wire(&console.world.network), logon(console.world.GetInterfaces()), peers({&logon, &wire, &console.world.environment}),
          quality(&peers, {&logon, &wire, &console.world.environment})
    {
        World &world = console.world;
        world.network.localAddress = {std::byte{192}, std::byte{168}, std::byte{1}, static_cast<std::byte>(10 + number)};
        world.network.ethernetAddress[5] = static_cast<std::byte>(number);
        world.gateway.consolePublicAddress = {std::byte{203}, std::byte{0}, std::byte{113}, static_cast<std::byte>(number)};
        world.gateway.consolePublicPort = static_cast<uint16_t>(40000 + number);
        world.gateway.identificationBase = static_cast<uint8_t>(0x10 * number);
        world.gateway.lossTimeoutSeconds = 600;
        world.environment.randomState += number;
        peers.SetPeerHandler(&recorder);
    }

    [[nodiscard]] Endpoint GetPublicEndpoint() const
    {
        return Endpoint{console.world.gateway.consolePublicAddress, console.world.gateway.consolePublicPort};
    }

    // Puts a socket interface and a stack in the recorder's place.
    void UseSockets()
    {
        sockets = std::make_unique<sessions::SocketInterface>(&peers, &stack);
        stack.sockets = sockets.get();
    }

    SignedInConsole console;
    Wire wire;
    logon::Logon logon;
    sessions::Peers peers;
    sessions::Quality quality;
    Recorder recorder;
    TestStack stack;
    std::unique_ptr<sessions::SocketInterface> sockets;
    bool natFilters = false;          // datagrams from an address the console has not sent to are dropped
    std::vector<Endpoint> contacted;  // where the console has sent datagrams
    int blocked = 0;
    std::vector<size_t> sentSizes;    // of the datagrams it sent to other consoles
};

// Two consoles, each behind its own NAT and gateway, and a third, simulated one; datagrams travel between them once a
// frame.
struct Pair {
    // guestBandwidth is the bandwidth word the guest's service sets with its sign-in.
    explicit Pair(uint32_t guestBandwidth = 0)
    {
        guest.console.world.servers.bandwidth = guestBandwidth;
        Link(&host, &guest);
        Link(&guest, &host);
        signedIn = host.console.SignIn(host.logon) == logon::Result::ESTABLISHED && guest.console.SignIn(guest.logon) == logon::Result::ESTABLISHED;
        host.peers.Update(host.console.world.now);
        guest.peers.Update(guest.console.world.now);
    }

    // A message a console asks its gateway to forward goes into the tunnel of the console it names.
    void Link(Party *from, Party *to)
    {
        from->console.world.gateway.forward = [this, to](std::span<const std::byte> body) {
            forwards++;
            std::array<std::byte, 128> message;
            size_t size = 0;
            if (body.size() < 20 || gateway::BuildControlMessage(gateway::MESSAGE_FORWARD, body, message, &size) != gateway::Result::SUCCESS)
                return;
            std::array<std::byte, 20> identification;
            std::copy_n(body.begin(), 20, identification.begin());
            if (third != nullptr && std::equal(identification.begin(), identification.end(), third->address.begin() + 16)) {
                third->HandleForwardedMessage(body);
                return;
            }
            if (identification != to->logon.GetConsoleDescription().identification)
                return;
            gateway::PacketContent content;
            content.transport = gateway::Transport::INTERNAL;
            content.data = std::span(message).first(size);
            to->console.world.gateway.Send(content);
        };
    }

    void Deliver(Party *to, const Endpoint &from, const Bytes &bytes)
    {
        bool known = std::find(to->contacted.begin(), to->contacted.end(), from) != to->contacted.end();
        if (to->natFilters && !known) {
            to->blocked++;
            return;
        }
        to->console.world.network.Deliver(gateway::GATEWAY_PORT, from, bytes);
    }

    // Carries what a console sent to another console; what it sent to its service stays for the service.
    void Route(Party *from, Party *to)
    {
        std::vector<simulated::Datagram> &sent = from->console.world.network.sent;
        std::vector<simulated::Datagram> kept;
        Endpoint fromLocal = {from->console.world.network.localAddress, gateway::GATEWAY_PORT};
        Endpoint toLocal = {to->console.world.network.localAddress, gateway::GATEWAY_PORT};
        for (const simulated::Datagram &datagram : sent) {
            bool toPublic = datagram.remote == to->GetPublicEndpoint();
            bool toThird = third != nullptr && datagram.remote == third->publicEndpoint;
            if (datagram.localPort != gateway::GATEWAY_PORT || !(toPublic || datagram.remote == toLocal || toThird)) {
                kept.push_back(datagram);
                continue;
            }
            from->contacted.push_back(datagram.remote);
            from->sentSizes.push_back(datagram.bytes.size());
            if (cut || (toThird && thirdUnreachable))
                continue;
            if (toThird)
                third->HandleDatagram(datagram.bytes, from->GetPublicEndpoint());
            else
                Deliver(to, toPublic ? from->GetPublicEndpoint() : fromLocal, datagram.bytes);
        }
        sent = kept;
    }

    void RouteThird()
    {
        if (third == nullptr)
            return;
        std::vector<simulated::Outgoing> outbox;
        outbox.swap(third->outbox);
        for (const simulated::Outgoing &outgoing : outbox) {
            thirdSizes.push_back(outgoing.bytes.size());
            if (thirdMuted)
                continue;
            for (Party *party : {&host, &guest}) {
                if (outgoing.to == party->GetPublicEndpoint())
                    Deliver(party, third->publicEndpoint, outgoing.bytes);
            }
        }
    }

    // One frame: both consoles take a step, the datagrams travel, the services answer, the time moves on.
    void Step()
    {
        for (Party *party : {&host, &guest}) {
            Milliseconds now = party->console.world.now;
            static_cast<void>(party->logon.Update(now));
            party->peers.Update(now);
            party->quality.Update(now);
        }
        Route(&host, &guest);
        Route(&guest, &host);
        RouteThird();
        for (Party *party : {&host, &guest}) {
            party->console.world.RunService();
            party->console.world.Advance(FRAME);
        }
    }

    void Run(Milliseconds duration)
    {
        for (Milliseconds elapsed{0}; elapsed < duration; elapsed += FRAME)
            Step();
    }

    // Both consoles register the session; the guest asks for the host's secure address.
    [[nodiscard]] bool Join(sessions::SecureAddress *hostHandle)
    {
        return signedIn && host.peers.RegisterKey(SESSION, SESSION_KEY) == sessions::Result::SUCCESS &&
               guest.peers.RegisterKey(SESSION, SESSION_KEY) == sessions::Result::SUCCESS &&
               guest.peers.TranslateAddress(host.peers.GetOwnAddress(), SESSION, hostHandle) == sessions::Result::SUCCESS;
    }

    // The simulated console, in the session.
    void AddThird()
    {
        Endpoint endpoint = {{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{77}}, 3074};
        third = std::make_unique<SimulatedConsole>(logon::IPv4Address{std::byte{10}, std::byte{1}, std::byte{1}, std::byte{77}}, endpoint,
                                                   std::array<std::byte, 6>{std::byte{0x00}, std::byte{0x50}, std::byte{0xF2}, std::byte{0x00},
                                                                            std::byte{0x00}, std::byte{0x77}},
                                                   0x70);
        third->SetSession(SESSION, SESSION_KEY);
    }

    Party host{1};
    Party guest{2};
    std::unique_ptr<SimulatedConsole> third;
    bool signedIn = false;
    bool cut = false;               // nothing travels between the consoles
    bool thirdMuted = false;        // what the simulated console sends is lost
    bool thirdUnreachable = false;  // what is sent to it is lost
    int forwards = 0;
    std::vector<size_t> thirdSizes;
};

gateway::PacketContent MakePacket(std::span<const std::byte> data, uint16_t sourcePort = 3074, uint16_t destinationPort = 3074)
{
    gateway::PacketContent content;
    content.transport = gateway::Transport::UDP;
    content.sourcePort = sourcePort;
    content.destinationPort = destinationPort;
    content.data = data;
    return content;
}

std::string ListData(const std::vector<ReceivedPacket> &packets)
{
    std::string list;
    for (const ReceivedPacket &packet : packets)
        list += Text(packet.data) + " ";
    return list;
}

// A guest joins a host: the address translation, the exchange started by the first packet, packets both ways.
void TestJoin()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    sessions::SecureAddress hostHandle{};
    Check("both consoles sign in and register the session, and the guest gets the host's secure address", pair.Join(&hostHandle));
    sessions::ConsoleAddress hostAddress = host.peers.GetOwnAddress();
    Check("a console's own address: its address, its public address and port, its Ethernet address, its identification", Dump(hostAddress),
          "c0a8010b" "cb007101" "9c41" "0050f2123401" + Dump(MakeRun(20, 0x10)));
    Check("a secure address is 0, a counter, and a slot from 2 on", hostHandle[0] == std::byte{0} && hostHandle[3] == std::byte{2} &&
                                                                        (hostHandle[1] != std::byte{0} || hostHandle[2] != std::byte{0}));
    Check("the association is idle and nothing was sent", guest.peers.GetConnectStatus(hostHandle) == sessions::ConnectStatus::IDLE &&
                                                              guest.peers.GetSentExchangeCount() == 0);
    sessions::SecureAddress again{};
    Check("the same console and session give the same address", guest.peers.TranslateAddress(hostAddress, SESSION, &again) == sessions::Result::SUCCESS &&
                                                                    again == hostHandle && guest.peers.GetAssociationCount() == 1);
    sessions::ConsoleAddress read{};
    sessions::SessionId readSession{};
    Check("and the address translates back", guest.peers.GetPeerAddress(hostHandle, &read, &readSession) == sessions::Result::SUCCESS &&
                                                 read == hostAddress && readSession == SESSION);

    Bytes hello = ToBytes("hello");
    Check("the first packet is taken", guest.peers.Send(hostHandle, MakePacket(hello, 1001, 1002)), sessions::Result::SUCCESS);
    Check("and starts the exchange", guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::PENDING);
    Check("with one message of 156 bytes to the host's public address", guest.peers.GetSentExchangeCount() == 1 &&
                                                                            guest.console.world.network.sent.back().bytes.size() == 156 &&
                                                                            guest.console.world.network.sent.back().remote == host.GetPublicEndpoint());
    pair.Run(Milliseconds(500));
    Check("the guest is connected", guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::CONNECTED);
    Check("the host answered once and the guest sent no more", host.peers.GetSentExchangeCount() == 1 && guest.peers.GetSentExchangeCount() == 1);
    Check("no NAT opening was asked for", guest.peers.GetSentNATRequestCount() == 0 && pair.forwards == 0);
    Check("the packet that waited reached the host's title", ListData(host.recorder.packets), "hello ");
    const ReceivedPacket &first = host.recorder.packets[0];
    Check("as a UDP packet with its ports", first.transport == gateway::Transport::UDP && first.sourcePort == 1001 && first.destinationPort == 1002);
    Check("from a secure address of the host's own, which is connected", host.peers.GetConnectStatus(first.from), sessions::ConnectStatus::CONNECTED);
    Check("and translates to the guest's address and the session", host.peers.GetPeerAddress(first.from, &read, &readSession) == sessions::Result::SUCCESS &&
                                                                       read == guest.peers.GetOwnAddress() && readSession == SESSION);
    Check("the exchange's datagrams are 156 bytes, the packet 4 + 8 + 2 + 10: its ports travel in its padding", host.sentSizes == std::vector<size_t>{156} &&
                                                                                     guest.sentSizes == std::vector<size_t>{156, 24});

    Bytes reply = ToBytes("welcome");
    Check("the host sends to that address", host.peers.Send(first.from, MakePacket(reply)), sessions::Result::SUCCESS);
    Check("and the guest again", guest.peers.Send(hostHandle, MakePacket(ToBytes("thanks"))), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(200));
    Check("packets travel both ways", ListData(guest.recorder.packets) + ListData(host.recorder.packets), "welcome hello thanks ");
    Check("the host's packet came from the host's secure address", guest.recorder.packets[0].from == hostHandle);
    Check("no message or packet was dropped", host.peers.GetDroppedMessageCount() + guest.peers.GetDroppedMessageCount() +
                                                  host.peers.GetDroppedPacketCount() + guest.peers.GetDroppedPacketCount(),
          0);

    Bytes large(gateway::MAXIMUM_DATA_BYTES + 1);
    Check("more than 1304 bytes are too long for a packet", guest.peers.Send(hostHandle, MakePacket(large)), sessions::Result::MESSAGE_TOO_LONG);
    Check("which is 10040", static_cast<uint32_t>(sessions::Result::MESSAGE_TOO_LONG), 10040);
    Check("1304 bytes go out", guest.peers.Send(hostHandle, MakePacket(std::span(large).first(gateway::MAXIMUM_DATA_BYTES))), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(200));
    Check("and arrive", host.recorder.packets.back().data.size(), gateway::MAXIMUM_DATA_BYTES);
}

// The table of associations by its slots, for a caller that watches them all: a slot in use gives its secure address
// and its status, a free one and one past the table nothing.
void TestAssociationSlots()
{
    Pair pair;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    sessions::SecureAddress address{};
    sessions::ConnectStatus status = sessions::ConnectStatus::LOST;
    Check("the guest's first slot holds the association", pair.guest.peers.GetAssociation(0, &address, &status) && address == hostHandle);
    Check("which is idle", status, sessions::ConnectStatus::IDLE);
    Check("its second slot is free, and there is none past the table",
          !pair.guest.peers.GetAssociation(1, &address, &status) && !pair.guest.peers.GetAssociation(sessions::MAXIMUM_PEER_ASSOCIATIONS, &address, &status));
    Check("the host's table is empty", !pair.host.peers.GetAssociation(0, &address, &status));
    Check("the guest connects", pair.guest.peers.Connect(hostHandle), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(500));
    Check("the guest's slot is connected", pair.guest.peers.GetAssociation(0, &address, &status) && status == sessions::ConnectStatus::CONNECTED);
    Check("the host's first slot holds the association the guest started",
          pair.host.peers.GetAssociation(0, &address, &status) && status == sessions::ConnectStatus::CONNECTED &&
              pair.host.peers.GetConnectStatus(address) == sessions::ConnectStatus::CONNECTED);
    Check("the guest gives the address back", pair.guest.peers.UnregisterAddress(hostHandle), sessions::Result::SUCCESS);
    Check("and its slot is free", !pair.guest.peers.GetAssociation(0, &address, &status));
}

// Connecting without a packet: the initiator's empty pulse tells the host that the exchange is over.
void TestConnect()
{
    Pair pair;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    Check("a connect starts the exchange", pair.guest.peers.Connect(hostHandle) == sessions::Result::SUCCESS &&
                                               pair.guest.peers.GetConnectStatus(hostHandle) == sessions::ConnectStatus::PENDING);
    Check("a second connect changes nothing", pair.guest.peers.Connect(hostHandle) == sessions::Result::SUCCESS &&
                                                  pair.guest.peers.GetSentExchangeCount() == 1);
    pair.Run(Milliseconds(300));
    Check("the guest is connected", pair.guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::CONNECTED);
    Check("its only packet was an empty pulse of 24 bytes", pair.guest.sentSizes == std::vector<size_t>{156, 24});
    Check("which the host's title does not see", pair.host.recorder.packets.empty() && pair.host.peers.GetAssociationCount() == 1);
    Check("the host stopped repeating its answer", [&pair] {
        pair.Run(Milliseconds(3000));
        return pair.host.peers.GetSentExchangeCount() == 1;
    }());
    sessions::SecureAddress unknown = {std::byte{0}, std::byte{9}, std::byte{9}, std::byte{9}};
    Check("an address that names no association cannot be connected", pair.guest.peers.Connect(unknown), sessions::Result::INVALID_ARGUMENT);
    Check("and reads as lost", pair.guest.peers.GetConnectStatus(unknown), sessions::ConnectStatus::LOST);
    Check("a send to it fails as unreachable", pair.guest.peers.Send(unknown, MakePacket(ToBytes("x"))), sessions::Result::HOST_UNREACHABLE);
    Check("which is 10065", static_cast<uint32_t>(sessions::Result::HOST_UNREACHABLE), 10065);
}

// What an address translates to, and when it does not.
void TestAddresses()
{
    Pair pair;
    Party &guest = pair.guest;
    sessions::SecureAddress handle{};
    Check("the guest has the host's secure address", pair.Join(&handle));
    sessions::SecureAddress own{};
    Check("a console's own address is the loopback address", guest.peers.TranslateAddress(guest.peers.GetOwnAddress(), SESSION, &own) ==
                                                                     sessions::Result::SUCCESS &&
                                                                 own == sessions::LOOPBACK_ADDRESS && guest.peers.GetAssociationCount() == 1);
    sessions::ConsoleAddress hostAddress = pair.host.peers.GetOwnAddress();
    sessions::SecureAddress other{};
    Check("a session that is not registered", guest.peers.TranslateAddress(hostAddress, OTHER_SESSION, &other), sessions::Result::INVALID_ARGUMENT);
    sessions::ConsoleAddress noPublic = hostAddress;
    std::fill_n(noPublic.begin() + 4, 4, std::byte{0});
    noPublic[15] = std::byte{0x55};
    Check("a console without a public address", guest.peers.TranslateAddress(noPublic, SESSION, &other), sessions::Result::INVALID_ARGUMENT);
    sessions::ConsoleAddress moved = hostAddress;
    moved[9] ^= std::byte{0x01};
    Check("the same console with another address", guest.peers.TranslateAddress(moved, SESSION, &other), sessions::Result::SUCCESS);
    Check("gets a new secure address in place of the old", other != handle && guest.peers.GetAssociationCount() == 1 &&
                                                               guest.peers.GetConnectStatus(handle) == sessions::ConnectStatus::LOST);
    Check("the address is given back", guest.peers.UnregisterAddress(other) == sessions::Result::SUCCESS && guest.peers.GetAssociationCount() == 0);
    Check("once", guest.peers.UnregisterAddress(other), sessions::Result::INVALID_ARGUMENT);

    // The table: 30 associations, then a lost one makes room.
    std::vector<sessions::SecureAddress> handles;
    bool all = true;
    for (uint8_t number = 0; number < sessions::MAXIMUM_PEER_ASSOCIATIONS; number++) {
        sessions::ConsoleAddress address = MakeAddress({std::byte{10}, std::byte{9}, std::byte{0}, static_cast<std::byte>(1 + number)},
                                                       {{std::byte{198}, std::byte{18}, std::byte{0}, static_cast<std::byte>(1 + number)}, 3074},
                                                       static_cast<uint8_t>(0x80 + number), number);
        sessions::SecureAddress made{};
        all = all && guest.peers.TranslateAddress(address, SESSION, &made) == sessions::Result::SUCCESS;
        handles.push_back(made);
    }
    Check("thirty consoles get secure addresses", all && guest.peers.GetAssociationCount() == 30);
    Check("with slots 2 to 31 and a counter that steps", handles[0][3] == std::byte{2} && handles[29][3] == std::byte{31} &&
                                                             ReadLittleEndian<uint16_t>(std::array<std::byte, 2>{handles[1][2], handles[1][1]}, 0) ==
                                                                 static_cast<uint16_t>(ReadLittleEndian<uint16_t>(
                                                                                           std::array<std::byte, 2>{handles[0][2], handles[0][1]}, 0) +
                                                                                       1));
    Check("the thirty-first is refused", guest.peers.TranslateAddress(hostAddress, SESSION, &other), sessions::Result::NO_MORE_ENTRIES);
    Check("the exchange with a console that does not answer starts", guest.peers.Connect(handles[7]), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(10200));
    Check("and its association is lost", guest.peers.GetConnectStatus(handles[7]), sessions::ConnectStatus::LOST);
    sessions::SessionId lostSession{};
    Check("a lost address does not translate back", guest.peers.GetPeerAddress(handles[7], &hostAddress, &lostSession), sessions::Result::INVALID_ARGUMENT);
    hostAddress = pair.host.peers.GetOwnAddress();
    Check("a new console takes the lost association's slot", guest.peers.TranslateAddress(hostAddress, SESSION, &other) == sessions::Result::SUCCESS &&
                                                                 other[3] == handles[7][3] && other != handles[7]);
}

// An exchange nobody answers: the message again every second, nine times, each with a later time and a new vector;
// from the first repeat on a request to open the other console's NAT with each; lost a second after the last.
void TestRepeats()
{
    Pair pair;
    Party &guest = pair.guest;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    pair.cut = true;
    Check("the exchange starts", guest.peers.Connect(hostHandle), sessions::Result::SUCCESS);
    std::string counts;
    for (int second = 0; second < 11; second++) {
        pair.Run(Milliseconds(500));
        counts += std::to_string(guest.peers.GetSentExchangeCount()) + "/" + std::to_string(guest.peers.GetSentNATRequestCount()) + " ";
        if (second == 9)
            Check("the association is pending 9.5 s after the first message", guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::PENDING);
        pair.Run(Milliseconds(500));
    }
    Check("messages and NAT requests sent by each half second from the first", counts, "1/0 2/1 3/2 4/3 5/4 6/5 7/6 8/7 9/8 10/9 10/9 ");
    Check("after ten seconds the association is lost", guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::LOST);
    Check("each request went through the guest's gateway", pair.forwards, 9);
    Check("a send on the lost association fails", guest.peers.Send(hostHandle, MakePacket(ToBytes("x"))), sessions::Result::HOST_UNREACHABLE);
    sessions::SecureAddress fresh{};
    Check("the console gets a new secure address when the title asks again", guest.peers.TranslateAddress(pair.host.peers.GetOwnAddress(), SESSION, &fresh) ==
                                                                                 sessions::Result::SUCCESS &&
                                                                             fresh != hostHandle && guest.peers.GetAssociationCount() == 1);

    // The same against the simulated console, which notes each message's time and vector.
    sessions::SecureAddress thirdHandle{};
    pair.cut = false;
    pair.third->silent = true;
    Check("the simulated console gets a secure address", guest.peers.TranslateAddress(pair.third->address, SESSION, &thirdHandle), sessions::Result::SUCCESS);
    Check("the exchange with it starts", guest.peers.Connect(thirdHandle), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(10500));
    Check("it saw ten valid messages", pair.third->initiatorMessages, 10);
    bool rising = true;
    bool fresh_vectors = true;
    for (size_t index = 1; index < pair.third->messageTimes.size(); index++) {
        rising = rising && pair.third->messageTimes[index] == pair.third->messageTimes[index - 1] + 1;
        fresh_vectors = fresh_vectors && pair.third->vectors[index] != pair.third->vectors[index - 1];
    }
    Check("each with a time one above the one before and a new vector", rising && fresh_vectors);
    Check("and nine requests to open its NAT, each with a valid tag", pair.third->natRequests, 9);
}

// A host behind a NAT that lets nothing in from an address it has not sent to: the first message is lost, the request
// through the gateways makes the host send a datagram, and the guest's next message goes to where that came from.
void TestNATOpening()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    host.natFilters = true;
    Check("the first packet is taken", guest.peers.Send(hostHandle, MakePacket(ToBytes("through"))), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(900));
    Check("the host's NAT dropped the first message", host.blocked == 1 && host.peers.GetAssociationCount() == 0);
    pair.Run(Milliseconds(700));
    Check("the guest's repeat came with a request through the gateways", guest.peers.GetSentNATRequestCount() == 1 && pair.forwards == 1);
    Check("which the host answered with a datagram of 50 bytes straight to the guest", host.sentSizes.size() >= 1 && host.sentSizes[0] == 50);
    Check("the guest is connected", guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::CONNECTED);
    Check("with three messages: the first, its repeat, and one more at once to where the host's datagram came from", guest.peers.GetSentExchangeCount(), 3);
    Check("and the packet arrived", ListData(host.recorder.packets), "through ");
    Check("the repeat was dropped by the NAT too", host.blocked, 2);

    // A request for a session the host has not registered, and one with a wrong tag, get no answer.
    sessions::RegistrationKeys otherKeys = sessions::DeriveRegistrationKeys(OTHER_SESSION, SESSION_KEY, SESSION_KEY);
    sessions::NATEntry entry;
    entry.purpose = sessions::NAT_PURPOSE_KEY_EXCHANGE;
    entry.sessionId = OTHER_SESSION;
    entry.publicAddress = guest.GetPublicEndpoint().address;
    entry.publicPort = guest.GetPublicEndpoint().port;
    std::array<std::byte, sessions::FORWARD_MESSAGE_BYTES> message;
    size_t size = 0;
    size_t sentBefore = host.sentSizes.size();
    uint32_t droppedBefore = host.peers.GetDroppedMessageCount();
    static_cast<void>(sessions::BuildForwardMessage(host.logon.GetConsoleDescription().identification, entry, otherKeys, message, &size));
    host.peers.HandleForwardedMessage(std::span(message).subspan(gateway::MESSAGE_HEADER_BYTES), host.console.world.now);
    entry.sessionId = SESSION;
    static_cast<void>(sessions::BuildForwardMessage(host.logon.GetConsoleDescription().identification, entry, otherKeys, message, &size));
    host.peers.HandleForwardedMessage(std::span(message).subspan(gateway::MESSAGE_HEADER_BYTES), host.console.world.now);
    pair.Run(Milliseconds(200));
    Check("a request for an unregistered session and one with a wrong tag are dropped", host.sentSizes.size() == sentBefore &&
                                                                                        host.peers.GetDroppedMessageCount() == droppedBefore + 2);
}

// Two consoles behind one public address reach each other at their own addresses, and ask for no NAT opening.
void TestSharedAddress()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    host.logon.SignOut();
    guest.logon.SignOut();
    pair.Run(Milliseconds(300));
    guest.console.world.gateway.consolePublicAddress = host.console.world.gateway.consolePublicAddress;
    Check("both sign in behind one public address", host.console.SignIn(host.logon) == logon::Result::ESTABLISHED &&
                                                        guest.console.SignIn(guest.logon) == logon::Result::ESTABLISHED);
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.cut = true;
    Check("the exchange starts", guest.peers.Connect(hostHandle), sessions::Result::SUCCESS);
    Check("with a message to the host's own address, port 3074", guest.console.world.network.sent.back().remote ==
                                                                     Endpoint{host.console.world.network.localAddress, gateway::GATEWAY_PORT});
    pair.Run(Milliseconds(2500));
    Check("the repeats ask for no NAT opening", guest.peers.GetSentExchangeCount() == 3 && guest.peers.GetSentNATRequestCount() == 0);
    pair.cut = false;
    pair.Run(Milliseconds(1500));
    Check("and the consoles connect", guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::CONNECTED);
}

// Both consoles start an exchange with each other in the same frame: the one with the higher Ethernet address stays
// the initiator, the other answers, and one association each carries packets both ways.
void TestBothInitiate()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    sessions::SecureAddress hostHandle{};
    sessions::SecureAddress guestHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    Check("and the host the guest's", host.peers.TranslateAddress(guest.peers.GetOwnAddress(), SESSION, &guestHandle), sessions::Result::SUCCESS);
    Check("both send a first packet", host.peers.Send(guestHandle, MakePacket(ToBytes("from-host"))) == sessions::Result::SUCCESS &&
                                          guest.peers.Send(hostHandle, MakePacket(ToBytes("from-guest"))) == sessions::Result::SUCCESS);
    pair.Run(Milliseconds(800));
    Check("both are connected on the addresses they asked for", host.peers.GetConnectStatus(guestHandle) == sessions::ConnectStatus::CONNECTED &&
                                                                    guest.peers.GetConnectStatus(hostHandle) == sessions::ConnectStatus::CONNECTED);
    Check("with one association each", host.peers.GetAssociationCount() == 1 && guest.peers.GetAssociationCount() == 1);
    Check("the guest, whose Ethernet address is the higher, ignored the host's message and stayed the initiator",
          guest.peers.GetDroppedMessageCount() == 1 && host.peers.GetDroppedMessageCount() == 0 && guest.peers.GetSentExchangeCount() == 1 &&
              host.peers.GetSentExchangeCount() == 2);
    Check("both packets that waited arrived", ListData(host.recorder.packets) + ListData(guest.recorder.packets), "from-guest from-host ");
}

// The SDK's initiator against the simulated console as the responder.
void TestSimulatedResponder()
{
    Pair pair;
    Party &guest = pair.guest;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    sessions::SecureAddress handle{};
    Check("the simulated console gets a secure address", guest.peers.TranslateAddress(third.address, SESSION, &handle), sessions::Result::SUCCESS);
    Check("two packets are taken", guest.peers.Send(handle, MakePacket(ToBytes("one"), 2000, 2001)) == sessions::Result::SUCCESS &&
                                       guest.peers.Send(handle, MakePacket(ToBytes("two"), 2000, 2001)) == sessions::Result::SUCCESS);
    pair.Run(Milliseconds(400));
    Check("the simulated console found the initiator's message valid, with its own address as the second", third.initiatorMessages == 1 &&
                                                                                                           third.refusedMessages == 0);
    Check("the guest accepted its answer", guest.peers.GetConnectStatus(handle), sessions::ConnectStatus::CONNECTED);
    Check("and the packets that waited open under the keys the simulated console derived, in their order",
          third.received.size() == 2 && Text(third.received[0]) == "one" && Text(third.received[1]) == "two" && third.refusedPackets == 0);
    third.SendData(2001, 2000, ToBytes("back"));
    pair.Run(Milliseconds(200));
    Check("its packet opens on the guest", ListData(guest.recorder.packets), "back ");
    Check("no pulse was needed: packets were waiting", third.pulses, 0);

    // Answers the guest must drop.
    for (int variant = 0; variant < 2; variant++) {
        Pair other;
        sessions::SecureAddress ignored{};
        Check("another pair is ready", other.Join(&ignored));
        other.AddThird();
        other.third->corruptTag = variant == 0;
        other.third->wrongPeerAddress = variant == 1;
        Check("the exchange with the simulated console starts", other.guest.peers.TranslateAddress(other.third->address, SESSION, &handle) ==
                                                                    sessions::Result::SUCCESS &&
                                                                other.guest.peers.Connect(handle) == sessions::Result::SUCCESS);
        other.Run(Milliseconds(600));
        Check(variant == 0 ? "an answer with a wrong HMAC is dropped" : "an answer that names another address as the guest's is dropped",
              other.guest.peers.GetConnectStatus(handle) == sessions::ConnectStatus::PENDING && other.guest.peers.GetDroppedMessageCount() == 1);
    }
}

// The SDK's responder against the simulated console as the initiator: the answer and its repeats, the first packet
// that establishes the association, replays, and what is dropped.
void TestSimulatedInitiator()
{
    Pair pair;
    Party &host = pair.host;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    sessions::ConsoleAddress hostAddress = host.peers.GetOwnAddress();
    third.StartExchange(hostAddress, host.GetPublicEndpoint());
    Bytes firstMessage = third.outbox.back().bytes;
    pair.Run(Milliseconds(300));
    Check("the simulated console found the host's answer valid: 156 bytes, its own address first, the host's second", third.responderMessages == 1 &&
                                                                                                                  third.refusedMessages == 0 &&
                                                                                                                  host.sentSizes[0] == 156);
    Check("the host holds a pending association", host.peers.GetAssociationCount() == 1 && host.recorder.packets.empty());
    pair.Run(Milliseconds(300));
    Check("the simulated console's pulse stopped the host's repeats", third.responderMessages == 1 && host.peers.GetSentExchangeCount() == 1);
    third.SendData(3000, 3001, ToBytes("ping"));
    pair.Run(Milliseconds(200));
    Check("its packet reaches the host's title", ListData(host.recorder.packets), "ping ");
    sessions::SecureAddress thirdHandle = host.recorder.packets[0].from;
    Check("from a connected secure address", host.peers.GetConnectStatus(thirdHandle), sessions::ConnectStatus::CONNECTED);
    Check("the host answers on it", host.peers.Send(thirdHandle, MakePacket(ToBytes("pong"), 3001, 3000)), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(200));
    Check("and the simulated console opens the packet", third.received.size() == 1 && Text(third.received[0]) == "pong");

    // The first message again, with its old time: dropped.
    uint32_t dropped = host.peers.GetDroppedMessageCount();
    host.console.world.network.Deliver(gateway::GATEWAY_PORT, third.publicEndpoint, firstMessage);
    pair.Run(Milliseconds(200));
    Check("a message with a time the host has seen is dropped", host.peers.GetDroppedMessageCount() == dropped + 1 && host.peers.GetSentExchangeCount() == 1);
    // A new exchange from the same console ends the association that stood and starts another.
    third.StartExchange(hostAddress, host.GetPublicEndpoint());
    pair.Run(Milliseconds(400));
    Check("a new exchange from the same console is answered", third.responderMessages == 2 && host.peers.GetSentExchangeCount() == 2);
    Check("the old secure address is gone and one association stands", host.peers.GetConnectStatus(thirdHandle) == sessions::ConnectStatus::LOST &&
                                                                           host.peers.GetAssociationCount() == 1);
    Check("without a delete message to the console", third.deleteReasons.empty());

    // What the host drops without an answer.
    dropped = host.peers.GetDroppedMessageCount();
    third.corruptTag = true;
    third.StartExchange(hostAddress, host.GetPublicEndpoint());
    third.corruptTag = false;
    sessions::ConsoleAddress wrongAddress = hostAddress;
    wrongAddress[35] ^= std::byte{0x01};
    third.StartExchange(wrongAddress, host.GetPublicEndpoint());
    pair.Run(Milliseconds(300));
    Check("a message with a wrong HMAC, and one for an address that differs from the host's in one byte", host.peers.GetDroppedMessageCount(), dropped + 2);
    Check("got no answer", third.responderMessages == 2 && host.peers.GetSentExchangeCount() == 2);
    Check("a session is unregistered", host.peers.UnregisterKey(SESSION), sessions::Result::SUCCESS);
    third.StartExchange(hostAddress, host.GetPublicEndpoint());
    pair.Run(Milliseconds(300));
    Check("a message for a session that is not registered gets none either", third.responderMessages == 2 &&
                                                                               host.peers.GetDroppedMessageCount() == dropped + 3);
}

// An initiator that never sends a packet: the answer is repeated nine times, a second apart, and the association is
// lost.
void TestResponderRepeats()
{
    Pair pair;
    Party &host = pair.host;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
    pair.Run(Milliseconds(100));
    // The answers arrive; the console's pulses are lost.
    pair.thirdMuted = true;
    pair.Run(Milliseconds(10700));
    Check("the simulated console saw the answer ten times", third.responderMessages, 10);
    bool rising = true;
    for (size_t index = 1; index < third.messageTimes.size(); index++)
        rising = rising && third.messageTimes[index] > third.messageTimes[index - 1] && third.vectors[index] != third.vectors[index - 1];
    Check("each with a later time and a new vector", rising);
    Check("then the host's association was lost and nothing more went out", host.peers.GetSentExchangeCount() == 10 &&
                                                                               host.sentSizes.size() == 10 && host.recorder.packets.empty());
}

// Where an association takes packets from and sends to: a packet is taken from any source once the association is
// established, found by its receiver number alone; what the console sends goes on to the source of the first valid
// packet, which no later packet moves. A repeated initiator message from another source, while the console still
// answers, moves the address its answer goes to.
void TestPacketSources()
{
    Pair pair;
    Party &host = pair.host;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    logon::Endpoint first = third.publicEndpoint;
    logon::Endpoint second = first;
    second.port = static_cast<uint16_t>(first.port + 7);
    logon::Endpoint other = first;
    other.port = static_cast<uint16_t>(first.port + 9);

    // The initiator's message again from another source, before any packet: the answer goes to the new source.
    third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
    pair.Run(Milliseconds(400));
    int answers = third.responderMessages;
    third.publicEndpoint = second;
    third.RepeatExchange();
    pair.Run(Milliseconds(400));
    Check("a repeated initiator message from another source is answered there", third.responderMessages > answers);

    // The first valid packet fixes the address: here the second source.
    third.SendData(3000, 3001, ToBytes("first"));
    pair.Run(Milliseconds(200));
    Check("the first packet connects the console", host.recorder.packets.size(), 1);
    sessions::SecureAddress handle = host.recorder.packets[0].from;

    // A later packet from a third source is taken, and moves nothing.
    third.publicEndpoint = other;
    third.SendData(3000, 3001, ToBytes("moved"));
    pair.Run(Milliseconds(200));
    Check("a packet from another source is taken on the established association",
          host.recorder.packets.size() == 2 && host.recorder.packets[1].from == handle);
    // The console is reachable at the first packet's source alone from here on.
    int pulses = third.pulses;
    third.publicEndpoint = second;
    pair.Run(Milliseconds(22000));
    Check("the console's pulse goes to the source of the first packet, not to the later one", third.pulses, pulses + 1);
    Check("and the association stands", host.peers.GetConnectStatus(handle), sessions::ConnectStatus::CONNECTED);
}

// The time without a valid packet counts from the exchange's start on the console that started it: the answer to its
// message is no packet and does not start the time again.
void TestLossCountsFromExchangeStart()
{
    Pair pair;
    Party &guest = pair.guest;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    third.silent = true;
    sessions::SecureAddress handle{};
    Check("the guest gets a secure address for the console", guest.peers.TranslateAddress(third.address, SESSION, &handle), sessions::Result::SUCCESS);
    Check("and starts the exchange", guest.peers.Connect(handle), sessions::Result::SUCCESS);
    // The console answers only the sixth message, five seconds in.
    pair.Run(Milliseconds(5200));
    third.silent = false;
    pair.Run(Milliseconds(1500));
    Check("the console answered late", third.established && guest.peers.GetConnectStatus(handle) == sessions::ConnectStatus::CONNECTED);
    // It then sends nothing: 130 s after the exchange began, not after its answer, the association is lost.
    pair.Run(Milliseconds(121500));
    Check("128 seconds after the exchange began the association stands", guest.peers.GetConnectStatus(handle), sessions::ConnectStatus::CONNECTED);
    pair.Run(Milliseconds(2800));
    Check("131 seconds after it began, 125 after the answer, it is lost", guest.peers.GetConnectStatus(handle), sessions::ConnectStatus::LOST);
}

// An established association: an empty pulse after 20 s without a packet, lost with a delete message after 130 s
// without a valid one; a delete message from the other console ends it without an answer.
void TestPulseAndLoss()
{
    Pair pair;
    Party &host = pair.host;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
    pair.Run(Milliseconds(400));
    third.SendData(3000, 3001, ToBytes("ping"));
    pair.Run(Milliseconds(200));
    Check("the simulated console is connected to the host", host.recorder.packets.size(), 1);
    sessions::SecureAddress handle = host.recorder.packets[0].from;
    pair.Run(Milliseconds(19000));
    Check("nothing is sent in the first 19 seconds of silence", third.pulses, 0);
    pair.Run(Milliseconds(1500));
    Check("an empty pulse goes out after 20", third.pulses, 1);
    pair.Run(Milliseconds(100000));
    Check("and every 20 seconds after it", third.pulses, 6);
    Check("the association is still connected after 121 seconds without a packet from the console", host.peers.GetConnectStatus(handle),
          sessions::ConnectStatus::CONNECTED);
    pair.Run(Milliseconds(10000));
    Check("it is lost after 130", host.peers.GetConnectStatus(handle), sessions::ConnectStatus::LOST);
    Check("with a delete message of reason 0", third.deleteReasons == std::vector<uint32_t>{0});
    size_t sent = host.sentSizes.size();
    pair.Run(Milliseconds(25000));
    Check("a lost association sends nothing more", host.sentSizes.size(), sent);

    // A delete message from the other console.
    third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
    pair.Run(Milliseconds(400));
    third.SendData(3000, 3001, ToBytes("again"));
    pair.Run(Milliseconds(200));
    handle = host.recorder.packets.back().from;
    Check("a new association is connected", host.peers.GetConnectStatus(handle), sessions::ConnectStatus::CONNECTED);
    sent = host.sentSizes.size();
    third.SendDelete(1);
    pair.Run(Milliseconds(300));
    Check("the console's delete message ends it", host.peers.GetConnectStatus(handle), sessions::ConnectStatus::LOST);
    Check("without an answer", host.sentSizes.size() == sent && third.deleteReasons.size() == 1);
    Check("its address is given back", host.peers.UnregisterAddress(handle) == sessions::Result::SUCCESS && host.peers.GetAssociationCount() == 0);
}

// The ways a title or a sign-out ends associations: an address given back and a session unregistered tell the other
// console with reason 1, a sign-out with reason 0, and a sign-out leaves the registered sessions in place.
void TestEnds()
{
    for (int variant = 0; variant < 3; variant++) {
        Pair pair;
        Party &guest = pair.guest;
        sessions::SecureAddress hostHandle{};
        Check("the guest has the host's secure address", pair.Join(&hostHandle));
        pair.AddThird();
        SimulatedConsole &third = *pair.third;
        sessions::SecureAddress handle{};
        Check("the guest connects to the simulated console", guest.peers.TranslateAddress(third.address, SESSION, &handle) == sessions::Result::SUCCESS &&
                                                                 guest.peers.Connect(handle) == sessions::Result::SUCCESS);
        pair.Run(Milliseconds(400));
        Check("and is connected", guest.peers.GetConnectStatus(handle) == sessions::ConnectStatus::CONNECTED && third.pulses == 1);
        if (variant == 0) {
            Check("the address is given back", guest.peers.UnregisterAddress(handle), sessions::Result::SUCCESS);
            pair.Run(Milliseconds(200));
            Check("the console is told with reason 1", third.deleteReasons == std::vector<uint32_t>{1});
            Check("the association is gone and the session still registered", guest.peers.GetAssociationCount() == 1 &&
                                                                                  guest.peers.GetKeys().Find(SESSION) != nullptr);
        } else if (variant == 1) {
            Check("the session is unregistered", guest.peers.UnregisterKey(SESSION), sessions::Result::SUCCESS);
            pair.Run(Milliseconds(200));
            Check("the console is told with reason 1", third.deleteReasons == std::vector<uint32_t>{1});
            Check("every association of the session is gone, the idle one to the host too", guest.peers.GetAssociationCount() == 0 &&
                                                                                                guest.peers.GetKeys().GetCount() == 0);
            Check("a session that is not registered cannot be unregistered", guest.peers.UnregisterKey(SESSION), sessions::Result::INVALID_ARGUMENT);
        } else {
            guest.logon.SignOut();
            pair.Run(Milliseconds(200));
            Check("a sign-out tells the console with reason 0", third.deleteReasons == std::vector<uint32_t>{0});
            Check("and frees every association, but keeps the session registered", guest.peers.GetAssociationCount() == 0 &&
                                                                                       guest.peers.GetKeys().Find(SESSION) != nullptr);
            sessions::ConsoleAddress signedOut = guest.peers.GetOwnAddress();
            Check("signed out, the console's own address has no public part", Dump(std::span(signedOut).subspan(4, 6)), "000000000000");
            sessions::SecureAddress again{};
            Check("an exchange started while signed out", guest.peers.TranslateAddress(third.address, SESSION, &again) == sessions::Result::SUCCESS &&
                                                              guest.peers.Connect(again) == sessions::Result::SUCCESS);
            pair.Run(Milliseconds(10500));
            Check("sends nothing and is lost after its ten seconds", guest.peers.GetSentExchangeCount() == 1 &&
                                                                         guest.peers.GetConnectStatus(again) == sessions::ConnectStatus::LOST);
        }
    }
}

// Packets that wait for an exchange are bounded as a socket's send buffer bounds them: a packet is taken while fewer
// than 16 384 bytes wait, whatever its own length. They go out in their order when the exchange is over.
void TestQueue()
{
    Pair pair;
    Party &guest = pair.guest;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    Bytes full(gateway::MAXIMUM_DATA_BYTES, std::byte{0x41});
    int taken = 0;
    while (taken < 20 && guest.peers.Send(hostHandle, MakePacket(full)) == sessions::Result::SUCCESS)
        taken++;
    Check("thirteen packets of 1304 bytes wait for the exchange: the thirteenth is taken at 15 648 bytes", taken, 13);
    Check("a fourteenth would block", guest.peers.Send(hostHandle, MakePacket(ToBytes("x"))), sessions::Result::WOULD_BLOCK);
    Check("which is 10035", static_cast<uint32_t>(sessions::Result::WOULD_BLOCK), 10035);
    pair.Run(Milliseconds(500));
    Check("all thirteen arrive", pair.host.recorder.packets.size(), 13);
    pair.host.recorder.packets.clear();

    // Small packets: the pool's sixteen places bound them before the bytes do.
    Check("the address is given back", guest.peers.UnregisterAddress(hostHandle), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(300));
    Check("and asked for again", guest.peers.TranslateAddress(pair.host.peers.GetOwnAddress(), SESSION, &hostHandle), sessions::Result::SUCCESS);
    taken = 0;
    while (taken < 20 && guest.peers.Send(hostHandle, MakePacket(ToBytes("p" + std::to_string(taken)))) == sessions::Result::SUCCESS)
        taken++;
    Check("sixteen small packets wait", taken, 16);
    Check("a seventeenth has no buffer", guest.peers.Send(hostHandle, MakePacket(ToBytes("p16"))), sessions::Result::NO_BUFFERS);
    Check("which is 10055", static_cast<uint32_t>(sessions::Result::NO_BUFFERS), 10055);
    pair.Run(Milliseconds(500));
    Check("all sixteen arrive in their order", ListData(pair.host.recorder.packets), "p0 p1 p2 p3 p4 p5 p6 p7 p8 p9 p10 p11 p12 p13 p14 p15 ");
    Check("and the pool is free again", guest.peers.Send(hostHandle, MakePacket(ToBytes("p17"))), sessions::Result::SUCCESS);
}

// A joining console that holds a wrong address for the host: the host drops every message without an answer and says
// why in its trace, but still answers the requests to open its NAT, each of which makes the guest send once more.
void TestWrongHostAddress()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    Check("both consoles sign in and register the session", pair.signedIn && host.peers.RegisterKey(SESSION, SESSION_KEY) == sessions::Result::SUCCESS &&
                                                                guest.peers.RegisterKey(SESSION, SESSION_KEY) == sessions::Result::SUCCESS);
    Check("no key-exchange message has arrived at the host", host.peers.GetExchangeTrace().count == 0 &&
                                                                 host.peers.GetExchangeTrace().outcome == sessions::ExchangeOutcome::NONE);
    // The host's address with another local address, as a service might hand it out.
    sessions::ConsoleAddress hostAddress = host.peers.GetOwnAddress();
    sessions::ConsoleAddress wrongAddress = hostAddress;
    wrongAddress[3] ^= std::byte{0x01};
    sessions::SecureAddress handle{};
    Check("the guest gets a secure address for the wrong address", guest.peers.TranslateAddress(wrongAddress, SESSION, &handle), sessions::Result::SUCCESS);
    Check("and starts the exchange", guest.peers.Connect(handle), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(500));
    const sessions::ExchangeTrace &trace = host.peers.GetExchangeTrace();
    Check("the host dropped the message because the address it names differs from the host's own",
          std::string(sessions::DescribeExchangeOutcome(trace.outcome)),
          "dropped: the address it names as this console's differs from this console's own");
    Check("its trace holds the message's sender, the address it named, the host's own and where it came from",
          trace.count == 1 && !trace.isResponse && trace.hasAddresses && trace.namedAddress == wrongAddress && trace.ownAddress == hostAddress &&
              trace.senderAddress == guest.peers.GetOwnAddress() && trace.from == guest.GetPublicEndpoint());
    Check("no association was made and nothing answered", host.peers.GetAssociationCount() == 0 && host.sentSizes.empty());
    pair.Run(Milliseconds(10500));
    Check("the guest's association is lost after its ten seconds", guest.peers.GetConnectStatus(handle), sessions::ConnectStatus::LOST);
    Check("the host answered each of the nine requests to open its NAT", host.peers.GetAnsweredNATRequestCount() == 9 &&
                                                                             host.sentSizes == std::vector<size_t>(9, 50));
    Check("each answer made the guest send its message once more: nineteen in all", guest.peers.GetSentExchangeCount() == 19 && trace.count == 19);

    // The unicast test of the sender's address.
    const std::array<std::array<uint8_t, 4>, 7> addresses = {{{0, 1, 2, 3}, {127, 0, 0, 1}, {224, 0, 0, 1}, {239, 255, 255, 255}, {255, 255, 255, 255},
                                                              {240, 0, 0, 1}, {10, 255, 255, 255}}};
    std::string verdicts;
    for (const std::array<uint8_t, 4> &address : addresses) {
        std::array<std::byte, 4> bytes = {static_cast<std::byte>(address[0]), static_cast<std::byte>(address[1]), static_cast<std::byte>(address[2]),
                                          static_cast<std::byte>(address[3])};
        verdicts += sessions::IsUnicastAddress(bytes) ? "yes " : "no ";
    }
    Check("0.x, 127.x, 224.x to 239.x and 255.255.255.255 are no console's address; 240.x and a directed broadcast are", verdicts,
          "no no no no no yes yes ");
}

// Exchanges that meet an association: one the title made keeps the title's address for the console; a new answer on
// an association that has received nothing gives new keys under the sequence numbers that were; message times compare
// as signed numbers; a changed address ends an established association with a delete message of reason 0.
void TestExistingAssociations()
{
    {
        // The host's title holds an address for the guest that differs from the guest's own in one byte.
        Pair pair;
        Party &host = pair.host;
        Party &guest = pair.guest;
        sessions::SecureAddress hostHandle{};
        Check("the guest has the host's secure address", pair.Join(&hostHandle));
        sessions::ConsoleAddress staleAddress = guest.peers.GetOwnAddress();
        staleAddress[30] ^= std::byte{0x01};
        sessions::SecureAddress guestHandle{};
        Check("the host's title asks for the guest by a stale address", host.peers.TranslateAddress(staleAddress, SESSION, &guestHandle),
              sessions::Result::SUCCESS);
        Check("the guest starts the exchange", guest.peers.Connect(hostHandle), sessions::Result::SUCCESS);
        pair.Run(Milliseconds(500));
        Check("the host answers on the association its title made, which keeps its secure address", host.peers.GetConnectStatus(guestHandle) ==
                                                                                                        sessions::ConnectStatus::PENDING &&
                                                                                                    host.peers.GetAssociationCount() == 1);
        sessions::ConsoleAddress kept{};
        sessions::SessionId keptSession{};
        Check("and the address the title gave", host.peers.GetPeerAddress(guestHandle, &kept, &keptSession) == sessions::Result::SUCCESS &&
                                                    kept == staleAddress);
        Check("the guest drops the answer, which names the stale address as the guest's",
              guest.peers.GetExchangeTrace().outcome == sessions::ExchangeOutcome::OWN_ADDRESS_DIFFERS && guest.peers.GetExchangeTrace().isResponse &&
                  guest.peers.GetConnectStatus(hostHandle) == sessions::ConnectStatus::PENDING);
    }
    {
        Pair pair;
        Party &guest = pair.guest;
        sessions::SecureAddress hostHandle{};
        Check("the guest has the host's secure address", pair.Join(&hostHandle));
        pair.AddThird();
        SimulatedConsole &third = *pair.third;
        sessions::SecureAddress handle{};
        Check("the guest connects to the simulated console", guest.peers.TranslateAddress(third.address, SESSION, &handle) == sessions::Result::SUCCESS &&
                                                                 guest.peers.Connect(handle) == sessions::Result::SUCCESS);
        pair.Run(Milliseconds(400));
        Check("its pulse is the association's first packet", third.pulses == 1 && third.lastSequenceNumber == 1);
        third.RepeatExchange();
        pair.Run(Milliseconds(300));
        Check("the same answer again brings one more pulse, under the next sequence number", third.pulses == 2 && third.lastSequenceNumber == 2);
        third.AnswerWithNewNonce();
        pair.Run(Milliseconds(300));
        Check("an answer with a new nonce brings a pulse under the new keys", third.pulses == 3 && third.refusedPackets == 0);
        Check("whose sequence number goes on from where it was", third.lastSequenceNumber, 3);
        Check("the guest is still connected on the same secure address", guest.peers.GetConnectStatus(handle), sessions::ConnectStatus::CONNECTED);
        third.SendData(4000, 4001, ToBytes("first"));
        pair.Run(Milliseconds(200));
        Check("the console's first packet opens on the guest", ListData(guest.recorder.packets), "first ");
        third.AnswerWithNewNonce();
        pair.Run(Milliseconds(300));
        Check("an answer after a packet has arrived is dropped: the association waits for none",
              std::string(sessions::DescribeExchangeOutcome(guest.peers.GetExchangeTrace().outcome)), "dropped: the association waits for no answer");
    }
    {
        // The title asks for a connected console again by an address that differs in one byte.
        Pair pair;
        Party &guest = pair.guest;
        sessions::SecureAddress hostHandle{};
        Check("the guest has the host's secure address", pair.Join(&hostHandle));
        pair.AddThird();
        SimulatedConsole &third = *pair.third;
        sessions::SecureAddress handle{};
        Check("the guest connects to the simulated console", guest.peers.TranslateAddress(third.address, SESSION, &handle) == sessions::Result::SUCCESS &&
                                                                 guest.peers.Connect(handle) == sessions::Result::SUCCESS);
        pair.Run(Milliseconds(400));
        sessions::ConsoleAddress moved{};
        std::copy(third.address.begin(), third.address.end(), moved.begin());
        moved[20] ^= std::byte{0x01};
        sessions::SecureAddress movedHandle{};
        Check("the changed address gives a new secure address for a new, idle association",
              guest.peers.TranslateAddress(moved, SESSION, &movedHandle) == sessions::Result::SUCCESS && movedHandle != handle &&
                  guest.peers.GetConnectStatus(handle) == sessions::ConnectStatus::LOST &&
                  guest.peers.GetConnectStatus(movedHandle) == sessions::ConnectStatus::IDLE);
        pair.Run(Milliseconds(200));
        Check("and the association that stood ended with a delete message of reason 0", third.deleteReasons == std::vector<uint32_t>{0});
    }
    {
        // Message times compare as signed numbers: a time with its top bit set is earlier than a small one.
        Pair pair;
        Party &host = pair.host;
        sessions::SecureAddress hostHandle{};
        Check("the guest has the host's secure address", pair.Join(&hostHandle));
        pair.AddThird();
        SimulatedConsole &third = *pair.third;
        third.messageTime = 0xFFFFFFFFFFFFFFF0;
        third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
        pair.Run(Milliseconds(300));
        Check("a message with a time whose top bit is set is answered", third.responderMessages, 1);
        third.messageTime = 5;
        third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
        pair.Run(Milliseconds(300));
        Check("a later message with a small time counts as later", third.responderMessages, 2);
        third.messageTime = 0x8000000000000000;
        third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
        pair.Run(Milliseconds(300));
        Check("and one with the top bit set again as earlier: dropped", third.responderMessages == 2 &&
                                                                         host.peers.GetExchangeTrace().outcome == sessions::ExchangeOutcome::OLD_MESSAGE_TIME);
    }
}

// Frames in which nothing is due make no heap allocation.
void TestSteadyFrames()
{
    Pair pair;
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    Check("the exchange starts", pair.guest.peers.Connect(hostHandle), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(600));
    Check("the consoles are connected", pair.guest.peers.GetConnectStatus(hostHandle), sessions::ConnectStatus::CONNECTED);
    size_t allocations = 0;
    for (int frame = 0; frame < 20; frame++) {
        for (Party *party : {&pair.host, &pair.guest}) {
            size_t before = allocationCount;
            party->peers.Update(party->console.world.now);
            party->quality.Update(party->console.world.now);
            allocations += allocationCount - before;
            party->console.world.Advance(FRAME);
        }
    }
    Check("twenty frames of two connected consoles make no heap allocation", allocations, 0);
    Check("the counter counts", allocationCount > 0);
}

// --- Measuring a connection

// The probe and the reply: where each field lies, what is encrypted, what the tag covers.
void TestQualityMessages()
{
    sessions::RegistrationKeys keys = sessions::DeriveRegistrationKeys(SESSION, SESSION_KEY, SESSION_KEY);
    sessions::ConsoleAddress target = MakeAddress({std::byte{10}, std::byte{0}, std::byte{0}, std::byte{7}},
                                                  {{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{2}}, 5000}, 0x02, 0x50);
    sessions::ProbeFields probe;
    probe.lookupId = MakeArray<8>(0xB0);
    probe.targetIndex = 0x0102;
    probe.probeNumber = 5;
    probe.flags = sessions::PROBE_SECOND;
    probe.sessionId = SESSION;
    Check("the host's address is sealed", sessions::SealProbeTarget(keys, probe.lookupId, target, &probe.sealedTarget));
    Bytes plain(target.begin(), target.end());
    plain.resize(40, std::byte{0});
    Bytes sealed(40);
    Check("the cipher runs", crypto::cipher::EncryptBlocks(crypto::cipher::BlockCipher::TRIPLE_DES, keys.cipherKey, probe.lookupId, plain, sealed));
    Check("as the address and four zero bytes under the cipher key, from the lookup's id", Dump(probe.sealedTarget), Dump(sealed));
    sessions::ConsoleAddress opened{};
    Check("it opens to the address", sessions::OpenProbeTarget(keys, probe.lookupId, probe.sealedTarget, &opened) && opened == target);
    sessions::SealedTarget broken = probe.sealedTarget;
    broken[39] ^= std::byte{1};
    Check("a block whose last four bytes do not decrypt to zero does not", !sessions::OpenProbeTarget(keys, probe.lookupId, broken, &opened));

    std::array<std::byte, sessions::MAXIMUM_QUALITY_REPLY_BYTES> buffer;
    size_t size = 0;
    Check("a probe is built", sessions::BuildProbe(probe, keys, buffer, &size), gateway::Result::SUCCESS);
    std::span<const std::byte> datagram = std::span(buffer).first(size);
    Check("it is 82 bytes: four zero bytes and an entry 0x5806 of 78", size == 82 && Dump(datagram.first(10)) == "00000000" "0658" "4e00" "0000");
    Check("the lookup's id, the host's number, the probe's number, the flags, the session", Dump(datagram.subspan(4 + 0x06, 20)),
          "b0b1b2b3b4b5b6b7" "0201" "05" "01" + Dump(SESSION));
    Check("the sealed address", Dump(datagram.subspan(4 + 0x1A, 40)), Dump(sealed));
    crypto::hash::SHA1Digest digest = crypto::hash::ComputeHMACSHA1(keys.authenticationKey, datagram.subspan(4, 0x42));
    Check("and the first 12 bytes of the HMAC of the 66 bytes before them", Dump(datagram.subspan(4 + 0x42)), Dump(std::span(digest).first(12)));
    sessions::ProbeFields read;
    Check("the probe is read", sessions::ParseProbe(datagram.subspan(4), &read) == gateway::Result::SUCCESS && read.lookupId == probe.lookupId &&
                                   read.targetIndex == 0x0102 && read.probeNumber == 5 && read.flags == 1 && read.sessionId == SESSION &&
                                   read.sealedTarget == probe.sealedTarget);
    Check("its tag is right", sessions::IsProbeAuthentic(datagram.subspan(4), keys));
    Check("77 bytes are no probe", sessions::ParseProbe(datagram.subspan(4, 77), &read), gateway::Result::MALFORMED);
    Bytes changed(datagram.begin() + 4, datagram.end());
    changed[0x10] ^= std::byte{1};
    Check("a changed probe number fails the tag", !sessions::IsProbeAuthentic(changed, keys));

    sessions::QualityReplyFields fields;
    fields.lookupId = probe.lookupId;
    fields.targetIndex = 0x0102;
    fields.probeNumber = 5;
    fields.flags = sessions::REPLY_SECOND | sessions::REPLY_NO_DATA;
    fields.heldMicroseconds = 0x11223344;
    fields.gapMicroseconds = 0x55667788;
    Check("a pair's second reply is built", sessions::BuildQualityReply(fields, {}, keys, buffer, &size), gateway::Result::SUCCESS);
    datagram = std::span(buffer).first(size);
    Check("it is 43 bytes: an entry 0x5807 of 39", size == 43 && Dump(datagram.first(10)) == "00000000" "0758" "2700" "0000");
    Check("the ids, the flags, the time held, the gap and no padding", Dump(datagram.subspan(4 + 0x06, 21)),
          "b0b1b2b3b4b5b6b7" "0201" "05" "09" "44332211" "88776655" "00");
    digest = crypto::hash::ComputeHMACSHA1(keys.authenticationKey, datagram.subspan(4, 0x1B));
    Check("and the first 12 bytes of the HMAC of the 27 bytes before them", Dump(datagram.subspan(4 + 0x1B)), Dump(std::span(digest).first(12)));
    Check("data in a reply that is no data reply is refused", sessions::BuildQualityReply(fields, ToBytes("x"), keys, buffer, &size),
          gateway::Result::INVALID_PARAMETER);

    fields.flags = sessions::REPLY_DATA;
    Bytes data = ToBytes("eleven byte");
    Check("a data reply is built", sessions::BuildQualityReply(fields, data, keys, buffer, &size), gateway::Result::SUCCESS);
    datagram = std::span(buffer).first(size);
    Check("its data is padded to 16 bytes, with 5 as the pad length", size == 43 + 16 && Dump(datagram.subspan(4 + 2, 2)) == "3700" &&
                                                                          datagram[4 + 0x1A] == std::byte{5});
    Bytes padded = data;
    padded.resize(16, std::byte{0});
    Bytes block(16);
    Check("the cipher runs", crypto::cipher::EncryptBlocks(crypto::cipher::BlockCipher::TRIPLE_DES, keys.cipherKey, fields.lookupId, padded, block));
    Check("and encrypted from the lookup's id", Dump(datagram.subspan(4 + 0x27)), Dump(block));
    Bytes covered(datagram.begin() + 4, datagram.begin() + 4 + 0x1B);
    covered.insert(covered.end(), block.begin(), block.end());
    digest = crypto::hash::ComputeHMACSHA1(keys.authenticationKey, covered);
    Check("the tag covers the 27 bytes and the encrypted data", Dump(datagram.subspan(4 + 0x1B, 12)), Dump(std::span(digest).first(12)));
    sessions::QualityReply reply;
    Check("the reply is read", sessions::ParseQualityReply(datagram.subspan(4), &reply) == gateway::Result::SUCCESS && reply.padBytes == 5 &&
                                   reply.fields.flags == sessions::REPLY_DATA && reply.fields.heldMicroseconds == 0x11223344);
    std::array<std::byte, sessions::MAXIMUM_QUALITY_DATA_BYTES> opened_data;
    size_t dataBytes = 0;
    Check("it opens", sessions::OpenQualityReply(reply, keys, opened_data, &dataBytes), gateway::Result::SUCCESS);
    Check("to the data", Text(std::span(opened_data).first(dataBytes)), "eleven byte");
    sessions::RegistrationKeys otherKeys = sessions::DeriveRegistrationKeys(OTHER_SESSION, SESSION_KEY, SESSION_KEY);
    Check("under another session's keys it does not", sessions::OpenQualityReply(reply, otherKeys, opened_data, &dataBytes),
          gateway::Result::AUTHENTICATION_FAILED);

    auto parseChanged = [&](size_t offset, uint8_t value, size_t length) {
        Bytes bytes(datagram.begin() + 4, datagram.begin() + 4 + length);
        bytes[offset] = static_cast<std::byte>(value);
        WriteLittleEndian<uint16_t>(bytes, 2, static_cast<uint16_t>(length));
        sessions::QualityReply parsed;
        return sessions::ParseQualityReply(bytes, &parsed);
    };
    Check("pad bytes in a reply that is no data reply", parseChanged(0x11, 0x01, 39 + 16), gateway::Result::MALFORMED);
    Check("eight pad bytes", parseChanged(0x1A, 8, 39 + 16), gateway::Result::MALFORMED);
    Check("data that is not whole blocks", parseChanged(0x1A, 0, 39 + 15), gateway::Result::MALFORMED);
    Check("more pad bytes than data", parseChanged(0x1A, 5, 39), gateway::Result::MALFORMED);
    Check("38 bytes are no reply", parseChanged(0x1A, 0, 38), gateway::Result::MALFORMED);
    Bytes most(sessions::MAXIMUM_QUALITY_DATA_BYTES, std::byte{0x33});
    Check("256 bytes of data fit a reply", sessions::BuildQualityReply(fields, most, keys, buffer, &size) == gateway::Result::SUCCESS && size == 43 + 256);
    most.push_back(std::byte{0});
    Check("257 do not", sessions::BuildQualityReply(fields, most, keys, buffer, &size), gateway::Result::INVALID_PARAMETER);
}

// The figures of a lookup from its samples.
void TestFigures()
{
    std::array<uint32_t, 8> gaps = {0, 0, 0, 0, 0, 0, 0, 0};
    Check("no gap gives no bandwidth", sessions::EstimateBandwidth(std::span(gaps).first(4), 1088), 0);
    gaps = {2000, 0, 0, 0, 0, 0, 0, 0};
    Check("one gap of 2 ms between two probes: 1088 bits in 2 ms", sessions::EstimateBandwidth(std::span(gaps).first(3), 1088), 544000);
    gaps = {2000, 1000, 0, 0, 0, 0, 0, 0};
    Check("two samples give their mean", sessions::EstimateBandwidth(std::span(gaps).first(2), 1088), (544000 + 1088000) / 2);
    gaps = {1, 0, 0, 0, 0, 0, 0, 0};
    Check("a sample is at most 10 000 000", sessions::EstimateBandwidth(std::span(gaps).first(1), 1088), 10000000);
    // Samples 100 000, 101 000, 102 000 form one group (each less than 5 000 above the first); 200 000 another.
    gaps = {10880, 10772, 10667, 5440, 0, 0, 0, 0};
    uint32_t first = 1088u * 1000000 / 10880;
    uint32_t second = 1088u * 1000000 / 10772;
    uint32_t third = 1088u * 1000000 / 10667;
    Check("of two groups the one that holds more samples wins, with the mean of its samples", sessions::EstimateBandwidth(std::span(gaps).first(4), 1088),
          (first + second + third) / 3);
    gaps = {10880, 5440, 5430, 0, 0, 0, 0, 0};
    Check("whichever end it is at", sessions::EstimateBandwidth(std::span(gaps).first(3), 1088), (1088u * 1000000 / 5440 + 1088u * 1000000 / 5430) / 2);
    // Three groups of one sample each: the middle one lies nearest to the others.
    gaps = {10880, 5440, 2720, 0, 0, 0, 0, 0};
    Check("of three single samples far apart the middle one wins", sessions::EstimateBandwidth(std::span(gaps).first(3), 1088), 200000);
    // Two groups of two: a tie, which gives the mean of the two values.
    gaps = {10880, 10880, 5440, 5440, 0, 0, 0, 0};
    Check("two groups of the same size tie and give the mean of their values", sessions::EstimateBandwidth(std::span(gaps).first(4), 1088), 150000);

    std::array<uint32_t, 6> samples = {0, 0, 0, 0, 0, 0};
    uint16_t minimum = 0;
    uint16_t median = 0;
    sessions::SummarizeRoundTrips(samples, &minimum, &median);
    Check("no sample gives no round trip", minimum == 0xFFFF && median == 0xFFFF);
    samples = {30400, 0, 10499, 20500, 0, 0};
    sessions::SummarizeRoundTrips(samples, &minimum, &median);
    Check("the smallest sample and the median, in rounded milliseconds, zeros left out", minimum == 10 && median == 21);
    samples = {30400, 40000, 10499, 20500, 0, 0};
    sessions::SummarizeRoundTrips(samples, &minimum, &median);
    Check("an even count gives the mean of the two middle samples", median, 25);
    samples = {90000000, 0, 0, 0, 0, 0};
    sessions::SummarizeRoundTrips(samples, &minimum, &median);
    Check("a round trip is at most 0xFFFF milliseconds", minimum == 0xFFFF && median == 0xFFFF);
}

std::string DescribeInfo(const sessions::QualityInfo *info)
{
    if (info == nullptr)
        return "none";
    char text[160];
    std::snprintf(text, sizeof(text), "flags %02X sent %u received %u data \"%s\" up %u down %u", static_cast<unsigned>(info->flags),
                  static_cast<unsigned>(info->probesSent), static_cast<unsigned>(info->probesReceived),
                  Text(std::span(info->data).first(info->dataBytes)).c_str(), static_cast<unsigned>(info->upstreamBitsPerSecond),
                  static_cast<unsigned>(info->downstreamBitsPerSecond));
    return text;
}

sessions::LookupTarget MakeTarget(const sessions::ConsoleAddress &address)
{
    sessions::LookupTarget target;
    target.address = address;
    target.sessionId = SESSION;
    target.sessionKey = SESSION_KEY;
    return target;
}

// A searcher measures a host that listens: pairs one after the other, then the data; the figures.
void TestLookup()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    Check("both consoles sign in", pair.signedIn);
    Check("a listener needs a registered session", host.quality.Listen(SESSION, {}, 0, sessions::LISTEN_ENABLE), sessions::Result::INVALID_ARGUMENT);
    Check("the host registers the session", host.peers.RegisterKey(SESSION, SESSION_KEY), sessions::Result::SUCCESS);
    Bytes data = ToBytes("map: canyon");
    Check("and listens with data", host.quality.Listen(SESSION, data, 0, sessions::LISTEN_ENABLE | sessions::LISTEN_SET_DATA), sessions::Result::SUCCESS);
    // Each reading of a console's microsecond clock moves it: 1 ms on the host, 2 ms on the guest.
    host.console.world.environment.microsecondStep = 1000;
    guest.console.world.environment.microsecondStep = 2000;
    std::array<sessions::LookupTarget, 1> targets = {MakeTarget(host.peers.GetOwnAddress())};
    sessions::LookupHandle lookup = sessions::NO_LOOKUP;
    Check("a lookup with four probes starts, with nothing registered on the searcher", guest.quality.StartLookup(targets, 4, 0, &lookup) ==
                                                                                           sessions::Result::SUCCESS &&
                                                                                       guest.peers.GetKeys().GetCount() == 0);
    Check("its host is pending", guest.quality.GetPendingCount(lookup), 1);
    pair.Run(Milliseconds(200));
    Check("the first pair went out back to back: two datagrams of 82 bytes", guest.sentSizes == std::vector<size_t>{82, 82});
    pair.Run(Milliseconds(3000));
    Check("the host is done with", guest.quality.GetPendingCount(lookup), 0);
    Check("four pairs and one data request went out, each pair after the reply to the one before", guest.quality.GetSentProbeCount(), 9);
    Check("the host answered each pair with two replies of 43 bytes and the request with the data", host.quality.GetSentReplyCount() == 9 &&
                                                                                                    host.sentSizes ==
                                                                                                        std::vector<size_t>{43, 43, 43, 43, 43, 43, 43,
                                                                                                                            43, 43 + 16});
    // The two probes of a pair arrive 1 ms apart on the host's clock, the two replies 2 ms apart on the guest's.
    Check("the host answered, has data, and the bandwidths are 1088 bits in 1 ms and 776 bits in 2 ms", DescribeInfo(guest.quality.GetInfo(lookup, 0)),
          "flags 0B sent 5 received 4 data \"map: canyon\" up 1088000 down 388000");
    const sessions::QualityInfo *info = guest.quality.GetInfo(lookup, 0);
    Check("the round trips are those of the frames: 200 ms less what the host held the probes", info->minimumRoundTripMilliseconds <= 200 &&
                                                                                                 info->minimumRoundTripMilliseconds >= 90 &&
                                                                                                 info->medianRoundTripMilliseconds >=
                                                                                                     info->minimumRoundTripMilliseconds &&
                                                                                                 info->medianRoundTripMilliseconds <= 200);
    Check("no probe, reply or NAT request was dropped or needed", host.quality.GetDroppedCount() + guest.quality.GetDroppedCount() +
                                                                      guest.quality.GetSentNATRequestCount(),
          0);
    Check("a target outside the lookup has no result", guest.quality.GetInfo(lookup, 1) == nullptr);
    guest.quality.ReleaseLookup(lookup);
    Check("a released lookup has none either", guest.quality.GetInfo(lookup, 0) == nullptr && guest.quality.GetPendingCount(lookup) == 0);

    // The sign-in's bandwidth limit caps the figure towards the host.
    Check("a second lookup starts", guest.quality.StartLookup(targets, 2, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(2000));
    Check("with two probes: two pairs and the data request", DescribeInfo(guest.quality.GetInfo(lookup, 0)),
          "flags 0B sent 3 received 2 data \"map: canyon\" up 1088000 down 388000");

    // A lookup for the data alone.
    guest.quality.ReleaseLookup(lookup);
    size_t sentBefore = guest.sentSizes.size();
    Check("a lookup with no probes starts", guest.quality.StartLookup(targets, 0, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(600));
    Check("one data request goes out", guest.sentSizes.size(), sentBefore + 1);
    Check("and brings the data, without figures", DescribeInfo(guest.quality.GetInfo(lookup, 0)),
          "flags 0B sent 1 received 0 data \"map: canyon\" up 0 down 0");
    Check("its round trips read as none", guest.quality.GetInfo(lookup, 0)->minimumRoundTripMilliseconds == sessions::NO_ROUND_TRIP &&
                                              guest.quality.GetInfo(lookup, 0)->medianRoundTripMilliseconds == sessions::NO_ROUND_TRIP);

    // Limits of the lookups.
    sessions::LookupHandle second = sessions::NO_LOOKUP;
    sessions::LookupHandle thirdLookup = sessions::NO_LOOKUP;
    Check("a second lookup runs beside the first", guest.quality.StartLookup(targets, 1, 0, &second), sessions::Result::SUCCESS);
    Check("a third has no buffer", guest.quality.StartLookup(targets, 1, 0, &thirdLookup), sessions::Result::NO_BUFFERS);
    guest.quality.ReleaseLookup(second);
    std::array<sessions::LookupTarget, 9> many;
    many.fill(targets[0]);
    Check("nine hosts are more than a lookup takes", guest.quality.StartLookup(many, 1, 0, &second), sessions::Result::NO_BUFFERS);

    // A session that is unregistered loses its listener.
    Check("the host unregisters the session", host.peers.UnregisterKey(SESSION), sessions::Result::SUCCESS);
    uint32_t replies = host.quality.GetSentReplyCount();
    guest.quality.ReleaseLookup(lookup);
    Check("a lookup of the host starts", guest.quality.StartLookup(targets, 1, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1000));
    Check("a console without a listener answers nothing", host.quality.GetSentReplyCount() == replies && guest.quality.GetPendingCount(lookup) == 1);
}

// A listener that was never enabled answers a pair with the one reply that carries its data and says so.
void TestDisabledListener()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    Check("the host registers the session", pair.signedIn && host.peers.RegisterKey(SESSION, SESSION_KEY) == sessions::Result::SUCCESS);
    Check("and makes a listener with data, without enabling it", host.quality.Listen(SESSION, ToBytes("full"), 0, sessions::LISTEN_SET_DATA),
          sessions::Result::SUCCESS);
    std::array<sessions::LookupTarget, 1> targets = {MakeTarget(host.peers.GetOwnAddress())};
    sessions::LookupHandle lookup = sessions::NO_LOOKUP;
    Check("a lookup with four probes starts", guest.quality.StartLookup(targets, 4, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1000));
    Check("the host answered the first pair with one reply of 43 + 8 bytes", host.sentSizes == std::vector<size_t>{51});
    Check("which ends the host: contacted, disabled, with its data, after one pair", DescribeInfo(guest.quality.GetInfo(lookup, 0)),
          "flags 0F sent 1 received 0 data \"full\" up 0 down 0");
    Check("the listener is enabled", host.quality.Listen(SESSION, {}, 0, sessions::LISTEN_ENABLE), sessions::Result::SUCCESS);
    guest.quality.ReleaseLookup(lookup);
    Check("another lookup starts", guest.quality.StartLookup(targets, 1, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1500));
    Check("and finds it enabled, with the data it kept",
          DescribeInfo(guest.quality.GetInfo(lookup, 0)).starts_with("flags 0B sent 2 received 1 data \"full\""));
    Check("the listener is disabled again and its data taken away", host.quality.Listen(SESSION, {}, 0, sessions::LISTEN_DISABLE | sessions::LISTEN_SET_DATA),
          sessions::Result::SUCCESS);
    guest.quality.ReleaseLookup(lookup);
    Check("a third lookup starts", guest.quality.StartLookup(targets, 1, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1000));
    Check("and finds it disabled, without data", DescribeInfo(guest.quality.GetInfo(lookup, 0)), "flags 07 sent 1 received 0 data \"\" up 0 down 0");
    Check("the listener is released", host.quality.Listen(SESSION, {}, 0, sessions::LISTEN_RELEASE), sessions::Result::SUCCESS);

    // A console's own session: what its own listener would say, without a datagram.
    Check("the host listens again", host.quality.Listen(SESSION, ToBytes("mine"), 0, sessions::LISTEN_ENABLE | sessions::LISTEN_SET_DATA),
          sessions::Result::SUCCESS);
    size_t sent = host.sentSizes.size();
    sessions::LookupHandle own = sessions::NO_LOOKUP;
    Check("the host looks its own session up", host.quality.StartLookup(targets, 3, 0, &own), sessions::Result::SUCCESS);
    Check("which is done at once with its own listener's data and the largest bandwidth", DescribeInfo(host.quality.GetInfo(own, 0)),
          "flags 0B sent 3 received 3 data \"mine\" up 100000000 down 100000000");
    Check("and round trips of 0, with nothing sent", host.quality.GetInfo(own, 0)->minimumRoundTripMilliseconds == 0 && host.sentSizes.size() == sent &&
                                                         host.quality.GetPendingCount(own) == 0);
    // Targets that cannot be probed are done with at once.
    sessions::LookupTarget systemLink = targets[0];
    systemLink.sessionId[0] = std::byte{0x05};
    sessions::LookupTarget noPort = MakeTarget(MakeAddress({std::byte{10}, std::byte{0}, std::byte{0}, std::byte{9}},
                                                           {{std::byte{198}, std::byte{51}, std::byte{100}, std::byte{9}}, 0}, 0x09, 0x90));
    std::array<sessions::LookupTarget, 2> others = {systemLink, noPort};
    guest.quality.ReleaseLookup(lookup);
    Check("a lookup of a system-link session and of a host without a public port starts", guest.quality.StartLookup(others, 2, 0, &lookup),
          sessions::Result::SUCCESS);
    const std::string nothing = "flags 01 sent 0 received 0 data \"\" up 0 down 0";
    Check("both are done at once, with nothing measured", guest.quality.GetPendingCount(lookup) == 0 &&
                                                              DescribeInfo(guest.quality.GetInfo(lookup, 0)) == nothing &&
                                                              DescribeInfo(guest.quality.GetInfo(lookup, 1)) == nothing);
}

// A host that never answers: the contact, then four requests to open its NAT with a probe each, two seconds apart;
// done after ten seconds with nothing measured.
void TestSilentHost()
{
    Pair pair;
    Party &guest = pair.guest;
    Check("both consoles sign in", pair.signedIn);
    pair.AddThird();
    pair.third->silent = true;
    pair.third->answerProbes = false;
    std::array<sessions::LookupTarget, 1> targets = {MakeTarget(pair.third->address)};
    sessions::LookupHandle lookup = sessions::NO_LOOKUP;
    Check("a lookup of the silent console starts", guest.quality.StartLookup(targets, 3, 0, &lookup), sessions::Result::SUCCESS);
    std::string counts;
    for (int second = 0; second < 11; second++) {
        pair.Run(Milliseconds(1000));
        counts += std::to_string(guest.quality.GetSentProbeCount()) + "/" + std::to_string(guest.quality.GetSentNATRequestCount()) + " ";
    }
    Check("probe datagrams and NAT requests sent after each second", counts, "2/0 2/0 4/1 4/1 6/2 6/2 8/3 8/3 10/4 10/4 10/4 ");
    Check("the host is done with after ten seconds", guest.quality.GetPendingCount(lookup), 0);
    Check("with nothing but the count of probes sent", DescribeInfo(guest.quality.GetInfo(lookup, 0)), "flags 01 sent 5 received 0 data \"\" up 0 down 0");
    Check("and no round trip", guest.quality.GetInfo(lookup, 0)->minimumRoundTripMilliseconds, sessions::NO_ROUND_TRIP);
    Check("the simulated console found every probe and every request valid", pair.third->probes == 10 && pair.third->natRequests == 4);
}

// A host behind a NAT that drops the first probes: the request through the gateways makes it send a datagram, and the
// probes go to where that came from.
void TestFilteredHost()
{
    Pair pair;
    Party &host = pair.host;
    Party &guest = pair.guest;
    Check("the host registers the session", pair.signedIn && host.peers.RegisterKey(SESSION, SESSION_KEY) == sessions::Result::SUCCESS);
    Check("and listens", host.quality.Listen(SESSION, ToBytes("open"), 0, sessions::LISTEN_ENABLE | sessions::LISTEN_SET_DATA), sessions::Result::SUCCESS);
    host.natFilters = true;
    std::array<sessions::LookupTarget, 1> targets = {MakeTarget(host.peers.GetOwnAddress())};
    sessions::LookupHandle lookup = sessions::NO_LOOKUP;
    Check("a lookup with two probes starts", guest.quality.StartLookup(targets, 2, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1900));
    Check("the host's NAT dropped the first pair", host.blocked == 2 && host.quality.GetSentReplyCount() == 0);
    pair.Run(Milliseconds(2500));
    Check("after two seconds a request went through the gateways", guest.quality.GetSentNATRequestCount() == 1 && pair.forwards == 1);
    Check("the host answered it straight to the guest and the lookup went on", guest.quality.GetPendingCount(lookup), 0);
    Check("to its end", DescribeInfo(guest.quality.GetInfo(lookup, 0)).starts_with("flags 0B sent 5 received 2 data \"open\""));
}

// The SDK's lookup against the simulated console as the listener, which holds each probe a fixed time and reports a
// gap of 2 ms between the probes of a pair.
void TestSimulatedListener()
{
    Pair pair;
    Party &guest = pair.guest;
    Check("both consoles sign in", pair.signedIn);
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    third.qualityData = ToBytes("simulated host");
    guest.console.world.environment.microsecondStep = 500;
    std::array<sessions::LookupTarget, 1> targets = {MakeTarget(third.address)};
    sessions::LookupHandle lookup = sessions::NO_LOOKUP;
    Check("a lookup with three probes starts", guest.quality.StartLookup(targets, 3, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1500));
    Check("the simulated console found every probe valid: three pairs and a data request", third.probes, 7);
    Check("the lookup read its replies: the gap of 2 ms it reported, and 0.5 ms between its two replies as they arrived",
          DescribeInfo(guest.quality.GetInfo(lookup, 0)), "flags 0B sent 4 received 3 data \"simulated host\" up 544000 down 1552000");
    Check("the round trip is a frame's 100 ms less the 1.5 ms and 0.9 ms the console held the probes",
          guest.quality.GetInfo(lookup, 0)->minimumRoundTripMilliseconds >= 95 && guest.quality.GetInfo(lookup, 0)->medianRoundTripMilliseconds <= 100);

    // A listener that is disabled, and one without data.
    third.listenerDisabled = true;
    guest.quality.ReleaseLookup(lookup);
    Check("a lookup of the console, now disabled, starts", guest.quality.StartLookup(targets, 3, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(600));
    Check("its one reply ends the lookup", DescribeInfo(guest.quality.GetInfo(lookup, 0)), "flags 0F sent 1 received 0 data \"simulated host\" up 0 down 0");
    third.listenerDisabled = false;
    third.qualityData.clear();
    guest.quality.ReleaseLookup(lookup);
    Check("a lookup of the console, now without data, starts", guest.quality.StartLookup(targets, 2, 0, &lookup), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1000));
    Check("the second reply of the last pair says so, and no data request follows", DescribeInfo(guest.quality.GetInfo(lookup, 0)).starts_with(
                                                                                        "flags 03 sent 2 received 2 data \"\""));
}

// The SDK's listener against the simulated console as the searcher: a pair is answered by a pair, a data request by
// the data; repeats, old probe numbers and probes for another console are dropped; replies are paced to the rate.
void TestSimulatedProber()
{
    Pair pair;
    Party &host = pair.host;
    Check("the host registers the session", pair.signedIn && host.peers.RegisterKey(SESSION, SESSION_KEY) == sessions::Result::SUCCESS);
    Check("and listens with data", host.quality.Listen(SESSION, ToBytes("listener data"), 0, sessions::LISTEN_ENABLE | sessions::LISTEN_SET_DATA),
          sessions::Result::SUCCESS);
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    sessions::ConsoleAddress hostAddress = host.peers.GetOwnAddress();
    Endpoint hostEndpoint = host.GetPublicEndpoint();
    host.console.world.environment.microsecondStep = 700;
    third.SendProbe(hostAddress, hostEndpoint, 0, false);
    pair.Run(Milliseconds(300));
    Check("a pair is answered by two replies of 43 bytes", third.qualityReplies.size() == 2 && third.qualityReplies[0].datagramBytes == 43 &&
                                                               third.qualityReplies[1].datagramBytes == 43);
    const simulated::SeenQualityReply &firstReply = third.qualityReplies[0];
    const simulated::SeenQualityReply &secondReply = third.qualityReplies[1];
    Check("with valid tags, the lookup's ids and the probe's number", firstReply.tagValid && secondReply.tagValid && firstReply.targetIndex == 3 &&
                                                                          secondReply.targetIndex == 3 && firstReply.probeNumber == 0);
    Check("the first without flags, the second marked as the second: the listener has data", firstReply.flags == 0 && secondReply.flags == 1);
    // The host's clock moves 0.7 ms with each reading: the first probe, the second probe, then the reply.
    Check("the gap between the two probes as they arrived", firstReply.gapMicroseconds == 0 && secondReply.gapMicroseconds == 700);
    Check("and how long each was held: the first from its arrival, the second from its own", firstReply.heldMicroseconds == 1400 &&
                                                                                                 secondReply.heldMicroseconds == 700);
    third.SendProbe(hostAddress, hostEndpoint, 0, false);
    pair.Run(Milliseconds(300));
    Check("the same probe number again is dropped", third.qualityReplies.size() == 2 && host.quality.GetDroppedCount() == 2);
    third.SendProbePacket(hostAddress, hostEndpoint, 1, 1);
    pair.Run(Milliseconds(300));
    Check("a second packet without its first is dropped", third.qualityReplies.size() == 2 && host.quality.GetDroppedCount() == 3);
    third.SendProbe(hostAddress, hostEndpoint, 2, true);
    pair.Run(Milliseconds(300));
    Check("a data request with a higher number is answered by one reply", third.qualityReplies.size(), 3);
    Check("with the data flag, a valid tag and the listener's data", third.qualityReplies[2].flags == 4 && third.qualityReplies[2].tagValid &&
                                                                         Text(third.qualityReplies[2].data) == "listener data" &&
                                                                         third.qualityReplies[2].datagramBytes == 43 + 16);
    sessions::ConsoleAddress otherAddress = hostAddress;
    otherAddress[20] ^= std::byte{1};
    third.SendProbe(otherAddress, hostEndpoint, 3, false);
    pair.Run(Milliseconds(300));
    Check("a probe that holds another console's address is dropped", third.qualityReplies.size() == 3 && host.quality.GetDroppedCount() == 5);
    third.SendProbePacket(hostAddress, hostEndpoint, 4, 0);
    pair.Run(Milliseconds(2300));
    third.SendProbePacket(hostAddress, hostEndpoint, 4, 1);
    pair.Run(Milliseconds(300));
    Check("a second packet more than two seconds after its first is dropped", third.qualityReplies.size() == 3 && host.quality.GetDroppedCount() == 6);

    // Without data the second reply of a pair says so.
    Check("the listener's data is taken away", host.quality.Listen(SESSION, {}, 0, sessions::LISTEN_SET_DATA), sessions::Result::SUCCESS);
    third.SendProbe(hostAddress, hostEndpoint, 5, false);
    pair.Run(Milliseconds(300));
    Check("a listener without data marks the second reply", third.qualityReplies.size() == 5 && third.qualityReplies[4].flags == 9);

    // Pacing: at 4 000 bits per second a pair of replies costs 388 ms, and a send may run 200 ms ahead of the clock.
    Check("the rate is set to its lowest", host.quality.Listen(SESSION, {}, 1, sessions::LISTEN_SET_RATE), sessions::Result::SUCCESS);
    third.lookupId[0] = std::byte{0x01};
    third.SendProbe(hostAddress, hostEndpoint, 0, false);
    third.lookupId[0] = std::byte{0x02};
    third.SendProbe(hostAddress, hostEndpoint, 0, false);
    third.lookupId[0] = std::byte{0x03};
    third.SendProbe(hostAddress, hostEndpoint, 0, false);
    size_t before = third.qualityReplies.size();
    std::string counts;
    for (int frame = 0; frame < 10; frame++) {
        pair.Run(Milliseconds(100));
        counts += std::to_string(third.qualityReplies.size() - before) + " ";
    }
    Check("three pairs that arrive together are answered 388 ms apart, each as soon as it lies within 200 ms", counts, "0 2 2 4 4 4 4 6 6 6 ");

    // Eight slots: a ninth lookup's probe finds none free while the eight wait for their second packets.
    Check("the rate is set high", host.quality.Listen(SESSION, {}, 100000000, sessions::LISTEN_SET_RATE), sessions::Result::SUCCESS);
    uint32_t dropped = host.quality.GetDroppedCount();
    for (uint8_t number = 0; number < 9; number++) {
        third.lookupId[1] = static_cast<std::byte>(0x40 + number);
        third.SendProbePacket(hostAddress, hostEndpoint, 0, 0);
    }
    pair.Run(Milliseconds(300));
    Check("a ninth first packet finds no slot", host.quality.GetDroppedCount(), dropped + 1);
    pair.Run(Milliseconds(2000));
    third.SendProbe(hostAddress, hostEndpoint, 0, false);
    before = third.qualityReplies.size();
    pair.Run(Milliseconds(300));
    Check("after two seconds the slots are free again", third.qualityReplies.size(), before + 2);
}

// --- Sockets

// The Internet checksum's sum (RFC 1071) over bytes, computed here apart from the SDK's: 16-bit words in network
// order, carries folded in. A block whose checksum field is right sums to 0xFFFF.
uint16_t SumWords(std::span<const std::byte> bytes, uint32_t sum = 0)
{
    for (size_t position = 0; position < bytes.size(); position++)
        sum += std::to_integer<uint32_t>(bytes[position]) << (position % 2 == 0 ? 8 : 0);
    while ((sum >> 16) != 0)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<uint16_t>(sum);
}

void AppendWord(Bytes *bytes, uint16_t value)
{
    bytes->push_back(static_cast<std::byte>(value >> 8));
    bytes->push_back(static_cast<std::byte>(value & 0xFF));
}

void AppendLong(Bytes *bytes, uint32_t value)
{
    AppendWord(bytes, static_cast<uint16_t>(value >> 16));
    AppendWord(bytes, static_cast<uint16_t>(value & 0xFFFF));
}

// An IPv4 header as a stack sends one through the interface: from 0.0.0.1 to a secure address.
Bytes MakeHeader(uint8_t protocol, size_t payloadBytes, const sessions::SecureAddress &to, uint16_t fragmentField = 0)
{
    Bytes header = {std::byte{0x45}, std::byte{0}};
    AppendWord(&header, static_cast<uint16_t>(20 + payloadBytes));
    AppendWord(&header, 0x1234);
    AppendWord(&header, fragmentField);
    header.push_back(std::byte{255});
    header.push_back(static_cast<std::byte>(protocol));
    AppendWord(&header, 0);
    header.insert(header.end(), {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}});
    header.insert(header.end(), to.begin(), to.end());
    uint16_t checksum = static_cast<uint16_t>(~SumWords(header));
    header[10] = static_cast<std::byte>(checksum >> 8);
    header[11] = static_cast<std::byte>(checksum & 0xFF);
    return header;
}

// A UDP datagram in its IP packet, as a stack sends one.
Bytes MakeDatagramPacket(const sessions::SecureAddress &to, uint16_t sourcePort, uint16_t destinationPort, std::span<const std::byte> data)
{
    Bytes packet = MakeHeader(17, 8 + data.size(), to);
    AppendWord(&packet, sourcePort);
    AppendWord(&packet, destinationPort);
    AppendWord(&packet, static_cast<uint16_t>(8 + data.size()));
    AppendWord(&packet, 0xBEEF);
    packet.insert(packet.end(), data.begin(), data.end());
    return packet;
}

struct SegmentFields {
    uint16_t sourcePort = 0;
    uint16_t destinationPort = 0;
    uint32_t sequenceNumber = 0;
    uint32_t acknowledgementNumber = 0;
    uint8_t flags = 0;
    uint16_t window = 0;
    Bytes options;
    Bytes data;
};

// A TCP segment in its IP packet, as a stack sends one: a checksum and an urgent pointer the association drops.
Bytes MakeSegmentPacket(const sessions::SecureAddress &to, const SegmentFields &fields)
{
    Bytes packet = MakeHeader(6, 20 + fields.options.size() + fields.data.size(), to);
    AppendWord(&packet, fields.sourcePort);
    AppendWord(&packet, fields.destinationPort);
    AppendLong(&packet, fields.sequenceNumber);
    AppendLong(&packet, fields.acknowledgementNumber);
    packet.push_back(static_cast<std::byte>((5 + fields.options.size() / 4) << 4));
    packet.push_back(static_cast<std::byte>(fields.flags));
    AppendWord(&packet, fields.window);
    AppendWord(&packet, 0xCAFE);
    AppendWord(&packet, 0x0001);
    packet.insert(packet.end(), fields.options.begin(), fields.options.end());
    packet.insert(packet.end(), fields.data.begin(), fields.data.end());
    return packet;
}

// An IP packet the interface handed a stack, read here apart from the SDK's reader.
struct StackPacket {
    bool wellFormed = false;
    bool headerChecksumRight = false;
    bool segmentChecksumRight = false;  // TCP
    uint16_t datagramChecksum = 0;      // UDP: as it stands in the header
    sessions::SecureAddress source{};
    sessions::SecureAddress destination{};
    uint8_t protocol = 0;
    SegmentFields fields;  // a datagram's ports and data; a segment's options are the start of its data
    uint8_t dataOffset = 0;
    uint16_t urgentPointer = 0;
};

uint16_t WordAt(const Bytes &bytes, size_t position)
{
    return static_cast<uint16_t>((std::to_integer<uint16_t>(bytes[position]) << 8) | std::to_integer<uint16_t>(bytes[position + 1]));
}

StackPacket ReadStackPacket(const Bytes &packet)
{
    StackPacket read;
    if (packet.size() < 28 || packet[0] != std::byte{0x45} || WordAt(packet, 2) != packet.size() || WordAt(packet, 6) != 0)
        return read;
    read.headerChecksumRight = SumWords(std::span(packet).first(20)) == 0xFFFF;
    std::copy_n(packet.begin() + 12, 4, read.source.begin());
    std::copy_n(packet.begin() + 16, 4, read.destination.begin());
    read.protocol = std::to_integer<uint8_t>(packet[9]);
    read.fields.sourcePort = WordAt(packet, 20);
    read.fields.destinationPort = WordAt(packet, 22);
    if (read.protocol == 17) {
        read.wellFormed = WordAt(packet, 24) == packet.size() - 20;
        read.datagramChecksum = WordAt(packet, 26);
        read.fields.data.assign(packet.begin() + 28, packet.end());
        return read;
    }
    if (read.protocol != 6 || packet.size() < 40)
        return read;
    read.wellFormed = true;
    read.fields.sequenceNumber = (static_cast<uint32_t>(WordAt(packet, 24)) << 16) | WordAt(packet, 26);
    read.fields.acknowledgementNumber = (static_cast<uint32_t>(WordAt(packet, 28)) << 16) | WordAt(packet, 30);
    read.dataOffset = std::to_integer<uint8_t>(packet[32]);
    read.fields.flags = std::to_integer<uint8_t>(packet[33]);
    read.fields.window = WordAt(packet, 34);
    read.urgentPointer = WordAt(packet, 38);
    read.fields.data.assign(packet.begin() + 40, packet.end());
    // The pseudo header: the two addresses, the protocol and the segment's length.
    uint32_t pseudo = SumWords(std::span(packet).subspan(12, 8)) + 6 + static_cast<uint32_t>(packet.size() - 20);
    read.segmentChecksumRight = SumWords(std::span(packet).subspan(20), pseudo) == 0xFFFF;
    return read;
}

const sessions::SecureAddress SOME_CONSOLE = {std::byte{0}, std::byte{0x12}, std::byte{0x34}, std::byte{5}};
const Bytes SEGMENT_SIZE_OPTION = {std::byte{2}, std::byte{4}, std::byte{0x05}, std::byte{0x18}};
constexpr uint8_t FLAG_SYN = 0x02;
constexpr uint8_t FLAG_RESET = 0x04;
constexpr uint8_t FLAG_PUSH = 0x08;
constexpr uint8_t FLAG_ACK = 0x10;

// An IP packet of a socket and the packet of an association it becomes, each way, and what neither way carries.
void TestSocketPackets()
{
    // Out: a datagram.
    sessions::SocketPacket read;
    Bytes datagram = MakeDatagramPacket(SOME_CONSOLE, 3000, 3001, ToBytes("hello"));
    Check("a datagram's IP packet is read", sessions::ReadSocketPacket(datagram, &read), sessions::Result::SUCCESS);
    Check("its destination is the secure address", read.destination == SOME_CONSOLE);
    Check("it becomes a UDP packet with its ports and its data", read.content.transport == gateway::Transport::UDP && read.content.sourcePort == 3000 &&
                                                                    read.content.destinationPort == 3001 && Text(read.content.data) == "hello" &&
                                                                    read.content.voice.empty());
    Bytes padded = datagram;
    padded.insert(padded.end(), 6, std::byte{0xEE});
    Check("bytes after the IP packet's length are left out", sessions::ReadSocketPacket(padded, &read) == sessions::Result::SUCCESS &&
                                                                 Text(read.content.data) == "hello");
    Bytes full(gateway::MAXIMUM_DATA_BYTES, std::byte{0x41});
    Check("a datagram of 1304 bytes is carried", sessions::ReadSocketPacket(MakeDatagramPacket(SOME_CONSOLE, 1000, 1000, full), &read),
          sessions::Result::SUCCESS);
    full.push_back(std::byte{0x42});
    Check("one of 1305 is too long", sessions::ReadSocketPacket(MakeDatagramPacket(SOME_CONSOLE, 1000, 1000, full), &read),
          sessions::Result::MESSAGE_TOO_LONG);
    Check("an empty datagram is carried", sessions::ReadSocketPacket(MakeDatagramPacket(SOME_CONSOLE, 1000, 1000, {}), &read) ==
                                              sessions::Result::SUCCESS && read.content.data.empty());

    // Out: what is refused.
    Bytes fragment = datagram;
    fragment[6] = std::byte{0x20};
    Check("a first fragment is too long by what it is", sessions::ReadSocketPacket(fragment, &read), sessions::Result::MESSAGE_TOO_LONG);
    fragment[6] = std::byte{0x00};
    fragment[7] = std::byte{0xA5};
    Check("and so is a later one", sessions::ReadSocketPacket(fragment, &read), sessions::Result::MESSAGE_TOO_LONG);
    Bytes changed = datagram;
    changed[0] = std::byte{0x65};
    Check("a packet that is not IPv4 is refused", sessions::ReadSocketPacket(changed, &read), sessions::Result::INVALID_ARGUMENT);
    changed[0] = std::byte{0x46};
    Check("one with IP options", sessions::ReadSocketPacket(changed, &read), sessions::Result::INVALID_ARGUMENT);
    changed = datagram;
    changed[9] = std::byte{1};
    Check("one that is neither UDP nor TCP", sessions::ReadSocketPacket(changed, &read), sessions::Result::INVALID_ARGUMENT);
    Check("one cut inside its IP header", sessions::ReadSocketPacket(std::span(datagram).first(19), &read), sessions::Result::INVALID_ARGUMENT);
    Check("one shorter than its IP header says", sessions::ReadSocketPacket(std::span(datagram).first(datagram.size() - 1), &read),
          sessions::Result::INVALID_ARGUMENT);
    Check("one cut inside its UDP header", sessions::ReadSocketPacket(MakeHeader(17, 7, SOME_CONSOLE), &read), sessions::Result::INVALID_ARGUMENT);
    changed = datagram;
    changed[25] = std::byte{14};
    Check("a datagram longer than its IP packet", sessions::ReadSocketPacket(changed, &read), sessions::Result::INVALID_ARGUMENT);
    changed[25] = std::byte{7};
    Check("and one shorter than its own header", sessions::ReadSocketPacket(changed, &read), sessions::Result::INVALID_ARGUMENT);

    // Out: segments.
    SegmentFields open;
    open.sourcePort = 2000;
    open.destinationPort = 3000;
    open.sequenceNumber = 0x11223344;
    open.flags = FLAG_SYN;
    open.window = 0xFBB8;
    open.options = SEGMENT_SIZE_OPTION;
    Bytes segment = MakeSegmentPacket(SOME_CONSOLE, open);
    Check("a segment that opens a connection is read", sessions::ReadSocketPacket(segment, &read), sessions::Result::SUCCESS);
    const gateway::TCPFields &tcp = read.content.tcp;
    Check("as a TCP packet with its ports, numbers, flags and window", read.content.transport == gateway::Transport::TCP && read.content.sourcePort == 2000 &&
                                                                       read.content.destinationPort == 3000 && tcp.sequenceNumber == 0x11223344 &&
                                                                       tcp.acknowledgementNumber == 0 && tcp.flags == FLAG_SYN && tcp.window == 0xFBB8);
    Check("its data offset counts the option, which is the packet's data", tcp.dataOffset == 0x60 && Dump(read.content.data) == "02040518");
    SegmentFields body;
    body.sourcePort = 2000;
    body.destinationPort = 3000;
    body.sequenceNumber = 0x11223345;
    body.acknowledgementNumber = 0x55667788;
    body.flags = FLAG_ACK | FLAG_PUSH;
    body.window = 0x4000;
    body.data.assign(gateway::MAXIMUM_DATA_BYTES, std::byte{0x61});
    Check("a segment of 1304 bytes is carried", sessions::ReadSocketPacket(MakeSegmentPacket(SOME_CONSOLE, body), &read) == sessions::Result::SUCCESS &&
                                                     read.content.tcp.dataOffset == 0x50 && read.content.data.size() == gateway::MAXIMUM_DATA_BYTES);
    body.options = SEGMENT_SIZE_OPTION;
    Check("with an option on top it is too long", sessions::ReadSocketPacket(MakeSegmentPacket(SOME_CONSOLE, body), &read),
          sessions::Result::MESSAGE_TOO_LONG);
    segment[32] = std::byte{0x40};
    Check("a data offset inside the header is refused", sessions::ReadSocketPacket(segment, &read), sessions::Result::INVALID_ARGUMENT);
    segment[32] = std::byte{0x70};
    Check("and one past the segment's end", sessions::ReadSocketPacket(segment, &read), sessions::Result::INVALID_ARGUMENT);
    Check("a segment cut inside its header", sessions::ReadSocketPacket(MakeHeader(6, 19, SOME_CONSOLE), &read), sessions::Result::INVALID_ARGUMENT);

    // In: a datagram.
    std::array<std::byte, sessions::MAXIMUM_IP_PACKET_BYTES> buffer{};
    size_t size = 0;
    Bytes hello = ToBytes("hello");
    Check("a UDP packet of an association becomes an IP packet",
          sessions::BuildSocketPacket(SOME_CONSOLE, MakePacket(hello, 3001, 3000), 7, buffer, &size) && size == 20 + 8 + 5);
    StackPacket built = ReadStackPacket(Bytes(buffer.begin(), buffer.begin() + size));
    Check("well formed, its header checksum right", built.wellFormed && built.headerChecksumRight);
    Check("from the association's secure address to the interface's own", built.source == SOME_CONSOLE && Dump(built.destination) == "00000001");
    Check("a datagram with its ports and data, and no checksum", built.protocol == 17 && built.fields.sourcePort == 3001 &&
                                                                    built.fields.destinationPort == 3000 && Text(built.fields.data) == "hello" &&
                                                                    built.datagramChecksum == 0);

    // In: a segment.
    gateway::PacketContent answer;
    Bytes optionAndData = SEGMENT_SIZE_OPTION;
    optionAndData.push_back(std::byte{0x7A});
    answer.transport = gateway::Transport::TCP;
    answer.sourcePort = 3000;
    answer.destinationPort = 2000;
    answer.tcp.sequenceNumber = 0x55667788;
    answer.tcp.acknowledgementNumber = 0x11223345;
    answer.tcp.dataOffset = 0x60;
    answer.tcp.flags = FLAG_SYN | FLAG_ACK;
    answer.tcp.window = 0xFBB8;
    answer.data = optionAndData;
    Check("a TCP packet of an association becomes an IP packet", sessions::BuildSocketPacket(SOME_CONSOLE, answer, 8, buffer, &size) && size == 20 + 20 + 5);
    built = ReadStackPacket(Bytes(buffer.begin(), buffer.begin() + size));
    Check("well formed, both checksums right", built.wellFormed && built.headerChecksumRight && built.segmentChecksumRight);
    Check("a segment with its ports, numbers, flags and window", built.protocol == 6 && built.fields.sourcePort == 3000 &&
                                                                    built.fields.destinationPort == 2000 && built.fields.sequenceNumber == 0x55667788 &&
                                                                    built.fields.acknowledgementNumber == 0x11223345 &&
                                                                    built.fields.flags == (FLAG_SYN | FLAG_ACK) && built.fields.window == 0xFBB8);
    Check("its option behind the header as the data offset says, then the data, and no urgent pointer",
          built.dataOffset == 0x60 && Dump(built.fields.data) == "020405187a" && built.urgentPointer == 0);
    Check("the packet reads back as the content it was built from",
          sessions::ReadSocketPacket(std::span(buffer).first(size), &read) == sessions::Result::SUCCESS && read.content.tcp.sequenceNumber == 0x55667788 &&
              read.content.tcp.dataOffset == 0x60 && Dump(read.content.data) == "020405187a");

    // In: what is not built.
    gateway::PacketContent refused = MakePacket(hello);
    refused.transport = gateway::Transport::VDP;
    Check("a packet of the voice transport is not built", !sessions::BuildSocketPacket(SOME_CONSOLE, refused, 9, buffer, &size));
    refused.transport = gateway::Transport::INTERNAL;
    Check("nor a message between the stacks", !sessions::BuildSocketPacket(SOME_CONSOLE, refused, 9, buffer, &size));
    refused = answer;
    refused.data = std::span(optionAndData).first(2);
    Check("nor a segment whose data offset lies past its data", !sessions::BuildSocketPacket(SOME_CONSOLE, refused, 9, buffer, &size));
    refused.tcp.dataOffset = 0x40;
    Check("or inside its header", !sessions::BuildSocketPacket(SOME_CONSOLE, refused, 9, buffer, &size));
    Check("nor a packet the output is too short for", !sessions::BuildSocketPacket(SOME_CONSOLE, MakePacket(hello), 9, std::span(buffer).first(32), &size));
    Check("the interface's largest packet is a full segment behind its two headers", sessions::MAXIMUM_IP_PACKET_BYTES, 1344);
}

// Two consoles with a socket interface each, both registered and the guest holding the host's secure address. A test
// keeps one on the heap: the consoles are large, and the tests' frames add up where the compiler puts them into one.
struct SocketPair {
    SocketPair()
    {
        pair.host.UseSockets();
        pair.guest.UseSockets();
        joined = pair.Join(&hostHandle);
    }

    // The secure address the host knows the guest by: the source of the last packet its stack got.
    [[nodiscard]] sessions::SecureAddress GetGuestHandle() const
    {
        return pair.host.stack.packets.empty() ? sessions::SecureAddress{} : ReadStackPacket(pair.host.stack.packets.back()).source;
    }

    Pair pair;
    sessions::SecureAddress hostHandle{};
    bool joined = false;
};

std::string ListStackData(const std::vector<Bytes> &packets)
{
    std::string list;
    for (const Bytes &packet : packets)
        list += Text(ReadStackPacket(packet).fields.data) + " ";
    return list;
}

// Datagrams between two consoles' sockets: the first one starts the exchange and waits for it with what follows, and
// each arrives as an IP packet from the sender's secure address.
void TestSocketDatagrams()
{
    auto owned = std::make_unique<SocketPair>();
    SocketPair &sockets = *owned;
    Party &host = sockets.pair.host;
    Party &guest = sockets.pair.guest;
    Check("the guest has the host's secure address", sockets.joined);
    Check("a datagram to the host's secure address is taken", guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 1000, 1000, ToBytes("hello"))),
          sessions::Result::SUCCESS);
    Check("and starts the key exchange", guest.peers.GetConnectStatus(sockets.hostHandle) == sessions::ConnectStatus::PENDING &&
                                             guest.peers.GetSentExchangeCount() == 1);
    Check("a second one waits with it", guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 1000, 1000, ToBytes("again"))),
          sessions::Result::SUCCESS);
    Check("nothing reached the host's stack yet", host.stack.packets.empty());
    sockets.pair.Run(Milliseconds(500));
    Check("the guest is connected", guest.peers.GetConnectStatus(sockets.hostHandle), sessions::ConnectStatus::CONNECTED);
    Check("both datagrams reached the host's stack in their order", ListStackData(host.stack.packets), "hello again ");
    StackPacket first = ReadStackPacket(host.stack.packets[0]);
    Check("as IP packets with a right header checksum", first.wellFormed && first.headerChecksumRight);
    Check("each a datagram with its ports", first.protocol == 17 && first.fields.sourcePort == 1000 && first.fields.destinationPort == 1000);
    Check("addressed to the interface's own address", Dump(first.destination), "00000001");
    sessions::SecureAddress guestHandle = first.source;
    Check("from a secure address the host is connected to", guestHandle[0] == std::byte{0} &&
                                                                host.peers.GetConnectStatus(guestHandle) == sessions::ConnectStatus::CONNECTED);
    sessions::ConsoleAddress console{};
    sessions::SessionId session{};
    Check("which is the guest's in the session", host.peers.GetPeerAddress(guestHandle, &console, &session) == sessions::Result::SUCCESS &&
                                                     console == guest.peers.GetOwnAddress() && session == SESSION);
    Check("on the wire: the exchange's message, then 4 + 8 + 12 bytes for each datagram between ports 1000",
          guest.sentSizes == std::vector<size_t>{156, 24, 24});

    Check("the host's socket answers that address", host.sockets->SendPacket(MakeDatagramPacket(guestHandle, 3000, 3001, ToBytes("welcome"))),
          sessions::Result::SUCCESS);
    sockets.pair.Run(Milliseconds(200));
    Check("and the guest's stack gets it", ListStackData(guest.stack.packets), "welcome ");
    StackPacket answer = ReadStackPacket(guest.stack.packets[0]);
    Check("from the host's secure address, with its ports", answer.source == sockets.hostHandle && answer.fields.sourcePort == 3000 &&
                                                                answer.fields.destinationPort == 3001);
    Check("on the wire 4 + 8 + 3 + 12 bytes: one of its four port bytes travels as the padding of its seven bytes", host.sentSizes.back(), 27);
    Check("the interfaces count what they carried", guest.sockets->GetSentPacketCount() == 2 && host.sockets->GetDeliveredPacketCount() == 2 &&
                                                        host.sockets->GetSentPacketCount() == 1 && guest.sockets->GetDeliveredPacketCount() == 1);

    // What the interface does not hand on.
    Check("a secure address that names no association has no route",
          guest.sockets->SendPacket(MakeDatagramPacket(SOME_CONSOLE, 1000, 1000, ToBytes("lost"))), sessions::Result::HOST_UNREACHABLE);
    Check("which is 10065", static_cast<uint32_t>(sessions::Result::HOST_UNREACHABLE), 10065);
    Check("the refused packet is counted", guest.sockets->GetRefusedPacketCount(), 1);
    Bytes voiceData = ToBytes("data");
    Bytes voiceBytes = ToBytes("voice");
    gateway::PacketContent voice = MakePacket(voiceData, 1000, 1000);
    voice.transport = gateway::Transport::VDP;
    voice.voice = voiceBytes;
    Check("a packet with voice goes out on the association", host.peers.Send(guestHandle, voice), sessions::Result::SUCCESS);
    sockets.pair.Run(Milliseconds(200));
    Check("and the guest's interface drops it: the stack has no socket for it", guest.sockets->GetDroppedPacketCount() == 1 &&
                                                                                 guest.stack.packets.size() == 1);
}

// --- The bandwidth limit

// The limit by itself: the rate and the burst a sign-in's word sets, what a packet costs, the allowance that comes
// back with the time and never beyond the burst, and a dropped packet that costs nothing.
void TestBandwidthLimit()
{
    Check("the rate is the word with its low byte cleared", sessions::GetBandwidthRate(0x0001F405), 0x0001F400);
    Check("a word whose upper three bytes are 0 sets no limit", sessions::GetBandwidthRate(0x000000FF), 0);
    Check("a rate below 4 000 is 4 000", sessions::GetBandwidthRate(0x00000F00) == 4000 && sessions::GetBandwidthRate(0x00000100) == 4000);
    Check("a rate above 100 000 000 is 100 000 000", sessions::GetBandwidthRate(0xFFFFFF00) == 100'000'000 &&
                                                         sessions::GetBandwidthRate(0x05F5E100) == 100'000'000);
    Check("the burst is the low byte in seconds", sessions::GetBandwidthBurst(0x0001F405) == 5000 && sessions::GetBandwidthBurst(0x000100FF) == 255000);
    Check("and one second at least", sessions::GetBandwidthBurst(0x0001F400), 1000);

    // 64 000 bits a second with a burst of two seconds: a packet of 1374 bytes costs (1374 + 26) x 8000 / 64 000 + 1
    // = 176 ms of line time.
    sessions::BandwidthLimit limit;
    Check("without a limit every packet leaves", limit.TakePacket(1500, 0) && limit.GetRate() == 0);
    limit.Set(0x0000FA02, 1000);
    Check("the limit's rate", limit.GetRate(), 64000);
    int taken = 0;
    while (taken < 100 && limit.TakePacket(1374, 1000))
        taken++;
    Check("a full burst is there when the limit is set: eleven packets of 176 ms fit two seconds", taken, 11);
    Check("the twelfth is dropped", !limit.TakePacket(1374, 1000));
    // 1936 ms are taken. A packet of 174 bytes costs 26 ms.
    Check("a dropped packet took nothing: two short ones still fit", limit.TakePacket(174, 1000) && limit.TakePacket(174, 1000));
    Check("a third would reach 2014 ms and is dropped", !limit.TakePacket(174, 1000));
    Check("176 ms later one more long packet fits", limit.TakePacket(1374, 1176));
    Check("and no second one", !limit.TakePacket(1374, 1176));
    Check("a short one fits once its 26 ms have come back", !limit.TakePacket(174, 1190) && limit.TakePacket(174, 1191));
    taken = 0;
    while (taken < 100 && limit.TakePacket(1374, 500000))
        taken++;
    Check("a line that stood idle saves no more than the burst", taken, 11);

    // 32 000 bits a second with a burst of one second: a packet of L bytes costs (L + 26) / 4 + 1 ms.
    limit.Set(0x00007D01, 0);
    Check("a packet whose cost equals the burst is dropped on an idle line", !limit.TakePacket(3970, 0));
    Check("one a millisecond cheaper leaves", limit.TakePacket(3969, 0));
    Check("and nothing after it: a packet of one byte costs 7 ms", !limit.TakePacket(1, 0));
    Check("until that much time has passed", !limit.TakePacket(1, 6) && limit.TakePacket(1, 7));

    // The tick wraps at 32 bits.
    limit.Set(0x0000FA02, 0xFFFFFF00);
    taken = 0;
    while (taken < 100 && limit.TakePacket(1374, 0xFFFFFFF0))
        taken++;
    Check("a burst across the tick's wrap", taken == 11 && !limit.TakePacket(1374, 0xFFFFFFF0));
    Check("the allowance comes back after the wrap", limit.TakePacket(1374, 0x000000A0) && !limit.TakePacket(1374, 0x000000A0));
    limit.Set(0x0000FA02, 0x000000A0);
    Check("a limit that is set again starts with its whole burst", limit.TakePacket(1374, 0x000000A0));
    limit.Set(0x00000002, 0x000000A0);
    Check("a word without a rate lifts the limit", limit.GetRate() == 0 && limit.TakePacket(1500, 0x000000A0));
}

// The sequence numbers' low halves of the protected packets among datagrams, which end with it and a tag of ten bytes.
std::vector<uint16_t> ListSequenceNumbers(const std::vector<simulated::Datagram> &datagrams, size_t first, const Endpoint &to, size_t size)
{
    std::vector<uint16_t> numbers;
    for (size_t index = first; index < datagrams.size(); index++) {
        const Bytes &bytes = datagrams[index].bytes;
        if (datagrams[index].remote == to && bytes.size() == size)
            numbers.push_back(static_cast<uint16_t>(static_cast<uint16_t>(bytes[size - 12]) | static_cast<uint16_t>(bytes[size - 11]) << 8));
    }
    return numbers;
}

// How many packets in a row, each an IP datagram of ipBytes, leave an idle line under a rate and a burst: each costs
// its bytes and 26 more as line time and a millisecond, and leaves while the line is then busy for less than the burst.
int CountBurstPackets(uint32_t rate, uint32_t burstMilliseconds, size_t ipBytes)
{
    uint32_t cost = static_cast<uint32_t>(ipBytes + 26) * 8000 / rate + 1;
    int count = 0;
    for (uint32_t busy = cost; busy < burstMilliseconds; busy += cost)
        count++;
    return count;
}

// The limit on a title's packets between consoles: one allowance for every association and both kinds of socket,
// packets with voice and the stacks' own messages outside it, a dropped packet whose send succeeds and whose sequence
// number is spent, and a new allowance with a new sign-in.
void TestLimitedPackets()
{
    // 64 000 bits a second, a burst of two seconds.
    constexpr uint32_t RATE = 64000;
    constexpr uint32_t BURST = 2000;
    auto owned = std::make_unique<Pair>(0x0000FA02);
    Pair &pair = *owned;
    pair.AddThird();
    Party &host = pair.host;
    Party &guest = pair.guest;
    World &world = guest.console.world;
    sessions::SecureAddress hostHandle{};
    sessions::SecureAddress thirdHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    Check("the guest's limit is the one its sign-in set", guest.peers.GetBandwidthRate() == RATE && host.peers.GetBandwidthRate() == 0);
    Check("a first packet starts the exchange", guest.peers.Send(hostHandle, MakePacket(ToBytes("first"), 2000, 2000)), sessions::Result::SUCCESS);
    Check("a second console gets a secure address", guest.peers.TranslateAddress(pair.third->address, SESSION, &thirdHandle),
          sessions::Result::SUCCESS);
    Check("the connection to it starts", guest.peers.Connect(thirdHandle), sessions::Result::SUCCESS);
    pair.Run(Milliseconds(1000));
    Check("the guest is connected to both", guest.peers.GetConnectStatus(hostHandle) == sessions::ConnectStatus::CONNECTED &&
                                                guest.peers.GetConnectStatus(thirdHandle) == sessions::ConnectStatus::CONNECTED);
    Check("the limit dropped nothing of the exchanges", guest.peers.GetLimitedPacketCount(), 0);
    pair.Run(Milliseconds(5000));

    // Twenty datagrams of 1000 bytes in one frame, on an idle line.
    Bytes data(1000, std::byte{0x55});
    host.recorder.packets.clear();
    size_t firstDatagram = world.network.history.size();
    int taken = 0;
    for (int index = 0; index < 20; index++)
        taken += guest.peers.Send(hostHandle, MakePacket(data, 2000, 2000)) == sessions::Result::SUCCESS ? 1 : 0;
    Check("every send of a burst of twenty datagrams succeeds", taken, 20);
    size_t wireBytes = world.network.history.back().bytes.size();
    int allowed = CountBurstPackets(RATE, BURST, wireBytes + 28);
    Check("a datagram of 1000 bytes is 1020 on the wire: 4 + 1000 + 4 bytes of ports + 12", wireBytes, 1020);
    Check("as an IP datagram of 1048 bytes it costs 135 ms: fourteen fit the burst", allowed, 14);
    pair.Run(Milliseconds(200));
    Check("as many reach the host as the burst allows", host.recorder.packets.size(), static_cast<size_t>(allowed));
    Check("and the others are counted as dropped", guest.peers.GetLimitedPacketCount(), static_cast<uint32_t>(20 - allowed));
    std::vector<uint16_t> numbers = ListSequenceNumbers(world.network.history, firstDatagram, host.GetPublicEndpoint(), wireBytes);
    Check("the packets that left have consecutive sequence numbers", numbers.size() == static_cast<size_t>(allowed) &&
                                                                         numbers.back() - numbers.front() == allowed - 1);

    // With the allowance used up, packets with voice still leave.
    uint32_t droppedBefore = guest.peers.GetLimitedPacketCount();
    host.recorder.packets.clear();
    Bytes voiceBytes(200, std::byte{0x66});
    gateway::PacketContent voice = MakePacket(data, 2000, 2000);
    voice.transport = gateway::Transport::VDP;
    voice.voice = voiceBytes;
    for (int index = 0; index < 6; index++)
        static_cast<void>(guest.peers.Send(hostHandle, voice));
    pair.Run(Milliseconds(200));
    Check("packets of a voice socket are outside the limit", host.recorder.packets.size(), 6);
    Check("and none of them is counted as dropped", guest.peers.GetLimitedPacketCount(), droppedBefore);

    // The allowance is the stack's: ten datagrams to one console and ten to another draw on the same one.
    pair.Run(Milliseconds(5000));
    host.recorder.packets.clear();
    size_t thirdReceived = pair.third->received.size();
    for (int index = 0; index < 10; index++)
        static_cast<void>(guest.peers.Send(hostHandle, MakePacket(data, 2000, 2000)));
    for (int index = 0; index < 10; index++)
        static_cast<void>(guest.peers.Send(thirdHandle, MakePacket(data, 2000, 2000)));
    pair.Run(Milliseconds(200));
    Check("the first console gets its ten", host.recorder.packets.size(), 10);
    Check("the second what the burst has left", pair.third->received.size() - thirdReceived, static_cast<size_t>(allowed - 10));
    Check("and the rest is dropped", guest.peers.GetLimitedPacketCount() - droppedBefore, static_cast<uint32_t>(20 - allowed));

    // A stream's segments are counted like datagrams.
    pair.Run(Milliseconds(5000));
    host.recorder.packets.clear();
    droppedBefore = guest.peers.GetLimitedPacketCount();
    gateway::PacketContent segment = MakePacket(data, 2000, 2000);
    segment.transport = gateway::Transport::TCP;
    segment.tcp.dataOffset = 0x50;
    int segments = 0;
    for (int index = 0; index < 20; index++)
        segments += guest.peers.Send(hostHandle, segment) == sessions::Result::SUCCESS ? 1 : 0;
    int allowedSegments = CountBurstPackets(RATE, BURST, world.network.history.back().bytes.size() + 28);
    pair.Run(Milliseconds(200));
    Check("every send of twenty segments succeeds", segments, 20);
    Check("as many segments reach the host as the burst allows", host.recorder.packets.size(), static_cast<size_t>(allowedSegments));
    Check("and the others are dropped", guest.peers.GetLimitedPacketCount() - droppedBefore, static_cast<uint32_t>(20 - allowedSegments));

    // After the dropped runs the next packet carries a sequence number beyond every dropped one: on this association
    // the rest of the first burst, six packets with voice, ten datagrams and twenty segments took numbers since.
    pair.Run(Milliseconds(5000));
    firstDatagram = world.network.history.size();
    static_cast<void>(guest.peers.Send(hostHandle, MakePacket(data, 2000, 2000)));
    std::vector<uint16_t> later = ListSequenceNumbers(world.network.history, firstDatagram, host.GetPublicEndpoint(), wireBytes);
    Check("a dropped packet has spent its sequence number: the other console sees the gaps",
          later.size() == 1 && later[0] - numbers.back() == (20 - allowed) + 6 + 10 + 20 + 1);

    // A new sign-in sets the limit anew: the whole burst is there at once.
    host.recorder.packets.clear();
    for (int index = 0; index < 20; index++)
        static_cast<void>(guest.peers.Send(hostHandle, MakePacket(data, 2000, 2000)));
    pair.Run(Milliseconds(100));
    Check("the allowance is used up", host.recorder.packets.size() < 20);
    guest.logon.SignOut();
    world.RunService();
    guest.peers.Update(world.now);
    world.servers.bandwidth = 0x0001F402;
    logon::Request uncached = guest.console.MakeRequest();
    uncached.useTicketCache = false;
    Check("the guest signs in again", guest.logon.Start(uncached, world.now) == logon::Result::RUNNING);
    for (int frame = 0; frame < 600 && guest.logon.GetResult() == logon::Result::RUNNING; frame++)
        pair.Step();
    Check("and is signed in", guest.logon.GetResult() == logon::Result::ESTABLISHED);
    Check("with the limit its new sign-in set", guest.peers.GetBandwidthRate(), 128000);
    sessions::SecureAddress again{};
    Check("the host's secure address after the new sign-in", guest.peers.TranslateAddress(host.peers.GetOwnAddress(), SESSION, &again),
          sessions::Result::SUCCESS);
    static_cast<void>(guest.peers.Send(again, MakePacket(ToBytes("again"), 2000, 2000)));
    pair.Run(Milliseconds(1000));
    host.recorder.packets.clear();
    droppedBefore = guest.peers.GetLimitedPacketCount();
    for (int index = 0; index < 20; index++)
        static_cast<void>(guest.peers.Send(again, MakePacket(data, 2000, 2000)));
    pair.Run(Milliseconds(200));
    // At 128 000 bits a second a datagram costs 68 ms: the "again" datagram and twenty of these fit two seconds.
    Check("whose whole burst is there: twenty datagrams leave", host.recorder.packets.size() == 20 && guest.peers.GetLimitedPacketCount() == droppedBefore);
}

// A title's packets that wait for a key exchange are tested against the limit once, when the exchange is done and
// they leave, all at one reading of the clock; those of an exchange that fails are dropped without the test.
void TestLimitedWaitingPackets()
{
    constexpr uint32_t RATE = 64000;
    constexpr uint32_t BURST = 2000;
    auto owned = std::make_unique<Pair>(0x0000FA02);
    Pair &pair = *owned;
    pair.AddThird();
    pair.third->silent = true;
    Party &host = pair.host;
    Party &guest = pair.guest;
    World &world = guest.console.world;
    sessions::SecureAddress hostHandle{};
    sessions::SecureAddress thirdHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    Bytes data(1000, std::byte{0x55});
    size_t firstDatagram = world.network.history.size();
    int taken = 0;
    for (int index = 0; index < 16; index++)
        taken += guest.peers.Send(hostHandle, MakePacket(data, 2000, 2000)) == sessions::Result::SUCCESS ? 1 : 0;
    Check("sixteen datagrams wait for the key exchange", taken, 16);
    Check("none of them is tested while it waits", guest.peers.GetLimitedPacketCount(), 0);
    pair.Run(Milliseconds(1000));
    Check("the exchange is done", guest.peers.GetConnectStatus(hostHandle) == sessions::ConnectStatus::CONNECTED);
    int allowed = CountBurstPackets(RATE, BURST, 1020 + 28);
    Check("as many of them reach the host as one burst allows", host.recorder.packets.size(), static_cast<size_t>(allowed));
    Check("and the others are dropped as they leave", guest.peers.GetLimitedPacketCount(), static_cast<uint32_t>(16 - allowed));
    std::vector<uint16_t> numbers = ListSequenceNumbers(world.network.history, firstDatagram, host.GetPublicEndpoint(), 1020);
    Check("the ones that left are the first of the queue, in order", numbers.size() == static_cast<size_t>(allowed) &&
                                                                         numbers.back() - numbers.front() == allowed - 1);

    // A console that never answers: its waiting packets go with the exchange, untested.
    pair.Run(Milliseconds(5000));
    uint32_t droppedBefore = guest.peers.GetLimitedPacketCount();
    Check("a silent console gets a secure address", guest.peers.TranslateAddress(pair.third->address, SESSION, &thirdHandle),
          sessions::Result::SUCCESS);
    taken = 0;
    for (int index = 0; index < 16; index++)
        taken += guest.peers.Send(thirdHandle, MakePacket(data, 2000, 2000)) == sessions::Result::SUCCESS ? 1 : 0;
    Check("sixteen datagrams wait for its key exchange", taken, 16);
    pair.Run(Milliseconds(11000));
    Check("the exchange failed", guest.peers.GetConnectStatus(thirdHandle) == sessions::ConnectStatus::LOST);
    Check("its packets were dropped without the test", guest.peers.GetLimitedPacketCount(), droppedBefore);
    host.recorder.packets.clear();
    for (int index = 0; index < allowed; index++)
        static_cast<void>(guest.peers.Send(hostHandle, MakePacket(data, 2000, 2000)));
    pair.Run(Milliseconds(200));
    Check("and took nothing of the allowance: a whole burst leaves",
          host.recorder.packets.size() == static_cast<size_t>(allowed) && guest.peers.GetLimitedPacketCount() == droppedBefore);
}

// What a stack's sockets may leave waiting for an exchange: each socket (a transport and a source port) up to a send
// buffer's bytes, all of them up to the pool's packets; and the size one packet carries.
void TestSocketQueue()
{
    auto owned = std::make_unique<SocketPair>();
    SocketPair &sockets = *owned;
    Party &guest = sockets.pair.guest;
    Check("the guest has the host's secure address", sockets.joined);
    Bytes full(gateway::MAXIMUM_DATA_BYTES, std::byte{0x41});
    Bytes tooLong(gateway::MAXIMUM_DATA_BYTES + 1, std::byte{0x42});
    Check("a datagram of 1305 bytes is refused as too long",
          guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2000, 1000, tooLong)), sessions::Result::MESSAGE_TOO_LONG);
    Bytes fragment = MakeDatagramPacket(sockets.hostHandle, 2000, 1000, full);
    fragment[6] = std::byte{0x20};
    Check("and so is the first fragment of a longer one", guest.sockets->SendPacket(fragment), sessions::Result::MESSAGE_TOO_LONG);
    Check("neither started the exchange", guest.peers.GetConnectStatus(sockets.hostHandle) == sessions::ConnectStatus::IDLE &&
                                              guest.peers.GetSentExchangeCount() == 0);

    int taken = 0;
    while (taken < 20 && guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2000, 1000, full)) == sessions::Result::SUCCESS)
        taken++;
    Check("thirteen datagrams of 1304 bytes from one socket wait for the exchange", taken, 13);
    Check("a fourteenth would block", guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2000, 1000, ToBytes("x"))),
          sessions::Result::WOULD_BLOCK);
    Check("another socket's datagrams are still taken",
          guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2001, 1000, ToBytes("p13"))) == sessions::Result::SUCCESS &&
              guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2001, 1000, ToBytes("p14"))) == sessions::Result::SUCCESS);
    SegmentFields open;
    open.sourcePort = 2000;
    open.destinationPort = 3000;
    open.flags = FLAG_SYN;
    open.options = SEGMENT_SIZE_OPTION;
    Check("and so is a segment from the same port number: a TCP socket is another socket",
          guest.sockets->SendPacket(MakeSegmentPacket(sockets.hostHandle, open)), sessions::Result::SUCCESS);
    Check("the pool's sixteen packets wait now: a third socket's datagram finds no buffer",
          guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2002, 1000, ToBytes("p16"))), sessions::Result::NO_BUFFERS);
    sockets.pair.Run(Milliseconds(500));
    const std::vector<Bytes> &arrived = sockets.pair.host.stack.packets;
    Check("all sixteen reach the host's stack", arrived.size(), 16);
    Check("in the order they were sent", arrived.size() == 16 && ReadStackPacket(arrived[12]).fields.data.size() == gateway::MAXIMUM_DATA_BYTES &&
                                             Text(ReadStackPacket(arrived[13]).fields.data) == "p13" && ReadStackPacket(arrived[15]).protocol == 6);
    Check("once connected a datagram of 1304 bytes goes straight out",
          guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2002, 1000, full)) == sessions::Result::SUCCESS &&
              sockets.pair.guest.sentSizes.size() == 17);
    Check("and one of 1305 is still too long", guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 2002, 1000, tooLong)),
          sessions::Result::MESSAGE_TOO_LONG);
}

// A connection's segments between two consoles' stacks: the opening segment waits for the exchange like a datagram,
// every field the format carries arrives, and the sizes on the wire are the format's.
void TestSocketSegments()
{
    auto owned = std::make_unique<SocketPair>();
    SocketPair &sockets = *owned;
    Party &host = sockets.pair.host;
    Party &guest = sockets.pair.guest;
    Check("the guest has the host's secure address", sockets.joined);
    SegmentFields open;
    open.sourcePort = 2000;
    open.destinationPort = 3000;
    open.sequenceNumber = 0x01020304;
    open.flags = FLAG_SYN;
    open.window = 0xFBB8;
    open.options = SEGMENT_SIZE_OPTION;
    Check("the segment that opens a connection is taken and starts the exchange",
          guest.sockets->SendPacket(MakeSegmentPacket(sockets.hostHandle, open)) == sessions::Result::SUCCESS &&
              guest.peers.GetConnectStatus(sockets.hostHandle) == sessions::ConnectStatus::PENDING);
    sockets.pair.Run(Milliseconds(500));
    Check("it reaches the host's stack after the exchange", host.stack.packets.size(), 1);
    StackPacket arrived = ReadStackPacket(host.stack.packets[0]);
    Check("a segment with right checksums", arrived.wellFormed && arrived.protocol == 6 && arrived.headerChecksumRight && arrived.segmentChecksumRight);
    Check("its ports, sequence number, flags and window as sent", arrived.fields.sourcePort == 2000 && arrived.fields.destinationPort == 3000 &&
                                                                    arrived.fields.sequenceNumber == 0x01020304 && arrived.fields.flags == FLAG_SYN &&
                                                                    arrived.fields.window == 0xFBB8);
    Check("and its option, which says segments of 1304 bytes", arrived.dataOffset == 0x60 && Dump(arrived.fields.data) == "02040518");

    SegmentFields accept;
    accept.sourcePort = 3000;
    accept.destinationPort = 2000;
    accept.sequenceNumber = 0x0A0B0C0D;
    accept.acknowledgementNumber = 0x01020305;
    accept.flags = FLAG_SYN | FLAG_ACK;
    accept.window = 0xFBB8;
    accept.options = SEGMENT_SIZE_OPTION;
    Check("the host's stack answers", host.sockets->SendPacket(MakeSegmentPacket(arrived.source, accept)), sessions::Result::SUCCESS);
    sockets.pair.Run(Milliseconds(200));
    StackPacket answered = ReadStackPacket(guest.stack.packets.at(0));
    Check("and the guest's stack gets the answer from the host's secure address", answered.source == sockets.hostHandle && answered.segmentChecksumRight &&
                                                                                 answered.fields.flags == (FLAG_SYN | FLAG_ACK) &&
                                                                                 answered.fields.acknowledgementNumber == 0x01020305);
    SegmentFields acknowledge;
    acknowledge.sourcePort = 2000;
    acknowledge.destinationPort = 3000;
    acknowledge.sequenceNumber = 0x01020305;
    acknowledge.acknowledgementNumber = 0x0A0B0C0E;
    acknowledge.flags = FLAG_ACK;
    acknowledge.window = 0xFBB8;
    SegmentFields data = acknowledge;
    data.flags = FLAG_ACK | FLAG_PUSH;
    data.data = MakeRun(gateway::MAXIMUM_DATA_BYTES, 0x30);
    Check("an acknowledgement and a full segment follow", guest.sockets->SendPacket(MakeSegmentPacket(sockets.hostHandle, acknowledge)) ==
                                                              sessions::Result::SUCCESS &&
                                                          guest.sockets->SendPacket(MakeSegmentPacket(sockets.hostHandle, data)) ==
                                                              sessions::Result::SUCCESS);
    sockets.pair.Run(Milliseconds(200));
    StackPacket last = ReadStackPacket(host.stack.packets.back());
    Check("the full segment arrives whole, its checksum right", host.stack.packets.size() == 3 && last.segmentChecksumRight && last.dataOffset == 0x50 &&
                                                                    last.fields.data == data.data && last.fields.flags == (FLAG_ACK | FLAG_PUSH));
    Check("on the wire: 36 bytes for the opening segment, 32 for the acknowledgement, 1336 for the full segment",
          guest.sentSizes == std::vector<size_t>{156, 36, 32, 1336} && host.sentSizes == std::vector<size_t>{156, 36});
}

// Every way an association ends reaches the stack once, as the order to reset its connections to that address, and a
// reset is the segment a stack takes as the other end's.
void TestSocketLoss()
{
    {
        // An exchange nobody answers: what waited is dropped, the stack's connection is reset, later sends have no route.
        auto owned = std::make_unique<SocketPair>();
        SocketPair &sockets = *owned;
        Party &guest = sockets.pair.guest;
        Check("the guest has the host's secure address", sockets.joined);
        sockets.pair.cut = true;
        guest.stack.connections.push_back({sockets.hostHandle, 3000, 2000, 0x00001111, 0x00002222});
        SegmentFields open;
        open.sourcePort = 2000;
        open.destinationPort = 3000;
        open.sequenceNumber = 0x00002221;
        open.flags = FLAG_SYN;
        open.options = SEGMENT_SIZE_OPTION;
        Check("a connection's opening segment waits for the exchange", guest.sockets->SendPacket(MakeSegmentPacket(sockets.hostHandle, open)),
              sessions::Result::SUCCESS);
        sockets.pair.Run(Milliseconds(9500));
        Check("nothing is reset while the exchange runs", guest.stack.resets.empty() &&
                                                              guest.peers.GetConnectStatus(sockets.hostHandle) == sessions::ConnectStatus::PENDING);
        sockets.pair.Run(Milliseconds(1000));
        Check("after ten seconds the association is lost", guest.peers.GetConnectStatus(sockets.hostHandle), sessions::ConnectStatus::LOST);
        Check("and the stack is told once to reset its connections to the address",
              guest.stack.resets == std::vector<sessions::SecureAddress>{sockets.hostHandle});
        Check("it gets one packet for its one connection", guest.stack.packets.size(), 1);
        StackPacket reset = ReadStackPacket(guest.stack.packets.at(0));
        Check("a segment with right checksums and no data", reset.wellFormed && reset.protocol == 6 && reset.headerChecksumRight &&
                                                                reset.segmentChecksumRight && reset.fields.data.empty() && reset.dataOffset == 0x50);
        Check("from the lost address and the connection's far port to its near one", reset.source == sockets.hostHandle && reset.fields.sourcePort == 3000 &&
                                                                                      reset.fields.destinationPort == 2000);
        Check("a reset that carries the number the connection expects and acknowledges what it sent",
              reset.fields.flags == (FLAG_RESET | FLAG_ACK) && reset.fields.sequenceNumber == 0x00001111 && reset.fields.acknowledgementNumber == 0x00002222);
        Check("a later send to the address has no route", guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 1000, 1000, ToBytes("late"))),
              sessions::Result::HOST_UNREACHABLE);
        Check("a datagram without a route resets nothing", guest.stack.resets.size(), 1);
        Check("a new connection's opening segment to the lost address has no route either",
              guest.sockets->SendPacket(MakeSegmentPacket(sockets.hostHandle, open)), sessions::Result::HOST_UNREACHABLE);
        Check("and has the stack reset that connection rather than send the segment again and again",
              guest.stack.resets.size() == 2 && guest.stack.resets[1] == sockets.hostHandle && guest.stack.packets.size() == 2);
        guest.stack.resets.pop_back();
        sockets.pair.cut = false;
        sockets.pair.Run(Milliseconds(500));
        Check("what waited was dropped: nothing reaches the host", sockets.pair.host.stack.packets.empty());
        Check("giving the lost address back resets nothing again", guest.peers.UnregisterAddress(sockets.hostHandle) == sessions::Result::SUCCESS &&
                                                                       guest.stack.resets.size() == 1);
    }
    for (int variant = 0; variant < 5; variant++) {
        // An established association ended by the title, by a sign-out, by the other console and by silence.
        auto owned = std::make_unique<SocketPair>();
        SocketPair &sockets = *owned;
        Party &host = sockets.pair.host;
        Party &guest = sockets.pair.guest;
        Check("the guest's datagram is taken", sockets.joined &&
                                                   guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 1000, 1000, ToBytes("hello"))) ==
                                                       sessions::Result::SUCCESS);
        sockets.pair.Run(Milliseconds(500));
        sessions::SecureAddress guestHandle = sockets.GetGuestHandle();
        Check("and the two consoles are connected", host.peers.GetConnectStatus(guestHandle) == sessions::ConnectStatus::CONNECTED &&
                                                        guest.stack.resets.empty() && host.stack.resets.empty());
        const char *what = "";
        if (variant == 0) {
            what = "the guest giving the address back";
            Check("the address is given back", guest.peers.UnregisterAddress(sockets.hostHandle), sessions::Result::SUCCESS);
        } else if (variant == 1) {
            what = "the guest unregistering the session";
            Check("the session is unregistered", guest.peers.UnregisterKey(SESSION), sessions::Result::SUCCESS);
        } else if (variant == 2) {
            what = "the guest's sign-out";
            guest.logon.SignOut();
        } else if (variant == 3) {
            what = "the guest's silence";
            sockets.pair.cut = true;
            sockets.pair.Run(Milliseconds(131000));
        } else {
            what = "a new exchange from the guest";
            // The guest forgets the association without a word and joins again: the host's old address for it dies.
            guest.peers.SetPeerHandler(nullptr);
            sockets.pair.cut = true;
            Check("the guest drops its end unheard", guest.peers.UnregisterAddress(sockets.hostHandle), sessions::Result::SUCCESS);
            sockets.pair.Run(Milliseconds(200));
            sockets.pair.cut = false;
            guest.peers.SetPeerHandler(guest.sockets.get());
            Check("and connects again", guest.peers.TranslateAddress(host.peers.GetOwnAddress(), SESSION, &sockets.hostHandle) == sessions::Result::SUCCESS &&
                                            guest.peers.Connect(sockets.hostHandle) == sessions::Result::SUCCESS);
        }
        sockets.pair.Run(Milliseconds(500));
        Check(std::string("the host's stack resets its connections to the guest's address after ") + what,
              host.stack.resets == std::vector<sessions::SecureAddress>{guestHandle});
        Check("and a send to that address has no route", host.sockets->SendPacket(MakeDatagramPacket(guestHandle, 1000, 1000, ToBytes("late"))),
              sessions::Result::HOST_UNREACHABLE);
        if (variant < 4) {
            Check("the guest's stack resets its own once", guest.stack.resets == std::vector<sessions::SecureAddress>{sockets.hostHandle});
        } else {
            Check("the guest's new association stands", guest.peers.GetConnectStatus(sockets.hostHandle) == sessions::ConnectStatus::CONNECTED &&
                                                            host.peers.GetAssociationCount() == 1);
        }
    }
}

// The interface against the console written from the formats: its UDP packet reaches the stack, and the stack's
// datagram opens under the keys it derived.
void TestSocketSimulated()
{
    auto owned = std::make_unique<Pair>();
    Pair &pair = *owned;
    Party &host = pair.host;
    host.UseSockets();
    sessions::SecureAddress hostHandle{};
    Check("the guest has the host's secure address", pair.Join(&hostHandle));
    pair.AddThird();
    SimulatedConsole &third = *pair.third;
    third.StartExchange(host.peers.GetOwnAddress(), host.GetPublicEndpoint());
    pair.Run(Milliseconds(400));
    third.SendData(3000, 3001, ToBytes("ping"));
    pair.Run(Milliseconds(200));
    Check("the simulated console's packet reaches the host's stack", ListStackData(host.stack.packets), "ping ");
    StackPacket arrived = ReadStackPacket(host.stack.packets.at(0));
    Check("as a datagram with its ports from a connected secure address", arrived.protocol == 17 && arrived.fields.sourcePort == 3000 &&
                                                                             arrived.fields.destinationPort == 3001 &&
                                                                             host.peers.GetConnectStatus(arrived.source) == sessions::ConnectStatus::CONNECTED);
    Check("the stack's datagram to that address is taken", host.sockets->SendPacket(MakeDatagramPacket(arrived.source, 3001, 3000, ToBytes("pong"))),
          sessions::Result::SUCCESS);
    pair.Run(Milliseconds(200));
    Check("and the simulated console opens it", third.received.size() == 1 && Text(third.received[0]) == "pong" && third.refusedPackets == 0);
    third.SendDelete(1);
    pair.Run(Milliseconds(200));
    Check("its delete message resets the stack's connections to it", host.stack.resets == std::vector<sessions::SecureAddress>{arrived.source});
}

// The steady path of a title's traffic takes no memory from the heap: a socket's IP packet sealed and handed to the
// network, and a packet from the network opened and handed to the stack, datagram or segment, full or small.
void TestSocketHeapUse()
{
    auto owned = std::make_unique<SocketPair>();
    SocketPair &sockets = *owned;
    Party &host = sockets.pair.host;
    Party &guest = sockets.pair.guest;
    Check("the guest's datagram is taken", sockets.joined && guest.sockets->SendPacket(MakeDatagramPacket(sockets.hostHandle, 1000, 1000, ToBytes("hello"))) ==
                                                                 sessions::Result::SUCCESS);
    sockets.pair.Run(Milliseconds(500));
    Check("the two consoles are connected", guest.peers.GetConnectStatus(sockets.hostHandle), sessions::ConnectStatus::CONNECTED);
    SegmentFields segment;
    segment.sourcePort = 2000;
    segment.destinationPort = 3000;
    segment.flags = FLAG_ACK;
    segment.data = MakeRun(gateway::MAXIMUM_DATA_BYTES, 0x10);
    const std::array<Bytes, 3> outgoing = {MakeDatagramPacket(sockets.hostHandle, 1000, 1000, MakeRun(gateway::MAXIMUM_DATA_BYTES, 0x20)),
                                           MakeDatagramPacket(sockets.hostHandle, 3074, 3075, ToBytes("small")),
                                           MakeSegmentPacket(sockets.hostHandle, segment)};
    Milliseconds now = host.console.world.now;
    Endpoint from = guest.GetPublicEndpoint();
    guest.wire.holds = true;
    host.stack.holds = true;
    size_t allocations = 0;
    bool carried = true;
    for (int round = 0; round < 40; round++) {
        const Bytes &packet = outgoing[static_cast<size_t>(round) % outgoing.size()];
        size_t before = allocationCount;
        carried = carried && guest.sockets->SendPacket(packet) == sessions::Result::SUCCESS;
        std::span<const std::byte> datagram = std::span(guest.wire.held).first(guest.wire.heldBytes);
        host.peers.HandleDatagram(datagram, gateway::InspectDatagram(datagram), from, now);
        allocations += allocationCount - before;
        carried = carried && host.stack.heldBytes == packet.size();
    }
    Check("forty packets went from the guest's interface to the network and from the network to the host's stack",
          carried && guest.wire.heldCount == 40 && host.stack.heldCount == 40);
    Check("without a heap allocation", allocations, 0);
    Check("the counter counts", allocationCount > 0);
}

}  // namespace

int main()
{
    TestKeys();
    TestExchangeMessages();
    TestNATMessages();
    TestJoin();
    TestConnect();
    TestAssociationSlots();
    TestAddresses();
    TestRepeats();
    TestNATOpening();
    TestSharedAddress();
    TestBothInitiate();
    TestSimulatedResponder();
    TestSimulatedInitiator();
    TestResponderRepeats();
    TestPulseAndLoss();
    TestPacketSources();
    TestLossCountsFromExchangeStart();
    TestEnds();
    TestQueue();
    TestWrongHostAddress();
    TestExistingAssociations();
    TestQualityMessages();
    TestFigures();
    TestLookup();
    TestDisabledListener();
    TestSilentHost();
    TestFilteredHost();
    TestSimulatedListener();
    TestSimulatedProber();
    TestSteadyFrames();
    TestBandwidthLimit();
    TestLimitedPackets();
    TestLimitedWaitingPackets();
    TestSocketPackets();
    TestSocketDatagrams();
    TestSocketQueue();
    TestSocketSegments();
    TestSocketLoss();
    TestSocketSimulated();
    TestSocketHeapUse();
    std::printf("online_sessions_host: done, %d passed, %d failed\n", checks - failures, failures);
    return failures;
}
