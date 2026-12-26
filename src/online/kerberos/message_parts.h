// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The parts Kerberos messages share (RFC 4120 section 5.2), read and written with online/kerberos/der.h: principal
// names, pre-authentication lists, EncryptedData and the frame of a message. For the files of this folder only.

#pragma once

#include "online/kerberos/der.h"
#include "online/kerberos/kerberos.h"

namespace xodk::online::kerberos {

// --- Text fields

// The text of a NUL-padded field.
[[nodiscard]] std::string_view GetText(std::span<const char> field);

// Fills field with text, cut to leave room for a NUL, and zeros.
void SetText(std::span<char> field, std::string_view text);

// --- Message parts

void WritePrincipalName(DERWriter *writer, const PrincipalName &name);

void ReadPrincipalName(DERReader *reader, PrincipalName *name);

// A SEQUENCE OF PA-DATA.
void WritePreauthentication(DERWriter *writer, const PreauthenticationList &list);

void ReadPreauthentication(DERReader *reader, PreauthenticationList *list);

void WriteEncryptedData(DERWriter *writer, const EncryptedData &data);

[[nodiscard]] EncryptedData ReadEncryptedData(DERReader *reader);

// --- Messages

// A reader inside the SEQUENCE of the message [APPLICATION number] that encoded must hold and nothing else.
[[nodiscard]] DERReader EnterMessage(std::span<const std::byte> encoded, uint8_t number, bool *valid);

// What a builder returns once its writer is done: the size written, or BUFFER_TOO_SMALL.
[[nodiscard]] Result FinishMessage(const DERWriter &writer, size_t *size);

// A FILETIME from a KerberosTime and the Microseconds beside it; clears *valid for a count of a million or more.
[[nodiscard]] uint64_t CombineTime(uint64_t seconds, int64_t microseconds, bool *valid);

}  // namespace xodk::online::kerberos
