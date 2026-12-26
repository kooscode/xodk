// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// memcpy, memmove and memset for the Pentium III: x86 string instructions, measured on the debug kit and in xemu
// (2026-11-21: 2.2-37x faster than byte loops, never slower in xemu). They replace picolibc's versions, whose 32-bit
// x86 memcpy aligns the destination only to 4 bytes (2.4x slower for 4 KB copies with both pointers at +1). memcmp
// compares four bytes at a time where picolibc's compares one byte (the OpenGL engine's comparisons of 16 to 64 bytes
// were 1.6% of the Quake3 port's CPU samples on a 1.6).
//
// Built with -fno-builtin (src/runtime/runtime.mk), so the compiler does not turn their byte loops back into calls to
// themselves.

#include <stddef.h>
#include <stdint.h>

// --- Copying

namespace {

// Copies of at least this many bytes first align the destination to 8 bytes, which the processor's fast string copy
// wants, when source and destination share their misalignment.
constexpr size_t ALIGNED_COPY_MINIMUM = 256;

}  // namespace

// Dwords with rep movsd, then the 0-3 bytes left.
extern "C" void *memcpy(void *__restrict destination, const void *__restrict source, size_t length)
{
    auto *to = static_cast<unsigned char *>(destination);
    auto *from = static_cast<const unsigned char *>(source);

    if (length >= ALIGNED_COPY_MINIMUM && ((reinterpret_cast<uintptr_t>(to) ^ reinterpret_cast<uintptr_t>(from)) & 7) == 0) {
        size_t head = (0 - reinterpret_cast<uintptr_t>(to)) & 7;
        length -= head;
        while (head-- != 0)
            *to++ = *from++;
    }

    size_t words = length >> 2;
    size_t tail = length & 3;
    __asm__ volatile("rep movsl" : "+D"(to), "+S"(from), "+c"(words) : : "memory");
    __asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(tail) : : "memory");
    return destination;
}

// Forward copies go to memcpy. A destination that starts inside the source is copied backward: the last 0-3 bytes,
// then dwords with the direction flag set (cleared again before returning, as the calling convention requires).
extern "C" void *memmove(void *destination, const void *source, size_t length)
{
    auto *to = static_cast<unsigned char *>(destination);
    auto *from = static_cast<const unsigned char *>(source);

    if (to <= from || to >= from + length)
        return memcpy(destination, source, length);

    to += length;
    from += length;
    size_t tail = length & 3;
    while (tail-- != 0)
        *--to = *--from;

    size_t words = length >> 2;
    if (words != 0) {
        to -= 4;
        from -= 4;
        __asm__ volatile("std\n\trep movsl\n\tcld" : "+D"(to), "+S"(from), "+c"(words) : : "memory");
    }
    return destination;
}

// --- Filling

namespace {

// Fills of at least this many bytes first align the destination to 8 bytes.
constexpr size_t ALIGNED_FILL_MINIMUM = 256;

}  // namespace

// Dwords with rep stosd (the byte repeated four times), then the 0-3 bytes left.
extern "C" void *memset(void *destination, int value, size_t length)
{
    auto *to = static_cast<unsigned char *>(destination);
    auto byte = static_cast<unsigned char>(value);

    if (length >= ALIGNED_FILL_MINIMUM) {
        size_t head = (0 - reinterpret_cast<uintptr_t>(to)) & 7;
        length -= head;
        while (head-- != 0)
            *to++ = byte;
    }

    uint32_t pattern = byte * 0x01010101u;
    size_t words = length >> 2;
    size_t tail = length & 3;
    __asm__ volatile("rep stosl" : "+D"(to), "+c"(words) : "a"(pattern) : "memory");
    while (tail-- != 0)
        *to++ = byte;
    return destination;
}

// --- Comparing

// Four bytes at a time; the first word that differs is compared byte-swapped, so that its first differing byte (the
// lowest address on this little-endian processor) decides, as unsigned bytes do in C's memcmp.
extern "C" int memcmp(const void *first, const void *second, size_t length)
{
    auto *left = static_cast<const unsigned char *>(first);
    auto *right = static_cast<const unsigned char *>(second);
    while (length >= 4) {
        uint32_t leftWord;
        uint32_t rightWord;
        __builtin_memcpy(&leftWord, left, 4);
        __builtin_memcpy(&rightWord, right, 4);
        if (leftWord != rightWord)
            return __builtin_bswap32(leftWord) < __builtin_bswap32(rightWord) ? -1 : 1;
        left += 4;
        right += 4;
        length -= 4;
    }
    while (length-- != 0) {
        if (*left != *right)
            return *left < *right ? -1 : 1;
        left++;
        right++;
    }
    return 0;
}
