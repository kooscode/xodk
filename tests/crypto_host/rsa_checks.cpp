// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RSA with a public key (src/crypto/rsa) against the openssl command, with throwaway keys it makes in a temporary
// folder: a key loads from each encoding and from its numbers; signatures openssl made verify (PKCS #1 v1.5 and PSS,
// SHA-256 and SHA-1) and changed ones, another key's and another padding's do not; openssl decrypts what XODK
// encrypted with the private key (OAEP with and without a label, PKCS #1 v1.5) and refuses another label or key;
// buffers and messages of the wrong size and keys that are not RSA public keys are refused; the C API reaches the same
// code.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>
#include <xodk/crypto/hash.hpp>
#include <xodk/crypto/rsa.h>
#include <xodk/crypto/rsa.hpp>

#include "checks.hpp"

using namespace xodk::crypto;

namespace tests::crypto_host {

namespace {

// --- Files and openssl

// The test key's size, and its modulus in bytes.
constexpr int KEY_BITS = 2048;
constexpr size_t KEY_BYTES = KEY_BITS / 8;
// What the signatures sign and the encryptions carry.
constexpr std::string_view MESSAGE = "The quick brown fox jumps over the lazy dog";
constexpr std::string_view LABEL = "XODK label";
constexpr std::string_view OTHER_LABEL = "another label";

// The folder of the test's keys, signatures and ciphertexts.
std::filesystem::path folder;

std::string PathOf(const std::string &name)
{
    return (folder / name).string();
}

std::span<const std::byte> BytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text));
}

std::string DescribeBytes(std::span<const std::byte> bytes)
{
    return hash::FormatDigestHex(bytes);
}

// How a command line runs openssl and where it sends output nobody reads, for the system's command interpreter: a
// POSIX shell with a time limit, or Windows's, whose timeout is another program (the Makefile's limit on the whole
// test holds there).
#ifdef _WIN32
const char *const OPENSSL_COMMAND = "openssl ";
const char *const DISCARDED_OUTPUT = " >NUL 2>&1";
#else
const char *const OPENSSL_COMMAND = "timeout 60 openssl ";
const char *const DISCARDED_OUTPUT = " >/dev/null 2>&1";
#endif

// Runs openssl in the test's folder, which is the working directory while the RSA checks run; whether it succeeded.
bool RunOpenSSL(const std::string &arguments)
{
    std::string command = OPENSSL_COMMAND + arguments + DISCARDED_OUTPUT;
    return std::system(command.c_str()) == 0;
}

std::vector<std::byte> ReadFile(const std::string &name)
{
    std::vector<std::byte> bytes;
    std::FILE *file = std::fopen(PathOf(name).c_str(), "rb");
    if (file == nullptr)
        return bytes;
    std::byte piece[4096];
    for (size_t count = std::fread(piece, 1, sizeof(piece), file); count > 0; count = std::fread(piece, 1, sizeof(piece), file))
        bytes.insert(bytes.end(), piece, piece + count);
    std::fclose(file);
    return bytes;
}

bool WriteFile(const std::string &name, std::span<const std::byte> bytes)
{
    std::FILE *file = std::fopen(PathOf(name).c_str(), "wb");
    if (file == nullptr)
        return false;
    bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return std::fclose(file) == 0 && written;
}

std::vector<std::byte> BytesOfHex(std::string_view hex)
{
    std::vector<std::byte> bytes;
    for (size_t index = 0; index + 1 < hex.size(); index += 2)
        bytes.push_back(static_cast<std::byte>(std::stoi(std::string(hex.substr(index, 2)), nullptr, 16)));
    return bytes;
}

// The private key's modulus, from the "Modulus=HEX" line openssl prints.
std::vector<std::byte> ReadModulus()
{
    std::vector<std::byte> line = ReadFile("modulus.txt");
    std::string_view text(reinterpret_cast<const char *>(line.data()), line.size());
    size_t start = text.find('=');
    if (start == std::string_view::npos)
        return {};
    text.remove_prefix(start + 1);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.remove_suffix(1);
    return BytesOfHex(text);
}

// The keys, the message and openssl's signatures over it; false when openssl could not make one of them.
bool MakeFixtures()
{
    std::string bits = std::to_string(KEY_BITS);
    const std::string commands[] = {
        "genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:" + bits + " -out key.pem",
        "genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:" + bits + " -out other_key.pem",
        "pkey -in key.pem -pubout -out public_spki.pem",
        "pkey -in key.pem -pubout -outform DER -out public_spki.der",
        "rsa -in key.pem -RSAPublicKey_out -out public_pkcs1.pem",
        "rsa -in key.pem -RSAPublicKey_out -outform DER -out public_pkcs1.der",
        "rsa -in key.pem -noout -modulus -out modulus.txt",
        "pkey -in other_key.pem -pubout -outform DER -out other_spki.der",
        "genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out ec_key.pem",
        "pkey -in ec_key.pem -pubout -out ec_spki.pem",
        "dgst -sha256 -sign key.pem -out pkcs1_sha256.sig message.bin",
        "dgst -sha1 -sign key.pem -out pkcs1_sha1.sig message.bin",
        "dgst -sha256 -sign key.pem -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:32 -out pss_sha256.sig message.bin",
        "dgst -sha256 -sign key.pem -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:max -out pss_sha256_long_salt.sig message.bin",
        "dgst -sha1 -sign key.pem -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:20 -out pss_sha1.sig message.bin",
    };
    if (!WriteFile("message.bin", BytesOf(MESSAGE)))
        return false;
    for (const std::string &command : commands) {
        if (!RunOpenSSL(command)) {
            std::printf("crypto_host: openssl %s failed\n", command.c_str());
            return false;
        }
    }
    return true;
}

// Whether openssl decrypts the file with the key to the wanted bytes; options name the padding.
bool DecryptsTo(const std::string &name, const std::string &key, const std::string &options, std::span<const std::byte> wanted)
{
    std::filesystem::remove(folder / "decrypted.bin");
    if (!RunOpenSSL("pkeyutl -decrypt -inkey " + key + " " + options + " -in " + name + " -out decrypted.bin"))
        return false;
    return std::ranges::equal(ReadFile("decrypted.bin"), wanted);
}

std::string OAEPOptions(const std::string &hashName, std::string_view label)
{
    std::string options = "-pkeyopt rsa_padding_mode:oaep -pkeyopt rsa_oaep_md:" + hashName + " -pkeyopt rsa_mgf1_md:" + hashName;
    if (!label.empty())
        options += " -pkeyopt rsa_oaep_label:" + DescribeBytes(BytesOf(label));
    return options;
}

std::string Describe(rsa::Result result)
{
    return rsa::DescribeResult(result);
}

// --- Keys

// A key loads from each encoding openssl writes and from its numbers, with the same modulus length.
void TestKeyEncodings()
{
    for (const char *name : {"public_spki.der", "public_pkcs1.der", "public_spki.pem", "public_pkcs1.pem"}) {
        rsa::PublicKey key;
        rsa::Result loaded = key.Load(ReadFile(name));
        Check(std::string("RSA: a key loads from ") + name, Describe(loaded), "success");
        Check(std::string("RSA: the modulus length of ") + name, std::to_string(key.GetModulusBytes()), std::to_string(KEY_BYTES));
    }
    std::vector<std::byte> terminated = ReadFile("public_spki.pem");
    terminated.push_back(std::byte{0});
    rsa::PublicKey key;
    Check("RSA: PEM text with its terminating zero", Describe(key.Load(terminated)), "success");
    std::vector<std::byte> modulus = ReadModulus();
    Check("RSA: a key loads from its numbers", Describe(key.LoadNumbers(modulus, BytesOfHex("010001"))), "success");
    Check("RSA: the modulus length of the numbers", std::to_string(key.GetModulusBytes()), std::to_string(KEY_BYTES));
    std::vector<std::byte> padded(4, std::byte{0});
    padded.insert(padded.end(), modulus.begin(), modulus.end());
    Check("RSA: numbers with leading zeros", key.LoadNumbers(padded, BytesOfHex("00010001")) == rsa::Result::SUCCESS &&
                                                key.GetModulusBytes() == KEY_BYTES);
}

// What is not an RSA public key is refused, and leaves the key empty.
void TestMalformedKeys()
{
    std::vector<std::byte> der = ReadFile("public_spki.der");
    std::vector<std::byte> pem = ReadFile("public_spki.pem");
    rsa::PublicKey key;
    Check("RSA: no bytes", Describe(key.Load({})), "not an RSA public key that could be read");
    Check("RSA: half of a DER key", Describe(key.Load(std::span(der).first(der.size() / 2))), "not an RSA public key that could be read");
    std::vector<std::byte> changed = der;
    changed[1] ^= std::byte{0x40};
    Check("RSA: a DER key with a wrong length field", key.Load(changed) == rsa::Result::INVALID_KEY);
    std::vector<std::byte> garbage(300, std::byte{0xA5});
    Check("RSA: bytes that are no key", key.Load(garbage) == rsa::Result::INVALID_KEY);
    std::vector<std::byte> cutText(pem.begin(), pem.begin() + static_cast<ptrdiff_t>(pem.size() / 2));
    Check("RSA: half of a PEM key", key.Load(cutText) == rsa::Result::INVALID_KEY);
    std::vector<std::byte> brokenText = pem;
    brokenText[40] = std::byte{'!'};
    Check("RSA: PEM text with a character that is not base64", key.Load(brokenText) == rsa::Result::INVALID_KEY);
    Check("RSA: an elliptic-curve public key", key.Load(ReadFile("ec_spki.pem")) == rsa::Result::INVALID_KEY);
    Check("RSA: a private key", key.Load(ReadFile("key.pem")) == rsa::Result::INVALID_KEY);

    Check("RSA: a good key after the refused ones", key.Load(der) == rsa::Result::SUCCESS && key.IsLoaded());
    Check("RSA: a refused load empties the key", key.Load(garbage) == rsa::Result::INVALID_KEY && !key.IsLoaded() && key.GetModulusBytes() == 0);

    std::vector<std::byte> modulus = ReadModulus();
    std::vector<std::byte> even = modulus;
    even.back() &= std::byte{0xFE};
    Check("RSA: an even modulus", key.LoadNumbers(even, BytesOfHex("010001")) == rsa::Result::INVALID_KEY);
    Check("RSA: an even exponent", key.LoadNumbers(modulus, BytesOfHex("010000")) == rsa::Result::INVALID_KEY);
    Check("RSA: an exponent of one", key.LoadNumbers(modulus, BytesOfHex("01")) == rsa::Result::INVALID_KEY);
    Check("RSA: no modulus", key.LoadNumbers({}, BytesOfHex("010001")) == rsa::Result::INVALID_KEY);
    Check("RSA: no exponent", key.LoadNumbers(modulus, {}) == rsa::Result::INVALID_KEY);
    std::vector<std::byte> longest(rsa::MAXIMUM_MODULUS_BYTES, std::byte{0xC3});
    Check("RSA: a modulus of the largest size", key.LoadNumbers(longest, BytesOfHex("010001")) == rsa::Result::SUCCESS &&
                                                   key.GetModulusBytes() == rsa::MAXIMUM_MODULUS_BYTES);
    std::vector<std::byte> tooLong(rsa::MAXIMUM_MODULUS_BYTES + 1, std::byte{0xC3});
    Check("RSA: a modulus one byte too long", key.LoadNumbers(tooLong, BytesOfHex("010001")) == rsa::Result::INVALID_KEY && !key.IsLoaded());
}

// --- Signatures

// openssl's signatures over the message verify with the key however it was loaded.
void TestVerification()
{
    hash::SHA256Digest sha256 = hash::HashBytesSHA256(MESSAGE);
    hash::SHA1Digest sha1 = hash::HashBytesSHA1(BytesOf(MESSAGE));
    rsa::PublicKey key;
    Check("RSA: the key for verification", Describe(key.Load(ReadFile("public_spki.der"))), "success");
    Check("RSA: a PKCS #1 v1.5 signature, SHA-256", Describe(key.VerifyPKCS1(rsa::Hash::SHA256, sha256, ReadFile("pkcs1_sha256.sig"))), "success");
    Check("RSA: a PKCS #1 v1.5 signature, SHA-1", Describe(key.VerifyPKCS1(rsa::Hash::SHA1, sha1, ReadFile("pkcs1_sha1.sig"))), "success");
    Check("RSA: a PSS signature, SHA-256", Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, ReadFile("pss_sha256.sig"))), "success");
    Check("RSA: a PSS signature with the longest salt", Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, ReadFile("pss_sha256_long_salt.sig"))),
          "success");
    Check("RSA: a PSS signature, SHA-1", Describe(key.VerifyPSS(rsa::Hash::SHA1, sha1, ReadFile("pss_sha1.sig"))), "success");

    rsa::PublicKey fromNumbers;
    Check("RSA: signatures verify with a key from its numbers",
          fromNumbers.LoadNumbers(ReadModulus(), BytesOfHex("010001")) == rsa::Result::SUCCESS &&
              fromNumbers.VerifyPKCS1(rsa::Hash::SHA256, sha256, ReadFile("pkcs1_sha256.sig")) == rsa::Result::SUCCESS &&
              fromNumbers.VerifyPSS(rsa::Hash::SHA256, sha256, ReadFile("pss_sha256.sig")) == rsa::Result::SUCCESS);
    rsa::PublicKey moved = std::move(key);
    Check("RSA: a moved key verifies", Describe(moved.VerifyPSS(rsa::Hash::SHA256, sha256, ReadFile("pss_sha256.sig"))), "success");
    Check("RSA: the key moved from holds nothing", Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, ReadFile("pss_sha256.sig"))),
          "no key is loaded");
}

// A signature that is not this key's over this digest is refused, whichever part is wrong.
void TestRefusedSignatures()
{
    const std::string invalid = Describe(rsa::Result::SIGNATURE_INVALID);
    hash::SHA256Digest sha256 = hash::HashBytesSHA256(MESSAGE);
    hash::SHA1Digest sha1 = hash::HashBytesSHA1(BytesOf(MESSAGE));
    std::vector<std::byte> pkcs1 = ReadFile("pkcs1_sha256.sig");
    std::vector<std::byte> pss = ReadFile("pss_sha256.sig");
    rsa::PublicKey key;
    rsa::PublicKey otherKey;
    Check("RSA: the keys for the refused signatures",
          key.Load(ReadFile("public_spki.der")) == rsa::Result::SUCCESS && otherKey.Load(ReadFile("other_spki.der")) == rsa::Result::SUCCESS);

    Check("RSA: another key, PKCS #1 v1.5", Describe(otherKey.VerifyPKCS1(rsa::Hash::SHA256, sha256, pkcs1)), invalid);
    Check("RSA: another key, PSS", Describe(otherKey.VerifyPSS(rsa::Hash::SHA256, sha256, pss)), invalid);
    hash::SHA256Digest otherDigest = hash::HashBytesSHA256("The quick brown fox jumps over the lazy cog");
    Check("RSA: another message, PKCS #1 v1.5", Describe(key.VerifyPKCS1(rsa::Hash::SHA256, otherDigest, pkcs1)), invalid);
    Check("RSA: another message, PSS", Describe(key.VerifyPSS(rsa::Hash::SHA256, otherDigest, pss)), invalid);
    for (size_t position : {size_t{0}, KEY_BYTES / 2, KEY_BYTES - 1}) {
        std::vector<std::byte> changed = pkcs1;
        changed[position] ^= std::byte{1};
        Check("RSA: a PKCS #1 v1.5 signature with a bit changed in byte " + std::to_string(position),
              Describe(key.VerifyPKCS1(rsa::Hash::SHA256, sha256, changed)), invalid);
        changed = pss;
        changed[position] ^= std::byte{1};
        Check("RSA: a PSS signature with a bit changed in byte " + std::to_string(position),
              Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, changed)), invalid);
    }
    Check("RSA: a PSS signature as PKCS #1 v1.5", Describe(key.VerifyPKCS1(rsa::Hash::SHA256, sha256, pss)), invalid);
    Check("RSA: a PKCS #1 v1.5 signature as PSS", Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, pkcs1)), invalid);
    Check("RSA: a SHA-256 signature checked as SHA-1", Describe(key.VerifyPKCS1(rsa::Hash::SHA1, sha1, pkcs1)), invalid);
    Check("RSA: a signature cut short", Describe(key.VerifyPKCS1(rsa::Hash::SHA256, sha256, std::span(pkcs1).first(KEY_BYTES - 1))), invalid);
    Check("RSA: a PSS signature cut short", Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, std::span(pss).first(KEY_BYTES - 1))), invalid);
    std::vector<std::byte> extended = pkcs1;
    extended.push_back(std::byte{0});
    Check("RSA: a signature with a byte added", Describe(key.VerifyPKCS1(rsa::Hash::SHA256, sha256, extended)), invalid);
    Check("RSA: no signature", Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, {})), invalid);
    std::vector<std::byte> aboveModulus(KEY_BYTES, std::byte{0xFF});
    Check("RSA: a signature not below the modulus, PKCS #1 v1.5", Describe(key.VerifyPKCS1(rsa::Hash::SHA256, sha256, aboveModulus)), invalid);
    Check("RSA: a signature not below the modulus, PSS", Describe(key.VerifyPSS(rsa::Hash::SHA256, sha256, aboveModulus)), invalid);

    const std::string wrongDigest = Describe(rsa::Result::INVALID_ARGUMENT);
    Check("RSA: a SHA-1 digest given as SHA-256", Describe(key.VerifyPKCS1(rsa::Hash::SHA256, sha1, pkcs1)), wrongDigest);
    Check("RSA: a digest cut short, PSS", Describe(key.VerifyPSS(rsa::Hash::SHA256, std::span(sha256).first(31), pss)), wrongDigest);
    rsa::PublicKey empty;
    Check("RSA: verification without a key", empty.VerifyPKCS1(rsa::Hash::SHA256, sha256, pkcs1) == rsa::Result::NO_KEY &&
                                                empty.VerifyPSS(rsa::Hash::SHA256, sha256, pss) == rsa::Result::NO_KEY);
}

// --- Encryption

// openssl decrypts with the private key what XODK encrypted with the public one, and only with the same label and
// key.
void TestOAEP()
{
    rsa::PublicKey key;
    Check("RSA: the key for OAEP", Describe(key.Load(ReadFile("public_spki.pem"))), "success");
    std::array<std::byte, KEY_BYTES> sealed;
    size_t written = 0;

    rsa::Result result = key.EncryptOAEP(rsa::Hash::SHA256, {}, BytesOf(MESSAGE), sealed, &written);
    Check("RSA: OAEP with SHA-256", result == rsa::Result::SUCCESS && written == KEY_BYTES && WriteFile("oaep_sha256.bin", sealed));
    Check("RSA: openssl decrypts OAEP with SHA-256", DecryptsTo("oaep_sha256.bin", "key.pem", OAEPOptions("sha256", {}), BytesOf(MESSAGE)));
    Check("RSA: another key does not decrypt it", !DecryptsTo("oaep_sha256.bin", "other_key.pem", OAEPOptions("sha256", {}), BytesOf(MESSAGE)));
    Check("RSA: a label where none was given does not decrypt it",
          !DecryptsTo("oaep_sha256.bin", "key.pem", OAEPOptions("sha256", LABEL), BytesOf(MESSAGE)));
    Check("RSA: SHA-1 does not decrypt what SHA-256 padded", !DecryptsTo("oaep_sha256.bin", "key.pem", OAEPOptions("sha1", {}), BytesOf(MESSAGE)));

    std::array<std::byte, KEY_BYTES> again;
    result = key.EncryptOAEP(rsa::Hash::SHA256, {}, BytesOf(MESSAGE), again, &written);
    Check("RSA: a second OAEP encryption differs", result == rsa::Result::SUCCESS && sealed != again);

    result = key.EncryptOAEP(rsa::Hash::SHA256, BytesOf(LABEL), BytesOf(MESSAGE), sealed, &written);
    Check("RSA: OAEP with a label", result == rsa::Result::SUCCESS && written == KEY_BYTES && WriteFile("oaep_label.bin", sealed));
    Check("RSA: openssl decrypts OAEP with the label", DecryptsTo("oaep_label.bin", "key.pem", OAEPOptions("sha256", LABEL), BytesOf(MESSAGE)));
    Check("RSA: another label does not decrypt it", !DecryptsTo("oaep_label.bin", "key.pem", OAEPOptions("sha256", OTHER_LABEL), BytesOf(MESSAGE)));
    Check("RSA: no label does not decrypt it", !DecryptsTo("oaep_label.bin", "key.pem", OAEPOptions("sha256", {}), BytesOf(MESSAGE)));

    result = key.EncryptOAEP(rsa::Hash::SHA1, {}, BytesOf(MESSAGE), sealed, &written);
    Check("RSA: OAEP with SHA-1", result == rsa::Result::SUCCESS && written == KEY_BYTES && WriteFile("oaep_sha1.bin", sealed));
    Check("RSA: openssl decrypts OAEP with SHA-1", DecryptsTo("oaep_sha1.bin", "key.pem", OAEPOptions("sha1", {}), BytesOf(MESSAGE)));

    // 2048 bits less two SHA-256 digests and two bytes, and the same for SHA-1.
    Check("RSA: the longest OAEP message", std::to_string(key.GetMaximumOAEPMessageBytes(rsa::Hash::SHA256)) + " and " +
                                               std::to_string(key.GetMaximumOAEPMessageBytes(rsa::Hash::SHA1)),
          "190 and 214");
    std::vector<std::byte> longest(key.GetMaximumOAEPMessageBytes(rsa::Hash::SHA256) + 1, std::byte{0x5A});
    result = key.EncryptOAEP(rsa::Hash::SHA256, {}, std::span(longest).first(longest.size() - 1), sealed, &written);
    Check("RSA: OAEP of the longest message", result == rsa::Result::SUCCESS && WriteFile("oaep_longest.bin", sealed));
    Check("RSA: openssl decrypts the longest message",
          DecryptsTo("oaep_longest.bin", "key.pem", OAEPOptions("sha256", {}), std::span(longest).first(longest.size() - 1)));
    written = 1;
    result = key.EncryptOAEP(rsa::Hash::SHA256, {}, longest, sealed, &written);
    Check("RSA: an OAEP message one byte too long", Describe(result), "the message is too long for the key");
    Check("RSA: a refused encryption writes nothing", written == 0);
    result = key.EncryptOAEP(rsa::Hash::SHA256, {}, {}, sealed, &written);
    Check("RSA: OAEP of an empty message", result == rsa::Result::SUCCESS && WriteFile("oaep_empty.bin", sealed));
    Check("RSA: openssl decrypts the empty message", DecryptsTo("oaep_empty.bin", "key.pem", OAEPOptions("sha256", {}), {}));

    written = 1;
    result = key.EncryptOAEP(rsa::Hash::SHA256, {}, BytesOf(MESSAGE), std::span(sealed).first(KEY_BYTES - 1), &written);
    Check("RSA: an OAEP output one byte short", Describe(result), "the output is shorter than the key's modulus");
    Check("RSA: a short output gets nothing", written == 0);
    std::array<std::byte, KEY_BYTES + 16> roomy;
    roomy.fill(std::byte{0xEE});
    result = key.EncryptOAEP(rsa::Hash::SHA256, {}, BytesOf(MESSAGE), roomy, &written);
    Check("RSA: a longer output keeps its tail", result == rsa::Result::SUCCESS && written == KEY_BYTES &&
                                                    std::ranges::all_of(std::span(roomy).subspan(KEY_BYTES), [](std::byte value) {
                                                        return value == std::byte{0xEE};
                                                    }));

    SetRandomFailure(true);
    written = 1;
    result = key.EncryptOAEP(rsa::Hash::SHA256, {}, BytesOf(MESSAGE), sealed, &written);
    Check("RSA: OAEP without random bytes", Describe(result), "the random generator could not be seeded");
    Check("RSA: no random bytes, nothing written", written == 0);
    result = key.EncryptPKCS1(BytesOf(MESSAGE), sealed, &written);
    Check("RSA: PKCS #1 v1.5 encryption without random bytes", Describe(result), "the random generator could not be seeded");
    SetRandomFailure(false);

    rsa::PublicKey empty;
    Check("RSA: encryption without a key", empty.EncryptOAEP(rsa::Hash::SHA256, {}, BytesOf(MESSAGE), sealed, &written) == rsa::Result::NO_KEY &&
                                              empty.EncryptPKCS1(BytesOf(MESSAGE), sealed, &written) == rsa::Result::NO_KEY &&
                                              empty.GetMaximumOAEPMessageBytes(rsa::Hash::SHA256) == 0 && empty.GetMaximumPKCS1MessageBytes() == 0);
}

void TestPKCS1Encryption()
{
    rsa::PublicKey key;
    Check("RSA: the key for PKCS #1 v1.5 encryption", Describe(key.Load(ReadFile("public_pkcs1.der"))), "success");
    std::array<std::byte, KEY_BYTES> sealed;
    size_t written = 0;
    const std::string options = "-pkeyopt rsa_padding_mode:pkcs1";
    rsa::Result result = key.EncryptPKCS1(BytesOf(MESSAGE), sealed, &written);
    Check("RSA: PKCS #1 v1.5 encryption", result == rsa::Result::SUCCESS && written == KEY_BYTES && WriteFile("pkcs1.bin", sealed));
    Check("RSA: openssl decrypts PKCS #1 v1.5", DecryptsTo("pkcs1.bin", "key.pem", options, BytesOf(MESSAGE)));
    Check("RSA: another key does not decrypt PKCS #1 v1.5", !DecryptsTo("pkcs1.bin", "other_key.pem", options, BytesOf(MESSAGE)));
    Check("RSA: OAEP does not decrypt PKCS #1 v1.5", !DecryptsTo("pkcs1.bin", "key.pem", OAEPOptions("sha256", {}), BytesOf(MESSAGE)));
    Check("RSA: the longest PKCS #1 v1.5 message", std::to_string(key.GetMaximumPKCS1MessageBytes()), "245");
    std::vector<std::byte> longest(key.GetMaximumPKCS1MessageBytes() + 1, std::byte{0x3C});
    result = key.EncryptPKCS1(std::span(longest).first(longest.size() - 1), sealed, &written);
    Check("RSA: PKCS #1 v1.5 of the longest message", result == rsa::Result::SUCCESS && WriteFile("pkcs1_longest.bin", sealed));
    Check("RSA: openssl decrypts the longest PKCS #1 v1.5 message",
          DecryptsTo("pkcs1_longest.bin", "key.pem", options, std::span(longest).first(longest.size() - 1)));
    written = 1;
    Check("RSA: a PKCS #1 v1.5 message one byte too long", Describe(key.EncryptPKCS1(longest, sealed, &written)),
          "the message is too long for the key");
    Check("RSA: a PKCS #1 v1.5 output one byte short",
          Describe(key.EncryptPKCS1(BytesOf(MESSAGE), std::span(sealed).first(KEY_BYTES - 1), &written)),
          "the output is shorter than the key's modulus");
    Check("RSA: the refused PKCS #1 v1.5 encryptions write nothing", written == 0);
}

// --- The C API

void TestRSAFromC()
{
    std::vector<std::byte> pem = ReadFile("public_spki.pem");
    std::vector<std::byte> signature = ReadFile("pss_sha256.sig");
    std::vector<std::byte> oldSignature = ReadFile("pkcs1_sha1.sig");
    std::vector<std::byte> modulus = ReadModulus();
    hash::SHA256Digest sha256 = hash::HashBytesSHA256(MESSAGE);
    hash::SHA1Digest sha1 = hash::HashBytesSHA1(BytesOf(MESSAGE));
    const uint8_t exponent[] = {1, 0, 1};

    xodk_rsa_public_key *key = xodk_rsa_public_key_create();
    Check("C: an RSA key starts empty", key != nullptr && !xodk_rsa_public_key_is_loaded(key) && xodk_rsa_public_key_get_modulus_bytes(key) == 0);
    Check("C: a key that is none", xodk_rsa_describe_result(xodk_rsa_public_key_load(key, "no key", 6)), "not an RSA public key that could be read");
    Check("C: an RSA key loads", xodk_rsa_public_key_load(key, pem.data(), pem.size()) == XODK_RSA_SUCCESS && xodk_rsa_public_key_is_loaded(key) &&
                                    xodk_rsa_public_key_get_modulus_bytes(key) == KEY_BYTES);
    Check("C: a PSS signature",
          xodk_rsa_describe_result(xodk_rsa_public_key_verify_pss(key, XODK_RSA_HASH_SHA256, sha256.data(), sha256.size(), signature.data(),
                                                                  signature.size())),
          "success");
    Check("C: a PKCS #1 v1.5 signature, SHA-1",
          xodk_rsa_describe_result(xodk_rsa_public_key_verify_pkcs1(key, XODK_RSA_HASH_SHA1, sha1.data(), sha1.size(), oldSignature.data(),
                                                                    oldSignature.size())),
          "success");
    signature[10] ^= std::byte{0x80};
    Check("C: a changed signature",
          xodk_rsa_public_key_verify_pss(key, XODK_RSA_HASH_SHA256, sha256.data(), sha256.size(), signature.data(), signature.size()) ==
              XODK_RSA_SIGNATURE_INVALID);

    Check("C: an RSA key from its numbers",
          xodk_rsa_public_key_load_numbers(key, modulus.data(), modulus.size(), exponent, sizeof(exponent)) == XODK_RSA_SUCCESS);
    Check("C: the longest messages", xodk_rsa_public_key_get_maximum_oaep_message_bytes(key, XODK_RSA_HASH_SHA1) == 214 &&
                                        xodk_rsa_public_key_get_maximum_pkcs1_message_bytes(key) == 245);
    uint8_t sealed[XODK_RSA_MAXIMUM_MODULUS_BYTES];
    size_t written = 0;
    xodk_rsa_result result = xodk_rsa_public_key_encrypt_oaep(key, XODK_RSA_HASH_SHA256, LABEL.data(), LABEL.size(), MESSAGE.data(), MESSAGE.size(),
                                                              sealed, sizeof(sealed), &written);
    Check("C: OAEP with a label", result == XODK_RSA_SUCCESS && written == KEY_BYTES &&
                                     WriteFile("c_oaep.bin", std::as_bytes(std::span(sealed, written))));
    Check("C: openssl decrypts OAEP with the label", DecryptsTo("c_oaep.bin", "key.pem", OAEPOptions("sha256", LABEL), BytesOf(MESSAGE)));
    result = xodk_rsa_public_key_encrypt_pkcs1(key, MESSAGE.data(), MESSAGE.size(), sealed, sizeof(sealed), &written);
    Check("C: PKCS #1 v1.5 encryption", result == XODK_RSA_SUCCESS && written == KEY_BYTES &&
                                           WriteFile("c_pkcs1.bin", std::as_bytes(std::span(sealed, written))));
    Check("C: openssl decrypts PKCS #1 v1.5", DecryptsTo("c_pkcs1.bin", "key.pem", "-pkeyopt rsa_padding_mode:pkcs1", BytesOf(MESSAGE)));
    result = xodk_rsa_public_key_encrypt_oaep(key, XODK_RSA_HASH_SHA256, nullptr, 0, MESSAGE.data(), MESSAGE.size(), sealed, KEY_BYTES - 1, &written);
    Check("C: an output one byte short", result == XODK_RSA_BUFFER_TOO_SMALL && written == 0);
    xodk_rsa_public_key_destroy(key);
}

}  // namespace

void TestRSA()
{
    folder = std::filesystem::temp_directory_path() / ("xodk_crypto_host_rsa_" + std::to_string(getpid()));
    std::filesystem::create_directories(folder);
    std::filesystem::path startFolder = std::filesystem::current_path();
    std::filesystem::current_path(folder);
    bool made = MakeFixtures();
    Check("RSA: openssl makes the keys and signatures", made);
    if (made) {
        TestKeyEncodings();
        TestMalformedKeys();
        TestVerification();
        TestRefusedSignatures();
        TestOAEP();
        TestPKCS1Encryption();
        TestRSAFromC();
    }
    std::filesystem::current_path(startFolder);
    std::filesystem::remove_all(folder);
}

}  // namespace tests::crypto_host
