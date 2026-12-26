// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The frame by frame video calls a title uses with OpenGL, on clips the Makefile makes with ffmpeg (D:\clips):
//
//   - DrawFrameToTexture: decoded colour bars drawn into textures of the picture's size (a linear 2D texture at 640 x
//     480, a swizzled one at 256 x 256, a rectangle texture), read back with glGetTexImage and compared with BT.601
//     worked out on the processor, as tests/video_playback compares DrawFrame's; a picture stretched over a smaller
//     texture and over one larger than the screen, where the bars are wide; OpenGL's state after it (the bound framebuffer object, the viewport, the
//     combiners, the active texture unit) and draws after it going where the title's state says, with the texture as
//     drawn; the failures (no such texture, no level 0, no current context); and the C API.
//   - The sound (StartSound): a clip without sound; the clock against the processor's over two seconds; pausing and
//     resuming; the pictures coming due by the clock at the clip's rate; the end of the clip (the clock goes on) and
//     Rewind (the clock starts again at 0); a seek (the clock waits at the time asked for, then goes on from the first
//     picture there); StopSound; and the C API.
//
// Each check prints "video_frame_by_frame: PASS ..." or "video_frame_by_frame: FAIL ..." to the debug output, after
// "video_frame_by_frame: running <group>"; "video_frame_by_frame: done, P passed, F failed" ends the run.

#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>
#include <xodk.h>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
namespace video = xodk::media::video;
namespace gl = xodk::graphics::gl;

namespace {

using Clock = std::chrono::steady_clock;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
constexpr int GROUPS = 8;

constexpr const char *BARS_CLIP = "D:\\clips\\bars_640x480.mpg";
constexpr const char *SQUARE_CLIP = "D:\\clips\\bars_256x256.mpg";
constexpr const char *SILENT_CLIP = "D:\\clips\\silent_320x240.mpg";

int passed = 0;
int failed = 0;

// The group the checks report under.
const char *currentGroup = "";

void BeginGroup(const char *group)
{
    currentGroup = group;
    std::printf("video_frame_by_frame: running %s\n", group);
    status::Begin("%s", group);
}

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "video_frame_by_frame: %s %s: %s (%s)\n", ok ? "PASS" : "FAIL", currentGroup,
                   check, detail);
}

void Inform(const char *line)
{
    status::Report(status::Verdict::INFO, "video_frame_by_frame: INFO %s\n", line);
}

// --- BT.601 on the processor (as tests/video_playback works it out)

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

int Difference(const Color &first, const Color &second)
{
    return std::max({std::abs(first.red - second.red), std::abs(first.green - second.green), std::abs(first.blue - second.blue)});
}

// A decoded picture of colour bars, with sharp chroma edges: the bilinear filter's own rounding adds to it
// (tests/video_playback's tolerance for DrawFrame).
constexpr int PICTURE_TOLERANCE = 6;
constexpr double PICTURE_WITHIN_TWO = 0.99;

// --- Textures

// A texture of target at width x height, level 0 BGRA with no texels yet, filtered linearly and clamped.
GLuint MakeTexture(GLenum target, int width, int height)
{
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(target, texture);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(target, 0, GL_RGBA8, width, height, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(target, 0);
    return texture;
}

// Level 0 of texture as RGBA bytes, its first row first.
std::vector<uint8_t> ReadTexture(GLenum target, GLuint texture, int width, int height)
{
    std::vector<uint8_t> rgba(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    glBindTexture(target, texture);
    glGetTexImage(target, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(target, 0);
    return rgba;
}

Color TexelAt(const std::vector<uint8_t> &rgba, int width, int x, int y)
{
    const uint8_t *texel = rgba.data() + (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
    return Color{texel[0], texel[1], texel[2]};
}

// How far a texture of the picture's size is from the reference, every second texel.
struct Comparison {
    int largest = 0;
    double withinTwo = 0.0;
    int worstX = 0;
    int worstY = 0;
    Color worstTexel{};
    Color worstReference{};
};

Comparison CompareTexture(const video::Frame &frame, const std::vector<uint8_t> &rgba)
{
    Comparison result;
    uint64_t count = 0;
    uint64_t close = 0;
    const int width = static_cast<int>(frame.width);
    for (int y = 0; y < static_cast<int>(frame.height); y += 2) {
        for (int x = 0; x < width; x += 2) {
            const Color reference = ReferenceAt(frame, static_cast<uint32_t>(x), static_cast<uint32_t>(y));
            const Color texel = TexelAt(rgba, width, x, y);
            const int difference = Difference(texel, reference);
            count++;
            close += difference <= 2 ? 1 : 0;
            if (difference > result.largest) {
                result.largest = difference;
                result.worstX = x;
                result.worstY = y;
                result.worstTexel = texel;
                result.worstReference = reference;
            }
        }
    }
    result.withinTwo = count > 0 ? static_cast<double>(close) / static_cast<double>(count) : 0.0;
    return result;
}

void ReportComparison(const char *check, const Comparison &comparison)
{
    char detail[256];
    std::snprintf(detail, sizeof(detail), "largest difference %d at (%d, %d): texture (%d, %d, %d), BT.601 (%d, %d, %d); %.1f%% within 2",
                  comparison.largest, comparison.worstX, comparison.worstY, comparison.worstTexel.red, comparison.worstTexel.green,
                  comparison.worstTexel.blue, comparison.worstReference.red, comparison.worstReference.green, comparison.worstReference.blue,
                  comparison.withinTwo * 100.0);
    Report(comparison.largest <= PICTURE_TOLERANCE && comparison.withinTwo >= PICTURE_WITHIN_TWO, check, detail);
}

// Opens path and decodes its first picture into frame; null (reported) when it cannot.
video::Video *OpenWithPicture(const char *path, video::Frame &frame)
{
    video::Video *clip = nullptr;
    video::OpenResult opened = video::Open(path, &clip);
    if (opened != video::OpenResult::SUCCESS) {
        Report(false, "open", video::DescribeOpenResult(opened));
        return nullptr;
    }
    if (!video::NextFrame(*clip, &frame)) {
        Report(false, "first picture", path);
        video::Close(clip);
        return nullptr;
    }
    return clip;
}

// A texture of the picture's size of target, drawn and compared texel for texel.
void TestPictureSize(const char *path, GLenum target, const char *check)
{
    video::Frame frame{};
    video::Video *clip = OpenWithPicture(path, frame);
    if (clip == nullptr)
        return;
    const int width = static_cast<int>(frame.width);
    const int height = static_cast<int>(frame.height);
    GLuint texture = MakeTexture(target, width, height);
    if (!video::DrawFrameToTexture(*clip, frame, texture)) {
        Report(false, check, "DrawFrameToTexture returned false");
    } else {
        ReportComparison(check, CompareTexture(frame, ReadTexture(target, texture, width, height)));
    }
    glDeleteTextures(1, &texture);
    video::Close(clip);
}

// The 640 x 480 bars stretched over a texture of sizeX x sizeY, every step-th texel each way: each against the reference
// at its centre's place in the picture, where the picture is the same 4 pixels around it (inside a bar, away from its
// edges). A texture larger than the screen (1280 x 720 on this 640 x 480 screen) is drawn whole: the viewport and the
// window clip cover the texture, not the screen.
void TestStretched(int sizeX, int sizeY, int step, int least, const char *check)
{
    video::Frame frame{};
    video::Video *clip = OpenWithPicture(BARS_CLIP, frame);
    if (clip == nullptr)
        return;
    GLuint texture = MakeTexture(GL_TEXTURE_2D, sizeX, sizeY);
    if (!video::DrawFrameToTexture(*clip, frame, texture)) {
        Report(false, check, "DrawFrameToTexture returned false");
    } else {
        const std::vector<uint8_t> rgba = ReadTexture(GL_TEXTURE_2D, texture, sizeX, sizeY);
        int largest = 0;
        int compared = 0;
        int worstX = 0;
        int worstY = 0;
        for (int y = 0; y < sizeY; y += step) {
            for (int x = 0; x < sizeX; x += step) {
                const auto pictureX = static_cast<uint32_t>((x + 0.5) * frame.width / sizeX);
                const auto pictureY = static_cast<uint32_t>((y + 0.5) * frame.height / sizeY);
                if (pictureX < 4 || pictureY < 4 || pictureX + 4 >= frame.width || pictureY + 4 >= frame.height)
                    continue;
                const Color reference = ReferenceAt(frame, pictureX, pictureY);
                bool even = true;
                for (int offset : {-4, 4}) {
                    even = even && Difference(ReferenceAt(frame, pictureX + static_cast<uint32_t>(offset), pictureY), reference) <= 1;
                    even = even && Difference(ReferenceAt(frame, pictureX, pictureY + static_cast<uint32_t>(offset)), reference) <= 1;
                }
                if (!even)
                    continue;
                compared++;
                const int difference = Difference(TexelAt(rgba, sizeX, x, y), reference);
                if (difference > largest) {
                    largest = difference;
                    worstX = x;
                    worstY = y;
                }
            }
        }
        char detail[128];
        std::snprintf(detail, sizeof(detail), "%d texels inside bars, largest difference %d at (%d, %d)", compared, largest, worstX, worstY);
        Report(compared > least && largest <= PICTURE_TOLERANCE, check, detail);
    }
    glDeleteTextures(1, &texture);
    video::Close(clip);
}

// --- OpenGL's state after DrawFrameToTexture

// The colour at GL window coordinates (x, y) of the read surface.
Color PixelAt(int x, int y)
{
    uint8_t pixel[4] = {0, 0, 0, 0};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    return Color{pixel[0], pixel[1], pixel[2]};
}

void TestStateAfter()
{
    video::Frame frame{};
    video::Video *clip = OpenWithPicture(BARS_CLIP, frame);
    if (clip == nullptr)
        return;
    const int width = static_cast<int>(frame.width);
    const int height = static_cast<int>(frame.height);
    GLuint videoTexture = MakeTexture(GL_TEXTURE_2D, width, height);
    // The title's own framebuffer object, bound with its viewport, unit 1 active and the combiners on.
    GLuint ownTexture = MakeTexture(GL_TEXTURE_2D, 64, 64);
    GLuint framebuffer = 0;
    glGenFramebuffersEXT(1, &framebuffer);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, ownTexture, 0);
    glViewport(8, 4, 48, 40);
    glActiveTexture(GL_TEXTURE1);
    glEnable(GL_REGISTER_COMBINERS_NV);
    const bool drawn = video::DrawFrameToTexture(*clip, frame, videoTexture);

    GLint binding = 0;
    GLint viewport[4] = {};
    GLint active = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING_EXT, &binding);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    const bool combiners = glIsEnabled(GL_REGISTER_COMBINERS_NV) == GL_TRUE;
    char detail[160];
    std::snprintf(detail, sizeof(detail), "drawn %d, framebuffer %d, viewport %d %d %d %d, active unit 0x%X, combiners %d, GL error 0x%04X", drawn,
                  binding, viewport[0], viewport[1], viewport[2], viewport[3], active, combiners, glGetError());
    Report(drawn && binding == static_cast<GLint>(framebuffer) && viewport[0] == 8 && viewport[1] == 4 && viewport[2] == 48 && viewport[3] == 40
               && active == GL_TEXTURE1 && combiners,
           "state kept", detail);
    glDisable(GL_REGISTER_COMBINERS_NV);
    glActiveTexture(GL_TEXTURE0);

    // A clear and a draw after it go to the title's framebuffer object, inside its viewport, not into the video texture.
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glColor3f(1.0f, 0.0f, 0.0f);
    glBegin(GL_QUADS);
    glVertex2f(-1.0f, -1.0f);
    glVertex2f(1.0f, -1.0f);
    glVertex2f(1.0f, 1.0f);
    glVertex2f(-1.0f, 1.0f);
    glEnd();
    const Color inside = PixelAt(30, 20);
    const Color outside = PixelAt(2, 2);
    std::snprintf(detail, sizeof(detail), "inside the viewport (%d, %d, %d), outside (%d, %d, %d)", inside.red, inside.green, inside.blue, outside.red,
                  outside.green, outside.blue);
    Report(Difference(inside, Color{255, 0, 0}) <= 2 && Difference(outside, Color{0, 0, 255}) <= 2, "draws go to the title's framebuffer", detail);
    ReportComparison("video texture untouched by them", CompareTexture(frame, ReadTexture(GL_TEXTURE_2D, videoTexture, width, height)));

    // The window, the video texture drawn on it texel for texel (fixed function, GL_REPLACE): what was drawn into it.
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_PROJECTION);
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, -1.0, 1.0);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, videoTexture);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    // The texture's first row (the picture's top) at the window's top.
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 1.0f);
    glVertex2f(0.0f, 0.0f);
    glTexCoord2f(1.0f, 1.0f);
    glVertex2f(static_cast<float>(WIDTH), 0.0f);
    glTexCoord2f(1.0f, 0.0f);
    glVertex2f(static_cast<float>(WIDTH), static_cast<float>(HEIGHT));
    glTexCoord2f(0.0f, 0.0f);
    glVertex2f(0.0f, static_cast<float>(HEIGHT));
    glEnd();
    glDisable(GL_TEXTURE_2D);
    int largest = 0;
    for (int y = 8; y < HEIGHT; y += 32) {
        for (int x = 8; x < WIDTH; x += 32)
            largest = std::max(largest, Difference(PixelAt(x, HEIGHT - 1 - y), ReferenceAt(frame, static_cast<uint32_t>(x), static_cast<uint32_t>(y))));
    }
    std::snprintf(detail, sizeof(detail), "largest difference %d from BT.601 over 300 pixels", largest);
    Report(largest <= PICTURE_TOLERANCE, "the texture drawn on the window", detail);

    glDeleteFramebuffersEXT(1, &framebuffer);
    const GLuint textures[2] = {videoTexture, ownTexture};
    glDeleteTextures(2, textures);
    video::Close(clip);
}

void TestFailures()
{
    video::Frame frame{};
    video::Video *clip = OpenWithPicture(BARS_CLIP, frame);
    if (clip == nullptr)
        return;
    Report(!video::DrawFrameToTexture(*clip, frame, 4321), "no such texture", "returns false");
    GLuint empty = 0;
    glGenTextures(1, &empty);
    glBindTexture(GL_TEXTURE_2D, empty);
    glBindTexture(GL_TEXTURE_2D, 0);
    Report(!video::DrawFrameToTexture(*clip, frame, empty), "a texture without level 0", "returns false");
    GLuint texture = MakeTexture(GL_TEXTURE_2D, 64, 64);
    gl::Context *context = gl::GetCurrentContext();
    const bool cleared = gl::MakeCurrent(nullptr);
    const bool withoutContext = video::DrawFrameToTexture(*clip, frame, texture);
    const bool restored = gl::MakeCurrent(context);
    Report(cleared && restored && !withoutContext, "no current context", "returns false");
    auto *cClip = reinterpret_cast<xodk_media_video *>(clip);
    const auto *cFrame = reinterpret_cast<const xodk_media_frame *>(&frame);
    Report(xodk_media_draw_frame_to_texture(cClip, cFrame, texture), "C API", "xodk_media_draw_frame_to_texture");
    const GLuint textures[2] = {empty, texture};
    glDeleteTextures(2, textures);
    video::Close(clip);
}

// --- The sound

// Keeps the sound fed (GetSoundSeconds every few milliseconds) for seconds; returns the clock at the end.
double WaitFeeding(video::Video &clip, double seconds)
{
    const Clock::time_point start = Clock::now();
    double clock = video::GetSoundSeconds(clip);
    while (std::chrono::duration<double>(Clock::now() - start).count() < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        clock = video::GetSoundSeconds(clip);
    }
    return clock;
}

// The processor's seconds since start.
double SecondsSince(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

void TestNoSound()
{
    video::Video *clip = nullptr;
    if (video::Open(SILENT_CLIP, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "clip without sound", "did not open");
        return;
    }
    video::SoundResult result = video::StartSound(*clip, 1.0f);
    Report(result == video::SoundResult::NO_SOUND && video::GetSoundSeconds(*clip) == 0.0, "clip without sound", video::DescribeSoundResult(result));
    video::Close(clip);
}

void TestSoundClock()
{
    video::Video *clip = nullptr;
    if (video::Open(BARS_CLIP, &clip) != video::OpenResult::SUCCESS) {
        Report(false, "open", BARS_CLIP);
        return;
    }
    video::SoundResult result = video::StartSound(*clip, 0.5f);
    Report(result == video::SoundResult::STARTED, "StartSound", video::DescribeSoundResult(result));
    if (result != video::SoundResult::STARTED) {
        video::Close(clip);
        return;
    }
    char detail[160];
    const double first = video::GetSoundSeconds(*clip);
    const Clock::time_point start = Clock::now();
    const double later = WaitFeeding(*clip, 2.0);
    const double processor = SecondsSince(start);
    std::snprintf(detail, sizeof(detail), "at start %.3f s; %.3f s on the clock in %.3f s of the processor's", first, later - first, processor);
    Report(first <= 0.05 && std::abs((later - first) - processor) <= 0.1, "the clock runs with the sound", detail);

    video::PauseSound(*clip, true);
    const double pausedAt = video::GetSoundSeconds(*clip);
    const double whilePaused = WaitFeeding(*clip, 0.5);
    video::PauseSound(*clip, false);
    const double resumed = WaitFeeding(*clip, 0.5);
    std::snprintf(detail, sizeof(detail), "paused at %.3f s, %.3f s after half a second paused, %.3f s half a second after resuming", pausedAt, whilePaused,
                  resumed);
    Report(whilePaused == pausedAt && resumed - pausedAt >= 0.4 && resumed - pausedAt <= 0.6, "pause and resume", detail);

    // The pictures come due by the clock: about 30 a second (the clip's rate) over two seconds.
    video::Rewind(*clip);
    const double rewound = video::GetSoundSeconds(*clip);
    video::Frame frame{};
    bool haveNext = video::NextFrame(*clip, &frame);
    int shown = 0;
    double lastTime = 0.0;
    const Clock::time_point showing = Clock::now();
    while (SecondsSince(showing) < 2.0) {
        const double now = video::GetSoundSeconds(*clip);
        while (haveNext && frame.time <= now) {
            shown++;
            lastTime = frame.time;
            haveNext = video::NextFrame(*clip, &frame);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::snprintf(detail, sizeof(detail), "after Rewind the clock at %.3f s; %d pictures due in 2 s, the last at %.3f s", rewound, shown, lastTime);
    Report(rewound >= -0.05 && rewound <= 0.05 && shown >= 56 && shown <= 64, "pictures due by the clock", detail);

    // To the end: the clock goes on past the last picture, then Rewind starts it again at 0.
    while (haveNext) {
        const double now = video::GetSoundSeconds(*clip);
        while (haveNext && frame.time <= now) {
            lastTime = frame.time;
            haveNext = video::NextFrame(*clip, &frame);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const double atEnd = video::GetSoundSeconds(*clip);
    const double pastEnd = WaitFeeding(*clip, 1.0);
    video::Rewind(*clip);
    const double again = video::GetSoundSeconds(*clip);
    const double runningAgain = WaitFeeding(*clip, 0.5);
    std::snprintf(detail, sizeof(detail), "last picture %.3f s, clock %.3f s then %.3f s a second later; after Rewind %.3f s, then %.3f s", lastTime, atEnd,
                  pastEnd, again, runningAgain);
    Report(pastEnd - atEnd >= 0.9 && pastEnd - atEnd <= 1.1 && again >= -0.05 && again <= 0.05 && runningAgain >= 0.4 && runningAgain <= 0.6,
           "the end and Rewind (a loop)", detail);

    // A seek: the clock says the time asked for until the first picture there, then goes on from that picture's time.
    const bool sought = video::Seek(*clip, 3.0);
    const double waiting = WaitFeeding(*clip, 0.2);
    haveNext = video::NextFrame(*clip, &frame);
    const double atPicture = video::GetSoundSeconds(*clip);
    const double afterPicture = WaitFeeding(*clip, 0.5);
    std::snprintf(detail, sizeof(detail), "clock %.3f s before the picture, the picture at %.3f s, the clock then %.3f s and %.3f s half a second later",
                  waiting, frame.time, atPicture, afterPicture);
    Report(sought && haveNext && waiting == 3.0 && std::abs(frame.time - 3.0) <= 0.6 && std::abs(atPicture - frame.time) <= 0.1
               && std::abs(afterPicture - atPicture - 0.5) <= 0.1,
           "seek", detail);

    video::StopSound(*clip);
    Report(video::GetSoundSeconds(*clip) == 0.0, "StopSound", "the clock reads 0 without sound");

    auto *cClip = reinterpret_cast<xodk_media_video *>(clip);
    const xodk_media_sound_result started = xodk_media_start_sound(cClip, 0.5f);
    const double cFirst = xodk_media_get_sound_seconds(cClip);
    WaitFeeding(*clip, 0.3);
    xodk_media_pause_sound(cClip, true);
    const double cPaused = xodk_media_get_sound_seconds(cClip);
    xodk_media_pause_sound(cClip, false);
    xodk_media_stop_sound(cClip);
    std::snprintf(detail, sizeof(detail), "%s; clock %.3f s, %.3f s paused 0.3 s later", xodk_media_describe_sound_result(started), cFirst, cPaused);
    Report(started == XODK_MEDIA_SOUND_STARTED && cPaused - cFirst >= 0.2 && cPaused - cFirst <= 0.4, "C API", detail);
    video::Close(clip);
}

}  // namespace

int main()
{
    if (!xodk::graphics::video::SetMode(WIDTH, HEIGHT, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ))
        return 1;
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(gl::ContextAttributes{}, &result);
    if (context == nullptr || !gl::MakeCurrent(context)) {
        std::printf("video_frame_by_frame: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    std::printf("video_frame_by_frame: start\n");
    status::Start("video_frame_by_frame", GROUPS, status::Display::OVER_GPU);
    BeginGroup("texture of the picture's size");
    TestPictureSize(BARS_CLIP, GL_TEXTURE_2D, "640 x 480, linear 2D");
    TestPictureSize(SQUARE_CLIP, GL_TEXTURE_2D, "256 x 256, swizzled 2D");
    TestPictureSize(BARS_CLIP, GL_TEXTURE_RECTANGLE_ARB, "640 x 480, rectangle");
    BeginGroup("stretched picture");
    TestStretched(160, 120, 1, 1000, "stretched over 160 x 120");
    TestStretched(1280, 720, 4, 10000, "stretched over 1280 x 720, larger than the screen");
    BeginGroup("OpenGL state after it");
    TestStateAfter();
    BeginGroup("failures and the C API");
    TestFailures();
    BeginGroup("no sound");
    TestNoSound();
    BeginGroup("sound clock");
    TestSoundClock();
    Inform("GPU errors stop the console with a report, so a run that gets here had none");
    std::printf("video_frame_by_frame: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        status::DrawOverFrame();
        gl::SwapBuffers();
    }
}
