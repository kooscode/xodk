// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// audio_thread: a chord synthesized on SDL's audio thread from 80 sine partials, each evaluated with sinf
// and its phase wrapped with fmodf for every output sample. The callback needs more than a frame's worth of CPU,
// starving the main thread on a console and breaking up the sound.
// The on-screen meter shows the audio thread's frame-time equivalent over the frame budget.
// The profiler shows it as SDL's "audio: SDL mix" span on the audio thread, and CPU samples (--samples)
// attribute the time to Synthesize.
// Fix: "Wavetable", a single-cycle sine table read with a fixed-point phase accumulator.
// See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>
#include <xodk.hpp>
#include "../common/meter.hpp"

namespace {

namespace gl = xodk::graphics::gl;
namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
constexpr float FULL_TURN = 2.0f * std::numbers::pi_v<float>;

// Fix switch, read by the audio thread; off at start so the problem is present.
bool wavetable = false;
std::atomic<bool> audioWavetable{false};

// --- Synthesis

// PARTIALS sine partials: the notes of an A minor chord and their overtones, each with a slow amplitude envelope.
constexpr int PARTIALS = 80;
constexpr int SAMPLE_RATE = 48000;
constexpr float VOLUME = 0.05f;
// Wavetable: one sine cycle in TABLE_SIZE entries (a power of two). Phases are 32-bit fixed-point fractions of a cycle;
// the top bits index the table (TABLE_SHIFT = 32 - log2(TABLE_SIZE)).
constexpr int TABLE_SIZE = 4096;
constexpr int TABLE_SHIFT = 20;

struct Chord {
    std::array<float, PARTIALS> frequencies;
    std::array<float, PARTIALS> phases{};          // radians, for sinf
    std::array<uint32_t, PARTIALS> tablePhases{};  // fractions of a turn, for the table
    std::array<std::atomic<float>, PARTIALS> loudness{};  // each partial's swell, for the bars (read by the main thread)
    std::array<float, TABLE_SIZE> table;
    uint64_t sample = 0;
};

Chord chord;
std::atomic<float> audioFrameMilliseconds{0.0f};

void MakeChord()
{
    const float notes[4] = {110.0f, 130.81f, 164.81f, 220.0f};
    for (int partial = 0; partial < PARTIALS; partial++)
        chord.frequencies[static_cast<size_t>(partial)] = notes[partial % 4] * static_cast<float>(1 + partial / 4);
    for (int step = 0; step < TABLE_SIZE; step++)
        chord.table[static_cast<size_t>(step)] = std::sin(FULL_TURN * static_cast<float>(step) / TABLE_SIZE);
}

// A partial's envelope at a given sample; each partial has its own rate.
float Swell(int partial, uint64_t sample)
{
    float seconds = static_cast<float>(sample % (SAMPLE_RATE * 600)) / SAMPLE_RATE;
    return 0.5f + 0.5f * std::sin(seconds * (0.11f + 0.037f * static_cast<float>(partial)));
}

// Renders frames of the chord into samples (interleaved stereo float). Without the fix: sinf and fmodf per partial per
// sample; with it: a table lookup and an integer phase increment.
void Synthesize(float *samples, int frames)
{
    bool useTable = audioWavetable.load(std::memory_order_relaxed);
    std::array<float, PARTIALS> gains;
    for (int partial = 0; partial < PARTIALS; partial++) {
        gains[static_cast<size_t>(partial)] = Swell(partial, chord.sample) * VOLUME / static_cast<float>(1 + partial / 4);
        chord.loudness[static_cast<size_t>(partial)].store(gains[static_cast<size_t>(partial)] / VOLUME, std::memory_order_relaxed);
    }
    for (int frame = 0; frame < frames; frame++) {
        float value = 0.0f;
        for (size_t partial = 0; partial < PARTIALS; partial++) {
            if (useTable) {
                value += gains[partial] * chord.table[chord.tablePhases[partial] >> TABLE_SHIFT];
                chord.tablePhases[partial] += static_cast<uint32_t>(chord.frequencies[partial] / SAMPLE_RATE * 4294967296.0f);
            } else {
                value += gains[partial] * std::sin(chord.phases[partial]);
                chord.phases[partial] = std::fmod(chord.phases[partial] + FULL_TURN * chord.frequencies[partial] / SAMPLE_RATE, FULL_TURN);
            }
        }
        samples[frame * 2] = value;
        samples[frame * 2 + 1] = value;
    }
    chord.sample += static_cast<uint64_t>(frames);
}

// SDL audio stream callback, on SDL's audio thread: renders the requested amount of audio.
void SDLCALL FeedAudio(void *, SDL_AudioStream *stream, int additionalBytes, int)
{
    static const bool lowered = SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    static_cast<void>(lowered);
    constexpr int PIECE_FRAMES = 512;
    std::array<float, PIECE_FRAMES * 2> samples;
    int totalFrames = additionalBytes / static_cast<int>(2 * sizeof(float));
    int frames = totalFrames;
    auto started = std::chrono::steady_clock::now();
    while (frames > 0) {
        int count = std::min(frames, PIECE_FRAMES);
        Synthesize(samples.data(), count);
        SDL_PutAudioStreamData(stream, samples.data(), count * static_cast<int>(2 * sizeof(float)));
        frames -= count;
    }
    float elapsedMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
    float audioMilliseconds = totalFrames > 0 ? static_cast<float>(totalFrames) * 1000.0f / static_cast<float>(SAMPLE_RATE) : 0.0f;
    // The time the callback would take for one frame's worth of sound (the frame budget's).
    const float budget = xodk::profile::GetFrameBudget();
    audioFrameMilliseconds.store(audioMilliseconds > 0.0f ? elapsedMilliseconds * budget / audioMilliseconds : 0.0f,
                                 std::memory_order_relaxed);
}

// Per-partial amplitude bars, from the values the audio thread last published.
void DrawBars()
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, HEIGHT, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    constexpr float LEFT = 40.0f;
    constexpr float BAR_WIDTH = 4.0f;
    constexpr float GAP = 1.5f;
    constexpr float FOOT = 300.0f;
    glBegin(GL_QUADS);
    for (int partial = 0; partial < PARTIALS; partial++) {
        float x = LEFT + static_cast<float>(partial) * (BAR_WIDTH + GAP);
        float top = FOOT - 220.0f * chord.loudness[static_cast<size_t>(partial)].load(std::memory_order_relaxed);
        glColor3ub(static_cast<GLubyte>(60 + partial * 10), 140, static_cast<GLubyte>(220 - partial * 8));
        glVertex2f(x, top);
        glVertex2f(x + BAR_WIDTH, top);
        glVertex2f(x + BAR_WIDTH, FOOT);
        glVertex2f(x, FOOT);
    }
    glEnd();
}

// --- Overlay and fix panel

// Frame statistics overlay (top left), from the most recent frame statistics report.
void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    float audioMs = audioFrameMilliseconds.load(std::memory_order_relaxed);
    const float budget = xodk::profile::GetFrameBudget();
    const char *symptom = audioMs > budget ? "Audio callback over budget: sound breaks up" : nullptr;
    char text[80];
    std::snprintf(text, sizeof(text), "audio thread %.1f ms / %.1f ms", static_cast<double>(audioMs), static_cast<double>(budget));
    perf_meter::DrawFrameMeter(report, budget, "AUDIO THREAD", symptom, audioMs / budget, text, audioMs > budget);
}

// Maps an SDL gamepad button to the ui::PressForm button.
std::optional<Button> FormButton(int button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return Button::DPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return Button::DPAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return Button::DPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return Button::DPAD_RIGHT;
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return Button::A;
    default:
        return std::nullopt;
    }
}

// The fix panel (bottom right) with its button hints.
void DrawFixes(std::span<const ui::Field> fields, ui::FormState &form)
{
    constexpr float PANEL_WIDTH = 540.0f;
    constexpr float ROW_HEIGHT = 32.0f;
    ui::Rect screen = ui::GetScreenArea();
    float height = 96.0f + ROW_HEIGHT * static_cast<float>(fields.size());
    ui::Panel panel = ui::DrawPanel(ui::Rect{screen.w - PANEL_WIDTH - 16.0f, screen.h - height - 16.0f, PANEL_WIDTH, height}, 12.0f);
    ui::DrawPanelHeading(panel, "Fix");
    ui::DrawForm(ui::Rect{panel.x, panel.y, panel.width, ROW_HEIGHT * static_cast<float>(fields.size())}, fields, form, ROW_HEIGHT);
    ui::DrawHints(panel.x, panel.bottom - 20.0f, {{ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "choose"}, {ui::GamepadGlyph(Button::A), "change"}});
}

bool IsQuit(const SDL_Event &event)
{
    if (event.type == SDL_EVENT_QUIT)
        return true;
    return event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.button == SDL_GAMEPAD_BUTTON_BACK;
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
        std::printf("audio_thread: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow("Audio thread", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("audio_thread: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    MakeChord();
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, SAMPLE_RATE};
    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, FeedAudio, nullptr);
    if (stream == nullptr || !SDL_ResumeAudioStreamDevice(stream))
        std::printf("audio_thread: no sound: %s\n", SDL_GetError());
    glClearColor(0.10f, 0.11f, 0.15f, 1.0f);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "audio_thread"});
    const std::array<ui::Field, 1> fields = {ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Wavetable", .on = &wavetable}};
    ui::FormState form;
    std::printf("audio_thread: ready\n");

    bool running = true;
    while (running) {
        gl::BeginFrame(statistics);
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_ADDED)
                SDL_OpenGamepad(event.gdevice.which);
            if (IsQuit(event))
                running = false;
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                if (std::optional<Button> button = FormButton(event.gbutton.button)) {
                    if (ui::PressForm(fields, form, *button).result == ui::FormResult::CHANGED) {
                        audioWavetable.store(wavetable);
                        std::printf("audio_thread: wavetable %s\n", wavetable ? "on" : "off");
                    }
                }
            }
        }
        glClear(GL_COLOR_BUFFER_BIT);
        {
            XODK_PROFILE_SCOPE("bars");
            DrawBars();
        }
        ui::BeginFrame();
        DrawNumbers(font, gl::GetLastFrameReport(statistics));
        DrawFixes(fields, form);
        ui::EndFrame();
        static_cast<void>(gl::EndFrame(statistics));
        SDL_GL_SwapWindow(window);
    }
    SDL_DestroyAudioStream(stream);
    gl::DestroyFrameStatistics(statistics);
    gl::DestroyTextFont(font);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
