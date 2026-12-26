// SPDX-License-Identifier: Zlib
// SPDX-FileCopyrightText: 2019-2021 Matt Borgerson
// SPDX-FileCopyrightText: 2020 Jannik Vogel
// SPDX-FileCopyrightText: 2025 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL's video driver on the console, on xodk::graphics::video. One display, the video output, with every mode the AV
// pack and the console's video settings allow (each size at 32, 16 and 15 bits a pixel, at 60 Hz and, on PAL consoles,
// 50 Hz), and one window, always full screen and always the size of the video mode. The window's size picks the mode
// when it is made; SDL_SetWindowFullscreenMode and SDL_SetWindowSize change it (not while the
// GPU shows frames: SDL's renderer must be destroyed first; SDL_SetWindowSize still returns true then, as SDL has it,
// and SDL_SyncWindow returns false with the reason). The window's surface is copied into the video output's
// framebuffer. Message boxes (sdl_message_box.cpp), the on-screen keyboard (sdl_screen_keyboard.cpp) and toasts
// (sdl_toast.cpp, shown with the XODK_TOAST hint) are drawn over the screen.
//
// Hints read when the driver starts (SDL_SetHint before SDL_Init, or environment variables):
//     XODK_VIDEO_MODE      the mode of every window: "480i", "480p", "720p", "1080i" or "WIDTHxHEIGHT", with "@50" or
//                          "@60" for the refresh; the window's size picks it when this is unset or not allowed
//     XODK_WIDESCREEN      "1" or "0": the display's widescreen property, instead of the console's setting
//     XODK_FLICKER_FILTER  the TV encoder's flicker filter, 0 (off) to 7, set after each mode change (5 by default)
// It takes the place of SDL's dummy driver (DUMMY_bootstrap), so SDL's source stays unchanged.

#include "video/sdl_video.h"

extern "C" {
#include <../src/events/SDL_keyboard_c.h>
#include <../src/events/SDL_mouse_c.h>
#include <../src/events/SDL_windowevents_c.h>
#include <SDL_properties_c.h>
}

#include <cstdint>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/video.hpp>
#include <xodk/debug/output.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::graphics::sdl {

namespace {

// The window property holding the software framebuffer's surface.
constexpr const char *SURFACE_PROPERTY = "_SDL_XboxSurface";

// The hints the driver reads.
constexpr const char *VIDEO_MODE_HINT = "XODK_VIDEO_MODE";
constexpr const char *WIDESCREEN_HINT = "XODK_WIDESCREEN";
constexpr const char *FLICKER_FILTER_HINT = "XODK_FLICKER_FILTER";

// The display's properties beside SDL's own: whether the console is set to widescreen (or letterbox), whether the
// current mode is interlaced, and the AV pack's name.
constexpr const char *WIDESCREEN_PROPERTY = "XODK.display.widescreen";
constexpr const char *LETTERBOX_PROPERTY = "XODK.display.letterbox";
constexpr const char *INTERLACED_PROPERTY = "XODK.display.interlaced";
constexpr const char *AV_PACK_PROPERTY = "XODK.display.av_pack";

// The PAL standard in the encoder settings' TV standard field (video::ENCODER_STANDARD).
constexpr uint32_t ENCODER_STANDARD_PAL = 0x00000300;

constexpr int STANDARD_WIDTH = 640;
constexpr int STANDARD_HEIGHT = 480;
constexpr int HIGH_DEFINITION_WIDTH = 1280;
constexpr int HIGH_DEFINITION_HEIGHT = 720;

// The one window, the one display, and the mode XODK_VIDEO_MODE asked for (w 0 when none).
SDL_Window *theWindow = nullptr;
SDL_DisplayID theDisplay = 0;
SDL_DisplayMode hintedMode;

// The mode an OpenGL context of 16-bit colour left when it lowered the depth for itself, and the depth the mode had
// before (0: none lowered). Both outlive SDL's video subsystem, as the mode does: a driver that starts in that mode
// takes the earlier depth for its desktop mode, so windows do not inherit one context's 16 bits.
video::VideoMode contextLoweredMode;
int depthBeforeContext = 0;

// --- Modes

// The refresh SDL reports for a mode: 50 Hz, or NTSC's 60000/1001 for the 60 Hz modes.
SDL_DisplayMode DisplayModeOf(const video::VideoMode &mode)
{
    SDL_DisplayMode display;
    SDL_zero(display);
    display.format = FormatOfDepth(mode.bitsPerPixel);
    display.w = mode.width;
    display.h = mode.height;
    display.pixel_density = 1.0f;
    display.refresh_rate_numerator = mode.refreshHz == 50 ? 50 : 60000;
    display.refresh_rate_denominator = mode.refreshHz == 50 ? 1 : 1001;
    return display;
}

int RefreshHzOf(const SDL_DisplayMode &mode)
{
    return mode.refresh_rate < 55.0f ? 50 : 60;
}

bool IsSameMode(const SDL_DisplayMode &mode, const video::VideoMode &current)
{
    return mode.w == current.width && mode.h == current.height && DepthOfFormat(mode.format) == current.bitsPerPixel &&
           RefreshHzOf(mode) == current.refreshHz;
}

// The mode the driver starts from: the mode set, at the depth it had before an OpenGL context lowered it when it is
// still the mode that context left. Any other mode is the title's own (video::SetMode), depth included.
video::VideoMode ModeWithoutContextDepth()
{
    video::VideoMode current = video::GetMode();
    bool lowered = depthBeforeContext != 0 && current.width == contextLoweredMode.width && current.height == contextLoweredMode.height &&
                   current.bitsPerPixel == contextLoweredMode.bitsPerPixel && current.refreshHz == contextLoweredMode.refreshHz;
    if (lowered)
        current.bitsPerPixel = depthBeforeContext;
    else
        depthBeforeContext = 0;
    return current;
}

// The refresh the console's settings choose (60 Hz, or PAL's 50 Hz unless it is set to 60 Hz).
int DefaultRefreshHz()
{
    video::ModeListPosition position;
    video::VideoMode mode;
    if (!video::NextMode(position, video::DEFAULT_BITS_PER_PIXEL, video::DEFAULT_REFRESH_HZ, &mode))
        return 60;
    return mode.refreshHz;
}

// Whether a mode of height lines is interlaced on this console: only the HDTV pack's 480p (outside PAL, with 480p
// on) and 720p, and the VGA pack, are progressive.
bool IsInterlaced(int height)
{
    uint32_t settings = video::GetEncoderSettings();
    uint32_t avPack = settings & video::ENCODER_AV_PACK;
    if (avPack == AV_PACK_VGA)
        return false;
    if (avPack != AV_PACK_HDTV)
        return true;
    if (height == 720)
        return false;
    if (height == 480)
        return (settings & video::ENCODER_480P) == 0 || (settings & video::ENCODER_STANDARD) == ENCODER_STANDARD_PAL;
    return true;
}

const char *AvPackName()
{
    switch (video::GetEncoderSettings() & video::ENCODER_AV_PACK) {
    case AV_PACK_STANDARD:
        return "composite";
    case AV_PACK_RFU:
        return "RF";
    case AV_PACK_SCART:
        return "SCART";
    case AV_PACK_HDTV:
        return "component";
    case AV_PACK_VGA:
        return "VGA";
    case AV_PACK_SVIDEO:
        return "S-Video";
    default:
        return "none";
    }
}

// The display's mode with this size, format and refresh (0: the first that has the rest), or null.
const SDL_DisplayMode *FindMode(const SDL_VideoDisplay *display, int width, int height, SDL_PixelFormat format, int refreshHz)
{
    for (int index = 0; index < display->num_fullscreen_modes; index++) {
        const SDL_DisplayMode &mode = display->fullscreen_modes[index];
        if (mode.w != width || mode.h != height || mode.format != format)
            continue;
        if (refreshHz == 0 || RefreshHzOf(mode) == refreshHz)
            return &mode;
    }
    return nullptr;
}

// Adds every mode the console allows to display: at the console's refresh, and at 50 Hz too on a PAL console set to
// 60 Hz; at 32, 16 and 15 bits a pixel. (The 1.6 consoles were seen to mishandle the 15- and 16-bit modes, and the
// GPU's framebuffers follow the tile pitch, so SDL's renderer runs in every 32-bit mode, 720-wide ones included.)
void AddModes(SDL_VideoDisplay *display)
{
    int refreshes[2] = {DefaultRefreshHz(), 0};
    video::ModeListPosition fiftyHertz;
    video::VideoMode mode;
    if (refreshes[0] == 60 && video::NextMode(fiftyHertz, video::DEFAULT_BITS_PER_PIXEL, 50, &mode))
        refreshes[1] = 50;
    for (int refreshHz : refreshes) {
        if (refreshHz == 0)
            continue;
        for (int bitsPerPixel : {32, 16, 15}) {
            video::ModeListPosition position;
            while (video::NextMode(position, bitsPerPixel, refreshHz, &mode)) {
                SDL_DisplayMode displayMode = DisplayModeOf(mode);
                SDL_AddFullscreenDisplayMode(display, &displayMode);
            }
        }
    }
}

// The mode XODK_VIDEO_MODE names among display's modes (32 bits a pixel), or null when it is unset or not allowed.
const SDL_DisplayMode *ParseVideoModeHint(const SDL_VideoDisplay *display)
{
    const char *hint = SDL_GetHint(VIDEO_MODE_HINT);
    if (hint == nullptr || *hint == '\0')
        return nullptr;
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    bool progressiveOnly = false;
    bool interlacedOnly = false;
    const char *rest = hint;
    if (SDL_strncasecmp(hint, "480i", 4) == 0 || SDL_strncasecmp(hint, "480p", 4) == 0) {
        width = STANDARD_WIDTH;
        height = STANDARD_HEIGHT;
        interlacedOnly = SDL_tolower(hint[3]) == 'i';
        progressiveOnly = !interlacedOnly;
        rest = hint + 4;
    } else if (SDL_strncasecmp(hint, "720p", 4) == 0) {
        width = HIGH_DEFINITION_WIDTH;
        height = HIGH_DEFINITION_HEIGHT;
        rest = hint + 4;
    } else if (SDL_strncasecmp(hint, "1080i", 5) == 0) {
        width = 1920;
        height = 1080;
        rest = hint + 5;
    } else {
        char *end = nullptr;
        width = static_cast<int>(SDL_strtol(hint, &end, 10));
        if (end != nullptr && (*end == 'x' || *end == 'X'))
            height = static_cast<int>(SDL_strtol(end + 1, &end, 10));
        rest = end != nullptr ? end : "";
    }
    if (*rest == '@')
        refreshHz = static_cast<int>(SDL_strtol(rest + 1, nullptr, 10));
    const SDL_DisplayMode *mode = FindMode(display, width, height, SDL_PIXELFORMAT_XRGB8888, refreshHz == 0 ? DefaultRefreshHz() : refreshHz);
    bool interlaced = mode != nullptr && IsInterlaced(mode->h);
    if (mode == nullptr || (progressiveOnly && interlaced) || (interlacedOnly && !interlaced)) {
        debug::output::Print("SDL video: %s=%s is not a mode this console allows; the window's size picks one\n", VIDEO_MODE_HINT, hint);
        return nullptr;
    }
    return mode;
}

// Sets the properties that follow the current mode, and the flicker filter XODK_FLICKER_FILTER asks for.
void UpdateModeSettings()
{
    video::VideoMode current = video::GetMode();
    const char *flicker = SDL_GetHint(FLICKER_FILTER_HINT);
    if (flicker != nullptr && *flicker != '\0')
        video::SetFlickerFilter(static_cast<int>(SDL_strtol(flicker, nullptr, 10)));
    if (theDisplay != 0)
        SDL_SetBooleanProperty(SDL_GetDisplayProperties(theDisplay), INTERLACED_PROPERTY, IsInterlaced(current.height));
}

// Whether the GPU's framebuffers are made for the current mode: while a client holds the GPU (SDL's renderer, OpenGL, the
// canvas), from the start and not only once its first frame is on screen (until then the previous title's picture
// stays up), or while the GPU shows its frames for a title that started it itself.
bool IsGpuHoldingMode()
{
    return gpu::IsAcquired() || IsGpuShowingFrames();
}

// Sets mode on the video output, unless it is set already (a title may have set it itself). False when the console does
// not allow it or the GPU shows frames in another mode.
bool SetVideoMode(const SDL_DisplayMode &mode)
{
    video::VideoMode current = video::GetMode();
    if (IsSameMode(mode, current))
        return true;
    if (IsGpuHoldingMode())
        return SDL_SetError("The video mode cannot change while the GPU shows frames: destroy the renderer first");
    // The picture on screen (the previous title's last frame) stays until the title's first frame, when the layout allows.
    if (!video::SetMode(mode.w, mode.h, DepthOfFormat(mode.format), RefreshHzOf(mode), video::StartPicture::KEEP)) {
        if (current.width != 0 && !video::SetMode(current.width, current.height, current.bitsPerPixel, current.refreshHz))
            debug::output::Print("SDL video: the previous mode could not be set again\n");
        return SDL_SetError("The console does not allow %dx%d at %d bits a pixel", mode.w, mode.h, DepthOfFormat(mode.format));
    }
    UpdateModeSettings();
    return true;
}

// Makes mode the display's desktop and current mode (the mode the window has outside an exclusive full-screen mode).
void MakeDesktopMode(SDL_VideoDisplay *display, const SDL_DisplayMode &mode)
{
    SDL_SetDesktopDisplayMode(display, &mode);
    SDL_SetCurrentDisplayMode(display, &display->desktop_mode);
}

// --- Displays

// Relative mouse mode: there is no pointer to hide or hold in the window, so it is always available (as with SDL's
// dummy driver, whose place this driver takes); a mouse reports its motion as it would in either mode.
bool SetRelativeMouseMode(bool)
{
    return true;
}

bool VideoInit(SDL_VideoDevice *)
{
    SDL_GetMouse()->SetRelativeMouseMode = SetRelativeMouseMode;
    // The window's surface is copied to the video output by the processor, not drawn by SDL's renderer as a texture
    // (SDL's default elsewhere): the renderer would hold the GPU, and with it the video mode. A title may still ask for
    // the texture with SDL_HINT_FRAMEBUFFER_ACCELERATION.
    SDL_SetHintWithPriority(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0", SDL_HINT_DEFAULT);
    // SDL lists its OpenGL renderer before the NV2A renderer; the NV2A renderer stays the one a
    // title gets without naming one (SDL_CreateRenderer(window, "opengl") or this hint picks the OpenGL one).
    SDL_SetHintWithPriority(SDL_HINT_RENDER_DRIVER, "xodk_nv2a,software", SDL_HINT_DEFAULT);
    SDL_VideoDisplay display;
    SDL_zero(display);
    char name[64];
    SDL_snprintf(name, sizeof(name), "Xbox video output (%s)", AvPackName());
    display.name = name;
    video::VideoMode current = ModeWithoutContextDepth();
    if (current.width != 0)
        display.desktop_mode = DisplayModeOf(current);
    else
        display.desktop_mode = DisplayModeOf(video::VideoMode{STANDARD_WIDTH, STANDARD_HEIGHT, 32, DefaultRefreshHz()});
    theDisplay = SDL_AddVideoDisplay(&display, false);
    if (theDisplay == 0)
        return false;
    SDL_VideoDisplay *added = SDL_GetVideoDisplay(theDisplay);
    AddModes(added);
    SDL_zero(hintedMode);
    const SDL_DisplayMode *hinted = ParseVideoModeHint(added);
    if (hinted != nullptr) {
        hintedMode = *hinted;
        if (current.width == 0)
            MakeDesktopMode(added, hintedMode);
    }

    uint32_t settings = video::GetEncoderSettings();
    SDL_PropertiesID properties = SDL_GetDisplayProperties(theDisplay);
    SDL_SetBooleanProperty(properties, WIDESCREEN_PROPERTY, SDL_GetHintBoolean(WIDESCREEN_HINT, (settings & video::ENCODER_WIDESCREEN) != 0));
    SDL_SetBooleanProperty(properties, LETTERBOX_PROPERTY, (settings & video::ENCODER_LETTERBOX) != 0);
    SDL_SetStringProperty(properties, AV_PACK_PROPERTY, AvPackName());
    SDL_SetBooleanProperty(properties, INTERLACED_PROPERTY, IsInterlaced(added->desktop_mode.h));
    StartToasts();
    StartScreenKeyboard();
    return true;
}

// Changes the video output's mode, for SDL_SetWindowFullscreenMode and for leaving an exclusive full-screen mode.
bool SetDisplayMode(SDL_VideoDevice *, SDL_VideoDisplay *, SDL_DisplayMode *mode)
{
    return SetVideoMode(*mode);
}

void VideoQuit(SDL_VideoDevice *)
{
    // The mode stays; the keyboard's and the toast's images go.
    ResetScreenKeyboard();
    StopScreenKeyboard();
    StopToasts();
    theWindow = nullptr;
    theDisplay = 0;
}

// --- The window

// Why the last SDL_SetWindowSize did not change the window, empty when it did. SDL_SetWindowSize cannot fail through
// its driver, so SDL_SyncWindow reports it.
char refusedResize[256];

// The mode a new window gets: XODK_VIDEO_MODE's, else the one of the window's size (or 720p for windows at least that
// large), else the desktop mode. While the GPU shows frames the mode cannot change, so the window takes the current one.
SDL_DisplayMode ModeForNewWindow(const SDL_VideoDisplay *display, const SDL_Window *window)
{
    const SDL_DisplayMode &desktop = display->desktop_mode;
    video::VideoMode current = video::GetMode();
    if (IsGpuHoldingMode() && current.width != 0)
        return DisplayModeOf(current);
    if (hintedMode.w != 0)
        return hintedMode;
    int width = window->windowed.w;
    int height = window->windowed.h;
    const SDL_DisplayMode *sized = FindMode(display, width, height, desktop.format, RefreshHzOf(desktop));
    if (sized == nullptr && width * height >= HIGH_DEFINITION_WIDTH * HIGH_DEFINITION_HEIGHT)
        sized = FindMode(display, HIGH_DEFINITION_WIDTH, HIGH_DEFINITION_HEIGHT, desktop.format, RefreshHzOf(desktop));
    if (sized == nullptr && width * height < HIGH_DEFINITION_WIDTH * HIGH_DEFINITION_HEIGHT)
        sized = FindMode(display, STANDARD_WIDTH, STANDARD_HEIGHT, desktop.format, RefreshHzOf(desktop));
    return sized != nullptr ? *sized : desktop;
}

bool CreateWindow(SDL_VideoDevice *, SDL_Window *window, SDL_PropertiesID)
{
    if (theWindow != nullptr)
        return SDL_SetError("The console has one window: destroy the other first");
    SDL_VideoDisplay *display = SDL_GetVideoDisplay(theDisplay);
    if (display == nullptr)
        return SDL_SetError("The video output was not found");
    SDL_DisplayMode mode = ModeForNewWindow(display, window);
    if (!SetVideoMode(mode)) {
        mode = display->desktop_mode;
        if (!SetVideoMode(mode))
            return false;
    }
    MakeDesktopMode(display, mode);

    window->x = 0;
    window->y = 0;
    window->w = mode.w;
    window->h = mode.h;
    window->windowed = SDL_Rect{0, 0, mode.w, mode.h};
    window->flags &= ~SDL_WINDOW_RESIZABLE;
    window->flags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS | SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_ALWAYS_ON_TOP;
    // The one window always has the focus.
    SDL_SetMouseFocus(window);
    SDL_SetKeyboardFocus(window);
    theWindow = window;
    return true;
}

void DestroyWindow(SDL_VideoDevice *, SDL_Window *window)
{
    if (window != theWindow)
        return;
    ResetScreenKeyboard();
    theWindow = nullptr;
}

// The window is always full screen: leaving full screen (SDL_SetWindowFullscreen(false), or SDL's way out of a mode
// change that failed) fails, and leaves the window full screen at the desktop mode, which SDL has set again by then.
SDL_FullscreenResult SetWindowFullscreen(SDL_VideoDevice *, SDL_Window *window, SDL_VideoDisplay *display, SDL_FullscreenOp operation)
{
    if (operation != SDL_FULLSCREEN_OP_LEAVE)
        return SDL_FULLSCREEN_SUCCEEDED;
    window->windowed = SDL_Rect{0, 0, display->desktop_mode.w, display->desktop_mode.h};
    SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_RESIZED, display->desktop_mode.w, display->desktop_mode.h);
    if (!window->is_destroying)
        SDL_SetError("The console's window is always full screen");
    return SDL_FULLSCREEN_FAILED;
}

// Notes why SDL_SetWindowSize(width, height) left the window as it was (SDL's error now): SDL_SyncWindow returns false
// with it, and the debug output shows it, since SDL_SetWindowSize itself returns true.
void RefuseResize(int width, int height)
{
    SDL_snprintf(refusedResize, sizeof(refusedResize), "SDL_SetWindowSize(%d, %d) left the window as it was: %s", width, height, SDL_GetError());
    debug::output::Print("SDL video: %s\n", refusedResize);
    SDL_SetError("%s", refusedResize);
}

// SDL_SetWindowSize: the window takes the mode of the size asked for (keeping the depth, and the refresh if it can) as
// its desktop mode. In an exclusive full-screen mode the size follows that mode instead, as on other platforms. While
// the GPU shows frames the mode cannot change: the window keeps its size, and SDL_SyncWindow says why.
void SetWindowSize(SDL_VideoDevice *, SDL_Window *window)
{
    refusedResize[0] = '\0';
    SDL_VideoDisplay *display = SDL_GetVideoDisplay(theDisplay);
    if (display == nullptr || window->fullscreen_exclusive)
        return;
    const SDL_DisplayMode &desktop = display->desktop_mode;
    const SDL_DisplayMode *mode = FindMode(display, window->pending.w, window->pending.h, desktop.format, RefreshHzOf(desktop));
    if (mode == nullptr)
        mode = FindMode(display, window->pending.w, window->pending.h, desktop.format, 0);
    if (mode == nullptr) {
        SDL_SetError("The console has no %dx%d mode", window->pending.w, window->pending.h);
        RefuseResize(window->pending.w, window->pending.h);
        return;
    }
    SDL_DisplayMode chosen = *mode;
    if (!SetVideoMode(chosen)) {
        RefuseResize(window->pending.w, window->pending.h);
        return;
    }
    MakeDesktopMode(display, chosen);
    window->windowed = SDL_Rect{0, 0, chosen.w, chosen.h};
    SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_RESIZED, chosen.w, chosen.h);
}

// SDL_SyncWindow: every change is done when its call returns, so this only says whether the last SDL_SetWindowSize was
// refused, and why (SDL_GetError).
bool SyncWindow(SDL_VideoDevice *, SDL_Window *)
{
    if (refusedResize[0] == '\0')
        return true;
    return SDL_SetError("%s", refusedResize);
}

void DeleteDevice(SDL_VideoDevice *device)
{
    SDL_free(device);
}

// Input comes through the joystick backend. The on-screen keyboard takes the pads' reports while it is shown, and while
// it is hidden watches its toggle button in them without taking them; it runs before SDL's joystick update in the
// same pump, so the report with the press that shows it is taken before the joysticks see it.
void PumpEvents(SDL_VideoDevice *)
{
    PumpScreenKeyboard();
    PumpToast();
}

// --- The window's surface

// A window has a surface or a renderer, not both (SDL's rule; the renderer draws into the same video framebuffer).
bool CreateWindowFramebuffer(SDL_VideoDevice *, SDL_Window *window, SDL_PixelFormat *format, void **pixels, int *pitch)
{
    if (SDL_GetRenderer(window) != nullptr)
        return SDL_SetError("The window has a renderer: destroy it before using the window's surface");
    SDL_PixelFormat surfaceFormat = FormatOfDepth(video::GetMode().bitsPerPixel);
    int width;
    int height;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    SDL_Surface *surface = SDL_CreateSurface(width, height, surfaceFormat);
    if (surface == nullptr)
        return false;
    SDL_SetSurfaceProperty(SDL_GetWindowProperties(window), SURFACE_PROPERTY, surface);
    *format = surfaceFormat;
    *pixels = surface->pixels;
    *pitch = surface->pitch;
    return true;
}

// Copies the changed rectangles of the window's surface to the screen (converting them when the mode's depth changed
// since the surface was made), then draws the on-screen keyboard and the toast over them.
bool UpdateWindowFramebuffer(SDL_VideoDevice *, SDL_Window *window, const SDL_Rect *rectangles, int count)
{
    auto *surface = static_cast<SDL_Surface *>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SURFACE_PROPERTY, nullptr));
    if (surface == nullptr)
        return SDL_SetError("The window has no surface");
    SDL_Surface *screen = WrapScreen();
    if (screen == nullptr)
        return SDL_SetError("There is no video mode");
    for (int index = 0; index < count; index++) {
        SDL_Rect rectangle = rectangles[index];
        SDL_Rect destination = rectangle;
        SDL_BlitSurface(surface, &rectangle, screen, &destination);
    }
    DrawScreenKeyboardOver(screen);
    DrawToastOver(screen);
    FlushScreen();
    SDL_DestroySurface(screen);
    return true;
}

void DestroyWindowFramebuffer(SDL_VideoDevice *, SDL_Window *window)
{
    SDL_ClearProperty(SDL_GetWindowProperties(window), SURFACE_PROPERTY);
}

// SDL_GL_LoadLibrary's callback when OpenGL is not linked into the title (sdl_video.h, xodk_sdl_install_opengl).
bool ReportOpenGlNotLinked(SDL_VideoDevice *, const char *)
{
    return SDL_SetError("OpenGL is not linked into this title: call OpenGL in its code, or set XODK_SDL_OPENGL := yes in its Makefile");
}

SDL_VideoDevice *CreateDevice()
{
    auto *device = static_cast<SDL_VideoDevice *>(SDL_calloc(1, sizeof(SDL_VideoDevice)));
    if (device == nullptr)
        return nullptr;
    device->VideoInit = VideoInit;
    device->VideoQuit = VideoQuit;
    device->SetDisplayMode = SetDisplayMode;
    device->CreateSDLWindow = CreateWindow;
    device->DestroyWindow = DestroyWindow;
    device->SetWindowFullscreen = SetWindowFullscreen;
    device->SetWindowSize = SetWindowSize;
    device->SyncWindow = SyncWindow;
    device->PumpEvents = PumpEvents;
    device->CreateWindowFramebuffer = CreateWindowFramebuffer;
    device->UpdateWindowFramebuffer = UpdateWindowFramebuffer;
    device->DestroyWindowFramebuffer = DestroyWindowFramebuffer;
    device->HasScreenKeyboardSupport = HasScreenKeyboardSupport;
    device->ShowScreenKeyboard = ShowScreenKeyboard;
    device->HideScreenKeyboard = HideScreenKeyboard;
    device->SetTextInputProperties = SetScreenKeyboardProperties;
    if (xodk_sdl_install_opengl != nullptr)
        xodk_sdl_install_opengl(device);
    else
        device->GL_LoadLibrary = ReportOpenGlNotLinked;
    device->device_caps = VIDEO_DEVICE_CAPS_FULLSCREEN_ONLY;
    device->free = DeleteDevice;
    return device;
}

}  // namespace

void RecordContextColorDepth(const video::VideoMode &modeBeforeContext)
{
    video::VideoMode current = video::GetMode();
    if (current.bitsPerPixel >= modeBeforeContext.bitsPerPixel)
        return;
    contextLoweredMode = current;
    depthBeforeContext = modeBeforeContext.bitsPerPixel;
}

bool RedrawWindowSurface()
{
    if (theWindow == nullptr)
        return false;
    auto *surface = static_cast<SDL_Surface *>(SDL_GetPointerProperty(SDL_GetWindowProperties(theWindow), SURFACE_PROPERTY, nullptr));
    if (surface == nullptr)
        return false;
    SDL_Rect whole{0, 0, surface->w, surface->h};
    return UpdateWindowFramebuffer(nullptr, theWindow, &whole, 1);
}

}  // namespace xodk::graphics::sdl

// Takes the dummy driver's place in SDL's driver list. Message boxes go through the bootstrap, so they work before and
// without SDL's video.
extern "C" VideoBootStrap DUMMY_bootstrap = {
    .name = "xodk_video",
    .desc = "SDL XODK video driver",
    .create = xodk::graphics::sdl::CreateDevice,
    .ShowMessageBox = xodk::graphics::sdl::ShowMessageBox,
    .is_preferred = true,
};
