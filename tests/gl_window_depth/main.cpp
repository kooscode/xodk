// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The colour depth an OpenGL window gets from SDL after other windows: a context that asks for 5/6/5 gets a 16-bit
// video mode and one that asks for 8/8/8 a 32-bit mode, whatever the window before it asked for, at the same size and
// at another, in one run of SDL's video subsystem and across a restart of it (SDL_QuitSubSystem, SDL_InitSubSystem).
// A 16-bit context lowers the mode's depth for itself; no later window may inherit that. A mode the title sets itself
// with video::SetMode is the title's: a 32-bit mode set before a window gives a 32-bit window, and a 16-bit mode set
// before SDL's video starts stays 16-bit under an 8/8/8 context.
//
// Each window draws 20 frames and is checked for the video mode's size and depth and for GL_RED_BITS. Each check prints
//     gl_window_depth: PASS|FAIL <check> (<detail>)
// then "gl_window_depth: done, P passed, F failed". The second size is 1280 x 720 where the console offers it, else
// another size of its mode list; a console with 640 x 480 alone skips those checks. The test draws its own windows, so
// it shows no status screen. Its last 32-bit window after a 16-bit one stays up for eight seconds, for a screenshot.

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <chrono>
#include <cstdio>
#include <thread>
#include <xodk.hpp>

namespace {

namespace video = xodk::graphics::video;

constexpr int FIRST_WIDTH = 640;
constexpr int FIRST_HEIGHT = 480;
constexpr int FRAMES = 20;
constexpr int HELD_FRAMES = 480;

// A window's size.
struct Size {
    int width;
    int height;
};

int passed = 0;
int failed = 0;
int skipped = 0;

void Report(bool ok, const char *check, const char *detail)
{
    std::printf("gl_window_depth: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
    if (ok)
        passed++;
    else
        failed++;
}

// --- Windows

// The second size the checks use: 1280 x 720, else the first size of the display's list that is not 640 x 480, else
// width 0.
Size FindSecondSize()
{
    int count = 0;
    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &count);
    Size found{0, 0};
    for (int index = 0; modes != nullptr && index < count; index++) {
        if (modes[index]->w == 1280 && modes[index]->h == 720) {
            found = Size{1280, 720};
            break;
        }
        if (found.width == 0 && (modes[index]->w != FIRST_WIDTH || modes[index]->h != FIRST_HEIGHT))
            found = Size{modes[index]->w, modes[index]->h};
    }
    SDL_free(modes);
    return found;
}

// Makes a window of the size with a context of 5/6/5 or 8/8/8 colour, draws frames (HELD_FRAMES of them when held),
// and checks that the video mode has the size and expectedBits a pixel and the context that depth's red bits.
void CheckWindow(Size size, bool sixteenBit, int expectedBits, const char *when, bool held = false)
{
    char check[200];
    std::snprintf(check, sizeof(check), "%d x %d, %s context, %s", size.width, size.height, sixteenBit ? "5/6/5" : "8/8/8", when);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, sixteenBit ? 5 : 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, sixteenBit ? 6 : 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, sixteenBit ? 5 : 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, sixteenBit ? 0 : 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, sixteenBit ? 16 : 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window *window = SDL_CreateWindow("gl_window_depth", size.width, size.height, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr) {
        Report(false, check, SDL_GetError());
        if (window != nullptr)
            SDL_DestroyWindow(window);
        return;
    }
    GLint redBits = 0;
    glGetIntegerv(GL_RED_BITS, &redBits);
    if (held)
        std::printf("gl_window_depth: the %d-bit window stays for a screenshot\n", expectedBits);
    // A smooth ramp across the screen: banding shows a 16-bit buffer in a picture of it.
    int frames = held ? HELD_FRAMES : FRAMES;
    for (int frame = 0; frame < frames; frame++) {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glBegin(GL_QUADS);
        glColor3f(0.05f, 0.05f, 0.1f);
        glVertex2f(-1, -1);
        glColor3f(0.3f, 0.35f, 0.5f);
        glVertex2f(1, -1);
        glVertex2f(1, 1);
        glColor3f(0.05f, 0.05f, 0.1f);
        glVertex2f(-1, 1);
        glEnd();
        SDL_GL_SwapWindow(window);
    }
    video::VideoMode mode = video::GetMode();
    char detail[160];
    std::snprintf(detail, sizeof(detail), "video mode %d x %d at %d bits a pixel, GL_RED_BITS %d; %d bits expected", mode.width, mode.height,
                  mode.bitsPerPixel, static_cast<int>(redBits), expectedBits);
    bool sized = mode.width == size.width && mode.height == size.height;
    Report(sized && mode.bitsPerPixel == expectedBits && redBits == (expectedBits == 16 ? 5 : 8), check, detail);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
}

// Stops and starts SDL's video subsystem; false (and a failed check) when it does not start again.
bool RestartVideo()
{
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    if (SDL_InitSubSystem(SDL_INIT_VIDEO))
        return true;
    Report(false, "SDL's video subsystem starts again", SDL_GetError());
    return false;
}

// Sets a mode as a title does itself, without SDL.
void SetTitleMode(Size size, int bitsPerPixel)
{
    if (video::SetMode(size.width, size.height, bitsPerPixel, video::DEFAULT_REFRESH_HZ))
        return;
    char detail[80];
    std::snprintf(detail, sizeof(detail), "%d x %d at %d bits a pixel", size.width, size.height, bitsPerPixel);
    Report(false, "video::SetMode sets the title's mode", detail);
}

// --- The checks

// A 16-bit mode the title set before SDL's video started is the title's: an 8/8/8 context keeps it.
bool TestTitleMode(Size first)
{
    SetTitleMode(first, 16);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        Report(false, "SDL's video subsystem starts", SDL_GetError());
        return false;
    }
    CheckWindow(first, false, 16, "in a 16-bit mode the title set before SDL's video started");
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SetTitleMode(first, 32);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        Report(false, "SDL's video subsystem starts again", SDL_GetError());
        return false;
    }
    return true;
}

// 32, 16, 32, 16, 32 at one size without a restart.
void TestSameSize(Size first)
{
    CheckWindow(first, false, 32, "first");
    CheckWindow(first, true, 16, "after a 32-bit window");
    CheckWindow(first, false, 32, "after a 16-bit window of the same size");
    CheckWindow(first, true, 16, "after 32, 16 and 32");
    CheckWindow(first, false, 32, "after 32, 16, 32 and 16");
}

// A 32-bit window of another size than the 16-bit window before it, without a restart.
void TestOtherSize(Size first, Size second)
{
    CheckWindow(first, true, 16, "before a window of another size");
    CheckWindow(second, false, 32, "after a 16-bit window of another size");
    CheckWindow(second, true, 16, "after a 32-bit window of the same size");
    CheckWindow(first, false, 32, "after a 16-bit window of another size, back at the first");
}

// The same across a restart of SDL's video subsystem, which starts in the 16-bit mode the context left.
bool TestRestart(Size first, Size second)
{
    CheckWindow(first, true, 16, "before a restart of SDL's video");
    if (!RestartVideo())
        return false;
    CheckWindow(first, false, 32, "after a 16-bit window of the same size and a restart");
    CheckWindow(first, true, 16, "before a second restart");
    if (!RestartVideo())
        return false;
    if (second.width == 0)
        return true;
    CheckWindow(second, false, 32, "after a 16-bit window of another size and a restart");
    CheckWindow(second, true, 16, "after that 32-bit window");
    CheckWindow(second, false, 32, "after 16 and 32 and 16 at this size, since the restart");
    CheckWindow(second, true, 16, "before a third restart");
    if (!RestartVideo())
        return false;
    CheckWindow(first, false, 32, "after a 16-bit window of another size and a restart, back at the first", true);
    return true;
}

// A title that sets the mode itself between windows: a 32-bit mode before an 8/8/8 window, in the same run of SDL's
// video and before a restart of it, and a 16-bit mode of another size before a restart, which stays.
bool TestModeBetweenWindows(Size first, Size second)
{
    Size other = second.width != 0 ? second : first;
    CheckWindow(first, true, 16, "before the title sets a 32-bit mode itself");
    SetTitleMode(other, 32);
    CheckWindow(other, false, 32, "in a 32-bit mode the title set after a 16-bit window");
    CheckWindow(other, true, 16, "before the title sets a 32-bit mode and SDL's video restarts");
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SetTitleMode(first, 32);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        Report(false, "SDL's video subsystem starts again", SDL_GetError());
        return false;
    }
    CheckWindow(first, false, 32, "in a 32-bit mode the title set after a 16-bit window and before SDL's video restarted");
    if (second.width == 0)
        return true;
    CheckWindow(first, true, 16, "before the title sets a 16-bit mode of another size and SDL's video restarts");
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SetTitleMode(second, 16);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        Report(false, "SDL's video subsystem starts again", SDL_GetError());
        return false;
    }
    CheckWindow(second, false, 16, "in a 16-bit mode of another size the title set before SDL's video restarted");
    return true;
}

}  // namespace

int main()
{
    Size first{FIRST_WIDTH, FIRST_HEIGHT};
    bool running = TestTitleMode(first);
    Size second{0, 0};
    if (running) {
        second = FindSecondSize();
        std::printf("gl_window_depth: sizes %d x %d and %d x %d\n", first.width, first.height, second.width, second.height);
        TestSameSize(first);
    }
    if (running && second.width != 0) {
        TestOtherSize(first, second);
    } else if (running) {
        std::printf("gl_window_depth: SKIP windows of another size (the console offers 640 x 480 alone)\n");
        skipped++;
    }
    running = running && TestRestart(first, second);
    running = running && TestModeBetweenWindows(first, second);
    std::printf("gl_window_depth: done, %d passed, %d failed, %d skipped\n", passed, failed, skipped);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
