// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Threads: loading on a worker thread while the main thread keeps drawing, the pattern the neon_alley tech demo
// uses. The worker (std::thread, below the main thread's priority: xodk::runtime::threads) makes sixteen images, slow work standing in for decoding a title's
// files; the main thread draws a spinner that never stops, a progress bar, and each image as it arrives.
//   - std::atomic: the worker counts the images it finished, and the main thread asks it to stop, without a lock;
//   - std::mutex: the finished images are handed over in a queue under a lock;
//   - only the main thread touches the renderer: it turns the handed-over pixels into textures between its frames
//     (the GPU's state belongs to one thread, as it does with OpenGL).
// A loads again, B stops the loading part way, BACK ends the title.

#include <SDL3/SDL.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <numbers>
#include <xodk.hpp>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
constexpr int IMAGE_COUNT = 16;
constexpr int IMAGE_SIZE = 128;

// --- The worker

// One finished image: its pixels, made on the worker, waiting for the main thread.
struct LoadedImage {
    int index;
    std::vector<uint32_t> pixels;  // IMAGE_SIZE x IMAGE_SIZE, ARGB
};

// What the worker and the main thread share.
struct Loading {
    std::thread worker;
    std::atomic<int> finished{0};      // images made so far
    std::atomic<bool> stopAsked{false};
    std::atomic<bool> done{false};     // the worker has returned
    std::mutex queueLock;
    std::deque<LoadedImage> queue;     // under queueLock
};

// A slow image: sixty-four harmonics of an interference pattern, computed per pixel many times over, so the loading takes
// seconds (a title's worker would decode files or build meshes here).
LoadedImage MakeImage(int index)
{
    LoadedImage image{index, std::vector<uint32_t>(IMAGE_SIZE * IMAGE_SIZE)};
    float hue = static_cast<float>(index) / IMAGE_COUNT * 2.0f * std::numbers::pi_v<float>;
    for (int y = 0; y < IMAGE_SIZE; y++) {
        for (int x = 0; x < IMAGE_SIZE; x++) {
            float u = static_cast<float>(x) / IMAGE_SIZE;
            float v = static_cast<float>(y) / IMAGE_SIZE;
            float value = 0.0f;
            for (int harmonic = 1; harmonic <= 64; harmonic++) {
                float scale = static_cast<float>(harmonic) * (1.0f + static_cast<float>(index % 4));
                value += std::sin(u * scale * 6.0f + hue) * std::cos(v * scale * 5.0f - hue) / static_cast<float>(harmonic);
            }
            float level = 0.5f + 0.35f * value;
            auto channel = [level](float phase) {
                return static_cast<uint32_t>(std::fmin(std::fmax(level * (0.6f + 0.4f * std::sin(phase)), 0.0f), 1.0f) * 255.0f);
            };
            image.pixels[static_cast<size_t>(y * IMAGE_SIZE + x)] = 0xFF000000 | channel(hue) << 16 | channel(hue + 2.1f) << 8 | channel(hue + 4.2f);
        }
    }
    return image;
}

// The worker's body: makes the images in turn, hands each over, and stops early when asked.
void LoadImages(Loading &loading)
{
    // Below the main thread, so a frame never waits for the loading.
    (void)xodk::runtime::threads::SetCurrentThreadPriority(xodk::runtime::threads::Priority::BELOW_NORMAL);
    for (int index = 0; index < IMAGE_COUNT && !loading.stopAsked.load(); index++) {
        LoadedImage image = MakeImage(index);
        {
            std::lock_guard lock(loading.queueLock);
            loading.queue.push_back(std::move(image));
        }
        loading.finished.fetch_add(1);
    }
    loading.done.store(true);
}

void StartLoading(Loading &loading)
{
    loading.finished.store(0);
    loading.stopAsked.store(false);
    loading.done.store(false);
    loading.worker = std::thread(LoadImages, std::ref(loading));
}

// Asks the worker to stop and waits for it.
void StopLoading(Loading &loading)
{
    loading.stopAsked.store(true);
    if (loading.worker.joinable())
        loading.worker.join();
}

// --- The main thread

// Turns the images handed over since the last frame into textures. The lock is held only to take them off the queue.
void TakeImages(Loading &loading, SDL_Renderer *renderer, SDL_Texture *textures[IMAGE_COUNT])
{
    std::deque<LoadedImage> taken;
    {
        std::lock_guard lock(loading.queueLock);
        taken.swap(loading.queue);
    }
    for (LoadedImage &image : taken) {
        SDL_Texture *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, IMAGE_SIZE, IMAGE_SIZE);
        if (texture != nullptr)
            SDL_UpdateTexture(texture, nullptr, image.pixels.data(), IMAGE_SIZE * sizeof(uint32_t));
        else
            SDL_Log("threads: image %d: %s", image.index, SDL_GetError());
        if (textures[image.index] != nullptr)
            SDL_DestroyTexture(textures[image.index]);
        textures[image.index] = texture;
    }
}

// Twelve dots round a circle, the brightest one going round: it moves every frame the main thread draws.
void DrawSpinner(SDL_Renderer *renderer, float centreX, float centreY, Uint64 ticks)
{
    constexpr int DOTS = 12;
    int lead = static_cast<int>(ticks / 80 % DOTS);
    for (int dot = 0; dot < DOTS; dot++) {
        float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(dot) / DOTS;
        int age = (lead - dot + DOTS) % DOTS;
        auto level = static_cast<Uint8>(255 - age * 18);
        SDL_SetRenderDrawColor(renderer, level, level, 255, 255);
        SDL_FRect square{centreX + 22.0f * std::cos(angle) - 3.0f, centreY + 22.0f * std::sin(angle) - 3.0f, 6.0f, 6.0f};
        SDL_RenderFillRect(renderer, &square);
    }
}

void Draw(SDL_Renderer *renderer, const Loading &loading, SDL_Texture *const textures[IMAGE_COUNT], Uint64 ticks)
{
    SDL_SetRenderDrawColor(renderer, 16, 18, 30, 255);
    SDL_RenderClear(renderer);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_SetRenderScale(renderer, 2.0f, 2.0f);
    SDL_RenderDebugText(renderer, 16, 12, "XODK threads");
    SDL_SetRenderScale(renderer, 1.0f, 1.0f);

    int finished = loading.finished.load();
    bool done = loading.done.load();
    std::string state = done ? (finished == IMAGE_COUNT ? "Loaded" : "Stopped") : "Loading on the worker thread...";
    SDL_RenderDebugText(renderer, 32, 60, (state + " " + std::to_string(finished) + " of " + std::to_string(IMAGE_COUNT)).c_str());
    SDL_FRect bar{32, 76, 400, 14};
    SDL_SetRenderDrawColor(renderer, 50, 55, 80, 255);
    SDL_RenderFillRect(renderer, &bar);
    bar.w = 400.0f * static_cast<float>(finished) / IMAGE_COUNT;
    SDL_SetRenderDrawColor(renderer, 90, 200, 120, 255);
    SDL_RenderFillRect(renderer, &bar);
    if (!done)
        DrawSpinner(renderer, 490, 82, ticks);

    for (int index = 0; index < IMAGE_COUNT; index++) {
        SDL_FRect where{32 + static_cast<float>(index % 8) * 72, 120 + static_cast<float>(index / 8) * 72, 64, 64};
        SDL_SetRenderDrawColor(renderer, 40, 44, 64, 255);
        SDL_RenderFillRect(renderer, &where);
        if (textures[index] != nullptr)
            SDL_RenderTexture(renderer, textures[index], nullptr, &where);
    }
    SDL_SetRenderDrawColor(renderer, 150, 160, 190, 255);
    SDL_RenderDebugText(renderer, 32, 290, "The spinner turns on the main thread while the worker works.");
    SDL_RenderDebugText(renderer, 32, 440, "A: load again   B: stop loading   BACK: end");
    SDL_RenderPresent(renderer);
}

// Shows what failed and its reason in a message box (answered with A), or on the debug screen without SDL's video.
int Fail(const char *what)
{
    std::string message = what;
    if (*SDL_GetError() != '\0')
        message += std::string(": ") + SDL_GetError();
    SDL_Log("threads: %s", message.c_str());
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Threads", message.c_str(), nullptr) &&
        xodk::graphics::video::SetMode(WIDTH, HEIGHT, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ)) {
        xodk::debug::screen::Print("%s\n", message.c_str());
        SDL_Delay(10000);
    }
    SDL_Quit();
    return 1;
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
        return Fail("SDL_Init");
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("Threads", WIDTH, HEIGHT, 0, &window, &renderer))
        return Fail("Window or renderer");
    SDL_SetRenderVSync(renderer, 1);

    SDL_Texture *textures[IMAGE_COUNT] = {};
    Loading loading;
    StartLoading(loading);
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT)
                running = false;
            else if (event.type == SDL_EVENT_GAMEPAD_ADDED)
                SDL_OpenGamepad(event.gdevice.which);
            if (event.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN)
                continue;
            if (event.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
                StopLoading(loading);
                TakeImages(loading, renderer, textures);
                for (SDL_Texture *&texture : textures) {
                    if (texture != nullptr)
                        SDL_DestroyTexture(texture);
                    texture = nullptr;
                }
                StartLoading(loading);
            } else if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) {
                loading.stopAsked.store(true);
            } else if (event.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
                running = false;
            }
        }
        TakeImages(loading, renderer, textures);
        Draw(renderer, loading, textures, SDL_GetTicks());
    }
    StopLoading(loading);
    for (SDL_Texture *texture : textures) {
        if (texture != nullptr)
            SDL_DestroyTexture(texture);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
