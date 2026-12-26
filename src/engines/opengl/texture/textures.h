// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Texture objects: their images in GL's terms (a size and internal
// format per level and cube face), their sampling state, and their storage in GPU memory as the NV2A reads it:
//   - swizzled: power-of-two 1D, 2D, 3D and cube map textures, with their mipmap levels one after the other (a cube map's
//     faces 128 bytes aligned, each with its levels);
//   - linear: textures whose sides are not powers of two (2D, as NV_texture_rectangle: level 0 only, clamped, the
//     texture matrix scales GL's 0 to 1 coordinates to texels), GL_TEXTURE_RECTANGLE textures and 1D and 2D depth
//     textures, rows 64 bytes apart (the NV2A requires it);
//   - compressed: DXT1, DXT3 and DXT5 blocks, row after row (never swizzled), powers of two; from glCompressedTexImage,
//     or compressed on upload from glTexImage's pixels (texture/compression.cpp).
// Paletted textures (EXT_paletted_texture) keep 8-bit indices into an A8R8G8B8 palette of their own or the shared one.

#pragma once

#include "engines/opengl/state/state.h"
#include "graphics/image/image_private.h"
#include <optional>

namespace xodk::graphics::gl {

inline constexpr int MAX_TEXTURE_LEVELS = 13;  // 4096 down to 1
inline constexpr int CUBE_FACES = 6;
inline constexpr int MAX_3D_TEXTURE_SIZE = 512;
inline constexpr int MAX_CUBE_MAP_TEXTURE_SIZE = 4096;
inline constexpr int MAX_RECTANGLE_TEXTURE_SIZE = 4096;
inline constexpr float MAX_TEXTURE_ANISOTROPY = 8.0f;
inline constexpr float MAX_TEXTURE_LOD_BIAS = 15.0f;
inline constexpr int PALETTE_ENTRIES = 256;

// --- Formats (texture/formats.cpp)

// How texels are kept in GPU memory (the NV2A formats, swizzled or linear).
enum class Storage : uint8_t {
    BGRA8,     // A8R8G8B8: bytes blue, green, red, alpha
    RGBA8,     // A8B8G8R8: bytes red, green, blue, alpha
    R5G6B5,
    A1R5G5B5,
    A4R4G4B4,
    L8,        // Y8: luminance, alpha 1
    A8,        // alpha, colour 1
    I8,        // AY8: intensity in every channel
    L8A8,      // A8Y8: bytes luminance, alpha
    INDEX8,    // I8_A8R8G8B8: indices into a palette (swizzled only)
    DXT1,
    DXT3,
    DXT5,
    // NV_texture_shader's formats (texture/shader_formats.cpp); signed channels are two's complement, -127 to 127 for
    // -1 to 1, and the stage's filter word marks them signed.
    SIGNED_BGRA8,           // A8R8G8B8: bytes blue, green, red, alpha, all signed
    SIGNED_RGB_BGRA8,       // A8R8G8B8: red, green and blue signed, alpha unsigned
    DSDT8,                  // G8B8: bytes ds, dt, both signed
    DSDT8_MAG8,             // X8R8G8B8: bytes ds, dt (signed), magnitude, unused
    DSDT8_MAG8_INTENSITY8,  // A8R8G8B8: bytes ds, dt (signed), magnitude, intensity
    HILO16,                 // YB16YA16: lo in the low 16 bits, hi in the high 16 bits
    SIGNED_HILO16,          // the same, both signed (-32767 to 32767)
    // ARB_depth_texture's formats (texture/depth_formats.cpp), laid out as the depth buffers they can be drawn as.
    DEPTH16,                // Z16: 16-bit depth
    DEPTH24_STENCIL8,       // Z24S8: stencil in the low byte, 24-bit depth above it
};

// GL's base internal formats (GL 1.5 table 3.15): what the texture environment sees of a texture.
enum class BaseFormat : uint8_t {
    ALPHA,
    LUMINANCE,
    LUMINANCE_ALPHA,
    INTENSITY,
    RGB,
    RGBA,
    // NV_texture_shader: two 16-bit components, the texture offset groups (ds, dt; magnitude; intensity).
    HILO,
    DSDT,
    DSDT_MAG,
    DSDT_MAG_INTENSITY,
    // ARB_depth_texture: the environment sees luminance, intensity or alpha as GL_DEPTH_TEXTURE_MODE says.
    DEPTH,
};

// An internal format the hardware has: its base format, how it is stored, and whether it is compressed (S3TC).
struct InternalFormat {
    BaseFormat base;
    Storage storage;
    bool compressed;
};

// The storage of internalFormat for pixels given as userFormat (the layout that keeps the upload a copy where one
// exists); empty for a format XODK does not take (GL_INVALID_VALUE). With compressedUpload the S3TC formats are their
// blocks (glCompressedTexImage); without it they are uncompressed: glTexImage compresses only where
// FindCompressingFormat says so, in place of this.
[[nodiscard]] std::optional<InternalFormat> FindInternalFormat(GLenum internalFormat, GLenum userFormat, GLenum userType, bool compressedUpload);

// --- Compressed images (texture/compressed_image_upload.cpp)

// UploadCompressedImage (<xodk/graphics/gl.hpp>) of blocks held elsewhere (the C API's).
[[nodiscard]] bool UploadCompressedImage(const image::CompressedImageView &image);

// --- S3TC compression on upload (texture/compression.cpp)

// The compressed format glTexImage2D stores pixels of an S3TC internal format in (2D and cube map images whose sides are
// powers of two, given in a colour format), or empty for another internal format. The generic GL_COMPRESSED_RGB and
// GL_COMPRESSED_RGBA stay uncompressed.
[[nodiscard]] std::optional<InternalFormat> FindCompressingFormat(GLenum internalFormat);

// Compresses a 4 x 4 block of RGBA bytes (row after row) into a block of storage (DXT1, DXT3 or DXT5): DXT1 of an RGBA
// base keeps one bit of alpha (texels below 128 transparent), of an RGB base none.
void CompressBlock(const uint8_t *rgba, Storage storage, BaseFormat base, uint8_t *block);

// Bytes per texel of a storage (0 for the compressed ones), and bytes per 4x4 block of the compressed ones.
[[nodiscard]] uint32_t BytesPerTexel(Storage storage);
[[nodiscard]] uint32_t BytesPerBlock(Storage storage);
[[nodiscard]] bool IsCompressed(Storage storage);

// The NV2A format of a storage, swizzled or linear; empty when the hardware has no such format (INDEX8 and DXT are
// never linear; DXT's formats are the same either way).
[[nodiscard]] std::optional<gpu::TextureFormat> HardwareFormat(Storage storage, bool swizzled);

// Whether format and type are a pair glTexImage takes (GL 1.5 tables 3.5, 3.6, 3.8), and the bytes of one pixel.
[[nodiscard]] bool IsValidPixelFormat(GLenum format, GLenum type);
[[nodiscard]] uint32_t PixelBytes(GLenum format, GLenum type);

// The bit sizes of a storage's channels as glGetTexLevelParameter reports them (red, green, blue, alpha, luminance,
// intensity), for its base format.
struct ChannelSizes {
    int red;
    int green;
    int blue;
    int alpha;
    int luminance;
    int intensity;
};

[[nodiscard]] ChannelSizes ChannelSizesOf(Storage storage, BaseFormat base);

// --- NV_texture_shader's formats (texture/shader_formats.cpp)

// The signed internal formats (GL_SIGNED_RGBA8_NV, ...), GL_HILO_NV and the texture offset formats (GL_DSDT_NV, ...);
// empty for another format.
[[nodiscard]] std::optional<InternalFormat> FindShaderInternalFormat(GLenum internalFormat);

// Whether a storage is one of NV_texture_shader's (its texels are written through ConvertShaderRow).
[[nodiscard]] bool IsShaderStorage(Storage storage);

// The channels of a storage the texture stage reads as signed (the filter word's RSIGNED, GSIGNED, BSIGNED, ASIGNED).
struct SignedChannels {
    bool red;
    bool green;
    bool blue;
    bool alpha;
};

[[nodiscard]] SignedChannels SignedChannelsOf(Storage storage);

// Whether pixels of format can be given for a texture of base format: GL_HILO_NV only for HILO textures, the DSDT
// formats only for texture offset ones, and the colour formats only for colour ones (else GL_INVALID_OPERATION).
[[nodiscard]] bool PixelFormatFitsBase(GLenum format, BaseFormat base);

// count pixels of format and type (GL's colour formats, GL_HILO_NV, GL_DSDT_NV, GL_DSDT_MAG_NV, GL_DSDT_MAG_VIB_NV) as
// texels of a shader storage for a texture of base format, signed values kept.
void ConvertShaderRow(const uint8_t *source, GLenum format, GLenum type, bool swapBytes, uint32_t count, Storage storage, BaseFormat base,
                      uint8_t *texels);

// count RGBA bytes (0 to 1) as texels of a shader storage, and texels of one as RGBA bytes (negative values read 0).
void EncodeShaderTexels(const uint8_t *rgba, uint32_t count, Storage storage, BaseFormat base, uint8_t *texels);
void DecodeShaderTexels(const uint8_t *texels, uint32_t count, Storage storage, uint8_t *rgba);

// The level below one of width x height x depth texels (tight) of a shader storage, with a box filter of the signed
// values.
[[nodiscard]] std::vector<uint8_t> DownsampleShaderTexels(const std::vector<uint8_t> &texels, uint32_t width, uint32_t height, uint32_t depth,
                                                          Storage storage);

// What a texture shader stage that samples a texture produces (NV_texture_shader table 3.D: the shader result type).
enum class ShaderResultType : uint8_t {
    UNSIGNED_RGBA,
    SIGNED_RGBA,
    MIXED_RGBA,  // GL_SIGNED_RGB_UNSIGNED_ALPHA_NV
    UNSIGNED_HILO,
    SIGNED_HILO,
    DSDT,
    DSDT_MAG,
    DSDT_MAG_INTENSITY,
};

[[nodiscard]] ShaderResultType ShaderResultTypeOf(Storage storage);

// --- ARB_depth_texture's formats (texture/depth_formats.cpp)

// GL_DEPTH_COMPONENT (24 bits), GL_DEPTH_COMPONENT16, 24 and 32 (24 bits), GL_DEPTH_STENCIL_EXT and
// GL_DEPTH24_STENCIL8_EXT; empty for another format.
[[nodiscard]] std::optional<InternalFormat> FindDepthInternalFormat(GLenum internalFormat);

[[nodiscard]] bool IsDepthStorage(Storage storage);

// Whether format is GL_DEPTH_COMPONENT or GL_DEPTH_STENCIL_EXT, and whether format and type are a pair glTexImage takes
// for depth (GL_DEPTH_STENCIL_EXT only as GL_UNSIGNED_INT_24_8_EXT).
[[nodiscard]] bool IsDepthPixelFormat(GLenum format);
[[nodiscard]] bool IsValidDepthPixelFormat(GLenum format, GLenum type);

// The largest depth value of a depth storage: 0xFFFF or 0xFFFFFF.
[[nodiscard]] float DepthMaximumOf(Storage storage);

// The NV2A format a depth texture samples as: with GL_TEXTURE_COMPARE_MODE GL_COMPARE_R_TO_TEXTURE the depth formats (the
// stage compares each texel with r); without it the 16-bit depth as A8Y8 and the 24-bit depth as A8R8G8B8, whose alpha is
// the depth's top 8 bits (DepthReadsAlpha).
[[nodiscard]] gpu::TextureFormat DepthHardwareFormat(Storage storage, bool swizzled, bool compare);

// Whether a texture stage reads a depth texture's value from the alpha channel: a depth texture without the compare.
[[nodiscard]] bool DepthReadsAlpha(const TextureObject &texture);

// Whether the texture is a depth texture that its stage compares with r (GL_COMPARE_R_TO_TEXTURE).
[[nodiscard]] bool ComparesDepth(const TextureObject &texture);

// count pixels of a depth format and type as texels of a depth storage (depth from 0 to 1 onto the integer range;
// GL_UNSIGNED_INT_24_8_EXT as it is).
void ConvertDepthRow(const uint8_t *source, GLenum format, GLenum type, bool swapBytes, uint32_t count, Storage storage, uint8_t *texels);

// count depth texels as RGBA bytes (the depth's top 8 bits in every channel), and RGBA bytes (red) as depth texels.
void DecodeDepthTexels(const uint8_t *texels, uint32_t count, Storage storage, uint8_t *rgba);
void EncodeDepthTexels(const uint8_t *rgba, uint32_t count, Storage storage, uint8_t *texels);

// --- Pixels in client memory: where each row and image starts (GL 1.5 §3.6.4)

struct PixelLayout {
    const uint8_t *pixels;
    size_t rowBytes;    // from one row to the next
    size_t imageBytes;  // from one image (3D slice) to the next
    uint32_t pixelBytes;
};

// The layout of a width x height x depth image of format and type at pixels under the unpack (or pack) state.
[[nodiscard]] PixelLayout LayoutOf(const PixelStore &store, const void *pixels, GLsizei width, GLsizei height, GLenum format, GLenum type);

// The bytes such an image takes in client memory, from pixels to its last byte.
[[nodiscard]] size_t ImageBytes(const PixelStore &store, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type);

// A row of count pixels of format and type as red, green, blue, alpha bytes (GL's conversion to RGBA, §3.6.4; an index
// for GL_COLOR_INDEX goes in every channel); swapBytes reverses the bytes of multi-byte components.
void UnpackRow(const uint8_t *source, GLenum format, GLenum type, bool swapBytes, uint32_t count, uint8_t *rgba);

// count RGBA pixels as texels of a storage, for a texture of base format (GL's conversion to the base format: luminance
// and intensity take red; formats without alpha store 1).
void EncodeTexels(const uint8_t *rgba, uint32_t count, Storage storage, BaseFormat base, uint8_t *texels);

// count texels of a storage as RGBA bytes (a palette index as itself in every channel).
void DecodeTexels(const uint8_t *texels, uint32_t count, Storage storage, uint8_t *rgba);

// Whether pixels of format and type are laid out as a storage's texels already (so an upload is a copy).
[[nodiscard]] bool IsStorageLayout(GLenum format, GLenum type, Storage storage);

// count RGBA pixels packed as format and type (glGetTexImage: GL_RGBA, GL_BGRA, GL_RGB, GL_BGR, GL_RED, GL_GREEN,
// GL_BLUE, GL_ALPHA, GL_LUMINANCE, GL_LUMINANCE_ALPHA in GL_UNSIGNED_BYTE or GL_FLOAT); false for another pair.
[[nodiscard]] bool PackRow(const uint8_t *rgba, uint32_t count, GLenum format, GLenum type, uint8_t *destination);

// --- Texture objects

// One image of a texture: a level of one face, as glTexImage specified it.
struct TextureLevel {
    bool defined = false;
    GLsizei width = 0;
    GLsizei height = 0;
    GLsizei depth = 0;
    GLint border = 0;
    GLenum internalFormat = 1;
    BaseFormat base = BaseFormat::RGBA;
    Storage storage = Storage::RGBA8;
    bool compressed = false;
};

// Where a texture's texels are in GPU memory.
struct TextureStorage {
    uint8_t *memory = nullptr;
    // The memory is the window's back buffer (texture/back_buffer_texture.cpp), not the texture's own: never freed with
    // the texture and never written by an upload.
    bool borrowed = false;
    size_t bytes = 0;
    Storage format = Storage::RGBA8;
    bool swizzled = true;
    // Level 0's size (powers of two unless linear), the levels in memory, and the faces (6 for a cube map).
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 0;
    uint32_t levelCount = 0;
    uint32_t faces = 1;
    // Linear: the bytes from one row to the next.
    uint32_t pitch = 0;
    // Each level's offset from its face's start, and from one face to the next.
    size_t levelOffsets[MAX_TEXTURE_LEVELS] = {};
    size_t faceBytes = 0;
};

struct TextureObject {
    GLuint name = 0;
    // The target it was first bound to (0 before that).
    GLenum target = 0;
    TextureLevel levels[CUBE_FACES][MAX_TEXTURE_LEVELS];
    // Table 6.16: sampling.
    GLenum minFilter = GL_NEAREST_MIPMAP_LINEAR;
    GLenum magFilter = GL_LINEAR;
    GLenum wrapS = GL_REPEAT;
    GLenum wrapT = GL_REPEAT;
    GLenum wrapR = GL_REPEAT;
    GLfloat borderColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    GLfloat minLod = -1000.0f;
    GLfloat maxLod = 1000.0f;
    GLint baseLevel = 0;
    GLint maxLevel = 1000;
    GLfloat lodBias = 0.0f;
    GLfloat maxAnisotropy = 1.0f;
    GLfloat priority = 1.0f;
    bool generateMipmap = false;
    // ARB_depth_texture and ARB_shadow: what the environment sees of a depth texture, and its compare.
    GLenum depthTextureMode = GL_LUMINANCE;
    GLenum compareMode = GL_NONE;
    GLenum compareFunction = GL_LEQUAL;
    // XODK's own: sampled with the convolution filter of this kernel (the multisampled buffers' resolve,
    // framebuffer/multisample.cpp).
    std::optional<gpu::ConvolutionKernel> convolution;
    // Attached as a framebuffer object's colour buffer once: its RGBA texels are kept as A8R8G8B8, which the GPU draws.
    bool drawnInto = false;
    TextureStorage storage;
    Palette palette;
    // When the GPU is done with the texels and with the palette.
    GpuUse use;
    GpuUse paletteUse;
    // The code that last uploaded its base image (UploadCallSite's return address), for the profiler's resources.
    uint32_t uploadSite = 0;
    // IsComplete's last answer and everything it depended on: textureLevelGeneration (bumped by every image definition
    // and storage change of any texture), the storage, the base and maximum levels, the minification filter and the
    // target. Draws ask once per bound texture per state change, and the full check walks every mipmap level.
    struct CompletenessMemo {
        uint32_t generation = 0;
        const uint8_t *memory = nullptr;
        uint32_t levelCount = 0;
        GLint baseLevel = 0;
        GLint maxLevel = 0;
        GLenum minFilter = 0;
        GLenum target = 0;
        bool complete = false;
    };
    mutable CompletenessMemo completeness;
    // WriteStage's arguments for this texture (emit/emit_textures.cpp) and everything they are worked out from:
    // textureLevelGeneration, the storage, the target sampled and the sampling parameters. A bind sends them again
    // without working them out (0.74 ms a frame of the Quake3 port's CPU samples on a 1.6, 200 draws a frame).
    struct StageInputs {
        uint32_t generation = 0;
        const uint8_t *memory = nullptr;
        Storage format = Storage::RGBA8;
        bool swizzled = false;
        TextureTarget target = TextureTarget::TWO_D;
        // parameterSerial as it was: the sampling parameters (filters, wrap modes, levels, level-of-detail clamps,
        // anisotropy, border colour, depth compare, convolution) as one number, so a write compares six fields, not
        // twenty (the comparison was the largest part of the texture stages in the Quake3 port's samples on a 1.6).
        uint32_t parameters = 0;

        bool operator==(const StageInputs &) const = default;
    };
    struct StageArguments {
        uint32_t offset = 0;
        bool cube = false;
        uint32_t dimensions = 2;
        gpu::TextureFormat format = gpu::TextureFormat::A8R8G8B8_SWIZZLED;
        uint32_t levels = 1;
        uint32_t logWidth = 0;
        uint32_t logHeight = 0;
        uint32_t logDepth = 0;
        gpu::TextureAddress u = gpu::TextureAddress::WRAP;
        gpu::TextureAddress v = gpu::TextureAddress::WRAP;
        gpu::TextureAddress p = gpu::TextureAddress::WRAP;
        uint32_t control0 = 0;
        uint32_t pitch = 0;
        gpu::TextureFilter minification = gpu::TextureFilter::LINEAR;
        gpu::TextureFilter magnification = gpu::TextureFilter::LINEAR;
        gpu::ConvolutionKernel kernel = gpu::ConvolutionKernel::GAUSSIAN_3;
        SignedChannels signedChannels{};
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t border = 0;
    };
    // Advanced by TextureParametersChanged whenever a sampling parameter is set (StageInputs::parameters).
    uint32_t parameterSerial = 0;
    struct StageMemo {
        bool known = false;
        StageInputs inputs;
        StageArguments arguments;
    };
    mutable StageMemo stage;
};

// The texture target of a GL target name (GL_TEXTURE_2D, ...; the cube map's faces are GL_TEXTURE_CUBE_MAP), or empty.
[[nodiscard]] std::optional<TextureTarget> FindTextureTarget(GLenum target);
[[nodiscard]] GLenum TargetName(TextureTarget target);

// The cube map face of a GL_TEXTURE_CUBE_MAP_POSITIVE_X ... target (0 to 5), or -1; 0 for the other targets.
[[nodiscard]] int CubeFaceOf(GLenum target);

// The texture bound to target on the active unit.
[[nodiscard]] TextureObject &BoundTexture(Context &context, TextureTarget target);

// The code that called the entry point uploading a texture image now (its return address; 0 outside one), kept with the
// texture so that the profiler's resources say where each was made. Made first thing in each image entry point with
// __builtin_return_address(0): the outermost one's caller counts (UploadCompressedImage calls glCompressedTexImage2D).
extern uint32_t uploadCallSite;

class UploadCallSite {
public:
    explicit UploadCallSite(const void *returnAddress)
    {
        if (uploadCallSite == 0) {
            uploadCallSite = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(returnAddress));
            owner = true;
        }
    }

    ~UploadCallSite()
    {
        if (owner)
            uploadCallSite = 0;
    }

    UploadCallSite(const UploadCallSite &) = delete;
    UploadCallSite &operator=(const UploadCallSite &) = delete;

private:
    bool owner = false;
};

// --- Images (texture/images.cpp)

// Whether texture can be sampled (GL 1.5 §3.8.10): its base level is defined, and (with a mipmap filter) every level
// down to 1 x 1 or the maximum level matches; a cube map's faces are square and alike. Textures stored linearly sample
// level 0 only and need only that.
[[nodiscard]] bool IsComplete(const TextureObject &texture);

// Bumped whenever any texture's images or storage change, which makes every texture's completeness memo stale
// (TextureObject::CompletenessMemo); TextureImagesChanged bumps it.
extern uint32_t textureLevelGeneration;

inline void TextureImagesChanged()
{
    textureLevelGeneration++;
}

// The base format the environment sees of a complete texture.
[[nodiscard]] BaseFormat BaseFormatOf(const TextureObject &texture);

// What glTexImage and glCompressedTexImage specify for a level of one face (face 0 unless a cube map), before its
// texels are written.
struct ImageSpecification {
    int face;
    GLint level;
    GLenum internalFormat;
    InternalFormat format;
    GLsizei width;
    GLsizei height;
    GLsizei depth;
    GLint border;
};

// Defines the image and makes room for it in the texture's storage (keeping the other levels when the storage stays);
// false (GL_OUT_OF_MEMORY recorded) when there is no memory.
[[nodiscard]] bool DefineImage(Context &context, TextureObject &texture, const ImageSpecification &image);

// Texels from client memory written to x, y, z (texels, without the border) of a level of a face; the image is defined.
struct ImageRegion {
    int face;
    GLint level;
    GLint x;
    GLint y;
    GLint z;
    GLsizei width;
    GLsizei height;
    GLsizei depth;
};

// Writes pixels of format and type (laid out by layout) into region, converting them to the storage's texels (into
// blocks for a compressed storage, whose region's x, y, width and height are multiples of 4 or reach the level's edge);
// generates the mipmap levels when the texture asks for it and region is in its base level (a compressed texture's when
// region is the whole level).
void WriteImage(Context &context, TextureObject &texture, const ImageRegion &region, const PixelLayout &layout, GLenum format, GLenum type);

// Writes compressed blocks (bytes of them, rows of blocks one after the other) into region (x, y, width and height
// multiples of 4 or reaching the level's edge).
void WriteCompressedImage(Context &context, TextureObject &texture, const ImageRegion &region, const uint8_t *blocks, size_t bytes);

// Writes the read surface's rectangle at GL window coordinates (x, y) into region (glCopyTexImage, glCopyTexSubImage;
// framebuffer/framebuffers.h's ReadFramebuffer reads it).
void CopyFramebuffer(Context &context, TextureObject &texture, const ImageRegion &region, GLint x, GLint y);

// Reads a level of a face as RGBA bytes (width x height x depth of them, rows and slices tight): glGetTexImage.
[[nodiscard]] std::vector<uint8_t> ReadImage(Context &context, TextureObject &texture, int face, GLint level);

// Where a level of a face starts in the texture's storage.
[[nodiscard]] uint8_t *ImageMemory(const TextureStorage &storage, int face, uint32_t level);

// Makes a texture's storage one the GPU draws into (EXT_framebuffer_object): A8B8G8R8 texels become A8R8G8B8 (waiting for
// the GPU to finish with them first). Other storages stay.
void MakeStorageRenderable(Context &context, TextureObject &texture);

// Lays a mipmapped cube map out again with its levels down to GL_TEXTURE_MAX_LEVEL only, when it has more and none of
// them is defined: the GPU steps from face to face by the level count it is told, which is every level of the storage
// (emit/emit_textures.cpp), so this is how the maximum level is kept. A cube map with levels past the maximum defined
// keeps them, and is sampled down to its smallest level.
void FitCubeMapLevels(Context &context, TextureObject &texture);

// Reads a compressed level's blocks (glGetCompressedTexImage); empty for an uncompressed level.
[[nodiscard]] std::vector<uint8_t> ReadCompressedImage(Context &context, TextureObject &texture, int face, GLint level);

// Generates the levels below the base level from it (GL_GENERATE_MIPMAP) with a box filter; compressed textures keep
// their levels. With allLevels (glGenerateMipmapEXT) a storage made without the levels gets them first, and every level
// down to 1 x 1 is defined.
void GenerateMipmaps(Context &context, TextureObject &texture, bool allLevels = false);

// Frees a texture's storage and palette once the GPU is done with them.
void FreeTexture(Context &context, TextureObject &texture);

// Sets a palette's entries from first on to count colours of format and type (glColorTable, glColorSubTable), making
// room for size entries (rounded up to the 32, 64, 128 or 256 the hardware takes); false when there is no memory.
[[nodiscard]] bool WritePalette(Context &context, Palette &palette, GpuUse &use, GLsizei size, GLint first, GLsizei count, const PixelLayout &layout,
                                GLenum format, GLenum type);

// The palette a paletted texture samples (its own, or the shared one while GL_SHARED_TEXTURE_PALETTE_EXT is on).
[[nodiscard]] const Palette &PaletteOf(const Context &context, const TextureObject &texture);

// Marks the texture groups dirty: a binding, enable, image or parameter changed.
void MarkTexturesDirty(Context &context);

// --- The texture stages (texture/stages.cpp)

// What a texture stage samples for a draw: the unit's highest-priority enabled target, when its texture is complete (with
// GL_TEXTURE_SHADER_NV on: the target of the unit's shader operation, when the stage is consistent).
// A sampling parameter of texture changed (glTexParameter, or the GL's own textures set up): its kept stage settings are
// worked out again at its next write (TextureObject::StageMemo).
// --- The window's back buffer as a texture (texture/back_buffer_texture.cpp)

// Each texture that is the window's back buffer (gl::UseBackBufferAsTexture) follows it to the next back buffer: called
// by the swap once the next frame's buffer is the one drawn.
void FollowBackBuffer(Context &context);

// The texture is no longer the window's back buffer (it is deleted, or takes storage of its own).
void ForgetBackBufferTexture(Context &context, const TextureObject &texture);

inline void TextureParametersChanged(TextureObject &texture)
{
    texture.parameterSerial++;
}

struct StageTexture {
    TextureObject *texture;
    TextureTarget target;
};

[[nodiscard]] std::optional<StageTexture> StageTextureOf(const Context &context, int unit);

// The texture bound to target on unit when it can be sampled (complete, with its palette), else null.
[[nodiscard]] TextureObject *SampleableTexture(const Context &context, int unit, TextureTarget target);

// Marks the textures and palettes the stages sample as in use by the draw about to be emitted.
void MarkTexturesUsed(Context &context);

// --- The texture environments as register combiners (texture/environment.cpp)

// Builds the fixed-function pixel setup from the texture units (GL 1.5 §3.8.13, ARB_texture_env_combine, _crossbar,
// _dot3): each unit's texture shader stage (its target, or off), one general combiner stage per unit that textures (one
// that passes the vertex colour on when none does), and the final combiner, which takes the last stage's result.
void BuildFixedFunctionPixels(const Context &context, shader::PixelSetup &setup);

}  // namespace xodk::graphics::gl
