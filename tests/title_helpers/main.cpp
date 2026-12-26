// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The helpers every title otherwise writes by hand, on the console or in xemu:
//
// - Voice pools (<xodk/audio/voice_pool.hpp>): a sound on a free voice, a full pool failing or stopping its oldest
//   voice, a voice that played to its end taken again and replaying from the start, a format change, the gain, pan,
//   pitch and send parameters, StopPoolVoices; StopVoiceAndWait (how long a stop takes, the STOPPING state's length) and
//   RestartVoice. The C API's play call with default parameters.
// - Text (<xodk/graphics/gl/text.hpp>): the font made, a string's pixels read back (its colour, where it is, its shadow,
//   drawn over the whole window whatever the title's viewport), every GL state the title set back as it was, a draw of
//   the title's after it right, one draw a call, PrintString's floats, an outline in the same draw.
// - Frame statistics (<xodk/graphics/gl/frame_statistics.hpp>): reports every second for three seconds (frames, frame
//   and CPU time, draws a frame, memory), GPU time on a console (xemu writes no GPU times), the lines in a file on E:.
//   Passes (BeginPass, EndPass): named in order, measured in every measured frame beside a title's own GL_TIME_ELAPSED
//   query, adding up with the untimed rest to the frame's GPU time (on a console), on the report's line; a pass outside
//   a frame, one without a name and more than MAX_PASS_CALLS in a frame without an error.
//
// Each check prints "title_helpers: PASS|FAIL|SKIP <check> (<detail>)" and INFO lines the measurements (the stop's
// time); then "title_helpers: done, P passed, F failed, S skipped", and the status stays up over frames with text.

#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <numbers>
#include <string>
#include <thread>
#include <vector>
#include <xodk.h>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
namespace apu = xodk::audio::apu;
using namespace xodk::graphics;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

int passed = 0;
int failed = 0;
int skipped = 0;

void Report(bool ok, const char *check, const std::string &detail = "")
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "title_helpers: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail.c_str());
}

void Skip(const char *check, const char *why)
{
    skipped++;
    status::Report(status::Verdict::SKIP, "title_helpers: SKIP %s (%s)\n", check, why);
}

std::string Format(const char *format, ...) __attribute__((format(printf, 1, 2)));

std::string Format(const char *format, ...)
{
    char text[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    return text;
}

double MicrosecondsSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

// Waits until the voice is stopped, up to timeout; whether it was.
bool WaitForStopped(const apu::Voice &voice, std::chrono::milliseconds timeout)
{
    Clock::time_point start = Clock::now();
    while (apu::GetVoiceState(voice) != apu::VoiceState::STOPPED) {
        if (Clock::now() - start > timeout)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// --- Voice pools

constexpr uint32_t SAMPLE_RATE = 48000;
// Tones, kept in memory while voices play them: 0.2 s, 2 s, and 1 s of stereo at 22 050 Hz.
std::vector<int16_t> shortTone(SAMPLE_RATE / 5);
std::vector<int16_t> longTone(SAMPLE_RATE * 2);
std::vector<int16_t> stereoTone(22050 * 2);

const apu::Format MONO_FORMAT{SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D};

apu::Sound shortSound;
apu::Sound longSound;
apu::Sound stereoSound;

void MakeTones()
{
    auto fill = [](std::vector<int16_t> &samples, float frequency, float rate) {
        for (size_t index = 0; index < samples.size(); index++) {
            float phase = 2.0f * std::numbers::pi_v<float> * frequency * static_cast<float>(index) / rate;
            samples[index] = static_cast<int16_t>(3000.0f * std::sin(phase));
        }
    };
    fill(shortTone, 880.0f, SAMPLE_RATE);
    fill(longTone, 330.0f, SAMPLE_RATE);
    fill(stereoTone, 440.0f, 22050.0f * 2.0f);
    shortSound = apu::Sound{{shortTone.data(), static_cast<uint32_t>(shortTone.size() * sizeof(int16_t))}, MONO_FORMAT};
    longSound = apu::Sound{{longTone.data(), static_cast<uint32_t>(longTone.size() * sizeof(int16_t))}, MONO_FORMAT};
    stereoSound = apu::Sound{{stereoTone.data(), static_cast<uint32_t>(stereoTone.size() * sizeof(int16_t))},
                             {22050, 2, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}};
}

void CheckPoolFailing()
{
    status::Begin("voice pool: a pool that fails when full");
    apu::Result result = apu::Result::SUCCESS;
    Report(apu::CreateVoicePool(0, apu::WhenPoolFull::FAIL, &result) == nullptr && result == apu::Result::INVALID_PARAMETER, "a pool of 0 voices is refused",
           apu::DescribeResult(result));
    apu::VoicePool *pool = apu::CreateVoicePool(4, apu::WhenPoolFull::FAIL, &result);
    Report(pool != nullptr && apu::GetPoolVoiceCount(pool) == 4, "a pool of 4 voices", apu::DescribeResult(result));
    if (pool == nullptr)
        return;
    uint32_t number = 99;
    result = apu::PlaySound(pool, shortSound, {}, &number);
    apu::Voice *first = apu::GetPoolVoice(pool, number);
    Report(result == apu::Result::SUCCESS && number == 0 && first != nullptr && apu::GetVoiceState(*first) == apu::VoiceState::PLAYING,
           "a sound plays on the first voice", Format("%s, voice %u", apu::DescribeResult(result), number));
    apu::Sound threeD = shortSound;
    threeD.format.type = apu::VoiceType::STATIC_3D;
    result = apu::PlaySound(pool, threeD, {}, &number);
    Report(result == apu::Result::INVALID_PARAMETER && number == apu::NO_POOL_VOICE, "a 3D format is refused", apu::DescribeResult(result));
    result = apu::PlaySound(pool, shortSound, {.pitch = 0.0f}, &number);
    Report(result == apu::Result::INVALID_PARAMETER, "a pitch of 0 is refused", apu::DescribeResult(result));
    for (int sound = 0; sound < 3; sound++)
        static_cast<void>(apu::PlaySound(pool, longSound));
    Report(apu::CountBusyPoolVoices(pool) == 4, "four sounds keep four voices busy", Format("%u busy", apu::CountBusyPoolVoices(pool)));
    result = apu::PlaySound(pool, shortSound, {}, &number);
    Report(result == apu::Result::OUT_OF_VOICES && number == apu::NO_POOL_VOICE, "a fifth sound: OUT_OF_VOICES", apu::DescribeResult(result));

    // The short sound plays to its end (0.2 s): its voice stops by itself, and plays the sound again from the start.
    Clock::time_point start = Clock::now();
    bool ended = first != nullptr && WaitForStopped(*first, std::chrono::milliseconds(1000));
    Report(ended, "a sound played to its end stops its voice", Format("%.0f ms after it started", MicrosecondsSince(start) / 1000.0));
    result = apu::PlaySound(pool, shortSound, {}, &number);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    uint32_t offset = first != nullptr ? apu::GetPlaybackOffset(*first) : 0;
    Report(result == apu::Result::SUCCESS && number == 0 && offset > 0 && offset < shortSound.buffer.bytes / 2,
           "the stopped voice replays its sound from the start",
           Format("voice %u, offset %u of %u bytes after 30 ms", number, offset, shortSound.buffer.bytes));

    apu::StopPoolVoices(pool);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    Report(apu::CountBusyPoolVoices(pool) == 0, "StopPoolVoices stops every voice", Format("%u busy after 20 ms", apu::CountBusyPoolVoices(pool)));
    apu::DestroyVoicePool(pool);
}

void CheckPoolStealing()
{
    status::Begin("voice pool: stopping the oldest voice");
    apu::VoicePool *pool = apu::CreateVoicePool(2, apu::WhenPoolFull::STOP_OLDEST);
    Report(pool != nullptr && apu::GetPoolVoiceCount(pool) == 2 + apu::POOL_SPARE_VOICES, "a pool of 2 voices that stops its oldest, with spares",
           Format("%u voices", apu::GetPoolVoiceCount(pool)));
    if (pool == nullptr)
        return;
    uint32_t first = 0;
    uint32_t second = 0;
    uint32_t third = 0;
    static_cast<void>(apu::PlaySound(pool, longSound, {}, &first));
    static_cast<void>(apu::PlaySound(pool, longSound, {}, &second));
    Clock::time_point start = Clock::now();
    apu::Result result = apu::PlaySound(pool, shortSound, {}, &third);
    double microseconds = MicrosecondsSince(start);
    // The full pool stops the sound started first and plays the third on a spare, without waiting for the stop.
    Report(result == apu::Result::SUCCESS && first == 0 && second == 1 && third == 2, "a third sound plays on a spare voice, the first one stopped",
           Format("%s, voices %u %u %u, PlaySound took %.0f us", apu::DescribeResult(result), first, second, third, microseconds));
    result = apu::PlaySound(pool, shortSound, {}, &third);
    // The fourth goes to any stopped voice: the next spare, or voice 0 once its stop has finished.
    Report(result == apu::Result::SUCCESS && third != 1 && third != 2, "a fourth plays on a stopped voice, the second one stopped",
           Format("voice %u", third));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    Report(apu::CountBusyPoolVoices(pool) == 2, "the full pool plays at most its 2 sounds", Format("%u busy after 20 ms", apu::CountBusyPoolVoices(pool)));

    // The parameters, read back from the voice.
    apu::PlayParameters parameters{.gain = 0.5f, .pitch = 1.25f, .pan = 0.5f, .reverbSend = 0.25f, .looping = true};
    result = apu::PlaySound(pool, stereoSound, parameters, &third);
    apu::Voice *voice = apu::GetPoolVoice(pool, third);
    bool applied = voice != nullptr && voice->masterGain == 0.5f && voice->pitch == 1.25f && voice->channelGains[0] == 0.5f && voice->channelGains[1] == 1.0f
                   && voice->reverbSendGain == 0.25f && voice->looping && voice->format.channels == 2 && voice->format.sampleRate == 22050;
    std::string detail = "no voice";
    if (voice != nullptr) {
        detail = Format("gain %.2f, pitch %.2f, left %.2f right %.2f, send %.2f, %u channels at %u Hz", static_cast<double>(voice->masterGain),
                        static_cast<double>(voice->pitch), static_cast<double>(voice->channelGains[0]), static_cast<double>(voice->channelGains[1]),
                        static_cast<double>(voice->reverbSendGain), voice->format.channels, voice->format.sampleRate);
    }
    Report(result == apu::Result::SUCCESS && applied, "gain, pitch, pan, reverb send, looping and the stereo format reach the voice", detail);
    result = apu::PlaySound(pool, shortSound, {}, &third);
    voice = apu::GetPoolVoice(pool, third);
    applied = voice != nullptr && voice->masterGain == 1.0f && voice->channelGains[0] == 1.0f && voice->reverbSendGain == 0.0f && !voice->looping
              && voice->format.channels == 1;
    Report(result == apu::Result::SUCCESS && applied, "the next sound on a voice gets its own parameters and format", apu::DescribeResult(result));

    // The C API, with the default parameters.
    xodk_audio_voice_pool *cPool = reinterpret_cast<xodk_audio_voice_pool *>(pool);
    uint32_t number = 0;
    xodk_audio_result cResult = xodk_audio_play_sound(cPool, reinterpret_cast<const xodk_audio_sound *>(&shortSound), nullptr, &number);
    Report(cResult == XODK_AUDIO_SUCCESS && number < xodk_audio_get_pool_voice_count(cPool), "xodk_audio_play_sound with default parameters",
           xodk_audio_describe_result(cResult));
    apu::DestroyVoicePool(pool);
}

void CheckStopAndRestart()
{
    status::Begin("voices: StopVoiceAndWait and RestartVoice");
    apu::Voice voice;
    if (apu::CreateVoice(voice, MONO_FORMAT) != apu::Result::SUCCESS) {
        Report(false, "a voice for the stop checks", "CreateVoice failed");
        return;
    }
    // How long STOPPING lasts: from StopVoice to STOPPED, 20 times.
    double longest = 0.0;
    double total = 0.0;
    int stops = 0;
    bool allStopped = true;
    for (int round = 0; round < 20; round++) {
        static_cast<void>(apu::SubmitBuffer(voice, longSound.buffer));
        static_cast<void>(apu::SetLooping(voice, true));
        static_cast<void>(apu::StartVoice(voice));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        Clock::time_point start = Clock::now();
        apu::Result result = apu::StopVoiceAndWait(voice);
        double microseconds = MicrosecondsSince(start);
        allStopped = allStopped && result == apu::Result::SUCCESS && apu::GetVoiceState(voice) == apu::VoiceState::STOPPED;
        longest = std::max(longest, microseconds);
        total += microseconds;
        stops++;
    }
    status::Report(status::Verdict::INFO, "title_helpers: INFO StopVoiceAndWait: %.0f us on average, %.0f us at most, over %d stops\n", total / stops, longest,
                   stops);
    Report(allStopped && longest < apu::STOP_WAIT_MICROSECONDS, "StopVoiceAndWait stops a playing voice within its wait",
           Format("%.0f us on average, %.0f at most", total / stops, longest));

    static_cast<void>(apu::SubmitBuffer(voice, longSound.buffer));
    static_cast<void>(apu::SetLooping(voice, true));
    static_cast<void>(apu::StartVoice(voice));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    uint32_t before = apu::GetPlaybackOffset(voice);
    apu::Result result = apu::RestartVoice(voice);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    uint32_t after = apu::GetPlaybackOffset(voice);
    Report(result == apu::Result::SUCCESS && apu::GetVoiceState(voice) == apu::VoiceState::PLAYING && after < before && voice.looping,
           "RestartVoice plays a looping voice again from the start", Format("%s, offset %u, then %u 20 ms after", apu::DescribeResult(result), before, after));
    static_cast<void>(apu::StopVoiceAndWait(voice));
    result = apu::RestartVoice(voice);
    Report(result == apu::Result::SUCCESS && apu::GetVoiceState(voice) == apu::VoiceState::PLAYING, "RestartVoice starts a stopped voice",
           apu::DescribeResult(result));
    apu::DestroyVoice(voice);
}

void CheckAudio()
{
    if (apu::Initialize() != apu::Result::SUCCESS) {
        Report(false, "the APU starts");
        return;
    }
    MakeTones();
    CheckPoolFailing();
    CheckPoolStealing();
    CheckStopAndRestart();
    apu::Shutdown();
}

// --- Text

// Counts the pixels of a colour (and those that are not black) in a rectangle of the back buffer, GL's window
// coordinates (rows bottom up).
struct PixelCount {
    int matching = 0;
    int lit = 0;
};

PixelCount CountPixels(int x, int y, int width, int height, const uint8_t (&color)[3])
{
    std::vector<uint8_t> pixels(static_cast<size_t>(width * height * 4));
    glReadPixels(x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    PixelCount count;
    for (size_t pixel = 0; pixel < pixels.size(); pixel += 4) {
        bool black = pixels[pixel] == 0 && pixels[pixel + 1] == 0 && pixels[pixel + 2] == 0;
        if (!black)
            count.lit++;
        if (pixels[pixel] == color[0] && pixels[pixel + 1] == color[1] && pixels[pixel + 2] == color[2])
            count.matching++;
    }
    return count;
}

GLuint titleTexture = 0;
const GLfloat titleNormals[3] = {0.0f, 1.0f, 0.0f};
const GLfloat titleVertices[3] = {0.0f, 0.0f, 0.0f};

// A title's state with much of it away from GL's initial state.
void SetTitleState()
{
    glViewport(0, 0, 50, 50);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 60, 60);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_LIGHTING);
    glEnable(GL_CULL_FACE);
    glEnable(GL_FOG);
    glBlendFunc(GL_ONE, GL_ZERO);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, titleTexture);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glActiveTexture(GL_TEXTURE1);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-3.0, 3.0, -2.0, 2.0, -1.0, 1.0);
    glColor4f(0.25f, 0.5f, 0.75f, 1.0f);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, titleVertices);
    glNormalPointer(GL_FLOAT, 0, titleNormals);
}

// Whether the title's state is as SetTitleState left it; the differences in *detail.
bool TitleStateKept(std::string *detail)
{
    std::string differences;
    auto expect = [&differences](bool same, const char *what) {
        if (!same)
            differences += std::string(differences.empty() ? "" : ", ") + what;
    };
    GLint values[4] = {};
    glGetIntegerv(GL_VIEWPORT, values);
    expect(values[0] == 0 && values[2] == 50 && values[3] == 50, "viewport");
    glGetIntegerv(GL_SCISSOR_BOX, values);
    expect(values[2] == 60 && values[3] == 60, "scissor box");
    expect(glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_DEPTH_TEST) && glIsEnabled(GL_LIGHTING) && glIsEnabled(GL_CULL_FACE) && glIsEnabled(GL_FOG),
           "enables");
    expect(!glIsEnabled(GL_BLEND), "blend");
    GLboolean depthMask = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    expect(depthMask == GL_FALSE, "depth mask");
    GLint value = 0;
    glGetIntegerv(GL_BLEND_SRC, &value);
    expect(value == GL_ONE, "blend source");
    glGetIntegerv(GL_BLEND_DST, &value);
    expect(value == GL_ZERO, "blend destination");
    glGetIntegerv(GL_ACTIVE_TEXTURE, &value);
    expect(value == GL_TEXTURE1, "active texture unit");
    glGetIntegerv(GL_MATRIX_MODE, &value);
    expect(value == GL_PROJECTION, "matrix mode");
    GLfloat matrix[16] = {};
    glGetFloatv(GL_PROJECTION_MATRIX, matrix);
    expect(std::fabs(matrix[0] - 1.0f / 3.0f) < 1e-5f && std::fabs(matrix[5] - 0.5f) < 1e-5f, "projection");
    GLfloat color[4] = {};
    glGetFloatv(GL_CURRENT_COLOR, color);
    expect(color[0] == 0.25f && color[1] == 0.5f && color[2] == 0.75f, "current colour");
    expect(glIsEnabled(GL_VERTEX_ARRAY) && glIsEnabled(GL_NORMAL_ARRAY) && !glIsEnabled(GL_COLOR_ARRAY) && !glIsEnabled(GL_TEXTURE_COORD_ARRAY), "arrays");
    void *pointer = nullptr;
    glGetPointerv(GL_VERTEX_ARRAY_POINTER, &pointer);
    expect(pointer == titleVertices, "vertex array pointer");
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
    expect(value == static_cast<GLint>(titleTexture), "unit 0's texture");
    expect(glIsEnabled(GL_TEXTURE_2D), "unit 0's GL_TEXTURE_2D");
    glGetTexEnviv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, &value);
    expect(value == GL_REPLACE, "unit 0's environment");
    glActiveTexture(GL_TEXTURE1);
    *detail = differences.empty() ? "all as set" : "changed: " + differences;
    return differences.empty();
}

// Back to GL's initial state for the next check, and a black frame.
void ResetState()
{
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    glDisable(GL_FOG);
    glDepthMask(GL_TRUE);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void CheckText(gl::TextFont *font)
{
    status::Begin("text");
    Report(font != nullptr, "CreateTextFont makes the font", "128 x 64 alpha texture");
    if (font == nullptr)
        return;
    const uint32_t texel = 0xFF808080;
    glGenTextures(1, &titleTexture);
    glBindTexture(GL_TEXTURE_2D, titleTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_BGRA, GL_UNSIGNED_BYTE, &texel);
    ResetState();
    while (glGetError() != GL_NO_ERROR) {
        // Clears errors from before the checks.
    }

    // "XODK" at (100, 100), scale 4: 128 x 32 pixels, rows 348 to 379 in GL's window coordinates; its shadow 4 pixels
    // right and down. The title's viewport (50 x 50 at the bottom left) and scissor do not clip it.
    SetTitleState();
    uint64_t drawsBefore = gl::GetDrawCount();
    gl::DrawString(font, 100.0f, 100.0f, "XODK", {.scale = 4.0f, .color = 0xFF00FF00, .shadowColor = 0xFFFF0000});
    uint64_t draws = gl::GetDrawCount() - drawsBefore;
    std::string detail;
    bool kept = TitleStateKept(&detail);
    GLenum error = glGetError();
    Report(kept, "the title's GL state is as it was after DrawString", detail);
    Report(error == GL_NO_ERROR, "DrawString leaves no GL error", Format("0x%04X", error));
    Report(draws == 1, "one draw for the string and its shadow", Format("%llu draws", static_cast<unsigned long long>(draws)));

    const uint8_t green[3] = {0, 255, 0};
    const uint8_t red[3] = {255, 0, 0};
    PixelCount text = CountPixels(100, HEIGHT - 132, 128, 32, green);
    PixelCount shadow = CountPixels(100, HEIGHT - 136, 136, 36, red);
    PixelCount outside = CountPixels(240, HEIGHT - 140, 200, 50, green);
    Report(text.matching > 400 && text.matching == text.lit - CountPixels(100, HEIGHT - 132, 128, 32, red).matching,
           "the text's pixels are its colour, over the whole window", Format("%d green, %d lit", text.matching, text.lit));
    Report(shadow.matching > 50, "the shadow's pixels are its colour", Format("%d red", shadow.matching));
    Report(outside.lit == 0, "nothing is drawn past the text", Format("%d lit", outside.lit));

    // The title's next draw goes on in its own state: a blue quad, untextured, at the bottom left.
    ResetState();
    gl::DrawString(font, 300.0f, 300.0f, "state", {});
    glColor3f(0.0f, 0.0f, 1.0f);
    glBegin(GL_QUADS);
    glVertex2f(10.0f, 10.0f);
    glVertex2f(40.0f, 10.0f);
    glVertex2f(40.0f, 40.0f);
    glVertex2f(10.0f, 40.0f);
    glEnd();
    const uint8_t blue[3] = {0, 0, 255};
    PixelCount quad = CountPixels(10, 10, 30, 30, blue);
    Report(quad.matching == 900, "the title's draw after the text is right", Format("%d of 900 blue", quad.matching));

    // PrintString formats floats; MeasureString says how wide the text is.
    ResetState();
    gl::PrintString(font, 20.0f, 200.0f, {.scale = 1.0f}, "%.2f fps", 59.94);
    gl::TextSize size = gl::MeasureString("59.94 fps", 1.0f);
    const uint8_t white[3] = {255, 255, 255};
    PixelCount printed = CountPixels(20, HEIGHT - 208, static_cast<int>(size.width), 8, white);
    PixelCount past = CountPixels(20 + static_cast<int>(size.width), HEIGHT - 208, 40, 8, white);
    Report(printed.matching > 40 && past.lit == 0 && size.width == 72.0f, "PrintString draws \"59.94 fps\" in the width MeasureString gives",
           Format("%d white pixels in %.0f x %.0f, %d past it", printed.matching, static_cast<double>(size.width), static_cast<double>(size.height), past.lit));

    // An outline: "XODK" at (100, 100), scale 4, green with a blue outline 4 pixels wide around it, in one draw. 'X'
    // starts in its glyph's first column, so the outline shows left of x = 100.
    ResetState();
    drawsBefore = gl::GetDrawCount();
    gl::DrawString(font, 100.0f, 100.0f, "XODK", {.scale = 4.0f, .color = 0xFF00FF00, .outlineColor = 0xFF0000FF});
    draws = gl::GetDrawCount() - drawsBefore;
    Report(draws == 1, "one draw for the string and its outline", Format("%llu draws", static_cast<unsigned long long>(draws)));
    PixelCount outlined = CountPixels(96, HEIGHT - 136, 136, 40, green);
    PixelCount outline = CountPixels(96, HEIGHT - 136, 136, 40, blue);
    PixelCount left = CountPixels(96, HEIGHT - 132, 4, 32, blue);
    PixelCount beyond = CountPixels(240, HEIGHT - 140, 200, 50, blue);
    Report(outlined.matching > 400 && outline.matching > 200 && left.matching > 20 && beyond.lit == 0,
           "the outline goes round the text in its colour, the text over it",
           Format("%d green, %d blue, %d blue left of the text, %d lit past it", outlined.matching, outline.matching, left.matching, beyond.lit));
    gl::SwapBuffers();
}

// --- Frame statistics

constexpr const char *LOG_FOLDER = "E:\\XODK\\title_helpers";
constexpr const char *LOG_PATH = "E:\\XODK\\title_helpers\\frames.txt";

// Whether the GPU writes real time stamps: xemu writes a fixed one, so its timer queries give 0.
bool GpuTimesWritten()
{
    GLuint query = 0;
    glGenQueries(1, &query);
    glBeginQuery(GL_TIME_ELAPSED, query);
    glClear(GL_COLOR_BUFFER_BIT);
    glEndQuery(GL_TIME_ELAPSED);
    GLuint64 nanoseconds = 0;
    glGetQueryObjectui64v(query, GL_QUERY_RESULT, &nanoseconds);
    glDeleteQueries(1, &query);
    return nanoseconds != 0;
}

// Three quads a frame (three draws) and a line of text (one).
void DrawFrame(gl::TextFont *font, int frame)
{
    glClear(GL_COLOR_BUFFER_BIT);
    for (int quad = 0; quad < 3; quad++) {
        auto left = static_cast<float>(40 + quad * 120 + frame % 60);
        glColor3f(0.2f * static_cast<float>(quad + 1), 0.3f, 0.6f);
        glBegin(GL_QUADS);
        glVertex2f(left, 40.0f);
        glVertex2f(left + 100.0f, 40.0f);
        glVertex2f(left + 100.0f, 140.0f);
        glVertex2f(left, 140.0f);
        glEnd();
    }
    gl::PrintString(font, 40.0f, 40.0f, {}, "frame %d", frame);
}

void CheckFrameStatistics(gl::TextFont *font)
{
    status::Begin("frame statistics");
    ResetState();
    bool gpuTimes = GpuTimesWritten();
    bool mounted = xodk::console::storage::MountDrive('E', "\\Device\\Harddisk0\\Partition1\\");
    std::error_code ignored;
    std::filesystem::create_directories(LOG_FOLDER, ignored);
    std::FILE *log = mounted ? std::fopen(LOG_PATH, "w") : nullptr;
    Report(log != nullptr, "a log file on E:", LOG_PATH);

    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .file = log, .name = "title_helpers"});
    Report(statistics != nullptr, "CreateFrameStatistics", "reports every second");
    if (statistics == nullptr)
        return;
    int reports = 0;
    int frame = 0;
    Clock::time_point start = Clock::now();
    while (Clock::now() - start < std::chrono::milliseconds(3300)) {
        gl::BeginFrame(statistics);
        DrawFrame(font, frame++);
        if (gl::EndFrame(statistics))
            reports++;
        gl::SwapBuffers();
    }
    gl::FrameReport report = gl::GetLastFrameReport(statistics);
    Report(reports == 3, "a report every second", Format("%d reports in 3.3 s", reports));
    Report(report.frames > 10 && report.seconds >= 1.0f && report.seconds < 1.5f && report.framesPerSecond > 10.0f,
           "the report counts the frames of its second", Format("%u frames in %.3f s, %.1f fps", report.frames, static_cast<double>(report.seconds),
                                                                 static_cast<double>(report.framesPerSecond)));
    float expectedFrame = 1000.0f / report.framesPerSecond;
    bool frameMatches = std::fabs(report.averageFrameMilliseconds - expectedFrame) < expectedFrame * 0.1f;
    Report(frameMatches && report.longestFrameMilliseconds >= report.averageFrameMilliseconds, "the frame time matches the frame rate",
           Format("%.2f ms, longest %.2f", static_cast<double>(report.averageFrameMilliseconds), static_cast<double>(report.longestFrameMilliseconds)));
    Report(report.averageCpuMilliseconds > 0.0f && report.averageCpuMilliseconds <= report.averageFrameMilliseconds,
           "the CPU time is part of the frame", Format("%.2f ms", static_cast<double>(report.averageCpuMilliseconds)));
    Report(report.drawsPerFrame == 4.0f, "four draws a frame (three quads, one string)", Format("%.2f", static_cast<double>(report.drawsPerFrame)));
    Report(report.freeMemoryBytes > 1024 * 1024 && report.gpuHeapReservedBytes >= report.gpuHeapUsedBytes && report.gpuHeapUsedBytes > 0,
           "free memory and the GPU heap", Format("%u free, heap %u of %u", report.freeMemoryBytes, report.gpuHeapUsedBytes, report.gpuHeapReservedBytes));
    if (gpuTimes) {
        bool measured = report.gpuFrames > report.frames / 2 && report.averageGpuMilliseconds > 0.0f;
        Report(measured && report.averageGpuMilliseconds < report.averageFrameMilliseconds, "GPU time from the timer queries",
               Format("%u frames, %.3f ms, longest %.3f", report.gpuFrames, static_cast<double>(report.averageGpuMilliseconds),
                      static_cast<double>(report.longestGpuMilliseconds)));
    } else {
        Report(report.gpuFrames == 0, "no GPU time where the GPU writes none", Format("%u frames", report.gpuFrames));
        Skip("GPU time from the timer queries", "xemu writes no GPU times");
    }
    char line[512];
    gl::FormatFrameReport(report, "title_helpers", line, sizeof(line));
    status::Report(status::Verdict::INFO, "title_helpers: INFO last report: %s\n", line);

    gl::DestroyFrameStatistics(statistics);

    if (log == nullptr)
        return;
    std::fclose(log);
    std::FILE *written = std::fopen(LOG_PATH, "r");
    int lines = 0;
    bool named = true;
    char text[512];
    while (written != nullptr && std::fgets(text, sizeof(text), written) != nullptr) {
        lines++;
        named = named && std::strncmp(text, "title_helpers: ", 15) == 0 && std::strstr(text, " fps, frame ") != nullptr;
    }
    if (written != nullptr)
        std::fclose(written);
    Report(lines == 3 && named, "the file holds each report's line", Format("%d lines", lines));
}

// A frame in two passes, "quads" and "text", the whole frame inside the title's own GL_TIME_ELAPSED query (the
// statistics' time stamps run beside it); the query's result is waited for, as a title would not. True when the
// frame made a report.
bool DrawPassFrame(gl::FrameStatistics *statistics, gl::TextFont *font, int frame, GLuint titleQuery, uint64_t *titleNanoseconds)
{
    glBeginQuery(GL_TIME_ELAPSED, titleQuery);
    gl::BeginFrame(statistics);
    gl::BeginPass(statistics, "quads");
    glClear(GL_COLOR_BUFFER_BIT);
    for (int quad = 0; quad < 3; quad++) {
        auto left = static_cast<float>(40 + quad * 120 + frame % 60);
        glColor3f(0.2f * static_cast<float>(quad + 1), 0.3f, 0.6f);
        glBegin(GL_QUADS);
        glVertex2f(left, 40.0f);
        glVertex2f(left + 100.0f, 40.0f);
        glVertex2f(left + 100.0f, 340.0f);
        glVertex2f(left, 340.0f);
        glEnd();
    }
    gl::BeginPass(statistics, "text");
    gl::PrintString(font, 40.0f, 40.0f, {.scale = 3.0f, .outlineColor = 0xFF000000}, "frame %d", frame);
    gl::EndPass(statistics);
    bool reported = gl::EndFrame(statistics);
    glEndQuery(GL_TIME_ELAPSED);
    GLuint64 nanoseconds = 0;
    glGetQueryObjectui64v(titleQuery, GL_QUERY_RESULT, &nanoseconds);
    *titleNanoseconds = nanoseconds;
    return reported;
}

void CheckFramePasses(gl::TextFont *font)
{
    status::Begin("frame statistics: passes");
    ResetState();
    bool gpuTimes = GpuTimesWritten();
    while (glGetError() != GL_NO_ERROR) {
        // Clears errors from before the checks.
    }
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "title_helpers passes"});
    if (statistics == nullptr) {
        Report(false, "CreateFrameStatistics for the passes", "no memory");
        return;
    }
    // Outside a frame a pass measures nothing and names nothing.
    gl::BeginPass(statistics, "outside");
    gl::EndPass(statistics);
    GLuint titleQuery = 0;
    glGenQueries(1, &titleQuery);
    uint64_t titleNanoseconds = 0;
    int reports = 0;
    int frame = 0;
    Clock::time_point start = Clock::now();
    while (reports < 2 && Clock::now() - start < std::chrono::seconds(5)) {
        if (DrawPassFrame(statistics, font, frame++, titleQuery, &titleNanoseconds))
            reports++;
        gl::SwapBuffers();
    }
    GLenum error = glGetError();
    Report(error == GL_NO_ERROR, "passes inside the title's own timer query: no GL error", Format("0x%04X", error));
    gl::FrameReport report = gl::GetLastFrameReport(statistics);
    bool named = report.passCount == 2 && std::strcmp(report.passes[0].name, "quads") == 0 && std::strcmp(report.passes[1].name, "text") == 0;
    Report(named, "the report names the passes in order, not the one outside a frame", Format("%u passes", report.passCount));
    char line[512];
    gl::FormatFrameReport(report, "title_helpers passes", line, sizeof(line));
    status::Report(status::Verdict::INFO, "title_helpers: INFO passes: %s\n", line);
    if (gpuTimes) {
        float sum = report.passes[0].averageMilliseconds + report.passes[1].averageMilliseconds + report.averageUntimedGpuMilliseconds;
        bool measured = report.gpuFrames > report.frames / 2 && report.passes[0].frames == report.gpuFrames && report.passes[1].frames == report.gpuFrames;
        Report(measured, "each pass measured in each measured frame, beside the title's own query",
               Format("%u frames, %u measured, quads %u, text %u", report.frames, report.gpuFrames, report.passes[0].frames, report.passes[1].frames));
        Report(report.passes[0].averageMilliseconds > 0.0f && report.passes[1].averageMilliseconds > 0.0f &&
                   std::fabs(sum - report.averageGpuMilliseconds) < 0.01f,
               "the passes and the untimed rest add up to the frame's GPU time",
               Format("quads %.3f + text %.3f + untimed %.3f = %.3f of %.3f ms", static_cast<double>(report.passes[0].averageMilliseconds),
                      static_cast<double>(report.passes[1].averageMilliseconds), static_cast<double>(report.averageUntimedGpuMilliseconds),
                      static_cast<double>(sum), static_cast<double>(report.averageGpuMilliseconds)));
        Report(std::strstr(line, "; quads ") != nullptr && std::strstr(line, ", untimed ") != nullptr, "the line gives each pass's time", line);
        Report(titleNanoseconds > 0, "the title's own query still measures", Format("%llu ns", static_cast<unsigned long long>(titleNanoseconds)));
    } else {
        Report(report.passes[0].frames == 0 && std::strstr(line, ", gpu -, ") != nullptr, "no pass times where the GPU writes none", line);
        Skip("pass times from the time stamps", "xemu writes no GPU times");
    }

    // Eight names in nine calls (one name twice): the repeated name takes one entry, and every name is timed, the last one too.
    if (gpuTimes) {
        gl::FrameStatistics *names = gl::CreateFrameStatistics({.reportSeconds = 0.5f, .printToDebugOutput = false, .name = "title_helpers names"});
        static constexpr int NAME_COUNT = 8;
        static constexpr const char *NAMES[NAME_COUNT] = {"one", "two", "three", "four", "five", "six", "seven", "eight"};
        Clock::time_point began = Clock::now();
        while (gl::GetLastFrameReport(names).frames == 0 && Clock::now() - began < std::chrono::seconds(3)) {
            gl::BeginFrame(names);
            for (int pass = 0; pass < NAME_COUNT; pass++) {
                gl::BeginPass(names, NAMES[pass]);
                glClear(GL_COLOR_BUFFER_BIT);
                if (pass == 1) {
                    gl::BeginPass(names, NAMES[0]);
                    glClear(GL_COLOR_BUFFER_BIT);
                }
            }
            static_cast<void>(gl::EndFrame(names));
            gl::SwapBuffers();
        }
        gl::FrameReport named8 = gl::GetLastFrameReport(names);
        bool last = named8.passCount == static_cast<uint32_t>(NAME_COUNT) && named8.passes[NAME_COUNT - 1].frames > 0;
        Report(last, "a name used twice takes one pass entry: the eighth name is timed",
               Format("%u names, the last measured in %u frames", named8.passCount, named8.passes[NAME_COUNT - 1].frames));
        gl::DestroyFrameStatistics(names);
    }

    // More BeginPass calls in a frame than MAX_PASS_CALLS, and a pass without a name: the rest is untimed, nothing breaks.
    gl::BeginFrame(statistics);
    for (int pass = 0; pass < gl::MAX_PASS_CALLS + 3; pass++) {
        gl::BeginPass(statistics, "many");
        glClear(GL_COLOR_BUFFER_BIT);
    }
    gl::BeginPass(statistics, nullptr);
    gl::EndPass(statistics);
    gl::EndPass(statistics);
    static_cast<void>(gl::EndFrame(statistics));
    gl::SwapBuffers();
    error = glGetError();
    Report(error == GL_NO_ERROR, "more BeginPass calls than MAX_PASS_CALLS in a frame: no GL error", Format("0x%04X", error));
    glDeleteQueries(1, &titleQuery);
    gl::DestroyFrameStatistics(statistics);
}

}  // namespace

int main()
{
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(gl::ContextAttributes{}, &result);
    if (context == nullptr || !gl::MakeCurrent(context)) {
        std::printf("title_helpers: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    std::printf("title_helpers: start\n");
    status::Start("title_helpers", 7, status::Display::OVER_GPU);

    CheckAudio();
    gl::TextFont *font = gl::CreateTextFont();
    CheckText(font);
    CheckFrameStatistics(font);
    CheckFramePasses(font);
    std::printf("title_helpers: done, %d passed, %d failed, %d skipped\n", passed, failed, skipped);
    status::Finish();

    ResetState();
    glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 10.0f, .name = "title_helpers"});
    for (int frame = 0;; frame++) {
        gl::BeginFrame(statistics);
        glClear(GL_COLOR_BUFFER_BIT);
        gl::FrameReport report = gl::GetLastFrameReport(statistics);
        gl::PrintString(font, 40.0f, 300.0f, {.scale = 2.0f, .color = 0xFFFFE080, .shadowColor = 0xC0000000}, "frame %d\n%.1f fps, cpu %.2f ms", frame,
                        static_cast<double>(report.framesPerSecond), static_cast<double>(report.averageCpuMilliseconds));
        gl::EndFrame(statistics);
        status::DrawOverFrame();
        gl::SwapBuffers();
    }
}
