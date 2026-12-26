// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Where a title's memory goes: the free memory (xodk::runtime::memory) before and after each thing a title commonly
// starts, in the order a title starts them: a std::thread, SDL's video, SDL's renderer, an OpenGL window, SDL's audio.
// It prints each step's cost and the image's sections, the figures sdk/PERFORMANCE.md quotes, and checks that a thread
// made without a size costs its XODK_THREAD_STACK_SIZE stack (128 KB here) and not the 1 MB of a PE default.

#include "test_status.hpp"

#include <SDL3/SDL.h>
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>
#include <xodk.hpp>

namespace status = tests::status;
using xodk::runtime::memory::GetAvailableMemoryBytes;

namespace {

// The stack this test's threads get (the SDK's default XODK_THREAD_STACK_SIZE) and what a thread may cost beyond it
// (its kernel object, its thread-local block, the heap's own growth).
constexpr size_t THREAD_STACK_BYTES = 128 * 1024;
constexpr size_t THREAD_OVERHEAD_BYTES = 32 * 1024;

double Kilobytes(long long bytes)
{
    return static_cast<double>(bytes) / 1024.0;
}

// The free memory now, and the cost of the step since the last call, printed.
class Steps {
public:
    Steps() : last(GetAvailableMemoryBytes())
    {
        status::Report(status::Verdict::INFO, "memory_use: %.0f KB free at the start of main, of %.0f KB\n", Kilobytes(static_cast<long long>(last)),
                       Kilobytes(static_cast<long long>(xodk::runtime::memory::GetTotalMemoryBytes())));
    }

    long long Measure(const char *step)
    {
        size_t now = GetAvailableMemoryBytes();
        long long cost = static_cast<long long>(last) - static_cast<long long>(now);
        status::Report(status::Verdict::INFO, "memory_use: %-28s %8.0f KB (%.0f KB free)\n", step, Kilobytes(cost), Kilobytes(static_cast<long long>(now)));
        last = now;
        return cost;
    }

private:
    size_t last;
};

void PrintSections()
{
    for (const char *name : {".text", ".rdata", ".data", ".eh_frame", ".bss"}) {
        std::optional<xodk::title::Section> section = xodk::title::FindSection(name);
        if (section)
            status::Report(status::Verdict::INFO, "memory_use: section %-10s %8.0f KB\n", name, Kilobytes(static_cast<long long>(section->size)));
    }
}

}  // namespace

int main()
{
    status::Start("memory_use", 1, status::Display::SDL_RENDERER);
    status::Begin("free memory after each step");
    PrintSections();
    Steps steps;

    std::atomic<bool> stop{false};
    std::thread worker([&stop] {
        while (!stop.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    long long thread = steps.Measure("a std::thread");
    status::Report(thread > 0 && static_cast<size_t>(thread) <= THREAD_STACK_BYTES + THREAD_OVERHEAD_BYTES ? status::Verdict::PASS : status::Verdict::FAIL,
                   "memory_use: a thread costs %.0f KB (its stack %.0f KB, at most %.0f KB more)\n", Kilobytes(thread), Kilobytes(THREAD_STACK_BYTES),
                   Kilobytes(THREAD_OVERHEAD_BYTES));

    bool video = SDL_Init(SDL_INIT_VIDEO);
    steps.Measure("SDL_Init(VIDEO)");
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    bool rendered = video && SDL_CreateWindowAndRenderer("memory_use", 640, 480, 0, &window, &renderer);
    if (rendered) {
        SDL_RenderClear(renderer);
        SDL_RenderPresent(renderer);
    }
    steps.Measure("SDL renderer, 640 x 480");
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    steps.Measure("  ... destroyed");

    SDL_Window *glWindow = video ? SDL_CreateWindow("memory_use", 640, 480, SDL_WINDOW_OPENGL) : nullptr;
    SDL_GLContext context = glWindow != nullptr ? SDL_GL_CreateContext(glWindow) : nullptr;
    if (context != nullptr)
        SDL_GL_SwapWindow(glWindow);
    steps.Measure("OpenGL context, 640 x 480");

    bool audio = SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
    SDL_AudioStream *stream = audio ? SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr) : nullptr;
    if (stream != nullptr)
        SDL_ResumeAudioStreamDevice(stream);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    steps.Measure("SDL audio, a 48 kHz stream");

    status::Report(rendered && context != nullptr && stream != nullptr ? status::Verdict::PASS : status::Verdict::FAIL,
                   "memory_use: every step started (renderer %d, OpenGL %d, audio %d)\n", rendered ? 1 : 0, context != nullptr ? 1 : 0,
                   stream != nullptr ? 1 : 0);

    // The GPU heap taken in 4 MB blocks until the system has no room for another: the allocation that fails returns null
    // and says so on the debug output ("GPU: out of memory: ..."), and freeing the blocks gives the memory back.
    std::vector<void *> blocks;
    constexpr size_t BLOCK_BYTES = 4 * 1024 * 1024;
    while (blocks.size() < 32) {
        void *block = xodk::graphics::gpu::AllocateMemory(BLOCK_BYTES, 128);
        if (block == nullptr)
            break;
        blocks.push_back(block);
    }
    xodk::graphics::gpu::MemoryStatistics full = xodk::graphics::gpu::GetMemoryStatistics();
    size_t freeWhenFull = xodk::runtime::memory::GetAvailableMemoryBytes();
    for (void *block : blocks)
        xodk::graphics::gpu::FreeMemory(block);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    size_t freeAfter = xodk::runtime::memory::GetAvailableMemoryBytes();
    bool failed = blocks.size() < 32;
    status::Report(failed && full.largestFreeBlock < BLOCK_BYTES && freeAfter >= freeWhenFull + (blocks.size() - 1) * BLOCK_BYTES ? status::Verdict::PASS
                                                                                                                                 : status::Verdict::FAIL,
                   "memory_use: GPU memory runs out after %u blocks of 4 MB (largest free block then %.0f KB, %.0f KB free), and comes back when freed "
                   "(%.0f KB free)\n",
                   static_cast<unsigned>(blocks.size()), Kilobytes(static_cast<long long>(full.largestFreeBlock)),
                   Kilobytes(static_cast<long long>(freeWhenFull)), Kilobytes(static_cast<long long>(freeAfter)));
    stop.store(true);
    worker.join();
    status::Finish();
    std::printf("memory_use: done\n");
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
