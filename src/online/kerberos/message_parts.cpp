// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The parts Kerberos messages share (online/kerberos/message_parts.h), names (online/kerberos/kerberos.h) and what a
// datagram claims to be. From RFC 4120 section 5.2:
//     PrincipalName ::= SEQUENCE { name-type [0] Int32, name-string [1] SEQUENCE OF KerberosString }
//     PA-DATA       ::= SEQUENCE { padata-type [1] Int32, padata-value [2] OCTET STRING }
//     EncryptedData ::= SEQUENCE { etype [0] Int32, kvno [1] UInt32 OPTIONAL, cipher [2] OCTET STRING }

#include "online/kerberos/message_parts.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace xodk::online::kerberos {

// --- Results

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::BUFFER_TOO_SMALL:
        return "buffer too small";
    case Result::INVALID_INPUT:
        return "invalid input";
    case Result::MALFORMED:
        return "malformed message";
    case Result::WRONG_MESSAGE:
        return "wrong message type or version";
    case Result::UNSUPPORTED_ENCRYPTION:
        return "unsupported encryption type";
    case Result::INTEGRITY_FAILED:
        return "integrity check failed";
    case Result::NONCE_MISMATCH:
        return "nonce mismatch";
    case Result::MISSING_DATA:
        return "missing pre-authentication data";
    case Result::WRONG_SIZE:
        return "wrong record size";
    case Result::TIME_MISMATCH:
        return "time mismatch";
    }
    return "unknown";
}

// --- Text fields

std::string_view GetText(std::span<const char> field)
{
    return std::string_view(field.data(), static_cast<size_t>(std::find(field.begin(), field.end(), '\0') - field.begin()));
}

void SetText(std::span<char> field, std::string_view text)
{
    std::fill(field.begin(), field.end(), '\0');
    size_t length = std::min(text.size(), field.size() - 1);
    if (length > 0)
        std::memcpy(field.data(), text.data(), length);
}

// --- Names

PrincipalName MakePrincipalName(int32_t type, std::string_view first, std::string_view second)
{
    PrincipalName name;
    name.type = type;
    SetText(name.components[0], first);
    name.componentCount = 1;
    if (!second.empty()) {
        SetText(name.components[1], second);
        name.componentCount = 2;
    }
    return name;
}

PrincipalName MakeClientName(std::string_view gamertag, std::string_view domain)
{
    std::array<char, NAME_COMPONENT_BYTES> text;
    if (domain.empty()) {
        std::snprintf(text.data(), text.size(), "%.*s", static_cast<int>(gamertag.size()), gamertag.data());
    } else {
        std::snprintf(text.data(), text.size(), "%.*s@%.*s", static_cast<int>(gamertag.size()), gamertag.data(), static_cast<int>(domain.size()),
                      domain.data());
    }
    std::replace(text.begin(), text.end(), ' ', '_');
    return MakePrincipalName(NAME_TYPE_ENTERPRISE, GetText(text));
}

std::array<char, HOST_NAME_BYTES> FormatHostName(Server server, std::string_view environmentTag)
{
    const char *prefix = "TGS";
    if (server == Server::MACHINE_ACCOUNTS)
        prefix = "MACS";
    else if (server == Server::AUTHENTICATION)
        prefix = "AS";
    size_t tagLength = std::min(environmentTag.size(), keys::ENVIRONMENT_TAG_CHARACTERS);
    // Zero after the text: callers compare names as whole arrays.
    std::array<char, HOST_NAME_BYTES> name{};
    std::snprintf(name.data(), name.size(), "%s%s%.*s.XBOXLIVE.COM", prefix, tagLength > 0 ? "." : "", static_cast<int>(tagLength),
                  environmentTag.data());
    return name;
}

// --- Message parts

MessageType IdentifyMessage(std::span<const std::byte> datagram)
{
    if (datagram.empty())
        return MessageType::UNKNOWN;
    auto tag = static_cast<uint8_t>(datagram[0]);
    for (MessageType type : {MessageType::AS_REQUEST, MessageType::AS_REPLY, MessageType::TGS_REQUEST, MessageType::TGS_REPLY, MessageType::AP_REQUEST,
                             MessageType::AP_REPLY, MessageType::SERVER_ERROR}) {
        if (tag == ApplicationTag(static_cast<uint8_t>(type)))
            return type;
    }
    return MessageType::UNKNOWN;
}

const PreauthenticationEntry *FindPreauthentication(const PreauthenticationList &list, int32_t type)
{
    for (size_t index = 0; index < list.count; index++) {
        if (list.entries[index].type == type)
            return &list.entries[index];
    }
    return nullptr;
}

void WritePrincipalName(DERWriter *writer, const PrincipalName &name)
{
    size_t sequence = writer->Begin(TAG_SEQUENCE);
    writer->WriteTaggedInteger(0, name.type);
    size_t tagged = writer->Begin(ContextTag(1));
    size_t strings = writer->Begin(TAG_SEQUENCE);
    for (size_t index = 0; index < name.componentCount && index < MAX_NAME_COMPONENTS; index++)
        writer->WriteText(GetText(name.components[index]));
    writer->End(strings);
    writer->End(tagged);
    writer->End(sequence);
}

void ReadPrincipalName(DERReader *reader, PrincipalName *name)
{
    *name = PrincipalName{};
    DERReader sequence = reader->Enter(TAG_SEQUENCE);
    name->type = sequence.ReadTaggedInt32(0);
    DERReader tagged = sequence.Enter(ContextTag(1));
    DERReader strings = tagged.Enter(TAG_SEQUENCE);
    tagged.ExpectEnd();
    while (!strings.IsAtEnd() && name->componentCount < MAX_NAME_COMPONENTS) {
        strings.ReadText(name->components[name->componentCount]);
        name->componentCount++;
    }
    // A name of more strings than the client keeps is refused.
    strings.ExpectEnd();
}

void WritePreauthentication(DERWriter *writer, const PreauthenticationList &list)
{
    size_t sequence = writer->Begin(TAG_SEQUENCE);
    for (size_t index = 0; index < list.count && index < MAX_PREAUTHENTICATION_ENTRIES; index++) {
        size_t entry = writer->Begin(TAG_SEQUENCE);
        writer->WriteTaggedInteger(1, list.entries[index].type);
        writer->WriteTaggedOctetString(2, list.entries[index].value);
        writer->End(entry);
    }
    writer->End(sequence);
}

void ReadPreauthentication(DERReader *reader, PreauthenticationList *list)
{
    *list = PreauthenticationList{};
    DERReader sequence = reader->Enter(TAG_SEQUENCE);
    while (!sequence.IsAtEnd() && list->count < MAX_PREAUTHENTICATION_ENTRIES) {
        DERReader entry = sequence.Enter(TAG_SEQUENCE);
        list->entries[list->count].type = entry.ReadTaggedInt32(1);
        list->entries[list->count].value = entry.ReadTaggedOctetString(2);
        list->count++;
    }
    // More entries than the client keeps: refused.
    sequence.ExpectEnd();
}

void WriteEncryptedData(DERWriter *writer, const EncryptedData &data)
{
    size_t sequence = writer->Begin(TAG_SEQUENCE);
    writer->WriteTaggedInteger(0, data.encryptionType);
    writer->WriteTaggedOctetString(2, data.cipher);
    writer->End(sequence);
}

EncryptedData ReadEncryptedData(DERReader *reader)
{
    EncryptedData data;
    DERReader sequence = reader->Enter(TAG_SEQUENCE);
    data.encryptionType = sequence.ReadTaggedInt32(0);
    if (sequence.HasTag(ContextTag(1)))
        sequence.Skip();
    data.cipher = sequence.ReadTaggedOctetString(2);
    return data;
}

Result ParseEncryptedData(std::span<const std::byte> encoded, EncryptedData *data)
{
    bool valid = true;
    DERReader reader(encoded, &valid);
    *data = ReadEncryptedData(&reader);
    reader.ExpectEnd();
    if (!valid) {
        *data = EncryptedData{};
        return Result::MALFORMED;
    }
    return Result::SUCCESS;
}

Result BuildEncryptedData(const Key &key, uint32_t usage, const Confounder &confounder, std::span<const std::byte> plain, std::span<std::byte> buffer,
                          size_t *size)
{
    *size = 0;
    std::array<std::byte, MAX_MESSAGE_BYTES> cipher;
    if (plain.size() > cipher.size() - ENCRYPTION_OVERHEAD_BYTES)
        return Result::INVALID_INPUT;
    std::span<std::byte> encrypted = std::span(cipher).first(plain.size() + ENCRYPTION_OVERHEAD_BYTES);
    if (!EncryptMessage(key, usage, confounder, plain, encrypted))
        return Result::INVALID_INPUT;
    DERWriter writer(buffer);
    WriteEncryptedData(&writer, EncryptedData{.encryptionType = ENCRYPTION_RC4_HMAC, .cipher = encrypted});
    return FinishMessage(writer, size);
}

// --- Messages

DERReader EnterMessage(std::span<const std::byte> encoded, uint8_t number, bool *valid)
{
    DERReader outside(encoded, valid);
    DERReader application = outside.Enter(ApplicationTag(number));
    outside.ExpectEnd();
    DERReader message = application.Enter(TAG_SEQUENCE);
    application.ExpectEnd();
    return message;
}

Result FinishMessage(const DERWriter &writer, size_t *size)
{
    *size = 0;
    if (writer.HasOverflowed())
        return Result::BUFFER_TOO_SMALL;
    *size = writer.GetBytes().size();
    return Result::SUCCESS;
}

uint64_t CombineTime(uint64_t seconds, int64_t microseconds, bool *valid)
{
    if (microseconds < 0 || microseconds >= 1'000'000) {
        *valid = false;
        return 0;
    }
    return seconds + static_cast<uint64_t>(microseconds) * FILETIME_PER_MICROSECOND;
}

}  // namespace xodk::online::kerberos
