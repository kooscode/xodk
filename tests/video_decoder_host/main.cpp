// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The MPEG video decoder's tests on the build machine (Makefile): its code tables against pl_mpeg's trees and the
// MPEG-2 standard's lists, its SIMD picture operations against the portable ones, its MPEG-1 inverse transform against
// pl_mpeg's and its MPEG-2 one against IEEE 1180's accuracy, every picture of each MPEG-1 clip against pl_mpeg's decoder,
// byte for byte, and every picture of each MPEG-2 clip against ffmpeg's (the .yuv beside it, which the Makefile makes),
// within the inverse transforms' differences. Each clip is decoded with either set of picture operations and with
// pictures written into storage of another pitch (as the GPU's textures are). Seeking (ProgramStream::SeekToTime and
// the decoder's Resynchronize) is checked on the console test's long clips: the first picture after each seek is near
// the time asked for, and it and the pictures after it match ffmpeg's decoding of the same pictures (a large file's: the
// decoding after a seek a few seconds earlier). Prints PASS or FAIL per check and the decoder's speeds here (this
// machine's, not the console's); returns 1 when a check failed.
//
//     video_decoder_host CLIP_FOLDER...                   runs the tests on the clips in the folders
//     video_decoder_host --seek CLIP SECONDS...           checks seeking in CLIP (any size) to each time
//     video_decoder_host --write-mpeg2-streams FOLDER     writes mpeg2_stream_writer.h's streams there
//     video_decoder_host --decode-to-yuv CLIP FILE        writes the clip's pictures into FILE as ffmpeg's rawvideo

#include "media/video/accurate_inverse_transform.h"
#include "media/video/picture_operations.h"
#include "media/video/program_stream.h"
#include "media/video/video_code_tables.h"
#include "media/video/video_decoder.h"
#include "mpeg2_stream_writer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <pl_mpeg.h>
#include <initializer_list>
#include <numbers>
#include <random>
#include <string>
#include <vector>

// pl_mpeg's inverse transform, which its header does not declare.
extern "C" void plm_video_idct(int *block);

namespace video = xodk::media::video;

namespace {

using Clock = std::chrono::steady_clock;

int failures = 0;

void Report(bool passed, const char *check, const char *format, ...) __attribute__((format(printf, 3, 4)));

void Report(bool passed, const char *check, const char *format, ...)
{
    if (!passed)
        failures++;
    char detail[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    std::printf("video_decoder_host: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail);
}

double MillisecondsSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// --- Code tables

// Reads the code at the top of bits (bits after it zero) with table.
template <typename Table>
video::CodeEntry LookUp(const Table &table, uint32_t bits)
{
    std::array<uint8_t, 4 + video::BIT_READER_PADDING> bytes{};
    for (int index = 0; index < 4; index++)
        bytes[index] = static_cast<uint8_t>(bits >> (24 - index * 8));
    video::BitReader reader(bytes.data(), 4);
    video::CodeEntry entry = video::ReadCode(reader, table);
    entry.length = static_cast<uint8_t>(reader.GetPosition());
    return entry;
}

// Every code of tree, as every prefix of its longest code's length reads it, against table.
template <typename Table>
void CheckTable(const char *name, const video::CodeTreeEntry *tree, const Table &table, uint32_t longest)
{
    uint32_t mismatches = 0;
    for (uint32_t prefix = 0; prefix < (1u << longest); prefix++) {
        const uint32_t bits = prefix << (32 - longest);
        video::CodeEntry expected = video::WalkCodeTree(tree, bits);
        video::CodeEntry found = LookUp(table, bits);
        if (expected.value != found.value || expected.length != found.length)
            mismatches++;
    }
    Report(mismatches == 0, "code table", "%s: %u of %u prefixes differ from pl_mpeg's tree", name, mismatches, 1u << longest);
}

// pl_mpeg's reading of one DCT coefficient (plm_video_decode_block) from the top of bits: the tree's code, the extra bit
// after '1' unless first, then the sign; as run, level and length, or a marker.
video::CodeEntry ReadCoefficientAsPlMpeg(uint32_t bits, bool first)
{
    video::CodeEntry tree = video::WalkCodeTree(video::COEFFICIENT_TREE, bits);
    uint32_t length = tree.length;
    const auto coefficient = static_cast<uint16_t>(tree.value);
    if (coefficient == 0x0001 && !first) {
        if (((bits << length) >> 31) == 0)
            return video::CodeEntry{0, video::RUN_END_OF_BLOCK, static_cast<uint8_t>(length + 1)};
        length++;
    }
    if (coefficient == 0xFFFF)
        return video::CodeEntry{0, video::RUN_ESCAPE, static_cast<uint8_t>(length)};
    // A "no code" branch (value 0 after a -1 entry) has no run or level.
    if (coefficient == 0)
        return video::CodeEntry{0, video::RUN_INVALID, static_cast<uint8_t>(length)};
    const int run = coefficient >> 8;
    int level = coefficient & 0xFF;
    if (((bits << length) >> 31) != 0)
        level = -level;
    return video::CodeEntry{static_cast<int16_t>(level), static_cast<uint8_t>(run), static_cast<uint8_t>(length + 1)};
}

template <typename Table>
void CheckCoefficientTable(const char *name, const Table &table, bool first)
{
    constexpr uint32_t LONGEST = 18;
    uint32_t mismatches = 0;
    for (uint32_t prefix = 0; prefix < (1u << LONGEST); prefix++) {
        const uint32_t bits = prefix << (32 - LONGEST);
        video::CodeEntry expected = ReadCoefficientAsPlMpeg(bits, first);
        video::CodeEntry found = LookUp(table, bits);
        bool same = expected.run == found.run && expected.length == found.length && (expected.run >= video::RUN_END_OF_BLOCK || expected.value == found.value);
        if (!same)
            mismatches++;
    }
    Report(mismatches == 0, "code table", "%s: %u of %u prefixes differ from pl_mpeg's reading", name, mismatches, 1u << LONGEST);
}

// An MPEG-2 list's codes (with sign bits when signs) as table reads them: each code's value, run and length, and no
// code the beginning of another.
template <typename Table, size_t Count>
void CheckTextTable(const char *name, const video::CodeText (&texts)[Count], const Table &table, bool signs)
{
    uint32_t mismatches = 0;
    uint32_t prefixes = 0;
    for (const video::CodeText &text : texts) {
        const std::string bits = text.bits;
        for (const video::CodeText &other : texts) {
            if (&other != &text && std::string(other.bits).starts_with(bits))
                prefixes++;
        }
        const bool marker = text.run >= video::RUN_END_OF_BLOCK;
        for (uint32_t sign = 0; sign < (signs && !marker ? 2u : 1u); sign++) {
            uint32_t code = 0;
            for (char bit : bits)
                code = code << 1 | (bit == '1' ? 1u : 0u);
            uint32_t length = static_cast<uint32_t>(bits.size());
            if (signs && !marker) {
                code = code << 1 | sign;
                length++;
            }
            const video::CodeEntry found = LookUp(table, code << (32 - length));
            const int value = sign != 0 ? -text.value : text.value;
            if (found.length != length || found.run != text.run || (!marker && found.value != value))
                mismatches++;
        }
    }
    Report(mismatches == 0 && prefixes == 0, "code table", "%s: %u of %zu codes read wrongly, %u the beginning of another", name, mismatches, Count,
           prefixes);
}

void TestCodeTables()
{
    CheckTable("macroblock address increment", video::MACROBLOCK_ADDRESS_INCREMENT_TREE, video::MACROBLOCK_ADDRESS_INCREMENT_TABLE, 11);
    CheckTable("macroblock type (intra)", video::MACROBLOCK_TYPE_INTRA_TREE, video::MACROBLOCK_TYPE_INTRA_TABLE, 2);
    CheckTable("macroblock type (predictive)", video::MACROBLOCK_TYPE_PREDICTIVE_TREE, video::MACROBLOCK_TYPE_PREDICTIVE_TABLE, 6);
    CheckTable("macroblock type (bidirectional)", video::MACROBLOCK_TYPE_BIDIRECTIONAL_TREE, video::MACROBLOCK_TYPE_BIDIRECTIONAL_TABLE, 6);
    CheckTable("coded block pattern", video::CODED_BLOCK_PATTERN_TREE, video::CODED_BLOCK_PATTERN_TABLE, 9);
    CheckTable("motion code", video::MOTION_CODE_TREE, video::MOTION_CODE_TABLE, 11);
    CheckTable("DC size (luminance)", video::DC_SIZE_LUMINANCE_TREE, video::DC_SIZE_LUMINANCE_TABLE, 7);
    CheckTable("DC size (chrominance)", video::DC_SIZE_CHROMINANCE_TREE, video::DC_SIZE_CHROMINANCE_TABLE, 8);
    CheckCoefficientTable("DCT coefficient (first of a non-intra block)", video::FIRST_COEFFICIENT_TABLE, true);
    CheckCoefficientTable("DCT coefficient (others)", video::NEXT_COEFFICIENT_TABLE, false);
    CheckTextTable("DC size (luminance, MPEG-2)", video::DC_SIZE_LUMINANCE_MPEG2_CODES, video::DC_SIZE_LUMINANCE_MPEG2_TABLE, false);
    CheckTextTable("DC size (chrominance, MPEG-2)", video::DC_SIZE_CHROMINANCE_MPEG2_CODES, video::DC_SIZE_CHROMINANCE_MPEG2_TABLE, false);
    CheckTextTable("DCT coefficient (Table B-15)", video::INTRA_COEFFICIENT_ONE_CODES, video::INTRA_COEFFICIENT_TABLE_ONE, true);

    // The alternate scan is a permutation whose first places go down the first column (13818-2 Figure 7-2).
    std::array<bool, 64> seen{};
    for (uint8_t coefficient : video::ALTERNATE_SCAN)
        seen[coefficient] = true;
    const bool permutation = std::all_of(seen.begin(), seen.end(), [](bool taken) {
        return taken;
    });
    Report(permutation && video::ALTERNATE_SCAN[1] == 8 && video::ALTERNATE_SCAN[2] == 16 && video::ALTERNATE_SCAN[4] == 1 && video::ALTERNATE_SCAN[63] == 63,
           "code table", "alternate scan: %s, starts 0 8 16 24 1", permutation ? "a permutation" : "NOT a permutation");
}

// --- Picture operations

// Pixels, mostly random, with runs of 0 and 255 so that the clamps and the rounding meet their edges.
void FillPixels(std::vector<uint8_t> &pixels, std::mt19937 &random)
{
    for (uint8_t &pixel : pixels) {
        uint32_t kind = random() % 8;
        pixel = kind == 0 ? 0 : (kind == 1 ? 255 : static_cast<uint8_t>(random()));
    }
}

void TestPictureOperations()
{
    if (video::SIMD_PICTURE_OPERATIONS == nullptr) {
        Report(false, "picture operations", "the SIMD implementation is not built for this processor");
        return;
    }
    const video::PictureOperations &portable = video::PORTABLE_PICTURE_OPERATIONS;
    const video::PictureOperations &simd = *video::SIMD_PICTURE_OPERATIONS;
    std::mt19937 random(2026);
    constexpr ptrdiff_t PITCH = 64;
    constexpr int ROUNDS = 2000;

    // Predictions: each of the 16 (size, average, half right, half down) at random places, of frame and field rows.
    uint32_t predictionMismatches = 0;
    std::vector<uint8_t> reference(PITCH * 80);
    std::vector<uint8_t> first(PITCH * 40);
    std::vector<uint8_t> second(PITCH * 40);
    for (int round = 0; round < ROUNDS; round++) {
        FillPixels(reference, random);
        FillPixels(first, random);
        second = first;
        const size_t mode = static_cast<size_t>(round % 8);
        const bool luma = (round / 8) % 2 == 0;
        const int offset = static_cast<int>(random() % 16) + static_cast<int>(random() % 8) * PITCH;
        const int place = static_cast<int>(random() % 16);
        // A frame's block, a field's (every other row: twice the pitch) or a 16 x 8 or 8 x 4 half.
        const int rows = (luma ? 16 : 8) >> (random() % 2);
        const ptrdiff_t pitch = PITCH << (random() % 2);
        (luma ? portable.predictLuma : portable.predictChroma)[mode](first.data() + place, reference.data() + offset, pitch, rows);
        (luma ? simd.predictLuma : simd.predictChroma)[mode](second.data() + place, reference.data() + offset, pitch, rows);
        simd.finishSIMD();
        predictionMismatches += first != second ? 1 : 0;
    }
    Report(predictionMismatches == 0, "picture operations", "predictions: %u of %d differ", predictionMismatches, ROUNDS);

    // Blocks: random transform outputs, small and beyond the 0 to 255 range.
    uint32_t blockMismatches = 0;
    std::array<int16_t, 64> block{};
    for (int round = 0; round < ROUNDS; round++) {
        const int spread = (round % 4 == 0) ? 32767 : (round % 4 == 1 ? 600 : 64);
        for (int16_t &value : block)
            value = static_cast<int16_t>(static_cast<int>(random() % (2 * spread + 1)) - spread);
        FillPixels(first, random);
        second = first;
        const bool add = round % 2 == 0;
        (add ? portable.addBlock : portable.putBlock)(block.data(), first.data() + 8, PITCH);
        (add ? simd.addBlock : simd.putBlock)(block.data(), second.data() + 8, PITCH);
        simd.finishSIMD();
        blockMismatches += first != second ? 1 : 0;
    }
    Report(blockMismatches == 0, "picture operations", "blocks: %u of %d differ", blockMismatches, ROUNDS);

    // Constant blocks over the range a DC-only block's value can take, and further.
    uint32_t constantMismatches = 0;
    int constantChecks = 0;
    for (int value = -70000; value <= 70000; value += (value > -600 && value < 600) ? 1 : 997) {
        FillPixels(first, random);
        second = first;
        const bool add = (value & 1) == 0;
        (add ? portable.addConstant : portable.putConstant)(value, first.data() + 16, PITCH);
        (add ? simd.addConstant : simd.putConstant)(value, second.data() + 16, PITCH);
        simd.finishSIMD();
        constantMismatches += first != second ? 1 : 0;
        constantChecks++;
    }
    Report(constantMismatches == 0, "picture operations", "constant blocks: %u of %d differ", constantMismatches, constantChecks);

    // Streaming copies of every width a plane's row can have (multiples of 8), with pitches as the GPU's.
    uint32_t copyMismatches = 0;
    int copyChecks = 0;
    for (uint32_t width = 8; width <= 1024; width += 8) {
        const uint32_t destinationPitch = (width + 63) / 64 * 64;
        std::vector<uint8_t> source(static_cast<size_t>(width) * 4 + 3);
        FillPixels(source, random);
        std::vector<uint8_t> copied(static_cast<size_t>(destinationPitch) * 4, 0xAA);
        std::vector<uint8_t> expected = copied;
        portable.streamRows(expected.data(), destinationPitch, source.data() + 3, width, width, 4);
        simd.streamRows(copied.data(), destinationPitch, source.data() + 3, width, width, 4);
        simd.finishStreaming();
        simd.finishSIMD();
        copyMismatches += copied != expected ? 1 : 0;
        copyChecks++;
    }
    Report(copyMismatches == 0, "picture operations", "streaming copies: %u of %d differ", copyMismatches, copyChecks);
}

// --- The inverse transform

void TestInverseTransform()
{
    std::mt19937 random(1180);
    constexpr int ROUNDS = 200000;
    uint32_t mismatches = 0;
    for (int round = 0; round < ROUNDS; round++) {
        // Coefficients as the decoder makes them: up to 2047 times the premultiplier, in a few or many places, often only
        // in the first rows or columns (the transform's shortcuts).
        std::array<int32_t, 64> coefficients{};
        uint32_t columns = 0;
        uint32_t rows = 0;
        const int count = 1 + static_cast<int>(random() % (round % 3 == 0 ? 64 : 6));
        const uint32_t shape = random() % 4;
        for (int index = 0; index < count; index++) {
            uint32_t row = random() % 8;
            uint32_t column = random() % 8;
            if (shape == 1)
                row = 0;
            else if (shape == 2)
                column = 0;
            else if (shape == 3)
                row %= 4;
            const int spread = round % 5 == 0 ? 2047 : 40;
            int level = static_cast<int>(random() % (2 * spread + 1)) - spread;
            if (level == 0)
                level = 1;
            coefficients[row * 8 + column] = level * video::PREMULTIPLIER[row * 8 + column];
            columns |= 1u << column;
            rows |= 1u << row;
        }
        std::array<int, 64> reference{};
        std::copy(coefficients.begin(), coefficients.end(), reference.begin());
        plm_video_idct(reference.data());
        std::array<int16_t, 64> output{};
        video::InverseTransform(coefficients.data(), columns, rows, output.data());
        for (size_t index = 0; index < 64; index++) {
            if (output[index] != std::clamp(reference[index], -32768, 32767)) {
                mismatches++;
                break;
            }
        }
    }
    Report(mismatches == 0, "inverse transform", "%u of %d blocks differ from pl_mpeg's", mismatches, ROUNDS);
}

// MPEG-2's inverse transform, by each implementation of the picture operations: AccurateInverseTransform with masks
// as the decoder makes them.
struct AccurateImplementation {
    const char *name;
    const video::PictureOperations *operations;
};

std::array<AccurateImplementation, 2> AccurateImplementations()
{
    return {{{"portable", &video::PORTABLE_PICTURE_OPERATIONS}, {"MMX", video::SIMD_PICTURE_OPERATIONS}}};
}

void TransformAccurately(const AccurateImplementation &implementation, const int16_t *coefficients, uint32_t columns, uint32_t rows,
                         int16_t *output)
{
    video::AccurateInverseTransform(*implementation.operations, coefficients, columns, rows, video::IsWide(coefficients), output);
    implementation.operations->finishSIMD();
}

// The inverse DCT's basis functions in floating point, basis[x][u], and a block's transform worked out with them,
// rounded and saturated to -256 to 255 (13818-2 §7.5).
using Basis = std::array<std::array<double, 8>, 8>;

Basis MakeBasis()
{
    Basis basis{};
    for (int x = 0; x < 8; x++) {
        for (int u = 0; u < 8; u++)
            basis[x][u] = (u == 0 ? std::sqrt(0.125) : 0.5) * std::cos((2 * x + 1) * u * std::numbers::pi / 16.0);
    }
    return basis;
}

std::array<int, 64> ExactTransform(const Basis &basis, const std::array<int16_t, 64> &coefficients)
{
    std::array<int, 64> exact{};
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            double sum = 0.0;
            for (int v = 0; v < 8; v++) {
                for (int u = 0; u < 8; u++)
                    sum += coefficients[static_cast<size_t>(v * 8 + u)] * basis[y][v] * basis[x][u];
            }
            exact[static_cast<size_t>(y * 8 + x)] = std::clamp(static_cast<int>(std::lround(sum)), -256, 255);
        }
    }
    return exact;
}

// The fixed-point transform's constants against the basis functions worked out with the library's cosine.
void TestAccurateTransformConstants(const Basis &basis)
{
    int mismatches = 0;
    for (int u = 0; u < 8; u++) {
        for (int x = 0; x < 8; x++) {
            mismatches += video::ROW_CONSTANTS[u][x] != std::lround(basis[x][u] * (1 << video::ROW_CONSTANT_BITS)) ? 1 : 0;
            mismatches += video::COLUMN_CONSTANTS[u][x] != std::lround(basis[x][u] * (1 << video::COLUMN_CONSTANT_BITS)) ? 1 : 0;
            for (int sign = -1; sign <= 1; sign++) {
                const long pattern = std::lround(basis[u][7] * basis[x][7] * (1 << video::COLUMN_SHIFT));
                const long expected = (1 << (video::COLUMN_SHIFT - 1)) + sign * pattern;
                mismatches += video::CORRECTIONS[static_cast<size_t>(sign + 1)][static_cast<size_t>(u * 8 + x)] != expected ? 1 : 0;
            }
        }
    }
    Report(mismatches == 0, "inverse transform", "MPEG-2's constants: %d differ from the basis functions worked out with cos", mismatches);
}

// IEEE Std 1180-1990's measurement of MPEG-2's inverse transform: blocks of random pixels in three ranges (and their
// negatives), transformed forward in floating point and rounded to integers, then back by the transform worked out in
// floating point and by each implementation. The limits: no error beyond 1, per pixel a mean square error up to 0.06
// and a mean error up to 0.015, over all pixels 0.02 and 0.0015; a block of zeros gives zeros. With lastOnly, each
// block's row 7 is then cleared but for coefficient 63, made 1 or -1 (as mismatch control leaves most blocks, which
// the transform takes by their correction): not IEEE 1180's blocks, measured against the same limits.
void MeasureIEEE1180(const Basis &basis, bool lastOnly)
{
    const auto implementations = AccurateImplementations();
    std::mt19937 random(lastOnly ? 1181 : 1180);
    struct Range {
        int low;
        int high;
    };
    const Range ranges[] = {{-256, 255}, {-5, 5}, {-300, 300}};
    constexpr int BLOCKS = 10000;
    for (const Range &range : ranges) {
        for (int sign = 1; sign >= -1; sign -= 2) {
            std::array<std::array<double, 64>, 2> errors{};
            std::array<std::array<double, 64>, 2> squares{};
            std::array<int, 2> peaks{};
            int wideBlocks = 0;
            for (int block = 0; block < BLOCKS; block++) {
                std::array<double, 64> pixels{};
                for (double &pixel : pixels)
                    pixel = sign * (range.low + static_cast<int>(random() % static_cast<uint32_t>(range.high - range.low + 1)));
                std::array<int16_t, 64> coefficients{};
                for (int v = 0; v < 8; v++) {
                    for (int u = 0; u < 8; u++) {
                        double sum = 0.0;
                        for (int y = 0; y < 8; y++) {
                            for (int x = 0; x < 8; x++)
                                sum += pixels[static_cast<size_t>(y * 8 + x)] * basis[y][v] * basis[x][u];
                        }
                        coefficients[static_cast<size_t>(v * 8 + u)] = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(sum)), -2048, 2047));
                    }
                }
                if (lastOnly) {
                    std::fill(coefficients.begin() + 56, coefficients.end(), 0);
                    coefficients[63] = (random() & 1) != 0 ? 1 : -1;
                }
                wideBlocks += video::IsWide(coefficients.data()) ? 1 : 0;
                const std::array<int, 64> exact = ExactTransform(basis, coefficients);
                for (size_t which = 0; which < implementations.size(); which++) {
                    std::array<int16_t, 64> output{};
                    TransformAccurately(implementations[which], coefficients.data(), 0xFF, 0xFF, output.data());
                    for (size_t index = 0; index < 64; index++) {
                        const int error = std::clamp(static_cast<int>(output[index]), -256, 255) - exact[index];
                        peaks[which] = std::max(peaks[which], std::abs(error));
                        errors[which][index] += error;
                        squares[which][index] += error * error;
                    }
                }
            }
            for (size_t which = 0; which < implementations.size(); which++) {
                double worstSquare = 0.0;
                double worstMean = 0.0;
                double square = 0.0;
                double mean = 0.0;
                for (size_t index = 0; index < 64; index++) {
                    worstSquare = std::max(worstSquare, squares[which][index] / BLOCKS);
                    worstMean = std::max(worstMean, std::fabs(errors[which][index] / BLOCKS));
                    square += squares[which][index] / BLOCKS / 64.0;
                    mean += errors[which][index] / BLOCKS / 64.0;
                }
                const int peak = peaks[which];
                Report(peak <= 1 && worstSquare <= 0.06 && worstMean <= 0.015 && square <= 0.02 && std::fabs(mean) <= 0.0015, "IEEE 1180",
                       "%s%s, pixels %d to %d: peak error %d, mean square error %.4f a pixel at most and %.4f overall, mean error %.4f and %.5f "
                       "(%d of %d blocks wide)",
                       implementations[which].name, lastOnly ? ", row 7 only coefficient 63 at 1 or -1" : "", range.low * sign, range.high * sign, peak,
                       worstSquare, square, worstMean, mean, wideBlocks, BLOCKS);
            }
        }
    }
}

// Coefficients as MPEG-2's decoding makes them (up to 2047, in few or many places, often in the first rows or
// columns), with the masks the decoder would give, and often mismatch control's toggle of coefficient 63 (left out of
// the masks, as the decoder leaves it).
void MakeDecoderBlock(std::mt19937 &random, int round, std::array<int16_t, 64> &coefficients, uint32_t &columns, uint32_t &rows)
{
    coefficients.fill(0);
    columns = 0;
    rows = 0;
    const int count = 1 + static_cast<int>(random() % (round % 3 == 0 ? 64 : 6));
    const uint32_t shape = random() % 4;
    for (int index = 0; index < count; index++) {
        uint32_t row = random() % 8;
        uint32_t column = random() % 8;
        if (shape == 1)
            row = 0;
        else if (shape == 2)
            column = 0;
        else if (shape == 3)
            row %= 4;
        const int spread = round % 5 == 0 ? 2047 : (round % 5 == 1 ? 1023 : 40);
        coefficients[row * 8 + column] = static_cast<int16_t>(static_cast<int>(random() % (2 * spread + 1)) - spread);
        columns |= 1u << column;
        rows |= 1u << row;
    }
    if (random() % 2 == 0)
        coefficients[63] ^= 1;
}

void TestAccurateInverseTransform()
{
    if (video::SIMD_PICTURE_OPERATIONS == nullptr) {
        Report(false, "inverse transform", "the SIMD implementation is not built for this processor");
        return;
    }
    const Basis basis = MakeBasis();
    TestAccurateTransformConstants(basis);
    MeasureIEEE1180(basis, false);
    MeasureIEEE1180(basis, true);
    const auto implementations = AccurateImplementations();
    std::mt19937 random(1180);

    for (const AccurateImplementation &implementation : implementations) {
        std::array<int16_t, 64> zeros{};
        std::array<int16_t, 64> output{};
        output.fill(1);
        TransformAccurately(implementation, zeros.data(), 0, 0, output.data());
        Report(std::all_of(output.begin(), output.end(),
                           [](int16_t value) {
                               return value == 0;
                           }),
               "IEEE 1180", "%s: a block of zeros gives zeros", implementation.name);
    }

    // Blocks of any coefficients the standard allows (-2048 to 2047, in random places), which a picture of real pixels
    // does not make: within 1 of the transform worked out in floating point, once both are saturated to -256 to 255
    // (§7.5), whether they are wide or not.
    std::array<int, 2> largestErrors{};
    int wideBlocks = 0;
    constexpr int EXTREME_BLOCKS = 20000;
    for (int round = 0; round < EXTREME_BLOCKS; round++) {
        std::array<int16_t, 64> coefficients{};
        const int count = 1 + static_cast<int>(random() % 64);
        const int spread = round % 2 == 0 ? 2048 : 400;
        for (int index = 0; index < count; index++)
            coefficients[random() % 64] = static_cast<int16_t>(static_cast<int>(random() % static_cast<uint32_t>(2 * spread)) - spread);
        wideBlocks += video::IsWide(coefficients.data()) ? 1 : 0;
        const std::array<int, 64> exact = ExactTransform(basis, coefficients);
        for (size_t which = 0; which < implementations.size(); which++) {
            std::array<int16_t, 64> output{};
            TransformAccurately(implementations[which], coefficients.data(), 0xFF, 0xFF, output.data());
            for (size_t index = 0; index < 64; index++) {
                const int found = std::clamp(static_cast<int>(output[index]), -256, 255);
                largestErrors[which] = std::max(largestErrors[which], std::abs(found - exact[index]));
            }
        }
    }
    for (size_t which = 0; which < implementations.size(); which++) {
        Report(largestErrors[which] <= 1, "inverse transform",
               "MPEG-2's, %s, on %d blocks of coefficients anywhere from -2048 to 2047 (%d wide): largest error %d after saturation",
               implementations[which].name, EXTREME_BLOCKS, wideBlocks, largestErrors[which]);
    }

    // The shortcuts the masks allow give what the full transform gives, the transform written to pixels or added to
    // them what its values written or added by putBlock and addBlock give (in a picture 32 bytes a row), and the two
    // implementations the same values and pixels.
    std::array<uint32_t, 2> shortcutMismatches{};
    std::array<uint32_t, 2> outputMismatches{};
    uint32_t implementationMismatches = 0;
    constexpr int ROUNDS = 200000;
    constexpr ptrdiff_t PITCH = 32;
    std::vector<uint8_t> prediction(PITCH * 8);
    for (int round = 0; round < ROUNDS; round++) {
        std::array<int16_t, 64> coefficients{};
        uint32_t columns = 0;
        uint32_t rows = 0;
        MakeDecoderBlock(random, round, coefficients, columns, rows);
        FillPixels(prediction, random);
        const bool wide = video::IsWide(coefficients.data());
        std::array<std::array<int16_t, 64>, 2> skipping{};
        std::array<std::vector<uint8_t>, 2> added{};
        for (size_t which = 0; which < implementations.size(); which++) {
            const video::PictureOperations &operations = *implementations[which].operations;
            std::array<int16_t, 64> full{};
            TransformAccurately(implementations[which], coefficients.data(), 0xFF, 0xFF, full.data());
            TransformAccurately(implementations[which], coefficients.data(), columns, rows, skipping[which].data());
            shortcutMismatches[which] += full != skipping[which] ? 1 : 0;

            std::vector<uint8_t> put(prediction.size());
            std::vector<uint8_t> putReference(prediction.size());
            video::PutAccurateInverseTransform(operations, coefficients.data(), columns, rows, wide, put.data(), PITCH);
            operations.putBlock(skipping[which].data(), putReference.data(), PITCH);
            added[which] = prediction;
            std::vector<uint8_t> addReference = prediction;
            video::AddAccurateInverseTransform(operations, coefficients.data(), columns, rows, wide, added[which].data(), PITCH);
            operations.addBlock(skipping[which].data(), addReference.data(), PITCH);
            operations.finishSIMD();
            outputMismatches[which] += put != putReference || added[which] != addReference ? 1 : 0;
        }
        implementationMismatches += skipping[0] != skipping[1] || added[0] != added[1] ? 1 : 0;
    }
    for (size_t which = 0; which < implementations.size(); which++) {
        Report(shortcutMismatches[which] == 0, "inverse transform", "MPEG-2's, %s: %u of %d blocks differ between the full transform and its shortcuts",
               implementations[which].name, shortcutMismatches[which], ROUNDS);
        Report(outputMismatches[which] == 0, "inverse transform",
               "MPEG-2's, %s: %u of %d blocks written or added to pixels differ from the transform's values written or added", implementations[which].name,
               outputMismatches[which], ROUNDS);
    }
    Report(implementationMismatches == 0, "inverse transform", "MPEG-2's: %u of %d blocks differ between the portable and the MMX transform",
           implementationMismatches, ROUNDS);
}

// --- Whole clips

// GPU storage stand-in: three planes of a 64-byte multiple pitch, more than one set, given out in turn.
class TestStorage final : public video::PictureStorageProvider {
public:
    bool ProvideStorage(uint32_t lumaWidth, uint32_t lumaRows, int heldIdentifier, video::PictureStorage *storage) override
    {
        next = (next + 1) % static_cast<int>(sets.size());
        if (next == heldIdentifier)
            next = (next + 1) % static_cast<int>(sets.size());
        auto &set = sets[static_cast<size_t>(next)];
        for (int plane = 0; plane < 3; plane++) {
            const uint32_t planeWidth = plane == 0 ? lumaWidth : lumaWidth / 2;
            const uint32_t rows = plane == 0 ? lumaRows : lumaRows / 2;
            const uint32_t pitch = (planeWidth + 64 + 63) / 64 * 64;
            set[static_cast<size_t>(plane)].resize(static_cast<size_t>(pitch) * rows);
            storage->planes[static_cast<size_t>(plane)] = set[static_cast<size_t>(plane)].data();
            storage->pitches[static_cast<size_t>(plane)] = pitch;
            storage->rows[static_cast<size_t>(plane)] = rows;
        }
        storage->identifier = next;
        return true;
    }

private:
    std::array<std::array<std::vector<uint8_t>, 3>, 3> sets;
    int next = 0;
};

// Where a pl_mpeg picture and one of XODK's first differ.
struct Difference {
    int plane = -1;  // -1 when they are the same
    uint32_t row = 0;
    uint32_t column = 0;
    int expected = 0;
    int found = 0;
};

// Compares the luma's first lumaRows rows and the chroma's first half of that.
Difference FindDifference(const plm_frame_t &expected, const video::Frame &found, uint32_t lumaRows)
{
    const plm_plane_t *planes[3] = {&expected.y, &expected.cb, &expected.cr};
    const video::Plane *ours[3] = {&found.luma, &found.blueDifference, &found.redDifference};
    for (int plane = 0; plane < 3; plane++) {
        const plm_plane_t &theirs = *planes[plane];
        const video::Plane &mine = *ours[plane];
        if (mine.width != theirs.width || mine.height < theirs.height)
            return Difference{plane, 0, 0, 0, 0};
        const uint32_t rows = std::min(theirs.height, plane == 0 ? lumaRows : lumaRows / 2);
        for (uint32_t row = 0; row < rows; row++) {
            for (uint32_t column = 0; column < theirs.width; column++) {
                const int their = theirs.data[static_cast<size_t>(row) * theirs.width + column];
                const int my = mine.data[static_cast<size_t>(row) * mine.pitch + column];
                if (their != my)
                    return Difference{plane, row, column, their, my};
            }
        }
    }
    return Difference{};
}

struct Decoded {
    uint32_t pictures = 0;
    double milliseconds = 0.0;
};

// Every picture of pl_mpeg's (into frames, copied), and the time it took.
Decoded DecodeWithPlMpeg(const std::string &path, std::vector<std::vector<uint8_t>> *frames, std::vector<plm_frame_t> *layouts)
{
    Decoded decoded;
    plm_t *player = plm_create_with_filename(path.c_str());
    if (player == nullptr)
        return decoded;
    plm_set_audio_enabled(player, 0);
    auto started = Clock::now();
    while (plm_frame_t *frame = plm_decode_video(player)) {
        decoded.pictures++;
        if (frames == nullptr)
            continue;
        std::vector<uint8_t> bytes;
        for (const plm_plane_t *plane : {&frame->y, &frame->cb, &frame->cr})
            bytes.insert(bytes.end(), plane->data, plane->data + static_cast<size_t>(plane->width) * plane->height);
        frames->push_back(std::move(bytes));
        layouts->push_back(*frame);
    }
    decoded.milliseconds = MillisecondsSince(started);
    plm_destroy(player);
    return decoded;
}

// pl_mpeg's picture index, its planes pointing into the copy of its bytes.
plm_frame_t CopiedFrame(const plm_frame_t &layout, std::vector<uint8_t> &bytes)
{
    plm_frame_t frame = layout;
    frame.y.data = bytes.data();
    frame.cb.data = frame.y.data + static_cast<size_t>(frame.y.width) * frame.y.height;
    frame.cr.data = frame.cb.data + static_cast<size_t>(frame.cb.width) * frame.cb.height;
    return frame;
}

struct Comparison {
    Decoded decoded;
    uint32_t compared = 0;
    int firstDifference = -1;
    Difference difference;
    bool lastPictureCut = false;
    bool opened = false;
};

Comparison DecodeWithXODK(const std::string &path, const video::PictureOperations &operations, bool withStorage,
                          std::vector<std::vector<uint8_t>> *frames, std::vector<plm_frame_t> *layouts, bool rewind)
{
    Comparison comparison;
    video::SetPictureOperations(operations);
    video::ProgramStream stream;
    if (stream.Open(path.c_str()) != video::OpenResult::SUCCESS)
        return comparison;
    std::unique_ptr<video::VideoDecoder> decoder = video::CreateMPEGVideoDecoder(stream);
    if (decoder == nullptr)
        return comparison;
    comparison.opened = true;
    TestStorage storage;
    if (withStorage)
        decoder->SetStorageProvider(&storage);
    for (int pass = 0; pass < (rewind ? 2 : 1); pass++) {
        if (pass == 1) {
            stream.Rewind();
            decoder->Rewind();
        }
        video::Frame frame{};
        int identifier = -1;
        uint32_t index = 0;
        auto started = Clock::now();
        while (decoder->Decode(&frame, &identifier)) {
            if (frames != nullptr && index < frames->size() && comparison.firstDifference < 0) {
                plm_frame_t expected = CopiedFrame((*layouts)[index], (*frames)[index]);
                // pl_mpeg's last picture can lack its last macroblocks: it stops reading a slice when fewer than 23 bits
                // are left in its buffer, which at the end of the stream cuts the last ones off (ffmpeg's decoding
                // agrees with XODK's there). That picture is compared up to its last macroblock row.
                const bool last = index + 1 == frames->size();
                Difference difference = FindDifference(expected, frame, last ? frame.luma.height - 16 : frame.luma.height);
                if (last && difference.plane < 0 && FindDifference(expected, frame, frame.luma.height).plane >= 0)
                    comparison.lastPictureCut = true;
                if (difference.plane >= 0 || (withStorage && identifier < 0) || std::fabs(frame.time - expected.time) > 1e-9) {
                    comparison.firstDifference = static_cast<int>(index);
                    comparison.difference = difference;
                }
                // Both passes compare; the count is a pass's.
                comparison.compared += pass == 0 ? 1 : 0;
            }
            index++;
        }
        if (pass == 0) {
            comparison.decoded.pictures = index;
            comparison.decoded.milliseconds = MillisecondsSince(started);
        } else if (index != comparison.decoded.pictures) {
            comparison.firstDifference = static_cast<int>(index);
        }
    }
    return comparison;
}

// Where XODK's decoder spends its cycles here, by stage (DecodeMeasurements), as shares of its time.
void PrintStages(const std::string &path, const std::string &name)
{
    video::SetPictureOperations(*video::SIMD_PICTURE_OPERATIONS);
    video::ProgramStream stream;
    if (stream.Open(path.c_str()) != video::OpenResult::SUCCESS)
        return;
    std::unique_ptr<video::VideoDecoder> decoder = video::CreateMPEGVideoDecoder(stream);
    if (decoder == nullptr)
        return;
    TestStorage storage;
    decoder->SetStorageProvider(&storage);
    decoder->SetMeasuring(true);
    video::Frame frame{};
    int identifier = -1;
    while (decoder->Decode(&frame, &identifier)) {
        // Only the measurements are wanted.
    }
    const video::DecodeMeasurements &measured = decoder->GetMeasurements();
    static constexpr const char *TYPES[] = {"I", "P", "B"};
    std::string line;
    for (size_t type = 0; type < video::DecodeMeasurements::TYPES; type++) {
        if (measured.pictures[type] == 0)
            continue;
        const double total = static_cast<double>(measured.totalCycles[type]);
        const auto &stages = measured.stageCycles[type];
        const double staged = static_cast<double>(stages[0] + stages[1] + stages[2] + stages[3] + stages[4]);
        char part[200];
        std::snprintf(part, sizeof(part), "%s%s %u: codes %.0f%%, prediction %.0f%%, transform %.0f%%, output %.0f%%, input %.0f%%, read %.0f%%",
                      line.empty() ? "" : "; ",
                      TYPES[type], measured.pictures[type], 100.0 * (total - staged) / total,
                      100.0 * stages[video::DecodeMeasurements::PREDICTION] / total, 100.0 * stages[video::DecodeMeasurements::TRANSFORM] / total,
                      100.0 * stages[video::DecodeMeasurements::OUTPUT] / total, 100.0 * stages[video::DecodeMeasurements::INPUT] / total,
                      100.0 * stages[video::DecodeMeasurements::READ] / total);
        line += part;
    }
    std::printf("video_decoder_host: INFO %s: XODK's cycles here by stage: %s\n", name.c_str(), line.c_str());
}

void TestClip(const std::string &path)
{
    std::vector<std::vector<uint8_t>> frames;
    std::vector<plm_frame_t> layouts;
    Decoded reference = DecodeWithPlMpeg(path, &frames, &layouts);
    const std::string name = std::filesystem::path(path).filename().string();
    if (reference.pictures == 0) {
        Report(false, "clip", "%s: pl_mpeg decoded nothing", name.c_str());
        return;
    }
    struct Variant {
        const char *name;
        const video::PictureOperations *operations;
        bool storage;
        bool rewind;
    };
    const Variant variants[] = {
        {"portable", &video::PORTABLE_PICTURE_OPERATIONS, false, false},
        {"SIMD", video::SIMD_PICTURE_OPERATIONS, false, true},
        {"SIMD into storage", video::SIMD_PICTURE_OPERATIONS, true, false},
    };
    for (const Variant &variant : variants) {
        Comparison comparison = DecodeWithXODK(path, *variant.operations, variant.storage, &frames, &layouts, variant.rewind);
        // pl_mpeg drops a stream's last reference picture when bidirectional ones come last in decode order; XODK gives
        // it (one more picture).
        const bool counts = comparison.decoded.pictures == reference.pictures || comparison.decoded.pictures == reference.pictures + 1;
        Report(comparison.opened && comparison.firstDifference < 0 && counts && comparison.compared == reference.pictures, "clip",
               "%s, %s: %u pictures (pl_mpeg %u), %u compared, %s%s", name.c_str(), variant.name, comparison.decoded.pictures, reference.pictures,
               comparison.compared, comparison.firstDifference < 0 ? "all identical" : "DIFFERENT",
               comparison.lastPictureCut ? " (pl_mpeg's last picture cut off in its last macroblock row)" : "");
        if (comparison.firstDifference >= 0) {
            const Difference &difference = comparison.difference;
            std::printf("    first difference at picture %d, plane %d, row %u, column %u: pl_mpeg %d, XODK %d\n", comparison.firstDifference,
                        difference.plane, difference.row, difference.column, difference.expected, difference.found);
        }
    }

    // Speed here (without the comparison's copies): pl_mpeg, then XODK's portable and SIMD operations.
    Decoded plMpeg = DecodeWithPlMpeg(path, nullptr, nullptr);
    Comparison portable = DecodeWithXODK(path, video::PORTABLE_PICTURE_OPERATIONS, false, nullptr, nullptr, false);
    Comparison simd = DecodeWithXODK(path, *video::SIMD_PICTURE_OPERATIONS, true, nullptr, nullptr, false);
    auto perPicture = [](const Decoded &decoded) {
        return decoded.pictures > 0 ? decoded.milliseconds / decoded.pictures : 0.0;
    };
    std::printf("video_decoder_host: INFO %s: ms a picture here: pl_mpeg %.3f, XODK portable %.3f, XODK SIMD into storage %.3f (%.1fx)\n", name.c_str(),
                perPicture(plMpeg), perPicture(portable.decoded), perPicture(simd.decoded),
                perPicture(simd.decoded) > 0.0 ? perPicture(plMpeg) / perPicture(simd.decoded) : 0.0);
    PrintStages(path, name);
}

// --- MPEG-2 clips against ffmpeg

// How the pictures of one decoding compare with ffmpeg's, plane by plane: the largest difference, the sum of the
// squared differences, the pixels compared and the pixels that differ; with a checksum of every picture (the decodings
// must agree among themselves exactly), the frames' times and the frame rate.
struct OracleComparison {
    bool opened = false;
    uint32_t pictures = 0;
    uint32_t oracleFrames = 0;
    std::array<int, 3> largest{};
    std::array<double, 3> squares{};
    std::array<uint64_t, 3> pixels{};
    std::array<uint64_t, 3> differing{};
    uint64_t checksum = 1469598103934665603ull;
    bool timesIncrease = true;
    double lastTime = 0.0;
    double framesPerSecond = 0.0;
};

// Decodes the clip at path (with operations, into storage or not, twice with a rewind between when rewind) and compares
// its pictures with oracle's, frames of width x height in yuv420p one after another.
OracleComparison CompareWithOracle(const std::string &path, const std::vector<uint8_t> &oracle, const video::PictureOperations &operations,
                                   bool withStorage, bool rewind)
{
    OracleComparison comparison;
    video::SetPictureOperations(operations);
    video::ProgramStream stream;
    if (stream.Open(path.c_str()) != video::OpenResult::SUCCESS)
        return comparison;
    std::unique_ptr<video::VideoDecoder> decoder = video::CreateMPEGVideoDecoder(stream);
    if (decoder == nullptr)
        return comparison;
    comparison.opened = true;
    comparison.framesPerSecond = decoder->GetFramesPerSecond();
    TestStorage storage;
    if (withStorage)
        decoder->SetStorageProvider(&storage);
    const uint32_t width = decoder->GetWidth();
    const uint32_t height = decoder->GetHeight();
    const std::array<uint32_t, 3> widths = {width, (width + 1) / 2, (width + 1) / 2};
    const std::array<uint32_t, 3> heights = {height, (height + 1) / 2, (height + 1) / 2};
    const size_t frameBytes = static_cast<size_t>(widths[0]) * heights[0] + 2 * static_cast<size_t>(widths[1]) * heights[1];
    const size_t oracleFrames = frameBytes > 0 ? oracle.size() / frameBytes : 0;
    comparison.oracleFrames = static_cast<uint32_t>(oracleFrames);
    for (int pass = 0; pass < (rewind ? 2 : 1); pass++) {
        if (pass == 1) {
            stream.Rewind();
            decoder->Rewind();
        }
        video::Frame frame{};
        int identifier = -1;
        uint32_t index = 0;
        uint64_t checksum = 1469598103934665603ull;
        while (decoder->Decode(&frame, &identifier)) {
            if (index > 0 && frame.time <= comparison.lastTime)
                comparison.timesIncrease = false;
            comparison.lastTime = frame.time;
            const video::Plane *planes[3] = {&frame.luma, &frame.blueDifference, &frame.redDifference};
            const uint8_t *expected = index < oracleFrames ? oracle.data() + index * frameBytes : nullptr;
            for (size_t plane = 0; plane < 3; plane++) {
                for (uint32_t row = 0; row < heights[plane]; row++) {
                    const uint8_t *mine = planes[plane]->data + static_cast<size_t>(row) * planes[plane]->pitch;
                    for (uint32_t column = 0; column < widths[plane]; column++)
                        checksum = (checksum ^ mine[column]) * 1099511628211ull;
                    if (expected == nullptr || pass == 1)
                        continue;
                    const uint8_t *theirs = expected + static_cast<size_t>(row) * widths[plane];
                    for (uint32_t column = 0; column < widths[plane]; column++) {
                        const int difference = std::abs(static_cast<int>(mine[column]) - theirs[column]);
                        comparison.largest[plane] = std::max(comparison.largest[plane], difference);
                        comparison.squares[plane] += static_cast<double>(difference) * difference;
                        comparison.differing[plane] += difference != 0 ? 1 : 0;
                    }
                    comparison.pixels[plane] += widths[plane];
                }
                if (expected != nullptr)
                    expected += static_cast<size_t>(widths[plane]) * heights[plane];
            }
            index++;
        }
        if (pass == 0) {
            comparison.pictures = index;
            comparison.checksum = checksum;
        } else if (checksum != comparison.checksum || index != comparison.pictures) {
            // The second pass decodes other pictures than the first.
            comparison.checksum = 0;
        }
    }
    return comparison;
}

double PeakSignalToNoise(double squares, uint64_t pixels)
{
    if (pixels == 0)
        return 0.0;
    if (squares == 0.0)
        return INFINITY;
    return 10.0 * std::log10(255.0 * 255.0 * static_cast<double>(pixels) / squares);
}

// Which MPEG-2 features the clip used, from the decoder's counts.
std::string DescribeCoverage(const std::string &path)
{
    video::SetPictureOperations(*video::SIMD_PICTURE_OPERATIONS);
    video::ProgramStream stream;
    if (stream.Open(path.c_str()) != video::OpenResult::SUCCESS)
        return "";
    std::unique_ptr<video::VideoDecoder> decoder = video::CreateMPEGVideoDecoder(stream);
    if (decoder == nullptr)
        return "";
    decoder->SetMeasuring(true);
    video::Frame frame{};
    int identifier = -1;
    while (decoder->Decode(&frame, &identifier)) {
        // Only the counts are wanted.
    }
    const video::DecodeMeasurements &counted = decoder->GetMeasurements();
    char text[400];
    std::snprintf(text, sizeof(text),
                  "%s, %u I %u P %u B pictures (%u field pictures); macroblocks %u coded (%u intra, %u with concealment vectors, %u in Table B-15), "
                  "%u skipped, %u field DCT; predicted by frame %u, field %u, 16x8 %u, dual prime %u",
                  decoder->IsInterlaced() ? "interlaced" : "progressive", counted.pictures[0], counted.pictures[1], counted.pictures[2],
                  counted.fieldPictures, counted.codedMacroblocks, counted.intraMacroblocks, counted.concealmentMacroblocks, counted.tableOneMacroblocks,
                  counted.skippedMacroblocks, counted.fieldTransformMacroblocks, counted.predictedMacroblocks[0], counted.predictedMacroblocks[1],
                  counted.predictedMacroblocks[2], counted.predictedMacroblocks[3]);
    return text;
}

// The limits a clip's pictures must keep to against ffmpeg's: the inverse transforms differ within IEEE 1180's
// accuracy, and the differences may grow along a chain of predicted pictures, but stay small (on 2026-11-27 the
// largest was 5, the lowest luma PSNR 61 dB, after 150 pictures of one group).
constexpr double LEAST_LUMA_PSNR = 55.0;
constexpr int LARGEST_DIFFERENCE = 8;

void TestMPEG2Clip(const std::string &path, const std::string &oraclePath)
{
    const std::string name = std::filesystem::path(path).filename().string();
    std::ifstream file(oraclePath, std::ios::binary);
    const std::vector<uint8_t> oracle((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (oracle.empty()) {
        Report(false, "MPEG-2 clip", "%s: no ffmpeg pictures in %s", name.c_str(), oraclePath.c_str());
        return;
    }
    struct Variant {
        const char *name;
        const video::PictureOperations *operations;
        bool storage;
        bool rewind;
    };
    const Variant variants[] = {
        {"portable", &video::PORTABLE_PICTURE_OPERATIONS, false, false},
        {"SIMD", video::SIMD_PICTURE_OPERATIONS, false, true},
        {"SIMD into storage", video::SIMD_PICTURE_OPERATIONS, true, false},
    };
    uint64_t firstChecksum = 0;
    for (const Variant &variant : variants) {
        const OracleComparison comparison = CompareWithOracle(path, oracle, *variant.operations, variant.storage, variant.rewind);
        if (!comparison.opened) {
            Report(false, "MPEG-2 clip", "%s, %s: did not open", name.c_str(), variant.name);
            continue;
        }
        if (firstChecksum == 0)
            firstChecksum = comparison.checksum;
        const std::array<double, 3> psnr = {PeakSignalToNoise(comparison.squares[0], comparison.pixels[0]),
                                            PeakSignalToNoise(comparison.squares[1], comparison.pixels[1]),
                                            PeakSignalToNoise(comparison.squares[2], comparison.pixels[2])};
        const int largest = std::max({comparison.largest[0], comparison.largest[1], comparison.largest[2]});
        const uint64_t differing = comparison.differing[0] + comparison.differing[1] + comparison.differing[2];
        const uint64_t compared = comparison.pixels[0] + comparison.pixels[1] + comparison.pixels[2];
        const bool same = comparison.checksum == firstChecksum && comparison.checksum != 0;
        const uint32_t oracleFrames = comparison.oracleFrames;
        Report(same && comparison.timesIncrease && psnr[0] >= LEAST_LUMA_PSNR && largest <= LARGEST_DIFFERENCE && comparison.pictures == oracleFrames,
               "MPEG-2 clip",
               "%s, %s: %u pictures (ffmpeg %u); against ffmpeg largest difference %d (Y %d, Cb %d, Cr %d), PSNR Y %.1f dB, Cb %.1f, Cr %.1f, "
               "%.4f%% of samples differ; %s%s",
               name.c_str(), variant.name, comparison.pictures, oracleFrames, largest, comparison.largest[0], comparison.largest[1],
               comparison.largest[2], psnr[0], psnr[1], psnr[2], compared > 0 ? 100.0 * static_cast<double>(differing) / static_cast<double>(compared) : 0.0,
               same ? "the same pictures as the other decodings" : "DIFFERENT pictures from the other decodings",
               comparison.timesIncrease ? "" : ", times NOT increasing");
        if (variant.storage) {
            const double periods = comparison.pictures > 1 ? comparison.lastTime * comparison.framesPerSecond / (comparison.pictures - 1) : 0.0;
            std::printf("video_decoder_host: INFO %s: a picture is shown %.3f frame periods on average\n", name.c_str(), periods);
        }
    }
    // Speed here, without the comparison: XODK's portable and SIMD operations.
    const Comparison portable = DecodeWithXODK(path, video::PORTABLE_PICTURE_OPERATIONS, false, nullptr, nullptr, false);
    const Comparison simd = DecodeWithXODK(path, *video::SIMD_PICTURE_OPERATIONS, true, nullptr, nullptr, false);
    auto perPicture = [](const Decoded &decoded) {
        return decoded.pictures > 0 ? decoded.milliseconds / decoded.pictures : 0.0;
    };
    std::printf("video_decoder_host: INFO %s: ms a picture here: XODK portable %.3f, XODK SIMD into storage %.3f\n", name.c_str(), perPicture(portable.decoded),
                perPicture(simd.decoded));
    PrintStages(path, name);
    std::printf("video_decoder_host: INFO %s: %s\n", name.c_str(), DescribeCoverage(path).c_str());
}

// --- Seeking

// How far the first picture after a seek may be from the time asked for (about a group of pictures, and the search's
// aim), the pictures compared with ffmpeg's after each seek, and the largest a seek may take here.
constexpr double SEEK_TOLERANCE_SECONDS = 1.0;
constexpr uint32_t SEEK_COMPARED_PICTURES = 16;
constexpr double SEEK_MOST_MILLISECONDS = 500.0;
// Clips smaller than this are compared with ffmpeg's pictures (found by number: ffmpeg's time stamps are a picture off
// the packets' where several pictures begin in a packet, and it drops pictures without one when selecting by time);
// larger ones, where ffmpeg would decode for minutes, with XODK's own decoding after a seek this far before.
constexpr uintmax_t SEEK_COUNTED_BYTES = 256 * 1024 * 1024;
constexpr double SEEK_EARLIER_SECONDS = 5.0;

// ffmpeg's decoding of count pictures of the clip at path from picture firstPicture (counted from the first, in display
// order), in yuv420p one after another.
std::vector<uint8_t> DecodeWithFFmpeg(const std::string &path, uint32_t firstPicture, uint32_t count)
{
    char command[1024];
    std::snprintf(command, sizeof(command),
                  "ffmpeg -hide_banner -loglevel error -i '%s' -an -vf 'select=gte(n\\,%u)' -frames:v %u -fps_mode passthrough -f rawvideo -pix_fmt yuv420p -",
                  path.c_str(), firstPicture, count);
    std::vector<uint8_t> bytes;
    std::FILE *pipe = popen(command, "r");
    if (pipe == nullptr)
        return bytes;
    std::array<uint8_t, 65536> chunk{};
    for (size_t read = 0; (read = std::fread(chunk.data(), 1, chunk.size(), pipe)) > 0;)
        bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(read));
    pclose(pipe);
    return bytes;
}

// XODK's decoding of count pictures of the clip at path from the one at seconds on, in yuv420p one after another,
// reached by a seek SEEK_EARLIER_SECONDS before it (so through other intra pictures than a seek to seconds).
std::vector<uint8_t> DecodeAfterEarlierSeek(const std::string &path, double seconds, uint32_t count)
{
    std::vector<uint8_t> bytes;
    video::ProgramStream stream;
    if (stream.Open(path.c_str()) != video::OpenResult::SUCCESS)
        return bytes;
    std::unique_ptr<video::VideoDecoder> decoder = video::CreateMPEGVideoDecoder(stream);
    double landed = 0.0;
    if (decoder == nullptr || !stream.SeekToTime(std::max(0.0, seconds - SEEK_EARLIER_SECONDS), &landed))
        return bytes;
    if (seconds - SEEK_EARLIER_SECONDS <= 0.0)
        decoder->Rewind();
    else
        decoder->Resynchronize(landed);
    const double quarterPeriod = 0.25 / decoder->GetFramesPerSecond();
    video::Frame frame{};
    int identifier = -1;
    uint32_t taken = 0;
    while (taken < count && decoder->Decode(&frame, &identifier)) {
        if (frame.time < seconds - quarterPeriod)
            continue;
        const video::Plane *planes[3] = {&frame.luma, &frame.blueDifference, &frame.redDifference};
        for (int plane = 0; plane < 3; plane++) {
            const uint32_t width = plane == 0 ? frame.width : (frame.width + 1) / 2;
            const uint32_t height = plane == 0 ? frame.height : (frame.height + 1) / 2;
            for (uint32_t row = 0; row < height; row++) {
                const uint8_t *start = planes[plane]->data + static_cast<size_t>(row) * planes[plane]->pitch;
                bytes.insert(bytes.end(), start, start + width);
            }
        }
        taken++;
    }
    return bytes;
}

// Seeks the clip at path to each of times (in their order, so later ones may go back), and checks the pictures there.
void TestSeeking(const std::string &path, std::initializer_list<double> times)
{
    const std::string name = std::filesystem::path(path).filename().string();
    video::SetPictureOperations(*video::SIMD_PICTURE_OPERATIONS);
    video::ProgramStream stream;
    if (stream.Open(path.c_str()) != video::OpenResult::SUCCESS) {
        Report(false, "seek", "%s: did not open", name.c_str());
        return;
    }
    std::unique_ptr<video::VideoDecoder> decoder = video::CreateMPEGVideoDecoder(stream);
    if (decoder == nullptr) {
        Report(false, "seek", "%s: no decoder", name.c_str());
        return;
    }
    const double duration = stream.GetDurationSeconds();
    const double period = 1.0 / decoder->GetFramesPerSecond();
    const uint32_t width = decoder->GetWidth();
    const uint32_t height = decoder->GetHeight();
    const std::array<uint32_t, 3> widths = {width, (width + 1) / 2, (width + 1) / 2};
    const std::array<uint32_t, 3> heights = {height, (height + 1) / 2, (height + 1) / 2};
    const size_t frameBytes = static_cast<size_t>(widths[0]) * heights[0] + 2 * static_cast<size_t>(widths[1]) * heights[1];
    for (const double asked : times) {
        const double target = std::clamp(asked, 0.0, duration);
        const Clock::time_point started = Clock::now();
        double landed = 0.0;
        const bool sought = stream.SeekToTime(target, &landed);
        if (target <= 0.0)
            decoder->Rewind();
        else
            decoder->Resynchronize(landed);
        video::Frame frame{};
        int identifier = -1;
        const bool decoded = sought && decoder->Decode(&frame, &identifier);
        const double spent = MillisecondsSince(started);
        if (!decoded) {
            // Past the last intra picture there is nothing to show: only the end may do that.
            Report(target >= duration - SEEK_TOLERANCE_SECONDS, "seek", "%s to %.1f s: no picture there (%.1f ms)", name.c_str(), target, spent);
            continue;
        }
        const double firstTime = frame.time;
        const bool byFFmpeg = std::filesystem::file_size(path) < SEEK_COUNTED_BYTES;
        const auto firstPicture = static_cast<uint32_t>(std::llround(firstTime / period));
        const std::vector<uint8_t> oracle = byFFmpeg ? DecodeWithFFmpeg(path, firstPicture, SEEK_COMPARED_PICTURES)
                                                     : DecodeAfterEarlierSeek(path, firstTime, SEEK_COMPARED_PICTURES);
        const size_t oracleFrames = frameBytes > 0 ? oracle.size() / frameBytes : 0;
        double squares = 0.0;
        uint64_t pixels = 0;
        int largest = 0;
        uint32_t compared = 0;
        bool evenlySpaced = true;
        double lastTime = firstTime;
        for (uint32_t index = 0; index < SEEK_COMPARED_PICTURES && index < oracleFrames; index++) {
            if (index > 0) {
                if (!decoder->Decode(&frame, &identifier))
                    break;
                evenlySpaced = evenlySpaced && frame.time > lastTime && frame.time - lastTime < 3.5 * period;
                lastTime = frame.time;
            }
            const video::Plane *planes[3] = {&frame.luma, &frame.blueDifference, &frame.redDifference};
            const uint8_t *expected = oracle.data() + index * frameBytes;
            for (size_t plane = 0; plane < 3; plane++) {
                for (uint32_t row = 0; row < heights[plane]; row++) {
                    const uint8_t *mine = planes[plane]->data + static_cast<size_t>(row) * planes[plane]->pitch;
                    const uint8_t *theirs = expected + static_cast<size_t>(row) * widths[plane];
                    for (uint32_t column = 0; column < widths[plane]; column++) {
                        const int difference = std::abs(static_cast<int>(mine[column]) - theirs[column]);
                        largest = std::max(largest, difference);
                        if (plane == 0)
                            squares += static_cast<double>(difference) * difference;
                    }
                    pixels += plane == 0 ? widths[plane] : 0;
                }
                expected += static_cast<size_t>(widths[plane]) * heights[plane];
            }
            compared++;
        }
        const double psnr = PeakSignalToNoise(squares, pixels);
        const bool near = std::fabs(firstTime - target) <= SEEK_TOLERANCE_SECONDS;
        Report(near && compared == std::min<size_t>(SEEK_COMPARED_PICTURES, oracleFrames) && compared > 0 && psnr >= LEAST_LUMA_PSNR
                   && largest <= LARGEST_DIFFERENCE && evenlySpaced && spent < SEEK_MOST_MILLISECONDS,
               "seek", "%s to %.1f s: landed at a pack of %.2f s, first picture %.3f s (%+.3f s) after %.1f ms; %u pictures against %s from there: "
               "largest difference %d, PSNR Y %.1f dB%s",
               name.c_str(), target, landed, firstTime, firstTime - target, spent, compared,
               byFFmpeg ? "ffmpeg's" : "those after an earlier seek", largest, psnr, evenlySpaced ? "" : ", times NOT evenly spaced");
    }
}

// Writes every picture of the clip at path into the file at output as ffmpeg's -f rawvideo -pix_fmt yuv420p does (the
// picture's size, no padding), to find where a clip differs from ffmpeg's decoding of it.
bool DecodeToFile(const char *path, const char *output)
{
    video::ProgramStream stream;
    if (stream.Open(path) != video::OpenResult::SUCCESS)
        return false;
    std::unique_ptr<video::VideoDecoder> decoder = video::CreateMPEGVideoDecoder(stream);
    std::FILE *file = std::fopen(output, "wb");
    if (decoder == nullptr || file == nullptr) {
        if (file != nullptr)
            std::fclose(file);
        return false;
    }
    video::Frame frame{};
    int identifier = -1;
    bool written = true;
    while (decoder->Decode(&frame, &identifier)) {
        const video::Plane *planes[3] = {&frame.luma, &frame.blueDifference, &frame.redDifference};
        for (int plane = 0; plane < 3; plane++) {
            const uint32_t width = plane == 0 ? frame.width : (frame.width + 1) / 2;
            const uint32_t height = plane == 0 ? frame.height : (frame.height + 1) / 2;
            for (uint32_t row = 0; row < height; row++)
                written = written && std::fwrite(planes[plane]->data + static_cast<size_t>(row) * planes[plane]->pitch, 1, width, file) == width;
        }
    }
    return std::fclose(file) == 0 && written;
}

}  // namespace

int main(int argumentCount, char **arguments)
{
    if (argumentCount == 4 && std::strcmp(arguments[1], "--decode-to-yuv") == 0)
        return DecodeToFile(arguments[2], arguments[3]) ? 0 : 1;
    if (argumentCount >= 4 && std::strcmp(arguments[1], "--seek") == 0) {
        for (int index = 3; index < argumentCount; index++)
            TestSeeking(arguments[2], {std::atof(arguments[index])});
        std::printf("video_decoder_host: done, %d failed\n", failures);
        return failures == 0 ? 0 : 1;
    }
    if (argumentCount == 3 && std::strcmp(arguments[1], "--write-mpeg2-streams") == 0) {
        const bool written = tests::mpeg2_writer::WriteTestStreams(arguments[2]);
        if (!written)
            std::fprintf(stderr, "video_decoder_host: the streams could not be written into %s\n", arguments[2]);
        return written ? 0 : 1;
    }
    TestCodeTables();
    TestPictureOperations();
    TestInverseTransform();
    TestAccurateInverseTransform();
    // MPEG-1 clips against pl_mpeg; MPEG-2 ones against ffmpeg's pictures beside them (the console test's MPEG-2 clips
    // have none: this test has its own).
    std::vector<std::string> clips;
    for (int index = 1; index < argumentCount; index++) {
        for (const auto &entry : std::filesystem::directory_iterator(arguments[index])) {
            if (entry.path().extension() == ".mpg")
                clips.push_back(entry.path().string());
        }
    }
    std::sort(clips.begin(), clips.end());
    for (const std::string &clip : clips) {
        const std::string name = std::filesystem::path(clip).filename().string();
        if (name == "sync_320x240_5min.mpg")
            TestSeeking(clip, {120.0, 30.5, 299.0, 0.0, 250.0, 400.0, 1.0});
        else if (name == "mpeg2_sync_720x480_1min.mpg")
            TestSeeking(clip, {20.0, 5.0, 59.0, 0.0, 45.5, 70.0});
        video::ProgramStream stream;
        const video::OpenResult opened = stream.Open(clip.c_str());
        const std::string oracle = std::filesystem::path(clip).replace_extension(".yuv").string();
        if (opened == video::OpenResult::SUCCESS && stream.GetVideoCodec() == video::VideoCodec::MPEG1)
            TestClip(clip);
        else if (opened == video::OpenResult::SUCCESS && std::filesystem::exists(oracle))
            TestMPEG2Clip(clip, oracle);
        else
            std::printf("video_decoder_host: INFO %s: %s, not compared here\n", clip.c_str(),
                        opened == video::OpenResult::SUCCESS ? "MPEG-2 without ffmpeg's pictures" : "does not open");
    }
    std::printf("video_decoder_host: done, %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
