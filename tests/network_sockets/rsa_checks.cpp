// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RSA with a public key (xodk::crypto::rsa) in a title, with the RSA server's key (make_certificates.py) and the
// signatures the Makefile has openssl make with it over the test authority's file: the public key loads from the disc,
// both signatures verify and a changed one does not, and what the title encrypts (OAEP and PKCS #1 v1.5, with the
// title's random generator) Mbed TLS decrypts with the private key to the same bytes.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <format>
#include <span>
#include <string_view>
#include <vector>
#include <xodk/crypto/hash.hpp>
#include <xodk/crypto/rsa.h>
#include <xodk/crypto/rsa.hpp>
#include <xodk/network/tls.h>

#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>

#include "checks.hpp"

namespace tests::network {

namespace {

namespace hash = xodk::crypto::hash;
namespace rsa = xodk::crypto::rsa;

constexpr const char *PUBLIC_KEY_PATH = "D:\\certificates\\server_rsa_public.pem";
constexpr const char *PRIVATE_KEY_PATH = "D:\\certificates\\server_rsa.key";
// What the signatures sign.
constexpr const char *SIGNED_FILE_PATH = "D:\\certificates\\test_ca.pem";
constexpr const char *PSS_SIGNATURE_PATH = "D:\\certificates\\test_ca_pss.sig";
constexpr const char *PKCS1_SIGNATURE_PATH = "D:\\certificates\\test_ca_pkcs1.sig";
constexpr size_t KEY_BYTES = 256;
constexpr std::string_view MESSAGE = "A session key for the server";
constexpr std::string_view LABEL = "network_sockets";

std::vector<std::byte> ReadFileBytes(const char *path)
{
    std::vector<std::byte> bytes;
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
        return bytes;
    std::byte piece[1024];
    for (size_t count = std::fread(piece, 1, sizeof(piece), file); count > 0; count = std::fread(piece, 1, sizeof(piece), file))
        bytes.insert(bytes.end(), piece, piece + count);
    std::fclose(file);
    return bytes;
}

long long MillisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

// Mbed TLS's f_rng on the title's generator, for the blinding of the private-key operations.
int FillRandom(void *, unsigned char *output, size_t length)
{
    return xodk_tls_generate_random(output, length) ? 0 : MBEDTLS_ERR_RSA_RNG_FAILED;
}

void TestVerification(rsa::PublicKey &key)
{
    hash::SHA256Digest digest;
    hash::Result hashed = hash::HashFileSHA256(SIGNED_FILE_PATH, &digest);
    std::vector<std::byte> pss = ReadFileBytes(PSS_SIGNATURE_PATH);
    std::vector<std::byte> pkcs1 = ReadFileBytes(PKCS1_SIGNATURE_PATH);
    Check(hashed == hash::Result::SUCCESS && pss.size() == KEY_BYTES && pkcs1.size() == KEY_BYTES, "RSA: the signed file and its signatures",
          std::format("{}, {} and {} bytes", hash::DescribeResult(hashed), pss.size(), pkcs1.size()));
    auto started = std::chrono::steady_clock::now();
    rsa::Result result = key.VerifyPSS(rsa::Hash::SHA256, digest, pss);
    Check(result == rsa::Result::SUCCESS, "RSA: openssl's PSS signature verifies",
          std::format("{}, {} ms", rsa::DescribeResult(result), MillisecondsSince(started)));
    result = key.VerifyPKCS1(rsa::Hash::SHA256, digest, pkcs1);
    Check(result == rsa::Result::SUCCESS, "RSA: openssl's PKCS #1 v1.5 signature verifies", rsa::DescribeResult(result));
    if (pss.size() == KEY_BYTES)
        pss[KEY_BYTES / 2] ^= std::byte{1};
    result = key.VerifyPSS(rsa::Hash::SHA256, digest, pss);
    Check(result == rsa::Result::SIGNATURE_INVALID, "RSA: a changed PSS signature is refused", rsa::DescribeResult(result));
    digest[0] ^= std::byte{1};
    result = key.VerifyPKCS1(rsa::Hash::SHA256, digest, pkcs1);
    Check(result == rsa::Result::SIGNATURE_INVALID, "RSA: a signature over another digest is refused", rsa::DescribeResult(result));
}

void TestEncryption(rsa::PublicKey &key)
{
    mbedtls_pk_context privateKey;
    mbedtls_pk_init(&privateKey);
    int parsed = mbedtls_pk_parse_keyfile(&privateKey, PRIVATE_KEY_PATH, nullptr, FillRandom, nullptr);
    if (parsed != 0 || mbedtls_pk_get_type(&privateKey) != MBEDTLS_PK_RSA) {
        Check(false, "RSA: the private key for the decryption", std::format("Mbed TLS error -0x{:04x}", static_cast<unsigned>(-parsed)));
        mbedtls_pk_free(&privateKey);
        return;
    }
    mbedtls_rsa_context *decryptor = mbedtls_pk_rsa(privateKey);
    std::span<const std::byte> message = std::as_bytes(std::span(MESSAGE));
    std::span<const std::byte> label = std::as_bytes(std::span(LABEL));
    std::array<std::byte, KEY_BYTES> sealed;
    std::array<std::byte, KEY_BYTES> opened;
    size_t written = 0;
    size_t openedBytes = 0;

    auto started = std::chrono::steady_clock::now();
    rsa::Result result = key.EncryptOAEP(rsa::Hash::SHA256, label, message, sealed, &written);
    long long milliseconds = MillisecondsSince(started);
    Check(result == rsa::Result::SUCCESS && written == KEY_BYTES, "RSA: OAEP encryption",
          std::format("{}, {} bytes, {} ms", rsa::DescribeResult(result), written, milliseconds));
    mbedtls_rsa_set_padding(decryptor, MBEDTLS_RSA_PKCS_V21, MBEDTLS_MD_SHA256);
    int decrypted = mbedtls_rsa_rsaes_oaep_decrypt(decryptor, FillRandom, nullptr, reinterpret_cast<const unsigned char *>(label.data()), label.size(),
                                                   &openedBytes, reinterpret_cast<const unsigned char *>(sealed.data()),
                                                   reinterpret_cast<unsigned char *>(opened.data()), opened.size());
    Check(decrypted == 0 && std::ranges::equal(std::span(opened).first(openedBytes), message), "RSA: the private key decrypts the OAEP ciphertext",
          std::format("Mbed TLS error -0x{:04x}, {} bytes", static_cast<unsigned>(-decrypted), openedBytes));
    decrypted = mbedtls_rsa_rsaes_oaep_decrypt(decryptor, FillRandom, nullptr, nullptr, 0, &openedBytes,
                                               reinterpret_cast<const unsigned char *>(sealed.data()),
                                               reinterpret_cast<unsigned char *>(opened.data()), opened.size());
    Check(decrypted != 0, "RSA: another label does not decrypt it", std::format("Mbed TLS error -0x{:04x}", static_cast<unsigned>(-decrypted)));

    std::array<std::byte, KEY_BYTES> again;
    result = key.EncryptOAEP(rsa::Hash::SHA256, label, message, again, &written);
    Check(result == rsa::Result::SUCCESS && sealed != again, "RSA: a second OAEP encryption differs", rsa::DescribeResult(result));

    result = key.EncryptPKCS1(message, sealed, &written);
    Check(result == rsa::Result::SUCCESS && written == KEY_BYTES, "RSA: PKCS #1 v1.5 encryption", rsa::DescribeResult(result));
    openedBytes = 0;
    mbedtls_rsa_set_padding(decryptor, MBEDTLS_RSA_PKCS_V15, MBEDTLS_MD_NONE);
    decrypted = mbedtls_rsa_rsaes_pkcs1_v15_decrypt(decryptor, FillRandom, nullptr, &openedBytes, reinterpret_cast<const unsigned char *>(sealed.data()),
                                                    reinterpret_cast<unsigned char *>(opened.data()), opened.size());
    Check(decrypted == 0 && std::ranges::equal(std::span(opened).first(openedBytes), message),
          "RSA: the private key decrypts the PKCS #1 v1.5 ciphertext",
          std::format("Mbed TLS error -0x{:04x}, {} bytes", static_cast<unsigned>(-decrypted), openedBytes));
    mbedtls_pk_free(&privateKey);
}

void TestRSAFromC()
{
    std::vector<std::byte> encoded = ReadFileBytes(PUBLIC_KEY_PATH);
    std::vector<std::byte> signature = ReadFileBytes(PSS_SIGNATURE_PATH);
    hash::SHA256Digest digest;
    static_cast<void>(hash::HashFileSHA256(SIGNED_FILE_PATH, &digest));
    xodk_rsa_public_key *key = xodk_rsa_public_key_create();
    xodk_rsa_result loaded = key == nullptr ? XODK_RSA_OUT_OF_MEMORY : xodk_rsa_public_key_load(key, encoded.data(), encoded.size());
    xodk_rsa_result verified = loaded != XODK_RSA_SUCCESS ? loaded : xodk_rsa_public_key_verify_pss(key, XODK_RSA_HASH_SHA256, digest.data(),
                                                                                                    digest.size(), signature.data(),
                                                                                                    signature.size());
    Check(verified == XODK_RSA_SUCCESS, "C: RSA: a PSS signature verifies", xodk_rsa_describe_result(verified));
    uint8_t sealed[XODK_RSA_MAXIMUM_MODULUS_BYTES];
    size_t written = 0;
    xodk_rsa_result encrypted = loaded != XODK_RSA_SUCCESS ? loaded : xodk_rsa_public_key_encrypt_oaep(key, XODK_RSA_HASH_SHA1, nullptr, 0,
                                                                                                       MESSAGE.data(), MESSAGE.size(), sealed,
                                                                                                       sizeof(sealed), &written);
    Check(encrypted == XODK_RSA_SUCCESS && written == KEY_BYTES, "C: RSA: OAEP encryption",
          std::format("{}, {} bytes", xodk_rsa_describe_result(encrypted), written));
    xodk_rsa_public_key_destroy(key);
}

}  // namespace

void TestRSA()
{
    rsa::PublicKey key;
    rsa::Result loaded = key.Load(ReadFileBytes(PUBLIC_KEY_PATH));
    Check(loaded == rsa::Result::SUCCESS && key.GetModulusBytes() == KEY_BYTES, "RSA: the server's public key loads",
          std::format("{}, {} bytes", rsa::DescribeResult(loaded), key.GetModulusBytes()));
    if (loaded != rsa::Result::SUCCESS)
        return;
    TestVerification(key);
    TestEncryption(key);
    TestRSAFromC();
}

}  // namespace tests::network
