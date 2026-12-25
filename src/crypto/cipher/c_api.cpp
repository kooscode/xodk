// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of the ciphers (<xodk/crypto/cipher.h>): each function is one call into its C++ twin (docs/cpp_style.md
// section 8).

#include <new>
#include <span>
#include <xodk/crypto/cipher.h>
#include <xodk/crypto/cipher.hpp>

using namespace xodk::crypto;

struct xodk_cipher_rc4 : cipher::RC4Stream {
    using cipher::RC4Stream::RC4Stream;
};

static_assert(XODK_CIPHER_TRIPLE_DES == static_cast<int>(cipher::BlockCipher::TRIPLE_DES));
static_assert(XODK_CIPHER_DES_BLOCK_BYTES == cipher::DES_BLOCK_BYTES);

namespace {

std::span<const std::byte> BytesOf(const void *data, size_t size)
{
    return std::span(static_cast<const std::byte *>(data), data != nullptr ? size : 0);
}

}  // namespace

extern "C" bool xodk_cipher_encrypt_blocks(xodk_cipher_block_cipher cipher, const void *key, size_t key_size, const void *start,
                                           const void *input, size_t size, void *output)
{
    return cipher::EncryptBlocks(static_cast<cipher::BlockCipher>(cipher), BytesOf(key, key_size), BytesOf(start, cipher::DES_BLOCK_BYTES),
                                 BytesOf(input, size), std::span(static_cast<std::byte *>(output), size));
}

extern "C" bool xodk_cipher_decrypt_blocks(xodk_cipher_block_cipher cipher, const void *key, size_t key_size, const void *start,
                                           const void *input, size_t size, void *output)
{
    return cipher::DecryptBlocks(static_cast<cipher::BlockCipher>(cipher), BytesOf(key, key_size), BytesOf(start, cipher::DES_BLOCK_BYTES),
                                 BytesOf(input, size), std::span(static_cast<std::byte *>(output), size));
}

extern "C" void xodk_cipher_set_des_odd_parity(void *key, size_t size)
{
    cipher::SetDESOddParity(std::span(static_cast<std::byte *>(key), key != nullptr ? size : 0));
}

extern "C" xodk_cipher_rc4 *xodk_cipher_rc4_create(const void *key, size_t key_size)
{
    return new (std::nothrow) xodk_cipher_rc4(BytesOf(key, key_size));
}

extern "C" void xodk_cipher_rc4_destroy(xodk_cipher_rc4 *stream)
{
    delete stream;
}

extern "C" void xodk_cipher_rc4_process(xodk_cipher_rc4 *stream, const void *input, size_t size, void *output)
{
    stream->Process(BytesOf(input, size), std::span(static_cast<std::byte *>(output), size));
}
