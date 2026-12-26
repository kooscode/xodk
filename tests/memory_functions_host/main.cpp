// Checks XODK's memcmp (src/runtime/c/memory_functions.cpp, built as xodk_memcmp) against a byte-by-byte comparison:
// every length to 70 bytes, every first differing position and both orders, at every alignment of both pointers, with
// bytes that differ in their top bit (C compares them as unsigned).

#include <cstddef>
#include <cstdint>
#include <cstdio>

extern "C" int xodk_memcmp(const void *first, const void *second, size_t length);

namespace {

int Sign(int value)
{
    return value < 0 ? -1 : value > 0 ? 1 : 0;
}

int ReferenceCompare(const unsigned char *first, const unsigned char *second, size_t length)
{
    for (size_t index = 0; index < length; index++) {
        if (first[index] != second[index])
            return first[index] < second[index] ? -1 : 1;
    }
    return 0;
}

int failures = 0;
int passes = 0;

void Report(bool ok, const char *check)
{
    if (ok)
        passes++;
    else
        failures++;
    std::printf("memory_functions_host: %s %s\n", ok ? "PASS" : "FAIL", check);
}

}  // namespace

int main()
{
    constexpr size_t MAXIMUM = 70;
    unsigned char left[MAXIMUM + 8];
    unsigned char right[MAXIMUM + 8];
    long compared = 0;
    long wrong = 0;
    for (size_t leftOffset = 0; leftOffset < 4; leftOffset++) {
        for (size_t rightOffset = 0; rightOffset < 4; rightOffset++) {
            for (size_t length = 0; length <= MAXIMUM; length++) {
                for (size_t difference = 0; difference <= length; difference++) {
                    for (int order = 0; order < 2; order++) {
                        for (size_t index = 0; index < MAXIMUM + 8; index++) {
                            left[index] = static_cast<unsigned char>(index * 37 + 11);
                            right[index] = left[index];
                        }
                        unsigned char *a = left + leftOffset;
                        unsigned char *b = right + rightOffset;
                        for (size_t index = 0; index < length; index++)
                            b[index] = a[index];
                        // A difference at the position (none when it is the length), and a later one the other way, which
                        // must not decide.
                        if (difference < length) {
                            a[difference] = order == 0 ? 0x10 : 0x90;
                            b[difference] = order == 0 ? 0x90 : 0x10;
                            if (difference + 1 < length) {
                                a[difference + 1] = order == 0 ? 0xFF : 0x00;
                                b[difference + 1] = order == 0 ? 0x00 : 0xFF;
                            }
                        }
                        compared++;
                        if (Sign(xodk_memcmp(a, b, length)) != ReferenceCompare(a, b, length))
                            wrong++;
                    }
                }
            }
        }
    }
    char check[128];
    std::snprintf(check, sizeof(check), "memcmp agrees with a byte-by-byte comparison (%ld of %ld cases differ)", wrong, compared);
    Report(wrong == 0, check);
    std::printf("memory_functions_host: done, %d passed, %d failed\n", passes, failures);
    return failures == 0 ? 0 : 1;
}
