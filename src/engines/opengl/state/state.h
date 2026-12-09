// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The OpenGL 1.5 context: its state in the attribute groups of the GL 1.5
// specification's state tables (§6.2), the dirty bits that say which groups the GPU has not seen yet, the immediate-mode
// batch and the staging memory for client arrays. What every folder of the GL core shares; the entry points are in
// api/, the emission in emit/, the vertex paths in geometry/.
//
// Rules: a gl* state call only writes the state and marks its group dirty; only draws, clears, glFinish and
// swaps write the push buffer.

#pragma once

#include "engines/opengl/state/fixed_function.h"
#include "engines/opengl/state/pixel_pipeline.h"
#include "engines/opengl/state/vertex_program.h"
#include <GL/gl.h>
#include <cglm/cglm.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <source_location>
#include <xodk/graphics/gl.hpp>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/shader.hpp>
#include <unordered_map>
#include <vector>

namespace xodk::graphics::gl {

// --- Implementation limits (GL 1.5 table 6.32 and on)

inline constexpr int MODEL_VIEW_STACK_DEPTH = 32;
inline constexpr int PROJECTION_STACK_DEPTH = 4;
inline constexpr int TEXTURE_STACK_DEPTH = 4;
inline constexpr int TEXTURE_UNITS = static_cast<int>(gpu::TEXTURE_STAGES);
inline constexpr int MAX_VIEWPORT_SIDE = 4096;
inline constexpr int MAX_LIGHTS = static_cast<int>(gpu::LIGHTS);
inline constexpr int MAX_TEXTURE_SIZE = 4096;
inline constexpr int SUBPIXEL_BITS = 4;

// --- Dirty bits: the state groups in the order they are emitted

enum class Dirty : uint64_t {
    SURFACE = 1ull << 0,           // the render target (the window's back buffer or multisampled buffers, or a framebuffer object)
    VIEWPORT = 1ull << 1,          // depth range, clip range, depth buffer control
    TRANSFORM = 1ull << 2,         // fixed-function mode, model-view, its inverse, the composite matrix
    TEXTURE_MATRICES = 1ull << 3,
    TEXTURE_GENERATION = 1ull << 4,
    LIGHTS = 1ull << 5,
    FOG = 1ull << 6,
    TEXTURE_UNITS = 1ull << 7,     // the four texture stages
    COMBINERS = 1ull << 8,
    RASTER = 1ull << 9,            // culling, front face, shade model, polygon modes
    BLEND = 1ull << 10,
    DEPTH = 1ull << 11,
    STENCIL = 1ull << 12,
    ALPHA_TEST = 1ull << 13,
    COLOR_MASK = 1ull << 14,
    SCISSOR = 1ull << 15,          // the window clip: the scissor box and the viewport
    // The register combiners' constants alone (glCombinerParameterfvNV, glCombinerStageParameterfvNV): COMBINERS
    // writes them too, and this group writes only them when nothing else of the combiners changed.
    COMBINER_CONSTANTS = 1ull << 16,
    // Only ALL_DIRTY sets it: what the GPU holds of the vertex formats, array offsets and current values is not known
    // (VertexSetupCache).
    VERTEX_SETUP = 1ull << 17,
    // glBindTexture changed the textures of the units in Context::reboundStages, and nothing else of the texture stages
    // changed: only those stages are sent (TEXTURE_UNITS sends them all).
    TEXTURE_BINDINGS = 1ull << 18,
    // The fixed-function groups (emit/fixed_function.cpp), from bit 40 on.
    CLIP_PLANES = 1ull << 40,
    LOGIC_OPERATION = 1ull << 41,
    POINTS_AND_LINES = 1ull << 42,  // point size, parameters and sprites; line width and smoothing
    STIPPLE = 1ull << 43,           // the polygon stipple pattern
    // The vertex programs (emit/emit_vertex_program.cpp), from bit 52 on.
    VERTEX_PROGRAM = 1ull << 52,     // the enable, the bound program, its two-sided colours
    PROGRAM_CONSTANTS = 1ull << 53,  // environment, local and program parameters, tracked and program matrices
    PROGRAM_RESIDENCY = 1ull << 54,  // only ALL_DIRTY sets it: another client may have changed the program memory
};

inline constexpr uint64_t ALL_DIRTY = ~0ull;

// --- The state groups (GL 1.5 §6.2)

// A matrix stack of DEPTH entries; the top is the current matrix.
template <int DEPTH>
struct MatrixStack {
    mat4 entries[DEPTH];
    int depth = 1;

    [[nodiscard]] mat4 &Top()
    {
        return entries[depth - 1];
    }

    [[nodiscard]] const mat4 &Top() const
    {
        return entries[depth - 1];
    }
};

// Table 6.4: transformation.
struct TransformState {
    GLenum matrixMode = GL_MODELVIEW;
    MatrixStack<MODEL_VIEW_STACK_DEPTH> modelView;
    MatrixStack<PROJECTION_STACK_DEPTH> projection;
    MatrixStack<TEXTURE_STACK_DEPTH> texture[TEXTURE_UNITS];
    // ARB_vertex_program's program matrices (GL_MATRIX0_ARB on; NV_vertex_program's GL_MATRIX0_NV on are the same).
    MatrixStack<PROGRAM_MATRIX_STACK_DEPTH> program[PROGRAM_MATRICES];
    // The active texture unit (glActiveTexture): the one glMatrixMode(GL_TEXTURE), glBindTexture, glTexEnv and the
    // texture enables work on.
    int activeTextureUnit = 0;
    GLint viewport[4] = {0, 0, 0, 0};
    GLfloat depthRange[2] = {0.0f, 1.0f};
    bool normalize = false;
};

// Table 6.11 and 6.12: the colour buffer and the depth and stencil buffers' control.
struct ColorBufferState {
    bool blend = false;
    bool dither = true;
    bool colorMask[4] = {true, true, true, true};
    GLfloat clearColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

struct DepthState {
    bool test = false;
    GLenum function = GL_LESS;
    bool writeMask = true;
    GLfloat clearValue = 1.0f;
};

struct StencilState {
    bool test = false;
    GLint clearValue = 0;
    GLuint writeMask = ~0u;
};

// GL's scissor box counts from the bottom left.
struct ScissorState {
    bool test = false;
    GLint box[4] = {0, 0, 0, 0};
};

// Table 6.10: multisampling (ARB_multisample), and NV_multisample_filter_hint's hint. The coverage values are recorded:
// the NV2A has no sample coverage masks GL can name.
struct MultisampleState {
    bool enabled = true;
    bool alphaToCoverage = false;
    bool alphaToOne = false;
    bool coverage = false;
    GLfloat coverageValue = 1.0f;
    bool coverageInvert = false;
    GLenum filterHint = GL_DONT_CARE;
};

// Table 6.5's current raster position (glRasterPos, glWindowPos: window x and y, depth 0 to 1, clip w), whether it is
// valid, its colour and texture coordinates; table 6.17's pixel zoom (glPixelZoom).
struct RasterState {
    GLfloat position[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    bool valid = true;
    GLfloat color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    GLfloat textureCoordinates[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    GLfloat zoomX = 1.0f;
    GLfloat zoomY = 1.0f;
};

// Table 6.9: polygons.
struct PolygonState {
    bool cullFace = false;
    GLenum cullFaceMode = GL_BACK;
    GLenum frontFace = GL_CCW;
    GLenum shadeModel = GL_SMOOTH;
};

// Table 6.5: the current values.
struct CurrentValues {
    GLfloat color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    GLfloat normal[3] = {0.0f, 0.0f, 1.0f};
    GLfloat secondaryColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    GLfloat fogCoordinate = 0.0f;
    GLfloat textureCoordinates[TEXTURE_UNITS][4] = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f},
                                                    {0.0f, 0.0f, 0.0f, 1.0f}};
    bool edgeFlag = true;
    // The generic attributes no conventional one is (1, 6, 7, 12-15), by number; the others alias the values above.
    GLfloat genericAttributes[GENERIC_ATTRIBUTES][4] = {
        {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 0.0f, 1.0f}};
};

// Tables 6.6-6.8: a client vertex array; pointer is an offset into buffer when buffer (the array buffer bound at
// gl*Pointer) is not 0. normalized: integers map onto 0 to 1 or -1 to 1 (colours and normals, GL 1.5 table 2.9; a
// generic attribute's array as glVertexAttribPointerARB says).
struct ClientArray {
    bool enabled = false;
    GLint size = 4;
    GLenum type = GL_FLOAT;
    GLsizei stride = 0;
    const void *pointer = nullptr;
    GLuint buffer = 0;
    bool normalized = false;
};

struct VertexArrayState {
    ClientArray vertex;
    ClientArray color{false, 4, GL_FLOAT, 0, nullptr, 0, true};
    ClientArray normal{false, 3, GL_FLOAT, 0, nullptr, 0, true};
    ClientArray secondaryColor{false, 3, GL_FLOAT, 0, nullptr, 0, true};
    ClientArray fogCoordinate{false, 1, GL_FLOAT, 0, nullptr, 0};
    ClientArray textureCoordinates[TEXTURE_UNITS];
    ClientArray edgeFlag{false, 1, GL_BOOL, 0, nullptr, 0};
    // The unit glTexCoordPointer and the texture coordinate array's enable work on (glClientActiveTexture).
    int clientActiveUnit = 0;
    // EXT_compiled_vertex_array's locked range (glLockArraysEXT); the draws do not depend on it.
    GLint lockedFirst = 0;
    GLsizei lockedCount = 0;
    // The generic attributes' arrays (glVertexAttribPointerARB, by number), and whether they are in use: while vertex
    // programs are on, an enabled one replaces the conventional array it aliases (and the others carry attributes of
    // their own); with them off they are not read.
    ClientArray generic[GENERIC_ATTRIBUTES];
    bool genericArraysInUse = false;
};

// --- Textures, pixel storage and buffer bindings (texture/textures.h, geometry/buffers.h)

struct TextureObject;
struct BufferObject;
struct DisplayListState;

// The texture targets a unit binds, lowest priority first (a unit samples its highest-priority enabled target).
enum class TextureTarget : uint8_t {
    ONE_D,
    TWO_D,
    THREE_D,
    RECTANGLE,
    CUBE_MAP,
};

inline constexpr int TEXTURE_TARGETS = 5;

// One argument of ARB_texture_env_combine: a source (GL_TEXTURE, GL_CONSTANT, GL_PRIMARY_COLOR, GL_PREVIOUS,
// GL_TEXTUREn) and an operand (GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA).
struct CombineArgument {
    GLenum source;
    GLenum operand;

    bool operator==(const CombineArgument &) const = default;
};

// The RGB or alpha function of GL_COMBINE (GL_REPLACE, GL_MODULATE, GL_ADD, GL_ADD_SIGNED, GL_INTERPOLATE,
// GL_SUBTRACT, GL_DOT3_RGB, GL_DOT3_RGBA), its three arguments and its scale (1, 2 or 4).
struct CombineFunction {
    GLenum function;
    CombineArgument arguments[3];
    GLfloat scale;

    bool operator==(const CombineFunction &) const = default;
};

// Table 6.19: a texture unit's environment.
struct TextureEnvironment {
    GLenum mode = GL_MODULATE;
    GLfloat color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    CombineFunction rgb{GL_MODULATE, {{GL_TEXTURE, GL_SRC_COLOR}, {GL_PREVIOUS, GL_SRC_COLOR}, {GL_CONSTANT, GL_SRC_ALPHA}}, 1.0f};
    CombineFunction alpha{GL_MODULATE, {{GL_TEXTURE, GL_SRC_ALPHA}, {GL_PREVIOUS, GL_SRC_ALPHA}, {GL_CONSTANT, GL_SRC_ALPHA}}, 1.0f};
    // GL_TEXTURE_FILTER_CONTROL's GL_TEXTURE_LOD_BIAS (GL 1.4). GL_POINT_SPRITE's GL_COORD_REPLACE is the point state's.
    GLfloat lodBias = 0.0f;

    bool operator==(const TextureEnvironment &) const = default;
};

// A texture unit: its enabled targets (a bit per TextureTarget), the texture bound to each target (never null: the
// default texture while 0 is bound) and its environment.
struct TextureUnit {
    uint8_t enabledTargets = 0;
    TextureObject *bound[TEXTURE_TARGETS] = {};
    TextureEnvironment environment;
};

// A palette of EXT_paletted_texture: up to 256 A8R8G8B8 colours in GPU memory, for one texture or shared.
struct Palette {
    uint8_t *memory = nullptr;
    GLsizei size = 0;
    GLenum internalFormat = GL_RGBA;
};

struct TextureState {
    TextureUnit units[TEXTURE_UNITS];
    // GL_SHARED_TEXTURE_PALETTE_EXT: every paletted texture uses the shared palette.
    bool sharedPalette = false;
};

// Tables 6.17-6.18: how pixels are laid out in memory, for unpacking (texture images) and packing (reads).
struct PixelStore {
    GLint rowLength = 0;
    GLint imageHeight = 0;
    GLint skipRows = 0;
    GLint skipPixels = 0;
    GLint skipImages = 0;
    GLint alignment = 4;
    bool swapBytes = false;
    bool lsbFirst = false;
};

struct PixelStoreState {
    PixelStore unpack;
    PixelStore pack;
};

// The buffers bound to GL_ARRAY_BUFFER and GL_ELEMENT_ARRAY_BUFFER (0: none).
struct BufferBindings {
    GLuint array = 0;
    GLuint elementArray = 0;
};

// When the GPU is done with an object's memory: whether a draw used it since the last fence, and that fence
// (state/resources.cpp).
struct GpuUse {
    bool pending = false;
    uint32_t fence = 0;
};

// The capabilities glEnable takes that are recorded (glIsEnabled answers) but not applied yet, one bit each
// (RecordedCapabilityBit).
using RecordedCapabilities = uint64_t;

struct State {
    TransformState transform;
    ColorBufferState color;
    DepthState depth;
    StencilState stencil;
    ScissorState scissor;
    PolygonState polygon;
    MultisampleState multisample;
    RasterState raster;
    CurrentValues current;
    VertexArrayState arrays;
    RecordedCapabilities recordedCapabilities = 0;
    // The fixed-function state.
    FixedFunctionState fixedFunction;
    TextureState texture;
    PixelStoreState pixelStore;
    BufferBindings buffers;
    // The pixel pipeline extensions (state/pixel_pipeline.h).
    RegisterCombinerState registerCombiners;
    TextureShaderState textureShaders;
};

// --- The immediate-mode batch

// The vertex attributes GL sends, in the NV2A's attribute order (geometry/geometry.h maps them to its slots); then the
// generic attributes of vertex programs that no conventional attribute is (vertex.attrib[n] for n 1, 6, 7, 12-15).
enum class Attribute : uint8_t {
    POSITION,
    NORMAL,
    COLOR,
    SECONDARY_COLOR,
    FOG_COORDINATE,
    TEXTURE0,
    TEXTURE1,
    TEXTURE2,
    TEXTURE3,
    GENERIC1,
    GENERIC6,
    GENERIC7,
    GENERIC12,
    GENERIC13,
    GENERIC14,
    GENERIC15,
};

inline constexpr uint32_t ATTRIBUTES = 16;
// A set of attributes, one bit per Attribute.
using AttributeMask = uint32_t;
// The attributes only vertex programs read.
inline constexpr AttributeMask PROGRAM_ONLY_ATTRIBUTES = 0xFE00;

// A vertex as the batch keeps it: every attribute (position 4 floats, normal 3, colour 4, secondary colour 4, fog
// coordinate 1, four texture coordinates of 4, the seven generic attributes of 4); a draw sends those the pair changed.
inline constexpr uint32_t IMMEDIATE_VERTEX_FLOATS = 60;
// The vertices a batch holds before it is drawn (a primitive split over two draws).
inline constexpr uint32_t IMMEDIATE_BATCH_VERTICES = 1024;

struct ImmediateBatch {
    bool inside = false;     // between glBegin and glEnd
    GLenum mode = GL_POINTS;
    uint32_t count = 0;
    // The attributes set between glBegin and glEnd (the others are the same for every vertex: the current values).
    AttributeMask changed = 0;
    // A line loop split over draws is drawn as line strips, closed with its first vertex at glEnd.
    bool split = false;
    float firstVertex[IMMEDIATE_VERTEX_FLOATS] = {};
    float vertices[IMMEDIATE_BATCH_VERTICES][IMMEDIATE_VERTEX_FLOATS];
};

// --- Staging memory for client arrays (GPU memory the GPU reads them from; geometry/staging.cpp)

// A ring of segments: a segment is used again once the fence after its last draws has passed. Its size is the
// context's (ContextAttributes::stagingBytes, rounded up to STAGING_GRANULE, between the two limits).
inline constexpr size_t STAGING_SEGMENTS = 8;
inline constexpr size_t DEFAULT_STAGING_BYTES = 2 * 1024 * 1024;
inline constexpr size_t STAGING_GRANULE = 64 * 1024;
inline constexpr size_t MINIMUM_STAGING_BYTES = 64 * 1024;
inline constexpr size_t MAXIMUM_STAGING_BYTES = 16 * 1024 * 1024;

struct Staging {
    uint8_t *memory = nullptr;
    size_t bytes = 0;
    size_t head = 0;
    // The segment head is in, the segments left behind since the last allocation (a bit each), and each segment's
    // fence (0: never used).
    size_t segment = 0;
    uint32_t leftSegments = 0;
    uint32_t segmentFences[STAGING_SEGMENTS] = {};
};

// --- Objects: textures, buffers, display lists (texture/textures.h, geometry/buffers.h, state/display_lists.h)

struct ObjectTables {
    // Names glGenTextures and glGenBuffers gave out map to null until the name is first bound.
    std::unordered_map<GLuint, std::unique_ptr<TextureObject>> textures;
    std::unique_ptr<TextureObject> defaultTextures[TEXTURE_TARGETS];
    // The proxy textures (GL_PROXY_TEXTURE_2D, ...): image sizes and formats only.
    std::unique_ptr<TextureObject> proxyTextures[TEXTURE_TARGETS];
    GLuint nextTextureName = 1;
    std::unordered_map<GLuint, std::unique_ptr<BufferObject>> buffers;
    GLuint nextBufferName = 1;
    // The buffer FindBuffer found last (a draw's arrays are mostly in one buffer), forgotten when a buffer is deleted.
    GLuint foundBufferName = 0;
    BufferObject *foundBuffer = nullptr;
    Palette sharedPalette;
    GpuUse sharedPaletteUse;
    std::unique_ptr<DisplayListState> lists;
    // The objects drawn with since the last fence (state/resources.cpp).
    std::vector<GpuUse *> pendingUses;
    // The textures the texture stages sample (null: the stage is off), as the last TEXTURE_UNITS emission set them.
    TextureObject *stageTextures[TEXTURE_UNITS] = {};

    ObjectTables();
    ~ObjectTables();
};

// --- What the texture groups took from the stages' textures (emit/emit_textures.cpp)

// What the combiners and the texture matrices read of the texture a stage samples: a draw after glBindTexture builds
// them again only when this changed.
struct StageSignature {
    bool present = false;
    uint8_t target = 0;
    uint8_t baseFormat = 0;
    bool depthReadsAlpha = false;
    bool comparesDepth = false;
    float depthMaximum = 0.0f;
    // A 2D texture kept linearly: its matrix scales to its size.
    bool texelScale = false;
    uint32_t width = 0;
    uint32_t height = 0;

    bool operator==(const StageSignature &) const = default;
};

// --- What the GPU holds of the vertex setup (geometry/primitives.cpp)

inline constexpr uint32_t VERTEX_SLOTS = 16;

// The vertex formats, array offsets and current values as the context's draws last sent them, so a draw sends only
// those that differ: the formats (all 16 or none known), each slot's offset and current value (a bit per slot). A slot
// whose vertices a draw carried forgets its current value, which the GPU may have taken from them.
struct VertexSetupCache {
    bool formatsKnown = false;
    uint32_t formats[VERTEX_SLOTS] = {};
    uint32_t knownOffsets = 0;
    uint32_t offsets[VERTEX_SLOTS] = {};
    uint32_t knownCurrentValues = 0;
    float currentValues[VERTEX_SLOTS][4] = {};
    // The current values and attribute masks the last draw sent from: the same again sends no current value.
    bool lastKnown = false;
    AttributeMask lastCarried = 0;
    AttributeMask lastUnused = 0;
    CurrentValues last;
};

// The fixed-function transform's viewport x projection as the TRANSFORM group last worked it out, and the matrices it
// came from (emit/emitter.cpp): a draw that changes the model-view matrix alone reuses it.
struct ViewportProjectionMemo {
    bool known = false;
    mat4 viewport;
    mat4 projection;
    mat4 product;
};

// --- The surface: the framebuffer draws, clears and reads go to (framebuffer/framebuffers.h)

struct FramebufferState;
struct SyncState;

// The window's framebuffer (the back buffer, or its multisampled buffers) or a framebuffer object's attachments: their
// size, formats and buffers, as the emitter and the reads need them.
struct Surface {
    uint32_t width = 0;
    uint32_t height = 0;
    // NV097_SET_SURFACE_FORMAT_COLOR_LE_ value of the colour buffer.
    uint32_t colorFormat = 0;
    // Whether draws write a colour buffer (the draw buffer is not GL_NONE), test and write depth, test and write stencil.
    bool hasColor = true;
    bool hasDepth = false;
    bool hasStencil = false;
    int redBits = 8;
    int greenBits = 8;
    int blueBits = 8;
    int alphaBits = 0;
    int depthBits = 0;
    int stencilBits = 0;
    // The largest depth value: 0xFFFFFF for a 24-bit depth buffer, 0xFFFF for a 16-bit one.
    float depthMaximum = static_cast<float>(0xFFFFFF);
    // The window's: GL's bottom row is the surface's last line. A framebuffer object's is upside down to it (GL's bottom
    // row is the surface's first line, a texture's row 0), so the viewport flips and front faces turn.
    bool bottomUp = true;
    // A framebuffer object's swizzled buffers, or its depth-stencil buffer standing in for a colour buffer it has not (both
    // cleared by drawing: framebuffer/framebuffers.h).
    bool swizzled = false;
    bool colorStandIn = false;
    // 1, 2 or 4 samples a pixel.
    int samples = 1;
};

// --- The context

struct Context {
    uint64_t dirty = ALL_DIRTY;
    State state;
    GLenum error = GL_NO_ERROR;
    // What the window's framebuffer has (the GPU's framebuffers at the video mode).
    ContextAttributes attributes;
    // What draws go to now.
    Surface surface;
    // The GPU's 3D state belongs to this owner while the context draws (gpu::ClaimState).
    gpu::StateOwner owner{"OpenGL"};
    // The register combiners and texture shader stages: the fixed-function pixel path's, built from the texture
    // environments (texture/environment.cpp), or the NV extensions' (emit/emit_combiners.cpp).
    shader::PixelSetup combiners;
    ImmediateBatch immediate;
    Staging staging;
    VertexSetupCache vertexSetup;
    ViewportProjectionMemo viewportProjection;
    // The units glBindTexture changed since the last draw (a bit each: the TEXTURE_BINDINGS group), and each stage's
    // signature as the combiners and texture matrices the GPU holds were built with (known after their first build).
    uint8_t reboundStages = 0;
    StageSignature stageSignatures[TEXTURE_UNITS];
    bool stageSignaturesKnown = false;
    ObjectTables objects;
    int swapInterval = 1;
    // Whether draws may cull hidden pixels early (SetDepthCullingEnabled).
    bool depthCulling = true;
    // The draws sent to the GPU since the context was made (GetDrawCount).
    uint64_t drawCount = 0;
    // The vertical blank count when the last frame was queued, for the swap interval.
    uint32_t lastSwapVerticalBlank = 0;
    // The video mode's framebuffer is still held, as it was on screen when the context was made: the swaps give it back.
    bool modeFramebufferHeld = false;
    // The vertex programs.
    VertexProgramState vertexProgram;
    // Framebuffer objects, renderbuffers and the window's multisampled buffers; queries and fences.
    std::unique_ptr<FramebufferState> framebuffers;
    std::unique_ptr<SyncState> sync;
    // Where the GL's own draws keep the title's state meanwhile (framebuffer/internal_passes.cpp), made with the context
    // so that a pass allocates nothing.
    std::unique_ptr<State> savedForPass;

    Context();
    ~Context();

    void MarkDirty(Dirty group)
    {
        dirty |= static_cast<uint64_t>(group);
    }

    [[nodiscard]] bool IsDirty(Dirty group) const
    {
        return (dirty & static_cast<uint64_t>(group)) != 0;
    }

    void ClearDirty(Dirty group)
    {
        dirty &= ~static_cast<uint64_t>(group);
    }
};

// The current context (null: none), set by MakeCurrent.
[[nodiscard]] Context *CurrentContext();

// Records error as the context's error unless one is recorded already (GL 1.5 §2.5), and says so on the debug output
// the first time each place records one: the function (a gl* entry point, or the helper that found it) and its line.
// Titles rarely call glGetError, and a command that fails does nothing, so this is how a mistake shows.
void RecordError(Context &context, GLenum error, std::source_location where = std::source_location::current());

// --- Running out of memory

// Records GL_OUT_OF_MEMORY on the current context (when there is one) for an allocation that failed, with a note on the
// debug output.
void RecordOutOfMemory();

// Runs work, a command (or the part of one) that allocates memory of the C++ library's: object tables, copies of a
// title's data, conversion buffers. When an allocation fails (std::bad_alloc) the work ends there with GL_OUT_OF_MEMORY
// recorded, as GL 1.5 §2.5 says, instead of the exception leaving the gl* function, which would end the title. The
// context stays usable; what the work had changed before stays changed (GL leaves that state undefined). GPU memory never
// throws: gpu::AllocateMemory returns null, and its callers record GL_OUT_OF_MEMORY. The gl* entry points that allocate
// run their work through it.
template <typename Work>
void GuardAllocations(Work &&work)
{
    try {
        work();
    } catch (const std::bad_alloc &) {
        RecordOutOfMemory();
    }
}

// GuardAllocations for work that returns a value: failed when an allocation fails.
template <typename Result, typename Work>
Result GuardAllocations(Result failed, Work &&work)
{
    try {
        return work();
    } catch (const std::bad_alloc &) {
        RecordOutOfMemory();
        return failed;
    }
}

// Sets every state group to GL's initial values for a framebuffer of width x height.
void InitializeState(State &state, int width, int height);

// The bit of a capability that is recorded but not applied (GL_BLEND, GL_LIGHTING, GL_TEXTURE_2D, ...), or 0 for
// another value (capabilities.cpp).
[[nodiscard]] RecordedCapabilities RecordedCapabilityBit(GLenum capability);

}  // namespace xodk::graphics::gl
