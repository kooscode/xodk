// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The sessions of "online/sessions/sessions.h" before any exchange: a session's class, the two keys derived from its
// id and key, a console address's fields and the table of the sessions a title registered.

#include "online/sessions/sessions.h"

#include <algorithm>
#include "online/byte_fields.h"

namespace xodk::online::sessions {

namespace {

constexpr uint8_t SESSION_CLASS_MASK = 0xE0;

// A console address: the three network-order fields, then the Ethernet address and the identification.
constexpr size_t ADDRESS_LOCAL_OFFSET = 0;
constexpr size_t ADDRESS_PUBLIC_OFFSET = 4;
constexpr size_t ADDRESS_PUBLIC_PORT_OFFSET = 8;
constexpr size_t ADDRESS_ETHERNET_OFFSET = 10;
constexpr size_t ADDRESS_IDENTIFICATION_OFFSET = 16;

// First octets of addresses no console is at: this network, the loopback network, and the multicast range.
constexpr uint8_t THIS_NETWORK_OCTET = 0;
constexpr uint8_t LOOPBACK_OCTET = 127;
constexpr uint8_t FIRST_MULTICAST_OCTET = 224;
constexpr uint8_t LAST_MULTICAST_OCTET = 239;

}  // namespace

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::INVALID_ARGUMENT:
        return "a session or an address the stack does not hold";
    case Result::ALREADY_REGISTERED:
        return "the session is registered already";
    case Result::WOULD_BLOCK:
        return "too much waits for the exchange already";
    case Result::MESSAGE_TOO_LONG:
        return "more than one packet carries";
    case Result::NO_BUFFERS:
        return "no buffer is free";
    case Result::HOST_UNREACHABLE:
        return "the association with the console is lost";
    case Result::NO_MORE_ENTRIES:
        return "the table is full";
    }
    return "unknown result";
}

// --- A console's address

AddressFields ReadConsoleAddress(const ConsoleAddress &address)
{
    AddressFields fields;
    ReadField(address, ADDRESS_LOCAL_OFFSET, &fields.localAddress);
    ReadField(address, ADDRESS_PUBLIC_OFFSET, &fields.publicAddress);
    fields.publicPort = static_cast<uint16_t>(std::to_integer<uint16_t>(address[ADDRESS_PUBLIC_PORT_OFFSET]) << 8 |
                                              std::to_integer<uint16_t>(address[ADDRESS_PUBLIC_PORT_OFFSET + 1]));
    ReadField(address, ADDRESS_ETHERNET_OFFSET, &fields.ethernetAddress);
    ReadField(address, ADDRESS_IDENTIFICATION_OFFSET, &fields.identification);
    return fields;
}

bool IsUnicastAddress(const std::array<std::byte, 4> &address)
{
    uint8_t first = std::to_integer<uint8_t>(address[0]);
    const std::array<std::byte, 4> broadcast = {std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    bool isMulticast = first >= FIRST_MULTICAST_OCTET && first <= LAST_MULTICAST_OCTET;
    return first != THIS_NETWORK_OCTET && first != LOOPBACK_OCTET && !isMulticast && address != broadcast;
}

// --- Sessions and their keys

SessionClass GetSessionClass(const SessionId &sessionId)
{
    switch (std::to_integer<uint8_t>(sessionId[0]) & SESSION_CLASS_MASK) {
    case static_cast<uint8_t>(SessionClass::SYSTEM_LINK):
        return SessionClass::SYSTEM_LINK;
    case static_cast<uint8_t>(SessionClass::ONLINE_PEER):
        return SessionClass::ONLINE_PEER;
    case static_cast<uint8_t>(SessionClass::TITLE_SERVER):
        return SessionClass::TITLE_SERVER;
    default:
        return SessionClass::OTHER;
    }
}

RegistrationKeys DeriveRegistrationKeys(const SessionId &sessionId, const SessionKey &sessionKey, std::span<const std::byte> hmacKey)
{
    std::array<std::byte, SESSION_ID_BYTES + SESSION_KEY_BYTES> message;
    std::copy(sessionId.begin(), sessionId.end(), message.begin());
    std::copy(sessionKey.begin(), sessionKey.end(), message.begin() + SESSION_ID_BYTES);
    crypto::hash::SHA1Digest first = crypto::hash::ComputeHMACSHA1(hmacKey, message);
    message[0] = static_cast<std::byte>((std::to_integer<uint8_t>(message[0]) + 1) & 0xFF);
    crypto::hash::SHA1Digest second = crypto::hash::ComputeHMACSHA1(hmacKey, message);

    // The first value gives the authentication key and the cipher key's first four bytes, the second the other twenty.
    RegistrationKeys keys;
    std::copy_n(first.begin(), AUTHENTICATION_KEY_BYTES, keys.authenticationKey.begin());
    std::copy(first.begin() + AUTHENTICATION_KEY_BYTES, first.end(), keys.cipherKey.begin());
    std::copy(second.begin(), second.end(), keys.cipherKey.begin() + (first.size() - AUTHENTICATION_KEY_BYTES));
    crypto::cipher::SetDESOddParity(keys.cipherKey);
    return keys;
}

ShortTag ComputeShortTag(const RegistrationKeys &keys, std::span<const std::byte> first, std::span<const std::byte> second)
{
    ShortTag tag{};
    crypto::hash::HMACStream stream(crypto::hash::HMACHash::SHA1, keys.authenticationKey);
    crypto::hash::SHA1Digest digest{};
    stream.AddBytes(first);
    stream.AddBytes(second);
    // The digest is SHA-1's size, which the stream never refuses.
    static_cast<void>(stream.FinishDigest(digest));
    std::copy_n(digest.begin(), tag.size(), tag.begin());
    return tag;
}

// --- The table of registered sessions

KeyTable::KeyTable(size_t wantedCapacity) : capacity(std::min(wantedCapacity, MAXIMUM_KEY_TABLE_ENTRIES)) {}

Result KeyTable::Register(const SessionId &sessionId, const SessionKey &sessionKey)
{
    if (GetSessionClass(sessionId) != SessionClass::ONLINE_PEER)
        return Result::INVALID_ARGUMENT;
    if (Find(sessionId) != nullptr)
        return Result::ALREADY_REGISTERED;
    for (size_t index = 0; index < capacity; index++) {
        if (used[index])
            continue;
        used[index] = true;
        entries[index].sessionId = sessionId;
        // An online session's keys are derived under its own key.
        entries[index].keys = DeriveRegistrationKeys(sessionId, sessionKey, sessionKey);
        return Result::SUCCESS;
    }
    return Result::NO_MORE_ENTRIES;
}

Result KeyTable::Unregister(const SessionId &sessionId)
{
    for (size_t index = 0; index < capacity; index++) {
        if (used[index] && entries[index].sessionId == sessionId) {
            used[index] = false;
            entries[index] = RegisteredKey{};
            return Result::SUCCESS;
        }
    }
    return Result::INVALID_ARGUMENT;
}

const RegisteredKey *KeyTable::Find(const SessionId &sessionId) const
{
    for (size_t index = 0; index < capacity; index++) {
        if (used[index] && entries[index].sessionId == sessionId)
            return &entries[index];
    }
    return nullptr;
}

size_t KeyTable::GetCount() const
{
    return static_cast<size_t>(std::count(used.begin(), used.begin() + capacity, true));
}

size_t KeyTable::GetCapacity() const
{
    return capacity;
}

}  // namespace xodk::online::sessions
