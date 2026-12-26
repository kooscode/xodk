// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The video playback tests, on the clips the Makefile makes with ffmpeg (D:\clips) and OXOS's boot video: opening (the
// results for a missing file, a file that is not a program stream, and the MPEG-2 the player does not decode: 4:2:2,
// only AC-3 sound), what Open says of each clip (MPEG-1 and MPEG-2, interlaced or not, the aspect ratio), decoding
// every picture of each clip, every MPEG-1 picture against pl_mpeg's decoder (bit for bit, with checksums) and every
// MPEG-2 picture of the SIMD decoding against the portable one here on the console, the decode benchmark (pl_mpeg's
// speed and XODK's, by picture type and stage), the GPU's colour conversion against BT.601 worked out on the processor
// (on colour bars and ramps made here, and on decoded MPEG-1 and MPEG-2 pictures), the speed of the two ways to convert
// on the GPU (Y, Cb, Cr planes through the register combiners, which XODK uses, against a YUY2 texture the texture unit
// converts), playing 640 x 480, 848 x 480, 720 x 480 interlaced and 1280 x 720 clips with MP2 sound and a clip with MP3
// sound, the drift of the picture from the sound over a five-minute MPEG-1 clip and a one-minute interlaced MPEG-2 one,
// seeking in those two (frame by frame, and while they play: forward, back, to the start and past the end, the first
// picture after each seek near the time asked for, the picture with the sound after it, and how long each seek took),
// stopping, and the C API; and the colour probe, which logs what the GPU's texture filter and register combiners give
// for known inputs (where the console loses precision). Each check prints PASS or FAIL to the debug output
// ("video_playback: PASS ..."), speed lines print as INFO, and the status screen (tests/common/test_status.hpp) shows
// the progress over the GPU's frames; then the title keeps the verdict on the screen.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <xodk.h>
#include <xodk.hpp>
#include <string>
#include <thread>
#include <vector>

#include "media/video/picture_operations.h"
#include "media/video/picture_renderer.h"
#include "media/video/video_decoder.h"
#include "test_status.hpp"

#include <pl_mpeg.h>

namespace status = tests::status;
namespace video = xodk::media::video;
namespace gpu = xodk::graphics::gpu;
namespace shader = xodk::graphics::shader;

namespace {

using Clock = std::chrono::steady_clock;

constexpr const char *BARS_CLIP = "D:\\clips\\bars_640x480.mpg";
constexpr const char *PATTERN_CLIP = "D:\\clips\\pattern_1280x720.mpg";
constexpr const char *MP3_CLIP = "D:\\clips\\mandelbrot_640x480_mp3.mpg";
constexpr const char *LONG_CLIP = "D:\\clips\\sync_320x240_5min.mpg";
constexpr const char *BIDIRECTIONAL_CLIP = "D:\\clips\\pattern_1280x720_bidirectional.mpg";
constexpr const char *MPEG2_STREAM_CLIP = "D:\\clips\\mpeg2_program_stream.mpg";
constexpr const char *MPEG2_VIDEO_CLIP = "D:\\clips\\mpeg2_video.mpg";
constexpr const char *MPEG2_422_CLIP = "D:\\clips\\mpeg2_422.mpg";
constexpr const char *MPEG2_AC3_CLIP = "D:\\clips\\mpeg2_ac3_sound.mpg";
constexpr const char *MPEG2_BARS_CLIP = "D:\\clips\\mpeg2_bars_720x480.mpg";
constexpr const char *MPEG2_PATTERN_CLIP = "D:\\clips\\mpeg2_pattern_1280x720.mpg";
constexpr const char *MPEG2_SYNC_CLIP = "D:\\clips\\mpeg2_sync_720x480_1min.mpg";
constexpr const char *BOOT_VIDEO_CLIP = "D:\\clips\\oxos_boot_video.mpg";

int failures = 0;

void Report(bool passed, const char *check, const std::string &detail)
{
    if (!passed)
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "video_playback: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
}

void Inform(const std::string &line)
{
    status::Report(status::Verdict::INFO, "video_playback: INFO %s\n", line.c_str());
}

// Whether OXOS's boot video is on the disc: the build copies it only where it finds OXOS's sources (the Makefile), and
// without it the checks on that clip are skipped.
bool bootVideoPresent = false;

void FindBootVideo()
{
    std::FILE *file = std::fopen(BOOT_VIDEO_CLIP, "rb");
    bootVideoPresent = file != nullptr;
    if (file != nullptr)
        std::fclose(file);
    else
        status::Report(status::Verdict::SKIP, "video_playback: SKIP %s is not on the disc: its checks are left out\n", BOOT_VIDEO_CLIP);
}

std::string Text(const char *format, ...) __attribute__((format(printf, 1, 2)));

std::string Text(const char *format, ...)
{
    char text[320];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    return text;
}

double MillisecondsSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// --- BT.601 on the processor

struct Color {
    int red;
    int green;
    int blue;
};

int Channel(double value)
{
    return static_cast<int>(std::clamp(std::lround(value), 0L, 255L));
}

// Studio-range Y, Cb, Cr to RGB with BT.601's matrix.
Color ConvertBT601(double luma, double blue, double red)
{
    double y = 1.16438 * (luma - 16.0);
    return Color{Channel(y + 1.59603 * (red - 128.0)), Channel(y - 0.39176 * (blue - 128.0) - 0.81297 * (red - 128.0)),
                 Channel(y + 2.01723 * (blue - 128.0))};
}

// A chroma plane's value at a picture pixel as the GPU's bilinear filter takes it: the plane's texels at half the
// picture's size, sampled at the pixel centre's place among them, clamped at the edges.
double SampleChroma(const video::Plane &plane, uint32_t planeWidth, uint32_t planeHeight, uint32_t x, uint32_t y)
{
    double u = (x + 0.5) / 2.0 - 0.5;
    double v = (y + 0.5) / 2.0 - 0.5;
    int left = static_cast<int>(std::floor(u));
    int top = static_cast<int>(std::floor(v));
    double across = u - left;
    double down = v - top;
    auto texel = [&](int column, int row) {
        column = std::clamp(column, 0, static_cast<int>(planeWidth) - 1);
        row = std::clamp(row, 0, static_cast<int>(planeHeight) - 1);
        return static_cast<double>(plane.data[static_cast<size_t>(row) * plane.pitch + static_cast<size_t>(column)]);
    };
    double upper = texel(left, top) * (1.0 - across) + texel(left + 1, top) * across;
    double lower = texel(left, top + 1) * (1.0 - across) + texel(left + 1, top + 1) * across;
    return upper * (1.0 - down) + lower * down;
}

Color ReferenceAt(const video::Frame &frame, uint32_t x, uint32_t y)
{
    double luma = frame.luma.data[static_cast<size_t>(y) * frame.luma.pitch + x];
    uint32_t chromaWidth = (frame.width + 1) / 2;
    uint32_t chromaHeight = (frame.height + 1) / 2;
    return ConvertBT601(luma, SampleChroma(frame.blueDifference, chromaWidth, chromaHeight, x, y),
                        SampleChroma(frame.redDifference, chromaWidth, chromaHeight, x, y));
}

// A pixel of the back buffer, read by the processor after the GPU is idle.
Color ScreenAt(uint32_t x, uint32_t y)
{
    const auto *line = reinterpret_cast<const uint8_t *>(gpu::GetBackBuffer()) + static_cast<size_t>(y) * gpu::GetFramebufferPitch();
    uint32_t pixel = reinterpret_cast<const volatile uint32_t *>(line)[x];
    return Color{static_cast<int>((pixel >> 16) & 0xFF), static_cast<int>((pixel >> 8) & 0xFF), static_cast<int>(pixel & 0xFF)};
}

int Difference(const Color &first, const Color &second)
{
    return std::max({std::abs(first.red - second.red), std::abs(first.green - second.green), std::abs(first.blue - second.blue)});
}

// How far the screen is from the reference over a picture drawn at (0, 0) at its size, every step pixels (the part of
// it on the screen: a 720-pixel-wide picture on a 640-pixel-wide screen is cut at the screen's edge).
struct Comparison {
    int largest = 0;
    double average = 0.0;
    double withinTwo = 0.0;  // the share of pixels at most 2 off
    uint32_t worstX = 0;
    uint32_t worstY = 0;
    Color worstScreen{};
    Color worstReference{};
};

Comparison Compare(const video::Frame &frame, uint32_t step)
{
    Comparison result;
    uint64_t total = 0;
    uint64_t count = 0;
    uint64_t close = 0;
    const uint32_t width = std::min(frame.width, gpu::GetFramebufferWidth());
    const uint32_t height = std::min(frame.height, gpu::GetFramebufferHeight());
    for (uint32_t y = 0; y < height; y += step) {
        for (uint32_t x = 0; x < width; x += step) {
            Color reference = ReferenceAt(frame, x, y);
            Color screen = ScreenAt(x, y);
            int difference = Difference(screen, reference);
            total += static_cast<uint64_t>(difference);
            count++;
            close += difference <= 2 ? 1 : 0;
            if (difference > result.largest) {
                result.largest = difference;
                result.worstX = x;
                result.worstY = y;
                result.worstScreen = screen;
                result.worstReference = reference;
            }
        }
    }
    result.average = count > 0 ? static_cast<double>(total) / count : 0.0;
    result.withinTwo = count > 0 ? static_cast<double>(close) / count : 0.0;
    return result;
}

std::string Describe(const Comparison &comparison)
{
    return Text("largest difference %d at (%lu, %lu): screen (%d, %d, %d), BT.601 (%d, %d, %d); average %.2f, %.1f%% within 2", comparison.largest,
                static_cast<unsigned long>(comparison.worstX), static_cast<unsigned long>(comparison.worstY), comparison.worstScreen.red,
                comparison.worstScreen.green, comparison.worstScreen.blue, comparison.worstReference.red, comparison.worstReference.green,
                comparison.worstReference.blue, comparison.average, comparison.withinTwo * 100.0);
}

// Clears the back buffer, draws frame at (0, 0) at its size, and waits for the GPU.
bool DrawAtOrigin(video::Video &clip, const video::Frame &frame)
{
    gpu::TargetBackBuffer();
    gpu::Fill(0, 0, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight()), 0xFF000000);
    bool drawn = video::DrawFrame(clip, frame, {0, 0, static_cast<int>(frame.width), static_cast<int>(frame.height)});
    gpu::WaitForIdle();
    return drawn;
}

// --- Opening

void TestOpening()
{
    struct Expected {
        const char *path;
        video::OpenResult result;
    };
    // The MPEG-2 the player does not decode is refused (the debug output names why); MPEG-2 in MPEG-2 packs and in
    // MPEG-1 packs opens.
    const Expected expected[] = {
        {"D:\\clips\\missing.mpg", video::OpenResult::CANNOT_OPEN},
        {"D:\\default.xbe", video::OpenResult::NOT_A_PROGRAM_STREAM},
        {MPEG2_422_CLIP, video::OpenResult::MPEG2_NOT_SUPPORTED},
        {MPEG2_AC3_CLIP, video::OpenResult::MPEG2_NOT_SUPPORTED},
        {MPEG2_STREAM_CLIP, video::OpenResult::SUCCESS},
        {MPEG2_VIDEO_CLIP, video::OpenResult::SUCCESS},
    };
    for (const Expected &each : expected) {
        video::Video *clip = nullptr;
        video::OpenResult result = video::Open(each.path, &clip);
        const bool opened = result == video::OpenResult::SUCCESS;
        const bool mpeg2 = opened && video::GetInformation(*clip).videoCodec == video::VideoCodec::MPEG2;
        Report(result == each.result && (clip != nullptr) == opened && (!opened || mpeg2), "open result",
               Text("%s: %s%s", each.path, video::DescribeOpenResult(result), opened ? (mpeg2 ? ", MPEG-2" : ", NOT MPEG-2") : ""));
        video::Close(clip);
    }

    struct Clip {
        const char *path;
        uint32_t width;
        uint32_t height;
        double framesPerSecond;
        video::AudioCodec codec;
        uint32_t sampleRate;
        double durationSeconds;
        video::VideoCodec videoCodec;
        bool interlaced;
        double pixelAspectRatio;
    };
    // The interlaced bars are 4:3 on a 720 x 480 picture: pixels 8/9 as wide as high.
    const Clip clips[] = {
        {BARS_CLIP, 640, 480, 30.0, video::AudioCodec::MP2, 48000, 10.0, video::VideoCodec::MPEG1, false, 1.0},
        {PATTERN_CLIP, 1280, 720, 30.0, video::AudioCodec::MP2, 48000, 10.0, video::VideoCodec::MPEG1, false, 1.0},
        {MP3_CLIP, 640, 480, 25.0, video::AudioCodec::MP3, 44100, 8.0, video::VideoCodec::MPEG1, false, 1.0},
        {LONG_CLIP, 320, 240, 30.0, video::AudioCodec::MP2, 48000, 300.0, video::VideoCodec::MPEG1, false, 1.0},
        {MPEG2_BARS_CLIP, 720, 480, 29.97, video::AudioCodec::MP2, 48000, 10.0, video::VideoCodec::MPEG2, true, 8.0 / 9.0},
        {MPEG2_PATTERN_CLIP, 1280, 720, 30.0, video::AudioCodec::MP2, 48000, 10.0, video::VideoCodec::MPEG2, false, 1.0},
        {MPEG2_SYNC_CLIP, 720, 480, 30.0, video::AudioCodec::MP2, 48000, 60.0, video::VideoCodec::MPEG2, true, 1.0},
        {BOOT_VIDEO_CLIP, 848, 480, 30.0, video::AudioCodec::MP2, 48000, 8.0, video::VideoCodec::MPEG2, false, 1.0},
    };
    for (const Clip &each : clips) {
        if (!bootVideoPresent && std::strcmp(each.path, BOOT_VIDEO_CLIP) == 0)
            continue;
        video::Video *clip = nullptr;
        video::OpenResult result = video::Open(each.path, &clip);
        if (result != video::OpenResult::SUCCESS) {
            Report(false, "open", Text("%s: %s", each.path, video::DescribeOpenResult(result)));
            continue;
        }
        video::Information information = video::GetInformation(*clip);
        // The duration is from the first video time stamp to the last: a frame or a few short of the clip's length (the
        // still colour bars' last packets carry none).
        bool matches = information.width == each.width && information.height == each.height
                       && std::fabs(information.framesPerSecond - each.framesPerSecond) < 0.01 && information.audioCodec == each.codec
                       && information.sampleRate == each.sampleRate && information.audioChannels == 2
                       && std::fabs(information.durationSeconds - each.durationSeconds) < 0.5 && information.videoCodec == each.videoCodec
                       && information.interlaced == each.interlaced && std::fabs(information.pixelAspectRatio - each.pixelAspectRatio) < 0.01;
        Report(matches, "open information",
               Text("%s: %s%s, %lu x %lu, pixels %.3f wide, %.3f fps, %s %lu Hz %lu channels, %.3f s", each.path,
                    video::DescribeVideoCodec(information.videoCodec), information.interlaced ? " interlaced" : "",
                    static_cast<unsigned long>(information.width), static_cast<unsigned long>(information.height), information.pixelAspectRatio,
                    information.framesPerSecond, video::DescribeAudioCodec(information.audioCodec), static_cast<unsigned long>(information.sampleRate),
                    static_cast<unsigned long>(information.audioChannels), information.durationSeconds));
        video::Close(clip);
    }
}

// --- Decoding

void TestDecoding(const char *path, uint32_t expectedFrames)
{
    video::Video *clip = nullptr;
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "decode", Text("%s did not open", path));
        return;
    }
    double framePeriod = 1.0 / video::GetInformation(*clip).framesPerSecond;
    uint32_t checksums[2] = {};
    uint32_t counts[2] = {};
    bool evenlySpaced = true;
    double decodeMilliseconds = 0.0;
    for (int pass = 0; pass < 2; pass++) {
        video::Rewind(*clip);
        video::Frame frame{};
        double expectedTime = 0.0;
        auto started = Clock::now();
        while (video::NextFrame(*clip, &frame)) {
            if (std::fabs(frame.time - expectedTime) > 0.001)
                evenlySpaced = false;
            expectedTime += framePeriod;
            // A sum over a diagonal of each picture, to see that a second pass decodes the same pictures.
            for (uint32_t step = 0; step < 64; step++)
                checksums[pass] += frame.luma.data[(frame.height - 1) * step / 63 * frame.luma.pitch + (frame.width - 1) * step / 63] * (counts[pass] + 1);
            counts[pass]++;
        }
        if (pass == 0)
            decodeMilliseconds = MillisecondsSince(started);
    }
    video::Close(clip);
    Report(counts[0] == expectedFrames && counts[1] == expectedFrames && evenlySpaced && checksums[0] == checksums[1], "decode",
           Text("%s: %lu and %lu pictures (expected %lu), %s, checksums %08lx %08lx", path, static_cast<unsigned long>(counts[0]),
                static_cast<unsigned long>(counts[1]), static_cast<unsigned long>(expectedFrames), evenlySpaced ? "evenly spaced" : "times NOT even",
                static_cast<unsigned long>(checksums[0]), static_cast<unsigned long>(checksums[1])));
    Inform(Text("decode only: %s %.2f ms a picture", path, counts[0] > 0 ? decodeMilliseconds / counts[0] : 0.0));
}

// --- Bit-exactness against pl_mpeg

// FNV-1a over count bytes, continuing from hash.
uint32_t Checksum(uint32_t hash, const uint8_t *bytes, size_t count)
{
    for (size_t index = 0; index < count; index++)
        hash = (hash ^ bytes[index]) * 16777619u;
    return hash;
}

// Whether XODK's picture is pl_mpeg's in its planes' first lumaRows rows (the chroma's first half of them).
bool SamePicture(const plm_frame_t &expected, const video::Frame &found, uint32_t lumaRows)
{
    const plm_plane_t *theirs[3] = {&expected.y, &expected.cb, &expected.cr};
    const video::Plane *ours[3] = {&found.luma, &found.blueDifference, &found.redDifference};
    for (int plane = 0; plane < 3; plane++) {
        if (ours[plane]->width != theirs[plane]->width || ours[plane]->height < theirs[plane]->height)
            return false;
        const uint32_t rows = std::min(theirs[plane]->height, plane == 0 ? lumaRows : lumaRows / 2);
        for (uint32_t row = 0; row < rows; row++) {
            if (std::memcmp(theirs[plane]->data + static_cast<size_t>(row) * theirs[plane]->width,
                            ours[plane]->data + static_cast<size_t>(row) * ours[plane]->pitch, theirs[plane]->width) != 0)
                return false;
        }
    }
    return true;
}

// A picture's checksums: of all its rows, and of all but its last macroblock row (16 luma rows, 8 chroma rows).
struct PictureChecksums {
    uint32_t whole;
    uint32_t cut;
};

// The checksums of three planes, each rows rows of width bytes, pitch apart.
PictureChecksums ChecksumPicture(const std::array<const uint8_t *, 3> &planes, const std::array<uint32_t, 3> &widths, const std::array<uint32_t, 3> &rows,
                                 const std::array<uint32_t, 3> &pitches)
{
    uint32_t whole = 2166136261u;
    uint32_t cut = 2166136261u;
    for (size_t plane = 0; plane < 3; plane++) {
        const uint32_t kept = rows[plane] > (plane == 0 ? 16u : 8u) ? rows[plane] - (plane == 0 ? 16u : 8u) : 0;
        for (uint32_t row = 0; row < rows[plane]; row++) {
            whole = Checksum(whole, planes[plane] + static_cast<size_t>(row) * pitches[plane], widths[plane]);
            if (row < kept)
                cut = Checksum(cut, planes[plane] + static_cast<size_t>(row) * pitches[plane], widths[plane]);
        }
    }
    return PictureChecksums{whole, cut};
}

// One checksum of the pictures both decoders gave: each whole, but the last cut when pl_mpeg's last was cut.
uint32_t CombineChecksums(const std::vector<PictureChecksums> &pictures, size_t count, bool lastCut)
{
    uint32_t hash = 2166136261u;
    for (size_t index = 0; index < count; index++) {
        const uint32_t picture = (lastCut && index + 1 == count) ? pictures[index].cut : pictures[index].whole;
        hash = Checksum(hash, reinterpret_cast<const uint8_t *>(&picture), sizeof(picture));
    }
    return hash;
}

// Every picture of XODK's decoder against pl_mpeg's (the test's own copy, third_party/pl_mpeg), decoded side by side,
// and a checksum of each one's pictures (the pictures both give: equal checksums mean the same bytes). pl_mpeg's last
// picture may lack its last macroblock row: it stops reading a slice when fewer than 23 bits are left in its buffer,
// which at the end of a stream cuts the last macroblocks off (ffmpeg's decoding agrees with XODK's there;
// tests/video_decoder_host), and it drops a stream's last reference picture when bidirectional ones come last in
// decode order.
void TestBitExact(const char *path)
{
    video::Video *clip = nullptr;
    plm_t *reference = plm_create_with_filename(path);
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS || reference == nullptr) {
        Report(false, "bit-exact", Text("%s did not open", path));
        video::Close(clip);
        if (reference != nullptr)
            plm_destroy(reference);
        return;
    }
    plm_set_audio_enabled(reference, 0);
    std::vector<PictureChecksums> ours;
    std::vector<PictureChecksums> theirs;
    int firstDifference = -1;
    bool lastCut = false;
    video::Frame frame{};
    for (;;) {
        bool decoded = video::NextFrame(*clip, &frame);
        plm_frame_t *expected = plm_decode_video(reference);
        if (!decoded && expected == nullptr)
            break;
        // A picture after one that differed in its last row only: that one was not the last, so it really differed.
        if (lastCut && firstDifference < 0 && expected != nullptr)
            firstDifference = static_cast<int>(theirs.size()) - 1;
        lastCut = false;
        if (decoded) {
            ours.push_back(ChecksumPicture({frame.luma.data, frame.blueDifference.data, frame.redDifference.data},
                                           {frame.luma.width, frame.blueDifference.width, frame.redDifference.width},
                                           {frame.luma.height, frame.blueDifference.height, frame.redDifference.height},
                                           {frame.luma.pitch, frame.blueDifference.pitch, frame.redDifference.pitch}));
        }
        if (expected == nullptr)
            continue;
        theirs.push_back(ChecksumPicture({expected->y.data, expected->cb.data, expected->cr.data}, {expected->y.width, expected->cb.width, expected->cr.width},
                                         {expected->y.height, expected->cb.height, expected->cr.height},
                                         {expected->y.width, expected->cb.width, expected->cr.width}));
        if (!decoded || firstDifference >= 0)
            continue;
        if (!SamePicture(*expected, frame, frame.luma.height)) {
            if (SamePicture(*expected, frame, frame.luma.height - 16))
                lastCut = true;
            else
                firstDifference = static_cast<int>(theirs.size()) - 1;
        }
    }
    video::Close(clip);
    plm_destroy(reference);
    const size_t common = std::min(ours.size(), theirs.size());
    const uint32_t ourChecksum = CombineChecksums(ours, common, lastCut);
    const uint32_t theirChecksum = CombineChecksums(theirs, common, lastCut);
    const bool counts = ours.size() == theirs.size() || ours.size() == theirs.size() + 1;
    Report(firstDifference < 0 && counts && ourChecksum == theirChecksum, "bit-exact",
           Text("%s: %lu pictures (pl_mpeg %lu), %s; checksums of the %lu both give XODK %08lx, pl_mpeg %08lx%s", path,
                static_cast<unsigned long>(ours.size()), static_cast<unsigned long>(theirs.size()),
                firstDifference < 0 ? "every one identical to pl_mpeg's" : "DIFFERENT", static_cast<unsigned long>(common),
                static_cast<unsigned long>(ourChecksum), static_cast<unsigned long>(theirChecksum),
                lastCut ? " (pl_mpeg's last picture cut off in its last macroblock row)" : ""));
    if (firstDifference >= 0)
        Inform(Text("bit-exact %s: first different picture %d", path, firstDifference));
}

// --- MPEG-2: the SIMD decoding against the portable one

// Every picture of the clip decoded with the MMX and SSE picture operations and with the portable ones, here on the
// console: the same bytes (a checksum of each picture's shown part, FNV-1a over Y, Cb and Cr, as tests/video_decoder_host
// prints for the same clips: there, ffmpeg's decoding is the reference).
void TestSIMDAgainstPortable(const char *path)
{
    uint32_t checksums[2] = {2166136261u, 2166136261u};
    uint32_t counts[2] = {};
    int firstDifference = -1;
    std::vector<uint32_t> pictures;
    for (int pass = 0; pass < 2; pass++) {
        video::Video *clip = nullptr;
        if (video::Open(path, &clip) != video::OpenResult::SUCCESS) {
            Report(false, "SIMD against portable", Text("%s did not open", path));
            return;
        }
        video::SetPictureOperations(pass == 0 ? *video::SIMD_PICTURE_OPERATIONS : video::PORTABLE_PICTURE_OPERATIONS);
        video::Frame frame{};
        while (video::NextFrame(*clip, &frame)) {
            uint32_t picture = 2166136261u;
            const video::Plane *planes[3] = {&frame.luma, &frame.blueDifference, &frame.redDifference};
            for (int plane = 0; plane < 3; plane++) {
                const uint32_t width = plane == 0 ? frame.width : (frame.width + 1) / 2;
                const uint32_t height = plane == 0 ? frame.height : (frame.height + 1) / 2;
                for (uint32_t row = 0; row < height; row++)
                    picture = Checksum(picture, planes[plane]->data + static_cast<size_t>(row) * planes[plane]->pitch, width);
            }
            if (pass == 0)
                pictures.push_back(picture);
            else if (firstDifference < 0 && (counts[1] >= pictures.size() || pictures[counts[1]] != picture))
                firstDifference = static_cast<int>(counts[1]);
            checksums[pass] = Checksum(checksums[pass], reinterpret_cast<const uint8_t *>(&picture), sizeof(picture));
            counts[pass]++;
        }
        video::Close(clip);
    }
    video::SetPictureOperations(*video::SIMD_PICTURE_OPERATIONS);
    Report(counts[0] == counts[1] && firstDifference < 0 && checksums[0] == checksums[1], "SIMD against portable",
           Text("%s: %lu and %lu pictures, %s; checksums %08lx %08lx", path, static_cast<unsigned long>(counts[0]), static_cast<unsigned long>(counts[1]),
                firstDifference < 0 ? "every one the same" : "DIFFERENT", static_cast<unsigned long>(checksums[0]), static_cast<unsigned long>(checksums[1])));
    if (firstDifference >= 0)
        Inform(Text("SIMD against portable %s: first different picture %d", path, firstDifference));
}

// --- The decode benchmark

uint64_t ReadCycles()
{
    return __builtin_ia32_rdtsc();
}

// How one run of a decoder went: pictures, milliseconds, and the time stamp counter's cycles a millisecond.
struct BenchmarkRun {
    uint32_t pictures = 0;
    double milliseconds = 0.0;
    double cyclesPerMillisecond = 0.0;
};

double PerPicture(const BenchmarkRun &run)
{
    return run.pictures > 0 ? run.milliseconds / run.pictures : 0.0;
}

BenchmarkRun RunPlMpeg(const char *path)
{
    BenchmarkRun run;
    plm_t *player = plm_create_with_filename(path);
    if (player == nullptr)
        return run;
    plm_set_audio_enabled(player, 0);
    auto started = Clock::now();
    while (plm_decode_video(player) != nullptr)
        run.pictures++;
    run.milliseconds = MillisecondsSince(started);
    plm_destroy(player);
    return run;
}

// XODK's decoder on clip from its start: SIMD or portable picture operations, writing into the GPU's textures (as Play
// does, through a renderer) or into the decoder's memory only, prefetching so many macroblocks ahead (0: not),
// measuring the stages or not.
BenchmarkRun RunXODK(video::Video &clip, bool simd, bool storage, uint32_t prefetch, bool measure, video::PictureRenderer &renderer)
{
    video::VideoDecoder &decoder = video::GetDecoder(clip);
    video::SetPictureOperations(simd ? *video::SIMD_PICTURE_OPERATIONS : video::PORTABLE_PICTURE_OPERATIONS);
    video::SetPrefetchDistance(prefetch);
    decoder.SetStorageProvider(storage ? &renderer : nullptr);
    decoder.ClearMeasurements();
    decoder.SetMeasuring(measure);
    video::Rewind(clip);
    BenchmarkRun run;
    video::Frame frame{};
    int identifier = -1;
    const uint64_t firstCycle = ReadCycles();
    auto started = Clock::now();
    while (decoder.Decode(&frame, &identifier))
        run.pictures++;
    run.milliseconds = MillisecondsSince(started);
    run.cyclesPerMillisecond = run.milliseconds > 0.0 ? static_cast<double>(ReadCycles() - firstCycle) / run.milliseconds : 0.0;
    decoder.SetMeasuring(false);
    decoder.SetStorageProvider(nullptr);
    video::SetPictureOperations(*video::SIMD_PICTURE_OPERATIONS);
    video::SetPrefetchDistance(video::DEFAULT_PREFETCH_DISTANCE);
    return run;
}

// The decoders' speed on one clip, for the console: pl_mpeg's, XODK's as Play uses it (SIMD, into the GPU's textures,
// prefetching) and its variants, then where XODK's time goes by picture type and stage (measured in a run of its
// own: the measuring costs a little).
void BenchmarkDecoding(const char *path, bool everyVariant)
{
    video::Video *clip = nullptr;
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "decode benchmark", Text("%s did not open", path));
        return;
    }
    video::PictureRenderer renderer;
    // pl_mpeg decodes MPEG-1 only: an MPEG-2 clip is measured with XODK's decoder alone.
    const bool mpeg2 = video::GetInformation(*clip).videoCodec == video::VideoCodec::MPEG2;
    const BenchmarkRun plMpeg = mpeg2 ? BenchmarkRun{} : RunPlMpeg(path);
    const BenchmarkRun asPlay = RunXODK(*clip, true, true, video::DEFAULT_PREFETCH_DISTANCE, false, renderer);
    std::string line = mpeg2 ? Text("decode benchmark %s: MPEG-2, XODK %.2f ms a picture (SIMD, into GPU memory, no prefetching: as Play)", path,
                                    PerPicture(asPlay))
                             : Text("decode benchmark %s: pl_mpeg %.2f ms a picture; XODK %.2f ms (SIMD, into GPU memory, no prefetching: as Play), %.1fx",
                                    path, PerPicture(plMpeg), PerPicture(asPlay),
                                    PerPicture(asPlay) > 0.0 ? PerPicture(plMpeg) / PerPicture(asPlay) : 0.0);
    if (everyVariant) {
        const BenchmarkRun prefetchOne = RunXODK(*clip, true, true, 1, false, renderer);
        const BenchmarkRun prefetchTwo = RunXODK(*clip, true, true, 2, false, renderer);
        const BenchmarkRun cachedOnly = RunXODK(*clip, true, false, video::DEFAULT_PREFETCH_DISTANCE, false, renderer);
        const BenchmarkRun portable = RunXODK(*clip, false, true, video::DEFAULT_PREFETCH_DISTANCE, false, renderer);
        line += Text("; prefetching one macroblock ahead %.2f ms, two %.2f ms; into cached memory only %.2f ms; portable C++ %.2f ms",
                     PerPicture(prefetchOne), PerPicture(prefetchTwo), PerPicture(cachedOnly), PerPicture(portable));
    }
    Inform(line);

    const BenchmarkRun measured = RunXODK(*clip, true, true, video::DEFAULT_PREFETCH_DISTANCE, true, renderer);
    const video::DecodeMeasurements &measurements = video::GetDecoder(*clip).GetMeasurements();
    const double cycles = measured.cyclesPerMillisecond > 0.0 ? measured.cyclesPerMillisecond : 1.0;
    static constexpr const char *TYPES[] = {"I", "P", "B"};
    std::string types;
    for (size_t type = 0; type < video::DecodeMeasurements::TYPES; type++) {
        const uint32_t count = measurements.pictures[type];
        if (count == 0)
            continue;
        auto milliseconds = [&](uint64_t total) {
            return static_cast<double>(total) / cycles / count;
        };
        const auto &stages = measurements.stageCycles[type];
        uint64_t staged = 0;
        for (uint64_t stage : stages)
            staged += stage;
        const uint64_t codes = measurements.totalCycles[type] > staged ? measurements.totalCycles[type] - staged : 0;
        types += Text("%s%s %lu: %.2f ms (codes %.2f, prediction %.2f, transform %.2f, output %.2f, input %.2f, read %.2f)", types.empty() ? "" : "; ",
                      TYPES[type],
                      static_cast<unsigned long>(count), milliseconds(measurements.totalCycles[type]), milliseconds(codes),
                      milliseconds(stages[video::DecodeMeasurements::PREDICTION]), milliseconds(stages[video::DecodeMeasurements::TRANSFORM]),
                      milliseconds(stages[video::DecodeMeasurements::OUTPUT]), milliseconds(stages[video::DecodeMeasurements::INPUT]),
                      milliseconds(stages[video::DecodeMeasurements::READ]));
    }
    Inform(Text("decode benchmark %s, by picture type (measuring, %.0f cycles a ms): %s", path, measured.cyclesPerMillisecond, types.c_str()));
    const double pictures = std::max<double>(1.0, measured.pictures);
    Inform(Text("decode benchmark %s, a picture: %.0f blocks transformed, %.0f DC only, %.0f macroblocks coded (%.0f intra), %.0f skipped", path,
                measurements.transformedBlocks / pictures, measurements.constantBlocks / pictures, measurements.codedMacroblocks / pictures,
                measurements.intraMacroblocks / pictures, measurements.skippedMacroblocks / pictures));
    if (mpeg2) {
        const auto &predicted = measurements.predictedMacroblocks;
        Inform(Text("decode benchmark %s, MPEG-2: %lu field pictures; a picture: %.0f macroblocks with field DCT, predicted by frame %.0f, field %.0f, "
                    "16x8 %.0f, dual prime %.0f",
                    path, static_cast<unsigned long>(measurements.fieldPictures), measurements.fieldTransformMacroblocks / pictures, predicted[0] / pictures,
                    predicted[1] / pictures, predicted[2] / pictures, predicted[3] / pictures));
    }
    Report(asPlay.pictures > 0 && asPlay.pictures + 1 >= plMpeg.pictures, "decode benchmark",
           mpeg2 ? Text("%s: %lu pictures, %.2f ms a picture", path, static_cast<unsigned long>(asPlay.pictures), PerPicture(asPlay))
                 : Text("%s: %lu pictures, %.2f ms a picture (pl_mpeg %.2f)", path, static_cast<unsigned long>(asPlay.pictures), PerPicture(asPlay),
                        PerPicture(plMpeg)));
    renderer.Free();
    video::Close(clip);
}

// --- Colour conversion

// A picture of the test's own: planes it owns, filled by a function of the pixel.
struct OwnPicture {
    std::vector<uint8_t> luma;
    std::vector<uint8_t> blue;
    std::vector<uint8_t> red;
    video::Frame frame{};
};

template <typename Fill>
OwnPicture MakePicture(uint32_t width, uint32_t height, Fill fill)
{
    OwnPicture picture;
    uint32_t chromaWidth = width / 2;
    uint32_t chromaHeight = height / 2;
    picture.luma.resize(static_cast<size_t>(width) * height);
    picture.blue.resize(static_cast<size_t>(chromaWidth) * chromaHeight);
    picture.red.resize(picture.blue.size());
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 0; x < width; x++) {
            std::array<uint8_t, 3> values = fill(x, y);
            picture.luma[static_cast<size_t>(y) * width + x] = values[0];
            if (x % 2 == 0 && y % 2 == 0) {
                picture.blue[static_cast<size_t>(y / 2) * chromaWidth + x / 2] = values[1];
                picture.red[static_cast<size_t>(y / 2) * chromaWidth + x / 2] = values[2];
            }
        }
    }
    picture.frame = video::Frame{0.0, width, height, {picture.luma.data(), width, height, width}, {picture.blue.data(), chromaWidth, chromaHeight, chromaWidth},
                                 {picture.red.data(), chromaWidth, chromaHeight, chromaWidth}};
    return picture;
}

// 75% colour bars in BT.601 studio range (white, yellow, cyan, green, magenta, red, blue, black), then 100% white, and
// the RGB they stand for.
struct Bar {
    const char *name;
    std::array<uint8_t, 3> values;
    Color nominal;
};

constexpr Bar BARS[] = {
    {"white 75%", {180, 128, 128}, {191, 191, 191}}, {"yellow", {162, 44, 142}, {191, 191, 0}},   {"cyan", {131, 156, 44}, {0, 191, 191}},
    {"green", {112, 72, 58}, {0, 191, 0}},           {"magenta", {84, 184, 198}, {191, 0, 191}}, {"red", {65, 100, 212}, {191, 0, 0}},
    {"blue", {35, 212, 114}, {0, 0, 191}},           {"black", {16, 128, 128}, {0, 0, 0}},       {"white", {235, 128, 128}, {255, 255, 255}},
};
constexpr uint32_t BAR_WIDTH = 32;
constexpr uint32_t BAR_HEIGHT = 32;

// The register combiners on known bars: each bar's middle against BT.601, and BT.601 against the bars' nominal RGB.
constexpr int BAR_TOLERANCE = 3;
// Ramps of Y, Cb and Cr over their whole ranges, every pixel against BT.601 with the GPU's chroma filter.
constexpr int RAMP_TOLERANCE = 3;
// A decoded picture of the colour bars clip, with sharp chroma edges: the bilinear filter's own rounding adds to it.
constexpr int PICTURE_TOLERANCE = 6;
constexpr double PICTURE_WITHIN_TWO = 0.99;

// The first picture of a colour bars clip, decoded and drawn through the GPU path, against BT.601 on the processor.
void TestDecodedPictureColour(const char *path)
{
    video::Video *clip = nullptr;
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "decoded picture", Text("%s did not open", path));
        return;
    }
    video::Frame frame{};
    if (video::NextFrame(*clip, &frame) && DrawAtOrigin(*clip, frame)) {
        Comparison comparison = Compare(frame, 2);
        Report(comparison.largest <= PICTURE_TOLERANCE && comparison.withinTwo >= PICTURE_WITHIN_TWO, "decoded picture",
               Text("%s: %s", path, Describe(comparison).c_str()));
    } else {
        Report(false, "decoded picture", Text("%s: no picture decoded or drawn", path));
    }
    video::Close(clip);
}

void TestColourConversion()
{
    video::Video *clip = nullptr;
    if (video::Open(BARS_CLIP, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "colour conversion", "the bars clip did not open");
        return;
    }
    constexpr uint32_t BAR_COUNT = std::size(BARS);
    OwnPicture bars = MakePicture(BAR_WIDTH * BAR_COUNT, BAR_HEIGHT, [](uint32_t x, uint32_t) {
        return BARS[x / BAR_WIDTH].values;
    });
    if (!DrawAtOrigin(*clip, bars.frame))
        Report(false, "colour bars", "DrawFrame had no GPU memory");
    for (uint32_t index = 0; index < BAR_COUNT; index++) {
        const Bar &bar = BARS[index];
        Color reference = ConvertBT601(bar.values[0], bar.values[1], bar.values[2]);
        Color screen = ScreenAt(index * BAR_WIDTH + BAR_WIDTH / 2, BAR_HEIGHT / 2);
        bool nominal = Difference(reference, bar.nominal) <= 1;
        Report(Difference(screen, reference) <= BAR_TOLERANCE && nominal, "colour bars",
               Text("%s Y %u Cb %u Cr %u: screen (%d, %d, %d), BT.601 (%d, %d, %d), nominal (%d, %d, %d)", bar.name, bar.values[0], bar.values[1],
                    bar.values[2], screen.red, screen.green, screen.blue, reference.red, reference.green, reference.blue, bar.nominal.red,
                    bar.nominal.green, bar.nominal.blue));
    }

    // Three bands of 256 x 16: Y from 0 to 255 (grey), Cb from 16 to 240 and Cr from 16 to 240 (at Y 126).
    OwnPicture ramps = MakePicture(256, 48, [](uint32_t x, uint32_t y) {
        auto chroma = static_cast<uint8_t>(16 + x * 224 / 255);
        if (y < 16)
            return std::array<uint8_t, 3>{static_cast<uint8_t>(x), 128, 128};
        if (y < 32)
            return std::array<uint8_t, 3>{126, chroma, 128};
        return std::array<uint8_t, 3>{126, 128, chroma};
    });
    if (DrawAtOrigin(*clip, ramps.frame)) {
        Comparison comparison = Compare(ramps.frame, 1);
        Report(comparison.largest <= RAMP_TOLERANCE, "colour ramps", Describe(comparison));
    } else {
        Report(false, "colour ramps", "DrawFrame had no GPU memory");
    }

    video::Close(clip);
    TestDecodedPictureColour(BARS_CLIP);
}

// --- The two ways to convert on the GPU

// The YUY2 way: the picture repacked to 4:2:2 (Y0 Cb Y1 Cr, each chroma row used for two picture rows) into one linear
// texture, which the texture unit converts while CONTROL0's conversion is on (an NV2A rule xemu does not follow).
namespace yuy2 {

constexpr const char *VERTEX_PROGRAM = R"(vs.1.1
mov oPos, v0
mov oT0, v9
)";

constexpr const char *PIXEL_SETUP = R"(ps.1.1
tex t0
mov r0, t0
)";

void Repack(const video::Frame &frame, uint8_t *texture, uint32_t pitch)
{
    for (uint32_t y = 0; y < frame.height; y++) {
        const uint8_t *luma = frame.luma.data + static_cast<size_t>(y) * frame.luma.pitch;
        const uint8_t *blue = frame.blueDifference.data + static_cast<size_t>(y / 2) * frame.blueDifference.pitch;
        const uint8_t *red = frame.redDifference.data + static_cast<size_t>(y / 2) * frame.redDifference.pitch;
        auto *row = reinterpret_cast<uint32_t *>(texture + static_cast<size_t>(y) * pitch);
        for (uint32_t pair = 0; pair < frame.width / 2; pair++) {
            row[pair] = static_cast<uint32_t>(luma[pair * 2]) | (static_cast<uint32_t>(blue[pair]) << 8) | (static_cast<uint32_t>(luma[pair * 2 + 1]) << 16)
                        | (static_cast<uint32_t>(red[pair]) << 24);
        }
    }
}

// Draws the width x height texture at pitch into the screen's top left, drawWidth x drawHeight pixels.
void Draw(const void *texture, uint32_t pitch, uint32_t width, uint32_t height, uint32_t drawWidth, uint32_t drawHeight)
{
    gpu::SetViewport(0, 0, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight()), 0.0f, 1.0f);
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetTextureOffset(0, gpu::PhysicalAddressOf(texture))
        .SetTextureFormat(0, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::YUY2, 1, 0, 0, 0)
        .SetTextureControl0(0, true, 0, 0)
        .SetTexturePitch(0, pitch)
        .SetTextureImageRectangle(0, width, height)
        .SetTextureFilter(0, 0, gpu::ConvolutionKernel::GAUSSIAN_3, gpu::TextureFilter::LINEAR, gpu::TextureFilter::LINEAR, false, false, false, false)
        .SetTextureAddress(0, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE,
                           false, false)
        .SetTextureControl0(1, false, 0, 0)
        .SetTextureControl0(2, false, 0, 0)
        .SetTextureControl0(3, false, 0, 0)
        .SetControl0(true, false, true, true, true);
    // The corners on whole pixels, as the player's (src/media/video/picture_renderer.cpp: gpu::SetViewport's offset).
    constexpr float VIEWPORT_PIXEL_OFFSET = 0.53125f;
    float screenWidth = static_cast<float>(gpu::GetFramebufferWidth());
    float screenHeight = static_cast<float>(gpu::GetFramebufferHeight());
    float left = -2.0f * VIEWPORT_PIXEL_OFFSET / screenWidth - 1.0f;
    float right = 2.0f * (drawWidth - VIEWPORT_PIXEL_OFFSET) / screenWidth - 1.0f;
    float top = 1.0f + 2.0f * VIEWPORT_PIXEL_OFFSET / screenHeight;
    float bottom = 1.0f - 2.0f * (drawHeight - VIEWPORT_PIXEL_OFFSET) / screenHeight;
    const float corners[4][4] = {
        {left, top, 0.0f, 0.0f},
        {right, top, static_cast<float>(width), 0.0f},
        {right, bottom, static_cast<float>(width), static_cast<float>(height)},
        {left, bottom, 0.0f, static_cast<float>(height)},
    };
    push.Begin(gpu::Primitive::QUADS);
    for (const auto &corner : corners)
        push.SetTextureCoordinates(0, corner[2], corner[3], 0.0f).Vertex(corner[0], corner[1], 0.5f, 1.0f);
    push.End();
    // Every CONTROL0 write sets the conversion switch: off again for the draws after.
    push.SetControl0(true, false, true, true, false).SetTextureControl0(0, false, 0, 0);
    gpu::EndPush(push);
}

}  // namespace yuy2

void CompareConversionPaths(const char *path)
{
    constexpr int ROUNDS = 10;
    video::Video *clip = nullptr;
    video::Frame frame{};
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS || !video::NextFrame(*clip, &frame)) {
        Report(false, "conversion paths", Text("%s: no picture", path));
        video::Close(clip);
        return;
    }
    bool fits = frame.width <= gpu::GetFramebufferWidth() && frame.height <= gpu::GetFramebufferHeight();
    video::Rectangle target{0, 0, static_cast<int>(std::min(frame.width, gpu::GetFramebufferWidth())),
                            static_cast<int>(std::min(frame.height, gpu::GetFramebufferHeight()))};

    // Planes through the register combiners: DrawFrame copies them (the processor's part) and draws.
    double planarCopy = 0.0;
    double planarGpu = 0.0;
    gpu::TargetBackBuffer();
    for (int round = 0; round < ROUNDS; round++) {
        gpu::WaitForIdle();
        auto started = Clock::now();
        bool drawn = video::DrawFrame(*clip, frame, target);
        planarCopy += MillisecondsSince(started);
        auto submitted = Clock::now();
        gpu::WaitForIdle();
        planarGpu += MillisecondsSince(submitted);
        if (!drawn) {
            Report(false, "conversion paths", "DrawFrame had no GPU memory");
            break;
        }
    }
    Comparison planar = fits ? Compare(frame, 4) : Comparison{};

    // YUY2 through the texture unit.
    static shader::VertexProgram program;
    static shader::PixelSetup pixels;
    uint32_t pitch = (frame.width * 2 + 63) / 64 * 64;
    void *texture = gpu::AllocateMemory(static_cast<size_t>(pitch) * frame.height, 128);
    bool assembled = program.Assemble(yuy2::VERTEX_PROGRAM) == shader::AssembleResult::SUCCESS
                     && pixels.Assemble(yuy2::PIXEL_SETUP) == shader::AssembleResult::SUCCESS && program.Load(0);
    if (texture == nullptr || !assembled) {
        Report(false, "conversion paths", "no GPU memory or shaders for the YUY2 texture");
        gpu::FreeMemory(texture);
        video::Close(clip);
        return;
    }
    double repack = 0.0;
    double yuy2Gpu = 0.0;
    for (int round = 0; round < ROUNDS; round++) {
        gpu::WaitForIdle();
        auto started = Clock::now();
        yuy2::Repack(frame, static_cast<uint8_t *>(texture), pitch);
        program.Bind();
        pixels.Bind();
        yuy2::Draw(texture, pitch, frame.width, frame.height, static_cast<uint32_t>(target.width), static_cast<uint32_t>(target.height));
        repack += MillisecondsSince(started);
        auto submitted = Clock::now();
        gpu::WaitForIdle();
        yuy2Gpu += MillisecondsSince(submitted);
    }
    Comparison packed = fits ? Compare(frame, 4) : Comparison{};
    shader::UseFixedFunction();
    gpu::FreeMemory(texture);
    video::Close(clip);

    // A picture larger than the screen is drawn scaled into it, and not compared.
    const char *scaled = "drawn scaled to the screen";
    Inform(Text("%lu x %lu planes + combiners: copy and draw %.2f ms (processor), GPU %.2f ms; %s", static_cast<unsigned long>(frame.width),
                static_cast<unsigned long>(frame.height), planarCopy / ROUNDS, planarGpu / ROUNDS, fits ? Describe(planar).c_str() : scaled));
    Inform(Text("%lu x %lu YUY2 + texture unit: repack and draw %.2f ms (processor), GPU %.2f ms; %s", static_cast<unsigned long>(frame.width),
                static_cast<unsigned long>(frame.height), repack / ROUNDS, yuy2Gpu / ROUNDS, fits ? Describe(packed).c_str() : scaled));
    Report(true, "conversion paths measured",
           Text("%s: planes %.2f + %.2f ms, YUY2 %.2f + %.2f ms", path, planarCopy / ROUNDS, planarGpu / ROUNDS, repack / ROUNDS, yuy2Gpu / ROUNDS));
}

// --- The colour probe
//
// Where the GPU loses precision converting Y, Cb, Cr to RGB (the 1.6 was up to 7 levels off at a chroma edge of the
// decoded picture where xemu was within 1, 2026-11-27). It logs what the hardware gives for known inputs, next to the
// exact value, for one run on a console to tell the causes apart:
//
//   - the texture filter: a sharp edge magnified (as the chroma planes are, two times) and sampled with the bilinear
//     filter at sixteen places between two texels, giving the weights the filter really uses;
//   - the register combiners' arithmetic, on a ramp of every byte value: the input mappings (x - 1/2 and 2x - 1), the
//     x2 output scale, a product with a constant;
//   - the conversion itself (MakeYCbCrConversion, as playback draws it) cut off after each of its stages, on colours
//     drawn texel for texel (no filtering), against the same stages worked out exactly.
//
// A combiner register is signed: it is read as two draws, its positive part and (negated by one more stage) its
// negative part.

namespace probe {

constexpr const char *VERTEX_PROGRAM = R"(vs.1.1
mov oPos, v0
mov oT0, v9
mov oT1, v10
mov oT2, v11
)";

// gpu::SetViewport's half-pixel shift, as the renderer takes it out (src/media/video/picture_renderer.cpp).
constexpr float VIEWPORT_PIXEL_OFFSET = 0.53125f;

// A Y8 texture in GPU memory.
struct Texture {
    uint8_t *memory = nullptr;
    uint32_t pitch = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

template <typename Fill>
Texture MakeTexture(uint32_t width, uint32_t height, Fill fill)
{
    Texture texture;
    texture.pitch = (width + 63) / 64 * 64;
    texture.width = width;
    texture.height = height;
    texture.memory = static_cast<uint8_t *>(gpu::AllocateMemory(static_cast<size_t>(texture.pitch) * height, 128));
    if (texture.memory == nullptr)
        return texture;
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 0; x < width; x++)
            texture.memory[static_cast<size_t>(y) * texture.pitch + x] = fill(x, y);
    }
    return texture;
}

void FreeTexture(Texture &texture)
{
    gpu::FreeMemory(texture.memory);
    texture = Texture{};
}

// Draws setup over the back buffer's [0, width) x [0, height), its texture stages sampling textures (null: off) over
// texels [u0, u1] x [v0, v1], with the bilinear filter or the nearest texel; waits for the GPU.
void Draw(const shader::PixelSetup &setup, const std::array<const Texture *, 3> &textures, bool linear, float u0, float u1, float v0, float v1,
          uint32_t width, uint32_t height)
{
    static shader::VertexProgram program;
    static bool assembled = false;
    if (!assembled)
        assembled = program.Assemble(VERTEX_PROGRAM) == shader::AssembleResult::SUCCESS;
    const uint32_t screenWidth = gpu::GetFramebufferWidth();
    const uint32_t screenHeight = gpu::GetFramebufferHeight();
    gpu::TargetBackBuffer();
    gpu::Fill(0, 0, static_cast<int>(screenWidth), static_cast<int>(screenHeight), 0xFF000000);
    gpu::SetViewport(0, 0, static_cast<int>(screenWidth), static_cast<int>(screenHeight), 0.0f, 1.0f);
    if (!assembled || !program.Load(shader::PROGRAM_SLOTS - program.GetSlotCount()))
        return;
    program.Bind();
    // A stage without a texture computes nothing (its mode NONE), so it reads no memory.
    shader::PixelSetup used = setup;
    for (uint32_t stage = 0; stage < 3; stage++) {
        if (textures[stage] == nullptr)
            used.textureStages[stage].mode = shader::TextureStageMode::NONE;
    }
    gpu::PushBuffer push = gpu::BeginPush();
    used.Write(push);
    push.SetDepthTestEnabled(false)
        .SetDepthMask(false)
        .SetStencilTestEnabled(false)
        .SetAlphaTestEnabled(false)
        .SetBlendEnabled(false)
        .SetCullFaceEnabled(false)
        .SetFogEnabled(false)
        .SetColorMask(gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE | gpu::COLOR_MASK_ALPHA)
        .SetControl0(true, false, true, true, false);
    for (uint32_t attribute = 0; attribute < 16; attribute++)
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0);
    const gpu::TextureFilter filter = linear ? gpu::TextureFilter::LINEAR : gpu::TextureFilter::NEAREST;
    for (uint32_t stage = 0; stage < 3; stage++) {
        const Texture *texture = textures[stage];
        if (texture == nullptr) {
            push.SetTextureControl0(stage, false, 0, 0);
            continue;
        }
        push.SetTextureOffset(stage, gpu::PhysicalAddressOf(texture->memory))
            .SetTextureFormat(stage, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::Y8, 1, 0, 0, 0)
            .SetTextureControl0(stage, true, 0, 0)
            .SetTexturePitch(stage, texture->pitch)
            .SetTextureImageRectangle(stage, texture->width, texture->height)
            .SetTextureFilter(stage, 0, gpu::ConvolutionKernel::GAUSSIAN_3, filter, filter, false, false, false, false)
            .SetTextureAddress(stage, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE, false,
                               gpu::TextureAddress::CLAMP_TO_EDGE, false, false);
    }
    push.SetTextureControl0(3, false, 0, 0);
    const float left = -2.0f * VIEWPORT_PIXEL_OFFSET / screenWidth - 1.0f;
    const float right = 2.0f * (width - VIEWPORT_PIXEL_OFFSET) / screenWidth - 1.0f;
    const float top = 1.0f + 2.0f * VIEWPORT_PIXEL_OFFSET / screenHeight;
    const float bottom = 1.0f - 2.0f * (height - VIEWPORT_PIXEL_OFFSET) / screenHeight;
    const float corners[4][4] = {{left, top, u0, v0}, {right, top, u1, v0}, {right, bottom, u1, v1}, {left, bottom, u0, v1}};
    push.Begin(gpu::Primitive::QUADS);
    for (const auto &corner : corners) {
        push.SetTextureCoordinates(0, corner[2], corner[3], 0.0f)
            .SetTextureCoordinates(1, corner[2], corner[3], 0.0f)
            .SetTextureCoordinates(2, corner[2], corner[3], 0.0f)
            .Vertex(corner[0], corner[1], 0.5f, 1.0f);
    }
    push.End();
    for (uint32_t stage = 0; stage < 3; stage++)
        push.SetTextureControl0(stage, false, 0, 0);
    gpu::EndPush(push);
    gpu::WaitForIdle();
}

shader::CombinerInput Input(shader::CombinerRegister source, shader::InputMapping mapping = shader::InputMapping::UNSIGNED_IDENTITY)
{
    return shader::CombinerInput{source, false, mapping};
}

// A setup whose last stage leaves the value to look at in register: the final combiner shows it (its negative part
// clamped to 0), alpha 1.
void ShowRegister(shader::PixelSetup &setup, shader::CombinerRegister source)
{
    for (uint32_t stage = 0; stage < 3; stage++)
        setup.textureStages[stage].mode = shader::TextureStageMode::PROJECT_2D;
    setup.textureStages[3].mode = shader::TextureStageMode::NONE;
    shader::FinalCombiner &final = setup.finalCombiner;
    final.a = Input(shader::CombinerRegister::ZERO);
    final.b = final.a;
    final.c = final.a;
    final.d = Input(source);
    final.e = final.a;
    final.f = final.a;
    final.g = shader::CombinerInput{shader::CombinerRegister::ZERO, true, shader::InputMapping::UNSIGNED_INVERT};
}

// The signed value setup leaves in source, in levels (255 is 1), for each of count columns of row 0: two draws, the
// second with a stage that negates it.
std::vector<Color> ReadSigned(shader::PixelSetup setup, shader::CombinerRegister source, const std::array<const Texture *, 3> &textures,
                              uint32_t count)
{
    std::vector<Color> values(count);
    ShowRegister(setup, source);
    Draw(setup, textures, false, 0.0f, static_cast<float>(count), 0.0f, 1.0f, count, 1);
    for (uint32_t x = 0; x < count; x++)
        values[x] = ScreenAt(x, 0);
    shader::CombinerStage negate;
    negate.rgb.a = Input(source, shader::InputMapping::SIGNED_NEGATE);
    negate.rgb.b = shader::ONE;
    negate.rgb.sumOutput = source;
    setup.stages[setup.stageCount] = negate;
    setup.stageCount++;
    Draw(setup, textures, false, 0.0f, static_cast<float>(count), 0.0f, 1.0f, count, 1);
    for (uint32_t x = 0; x < count; x++) {
        Color negative = ScreenAt(x, 0);
        values[x].red -= negative.red;
        values[x].green -= negative.green;
        values[x].blue -= negative.blue;
    }
    return values;
}

// --- The combiners worked out exactly

struct Exact {
    double red;
    double green;
    double blue;
};

double ChannelOf(const Exact &value, int channel)
{
    return channel == 0 ? value.red : (channel == 1 ? value.green : value.blue);
}

Exact Constant(uint32_t colour)
{
    return Exact{((colour >> 16) & 0xFF) / 255.0, ((colour >> 8) & 0xFF) / 255.0, (colour & 0xFF) / 255.0};
}

double Mapped(double x, shader::InputMapping mapping)
{
    const double positive = std::max(0.0, x);
    switch (mapping) {
    case shader::InputMapping::UNSIGNED_IDENTITY:
        return positive;
    case shader::InputMapping::UNSIGNED_INVERT:
        return 1.0 - positive;
    case shader::InputMapping::EXPAND_NORMAL:
        return 2.0 * positive - 1.0;
    case shader::InputMapping::EXPAND_NEGATE:
        return 1.0 - 2.0 * positive;
    case shader::InputMapping::HALF_BIAS_NORMAL:
        return positive - 0.5;
    case shader::InputMapping::HALF_BIAS_NEGATE:
        return 0.5 - positive;
    case shader::InputMapping::SIGNED_IDENTITY:
        return x;
    case shader::InputMapping::SIGNED_NEGATE:
        return -x;
    }
    return 0.0;
}

double Scaled(double x, shader::OutputScale scale)
{
    switch (scale) {
    case shader::OutputScale::NONE:
        return x;
    case shader::OutputScale::MINUS_HALF:
        return x - 0.5;
    case shader::OutputScale::TIMES_TWO:
        return 2.0 * x;
    case shader::OutputScale::MINUS_HALF_TIMES_TWO:
        return 2.0 * (x - 0.5);
    case shader::OutputScale::TIMES_FOUR:
        return 4.0 * x;
    case shader::OutputScale::HALF:
        return 0.5 * x;
    }
    return x;
}

// The registers the conversion uses: the three textures, the two spares.
struct Registers {
    std::array<Exact, 3> textures{};
    Exact spare0{};
    Exact spare1{};
};

Exact Read(const Registers &registers, const shader::CombinerStage &stage, shader::CombinerRegister source)
{
    switch (source) {
    case shader::CombinerRegister::CONSTANT_0:
        return Constant(stage.constant0);
    case shader::CombinerRegister::CONSTANT_1:
        return Constant(stage.constant1);
    case shader::CombinerRegister::TEXTURE_0:
        return registers.textures[0];
    case shader::CombinerRegister::TEXTURE_1:
        return registers.textures[1];
    case shader::CombinerRegister::TEXTURE_2:
        return registers.textures[2];
    case shader::CombinerRegister::SPARE_0:
        return registers.spare0;
    case shader::CombinerRegister::SPARE_1:
        return registers.spare1;
    default:
        return Exact{};
    }
}

// The first stages of setup's general combiners (RGB, sum outputs, per-stage constants) in exact arithmetic.
void Evaluate(const shader::PixelSetup &setup, uint32_t stages, Registers &registers)
{
    for (uint32_t index = 0; index < stages; index++) {
        const shader::CombinerStage &stage = setup.stages[index];
        const shader::CombinerPortion &rgb = stage.rgb;
        Exact result{};
        for (int channel = 0; channel < 3; channel++) {
            auto input = [&](const shader::CombinerInput &in) {
                return Mapped(ChannelOf(Read(registers, stage, in.source), channel), in.mapping);
            };
            double sum = Scaled(input(rgb.a) * input(rgb.b) + input(rgb.c) * input(rgb.d), rgb.scale);
            sum = std::clamp(sum, -1.0, 1.0);
            (channel == 0 ? result.red : (channel == 1 ? result.green : result.blue)) = sum;
        }
        if (rgb.sumOutput == shader::CombinerRegister::SPARE_0)
            registers.spare0 = result;
        else if (rgb.sumOutput == shader::CombinerRegister::SPARE_1)
            registers.spare1 = result;
        else if (rgb.sumOutput >= shader::CombinerRegister::TEXTURE_0 && rgb.sumOutput <= shader::CombinerRegister::TEXTURE_2)
            registers.textures[static_cast<size_t>(rgb.sumOutput) - static_cast<size_t>(shader::CombinerRegister::TEXTURE_0)] = result;
    }
}

// --- The probes

// The filter between texels low and high (columns 0-3 and 4-7, or rows), sixteen samples from one texel centre to the
// next: what it gives, and the weight that implies in 256ths, against the exact weight.
void ProbeFilter(bool vertical, int low, int high)
{
    Texture texture = MakeTexture(8, 8, [&](uint32_t x, uint32_t y) {
        return static_cast<uint8_t>(((vertical ? y : x) < 4) ? low : high);
    });
    if (texture.memory == nullptr)
        return;
    shader::PixelSetup setup;
    setup.stages[0].rgb.a = Input(shader::CombinerRegister::TEXTURE_0);
    setup.stages[0].rgb.b = shader::ONE;
    setup.stages[0].rgb.sumOutput = shader::CombinerRegister::SPARE_0;
    setup.stageCount = 1;
    ShowRegister(setup, shader::CombinerRegister::SPARE_0);
    // 64 pixels over texels 2 to 6: pixel p samples at 2 + (p + 0.5) / 16, between the centres 3.5 and 4.5 from p = 16
    // to p = 31.
    if (vertical)
        Draw(setup, {&texture, nullptr, nullptr}, true, 0.0f, 8.0f, 2.0f, 6.0f, 1, 64);
    else
        Draw(setup, {&texture, nullptr, nullptr}, true, 2.0f, 6.0f, 0.0f, 8.0f, 64, 1);
    std::string values;
    std::string weights;
    double largest = 0.0;
    for (uint32_t pixel = 16; pixel < 32; pixel++) {
        const Color color = vertical ? ScreenAt(0, pixel) : ScreenAt(pixel, 0);
        const double exactWeight = std::clamp(2.0 + (pixel + 0.5) / 16.0 - 3.5, 0.0, 1.0);
        const double exact = low + (high - low) * exactWeight;
        largest = std::max(largest, std::fabs(color.red - exact));
        values += Text("%s%d", values.empty() ? "" : " ", color.red);
        weights += Text("%s%.0f/%.0f", weights.empty() ? "" : " ", (color.red - low) * 256.0 / (high - low), exactWeight * 256.0);
    }
    Inform(Text("colour probe: filter %s %d to %d, 16 samples between texel centres: %s (largest error %.2f levels); weight x256 found/exact: %s",
                vertical ? "down" : "across", low, high, values.c_str(), largest, weights.c_str()));
    FreeTexture(texture);
}

// One combiner operation on a ramp of every byte value x: setup leaves its result in spare 0; exact(x) is it in levels.
template <typename Exactly>
void ProbeOperation(const char *name, const shader::PixelSetup &setup, const Texture &ramp, Exactly exact)
{
    std::vector<Color> values = ReadSigned(setup, shader::CombinerRegister::SPARE_0, {&ramp, nullptr, nullptr}, 256);
    double lowest = 1e9;
    double highest = -1e9;
    double total = 0.0;
    for (uint32_t x = 0; x < 256; x++) {
        const double error = values[x].red - exact(static_cast<double>(x));
        lowest = std::min(lowest, error);
        highest = std::max(highest, error);
        total += error;
    }
    std::string samples;
    for (uint32_t x : {0u, 1u, 2u, 64u, 126u, 127u, 128u, 129u, 130u, 192u, 253u, 254u, 255u})
        samples += Text("%s%u:%d/%.2f", samples.empty() ? "" : " ", x, values[x].red, exact(static_cast<double>(x)));
    Inform(Text("colour probe: %s: error %+.2f to %+.2f levels (mean %+.3f); x:found/exact %s", name, lowest, highest, total / 256.0, samples.c_str()));
}

shader::PixelSetup OneStage(shader::CombinerInput a, shader::CombinerInput b, shader::OutputScale scale, uint32_t constant0)
{
    shader::PixelSetup setup;
    setup.stages[0].rgb.a = a;
    setup.stages[0].rgb.b = b;
    setup.stages[0].rgb.sumOutput = shader::CombinerRegister::SPARE_0;
    setup.stages[0].rgb.scale = scale;
    setup.stages[0].constant0 = constant0;
    setup.stageCount = 1;
    return setup;
}

void ProbeArithmetic()
{
    Texture ramp = MakeTexture(256, 1, [](uint32_t x, uint32_t) {
        return static_cast<uint8_t>(x);
    });
    if (ramp.memory == nullptr)
        return;
    using shader::CombinerRegister;
    using shader::InputMapping;
    using shader::OutputScale;
    const shader::CombinerInput texel = Input(CombinerRegister::TEXTURE_0);
    const shader::CombinerInput constant = Input(CombinerRegister::CONSTANT_0);
    ProbeOperation("x (the read-back)", OneStage(texel, shader::ONE, OutputScale::NONE, 0), ramp, [](double x) {
        return x;
    });
    ProbeOperation("x - 1/2 (half bias)", OneStage(Input(CombinerRegister::TEXTURE_0, InputMapping::HALF_BIAS_NORMAL), shader::ONE, OutputScale::NONE, 0),
                   ramp, [](double x) {
                       return x - 127.5;
                   });
    ProbeOperation("1/2 - x (half bias, negated)",
                   OneStage(Input(CombinerRegister::TEXTURE_0, InputMapping::HALF_BIAS_NEGATE), shader::ONE, OutputScale::NONE, 0), ramp, [](double x) {
                       return 127.5 - x;
                   });
    ProbeOperation("1 - 2x (expand, negated)", OneStage(Input(CombinerRegister::TEXTURE_0, InputMapping::EXPAND_NEGATE), shader::ONE, OutputScale::NONE, 0),
                   ramp, [](double x) {
                       return std::clamp(255.0 - 2.0 * x, -255.0, 255.0);
                   });
    ProbeOperation("2x - 1 (expand)", OneStage(Input(CombinerRegister::TEXTURE_0, InputMapping::EXPAND_NORMAL), shader::ONE, OutputScale::NONE, 0), ramp,
                   [](double x) {
                       return std::clamp(2.0 * x - 255.0, -255.0, 255.0);
                   });
    ProbeOperation("(x - 1/2) x2 (output scale)",
                   OneStage(Input(CombinerRegister::TEXTURE_0, InputMapping::HALF_BIAS_NORMAL), shader::ONE, OutputScale::TIMES_TWO, 0), ramp,
                   [](double x) {
                       return std::clamp(2.0 * x - 255.0, -255.0, 255.0);
                   });
    ProbeOperation("x * 203/255", OneStage(texel, constant, OutputScale::NONE, 0x00CBCBCB), ramp, [](double x) {
        return x * 203.0 / 255.0;
    });
    ProbeOperation("x * 42/255", OneStage(texel, constant, OutputScale::NONE, 0x002A2A2A), ramp, [](double x) {
        return x * 42.0 / 255.0;
    });
    ProbeOperation("(x - 1/2) * 203/255 x2",
                   OneStage(Input(CombinerRegister::TEXTURE_0, InputMapping::HALF_BIAS_NORMAL), constant, OutputScale::TIMES_TWO, 0x00CBCBCB), ramp,
                   [](double x) {
                       return 2.0 * (x - 127.5) * 203.0 / 255.0;
                   });
    FreeTexture(ramp);
}

// The conversion cut off after each stage, on colours texel for texel: each stage's result against exact arithmetic,
// and the whole conversion against BT.601.
void ProbeConversion()
{
    // Colours: the bars, the ends of the ranges, and a spread of others.
    std::vector<std::array<uint8_t, 3>> colours;
    for (const Bar &bar : BARS)
        colours.push_back(bar.values);
    for (int luma : {0, 16, 128, 235, 255}) {
        for (int chroma : {0, 16, 128, 240, 255})
            colours.push_back({static_cast<uint8_t>(luma), static_cast<uint8_t>(chroma), static_cast<uint8_t>(255 - chroma)});
    }
    uint32_t seed = 12345;
    while (colours.size() < 128) {
        seed = seed * 1103515245u + 12345u;
        colours.push_back({static_cast<uint8_t>(16 + (seed >> 8) % 220), static_cast<uint8_t>(16 + (seed >> 16) % 225),
                           static_cast<uint8_t>(16 + (seed >> 24) % 225)});
    }
    const auto count = static_cast<uint32_t>(colours.size());
    std::array<Texture, 3> planes;
    for (uint32_t plane = 0; plane < 3; plane++) {
        planes[plane] = MakeTexture(count, 1, [&](uint32_t x, uint32_t) {
            return colours[x][plane];
        });
    }
    if (planes[0].memory == nullptr || planes[1].memory == nullptr || planes[2].memory == nullptr) {
        for (Texture &plane : planes)
            FreeTexture(plane);
        return;
    }
    shader::PixelSetup conversion;
    video::MakeYCbCrConversion(conversion);
    const std::array<const Texture *, 3> textures = {&planes[0], &planes[1], &planes[2]};
    for (uint32_t stages = 1; stages <= conversion.stageCount; stages++) {
        shader::PixelSetup cut = conversion;
        cut.stageCount = stages;
        const shader::CombinerRegister output = conversion.stages[stages - 1].rgb.sumOutput;
        std::vector<Color> found = ReadSigned(cut, output, textures, count);
        std::array<double, 3> lowest = {1e9, 1e9, 1e9};
        std::array<double, 3> highest = {-1e9, -1e9, -1e9};
        for (uint32_t x = 0; x < count; x++) {
            Registers registers;
            for (uint32_t plane = 0; plane < 3; plane++) {
                const double value = colours[x][plane] / 255.0;
                registers.textures[plane] = Exact{value, value, value};
            }
            Evaluate(conversion, stages, registers);
            const Exact &exact = Read(registers, conversion.stages[0], output);
            const std::array<int, 3> hardware = {found[x].red, found[x].green, found[x].blue};
            for (int channel = 0; channel < 3; channel++) {
                const double error = hardware[static_cast<size_t>(channel)] - ChannelOf(exact, channel) * 255.0;
                lowest[static_cast<size_t>(channel)] = std::min(lowest[static_cast<size_t>(channel)], error);
                highest[static_cast<size_t>(channel)] = std::max(highest[static_cast<size_t>(channel)], error);
            }
        }
        Inform(Text("colour probe: conversion stage %lu (into register 0x%X), error against exact arithmetic: red %+.2f to %+.2f, green %+.2f to "
                    "%+.2f, blue %+.2f to %+.2f levels",
                    static_cast<unsigned long>(stages - 1), static_cast<unsigned>(output), lowest[0], highest[0], lowest[1],
                    highest[1], lowest[2], highest[2]));
    }

    // The whole conversion as playback draws it, against BT.601 and against its own stages worked out exactly (the
    // difference is the constants' rounding).
    shader::PixelSetup whole = conversion;
    Draw(whole, textures, false, 0.0f, static_cast<float>(count), 0.0f, 1.0f, count, 1);
    int largest = 0;
    int largestExact = 0;
    uint32_t worst = 0;
    for (uint32_t x = 0; x < count; x++) {
        const Color screen = ScreenAt(x, 0);
        const Color reference = ConvertBT601(colours[x][0], colours[x][1], colours[x][2]);
        Registers registers;
        for (uint32_t plane = 0; plane < 3; plane++) {
            const double value = colours[x][plane] / 255.0;
            registers.textures[plane] = Exact{value, value, value};
        }
        Evaluate(conversion, conversion.stageCount, registers);
        const Color exact{Channel(std::max(0.0, registers.spare0.red) * 255.0), Channel(std::max(0.0, registers.spare0.green) * 255.0),
                          Channel(std::max(0.0, registers.spare0.blue) * 255.0)};
        if (Difference(screen, reference) > largest) {
            largest = Difference(screen, reference);
            worst = x;
        }
        largestExact = std::max(largestExact, Difference(screen, exact));
    }
    const Color worstScreen = ScreenAt(worst, 0);
    Inform(Text("colour probe: whole conversion: largest %d levels from BT.601 (Y %u Cb %u Cr %u: screen %d %d %d), %d from its own stages worked out "
                "exactly",
                largest, colours[worst][0], colours[worst][1], colours[worst][2], worstScreen.red, worstScreen.green, worstScreen.blue, largestExact));
    for (Texture &plane : planes)
        FreeTexture(plane);
}

// Where the GPU samples a texture drawn at 1:1 (as luma is) or 2:1 (as chroma is) against the pixel centres, down or
// across the whole screen: stripes 16 texels wide of 0 and 255 with the bilinear filter, and at each edge the two
// pixels beside it, whose values say how far the sample point is from where it should be (in 1/256 of a pixel,
// positive down or right). The 16x filter probe cannot see an offset this small, nor one that grows with the
// coordinate.
void ProbeSamplePosition(bool vertical, uint32_t magnification)
{
    const uint32_t screen = vertical ? gpu::GetFramebufferHeight() : gpu::GetFramebufferWidth();
    constexpr uint32_t STRIPE = 16;
    const uint32_t texels = screen / magnification;
    Texture texture = MakeTexture(vertical ? 8 : texels, vertical ? texels : 8, [&](uint32_t x, uint32_t y) {
        return static_cast<uint8_t>((((vertical ? y : x) / STRIPE) % 2) != 0 ? 255 : 0);
    });
    if (texture.memory == nullptr)
        return;
    shader::PixelSetup setup;
    setup.stages[0].rgb.a = Input(shader::CombinerRegister::TEXTURE_0);
    setup.stages[0].rgb.b = shader::ONE;
    setup.stages[0].rgb.sumOutput = shader::CombinerRegister::SPARE_0;
    setup.stageCount = 1;
    ShowRegister(setup, shader::CombinerRegister::SPARE_0);
    if (vertical)
        Draw(setup, {&texture, nullptr, nullptr}, true, 0.0f, 8.0f, 0.0f, static_cast<float>(texels), 8, screen);
    else
        Draw(setup, {&texture, nullptr, nullptr}, true, 0.0f, static_cast<float>(texels), 0.0f, 8.0f, screen, 8);
    // The value of the stripes at texel coordinate t (centres at k + 1/2), filtered.
    auto stripes = [&](double t) {
        const double centre = t - 0.5;
        const int below = static_cast<int>(std::floor(centre));
        const double weight = centre - below;
        auto at = [&](int index) {
            index = std::clamp(index, 0, static_cast<int>(texels) - 1);
            return ((static_cast<uint32_t>(index) / STRIPE) % 2) != 0 ? 255.0 : 0.0;
        };
        return at(below) * (1.0 - weight) + at(below + 1) * weight;
    };
    std::string samples;
    int lowest = 1000;
    int highest = -1000;
    const uint32_t edges = texels / STRIPE;
    for (uint32_t edge = 1; edge < edges; edge++) {
        // The two pixels around the edge; the offset (1/256 px steps, up to a quarter pixel) that fits them best.
        const uint32_t pixel = edge * STRIPE * magnification;
        const std::array<uint32_t, 2> pixels = {pixel - 1, pixel};
        std::array<int, 2> found{};
        for (size_t side = 0; side < 2; side++) {
            const Color color = vertical ? ScreenAt(2, pixels[side]) : ScreenAt(pixels[side], 2);
            found[side] = color.red;
        }
        int best = 0;
        double bestError = 1e9;
        for (int offset = -64; offset <= 64; offset++) {
            double error = 0.0;
            for (size_t side = 0; side < 2; side++) {
                const double t = (pixels[side] + 0.5 + offset / 256.0) / magnification;
                error += std::fabs(stripes(t) - found[side]);
            }
            if (error < bestError) {
                bestError = error;
                best = offset;
            }
        }
        lowest = std::min(lowest, best);
        highest = std::max(highest, best);
        if (edge == 1 || edge % 4 == 0 || edge + 1 == edges)
            samples += Text("%s%u:%+d", samples.empty() ? "" : " ", pixel, best);
    }
    Inform(Text("colour probe: sample point %s at %lu:1, in 1/256 px from the pixel centre (at edge pixel:offset): %s; from %+d to %+d",
                vertical ? "down the screen" : "across the screen", static_cast<unsigned long>(magnification), samples.c_str(), lowest, highest));
    FreeTexture(texture);
}

}  // namespace probe

void TestColourProbe()
{
    probe::ProbeFilter(false, 0, 255);
    probe::ProbeFilter(true, 0, 255);
    probe::ProbeFilter(false, 50, 150);
    probe::ProbeSamplePosition(true, 1);
    probe::ProbeSamplePosition(true, 2);
    probe::ProbeSamplePosition(false, 1);
    probe::ProbeSamplePosition(false, 2);
    probe::ProbeArithmetic();
    probe::ProbeConversion();
    shader::UseFixedFunction();
    Report(true, "colour probe", "ran (its INFO lines are for the console's numbers)");
}

// --- Playing

void ReportPlay(const char *path, const video::PlayStatistics &statistics)
{
    Inform(Text("play %s: %lu decoded, %lu shown, %lu skipped, %.1f fps over %.1f s; decode %.2f ms (longest %.2f), upload %.2f ms, present %.2f ms, "
                "sound %.2f ms, read %.2f ms",
                path, static_cast<unsigned long>(statistics.framesDecoded), static_cast<unsigned long>(statistics.framesShown),
                static_cast<unsigned long>(statistics.framesSkipped), statistics.framesPerSecond, statistics.playedSeconds,
                statistics.averageDecodeMilliseconds, statistics.longestDecodeMilliseconds, statistics.averageUploadMilliseconds,
                statistics.averagePresentMilliseconds, statistics.averageSoundMilliseconds, statistics.averageReadMilliseconds));
    Inform(Text("play %s: drift %+.1f ms (%+.1f to %+.1f), first %+.1f ms, last %+.1f ms; sound %s, %lu gaps, clock %.4f s a second", path,
                statistics.averageDriftMilliseconds, statistics.earliestDriftMilliseconds, statistics.longestDriftMilliseconds,
                statistics.firstMinuteDriftMilliseconds, statistics.lastMinuteDriftMilliseconds, statistics.soundPlayed ? "played" : "NOT played",
                static_cast<unsigned long>(statistics.soundGaps), statistics.soundClockRate));
}

void TestPlaying(const char *path, uint32_t expectedFrames)
{
    video::Video *clip = nullptr;
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "play", Text("%s did not open", path));
        return;
    }
    double framePeriodMilliseconds = 1000.0 / video::GetInformation(*clip).framesPerSecond;
    video::PlayStatistics statistics;
    video::PlayResult result = video::Play(*clip, {}, &statistics);
    video::Close(clip);
    ReportPlay(path, statistics);
    Report(result == video::PlayResult::ENDED && statistics.framesDecoded == expectedFrames
               && statistics.framesShown + statistics.framesSkipped == statistics.framesDecoded && statistics.soundPlayed,
           "play", Text("%s: %s, %lu of %lu pictures decoded, %lu shown", path, video::DescribePlayResult(result),
                        static_cast<unsigned long>(statistics.framesDecoded), static_cast<unsigned long>(expectedFrames),
                        static_cast<unsigned long>(statistics.framesShown)));
    // The picture stays within a frame of the sound, on average and from the start to the end.
    double change = statistics.lastMinuteDriftMilliseconds - statistics.firstMinuteDriftMilliseconds;
    Report(std::fabs(statistics.averageDriftMilliseconds) < framePeriodMilliseconds && std::fabs(change) < framePeriodMilliseconds, "drift under a frame",
           Text("%s: average %+.1f ms, first %+.1f ms, last %+.1f ms (a frame is %.1f ms)", path, statistics.averageDriftMilliseconds,
                statistics.firstMinuteDriftMilliseconds, statistics.lastMinuteDriftMilliseconds, framePeriodMilliseconds));
}

// shouldStop for the stop test: true once a second has gone by.
bool StopAfterOneSecond(void *context)
{
    return MillisecondsSince(*static_cast<Clock::time_point *>(context)) >= 1000.0;
}

void TestStopping()
{
    video::Video *clip = nullptr;
    if (video::Open(PATTERN_CLIP, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "stop", "the clip did not open");
        return;
    }
    Clock::time_point started = Clock::now();
    video::PlayOptions options;
    options.shouldStop = StopAfterOneSecond;
    options.context = &started;
    options.logStatistics = false;
    video::PlayResult result = video::Play(*clip, options);
    double spent = MillisecondsSince(started);
    video::Close(clip);
    Report(result == video::PlayResult::STOPPED && spent < 2500.0, "stop", Text("%s after %.0f ms", video::DescribePlayResult(result), spent));
}

// --- Seeking

// How far the first picture after a seek may be from the time asked for (about a group of pictures), and how long a
// seek may take while playing (from the command to the first picture being ready).
constexpr double SEEK_TOLERANCE_SECONDS = 1.0;
constexpr double SEEK_MOST_MILLISECONDS = 1000.0;

void TestSeekingFrames(const char *path, std::initializer_list<double> times)
{
    video::Video *clip = nullptr;
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "seek frames", Text("%s did not open", path));
        return;
    }
    const double duration = video::GetInformation(*clip).durationSeconds;
    for (const double asked : times) {
        const double target = std::clamp(asked, 0.0, duration);
        Clock::time_point started = Clock::now();
        const bool sought = video::Seek(*clip, asked);
        video::Frame frame{};
        const bool decoded = sought && video::NextFrame(*clip, &frame);
        const double spent = MillisecondsSince(started);
        // At the end there may be no picture left to give.
        const bool passed = sought && (decoded ? std::fabs(frame.time - target) <= SEEK_TOLERANCE_SECONDS : target >= duration - SEEK_TOLERANCE_SECONDS);
        Report(passed, "seek frames",
               Text("%s to %.1f s: %s %.3f s, %.1f ms", path, asked, decoded ? "first picture at" : "no picture,", decoded ? frame.time : 0.0, spent));
    }
    video::Close(clip);
}

// The seeks a play makes: when the picture on the screen reaches at (seconds), seek to target; and the first position
// control is given after each seek (the first picture there).
struct SeekPlan {
    std::vector<std::pair<double, double>> seeks;
    size_t next = 0;
    bool waiting = false;
    std::vector<double> landed;
};

video::PlayCommand ControlBySeekPlan(const video::PlayPosition &position, void *context)
{
    auto *plan = static_cast<SeekPlan *>(context);
    if (plan->waiting) {
        plan->landed.push_back(position.seconds);
        plan->waiting = false;
    }
    if (plan->next >= plan->seeks.size() || position.seconds < plan->seeks[plan->next].first)
        return {};
    const double target = plan->seeks[plan->next].second;
    plan->next++;
    plan->waiting = true;
    return {video::PlayAction::SEEK_TO, target};
}

void TestSeekingWhilePlaying(const char *path, std::vector<std::pair<double, double>> seeks)
{
    video::Video *clip = nullptr;
    if (video::Open(path, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "seek while playing", Text("%s did not open", path));
        return;
    }
    const video::Information information = video::GetInformation(*clip);
    const double framePeriodMilliseconds = 1000.0 / information.framesPerSecond;
    SeekPlan plan;
    plan.seeks = std::move(seeks);
    video::PlayOptions options;
    options.control = ControlBySeekPlan;
    options.context = &plan;
    video::PlayStatistics statistics;
    const video::PlayResult result = video::Play(*clip, options, &statistics);
    video::Close(clip);
    ReportPlay(path, statistics);
    std::string landings;
    bool near = plan.landed.size() == plan.seeks.size();
    for (size_t index = 0; index < plan.landed.size(); index++) {
        const double target = std::clamp(plan.seeks[index].second, 0.0, information.durationSeconds);
        near = near && std::fabs(plan.landed[index] - target) <= SEEK_TOLERANCE_SECONDS;
        landings += Text(" %.1f->%.2f", target, plan.landed[index]);
    }
    Report(result == video::PlayResult::ENDED && statistics.seeks == plan.seeks.size() && near && statistics.longestSeekMilliseconds < SEEK_MOST_MILLISECONDS,
           "seek while playing", Text("%s: %s, %lu seeks (asked -> first picture:%s), longest %.0f ms, %lu shown, %lu skipped", path,
                                      video::DescribePlayResult(result), static_cast<unsigned long>(statistics.seeks), landings.c_str(),
                                      statistics.longestSeekMilliseconds, static_cast<unsigned long>(statistics.framesShown),
                                      static_cast<unsigned long>(statistics.framesSkipped)));
    // After the seeks the picture stays with the sound: on average, over the end (after the last seek), and without a
    // run of skipped pictures.
    Report(std::fabs(statistics.averageDriftMilliseconds) < framePeriodMilliseconds
               && std::fabs(statistics.lastMinuteDriftMilliseconds) < framePeriodMilliseconds && statistics.framesSkipped <= 4 * (statistics.seeks + 1) && statistics.soundPlayed,
           "drift after seeks", Text("%s: average %+.1f ms, at the end %+.1f ms, %lu skipped (a frame is %.1f ms)", path, statistics.averageDriftMilliseconds,
                                     statistics.lastMinuteDriftMilliseconds, static_cast<unsigned long>(statistics.framesSkipped), framePeriodMilliseconds));
}

// --- The C API

void TestCApi()
{
    xodk_media_video *clip = nullptr;
    xodk_media_open_result opened = xodk_media_open_video(MP3_CLIP, &clip);
    if (opened != XODK_MEDIA_OPEN_SUCCESS) {
        Report(false, "C API", xodk_media_describe_open_result(opened));
        return;
    }
    xodk_media_information information = xodk_media_get_information(clip);
    xodk_media_play_options options;
    xodk_media_default_play_options(&options);
    xodk_media_frame frame;
    bool decoded = xodk_media_next_frame(clip, &frame);
    xodk_media_frame later;
    bool sought = xodk_media_seek(clip, 4.0) && xodk_media_next_frame(clip, &later) && std::fabs(later.time - 4.0) <= SEEK_TOLERANCE_SECONDS;
    xodk_media_close_video(clip);
    Report(sought && options.control == nullptr, "C API seek", Text("to 4 s: %s", sought ? Text("the picture at %.2f s", later.time).c_str() : "FAILED"));
    Report(information.width == 640 && information.audio_codec == XODK_MEDIA_AUDIO_MP3 && information.video_codec == XODK_MEDIA_VIDEO_MPEG1
               && options.fit == XODK_MEDIA_FIT_LETTERBOX && options.sound && options.volume == 1.0f && decoded && frame.width == 640,
           "C API", Text("%lu x %lu %s %s, defaults fit %u sound %d volume %.1f, first picture %s", static_cast<unsigned long>(information.width),
                         static_cast<unsigned long>(information.height), xodk_media_describe_video_codec(information.video_codec),
                         xodk_media_describe_audio_codec(information.audio_codec), options.fit, options.sound, options.volume,
                         decoded ? "decoded" : "NOT decoded"));
    // An MPEG-2 clip through the C API.
    xodk_media_video *interlaced = nullptr;
    opened = xodk_media_open_video(MPEG2_BARS_CLIP, &interlaced);
    xodk_media_information mpeg2 = opened == XODK_MEDIA_OPEN_SUCCESS ? xodk_media_get_information(interlaced) : xodk_media_information{};
    xodk_media_close_video(interlaced);
    Report(opened == XODK_MEDIA_OPEN_SUCCESS && mpeg2.video_codec == XODK_MEDIA_VIDEO_MPEG2 && mpeg2.interlaced && mpeg2.width == 720, "C API",
           Text("%s: %s, %s%s", MPEG2_BARS_CLIP, xodk_media_describe_open_result(opened), xodk_media_describe_video_codec(mpeg2.video_codec),
                mpeg2.interlaced ? " interlaced" : ""));
}

}  // namespace

int main()
{
    status::Start("video_playback", 19, status::Display::OVER_GPU);
    // The GPU runs throughout: the colour checks draw with it; Play shares it.
    gpu::InitializeResult started = gpu::Initialize();
    if (started != gpu::InitializeResult::SUCCESS) {
        Report(false, "GPU", gpu::DescribeInitializeResult(started));
        status::Finish();
        for (;;)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    FindBootVideo();
    status::Begin("opening");
    TestOpening();
    status::Begin("decoding");
    TestDecoding(BARS_CLIP, 300);
    TestDecoding(PATTERN_CLIP, 300);
    TestDecoding(MP3_CLIP, 200);
    TestDecoding(BIDIRECTIONAL_CLIP, 300);
    status::Begin("bit-exact against pl_mpeg");
    TestBitExact(BARS_CLIP);
    TestBitExact(PATTERN_CLIP);
    TestBitExact(MP3_CLIP);
    TestBitExact(BIDIRECTIONAL_CLIP);
    status::Begin("MPEG-2 decoding");
    if (bootVideoPresent)
        TestDecoding(BOOT_VIDEO_CLIP, 240);
    TestDecoding(MPEG2_BARS_CLIP, 300);
    TestDecoding(MPEG2_PATTERN_CLIP, 300);
    status::Begin("MPEG-2, SIMD against portable");
    if (bootVideoPresent)
        TestSIMDAgainstPortable(BOOT_VIDEO_CLIP);
    TestSIMDAgainstPortable(MPEG2_BARS_CLIP);
    TestSIMDAgainstPortable(MPEG2_PATTERN_CLIP);
    TestSIMDAgainstPortable(MPEG2_SYNC_CLIP);
    status::Begin("decode benchmark, 640 x 480");
    BenchmarkDecoding(BARS_CLIP, false);
    BenchmarkDecoding(MP3_CLIP, false);
    status::Begin("decode benchmark, 1280 x 720");
    BenchmarkDecoding(PATTERN_CLIP, true);
    BenchmarkDecoding(BIDIRECTIONAL_CLIP, true);
    status::Begin("MPEG-2 decode benchmark");
    if (bootVideoPresent)
        BenchmarkDecoding(BOOT_VIDEO_CLIP, true);
    BenchmarkDecoding(MPEG2_BARS_CLIP, false);
    BenchmarkDecoding(MPEG2_PATTERN_CLIP, true);
    status::Begin("colour conversion");
    TestColourConversion();
    TestDecodedPictureColour(MPEG2_BARS_CLIP);
    Inform("GPU errors stop the console with a report, so a run that gets here had none");
    status::Begin("colour probe");
    TestColourProbe();
    status::Begin("conversion paths");
    CompareConversionPaths(BARS_CLIP);
    CompareConversionPaths(PATTERN_CLIP);
    status::Begin("play 640 x 480, MP2");
    TestPlaying(BARS_CLIP, 300);
    status::Begin("play 1280 x 720, MP2");
    TestPlaying(PATTERN_CLIP, 300);
    TestPlaying(BIDIRECTIONAL_CLIP, 300);
    status::Begin("play 640 x 480, MP3");
    TestPlaying(MP3_CLIP, 200);
    status::Begin("play MPEG-2: 848 x 480, 720 x 480 interlaced, 1280 x 720");
    if (bootVideoPresent)
        TestPlaying(BOOT_VIDEO_CLIP, 240);
    TestPlaying(MPEG2_BARS_CLIP, 300);
    TestPlaying(MPEG2_PATTERN_CLIP, 300);
    status::Begin("MPEG-2 drift over a minute, interlaced");
    TestPlaying(MPEG2_SYNC_CLIP, 1800);
    status::Begin("drift over five minutes");
    TestPlaying(LONG_CLIP, 9000);
    status::Begin("seeking");
    TestSeekingFrames(LONG_CLIP, {120.0, 30.5, 299.0, 0.0, 400.0, 1.0});
    TestSeekingFrames(MPEG2_SYNC_CLIP, {20.0, 5.0, 45.5, 0.0, 70.0});
    TestSeekingWhilePlaying(LONG_CLIP, {{2.0, 120.0}, {122.0, 30.0}, {32.0, 0.0}, {1.0, 290.0}});
    TestSeekingWhilePlaying(MPEG2_SYNC_CLIP, {{2.0, 40.0}, {42.0, 10.0}, {12.0, 52.0}});
    status::Begin("stop and the C API");
    TestStopping();
    TestCApi();
    std::printf("video_playback: done, %d failed\n", failures);
    status::Finish();
    // The verdict stays on the screen, over black frames.
    for (;;) {
        gpu::Fill(0, 0, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight()), 0xFF000000);
        status::DrawOverFrame();
        while (!gpu::FinishFrame())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}
