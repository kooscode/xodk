// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Pictures on the GPU (picture_renderer.h). The conversion is ITU-R BT.601's, from studio-range Y, Cb and Cr:
//
//     R = 1.16438 (Y - 16) + 1.59603 (Cr - 128)
//     G = 1.16438 (Y - 16) - 0.39176 (Cb - 128) - 0.81297 (Cr - 128)
//     B = 1.16438 (Y - 16) + 2.01723 (Cb - 128)
//
// done in seven general combiner stages (each A * B + C * D with per-channel constants of 0 to 255/255, its result
// rounded to 1/255 and clamped to -1 to 1). The chroma comes in through the expand mapping, 2x - 1, which the NV2A
// computes exactly (the 1.6's colour probe, tests/video_playback, 2026-11-27), not the half-bias one, x - 1/2, which it
// computes as x - 128/255 where xemu takes x - 127.5/255; 2x - 1 is 2 (C - 128) + 1 in levels, and the
// one level is taken out with the luma offset. Each product is rounded once and every coefficient below 1 is a
// constant of its own, none scaled by an output scale (the doubled stage of the first chain rounded its products
// before doubling them: the 1.6 measured up to -1.3 levels after it):
//
//   0: spare 0 = Y - offset (R 17, G 15, B 17: 16 x 1.16438 / 1.16471 plus the expand mapping's level, over 1.16471);
//   1: spare 1 = (2 Cb - 1) x (B 255) + (2 Cr - 1) x (R 203): B's 2 (Cb - 128), R's 1.59216 (Cr - 128);
//   2: texture 2 = -(2 Cb - 1) x (G 50) - (2 Cr - 1) x (G 104): G's -0.39216 (Cb - 128) - 0.81569 (Cr - 128);
//   3: texture 1 = (2 Cb - 1) x (B 2) + spare 0 x 42: B's last 0.0157 (Cb - 128), and 0.16471 (Y - 16) in every channel;
//   4, 5: spare 1 += texture 2, then texture 1 (the chroma first: a partial sum clamps only where the colour is beyond 0
//   or 1 anyway; with Y x 1.16471 summed first, white above 235 lost its chroma, xemu 2026-11-27);
//   6: spare 0 + spare 1.
//
// Texture registers 1 and 2 hold the stages' partial results once their chroma has been read (stages 2 and 3 read them
// last). Modelled as the 1.6 computes, the conversion is at most 2 levels from BT.601 over the studio range (0.27 on
// average), the first chain 3 (0.77). The draw sends all of its state each time: the GPU may be
// shared.

#include "media/video/picture_renderer.h"

#include "graphics/gpu/viewport.h"
#include "media/video/picture_operations.h"

#include <algorithm>
#include <xodk/graphics/gpu.hpp>

namespace xodk::media::video {

namespace gpu = xodk::graphics::gpu;
namespace shader = xodk::graphics::shader;

namespace {

// The DMA object textures are read through (the one over all memory, as every XODK client uses), texture offsets'
// alignment and pitches'.
constexpr uint32_t TEXTURE_DMA_OBJECT = 2;
constexpr size_t TEXTURE_ALIGNMENT = 128;
constexpr uint32_t PITCH_ALIGNMENT = 64;

// How long a set waits for the GPU to finish with it before it gives up and reuses it.
constexpr uint32_t FENCE_TIMEOUT_MILLISECONDS = 1000;

constexpr uint32_t PLANES = 3;

// The quad's vertex program: positions in clip space, the three planes' texel coordinates through.
constexpr const char *VERTEX_PROGRAM = R"(vs.1.1
mov oPos, v0
mov oT0, v9
mov oT1, v10
mov oT2, v11
)";

constexpr gpu::StateOwner STATE_OWNER{"video playback"};

// gpu::SetViewport maps clip space onto the screen shifted by this many pixels (src/graphics/gpu/framebuffers.cpp,
// Direct3D's convention of pixel centres at whole coordinates), and the NV2A samples a pixel at its centre, half a pixel
// in. The quad's corners take the shift out, so its edges fall on whole pixels and each pixel samples the texel under
// its centre (measured in xemu 2026-11-27: without it every pixel read half a texel up and to the left).
constexpr float VIEWPORT_PIXEL_OFFSET = 0.53125f;

uint32_t AlignUp(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

// --- The conversion's combiner setup

constexpr shader::CombinerInput Input(shader::CombinerRegister source, shader::InputMapping mapping)
{
    return shader::CombinerInput{source, false, mapping};
}

constexpr shader::CombinerInput LUMA = Input(shader::CombinerRegister::TEXTURE_0, shader::InputMapping::UNSIGNED_IDENTITY);
// 2 Cb - 1 and 2 Cr - 1, and their negations.
constexpr shader::CombinerInput BLUE = Input(shader::CombinerRegister::TEXTURE_1, shader::InputMapping::EXPAND_NORMAL);
constexpr shader::CombinerInput RED = Input(shader::CombinerRegister::TEXTURE_2, shader::InputMapping::EXPAND_NORMAL);
constexpr shader::CombinerInput MINUS_BLUE = Input(shader::CombinerRegister::TEXTURE_1, shader::InputMapping::EXPAND_NEGATE);
constexpr shader::CombinerInput MINUS_RED = Input(shader::CombinerRegister::TEXTURE_2, shader::InputMapping::EXPAND_NEGATE);
// Partial results, which may be negative: Y - 16, the chroma, green's chroma (in texture 2) and the fine terms (in
// texture 1).
constexpr shader::CombinerInput LUMA_PART = Input(shader::CombinerRegister::SPARE_0, shader::InputMapping::SIGNED_IDENTITY);
constexpr shader::CombinerInput CHROMA = Input(shader::CombinerRegister::SPARE_1, shader::InputMapping::SIGNED_IDENTITY);
constexpr shader::CombinerInput GREEN_CHROMA = Input(shader::CombinerRegister::TEXTURE_2, shader::InputMapping::SIGNED_IDENTITY);
constexpr shader::CombinerInput FINE_TERMS = Input(shader::CombinerRegister::TEXTURE_1, shader::InputMapping::SIGNED_IDENTITY);
constexpr shader::CombinerInput FIRST_CONSTANT = Input(shader::CombinerRegister::CONSTANT_0, shader::InputMapping::UNSIGNED_IDENTITY);
constexpr shader::CombinerInput SECOND_CONSTANT = Input(shader::CombinerRegister::CONSTANT_1, shader::InputMapping::UNSIGNED_IDENTITY);

// The constants as 0x00RRGGBB, each channel n/255 (the file comment says what each is).
constexpr uint32_t LUMA_OFFSET = 0x00110F11;
constexpr uint32_t BLUE_TO_BLUE = 0x000000FF;
constexpr uint32_t RED_TO_RED = 0x00CB0000;
constexpr uint32_t BLUE_TO_GREEN = 0x00003200;
constexpr uint32_t RED_TO_GREEN = 0x00006800;
constexpr uint32_t BLUE_TO_BLUE_FINE = 0x00000002;
constexpr uint32_t LUMA_SCALE_PART = 0x002A2A2A;

// A stage whose RGB portion writes a * b + c * d to output (alpha not written).
shader::CombinerStage SumStage(shader::CombinerInput a, shader::CombinerInput b, shader::CombinerInput c, shader::CombinerInput d,
                               shader::CombinerRegister output, uint32_t constant0, uint32_t constant1)
{
    shader::CombinerStage stage;
    stage.rgb.a = a;
    stage.rgb.b = b;
    stage.rgb.c = c;
    stage.rgb.d = d;
    stage.rgb.sumOutput = output;
    stage.constant0 = constant0;
    stage.constant1 = constant1;
    return stage;
}

}  // namespace

void MakeYCbCrConversion(shader::PixelSetup &setup)
{
    for (uint32_t stage = 0; stage < PLANES; stage++)
        setup.textureStages[stage].mode = shader::TextureStageMode::PROJECT_2D;
    setup.textureStages[3].mode = shader::TextureStageMode::NONE;
    setup.constantsPerStage = true;

    using shader::CombinerRegister;
    setup.stages[0] = SumStage(LUMA, shader::ONE, shader::MINUS_ONE, SECOND_CONSTANT, CombinerRegister::SPARE_0, 0, LUMA_OFFSET);
    setup.stages[1] = SumStage(BLUE, FIRST_CONSTANT, RED, SECOND_CONSTANT, CombinerRegister::SPARE_1, BLUE_TO_BLUE, RED_TO_RED);
    setup.stages[2] = SumStage(MINUS_BLUE, FIRST_CONSTANT, MINUS_RED, SECOND_CONSTANT, CombinerRegister::TEXTURE_2, BLUE_TO_GREEN, RED_TO_GREEN);
    setup.stages[3] = SumStage(BLUE, FIRST_CONSTANT, LUMA_PART, SECOND_CONSTANT, CombinerRegister::TEXTURE_1, BLUE_TO_BLUE_FINE, LUMA_SCALE_PART);
    setup.stages[4] = SumStage(CHROMA, shader::ONE, GREEN_CHROMA, shader::ONE, CombinerRegister::SPARE_1, 0, 0);
    setup.stages[5] = SumStage(CHROMA, shader::ONE, FINE_TERMS, shader::ONE, CombinerRegister::SPARE_1, 0, 0);
    setup.stages[6] = SumStage(LUMA_PART, shader::ONE, CHROMA, shader::ONE, CombinerRegister::SPARE_0, 0, 0);
    setup.stageCount = 7;

    // RGB = spare 0 (D, its negative values clamped to 0), alpha = 1.
    shader::FinalCombiner &final = setup.finalCombiner;
    final.a = Input(CombinerRegister::ZERO, shader::InputMapping::UNSIGNED_IDENTITY);
    final.b = final.a;
    final.c = final.a;
    final.d = Input(CombinerRegister::SPARE_0, shader::InputMapping::UNSIGNED_IDENTITY);
    final.e = final.a;
    final.f = final.a;
    final.g = shader::CombinerInput{CombinerRegister::ZERO, true, shader::InputMapping::UNSIGNED_INVERT};
}

namespace {

// Copies rows of a plane into a texture of pitch bytes a row, with stores that pass the caches (the texture is
// write-combined).
void CopyPlane(const Plane &plane, uint32_t rows, uint8_t *texture, uint32_t pitch)
{
    const PictureOperations &operations = GetPictureOperations();
    const uint32_t rowBytes = std::min(plane.width, pitch);
    // The streaming copy takes multiples of 8 bytes: a row's last few bytes go one by one.
    const uint32_t streamed = rowBytes & ~7u;
    if (streamed > 0)
        operations.streamRows(texture, pitch, plane.data, plane.pitch, streamed, rows);
    for (uint32_t row = 0; row < rows && streamed < rowBytes; row++) {
        for (uint32_t column = streamed; column < rowBytes; column++)
            texture[static_cast<size_t>(row) * pitch + column] = plane.data[static_cast<size_t>(row) * plane.pitch + column];
    }
    operations.finishStreaming();
    operations.finishSIMD();
}

}  // namespace

PictureRenderer::~PictureRenderer()
{
    Free();
}

bool PictureRenderer::MakeShaders()
{
    if (shadersMade)
        return true;
    if (program.Assemble(VERTEX_PROGRAM) != shader::AssembleResult::SUCCESS)
        return false;
    MakeYCbCrConversion(conversion);
    if (conversion.Validate() != shader::AssembleResult::SUCCESS)
        return false;
    shadersMade = true;
    return true;
}

void PictureRenderer::Free()
{
    for (TextureSet &set : sets) {
        if (set.fence != 0)
            static_cast<void>(gpu::WaitForFence(set.fence, FENCE_TIMEOUT_MILLISECONDS));
        for (uint8_t *&plane : set.planes) {
            gpu::FreeMemory(plane);
            plane = nullptr;
        }
        set = TextureSet{};
    }
    lastUploaded = -1;
    lastProvided = -1;
    lastHeld = -1;
}

int PictureRenderer::TakeSet(int excluded, int alsoExcluded)
{
    int chosen = -1;
    for (int index = 0; index < static_cast<int>(sets.size()); index++) {
        if (index == excluded || index == alsoExcluded)
            continue;
        if (chosen < 0 || sets[static_cast<size_t>(index)].lastUse < sets[static_cast<size_t>(chosen)].lastUse)
            chosen = index;
    }
    if (chosen < 0)
        return -1;
    TextureSet &set = sets[static_cast<size_t>(chosen)];
    if (set.fence != 0)
        static_cast<void>(gpu::WaitForFence(set.fence, FENCE_TIMEOUT_MILLISECONDS));
    set.fence = 0;
    set.lastUse = ++useCount;
    return chosen;
}

bool PictureRenderer::ReservePlane(TextureSet &set, uint32_t planeIndex, uint32_t pitch, uint32_t rows)
{
    const size_t bytes = static_cast<size_t>(pitch) * std::max(rows, 1u);
    if (bytes > set.capacities[planeIndex]) {
        gpu::FreeMemory(set.planes[planeIndex]);
        set.planes[planeIndex] = static_cast<uint8_t *>(gpu::AllocateMemory(bytes, TEXTURE_ALIGNMENT));
        set.capacities[planeIndex] = set.planes[planeIndex] != nullptr ? bytes : 0;
        if (set.planes[planeIndex] == nullptr)
            return false;
    }
    set.pitches[planeIndex] = pitch;
    return true;
}

bool PictureRenderer::ProvideStorage(uint32_t lumaWidth, uint32_t lumaRows, int heldIdentifier, PictureStorage *storage)
{
    const int setIndex = TakeSet(heldIdentifier, -1);
    if (setIndex < 0)
        return false;
    TextureSet &set = sets[static_cast<size_t>(setIndex)];
    for (uint32_t planeIndex = 0; planeIndex < PLANES; planeIndex++) {
        const uint32_t width = planeIndex == 0 ? lumaWidth : lumaWidth / 2;
        const uint32_t rows = planeIndex == 0 ? lumaRows : lumaRows / 2;
        if (!ReservePlane(set, planeIndex, AlignUp(std::max(width, 1u), PITCH_ALIGNMENT), rows))
            return false;
        storage->planes[planeIndex] = set.planes[planeIndex];
        storage->pitches[planeIndex] = set.pitches[planeIndex];
        storage->rows[planeIndex] = rows;
    }
    storage->identifier = setIndex;
    lastProvided = setIndex;
    lastHeld = heldIdentifier;
    return true;
}

bool PictureRenderer::Upload(const Frame &frame, int storageIdentifier)
{
    if (!MakeShaders())
        return false;
    if (storageIdentifier >= 0 && storageIdentifier < static_cast<int>(sets.size())) {
        TextureSet &set = sets[static_cast<size_t>(storageIdentifier)];
        set.width = frame.width;
        set.height = frame.height;
        set.lastUse = ++useCount;
        lastUploaded = storageIdentifier;
        return true;
    }

    // A frame of the title's own, or one the decoder had no storage for: copied into a set the decoder does not hold.
    const int setIndex = TakeSet(lastProvided, lastHeld);
    if (setIndex < 0)
        return false;
    TextureSet &set = sets[static_cast<size_t>(setIndex)];
    const std::array<const Plane *, PLANES> planes = {&frame.luma, &frame.blueDifference, &frame.redDifference};
    // The chroma planes cover the picture at half its size, rounded up.
    const std::array<uint32_t, PLANES> rows = {frame.height, (frame.height + 1) / 2, (frame.height + 1) / 2};
    for (uint32_t planeIndex = 0; planeIndex < PLANES; planeIndex++) {
        const Plane &plane = *planes[planeIndex];
        const uint32_t height = std::min(rows[planeIndex], plane.height);
        if (!ReservePlane(set, planeIndex, AlignUp(std::max(plane.width, 1u), PITCH_ALIGNMENT), height))
            return false;
        CopyPlane(plane, height, set.planes[planeIndex], set.pitches[planeIndex]);
    }
    set.width = frame.width;
    set.height = frame.height;
    lastUploaded = setIndex;
    return true;
}

void PictureRenderer::Draw(const PictureArea &source, const Rectangle &target, uint32_t targetWidth, uint32_t targetHeight)
{
    if (lastUploaded < 0 || targetWidth == 0 || targetHeight == 0)
        return;
    TextureSet &set = sets[static_cast<size_t>(lastUploaded)];
    static_cast<void>(gpu::ClaimState(STATE_OWNER));

    // The vertex program goes at the end of program memory, out of the way of other clients' programs at its start.
    gpu::SetViewport(0, 0, static_cast<int>(targetWidth), static_cast<int>(targetHeight), 0.0f, 1.0f);
    if (!program.Load(shader::PROGRAM_SLOTS - program.GetSlotCount()))
        return;
    program.Bind();

    constexpr uint32_t VERTEX_ATTRIBUTES = 16;
    const gpu::WindowClipWords windowClip = gpu::WindowClipForTarget(targetWidth, targetHeight);
    gpu::PushBuffer push = gpu::BeginPush();
    conversion.Write(push);
    push.SetDepthTestEnabled(false)
        .SetDepthMask(false)
        .SetStencilTestEnabled(false)
        .SetAlphaTestEnabled(false)
        .SetBlendEnabled(false)
        .SetCullFaceEnabled(false)
        .SetFogEnabled(false)
        .SetColorMask(gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE | gpu::COLOR_MASK_ALPHA)
        .SetControl0(true, false, true, true, false)
        // The window clip covers the whole target: another client leaves its own, the screen's for OpenGL and the
        // canvas, which would cut a texture larger than the screen (DrawFrameToTexture).
        .Method(NV097_SET_WINDOW_CLIP_TYPE, 0)
        .Method(NV097_SET_WINDOW_CLIP_HORIZONTAL, windowClip.horizontal)
        .Method(NV097_SET_WINDOW_CLIP_VERTICAL, windowClip.vertical);
    // The vertices come inline: no vertex arrays.
    for (uint32_t attribute = 0; attribute < VERTEX_ATTRIBUTES; attribute++)
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0);
    for (uint32_t stage = 0; stage < PLANES; stage++) {
        uint32_t width = stage == 0 ? set.width : (set.width + 1) / 2;
        uint32_t height = stage == 0 ? set.height : (set.height + 1) / 2;
        push.SetTextureOffset(stage, gpu::PhysicalAddressOf(set.planes[stage]))
            .SetTextureFormat(stage, TEXTURE_DMA_OBJECT, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::Y8, 1, 0, 0, 0)
            .SetTextureControl0(stage, true, 0, 0)
            .SetTexturePitch(stage, set.pitches[stage])
            .SetTextureImageRectangle(stage, width, height)
            .SetTextureFilter(stage, 0, gpu::ConvolutionKernel::GAUSSIAN_3, gpu::TextureFilter::LINEAR, gpu::TextureFilter::LINEAR, false, false, false,
                              false)
            .SetTextureAddress(stage, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE, false,
                               gpu::TextureAddress::CLAMP_TO_EDGE, false, false);
    }
    push.SetTextureControl0(3, false, 0, 0);

    // The quad in clip space, corners clockwise from the top left; Y's texel coordinates, Cb's and Cr's at half.
    auto across = [targetWidth](int x) {
        return 2.0f * (static_cast<float>(x) - VIEWPORT_PIXEL_OFFSET) / static_cast<float>(targetWidth) - 1.0f;
    };
    auto down = [targetHeight](int y) {
        return 1.0f - 2.0f * (static_cast<float>(y) - VIEWPORT_PIXEL_OFFSET) / static_cast<float>(targetHeight);
    };
    const float left = across(target.x);
    const float right = across(target.x + target.width);
    const float top = down(target.y);
    const float bottom = down(target.y + target.height);
    const float corners[4][4] = {
        {left, top, source.x, source.y},
        {right, top, source.x + source.width, source.y},
        {right, bottom, source.x + source.width, source.y + source.height},
        {left, bottom, source.x, source.y + source.height},
    };
    push.Begin(gpu::Primitive::QUADS);
    for (const auto &corner : corners) {
        push.SetTextureCoordinates(0, corner[2], corner[3], 0.0f)
            .SetTextureCoordinates(1, corner[2] * 0.5f, corner[3] * 0.5f, 0.0f)
            .SetTextureCoordinates(2, corner[2] * 0.5f, corner[3] * 0.5f, 0.0f)
            .Vertex(corner[0], corner[1], 0.5f, 1.0f);
    }
    push.End();
    // The stages are left off, so a client that does not send its texture state draws with none of these textures.
    for (uint32_t stage = 0; stage < PLANES; stage++)
        push.SetTextureControl0(stage, false, 0, 0);
    gpu::EndPush(push);
    set.fence = gpu::InsertFence();
}

}  // namespace xodk::media::video
