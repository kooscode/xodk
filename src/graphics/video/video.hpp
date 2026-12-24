// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2005 Robin Mulloy
// SPDX-FileCopyrightText: 2006 Tom Burns
// SPDX-FileCopyrightText: 2006 Richard Osborne
// SPDX-FileCopyrightText: 2017-2021 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2020 Jannik Vogel
// SPDX-FileCopyrightText: 2022 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The video output: choosing a display mode among those the console's AV cable and region allow, the framebuffer the
// display scans out, the TV encoder's filters, the gamma ramp, and waiting for the vertical blank. The C API is
// <xodk/graphics/video.h>.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace xodk::graphics::video {

// A display mode. bitsPerPixel is 15 (A1R5G5B5), 16 (R5G6B5) or 32 (A8R8G8B8).
struct VideoMode {
    int width;
    int height;
    int bitsPerPixel;
    int refreshHz;
};

// For SetMode and NextMode: the console's own setting (60 Hz outside PAL; PAL's 50 or 60 Hz setting), and 32 bits a
// pixel.
inline constexpr int DEFAULT_REFRESH_HZ = 0;
inline constexpr int DEFAULT_BITS_PER_PIXEL = 0;

// One entry of the gamma ramp, which maps each 8-bit colour value to the one sent to the display.
struct GammaRampEntry {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
};

inline constexpr size_t GAMMA_RAMP_ENTRIES = 256;

// Where NextMode is in the list of modes; starts at the first.
struct ModeListPosition {
    size_t next = 0;
};

// The TV encoder's settings word as the EEPROM and AV pack give it: the AV pack in bits 0-7, the TV standard in
// bits 8-15, and the HDTV and refresh flags below.
inline constexpr uint32_t ENCODER_AV_PACK = 0x000000FF;
inline constexpr uint32_t ENCODER_STANDARD = 0x0000FF00;
inline constexpr uint32_t ENCODER_WIDESCREEN = 0x00010000;
inline constexpr uint32_t ENCODER_720P = 0x00020000;
inline constexpr uint32_t ENCODER_1080I = 0x00040000;
inline constexpr uint32_t ENCODER_480P = 0x00080000;
inline constexpr uint32_t ENCODER_LETTERBOX = 0x00100000;
inline constexpr uint32_t ENCODER_60HZ = 0x00400000;
inline constexpr uint32_t ENCODER_50HZ = 0x00800000;

// The AV pack (the cable) plugged into the console, from the encoder settings' AV_PACK field.
enum class AvPack : uint32_t {
    NONE = 0,
    COMPOSITE = 1,  // the standard AV cable
    RF = 2,
    SCART = 3,
    COMPONENT = 4,  // the high definition AV pack
    VGA = 5,
    S_VIDEO = 6,
};

// The AV pack plugged in (NONE for none or one the console does not know).
[[nodiscard]] AvPack GetAvPack();

// The name of an AV pack ("Composite", "RF", "SCART", "Component", "VGA", "S-Video"; "None").
[[nodiscard]] const char *DescribeAvPack(AvPack pack);

// What the new framebuffer of SetMode starts with.
enum class StartPicture : uint8_t {
    BLACK,  // black
    KEEP,   // a copy of the picture on screen (a splash the kernel or the title left) when it has the mode's pitch and depth; else black
};

// Sets the display mode with the given size, depth and refresh (DEFAULT_... for the console's), with a new framebuffer
// (black, or the picture on screen), a linear gamma ramp and the default filters. When the screen already shows a picture
// with the mode's pitch and depth, the video output stays on: the kernel only switches the framebuffer when the mode is the
// one it shows, so a TV or an HDMI adapter keeps its picture. Returns false when the AV cable and region do not allow
// the mode; the mode is then unset.
[[nodiscard]] bool SetMode(int width, int height, int bitsPerPixel, int refreshHz, StartPicture picture = StartPicture::BLACK);

// The display mode SetMode set (all zeros before one).
[[nodiscard]] VideoMode GetMode();

// The next mode from position on that the AV cable and region allow at bitsPerPixel and refreshHz (DEFAULT_... for
// the console's); false when there are no more.
[[nodiscard]] bool NextMode(ModeListPosition &position, int bitsPerPixel, int refreshHz, VideoMode *mode);

// Whether mode (one NextMode listed, or GetMode's) is shown progressively on this console's AV pack and settings: 720p,
// the VGA modes, and the 480-line modes on the high definition AV pack of an NTSC console with 480p on. False for the
// interlaced ones (480 lines on every other AV pack, on a PAL console or with 480p off; 1080i) and for a mode the
// console does not offer.
[[nodiscard]] bool IsProgressive(const VideoMode &mode);

// The TV encoder's settings word (ENCODER_...).
[[nodiscard]] uint32_t GetEncoderSettings();

// The kernel's AV mode SetMode passed to AvSetDisplayMode (0 before one).
[[nodiscard]] uint32_t GetAvMode();

// The framebuffer the display scans out, or the mode's once the GPU shows its own (made again after ReleaseFramebuffer;
// null when that cannot be done, in a DPC, or there is no memory). Its lines are packed: the pitch is the mode's width
// times its bytes a pixel, in every mode.
[[nodiscard]] uint8_t *GetFramebuffer();

// Keeps the mode's framebuffer from being freed while it lives (by ReleaseFramebuffer, or by SetMode, which waits for it),
// for drawing into it from a thread other than the one that swaps or sets modes (the debug screen does, from a test's
// status thread, say): Pixels is GetFramebuffer's buffer (null as GetFramebuffer gives it) and Mode the mode it was made
// for, read together.
class FramebufferUse {
public:
    FramebufferUse();
    ~FramebufferUse();
    FramebufferUse(const FramebufferUse &) = delete;
    FramebufferUse &operator=(const FramebufferUse &) = delete;

    [[nodiscard]] uint8_t *Pixels() const
    {
        return pixels;
    }

    [[nodiscard]] VideoMode Mode() const
    {
        return mode;
    }

private:
    uint8_t *pixels = nullptr;
    VideoMode mode{};
};

// Makes the display scan out framebuffer, which must be in contiguous memory below 2 GB.
void SetFramebuffer(uint8_t *framebuffer);

// Gives the mode's framebuffer back to the system while the display shows other buffers (the GPU's: an OpenGL context
// releases it, 1.2 MB at 640 x 480, 3.5 MB at 720p and 7.9 MB at 1080i at 32 bits a pixel). GetFramebuffer makes a new,
// black one when it is next called (by the debug screen, or the GPU's shutdown showing it again). Does nothing while the
// display scans it out (a picture kept until the GPU's first frame) or a FramebufferUse holds it, and returns false
// then, to be called again later; nothing to do when a title's own framebuffer (SetFramebuffer) is set.
bool ReleaseFramebuffer();

// Makes the processor's writes to the framebuffer (write-combined memory) reach it.
void FlushFramebuffer();

// The TV encoder's flicker filter, 0 (off) to 7; after SetMode 5 for interlaced modes, 0 for progressive ones.
void SetFlickerFilter(int level);

// The TV encoder's soften filter; off after SetMode.
void SetSoftenFilter(bool enabled);

// Turns the video output on or off.
void SetOutputEnabled(bool enabled);

// Replaces entries.size() entries of the gamma ramp from first on (first + entries.size() <= GAMMA_RAMP_ENTRIES).
void SetGammaRamp(size_t first, std::span<const GammaRampEntry> entries);

// Waits for the next vertical blank. Returns at once when another driver has the vertical blank interrupt.
void WaitForVerticalBlank();

// The last frame the previous title (or a dashboard, or the boot animation) left on screen when it started this one:
// its pixels in contiguous memory, at bitsPerPixel 15 (A1R5G5B5), 16 (R5G6B5) or 32 (A8R8G8B8).
struct PreviousTitleFrame {
    const uint8_t *pixels;
    uint32_t pitch;
    int width;
    int height;
    int bitsPerPixel;
};

// Takes the previous title's last frame, to fade or blend from it (copy it into a texture). Call it before SetMode
// (and before SDL makes a window), which otherwise frees it. The pixels stay valid until ReleasePreviousTitleFrame.
// False when the previous title left none. XODK titles leave their last frame for the next one when they start another
// title or the dashboard.
[[nodiscard]] bool TakePreviousTitleFrame(PreviousTitleFrame *picture);

// Frees the frame TakePreviousTitleFrame took, once the title no longer shows or reads it.
void ReleasePreviousTitleFrame();

}  // namespace xodk::graphics::video
