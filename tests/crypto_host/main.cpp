// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The crypto area on the build machine (src/crypto): SHA-256 gives FIPS 180-4's example digests, the same digest
// however the data is split into pieces, a file's digest as Python's hashlib computes it, and digests as hex text both
// ways; the C API reaches the same code; an HMAC and the block ciphers take no memory from the heap. RSA's checks are
// in rsa_checks.cpp. Each check prints "crypto_host: PASS name" or "crypto_host: FAIL name" with what
// it got; the exit status is the number of failures.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <string>
#include <unistd.h>
#include <vector>
#include <xodk/crypto/bignum.h>
#include <xodk/crypto/bignum.hpp>
#include <xodk/crypto/cipher.h>
#include <xodk/crypto/cipher.hpp>
#include <xodk/crypto/hash.h>
#include <xodk/crypto/hash.hpp>

#include "checks.hpp"

using namespace xodk::crypto;
using namespace tests::crypto_host;

namespace {

int failures = 0;

// How often the process took memory from the heap: through operator new, and through the C library's malloc and
// calloc, which the Makefile has the linker route here (--wrap), so that what Mbed TLS allocates counts as well.
size_t allocationCount = 0;

}  // namespace

extern "C" void *__real_malloc(size_t size);
extern "C" void *__real_calloc(size_t count, size_t size);

extern "C" void *__wrap_malloc(size_t size)
{
    allocationCount++;
    return __real_malloc(size);
}

extern "C" void *__wrap_calloc(size_t count, size_t size)
{
    allocationCount++;
    return __real_calloc(count, size);
}

void *operator new(size_t size)
{
    void *memory = __wrap_malloc(size != 0 ? size : 1);
    if (memory == nullptr)
        throw std::bad_alloc();
    return memory;
}

void operator delete(void *memory) noexcept
{
    std::free(memory);
}

void operator delete(void *memory, size_t) noexcept
{
    std::free(memory);
}

namespace tests::crypto_host {

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    if (got == wanted) {
        std::printf("crypto_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("crypto_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

}  // namespace tests::crypto_host

namespace {

// Test data that is not a repeat of a short pattern: a linear congruential sequence.
std::vector<std::byte> MakeData(size_t size)
{
    std::vector<std::byte> data(size);
    uint32_t value = 12345;
    for (std::byte &item : data) {
        value = value * 1103515245 + 12345;
        item = static_cast<std::byte>(value >> 16);
    }
    return data;
}

// --- SHA-256

void TestKnownDigests()
{
    // FIPS 180-4's examples (NIST's "Examples with Intermediate Values", SHA-256).
    Check("SHA-256 of nothing", hash::FormatDigestHex(hash::HashBytesSHA256("")),
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    Check("SHA-256 of abc", hash::FormatDigestHex(hash::HashBytesSHA256("abc")),
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    Check("SHA-256 of two blocks", hash::FormatDigestHex(hash::HashBytesSHA256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    hash::SHA256Hash million;
    std::string thousand(1000, 'a');
    for (int count = 0; count < 1000; count++)
        million.AddBytes(std::as_bytes(std::span(thousand)));
    Check("SHA-256 of a million a's in pieces", hash::FormatDigestHex(million.FinishDigest()),
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    million.AddBytes(std::as_bytes(std::span(std::string_view("abc"))));
    Check("a hash starts over after FinishDigest", hash::FormatDigestHex(million.FinishDigest()),
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

void TestPieces()
{
    std::vector<std::byte> data = MakeData(100000);
    hash::SHA256Digest whole = hash::HashBytesSHA256(data);
    bool same = true;
    for (size_t pieceSize : {1u, 63u, 64u, 65u, 4096u, 99999u}) {
        hash::SHA256Hash pieces;
        for (size_t start = 0; start < data.size(); start += pieceSize)
            pieces.AddBytes(std::span(data).subspan(start, std::min(pieceSize, data.size() - start)));
        same = same && pieces.FinishDigest() == whole;
    }
    Check("the same digest however the data is split", same);
    hash::SHA256Hash copied;
    copied.AddBytes(std::span(data).first(500));
    hash::SHA256Hash copy = copied;
    copy.AddBytes(std::span(data).subspan(500));
    Check("a copied hash carries on", copy.FinishDigest() == whole);
}

void TestFile()
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / ("xodk_crypto_host_" + std::to_string(getpid()));
    std::filesystem::create_directories(folder);
    std::filesystem::path path = folder / "data.bin";
    std::vector<std::byte> data = MakeData(3 * 1024 * 1024 + 17);
    std::FILE *file = std::fopen(path.string().c_str(), "wb");
    bool written = file != nullptr && std::fwrite(data.data(), 1, data.size(), file) == data.size();
    if (file != nullptr)
        std::fclose(file);
    Check("the test file is written", written);

    hash::SHA256Digest digest;
    hash::Result result = hash::HashFileSHA256(path.string().c_str(), &digest);
    Check("HashFileSHA256 reads the file", hash::DescribeResult(result), "success");
    Check("a file's digest is its bytes' digest", digest == hash::HashBytesSHA256(data));
    std::string command = "python3 -I -c \"import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest())\" " + path.string();
    std::string python;
    if (std::FILE *pipe = popen(command.c_str(), "r"); pipe != nullptr) {
        char line[128] = {};
        if (std::fgets(line, sizeof(line), pipe) != nullptr)
            python = std::string(line).substr(0, 64);
        pclose(pipe);
    }
    Check("a file's digest is Python hashlib's", hash::FormatDigestHex(digest), python);
    result = hash::HashFileSHA256((folder / "missing.bin").string().c_str(), &digest);
    Check("a missing file", hash::DescribeResult(result), hash::DescribeResult(hash::Result::FILE_NOT_FOUND));
    Check("a missing file's digest is zeros", digest == hash::SHA256Digest{});
    std::filesystem::remove_all(folder);
}

// --- Digests as text

void TestHex()
{
    constexpr std::string_view ABC = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    hash::SHA256Digest digest;
    Check("hex reads back", hash::ParseDigestHex(ABC, &digest) && digest == hash::HashBytesSHA256("abc"));
    Check("GitHub's sha256: prefix", hash::ParseDigestHex("sha256:" + std::string(ABC), &digest) && digest == hash::HashBytesSHA256("abc"));
    std::string upper(ABC);
    for (char &character : upper)
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    Check("upper-case hex", hash::ParseDigestHex(upper, &digest) && digest == hash::HashBytesSHA256("abc"));
    hash::SHA256Digest untouched = digest;
    Check("too short", !hash::ParseDigestHex(ABC.substr(1), &digest) && digest == untouched);
    Check("too long", !hash::ParseDigestHex(std::string(ABC) + "0", &digest) && digest == untouched);
    Check("not hex", !hash::ParseDigestHex("x" + std::string(ABC.substr(1)), &digest) && digest == untouched);
    Check("another algorithm's prefix", !hash::ParseDigestHex("sha512:" + std::string(ABC), &digest));
}

// --- SHA-1, MD5 and HMAC

std::span<const std::byte> BytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text));
}

// The digests of FIPS 180 and RFC 1321's examples.
void TestOlderHashes()
{
    Check("SHA-1 of abc", hash::FormatDigestHex(hash::HashBytesSHA1(BytesOf("abc"))), "a9993e364706816aba3e25717850c26c9cd0d89d");
    Check("SHA-1 of nothing", hash::FormatDigestHex(hash::HashBytesSHA1({})), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    Check("MD5 of abc", hash::FormatDigestHex(hash::HashBytesMD5(BytesOf("abc"))), "900150983cd24fb0d6963f7d28e17f72");
    Check("MD5 of nothing", hash::FormatDigestHex(hash::HashBytesMD5({})), "d41d8cd98f00b204e9800998ecf8427e");
}

// RFC 2202's and RFC 4231's test cases 2 (a short key) and 6 (a key longer than the hash's block).
void TestHMAC()
{
    std::string_view key = "Jefe";
    std::string_view data = "what do ya want for nothing?";
    Check("HMAC-SHA-256, a short key", hash::FormatDigestHex(hash::ComputeHMACSHA256(BytesOf(key), BytesOf(data))),
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    Check("HMAC-SHA-1, a short key", hash::FormatDigestHex(hash::ComputeHMACSHA1(BytesOf(key), BytesOf(data))),
          "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
    Check("HMAC-MD5, a short key", hash::FormatDigestHex(hash::ComputeHMACMD5(BytesOf(key), BytesOf(data))), "750c783e6ab0b503eaa86e310a5db738");
    std::string_view longData = "Test Using Larger Than Block-Size Key - Hash Key First";
    std::string longKey(131, '\xaa');
    Check("HMAC-SHA-256, a key longer than a block", hash::FormatDigestHex(hash::ComputeHMACSHA256(BytesOf(longKey), BytesOf(longData))),
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    longKey.resize(80);
    Check("HMAC-SHA-1, a key longer than a block", hash::FormatDigestHex(hash::ComputeHMACSHA1(BytesOf(longKey), BytesOf(longData))),
          "aa4ae5e15272d00e95705637ce8a3b55ed402112");
    Check("HMAC-MD5, a key longer than a block", hash::FormatDigestHex(hash::ComputeHMACMD5(BytesOf(longKey), BytesOf(longData))),
          "6b1ab7fe4bd7bf8f0b62e6ce61b9d0cd");
}

// --- Ciphers and big numbers

namespace cipher = xodk::crypto::cipher;
namespace bignum = xodk::crypto::bignum;

// The bytes of hex text.
std::vector<std::byte> BytesOfHex(std::string_view hex)
{
    std::vector<std::byte> bytes;
    for (size_t index = 0; index + 1 < hex.size(); index += 2)
        bytes.push_back(static_cast<std::byte>(std::stoi(std::string(hex.substr(index, 2)), nullptr, 16)));
    return bytes;
}

// FIPS 81's DES example, and triple DES and CBC against OpenSSL's output for the same keys.
void TestBlockCiphers()
{
    std::vector<std::byte> desKey = BytesOfHex("0123456789abcdef");
    std::vector<std::byte> tripleKey = BytesOfHex("0123456789abcdef23456789abcdef01456789abcdef0123");
    std::vector<std::byte> start = BytesOfHex("fedcba9876543210");
    std::string_view message = "Now is the time for all ";
    std::vector<std::byte> output(message.size());
    bool done = cipher::EncryptBlocks(cipher::BlockCipher::DES, desKey, {}, BytesOf(message), output);
    Check("DES in ECB mode", done ? hash::FormatDigestHex(output) : "refused", "3fa40e8a984d48156a271787ab8883f9893d51ec4b563b53");
    done = cipher::EncryptBlocks(cipher::BlockCipher::DES, desKey, start, BytesOf(message), output);
    Check("DES in CBC mode", done ? hash::FormatDigestHex(output) : "refused", "7f81654121dbd4cfa8e9884f76722acd09e7e3e93a78323e");
    done = cipher::EncryptBlocks(cipher::BlockCipher::TRIPLE_DES, tripleKey, {}, BytesOf(message), output);
    Check("triple DES in ECB mode", done ? hash::FormatDigestHex(output) : "refused", "314f8327fa7a09a84362760cc13ba7daff55c5f80faaac45");
    done = cipher::EncryptBlocks(cipher::BlockCipher::TRIPLE_DES, tripleKey, start, BytesOf(message), output);
    Check("triple DES in CBC mode", done ? hash::FormatDigestHex(output) : "refused", "521aa2041b4963af4f5390823188b5a62e765f4b9bcef207");
    done = cipher::DecryptBlocks(cipher::BlockCipher::TRIPLE_DES, tripleKey, start, output, output);
    Check("triple DES decrypts in place", done && std::ranges::equal(output, BytesOf(message)));
    std::vector<std::byte> untouched = output;
    Check("a part of a block is refused", !cipher::EncryptBlocks(cipher::BlockCipher::DES, desKey, {}, BytesOf(message.substr(1)), output) &&
                                             output == untouched);
    Check("a key of the other cipher's length is refused", !cipher::EncryptBlocks(cipher::BlockCipher::DES, tripleKey, {}, BytesOf(message), output) &&
                                                               !cipher::EncryptBlocks(cipher::BlockCipher::TRIPLE_DES, desKey, {}, BytesOf(message), output));
    Check("a short output is refused",
          !cipher::EncryptBlocks(cipher::BlockCipher::DES, desKey, {}, BytesOf(message), std::span(output).first(output.size() - 1)));
    // Parity changes a byte's lowest bit only, and only where the other seven hold an even number of ones.
    std::vector<std::byte> parityKey = BytesOfHex("000102030607fefe10117f80");
    cipher::SetDESOddParity(parityKey);
    Check("DES odd parity", hash::FormatDigestHex(parityKey), "010102020707fefe10107f80");
}

// RC4's widely published examples, in one call and in pieces.
void TestRC4()
{
    std::string_view message = "Plaintext";
    std::vector<std::byte> output(message.size());
    cipher::RC4Stream whole(BytesOf("Key"));
    whole.Process(BytesOf(message), output);
    Check("RC4 of Plaintext under Key", hash::FormatDigestHex(output), "bbf316e8d940af0ad3");
    cipher::RC4Stream pieces(BytesOf("Key"));
    pieces.Process(BytesOf(message.substr(0, 4)), output);
    pieces.Process(BytesOf(message.substr(4)), std::span(output).subspan(4));
    Check("RC4 in pieces", hash::FormatDigestHex(output), "bbf316e8d940af0ad3");
    cipher::RC4Stream back(BytesOf("Key"));
    back.Process(output, output);
    Check("RC4 decrypts in place", std::ranges::equal(output, BytesOf(message)));
    std::string_view attack = "Attack at dawn";
    output.resize(attack.size());
    cipher::RC4Stream secret(BytesOf("Secret"));
    secret.Process(BytesOf(attack), output);
    Check("RC4 of Attack at dawn under Secret", hash::FormatDigestHex(output), "45a01f645fc35b383552544b9bf5");
}

// A small power by hand, and a 1024-bit one against Python's pow().
void TestModularPower()
{
    std::byte small[1] = {};
    bool done = bignum::ComputeModularPower(BytesOfHex("04"), BytesOfHex("0d"), BytesOfHex("01f1"), std::span(small, 0));
    Check("a result of another length is refused", !done);
    std::byte padded[2] = {};
    done = bignum::ComputeModularPower(BytesOfHex("04"), BytesOfHex("0d"), BytesOfHex("01f1"), padded);
    Check("4 ^ 13 mod 497", done ? hash::FormatDigestHex(padded) : "refused", "01bd");
    std::string baseHex;
    std::string exponentHex;
    for (int repeat = 0; repeat < 16; repeat++)
        baseHex += "0123456789abcdef";
    for (int repeat = 0; repeat < 8; repeat++)
        exponentHex += "fedcba9876543210";
    std::string modulusHex(254, 'f');
    modulusHex += "61";
    std::vector<std::byte> result(128);
    done = bignum::ComputeModularPower(BytesOfHex(baseHex), BytesOfHex(exponentHex), BytesOfHex(modulusHex), result);
    Check("a 1024-bit power", done ? hash::FormatDigestHex(result) : "refused",
          "0cd9956672a37ff80722b5f8eae638c50e8be5e9ddbf100e5d73c66a9dee7afa42c25c7b8e88eeb91f3e3771b1ad43c499ceb828ac85532832a7338bfb74cd6e"
          "cf4ddc830e5edd58515ed659b6be83796447bd9367cb5b48024b77caa0309a6e872ed52497af7c9a4b40a72f7782a14af7b6521485d190ffc6181e5b0a36fc4f");
    Check("an even modulus is refused", !bignum::ComputeModularPower(BytesOfHex("04"), BytesOfHex("0d"), BytesOfHex("01f0"), padded));
}

// The C twins give what the C++ calls give.
void TestCipherCApi()
{
    std::vector<std::byte> tripleKey = BytesOfHex("0123456789abcdef23456789abcdef01456789abcdef0123");
    std::vector<std::byte> start = BytesOfHex("fedcba9876543210");
    char message[] = "Now is the time for all ";
    uint8_t output[24];
    bool done = xodk_cipher_encrypt_blocks(XODK_CIPHER_TRIPLE_DES, tripleKey.data(), tripleKey.size(), start.data(), message, 24, output);
    Check("C: triple DES in CBC mode", done ? hash::FormatDigestHex(std::as_bytes(std::span(output))) : "refused",
          "521aa2041b4963af4f5390823188b5a62e765f4b9bcef207");
    done = xodk_cipher_decrypt_blocks(XODK_CIPHER_TRIPLE_DES, tripleKey.data(), tripleKey.size(), start.data(), output, 24, output);
    Check("C: triple DES decrypts", done && std::equal(output, output + 24, reinterpret_cast<const uint8_t *>(message)));
    xodk_cipher_rc4 *stream = xodk_cipher_rc4_create("Key", 3);
    xodk_cipher_rc4_process(stream, "Plaintext", 9, output);
    xodk_cipher_rc4_destroy(stream);
    Check("C: RC4", hash::FormatDigestHex(std::as_bytes(std::span(output, 9))), "bbf316e8d940af0ad3");
    uint8_t parityKey[4] = {0x00, 0x03, 0xFE, 0x80};
    xodk_cipher_set_des_odd_parity(parityKey, sizeof(parityKey));
    Check("C: DES odd parity", hash::FormatDigestHex(std::as_bytes(std::span(parityKey))), "0102fe80");
    uint8_t power[2];
    done = xodk_bignum_compute_modular_power("\x04", 1, "\x0d", 1, "\x01\xf1", 2, power);
    Check("C: 4 ^ 13 mod 497", done ? hash::FormatDigestHex(std::as_bytes(std::span(power))) : "refused", "01bd");
}

// An HMAC fed in pieces is the one-shot HMAC, for each hash, and starts over after its digest.
void TestHMACStream()
{
    std::string_view key = "Jefe";
    std::string_view data = "what do ya want for nothing?";
    for (hash::HMACHash kind : {hash::HMACHash::SHA256, hash::HMACHash::SHA1, hash::HMACHash::MD5}) {
        hash::HMACStream stream(kind, BytesOf(key));
        std::array<std::byte, 32> digest{};
        std::array<std::byte, 32> again{};
        stream.AddBytes(BytesOf(data.substr(0, 5)));
        stream.AddBytes(BytesOf(data.substr(5)));
        bool finished = stream.FinishDigest(digest);
        stream.AddBytes(BytesOf(data));
        finished = finished && stream.FinishDigest(again);
        size_t bytes = hash::GetDigestBytes(kind);
        std::string expected = kind == hash::HMACHash::SHA256 ? hash::FormatDigestHex(hash::ComputeHMACSHA256(BytesOf(key), BytesOf(data)))
                               : kind == hash::HMACHash::SHA1 ? hash::FormatDigestHex(hash::ComputeHMACSHA1(BytesOf(key), BytesOf(data)))
                                                              : hash::FormatDigestHex(hash::ComputeHMACMD5(BytesOf(key), BytesOf(data)));
        Check("an HMAC in pieces, " + std::to_string(bytes) + " bytes", finished ? hash::FormatDigestHex(std::span(digest).first(bytes)) : "refused", expected);
        Check("the stream starts over under its key", digest == again);
        std::array<std::byte, 8> small{};
        Check("a digest buffer too short is refused", !stream.FinishDigest(small));
    }
    xodk_hash_hmac *stream = xodk_hash_hmac_create(XODK_HASH_HMAC_SHA1, "Jefe", 4);
    uint8_t digest[XODK_HASH_SHA1_DIGEST_BYTES];
    xodk_hash_hmac_add_bytes(stream, "what do ya want ", 16);
    xodk_hash_hmac_add_bytes(stream, "for nothing?", 12);
    xodk_hash_hmac_finish_digest(stream, digest);
    xodk_hash_hmac_destroy(stream);
    Check("C: an HMAC in pieces", hash::FormatDigestHex(std::as_bytes(std::span(digest))), "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
}

// An HMAC over each hash, in one call and in pieces, and the block ciphers take no memory from the heap: a packet
// layer computes and encrypts with them for every packet.
void TestHeapUse()
{
    std::array<std::byte, 1304> data{};
    std::array<std::byte, 24> key{};
    std::array<std::byte, 8> vector{};
    std::array<std::byte, 32> digest{};
    size_t before = allocationCount;
    bool done = true;
    for (hash::HMACHash kind : {hash::HMACHash::SHA256, hash::HMACHash::SHA1, hash::HMACHash::MD5}) {
        hash::HMACStream stream(kind, key);
        stream.AddBytes(std::span(data).first(100));
        stream.AddBytes(std::span(data).subspan(100));
        done = done && stream.FinishDigest(digest);
    }
    digest[0] ^= hash::ComputeHMACSHA256(key, data)[0] ^ hash::ComputeHMACSHA1(key, data)[0] ^ hash::ComputeHMACMD5(key, data)[0];
    done = done && cipher::EncryptBlocks(cipher::BlockCipher::DES, std::span(key).first(8), vector, data, data);
    done = done && cipher::DecryptBlocks(cipher::BlockCipher::DES, std::span(key).first(8), vector, data, data);
    done = done && cipher::EncryptBlocks(cipher::BlockCipher::TRIPLE_DES, key, vector, data, data);
    done = done && cipher::DecryptBlocks(cipher::BlockCipher::TRIPLE_DES, key, vector, data, data);
    size_t allocations = allocationCount - before;
    Check("the HMACs and the block ciphers ran", done);
    Check("and made no heap allocation", std::to_string(allocations), "0");
    std::string text = hash::FormatDigestHex(std::span(digest));
    Check("the counter counts", allocationCount > before && !text.empty());
}

// --- The C API

void TestCApi()
{
    uint8_t digest[XODK_HASH_SHA256_DIGEST_BYTES];
    char text[XODK_HASH_SHA256_HEX_CHARACTERS];
    xodk_hash_bytes_sha256("abc", 3, digest);
    xodk_hash_format_digest_hex(digest, text);
    Check("C: SHA-256 of abc", text, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    xodk_hash_sha256 *pieces = xodk_hash_sha256_create();
    xodk_hash_sha256_add_bytes(pieces, "ab", 2);
    xodk_hash_sha256_add_bytes(pieces, "c", 1);
    uint8_t piecesDigest[XODK_HASH_SHA256_DIGEST_BYTES];
    xodk_hash_sha256_finish_digest(pieces, piecesDigest);
    xodk_hash_sha256_destroy(pieces);
    Check("C: in pieces", std::equal(digest, digest + sizeof(digest), piecesDigest));
    uint8_t parsed[XODK_HASH_SHA256_DIGEST_BYTES] = {};
    Check("C: hex reads back", xodk_hash_parse_digest_hex(text, parsed) && std::equal(digest, digest + sizeof(digest), parsed));
    Check("C: a missing file", xodk_hash_describe_result(xodk_hash_file_sha256("/nonexistent/xodk.bin", digest)),
          hash::DescribeResult(hash::Result::FILE_NOT_FOUND));
    uint8_t sha1[XODK_HASH_SHA1_DIGEST_BYTES];
    uint8_t md5[XODK_HASH_MD5_DIGEST_BYTES];
    xodk_hash_bytes_sha1("abc", 3, sha1);
    xodk_hash_bytes_md5("abc", 3, md5);
    Check("C: SHA-1 and MD5 of abc", std::ranges::equal(std::as_bytes(std::span(sha1)), hash::HashBytesSHA1(BytesOf("abc"))) &&
                                         std::ranges::equal(std::as_bytes(std::span(md5)), hash::HashBytesMD5(BytesOf("abc"))));
    xodk_hash_compute_hmac_sha256("Jefe", 4, "abc", 3, digest);
    xodk_hash_compute_hmac_sha1("Jefe", 4, "abc", 3, sha1);
    xodk_hash_compute_hmac_md5("Jefe", 4, "abc", 3, md5);
    Check("C: HMAC over the three hashes",
          std::ranges::equal(std::as_bytes(std::span(digest)), hash::ComputeHMACSHA256(BytesOf("Jefe"), BytesOf("abc"))) &&
              std::ranges::equal(std::as_bytes(std::span(sha1)), hash::ComputeHMACSHA1(BytesOf("Jefe"), BytesOf("abc"))) &&
              std::ranges::equal(std::as_bytes(std::span(md5)), hash::ComputeHMACMD5(BytesOf("Jefe"), BytesOf("abc"))));
}

}  // namespace

int main()
{
    TestKnownDigests();
    TestPieces();
    TestFile();
    TestHex();
    TestOlderHashes();
    TestHMAC();
    TestHMACStream();
    TestHeapUse();
    TestCApi();
    TestBlockCiphers();
    TestRC4();
    TestModularPower();
    TestCipherCApi();
    TestRSA();
    std::printf("crypto_host: %d failed\n", failures);
    return failures;
}
