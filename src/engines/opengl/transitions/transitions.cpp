// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The transitions (transitions.hpp): the old and new screens in render targets the title draws into (framebuffer
// objects), and the effect drawn from the two into the window, in a state of its own (state/own_state.h): GL_QUADS of
// client arrays (positions, texture coordinates and colour bytes, the colour's alpha blending each piece over what is
// behind it), or point sprites whose colour comes from their texel of a screen on a second texture unit. Effects that
// move pieces of a screen (tiles, specks, grid corners) work them out on the processor each frame from the progress
// alone, so any frame can be drawn in any order, at any length. Nothing is read back from the GPU.

#include <xodk/graphics/gl/transitions.hpp>

#include "engines/opengl/state/own_state.h"

#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <numbers>
#include <vector>
#include <xodk/debug/output.hpp>

namespace xodk::graphics::gl {

namespace {

// A screen in a texture and how its texels lie on the screen: the share of the texture it fills, and whether its
// first row is the screen's top (uploaded pixels) or its bottom (render targets, as GL counts rows).
struct ScreenTexture {
    GLuint texture = 0;
    float uExtent = 1.0f;
    float vExtent = 1.0f;
    bool topRowFirst = false;
};

// A render target: its texture and the framebuffer object that draws into it.
struct Target {
    ScreenTexture screen;
    GLuint framebuffer = 0;
    int width = 0;
    int height = 0;
};

// A corner of a quad: its place on the screen in pixels from the top left, its texture coordinates and its colour.
struct Corner {
    float x;
    float y;
    float u;
    float v;
    uint8_t color[4];
};

// A corner of a solid in perspective: its place on the screen in pixels times w, and w (the distance from the eye in
// units of the screen's own), so that GL divides by w itself and textures stay in perspective; its texture coordinates
// and its colour.
struct SolidCorner {
    float x;
    float y;
    float z;
    float w;
    float u;
    float v;
    uint8_t color[4];
};

// A point sprite: its centre on the screen, its texel of a screen (on texture unit 1) and its colour.
struct Speck {
    float x;
    float y;
    float u;
    float v;
    uint8_t color[4];
};

// A corner of a soft patch: its place on the screen, its coordinates in the soft spot (unit 0) and in a screen (unit 1),
// and its colour.
struct PatchCorner {
    float x;
    float y;
    float spotU;
    float spotV;
    float u;
    float v;
    uint8_t color[4];
};

}  // namespace

struct Transition {
    Target oldTarget;
    Target newTarget;
    // The small screen PIXELATE blows up into blocks: half the screen's size.
    Target blocks;
    // The depth buffer the old and new targets share.
    GLuint depth = 0;
    // The previous title's frame, when it is the old screen (SetOldScreenFromPreviousTitle).
    ScreenTexture previousTitle;
    bool oldIsPreviousTitle = false;
    // The soft round spot each point sprite is drawn with.
    GLuint spot = 0;
    int width = 0;
    int height = 0;
    // The screens the effect being drawn reads.
    ScreenTexture oldScreen;
    ScreenTexture newScreen;
    // The quads and point sprites of the draw being built, kept from one frame to the next so that a frame rarely
    // allocates.
    std::vector<Corner> corners;
    std::vector<Speck> specks;
    std::vector<Speck> glows;
    std::vector<PatchCorner> patches;
    std::vector<SolidCorner> solids;
    // Mixed into every random choice of the effects: new for each transition (BeginOldScreen,
    // SetOldScreenFromPreviousTitle), so no two look the same, and fixed while it plays, so any frame can be drawn again.
    uint32_t seed = 0;
    // The title's state while the transition draws.
    std::unique_ptr<State> saved;
};

namespace {

// --- Drawing pieces of screens

constexpr float PI = std::numbers::pi_v<float>;

float Ease(float progress)
{
    float clamped = std::clamp(progress, 0.0f, 1.0f);
    return clamped * clamped * (3.0f - 2.0f * clamped);
}

uint8_t ColorByte(float value)
{
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

// A corner at screen point (x, y) showing the screen's texel at screen point (sourceX, sourceY), the screen stretched
// over the whole screen, with a grey level (brightness) and an alpha.
Corner ScreenCorner(const Transition &transition, const ScreenTexture &screen, float x, float y, float sourceX, float sourceY, float brightness,
                     float alpha)
{
    float across = sourceX / static_cast<float>(transition.width);
    float down = sourceY / static_cast<float>(transition.height);
    float v = screen.topRowFirst ? down : 1.0f - down;
    uint8_t grey = ColorByte(brightness);
    return Corner{x, y, across * screen.uExtent, v * screen.vExtent, {grey, grey, grey, ColorByte(alpha)}};
}

// The part of the screen under the screen rectangle (left, top)-(right, bottom), drawn there.
void AddRectangle(Transition &transition, const ScreenTexture &screen, float left, float top, float right, float bottom, float brightness, float alpha)
{
    transition.corners.push_back(ScreenCorner(transition, screen, left, top, left, top, brightness, alpha));
    transition.corners.push_back(ScreenCorner(transition, screen, right, top, right, top, brightness, alpha));
    transition.corners.push_back(ScreenCorner(transition, screen, right, bottom, right, bottom, brightness, alpha));
    transition.corners.push_back(ScreenCorner(transition, screen, left, bottom, left, bottom, brightness, alpha));
}

// The whole screen moved by (offsetX, offsetY).
void AddWholeScreen(Transition &transition, const ScreenTexture &screen, float offsetX, float offsetY, float brightness, float alpha)
{
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    transition.corners.push_back(ScreenCorner(transition, screen, offsetX, offsetY, 0.0f, 0.0f, brightness, alpha));
    transition.corners.push_back(ScreenCorner(transition, screen, offsetX + width, offsetY, width, 0.0f, brightness, alpha));
    transition.corners.push_back(ScreenCorner(transition, screen, offsetX + width, offsetY + height, width, height, brightness, alpha));
    transition.corners.push_back(ScreenCorner(transition, screen, offsetX, offsetY + height, 0.0f, height, brightness, alpha));
}

// Draws the quads built so far from screen, blended by their alpha, and empties the list.
void DrawCorners(Transition &transition, const ScreenTexture &screen, GLint filter = GL_LINEAR)
{
    if (transition.corners.empty())
        return;
    glBindTexture(GL_TEXTURE_2D, screen.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    const Corner *corners = transition.corners.data();
    glVertexPointer(2, GL_FLOAT, sizeof(Corner), &corners->x);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Corner), &corners->u);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Corner), corners->color);
    glDrawArrays(GL_QUADS, 0, static_cast<GLsizei>(transition.corners.size()));
    transition.corners.clear();
}

// The seed of the transition being drawn (Transition::seed), set by DrawTransition.
uint32_t drawingSeed = 0;

// A number from 0 to 1 that stays the same for the same index and salt (a hash) within a transition, for the pieces'
// random paths.
float Random(uint32_t index, uint32_t salt)
{
    uint32_t value = index * 0x9E3779B1u ^ salt * 0x85EBCA77u ^ drawingSeed * 0xC2B2AE3Du;
    value ^= value >> 15;
    value *= 0x2C1B3C6Du;
    value ^= value >> 12;
    value *= 0x297A2D39u;
    value ^= value >> 15;
    return static_cast<float>(value & 0xFFFFFF) / static_cast<float>(0xFFFFFF);
}

// Smooth noise from 0 to 1 at (x, y) in units of the noise's cells: hashed corners blended with a smooth step.
float SmoothNoise(float x, float y, uint32_t salt)
{
    float cellX = std::floor(x);
    float cellY = std::floor(y);
    float fractionX = x - cellX;
    float fractionY = y - cellY;
    fractionX = fractionX * fractionX * (3.0f - 2.0f * fractionX);
    fractionY = fractionY * fractionY * (3.0f - 2.0f * fractionY);
    auto corner = [&](float offsetX, float offsetY) {
        auto index = static_cast<uint32_t>(static_cast<int32_t>(cellX + offsetX) * 7919 + static_cast<int32_t>(cellY + offsetY) * 104729);
        return Random(index, salt);
    };
    float top = corner(0.0f, 0.0f) + (corner(1.0f, 0.0f) - corner(0.0f, 0.0f)) * fractionX;
    float bottom = corner(0.0f, 1.0f) + (corner(1.0f, 1.0f) - corner(0.0f, 1.0f)) * fractionX;
    return top + (bottom - top) * fractionY;
}

// sin(angle), within a thousandth, for angles from -pi to pi: the specks call it thousands of times a frame, where the
// C library's is far slower on the console.
float QuickSine(float angle)
{
    float rough = 4.0f / PI * angle - 4.0f / (PI * PI) * angle * std::fabs(angle);
    return 0.225f * (rough * std::fabs(rough) - rough) + rough;
}

// angle brought into -pi to pi.
float WrapAngle(float angle)
{
    float turns = angle / (2.0f * PI);
    return angle - 2.0f * PI * static_cast<float>(static_cast<int>(turns + (turns >= 0.0f ? 0.5f : -0.5f)));
}

// A speck at screen point (x, y) showing the screen's texel at screen point (sourceX, sourceY), with a grey level and an
// alpha.
Speck ScreenSpeck(const Transition &transition, const ScreenTexture &screen, float x, float y, float sourceX, float sourceY, float brightness, float alpha)
{
    Corner corner = ScreenCorner(transition, screen, x, y, sourceX, sourceY, brightness, alpha);
    return Speck{x, y, corner.u, corner.v, {corner.color[0], corner.color[1], corner.color[2], corner.color[3]}};
}

// Draws specks as point sprites of size pixels: the soft spot on unit 0, each speck's texel of screen on unit 1; added
// to what is behind them (additive) or blended over it. Empties the list.
void DrawSpecks(Transition &transition, std::vector<Speck> &list, const ScreenTexture &screen, float size, bool additive)
{
    if (list.empty())
        return;
    const Speck *specks = list.data();
    glBlendFunc(GL_SRC_ALPHA, additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, transition.spot);
    glTexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, GL_TRUE);
    glEnable(GL_POINT_SPRITE);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, screen.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glClientActiveTexture(GL_TEXTURE1);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Speck), &specks->u);
    glClientActiveTexture(GL_TEXTURE0);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glPointSize(std::clamp(size, 1.0f, 63.0f));
    glVertexPointer(2, GL_FLOAT, sizeof(Speck), &specks->x);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Speck), specks->color);
    glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(list.size()));
    list.clear();
    // Back to the quads' set-up: one texture on unit 0 with its coordinates, blended over.
    glDisable(GL_TEXTURE_2D);
    glClientActiveTexture(GL_TEXTURE1);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glClientActiveTexture(GL_TEXTURE0);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_POINT_SPRITE);
    glTexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, GL_FALSE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

// The whole screen in one colour (0 to 1 each), added to what is behind it: the white of an overload, a flash.
void AddLight(Transition &transition, float level)
{
    if (level <= 0.0f)
        return;
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    uint8_t value = ColorByte(level);
    const Corner corners[4] = {{0.0f, 0.0f, 0.0f, 0.0f, {value, value, value, 255}},
                               {width, 0.0f, 0.0f, 0.0f, {value, value, value, 255}},
                               {width, height, 0.0f, 0.0f, {value, value, value, 255}},
                               {0.0f, height, 0.0f, 0.0f, {value, value, value, 255}}};
    glDisable(GL_TEXTURE_2D);
    glBlendFunc(GL_ONE, GL_ONE);
    glVertexPointer(2, GL_FLOAT, sizeof(Corner), &corners->x);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Corner), corners->color);
    glDrawArrays(GL_QUADS, 0, 4);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_TEXTURE_2D);
}

// --- Fades, wipes and slides

void DrawFadeThroughBlack(Transition &transition, float progress)
{
    float eased = Ease(progress);
    if (eased < 0.5f) {
        AddWholeScreen(transition, transition.oldScreen, 0.0f, 0.0f, 1.0f - eased * 2.0f, 1.0f);
        DrawCorners(transition, transition.oldScreen);
    } else {
        AddWholeScreen(transition, transition.newScreen, 0.0f, 0.0f, eased * 2.0f - 1.0f, 1.0f);
        DrawCorners(transition, transition.newScreen);
    }
}

void DrawCrossfade(Transition &transition, float progress)
{
    AddWholeScreen(transition, transition.oldScreen, 0.0f, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, transition.oldScreen);
    AddWholeScreen(transition, transition.newScreen, 0.0f, 0.0f, 1.0f, Ease(progress));
    DrawCorners(transition, transition.newScreen);
}

// The new screen under the old one, whose covered part shrinks towards one side behind a soft edge: horizontal for
// an edge moving across the screen, towardsStart for one moving towards x or y 0.
void DrawWipe(Transition &transition, float progress, bool horizontal, bool towardsStart)
{
    AddWholeScreen(transition, transition.newScreen, 0.0f, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, transition.newScreen);
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float length = horizontal ? width : height;
    float soft = length / 12.0f;
    // The edge's place along the wipe, measured from where the old screen stays longest.
    float edge = (length + soft) - Ease(progress) * (length + 2.0f * soft);
    float opaqueEnd = std::max(edge - soft, 0.0f);
    // Along the wipe from the side the old screen keeps: a band of the old screen from start to end, its alpha
    // going from startAlpha to endAlpha.
    auto addBand = [&](float start, float end, float startAlpha, float endAlpha) {
        if (end <= start)
            return;
        float first = towardsStart ? start : length - start;
        float second = towardsStart ? end : length - end;
        const ScreenTexture &screen = transition.oldScreen;
        if (horizontal) {
            transition.corners.push_back(ScreenCorner(transition, screen, first, 0.0f, first, 0.0f, 1.0f, startAlpha));
            transition.corners.push_back(ScreenCorner(transition, screen, second, 0.0f, second, 0.0f, 1.0f, endAlpha));
            transition.corners.push_back(ScreenCorner(transition, screen, second, height, second, height, 1.0f, endAlpha));
            transition.corners.push_back(ScreenCorner(transition, screen, first, height, first, height, 1.0f, startAlpha));
        } else {
            transition.corners.push_back(ScreenCorner(transition, screen, 0.0f, first, 0.0f, first, 1.0f, startAlpha));
            transition.corners.push_back(ScreenCorner(transition, screen, width, first, width, first, 1.0f, startAlpha));
            transition.corners.push_back(ScreenCorner(transition, screen, width, second, width, second, 1.0f, endAlpha));
            transition.corners.push_back(ScreenCorner(transition, screen, 0.0f, second, 0.0f, second, 1.0f, endAlpha));
        }
    };
    addBand(0.0f, opaqueEnd, 1.0f, 1.0f);
    float bandStart = std::max(edge - soft, 0.0f);
    float bandEnd = std::min(edge, length);
    if (bandEnd > bandStart) {
        float startAlpha = (edge - bandStart) / soft;
        float endAlpha = (edge - bandEnd) / soft;
        addBand(bandStart, bandEnd, startAlpha, endAlpha);
    }
    DrawCorners(transition, transition.oldScreen);
}

void DrawSlideLeft(Transition &transition, float progress)
{
    float offset = -Ease(progress) * static_cast<float>(transition.width);
    AddWholeScreen(transition, transition.oldScreen, offset, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, transition.oldScreen);
    AddWholeScreen(transition, transition.newScreen, offset + static_cast<float>(transition.width), 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, transition.newScreen);
}

// --- Melt

// The old screen oozes down off the screen like something thick and molten, uncovering the new screen behind it. It is
// cut into narrow strips whose start follows smooth noise across the screen (broad waves, narrow drips running far ahead
// of them, and a little of each strip's own), so the front hangs down in long streaks. Each strip falls under gravity,
// its bottom faster than its top, so the picture stretches downwards as it goes; the last strip's top leaves the screen
// at progress 1. The noise comes from the transition's seed: each melt runs differently.
constexpr float MELT_STRIP_PIXELS_AT_640 = 2.0f;
constexpr float MELT_LONGEST_DELAY = 0.55f;
constexpr float MELT_TOP_SHARE = 0.2f;  // how far a strip's top falls for each pixel its bottom falls
constexpr int MELT_STRIP_PIECES = 6;    // the stretched strip bends: pieces down it
constexpr float MELT_WAVE_PIXELS_AT_640 = 170.0f;
constexpr float MELT_DRIP_PIXELS_AT_640 = 9.0f;
constexpr float MELT_STREAK_PIXELS_AT_640 = 3.0f;

void DrawMelt(Transition &transition, float progress)
{
    AddWholeScreen(transition, transition.newScreen, 0.0f, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, transition.newScreen);
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float scale = width / 640.0f;
    float stripWidth = std::max(std::round(MELT_STRIP_PIXELS_AT_640 * scale), 1.0f);
    int strips = static_cast<int>(std::ceil(width / stripWidth));
    float fallTime = 1.0f - MELT_LONGEST_DELAY;
    // The fall a strip's bottom needs for its top to leave the screen.
    float longestFall = height / MELT_TOP_SHARE;
    const ScreenTexture &screen = transition.oldScreen;
    for (int strip = 0; strip < strips; strip++) {
        float left = static_cast<float>(strip) * stripWidth;
        float right = std::min(left + stripWidth, width);
        float middle = (left + right) / 2.0f;
        float wave = SmoothNoise(middle / (MELT_WAVE_PIXELS_AT_640 * scale), 0.0f, 1);
        float drip = SmoothNoise(middle / (MELT_DRIP_PIXELS_AT_640 * scale), 7.0f, 2);
        float streak = SmoothNoise(middle / (MELT_STREAK_PIXELS_AT_640 * scale), 13.0f, 3);
        // Drips run far ahead of the wave they hang from: few, pointed, long.
        float lead = std::clamp(0.4f * wave + 0.5f * drip * drip * drip + 0.1f * streak, 0.0f, 1.0f);
        float start = MELT_LONGEST_DELAY * (1.0f - lead);
        float time = std::clamp((progress - start) / fallTime, 0.0f, 1.0f);
        float fall = longestFall * time * time;
        if (fall * MELT_TOP_SHARE >= height)
            continue;
        // Down the strip, a source row's fall grows from the top's share at the top to the whole fall at the bottom,
        // faster near the bottom, as a thick liquid's leading edge sags.
        auto fallen = [&](float sourceY) {
            float down = sourceY / height;
            return sourceY + fall * (MELT_TOP_SHARE + (1.0f - MELT_TOP_SHARE) * down * down);
        };
        int pieces = fall > 0.0f ? MELT_STRIP_PIECES : 1;
        for (int piece = 0; piece < pieces; piece++) {
            float sourceTop = height * static_cast<float>(piece) / static_cast<float>(pieces);
            float sourceBottom = height * static_cast<float>(piece + 1) / static_cast<float>(pieces);
            float top = fallen(sourceTop);
            if (top >= height)
                break;
            float bottom = fallen(sourceBottom);
            transition.corners.push_back(ScreenCorner(transition, screen, left, top, left, sourceTop, 1.0f, 1.0f));
            transition.corners.push_back(ScreenCorner(transition, screen, right, top, right, sourceTop, 1.0f, 1.0f));
            transition.corners.push_back(ScreenCorner(transition, screen, right, bottom, right, sourceBottom, 1.0f, 1.0f));
            transition.corners.push_back(ScreenCorner(transition, screen, left, bottom, left, sourceBottom, 1.0f, 1.0f));
        }
    }
    DrawCorners(transition, screen);
}

// --- Flip

// The old screen is the front of a thin slab with rounded grey sides, the new screen its back. The slab turns half a
// turn about the screen's upright centre line, moving away from the eye on the way so its near side stays on screen,
// and ends face on, filling the screen with the new one. Seen in perspective from where the slab at rest fills the
// screen; only the faces and side strips turned towards the eye are drawn (the slab is convex), so no depth buffer.
constexpr float FLIP_THICKNESS = 1.0f / 36.0f;  // of the screen's width
constexpr float FLIP_EYE_DISTANCE = 1.0f;       // of the screen's width, from the slab at rest
constexpr float FLIP_MOVE_BACK = 0.55f;         // of the screen's width, half way through the turn
constexpr int FLIP_SIDE_STRIPS = 10;
constexpr float FLIP_SIDE_GREY = 0.62f;

// A point of the slab (x across, y down, z away from the eye, from its centre) turned by the angle's cosine and sine
// and seen from the eye.
struct FlipView {
    float halfWidth;
    float halfHeight;
    float cosine;
    float sine;
    float distance;
    float focal;

    // The point turned, in the eye's coordinates (z: distance from the eye).
    void Turn(float x, float z, float &turnedX, float &turnedZ) const
    {
        turnedX = x * cosine + z * sine;
        turnedZ = -x * sine + z * cosine + distance;
    }

    SolidCorner Corner(float x, float y, float z, float u, float v, uint8_t grey) const
    {
        float turnedX = 0.0f;
        float turnedZ = 0.0f;
        Turn(x, z, turnedX, turnedZ);
        float w = turnedZ / focal;
        return SolidCorner{(halfWidth + turnedX / w) * w, (halfHeight + y / w) * w, 0.0f, w, u, v, {grey, grey, grey, 255}};
    }

    // Whether a part of the slab at (x, z) with the outward normal (normalX, normalZ) faces the eye, and how squarely
    // (0 edge on, 1 face on).
    float Facing(float x, float z, float normalX, float normalZ) const
    {
        float turnedX = 0.0f;
        float turnedZ = 0.0f;
        Turn(x, z, turnedX, turnedZ);
        float turnedNormalX = normalX * cosine + normalZ * sine;
        float turnedNormalZ = -normalX * sine + normalZ * cosine;
        float length = std::sqrt(turnedX * turnedX + turnedZ * turnedZ);
        return -(turnedNormalX * turnedX + turnedNormalZ * turnedZ) / length;
    }
};

void DrawSolids(Transition &transition, const ScreenTexture *screen)
{
    if (transition.solids.empty())
        return;
    if (screen != nullptr) {
        glBindTexture(GL_TEXTURE_2D, screen->texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    } else {
        glDisable(GL_TEXTURE_2D);
    }
    const SolidCorner *corners = transition.solids.data();
    glVertexPointer(4, GL_FLOAT, sizeof(SolidCorner), &corners->x);
    glTexCoordPointer(2, GL_FLOAT, sizeof(SolidCorner), &corners->u);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(SolidCorner), corners->color);
    glDrawArrays(GL_QUADS, 0, static_cast<GLsizei>(transition.solids.size()));
    transition.solids.clear();
    if (screen == nullptr)
        glEnable(GL_TEXTURE_2D);
}

void DrawFlip(Transition &transition, float progress)
{
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float angle = PI * Ease(progress);
    float radius = width * FLIP_THICKNESS / 2.0f;
    FlipView view{width / 2.0f, height / 2.0f, std::cos(angle), std::sin(angle), 0.0f, 0.0f};
    // At rest the front face lies where the screen is: a pixel of it is a pixel of the screen.
    view.focal = width * FLIP_EYE_DISTANCE;
    view.distance = view.focal + radius + width * FLIP_MOVE_BACK * std::sin(angle);
    float top = -height / 2.0f;
    float bottom = height / 2.0f;
    float left = -width / 2.0f;
    float right = width / 2.0f;

    // The face turned towards the eye, a little darker as it turns away: the old screen in front, the new one behind,
    // whose left is the slab's right.
    bool front = view.Facing(0.0f, -radius, 0.0f, -1.0f) > 0.0f;
    const ScreenTexture &screen = front ? transition.oldScreen : transition.newScreen;
    float z = front ? -radius : radius;
    uint8_t faceGrey = ColorByte(0.55f + 0.45f * std::fabs(view.cosine));
    auto u = [&](float x) {
        float across = (x - left) / width;
        return (front ? across : 1.0f - across) * screen.uExtent;
    };
    auto v = [&](float y) {
        float down = (y - top) / height;
        return (screen.topRowFirst ? down : 1.0f - down) * screen.vExtent;
    };
    transition.solids.push_back(view.Corner(left, top, z, u(left), v(top), faceGrey));
    transition.solids.push_back(view.Corner(right, top, z, u(right), v(top), faceGrey));
    transition.solids.push_back(view.Corner(right, bottom, z, u(right), v(bottom), faceGrey));
    transition.solids.push_back(view.Corner(left, bottom, z, u(left), v(bottom), faceGrey));
    DrawSolids(transition, &screen);

    // The rounded sides: half cylinders from the front face round to the back one, in strips lit by how squarely
    // they face the eye.
    for (float side : {-1.0f, 1.0f}) {
        for (int strip = 0; strip < FLIP_SIDE_STRIPS; strip++) {
            float first = -PI / 2.0f + PI * static_cast<float>(strip) / FLIP_SIDE_STRIPS;
            float second = -PI / 2.0f + PI * static_cast<float>(strip + 1) / FLIP_SIDE_STRIPS;
            float middle = (first + second) / 2.0f;
            float centreX = side * width / 2.0f;
            float normalX = side * std::cos(middle);
            float normalZ = std::sin(middle);
            float facing = view.Facing(centreX + radius * normalX, radius * normalZ, normalX, normalZ);
            if (facing <= 0.0f)
                continue;
            uint8_t grey = ColorByte(FLIP_SIDE_GREY * (0.35f + 0.65f * facing));
            float firstX = centreX + side * radius * std::cos(first);
            float secondX = centreX + side * radius * std::cos(second);
            float firstZ = radius * std::sin(first);
            float secondZ = radius * std::sin(second);
            transition.solids.push_back(view.Corner(firstX, top, firstZ, 0.0f, 0.0f, grey));
            transition.solids.push_back(view.Corner(secondX, top, secondZ, 0.0f, 0.0f, grey));
            transition.solids.push_back(view.Corner(secondX, bottom, secondZ, 0.0f, 0.0f, grey));
            transition.solids.push_back(view.Corner(firstX, bottom, firstZ, 0.0f, 0.0f, grey));
        }
    }
    DrawSolids(transition, nullptr);
}

// --- Iris

constexpr int IRIS_SEGMENTS = 64;

void DrawIris(Transition &transition, float progress)
{
    AddWholeScreen(transition, transition.oldScreen, 0.0f, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, transition.oldScreen);
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float centerX = width * 0.5f;
    float centerY = height * 0.5f;
    float soft = height / 10.0f;
    float radius = Ease(progress) * (std::hypot(centerX, centerY) + soft);
    float inner = std::max(radius - soft, 0.0f);
    const ScreenTexture &screen = transition.newScreen;
    auto point = [&](float distance, float angle, float alpha) {
        float x = centerX + distance * std::cos(angle);
        float y = centerY + distance * std::sin(angle);
        return ScreenCorner(transition, screen, x, y, x, y, 1.0f, alpha);
    };
    for (int segment = 0; segment < IRIS_SEGMENTS; segment++) {
        float first = 2.0f * PI * static_cast<float>(segment) / IRIS_SEGMENTS;
        float second = 2.0f * PI * static_cast<float>(segment + 1) / IRIS_SEGMENTS;
        // The opaque disc as a fan of triangles (quads with two corners at the centre), then the soft ring.
        if (inner > 0.0f) {
            transition.corners.push_back(point(0.0f, first, 1.0f));
            transition.corners.push_back(point(inner, first, 1.0f));
            transition.corners.push_back(point(inner, second, 1.0f));
            transition.corners.push_back(point(0.0f, second, 1.0f));
        }
        transition.corners.push_back(point(inner, first, 1.0f));
        transition.corners.push_back(point(radius, first, 0.0f));
        transition.corners.push_back(point(radius, second, 0.0f));
        transition.corners.push_back(point(inner, second, 1.0f));
    }
    DrawCorners(transition, screen);
}

// --- Pixelate

// The biggest block, in screen pixels at 640 x 480, at the middle of the transition.
constexpr float LARGEST_BLOCK = 48.0f;

void DrawPixelate(Transition &transition, float progress)
{
    float eased = Ease(progress);
    const ScreenTexture &screen = eased < 0.5f ? transition.oldScreen : transition.newScreen;
    float growth = eased < 0.5f ? eased * 2.0f : 2.0f - eased * 2.0f;
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float block = 1.0f + (LARGEST_BLOCK * height / 480.0f - 1.0f) * growth * growth;
    int smallWidth = std::max(1, static_cast<int>(std::ceil(width / block)));
    int smallHeight = std::max(1, static_cast<int>(std::ceil(height / block)));
    if (smallWidth > transition.blocks.width || smallHeight > transition.blocks.height) {
        AddWholeScreen(transition, screen, 0.0f, 0.0f, 1.0f, 1.0f);
        DrawCorners(transition, screen);
        return;
    }
    // The screen drawn small into the blocks target, then blown up from it without filtering.
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, transition.blocks.framebuffer);
    glViewport(0, 0, smallWidth, smallHeight);
    glDisable(GL_BLEND);
    AddWholeScreen(transition, screen, 0.0f, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, screen);
    glEnable(GL_BLEND);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glViewport(0, 0, transition.width, transition.height);
    ScreenTexture blocks = transition.blocks.screen;
    blocks.uExtent = static_cast<float>(smallWidth) / static_cast<float>(transition.blocks.width);
    blocks.vExtent = static_cast<float>(smallHeight) / static_cast<float>(transition.blocks.height);
    AddWholeScreen(transition, blocks, 0.0f, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, blocks, GL_NEAREST);
}

// --- Smear

// Each copy is a full-screen layer of fill: four of each screen.
constexpr int SMEAR_COPIES = 4;

// The screen as SMEAR_COPIES copies shifted up to spread pixels to the right, each with an equal share of weight in
// what is drawn, over whatever is behind it with the weight left.
void AddSmeared(Transition &transition, const ScreenTexture &screen, float spread, float weight)
{
    float share = weight / SMEAR_COPIES;
    for (int copy = 1; copy <= SMEAR_COPIES; copy++) {
        // Each later copy covers the earlier ones by its alpha: these alphas leave every copy the same share.
        float alpha = share / (1.0f - static_cast<float>(SMEAR_COPIES - copy) * share);
        float offset = spread * static_cast<float>(copy - 1) / (SMEAR_COPIES - 1) - spread * 0.5f;
        AddWholeScreen(transition, screen, offset, 0.0f, 1.0f, alpha);
        DrawCorners(transition, screen);
    }
}

void DrawSmear(Transition &transition, float progress)
{
    float eased = Ease(progress);
    float spread = static_cast<float>(transition.width) * 0.15f * std::sin(PI * eased);
    AddSmeared(transition, transition.oldScreen, spread, 1.0f);
    AddSmeared(transition, transition.newScreen, spread, eased);
}

// --- Ripple and swirl: both screens on a grid whose texture coordinates move

constexpr int GRID_COLUMNS = 32;
constexpr int GRID_ROWS = 24;

// The screen on the grid, each corner showing the texel at the screen point source(x, y) gives.
template <typename Source>
void AddWarpedScreen(Transition &transition, const ScreenTexture &screen, float alpha, Source &&source)
{
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    auto corner = [&](int column, int row) {
        float x = width * static_cast<float>(column) / GRID_COLUMNS;
        float y = height * static_cast<float>(row) / GRID_ROWS;
        float sourceX = x;
        float sourceY = y;
        source(x, y, sourceX, sourceY);
        return ScreenCorner(transition, screen, x, y, sourceX, sourceY, 1.0f, alpha);
    };
    for (int row = 0; row < GRID_ROWS; row++) {
        for (int column = 0; column < GRID_COLUMNS; column++) {
            transition.corners.push_back(corner(column, row));
            transition.corners.push_back(corner(column + 1, row));
            transition.corners.push_back(corner(column + 1, row + 1));
            transition.corners.push_back(corner(column, row + 1));
        }
    }
    DrawCorners(transition, screen);
}

void DrawRipple(Transition &transition, float progress)
{
    float eased = Ease(progress);
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float centerX = width * 0.5f;
    float centerY = height * 0.5f;
    float amplitude = height * 0.04f * std::sin(PI * eased);
    auto ripple = [&](float x, float y, float &sourceX, float &sourceY) {
        float dx = x - centerX;
        float dy = y - centerY;
        float distance = std::hypot(dx, dy);
        if (distance < 1.0f)
            return;
        float wave = amplitude * std::sin(distance / height * 30.0f - progress * 25.0f);
        sourceX = x + dx / distance * wave;
        sourceY = y + dy / distance * wave;
    };
    AddWarpedScreen(transition, transition.oldScreen, 1.0f, ripple);
    AddWarpedScreen(transition, transition.newScreen, eased, ripple);
}

void DrawSwirl(Transition &transition, float progress)
{
    float eased = Ease(progress);
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float centerX = width * 0.5f;
    float centerY = height * 0.5f;
    float reach = std::hypot(centerX, centerY);
    float turn = 5.0f * std::sin(PI * eased);
    auto swirl = [&](float x, float y, float &sourceX, float &sourceY) {
        float dx = x - centerX;
        float dy = y - centerY;
        float closeness = std::max(0.0f, 1.0f - std::hypot(dx, dy) / reach);
        float angle = turn * closeness * closeness;
        float cosine = std::cos(angle);
        float sine = std::sin(angle);
        sourceX = centerX + dx * cosine - dy * sine;
        sourceY = centerY + dx * sine + dy * cosine;
    };
    AddWarpedScreen(transition, transition.oldScreen, 1.0f, swirl);
    AddWarpedScreen(transition, transition.newScreen, eased, swirl);
}

// --- Dust to dust: the old screen erodes in ragged blotches, each piece peeling off as flakes that darken to ash and
// blow away on a breeze, until the screen is black; then the new screen re-forms the same way, in blotches of its own,
// its flakes blowing in and settling

// Spots across the screen's height; their size in pixels follows from it.
constexpr int DUST_ROWS = 48;
// When the old screen's spots erode (a smooth noise over the screen, so neighbours go together, in blotches) and when
// the new one's land (another noise), with how long a flake flies: the screen is black between the two.
constexpr float DUST_OUT_SPREAD = 0.3f;
constexpr float DUST_IN_FIRST = 0.72f;
constexpr float DUST_IN_SPREAD = 0.18f;
constexpr float DUST_FLIGHT = 0.18f;
// How a hole opens or a patch fades in.
constexpr float DUST_FADE = 0.04f;
// Flakes each spot peels into, each leaving (or landing) up to DUST_LAG after (before) its spot.
constexpr int DUST_FLAKES = 3;
constexpr float DUST_LAG = 0.03f;
// The last stretch, where the whole new screen fades over the patches.
constexpr float DUST_FINISH = 0.92f;

// A smooth noise from 0 to 1 over a width x height screen at (x, y), two octaves, with salt picking the pattern.
float Blotches(float x, float y, float height, uint32_t salt)
{
    float scale = 6.0f / height;
    float noise = 0.65f * SmoothNoise(x * scale, y * scale, salt) + 0.35f * SmoothNoise(x * scale * 2.7f, y * scale * 2.7f, salt + 1);
    // Two octaves of value noise bunch around the middle: stretched back out to 0 to 1.
    return std::clamp((noise - 0.2f) / 0.6f, 0.0f, 1.0f);
}

// A soft round patch centred on (x, y), radius pixels, of screen (its own picture under it) or, with screen null, of
// colour alone; alpha its opacity.
void AddPatch(Transition &transition, const ScreenTexture *screen, float x, float y, float radius, float brightness, float alpha)
{
    static constexpr float CORNERS[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
    for (const auto &corner : CORNERS) {
        float cornerX = x + corner[0] * radius;
        float cornerY = y + corner[1] * radius;
        PatchCorner patch{cornerX, cornerY, (corner[0] + 1.0f) * 0.5f, (corner[1] + 1.0f) * 0.5f, 0.0f, 0.0f, {}};
        if (screen != nullptr) {
            Corner textured = ScreenCorner(transition, *screen, cornerX, cornerY, cornerX, cornerY, brightness, alpha);
            patch.u = textured.u;
            patch.v = textured.v;
        }
        uint8_t grey = ColorByte(brightness);
        patch.color[0] = grey;
        patch.color[1] = grey;
        patch.color[2] = grey;
        patch.color[3] = ColorByte(alpha);
        transition.patches.push_back(patch);
    }
}

// Draws the patches built so far: the soft spot's alpha on unit 0, times the screen's picture on unit 1 (or the colour
// alone, with screen null), blended over. Empties the list.
void DrawPatches(Transition &transition, const ScreenTexture *screen)
{
    if (transition.patches.empty())
        return;
    const PatchCorner *patches = transition.patches.data();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, transition.spot);
    glTexCoordPointer(2, GL_FLOAT, sizeof(PatchCorner), &patches->spotU);
    if (screen != nullptr) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, screen->texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glEnable(GL_TEXTURE_2D);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glClientActiveTexture(GL_TEXTURE1);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2, GL_FLOAT, sizeof(PatchCorner), &patches->u);
        glClientActiveTexture(GL_TEXTURE0);
    }
    glVertexPointer(2, GL_FLOAT, sizeof(PatchCorner), &patches->x);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(PatchCorner), patches->color);
    glDrawArrays(GL_QUADS, 0, static_cast<GLsizei>(transition.patches.size()));
    transition.patches.clear();
    if (screen != nullptr) {
        glActiveTexture(GL_TEXTURE1);
        glDisable(GL_TEXTURE_2D);
        glClientActiveTexture(GL_TEXTURE1);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glClientActiveTexture(GL_TEXTURE0);
        glActiveTexture(GL_TEXTURE0);
    }
}

void DrawDustToDust(Transition &transition, float progress)
{
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float size = height / DUST_ROWS;
    int columns = static_cast<int>(std::ceil(width / size));
    // Wide enough that neighbouring patches cover the screen evenly, with no grid of darker gaps between them.
    float radius = size * 1.8f;
    AddWholeScreen(transition, transition.oldScreen, 0.0f, 0.0f, 1.0f, 1.0f);
    DrawCorners(transition, transition.oldScreen);
    // The holes, then the new screen's patches in them, then the flakes in flight both ways.
    for (int pass = 0; pass < 4; pass++) {
        const ScreenTexture &screen = pass == 2 ? transition.oldScreen : transition.newScreen;
        for (int row = 0; row < DUST_ROWS; row++) {
            for (int column = 0; column < columns; column++) {
                auto index = static_cast<uint32_t>(row * columns + column);
                float homeX = (static_cast<float>(column) + 0.5f) * size;
                float homeY = (static_cast<float>(row) + 0.5f) * size;
                float eroded = Blotches(homeX, homeY, height, 40) * DUST_OUT_SPREAD + Random(index, 1) * 0.02f;
                float landed = DUST_IN_FIRST + Blotches(homeX, homeY, height, 60) * DUST_IN_SPREAD + Random(index, 2) * 0.02f;
                if (pass == 0) {
                    if (progress >= eroded)
                        AddPatch(transition, nullptr, homeX, homeY, radius, 0.0f, std::clamp((progress - eroded) / DUST_FADE, 0.0f, 1.0f));
                    continue;
                }
                if (pass == 1) {
                    if (progress >= landed)
                        AddPatch(transition, &screen, homeX, homeY, radius, 1.0f, std::clamp((progress - landed) / DUST_FADE, 0.0f, 1.0f));
                    continue;
                }
                for (int flake = 0; flake < DUST_FLAKES; flake++) {
                    auto flakeIndex = index * DUST_FLAKES + static_cast<uint32_t>(flake);
                    // Each flake leaves (or lands) a little after (before) its spot, from its own place in the spot.
                    float lag = Random(flakeIndex, 11) * DUST_LAG;
                    float flight = pass == 2 ? (progress - eroded - lag) / DUST_FLIGHT : (landed - lag - progress) / DUST_FLIGHT;
                    if (flight < 0.0f || flight >= 1.0f)
                        continue;
                    float fromX = homeX + (Random(flakeIndex, 12) - 0.5f) * size;
                    float fromY = homeY + (Random(flakeIndex, 13) - 0.5f) * size;
                    // Carried by the breeze, up and to the right, curling as it goes; the new screen's flakes come the
                    // same way, ending where they settle.
                    float drift = flight * flight;
                    float curl = QuickSine(WrapAngle(flight * 9.0f + Random(flakeIndex, 14) * 6.0f)) * size * 3.0f * flight;
                    float alongX = drift * width * (0.2f + 0.3f * Random(flakeIndex, 15)) + curl * 0.5f;
                    float alongY = -drift * height * (0.12f + 0.25f * Random(flakeIndex, 16)) + curl;
                    float x = pass == 2 ? fromX + alongX : fromX - alongX;
                    float y = pass == 2 ? fromY + alongY : fromY - alongY;
                    // Flakes darken to ash as they fly, and fade at the far end of their flight.
                    float ash = 1.0f - 0.65f * std::min(1.0f, flight * 2.5f);
                    transition.specks.push_back(ScreenSpeck(transition, screen, x, y, fromX, fromY, ash, 1.0f - flight * flight));
                }
            }
        }
        if (pass == 0)
            DrawPatches(transition, nullptr);
        else if (pass == 1)
            DrawPatches(transition, &screen);
        else
            DrawSpecks(transition, transition.specks, screen, size * 0.7f, false);
    }
    // The last stretch: the whole new screen over the patches, so nothing of the old one is left between them.
    float finish = Ease((progress - DUST_FINISH) / (1.0f - DUST_FINISH));
    if (finish > 0.0f) {
        AddWholeScreen(transition, transition.newScreen, 0.0f, 0.0f, 1.0f, finish);
        DrawCorners(transition, transition.newScreen);
    }
}

// --- Shatter and reassemble

constexpr int SHATTER_COLUMNS = 16;

void DrawShatterAndReassemble(Transition &transition, float progress)
{
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    int rows = std::max(1, static_cast<int>(std::lround(SHATTER_COLUMNS * height / width)));
    float tileWidth = width / SHATTER_COLUMNS;
    float tileHeight = height / static_cast<float>(rows);
    float centerX = width * 0.5f;
    float centerY = height * 0.5f;
    // Each tile is drawn from the old screen before its half turn and from the new one after it.
    for (int side = 0; side < 2; side++) {
        const ScreenTexture &screen = side == 0 ? transition.oldScreen : transition.newScreen;
        for (int row = 0; row < rows; row++) {
            for (int column = 0; column < SHATTER_COLUMNS; column++) {
                auto index = static_cast<uint32_t>(row * SHATTER_COLUMNS + column);
                float delay = Random(index, 5) * 0.25f;
                float local = Ease((progress - delay) / 0.75f);
                bool turned = local >= 0.5f;
                if (turned != (side == 1))
                    continue;
                float left = static_cast<float>(column) * tileWidth;
                float top = static_cast<float>(row) * tileHeight;
                float homeX = left + tileWidth * 0.5f;
                float homeY = top + tileHeight * 0.5f;
                // Out from the centre and back: the furthest at the middle of the tile's own time.
                float outward = std::sin(PI * local);
                float directionX = homeX - centerX + (Random(index, 6) - 0.5f) * width * 0.5f;
                float directionY = homeY - centerY + (Random(index, 7) - 0.5f) * height * 0.5f;
                float length = std::max(std::hypot(directionX, directionY), 1.0f);
                float distance = (0.3f + 0.5f * Random(index, 8)) * width * outward;
                float x = homeX + directionX / length * distance;
                float y = homeY + directionY / length * distance;
                float spin = (Random(index, 9) - 0.5f) * 2.0f * PI * outward;
                float grow = 1.0f + 0.5f * outward;
                // The half turn about the tile's upright axis, seen as its width narrowing to nothing and widening.
                float facing = std::abs(std::cos(PI * local));
                float halfWidth = tileWidth * 0.5f * grow * facing;
                float halfHeight = tileHeight * 0.5f * grow;
                float cosine = std::cos(spin);
                float sine = std::sin(spin);
                float brightness = 0.55f + 0.45f * facing;
                auto corner = [&](float alongX, float alongY, float sourceX, float sourceY) {
                    float cornerX = x + alongX * cosine - alongY * sine;
                    float cornerY = y + alongX * sine + alongY * cosine;
                    return ScreenCorner(transition, screen, cornerX, cornerY, sourceX, sourceY, brightness, 1.0f);
                };
                transition.corners.push_back(corner(-halfWidth, -halfHeight, left, top));
                transition.corners.push_back(corner(halfWidth, -halfHeight, left + tileWidth, top));
                transition.corners.push_back(corner(halfWidth, halfHeight, left + tileWidth, top + tileHeight));
                transition.corners.push_back(corner(-halfWidth, halfHeight, left, top + tileHeight));
            }
        }
        DrawCorners(transition, screen);
    }
}

// --- Explode to pixels and reassemble: the old screen overloads to white and bursts into sparks, then the new
// screen's sparks swirl in from the dark and settle, and its picture resolves under them

// Sparks across the screen's height; their spacing in pixels follows from it.
constexpr int SPARK_ROWS = 72;
// When the old screen bursts, and when the new one's sparks have all settled.
constexpr float BURST_AT = 0.16f;
constexpr float SETTLED_AT = 0.94f;
// How long a burst spark flies, as a share of the transition, and how fast its speed falls off.
constexpr float BURST_LIFE = 0.5f;
constexpr float BURST_DRAG = 3.0f;

// The old screen's sparks, flown out for share of BURST_LIFE: thrown from the middle, slowed by the drag, falling, a
// fainter copy behind each as its streak.
void AddBurstSparks(Transition &transition, float share, float spacing, int columns)
{
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float centerX = width * 0.5f;
    float centerY = height * 0.5f;
    float reach = std::hypot(centerX, centerY);
    float travel = (1.0f - std::exp(-BURST_DRAG * share)) / BURST_DRAG;
    float slowed = std::exp(-BURST_DRAG * share);
    float fade = (1.0f - share) * (1.0f - share);
    const ScreenTexture &screen = transition.oldScreen;
    for (int row = 0; row < SPARK_ROWS; row++) {
        for (int column = 0; column < columns; column++) {
            auto index = static_cast<uint32_t>(row * columns + column);
            float homeX = (static_cast<float>(column) + 0.5f) * spacing;
            float homeY = (static_cast<float>(row) + 0.5f) * spacing;
            float angle = std::atan2(homeY - centerY, homeX - centerX) + (Random(index, 20) - 0.5f) * 1.1f;
            float speed = reach * (0.6f + 3.4f * Random(index, 21) * Random(index, 22));
            float velocityX = speed * QuickSine(WrapAngle(angle + PI * 0.5f));
            float velocityY = speed * QuickSine(WrapAngle(angle)) - reach * 0.3f;
            float x = homeX + velocityX * travel;
            float y = homeY + velocityY * travel + reach * 1.2f * share * share;
            transition.specks.push_back(ScreenSpeck(transition, screen, x, y, homeX, homeY, fade, 1.0f));
            constexpr float STREAK = 0.035f;
            float behindX = x - velocityX * slowed * STREAK;
            float behindY = y - (velocityY * slowed + reach * 2.4f * share) * STREAK;
            transition.specks.push_back(ScreenSpeck(transition, screen, behindX, behindY, homeX, homeY, fade * 0.45f, 1.0f));
        }
    }
}

// The new screen's sparks at progress: each sets out from the dark (left of the screen first), circles its point as it
// closes in, and settles; dimming once settled, as the picture under it takes over.
void AddGatheringSparks(Transition &transition, float progress, float spacing, int columns)
{
    auto width = static_cast<float>(transition.width);
    auto height = static_cast<float>(transition.height);
    float centerX = width * 0.5f;
    float centerY = height * 0.5f;
    float reach = std::hypot(centerX, centerY);
    float firstOut = BURST_AT + 0.16f;
    const ScreenTexture &screen = transition.newScreen;
    for (int row = 0; row < SPARK_ROWS; row++) {
        for (int column = 0; column < columns; column++) {
            auto index = static_cast<uint32_t>(row * columns + column);
            float targetX = (static_cast<float>(column) + 0.5f) * spacing;
            float targetY = (static_cast<float>(row) + 0.5f) * spacing;
            float setOut = firstOut + 0.28f * targetX / width + 0.1f * Random(index, 30);
            // Nothing shows in the dark before the spark sets out.
            if (progress < setOut)
                continue;
            float arrive = SETTLED_AT - 0.08f * Random(index, 31);
            float share = std::clamp((progress - setOut) / (arrive - setOut), 0.0f, 1.0f);
            float left = (1.0f - share) * (1.0f - share) * (1.0f - share);
            float startAngle = 2.0f * PI * Random(index, 32);
            float startDistance = reach * (0.5f + 1.2f * Random(index, 33));
            float offsetX = (centerX + startDistance * QuickSine(WrapAngle(startAngle + PI * 0.5f)) - targetX) * left;
            float offsetY = (centerY + 0.7f * startDistance * QuickSine(WrapAngle(startAngle)) - targetY) * left;
            float swirl = (Random(index, 34) < 0.5f ? -1.0f : 1.0f) * (1.2f + 1.8f * Random(index, 35));
            float turn = WrapAngle(swirl * left);
            float cosine = QuickSine(WrapAngle(turn + PI * 0.5f));
            float sine = QuickSine(turn);
            float x = targetX + offsetX * cosine - offsetY * sine;
            float y = targetY + offsetX * sine + offsetY * cosine;
            // Bright in flight, back to a glint once settled.
            float brightness = share >= 1.0f ? 0.25f : 0.45f + 0.55f * (1.0f - left);
            transition.specks.push_back(ScreenSpeck(transition, screen, x, y, targetX, targetY, brightness, 1.0f));
        }
    }
}

// The sparks built so far, each as a wide faint glow and then a small bright core (at coreLevel of its brightness).
void DrawGlowsAndCores(Transition &transition, const ScreenTexture &screen, float spacing, float coreLevel)
{
    transition.glows.assign(transition.specks.begin(), transition.specks.end());
    for (Speck &glow : transition.glows) {
        for (size_t channel = 0; channel < 3; channel++)
            glow.color[channel] = static_cast<uint8_t>(glow.color[channel] / 4);
    }
    DrawSpecks(transition, transition.glows, screen, spacing * 4.0f, true);
    if (coreLevel < 1.0f) {
        for (Speck &core : transition.specks) {
            for (size_t channel = 0; channel < 3; channel++)
                core.color[channel] = static_cast<uint8_t>(static_cast<float>(core.color[channel]) * coreLevel);
        }
    }
    DrawSpecks(transition, transition.specks, screen, spacing * 1.6f, true);
}

void DrawExplodeToPixels(Transition &transition, float progress)
{
    auto height = static_cast<float>(transition.height);
    float spacing = height / SPARK_ROWS;
    int columns = static_cast<int>(std::ceil(static_cast<float>(transition.width) / spacing));
    if (progress < BURST_AT) {
        // The overload: the old screen brightening to white.
        float heat = progress / BURST_AT;
        AddWholeScreen(transition, transition.oldScreen, 0.0f, 0.0f, 1.0f, 1.0f);
        DrawCorners(transition, transition.oldScreen);
        AddLight(transition, heat * heat * heat * 0.9f);
    }
    // The new screen's picture resolves under its settling sparks.
    float resolved = Ease((progress - (SETTLED_AT - 0.2f)) / (1.0f - (SETTLED_AT - 0.2f)));
    if (resolved > 0.0f) {
        AddWholeScreen(transition, transition.newScreen, 0.0f, 0.0f, 1.0f, resolved);
        DrawCorners(transition, transition.newScreen);
    }
    float burstShare = (progress - BURST_AT) / BURST_LIFE;
    if (burstShare >= 0.0f && burstShare < 1.0f) {
        AddBurstSparks(transition, burstShare, spacing, columns);
        DrawGlowsAndCores(transition, transition.oldScreen, spacing, 1.0f);
        // The burst's white flash, gone in a moment.
        AddLight(transition, 0.8f * std::exp(-burstShare * 18.0f));
    }
    if (progress > BURST_AT && resolved < 1.0f) {
        AddGatheringSparks(transition, progress, spacing, columns);
        DrawGlowsAndCores(transition, transition.newScreen, spacing, 1.0f - resolved);
    }
}

// --- Making a transition

// The soft round spot the point sprites are drawn with: alpha falling from the middle to nothing at the edge.
constexpr int SPOT_PIXELS = 32;

// A texture for a screen of width x height, its texels from pixels (rows of pitch bytes, at bitsPerPixel).
bool UploadScreen(ScreenTexture &screen, int width, int height, const uint8_t *pixels, uint32_t pitch, int bitsPerPixel)
{
    if (screen.texture == 0)
        glGenTextures(1, &screen.texture);
    glBindTexture(GL_TEXTURE_2D, screen.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    int pixelBytes = bitsPerPixel == 32 ? 4 : 2;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(pitch) / pixelBytes);
    if (bitsPerPixel == 32)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, width, height, 0, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
    else if (bitsPerPixel == 16)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB5, width, height, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pixels);
    else
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB5, width, height, 0, GL_BGRA, GL_UNSIGNED_SHORT_1_5_5_5_REV, pixels);
    screen.topRowFirst = true;
    return screen.texture != 0;
}

// A render target of width x height: a BGRA texture (the GPU's own order: given as RGBA, the first draw into it would
// convert it on the CPU) with a framebuffer object, and the depth buffer depth (0: none) attached.
bool MakeTarget(Target &target, int width, int height, GLuint depth)
{
    target.width = width;
    target.height = height;
    glGenTextures(1, &target.screen.texture);
    glBindTexture(GL_TEXTURE_2D, target.screen.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffersEXT(1, &target.framebuffer);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target.framebuffer);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, target.screen.texture, 0);
    if (depth != 0)
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, depth);
    bool complete = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT;
    // Black to start with, so a screen the title has not drawn shows nothing.
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    return complete;
}

bool MakeSpot(Transition &transition)
{
    std::vector<uint8_t> alpha(SPOT_PIXELS * SPOT_PIXELS);
    for (int y = 0; y < SPOT_PIXELS; y++) {
        for (int x = 0; x < SPOT_PIXELS; x++) {
            float dx = (static_cast<float>(x) + 0.5f) / SPOT_PIXELS * 2.0f - 1.0f;
            float dy = (static_cast<float>(y) + 0.5f) / SPOT_PIXELS * 2.0f - 1.0f;
            float falloff = std::max(0.0f, 1.0f - (dx * dx + dy * dy));
            alpha[static_cast<size_t>(y * SPOT_PIXELS + x)] = ColorByte(falloff * falloff);
        }
    }
    glGenTextures(1, &transition.spot);
    glBindTexture(GL_TEXTURE_2D, transition.spot);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA8, SPOT_PIXELS, SPOT_PIXELS, 0, GL_ALPHA, GL_UNSIGNED_BYTE, alpha.data());
    return transition.spot != 0;
}

// Binds target's framebuffer object (0: the window's) with a viewport over all of it.
// A new seed for a transition starting: the processor's cycle count, which differs from one start to the next and from
// one boot to the next.
void NewSeed(Transition &transition)
{
    uint64_t cycles = __builtin_ia32_rdtsc();
    auto mixed = static_cast<uint32_t>(cycles ^ (cycles >> 29));
    transition.seed = mixed * 0x9E3779B1u + transition.seed + 1;
}

void BindTarget(Transition &transition, const Target *target)
{
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target != nullptr ? target->framebuffer : 0);
    glViewport(0, 0, target != nullptr ? target->width : transition.width, target != nullptr ? target->height : transition.height);
}

// Runs work in the transition's own state, its GL errors kept from the title's; false when it made one.
template <typename Work>
bool InTransitionState(Context &context, Transition &transition, Work &&work)
{
    GLenum titleError = context.error;
    context.error = GL_NO_ERROR;
    GuardAllocations([&] {
        InOwnState(context, *transition.saved, work);
    });
    GLenum error = context.error;
    context.error = titleError;
    return error == GL_NO_ERROR;
}

}  // namespace

const char *DescribeTransitionEffect(TransitionEffect effect)
{
    switch (effect) {
    case TransitionEffect::FADE_THROUGH_BLACK:
        return "Fade through black";
    case TransitionEffect::CROSSFADE:
        return "Crossfade";
    case TransitionEffect::WIPE_LEFT:
        return "Wipe left";
    case TransitionEffect::WIPE_RIGHT:
        return "Wipe right";
    case TransitionEffect::WIPE_UP:
        return "Wipe up";
    case TransitionEffect::WIPE_DOWN:
        return "Wipe down";
    case TransitionEffect::MELT:
        return "Melt";
    case TransitionEffect::SLIDE_LEFT:
        return "Slide left";
    case TransitionEffect::FLIP:
        return "Flip";
    case TransitionEffect::IRIS:
        return "Iris";
    case TransitionEffect::PIXELATE:
        return "Pixelate";
    case TransitionEffect::SMEAR:
        return "Smear";
    case TransitionEffect::RIPPLE:
        return "Ripple";
    case TransitionEffect::SWIRL:
        return "Swirl";
    case TransitionEffect::DUST_TO_DUST:
        return "Dust to dust";
    case TransitionEffect::SHATTER_AND_REASSEMBLE:
        return "Shatter and reassemble";
    case TransitionEffect::EXPLODE_TO_PIXELS_AND_REASSEMBLE:
        return "Explode to pixels and reassemble";
    }
    return "Unknown";
}

Transition *CreateTransition()
{
    Context *context = CurrentContext();
    if (context == nullptr || context->immediate.inside)
        return nullptr;
    auto *transition = new (std::nothrow) Transition;
    if (transition == nullptr)
        return nullptr;
    transition->saved.reset(new (std::nothrow) State);
    if (transition->saved == nullptr) {
        delete transition;
        return nullptr;
    }
    transition->width = static_cast<int>(context->surface.width);
    transition->height = static_cast<int>(context->surface.height);
    bool made = false;
    bool clean = InTransitionState(*context, *transition, [&] {
        glGenRenderbuffersEXT(1, &transition->depth);
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, transition->depth);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, transition->width, transition->height);
        made = MakeTarget(transition->oldTarget, transition->width, transition->height, transition->depth)
               && MakeTarget(transition->newTarget, transition->width, transition->height, transition->depth)
               && MakeTarget(transition->blocks, transition->width / 2, transition->height / 2, 0) && MakeSpot(*transition);
    });
    if (!made || !clean) {
        debug::output::Print("OpenGL: the transition's targets were not made (no GPU memory for %d x %d?)\n", transition->width, transition->height);
        DestroyTransition(transition);
        return nullptr;
    }
    return transition;
}

void DestroyTransition(Transition *transition)
{
    if (transition == nullptr)
        return;
    if (CurrentContext() != nullptr) {
        for (Target *target : {&transition->oldTarget, &transition->newTarget, &transition->blocks}) {
            if (target->framebuffer != 0)
                glDeleteFramebuffersEXT(1, &target->framebuffer);
            if (target->screen.texture != 0)
                glDeleteTextures(1, &target->screen.texture);
        }
        if (transition->depth != 0)
            glDeleteRenderbuffersEXT(1, &transition->depth);
        if (transition->previousTitle.texture != 0)
            glDeleteTextures(1, &transition->previousTitle.texture);
        if (transition->spot != 0)
            glDeleteTextures(1, &transition->spot);
    }
    delete transition;
}

void BeginOldScreen(Transition *transition)
{
    if (transition == nullptr || CurrentContext() == nullptr)
        return;
    transition->oldIsPreviousTitle = false;
    NewSeed(*transition);
    BindTarget(*transition, &transition->oldTarget);
}

void BeginNewScreen(Transition *transition)
{
    if (transition == nullptr || CurrentContext() == nullptr)
        return;
    BindTarget(*transition, &transition->newTarget);
}

void EndScreen(Transition *transition)
{
    if (transition == nullptr || CurrentContext() == nullptr)
        return;
    BindTarget(*transition, nullptr);
}

bool SetOldScreenFromPreviousTitle(Transition *transition, const video::PreviousTitleFrame &frame)
{
    Context *context = CurrentContext();
    if (transition == nullptr || context == nullptr || context->immediate.inside || frame.pixels == nullptr || frame.width <= 0 || frame.height <= 0)
        return false;
    bool made = false;
    bool clean = InTransitionState(*context, *transition, [&] {
        made = UploadScreen(transition->previousTitle, frame.width, frame.height, frame.pixels, frame.pitch, frame.bitsPerPixel);
    });
    transition->oldIsPreviousTitle = made && clean;
    NewSeed(*transition);
    return transition->oldIsPreviousTitle;
}

void DrawTransition(Transition *transition, TransitionEffect effect, float progress)
{
    Context *context = CurrentContext();
    if (transition == nullptr || context == nullptr || context->immediate.inside)
        return;
    transition->oldScreen = transition->oldIsPreviousTitle ? transition->previousTitle : transition->oldTarget.screen;
    transition->newScreen = transition->newTarget.screen;
    drawingSeed = transition->seed;
    GuardAllocations([&] {
        InOwnState(*context, *transition->saved, [&] {
            BindTarget(*transition, nullptr);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            glEnable(GL_TEXTURE_2D);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glEnableClientState(GL_VERTEX_ARRAY);
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glEnableClientState(GL_COLOR_ARRAY);
            switch (effect) {
            case TransitionEffect::FADE_THROUGH_BLACK:
                DrawFadeThroughBlack(*transition, progress);
                break;
            case TransitionEffect::CROSSFADE:
                DrawCrossfade(*transition, progress);
                break;
            case TransitionEffect::WIPE_LEFT:
                DrawWipe(*transition, progress, true, true);
                break;
            case TransitionEffect::WIPE_RIGHT:
                DrawWipe(*transition, progress, true, false);
                break;
            case TransitionEffect::WIPE_UP:
                DrawWipe(*transition, progress, false, true);
                break;
            case TransitionEffect::WIPE_DOWN:
                DrawWipe(*transition, progress, false, false);
                break;
            case TransitionEffect::MELT:
                DrawMelt(*transition, progress);
                break;
            case TransitionEffect::SLIDE_LEFT:
                DrawSlideLeft(*transition, progress);
                break;
            case TransitionEffect::FLIP:
                DrawFlip(*transition, progress);
                break;
            case TransitionEffect::IRIS:
                DrawIris(*transition, progress);
                break;
            case TransitionEffect::PIXELATE:
                DrawPixelate(*transition, progress);
                break;
            case TransitionEffect::SMEAR:
                DrawSmear(*transition, progress);
                break;
            case TransitionEffect::RIPPLE:
                DrawRipple(*transition, progress);
                break;
            case TransitionEffect::SWIRL:
                DrawSwirl(*transition, progress);
                break;
            case TransitionEffect::DUST_TO_DUST:
                DrawDustToDust(*transition, progress);
                break;
            case TransitionEffect::SHATTER_AND_REASSEMBLE:
                DrawShatterAndReassemble(*transition, progress);
                break;
            case TransitionEffect::EXPLODE_TO_PIXELS_AND_REASSEMBLE:
                DrawExplodeToPixels(*transition, progress);
                break;
            }
        });
    });
}

}  // namespace xodk::graphics::gl
