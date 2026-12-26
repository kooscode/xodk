// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the files of SDL's video driver share: drawing over the screen the display scans out (the message box, the
// on-screen keyboard and toasts), the gamepads read straight through xodk::input, the message box, the on-screen
// keyboard and toasts.
// SDL's internal headers come first (SDL_internal.h), as in each file of the driver.

#pragma once

extern "C" {
#include "SDL_internal.h"
#include <../src/video/SDL_sysvideo.h>
}

#include <cstdint>
#include <string_view>
#include <xodk/graphics/video.hpp>

namespace xodk::graphics::sdl {

// --- The screen

// The SDL pixel format of a video mode's depth (15, 16 or 32 bits a pixel), and the depth of such a format.
[[nodiscard]] SDL_PixelFormat FormatOfDepth(int bitsPerPixel);
[[nodiscard]] int DepthOfFormat(SDL_PixelFormat format);

// The pixels on screen as a surface: the GPU's front buffer while the GPU runs (SDL's renderer, OpenGL ES), the video
// output's framebuffer otherwise. Null without a video mode. The caller destroys it; the pixels stay.
[[nodiscard]] SDL_Surface *WrapScreen();

// Makes the processor's writes to the screen reach it.
void FlushScreen();

// While the GPU shows frames: waits until it has drawn everything and the frames it queued are on screen, so a drawing
// over the front buffer is not covered by a flip that was still to come.
void SettleScreen();

// Whether the GPU runs and scans out its own buffers, so the video mode cannot change under it.
[[nodiscard]] bool IsGpuShowingFrames();

// Called once an OpenGL context is made, with the video mode from before it: a context of 16-bit colour lowers the
// mode's depth for itself (gl::CreateContext), and the driver keeps that depth out of the desktop mode, so the next
// window gets the depth the mode had before, whatever its size and across a restart of SDL's video subsystem.
void RecordContextColorDepth(const video::VideoMode &modeBeforeContext);

// --- Drawing into each frame SDL's renderer presents

// An image drawn over each frame SDL's renderer presents (the on-screen keyboard, a toast): the renderer draws it with the
// GPU into its back buffer just before the frame is queued for the screen, so every frame shown carries it and nothing
// is drawn into a buffer on screen. image is in the screen's format; generation changes whenever its pixels or size do.
struct FrameOverlay {
    const SDL_Surface *image = nullptr;
    SDL_Point position{0, 0};
    uint32_t generation = 0;
};

// The overlays, drawn in this order (a toast over the keyboard), each from its own source.
enum class FrameOverlayLayer : uint8_t { SCREEN_KEYBOARD, TOAST };
inline constexpr int FRAME_OVERLAY_LAYERS = 2;

// The function that says what to draw over the next frame, or returns false when there is nothing.
using FrameOverlaySource = bool (*)(int screenWidth, int screenHeight, FrameOverlay *overlay);

// Sets a layer's source (null: none).
void SetFrameOverlaySource(FrameOverlayLayer layer, FrameOverlaySource source);

// What to draw in layer (0 to FRAME_OVERLAY_LAYERS - 1) over the frame being presented; false when it shows nothing,
// which costs the frame nothing.
[[nodiscard]] bool GetFrameOverlay(int layer, int screenWidth, int screenHeight, FrameOverlay *overlay);

// Whether a renderer that draws the overlay into its frames exists (it says so while it lives): the video driver then
// leaves the screen alone.
void SetRendererDrawsFrameOverlay(bool draws);
[[nodiscard]] bool RendererDrawsFrameOverlay();

// --- Text

// The text drawn with SDL's built-in 8 x 8 font, scale times as large.
inline constexpr int GLYPH_SIZE = 8;

[[nodiscard]] int TextWidth(std::string_view text, int scale);

// Draws text (Latin-1 or ASCII; one line) with its top left at (x, y), in color (a value mapped for surface).
void DrawText(SDL_Surface *surface, int x, int y, std::string_view text, int scale, Uint32 color);

// A rectangle filled with fill and outlined with border (border width pixels wide).
void DrawFrame(SDL_Surface *surface, const SDL_Rect &rectangle, Uint32 fill, Uint32 border, int borderWidth);

// --- The gamepads, read through xodk::input

// Buttons of every game controller together: the D-pad (or the left stick), the face buttons, START, BACK, the
// triggers, the black and white buttons and the stick buttons.
inline constexpr uint32_t PAD_UP = 1 << 0;
inline constexpr uint32_t PAD_DOWN = 1 << 1;
inline constexpr uint32_t PAD_LEFT = 1 << 2;
inline constexpr uint32_t PAD_RIGHT = 1 << 3;
inline constexpr uint32_t PAD_A = 1 << 4;
inline constexpr uint32_t PAD_B = 1 << 5;
inline constexpr uint32_t PAD_X = 1 << 6;
inline constexpr uint32_t PAD_Y = 1 << 7;
inline constexpr uint32_t PAD_START = 1 << 8;
inline constexpr uint32_t PAD_BACK = 1 << 9;
inline constexpr uint32_t PAD_LEFT_TRIGGER = 1 << 10;
inline constexpr uint32_t PAD_RIGHT_TRIGGER = 1 << 11;
inline constexpr uint32_t PAD_BLACK = 1 << 12;
inline constexpr uint32_t PAD_WHITE = 1 << 13;
inline constexpr uint32_t PAD_LEFT_THUMB = 1 << 14;
inline constexpr uint32_t PAD_RIGHT_THUMB = 1 << 15;
inline constexpr uint32_t PAD_DIRECTIONS = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT;

// Starts the USB host and the pad driver (once), so the pads can be read before or without SDL's joystick subsystem.
void StartPads();

// Forgets the buttons the pads reported last, before a reader starts: their reports went to SDL's joystick driver
// since, so a button counts as up until a pad reports it down.
void ForgetHeldButtons();

// The buttons held on any pad now. Takes the pads' new input reports: while the message box or the on-screen keyboard
// reads the pads, SDL's joystick driver sees no new reports.
[[nodiscard]] uint32_t ReadPads();

// The buttons held on any pad in its newest report, without taking the reports (xid::PeekReport): SDL's joystick
// driver, or a title reading the pads itself, still gets each of them. The buttons count as the ones ReadPads saw last.
[[nodiscard]] uint32_t PeekPads();

// Turns held buttons into presses: a button counts once when it goes down, and a held direction repeats.
class PadPresses {
public:
    // The buttons pressed since the last call (and the directions repeating), from the buttons held now.
    [[nodiscard]] uint32_t Update(uint32_t held, Uint64 nowMilliseconds);

    // Takes the buttons held now as already counted (nothing held is pressed until it is let go first).
    void Ignore(uint32_t held);

private:
    uint32_t previous = 0;
    Uint64 nextRepeat = 0;
};

// --- The message box

// Shows the message box over the screen and waits until a button is chosen with the pad (D-pad, A; B for the escape
// button). Sets a video mode first when there is none.
bool ShowMessageBox(const SDL_MessageBoxData *data, int *buttonId);

// --- The on-screen keyboard

bool HasScreenKeyboardSupport(SDL_VideoDevice *device);
void ShowScreenKeyboard(SDL_VideoDevice *device, SDL_Window *window, SDL_PropertiesID properties);
void HideScreenKeyboard(SDL_VideoDevice *device, SDL_Window *window);

// Reads the pads into text input and key events while the keyboard is shown, and draws it over a frame the GPU showed.
void PumpScreenKeyboard();

// Draws the keyboard over surface (the screen) if it is shown, after the window's surface was copied there.
void DrawScreenKeyboardOver(SDL_Surface *screen);

// Hides the keyboard without drawing, for a window that goes away or a driver that stops.
void ResetScreenKeyboard();

// Takes the text input properties of SDL_StartTextInputWithProperties while the keyboard is shown: its layout follows
// them.
void SetScreenKeyboardProperties(SDL_VideoDevice *device, SDL_Window *window, SDL_PropertiesID properties);

// Whether the keyboard is shown at the top of the screen (the title's text area is in the bottom half).
[[nodiscard]] bool IsScreenKeyboardAtTop();

// The button that hides the keyboard and shows it again while the title's text input stays active: black by default,
// set with SDL_SetHint(KEYBOARD_TOGGLE_HINT, ...) to "black", "white", "back", "start", "left_thumb", "right_thumb" or
// "none" (documented in the SDK's docs/sdl3.md).
inline constexpr const char *KEYBOARD_TOGGLE_HINT = "XODK_KEYBOARD_TOGGLE_BUTTON";

// Starts and stops following KEYBOARD_TOGGLE_HINT, with the video subsystem.
void StartScreenKeyboard();
void StopScreenKeyboard();

// What a press of the toggle button does: while the window's text input is active, hides the keyboard when it is shown
// and shows it again (with the layout of the text input's properties) when it is hidden; the text input stays active.
// False, doing nothing, when the text input is not active or the hint set no toggle button. Also called by
// tests/sdl_video, which has no pad to press.
bool PressScreenKeyboardToggle();

// The toggle button's name as the keyboard shows it ("BLACK"), or "" when there is none.
[[nodiscard]] const char *ScreenKeyboardToggleName();

// --- Toasts: a short message over the frame for a few seconds

// Titles show one with SDL_SetHint(TOAST_HINT, "Saved"), for TOAST_DURATION_HINT milliseconds (3 s by default); the
// names are plain strings, documented in the SDK's docs/sdl3.md (XODK adds no SDL headers).
inline constexpr const char *TOAST_HINT = "XODK_TOAST";
inline constexpr const char *TOAST_DURATION_HINT = "XODK_TOAST_DURATION";

// Shows text (one line, ASCII or Latin-1) over the screen for milliseconds, replacing the toast shown before. Any
// thread may call it; the toast appears with the next frame or event pump.
void ShowToast(const char *text, Uint64 milliseconds);

// Starts and stops following TOAST_HINT, with the video subsystem.
void StartToasts();
void StopToasts();

// Takes a new toast, draws it over a frame the GPU showed or over the window's surface, and takes it off the screen
// once its time is up.
void PumpToast();

// Draws the toast over surface (the screen) if one is shown, after the window's surface was copied there.
void DrawToastOver(SDL_Surface *screen);

// Hides the toast without drawing, for a window that goes away or a driver that stops.
void ResetToast();

// --- OpenGL (sdl_opengl.cpp): SDL_GL_* on XODK's OpenGL 1.5

}  // namespace xodk::graphics::sdl

// Fills in the device's OpenGL callbacks. Weak: sdl_opengl.cpp, and with it the whole OpenGL engine, is in a title only
// when the title uses OpenGL with SDL (xodk.mk links it then, or with XODK_SDL_OPENGL := yes); without it SDL's
// OpenGL calls fail and say so.
extern "C" __attribute__((weak)) void xodk_sdl_install_opengl(SDL_VideoDevice *device);

namespace xodk::graphics::sdl {

// --- The window's surface

// Copies the whole of the window's surface to the screen again (to take the keyboard off it); false when the window
// has none.
bool RedrawWindowSurface();

}  // namespace xodk::graphics::sdl
