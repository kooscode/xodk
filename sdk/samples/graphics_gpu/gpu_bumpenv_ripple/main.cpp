// SPDX-License-Identifier: CC0-1.0 AND MIT
// SPDX-FileCopyrightText: 2020 Voxel9
// SPDX-FileCopyrightText: 2026 XODK contributors

// Bump-environment ripple: a picture on a quad, and below it the same picture tilted like a water surface, each pixel's
// texture coordinates offset by a scrolling DS/DT map (texture stage 1 in BUMP_ENVIRONMENT_MAP mode, the ps.1.1 texbem
// instruction). A port of Voxel9's xbox-xgu-examples bumpenv_ripple (CC0): its Cg and nvparse shaders rewritten as
// vs.1.1 and ps.1.1 text for xodk::graphics::shader, its DS/DT map computed from the wave picture when the title starts.

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <xodk.hpp>
#include <thread>
#include <vector>

using namespace xodk::graphics;
using namespace xodk::math;

namespace {

struct [[gnu::packed]] Vertex {
    float position[3];
    float textureCoordinates[2];
};

// A quad as a triangle strip, one unit wide, facing +Z.
constexpr Vertex QUAD[] = {
    {{0.5f, 0.5f, 0.0f}, {1.0f, 0.0f}},
    {{0.5f, -0.5f, 0.0f}, {1.0f, 1.0f}},
    {{-0.5f, 0.5f, 0.0f}, {0.0f, 0.0f}},
    {{-0.5f, -0.5f, 0.0f}, {0.0f, 1.0f}},
};

// The quad in clip space; texture coordinates 1 for the picture, 0 for the DS/DT map, scrolled down by the ripple constant.
constexpr const char *VERTEX_PROGRAM = R"(vs.1.1
; constant model c0 4
; constant viewProjection c4 4
; constant ripple c8
m4x4 r0, v0, c0
m4x4 oPos, r0, c4
mov oT1.xy, v9
mov oT0.x, v9.x
add oT0.y, v9.y, c8.x
)";

// The picture as it is (stage 1 an ordinary 2D texture, stage 0 off).
constexpr const char *PICTURE_SHADER = R"(ps.1.1
tex t1
mov r0, t1
)";

// The DS/DT map in stage 0 offsets stage 1's coordinates: (s, t) + bump matrix * (ds, dt).
constexpr const char *RIPPLE_SHADER = R"(ps.1.1
tex t0
texbem t1, t0
mov r0, t1
)";

constexpr uint32_t TEXTURE_SIZE = 512;
constexpr uint32_t LOG2_TEXTURE_SIZE = 9;

// The ripple moves the picture by up to 32 texels either way: 32 / 512 of its normalised coordinates.
constexpr float RIPPLE_TEXELS = 32.0f;

// The DS/DT map (G8B8: ds in blue, the low byte; dt in green), signed, from the wave picture's red and green.
void *CreateRippleMap(const image::Image &waves)
{
    std::vector<uint16_t> linear(static_cast<size_t>(waves.width) * waves.height);
    for (size_t index = 0; index < linear.size(); index++) {
        uint32_t pixel = waves.pixels[index];
        auto ds = static_cast<uint8_t>(((pixel >> 16) & 0xFF) - 128);
        auto dt = static_cast<uint8_t>(((pixel >> 8) & 0xFF) - 128);
        linear[index] = static_cast<uint16_t>(ds | (dt << 8));
    }
    void *map = gpu::AllocateMemory(linear.size() * sizeof(uint16_t));
    if (map != nullptr) {
        gpu::SwizzleRectangle(reinterpret_cast<const uint8_t *>(linear.data()), waves.width, waves.height, static_cast<uint8_t *>(map), waves.width * 2,
                              2);
    }
    return map;
}

// Texture stage 0: the DS/DT map, signed, wrapping; stage 1: the picture, clamped.
void SetTextures(const void *rippleMap, const void *picture)
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetTextureOffset(0, gpu::PhysicalAddressOf(rippleMap))
        .SetTextureFormat(0, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::G8B8_SWIZZLED, 1, LOG2_TEXTURE_SIZE, LOG2_TEXTURE_SIZE, 0)
        .SetTextureAddress(0, gpu::TextureAddress::WRAP, false, gpu::TextureAddress::WRAP, false, gpu::TextureAddress::WRAP, false, false)
        .SetTextureControl0(0, true, 0, 0xFFF)
        .SetTextureFilter(0, 0, gpu::ConvolutionKernel::QUINCUNX, gpu::TextureFilter::LINEAR, gpu::TextureFilter::LINEAR, true, true, true, true)
        .SetTextureOffset(1, gpu::PhysicalAddressOf(picture))
        .SetTextureFormat(1, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::A8R8G8B8_SWIZZLED, 1, LOG2_TEXTURE_SIZE, LOG2_TEXTURE_SIZE, 0)
        .SetTextureAddress(1, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE,
                           false, false)
        .SetTextureControl0(1, true, 0, 0xFFF)
        .SetTextureFilter(1, 0, gpu::ConvolutionKernel::QUINCUNX, gpu::TextureFilter::LINEAR, gpu::TextureFilter::LINEAR, false, false, false, false)
        .SetTextureControl0(2, false, 0, 0xFFF)
        .SetTextureControl0(3, false, 0, 0xFFF);
    gpu::EndPush(push);
}

void SetVertexArrays(const Vertex *vertices)
{
    gpu::PushBuffer push = gpu::BeginPush();
    for (uint32_t attribute = 0; attribute < 16; attribute++)
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0);
    push.SetVertexArrayFormat(gpu::VertexAttribute::POSITION, gpu::VertexFormat::FLOAT, 3, sizeof(Vertex))
        .SetVertexArrayOffset(gpu::VertexAttribute::POSITION, gpu::PhysicalAddressOf(&vertices->position))
        .SetVertexArrayFormat(gpu::VertexAttribute::TEXTURE0, gpu::VertexFormat::FLOAT, 2, sizeof(Vertex))
        .SetVertexArrayOffset(gpu::VertexAttribute::TEXTURE0, gpu::PhysicalAddressOf(&vertices->textureCoordinates));
    gpu::EndPush(push);
}

// Draws the quad moved by model with the pixel setup pixels.
void DrawQuad(const shader::VertexProgram &program, const shader::PixelSetup &pixels, const Matrix4 &model, float ripple)
{
    const float rippleConstant[4] = {ripple, 0.0f, 0.0f, 0.0f};
    pixels.Bind();
    bool set = program.SetConstantMatrix("model", model.Data()) && program.SetConstant("ripple", rippleConstant);
    if (!set)
        std::printf("gpu_bumpenv_ripple: a constant name is missing from the vertex program\n");
    gpu::DrawArrays(gpu::Primitive::TRIANGLE_STRIP, 0, sizeof(QUAD) / sizeof(QUAD[0]));
}

bool Assemble(shader::VertexProgram &program, shader::PixelSetup &picture, shader::PixelSetup &ripple)
{
    if (program.Assemble(VERTEX_PROGRAM) != shader::AssembleResult::SUCCESS) {
        std::printf("gpu_bumpenv_ripple: vertex program: %s\n", program.GetDiagnostic().message);
        return false;
    }
    for (auto [setup, text] : {std::pair{&picture, PICTURE_SHADER}, std::pair{&ripple, RIPPLE_SHADER}}) {
        if (setup->Assemble(text) != shader::AssembleResult::SUCCESS) {
            std::printf("gpu_bumpenv_ripple: pixel shader: %s\n", setup->GetDiagnostic().message);
            return false;
        }
    }
    // What the text cannot say: how far the DS/DT values move the coordinates.
    float step = RIPPLE_TEXELS / static_cast<float>(TEXTURE_SIZE);
    ripple.textureStages[1].bumpMatrix[0] = step;
    ripple.textureStages[1].bumpMatrix[3] = step;
    return ripple.Validate() == shader::AssembleResult::SUCCESS && program.Load();
}

void WaitUntilIdle()
{
    while (gpu::IsBusy()) {
        // Waits for the GPU to finish the frame's methods.
    }
}

}  // namespace

int main()
{
    if (!video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    gpu::InitializeResult started = gpu::Initialize();
    if (started != gpu::InitializeResult::SUCCESS) {
        xodk::debug::screen::Print("GPU: %s\n", gpu::DescribeInitializeResult(started));
        std::this_thread::sleep_for(std::chrono::seconds(2));
        return 1;
    }
    gpu::ShowFrontBuffer();
    int width = static_cast<int>(gpu::GetFramebufferWidth());
    int height = static_cast<int>(gpu::GetFramebufferHeight());

    static shader::VertexProgram program;
    static shader::PixelSetup pictureSetup;
    static shader::PixelSetup rippleSetup;
    image::Image picture;
    image::Image waves;
    bool loaded = image::Load("D:\\media\\xodk.png", &picture) == image::LoadResult::SUCCESS
                  && image::Load("D:\\media\\waves.png", &waves) == image::LoadResult::SUCCESS && picture.width == TEXTURE_SIZE
                  && waves.width == TEXTURE_SIZE;
    void *pictureTexture = loaded ? image::CreateTexture(picture, image::TextureLayout::SWIZZLED) : nullptr;
    void *rippleMap = loaded ? CreateRippleMap(waves) : nullptr;
    auto *vertices = static_cast<Vertex *>(gpu::AllocateMemory(sizeof(QUAD)));
    if (!Assemble(program, pictureSetup, rippleSetup) || pictureTexture == nullptr || rippleMap == nullptr || vertices == nullptr) {
        std::printf("gpu_bumpenv_ripple: cannot start\n");
        std::this_thread::sleep_for(std::chrono::seconds(2));
        return 1;
    }
    std::printf("gpu_bumpenv_ripple: shaders assembled (%u vertex program slots)\n", program.GetSlotCount());
    memcpy(vertices, QUAD, sizeof(QUAD));

    // The camera at (0, -0.3, 1) looking down -Z, with the xgu examples' projection.
    float fieldOfView = 2.0f * std::atan(3.0f / std::numbers::pi_v<float>);
    Matrix4 viewProjection = MakePerspective(fieldOfView, static_cast<float>(width) / static_cast<float>(height), 1.0f, 10000.0f)
                             * MakeTranslation({0.0f, 0.3f, -1.0f});
    // The picture upright at the origin; the water below and in front of it, tilted back 45 degrees and mirrored.
    Matrix4 pictureModel = MakeTranslation({0.0f, 0.0f, 0.0f});
    Matrix4 waterModel = MakeTranslation({0.0f, -0.85f, 0.35f}) * MakeScaling({1.0f, -1.0f, 1.0f}) * MakeRotationX(std::numbers::pi_v<float> / 4.0f);
    float ripple = 0.0f;
    for (;;) {
        gpu::WaitForVerticalBlank();
        gpu::RewindPushBuffer();
        gpu::TargetBackBuffer();
        gpu::ClearDepthStencil(0, 0, width, height);
        gpu::Fill(0, 0, width, height, 0xFF000000);
        WaitUntilIdle();

        gpu::PushBuffer push = gpu::BeginPush();
        push.SetCullFaceEnabled(false).SetDepthTestEnabled(true);
        gpu::EndPush(push);
        program.Bind();
        if (!program.SetConstantMatrix("viewProjection", viewProjection.Data()))
            std::printf("gpu_bumpenv_ripple: a constant name is missing from the vertex program\n");
        SetTextures(rippleMap, pictureTexture);
        SetVertexArrays(vertices);
        DrawQuad(program, pictureSetup, pictureModel, ripple);
        DrawQuad(program, rippleSetup, waterModel, ripple);
        ripple += 0.002f;

        WaitUntilIdle();
        while (!gpu::FinishFrame()) {
            // Both back buffers are still queued; the next vertical blank frees one.
        }
    }
}
