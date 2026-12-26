# OpenGL on the NV2A

One GL core in `libxodk.a`, on XODK's push buffer API (`<xodk/graphics/gpu.hpp>`), with two API surfaces. The `gl*` entry
points are plain C functions (`__stdcall`, as on Windows), so C and C++ titles use them alike.

- **OpenGL 1.5** (`<GL/gl.h>`, `<GL/glext.h>`; contexts through SDL's `SDL_GL_*` or `<xodk/graphics/gl.hpp>`):
  - core: contexts, clears, matrix stacks, immediate mode and client arrays, depth test, culling, state queries;
  - fixed function: lighting, fog, texture coordinate generation, clip planes, points, lines, polygon modes, two-sided
    stencil, blending, alpha test, logic operations;
  - textures and buffers: 1D, 2D, 3D, cube map and rectangle textures in every internal format the hardware has (DXT1/3/5,
    palettes, sides that are not powers of two), mipmap generation, sub-images, copies from the colour buffer, texture
    environments with GL_COMBINE on four units, buffer objects, a staging ring for client arrays, display lists, every
    primitive mode and array type;
  - vertex programs, NV_register_combiners(2) and NV_texture_shader(2), framebuffer objects, depth textures, multisampling,
    occlusion and timer queries and fences (below).
- **OpenGL ES 1.1** (`<GLES/gl.h>`), the same core: `glContextInit(width, height)` makes a context for the video mode and
  makes it current, `glFlipNV2A()` shows the frame (`gl::SwapBuffers`), `glSwapInterval(frames)` sets the swap interval,
  `glShowFPSNV2A(enable)` draws the frame rate. ES entry points GL lacks (`glFrustumf`, `glOrthof`, the fixed-point forms)
  convert and call GL's (`api/es_aliases.cpp`). An ES 1.1 triangle is the client-array half of
  `sdk/samples/graphics_opengl/gl_triangle`.

```cpp
#include <GLES/gl.h>
#include <xodk.hpp>

int main()
{
    if (!xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ))
        return 1;
    glContextInit(640, 480);
    glSwapInterval(1);  // wait for one vertical blank per frame (0: do not wait)
    // ... set up arrays and state ...
    for (;;) {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glFlipNV2A();
    }
}
```

## Vertex data

Buffer object arrays are read in place when the NV2A has their format (floats, shorts that are not normalised, four bytes
of colour); arrays in ordinary memory, and buffer arrays of other types, are copied into a staging ring every draw (2 MB
unless the context's `stagingBytes` or the hint `XODK_GL_STAGING_BYTES` says otherwise). Display lists keep their vertices
in GPU memory too. Indices always go into the push buffer (the NV2A has no index buffer fetch).

## Textures

- **Layout:** power-of-two textures are swizzled with their mipmaps. Non-power-of-two 2D and `GL_TEXTURE_RECTANGLE_ARB`
  textures are linear: level 0 only, clamped. Paletted and DXT textures need power-of-two sides.
- **S3TC:** DXT blocks are stored as given (`glCompressedTexImage2D`); `glTexImage2D` with an S3TC internal format
  compresses power-of-two 2D and cube map images on upload (`compression.cpp`, with the image module's DXT compressor); other images stay uncompressed.
- **Borders:** border texels are dropped; `GL_CLAMP_TO_BORDER` takes the border colour.
- **Level of detail:** `GL_TEXTURE_BASE_LEVEL` moves a 2D or 3D texture's start to that level where it starts on a 128-byte
  boundary, else it is the LOD clamp; `GL_TEXTURE_MIN_LOD` and `GL_TEXTURE_MAX_LOD` are the unit's LOD clamps.
- **Cube maps:** the GPU finds each face from the level count, so it is always told every level the storage has, whatever
  the filter. `GL_TEXTURE_MAX_LEVEL` lays the faces out again without the levels past it when none of those is defined;
  `GL_TEXTURE_MAX_LOD` is not applied; a filter without mipmaps at a base level above 0 may read levels below the base when
  minified.
- **Point sprites** replace the coordinates of units 0 and 3 (the NV2A replaces stage 3's: a point draw moves unit 0's
  texture there).

## Register combiners and texture shaders

- `glEnable(GL_REGISTER_COMBINERS_NV)` replaces the texture environments, colour sum and fog with the combiners
  (`glCombinerInputNV`, `glCombinerOutputNV`, `glFinalCombinerInputNV`, `glCombinerParameter*NV`,
  `glCombinerStageParameterfvNV` with `GL_PER_STAGE_CONSTANTS_NV`), one to one onto the NV2A's. The fog register's alpha
  is the fog factor (1 while `GL_FOG` is off).
- `glEnable(GL_TEXTURE_SHADER_NV)` replaces the texture enables with each unit's operation
  (`glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, ...)`); an inconsistent stage runs as `GL_NONE`, as the
  extension says (`GL_SHADER_CONSISTENT_NV` tells). User clip planes take the stages left at `GL_NONE`.
- Where the NV2A differs: NV_texture_shader3's operations have no stage mode (they run as `GL_NONE`; the extension is not
  listed); the offset texture's scale also scales alpha; the combiners read HILO and texture offset textures' raw channels
  where the extensions say 0; dependent and dot product reads of linear (non-power-of-two) textures take texel coordinates.

## Vertex programs

`GL_ARB_vertex_program`, `GL_NV_vertex_program` and `GL_NV_vertex_program1_1` run on the transform engine through XODK's
shader assembler (`xodk::graphics::shader`, sdk/docs/shaders.md): `glProgramStringARB` takes `!!ARBvp1.0`, `glLoadProgramNV`
`!!VP1.0` and `!!VP1.1`, into one namespace of program objects. A failed load sets `GL_PROGRAM_ERROR_POSITION_ARB` to the
error's byte offset and `GL_PROGRAM_ERROR_STRING_ARB` to "line L, column C: what is wrong". Text loaded again (into any
object) is not assembled again.

- **Limits:** 128 instructions (134 NV2A slots), 12 temporaries, 96 parameters a program, 96 environment and 96 local
  parameters, 16 generic attributes, one address register, 8 program matrices with stacks of 4.
- **Parameters:** ARB programs' parameters (state bindings, `program.env`, `program.local`, numbers) take c0 on. NV programs
  read c0-c95 as the program parameters, which are the environment parameters (`glProgramParameter4fNV` =
  `glProgramEnvParameter4fARB`), with `glTrackMatrixNV`'s matrices written into them. `GL_MATRIX0_ARB` and `GL_MATRIX0_NV`
  name the same matrices.
- **Attributes:** generic attributes alias the conventional ones as NV_vertex_program numbers them (0 position, 2 normal, 3
  and 4 colours, 5 fog coordinate, 8-11 texture coordinates); 1, 6, 7 and 12-15 are their own. While programs are on, an
  enabled generic array replaces the conventional one.
- **Residency:** programs stay in the 136 program slots one after another; the first draw loads the microcode, later draws
  only point the GPU at it; when the next one does not fit, the slots start over. Only changed constants are sent. Programs
  run in the privileged transform range with the assembler's viewport transform; fixed-function state keeps its own
  constant slots, so switching back costs only its own groups. `OPTION ARB_position_invariant` uses the fixed-function
  transform's matrix.
- **Offline microcode:** `glProgramMicrocodeXODK(GL_VERTEX_PROGRAM_ARB, id, words, count)` (`<xodk/graphics/gl.h>`) loads
  microcode from `vertex_program_assembler` (the SDK's bin folder); it reads c0-c95 as the environment parameters.
- **Not supported:** vertex state programs (`!!VSP1.0`), `vertex.matrixindex` and `vertex.weight[n > 0]` (no matrix
  palettes or vertex blending), `OPTION NV_position_invariant`. `EX2`, `LG2` and `POW` have the NV2A's `EXP`/`LOG`
  precision; the generic attributes of their own are not kept in display lists' current values.

## Framebuffer objects, shadows, multisampling, queries and fences

- **EXT_framebuffer_object** (with EXT_packed_depth_stencil):
  - one colour attachment (`GL_MAX_COLOR_ATTACHMENTS_EXT` 1), a depth and a stencil attachment; textures (1D, 2D, rectangle,
    cube map faces, any level) and renderbuffers;
  - the NV2A draws into an A8R8G8B8 or R5G6B5 colour buffer and a Z24S8 or Z16 depth-stencil buffer, both swizzled
    (power-of-two textures and renderbuffers) or both linear (rectangle and other textures, other renderbuffers), swizzled
    pixels of one size, 64-byte aligned; depth and stencil attach the same buffer or texture. Anything else is
    `GL_FRAMEBUFFER_UNSUPPORTED_EXT`;
  - a colour texture once attached keeps A8R8G8B8 texels; `glGenerateMipmapEXT` filters on the CPU;
  - `glReadPixels` and `glCopyTexSubImage` read the bound framebuffer object; `glDrawBuffer`/`glReadBuffer` take
    `GL_COLOR_ATTACHMENT0_EXT` or `GL_NONE` (depth-only, as shadow maps are);
  - clears of swizzled and depth-only framebuffer objects are drawn as quads (the NV2A clears swizzled surfaces only as
    linear ones), at a clear depth of 1 a millionth nearer.
- **ARB_depth_texture, ARB_shadow:**
  - `GL_DEPTH_COMPONENT16` (Z16) and `GL_DEPTH_COMPONENT24`/`32`/`GL_DEPTH24_STENCIL8_EXT` (Z24S8) textures, linear (level
    0 only, clamped), drawn into as a framebuffer object's depth buffer;
  - with `GL_COMPARE_R_TO_TEXTURE` the stage compares r (the texture matrix scales GL's 0 to 1 to the depth buffer's units)
    in the 3D projective mode; one compare function for all units (the lowest unit's); without it a depth texture samples
    as its top 8 bits;
  - with vertex programs r is not scaled: write it in the depth buffer's units (0 to 65535 or 16777215);
  - draw the depths with `glPolygonOffset` (factor 1 to 2, a few units) against self-shadowing;
    `sdk/samples/graphics_opengl/gl_shadow` is a complete example.
- **ARB_multisample, NV_multisample_filter_hint:** `ContextAttributes::samples` (`SDL_GL_MULTISAMPLEBUFFERS`,
  `SDL_GL_MULTISAMPLESAMPLES`) 2 or 4 draws 2 samples across, or 2 across and 2 down (2 or 4 times the colour and depth
  memory, in the context's colour format and Z24S8 or Z16, printed on the debug output; sdk/docs/opengl.md has the sizes
  per mode), reduced into the back buffer at each swap: averaged, or with `GL_MULTISAMPLE_FILTER_HINT_NV` `GL_NICEST`
  through the convolution filter (quincunx for 2, the 3x3 gaussian for 4). `GL_MULTISAMPLE` is the NV2A's antialiasing
  control; coverage values are recorded only.
- **ARB_occlusion_query, NV_occlusion_query** (GL 1.5's queries): the pixel count reports, 256 slots shared by the query
  objects. `GL_QUERY_RESULT_AVAILABLE` never waits, `GL_QUERY_RESULT` waits. A draw that writes nothing (as occlusion tests
  draw bounding boxes) is drawn while a query counts with every channel blended as (0, 1), since the NV2A refuses a draw
  that writes nothing.
- **EXT_timer_query, ARB_timer_query:** `GL_TIME_ELAPSED` writes a report at `glBeginQuery` and one at `glEndQuery` and
  gives the difference of their time stamps; `glQueryCounter(GL_TIMESTAMP)` gives one report's time stamp;
  `glGetInteger64v(GL_TIMESTAMP)` reads PTIMER (`gpu::GetGpuTime`). All in nanoseconds, 64 counter bits. A timer and an
  occlusion query may be active together (separate active slots in `sync/`); a query keeps its first target. xemu writes
  the fixed time stamp `gpu::XEMU_REPORT_TIME`, read as 0.
- **NV_fence** on the GPU layer's fences (`GL_ALL_COMPLETED_NV`).
- **Raster position and glDrawPixels:** `glRasterPos`, `glWindowPos` (GL 1.4), `glPixelZoom`; `glDrawPixels` draws colour
  images as a textured quad through the fragment operations (not texturing or fog); colour index, stencil and depth
  images are `GL_INVALID_OPERATION`.
- **Viewport and clears:** draws are clipped to the viewport cut to the scissor box (the NV2A's window clip; its guard band
  alone would let geometry past the viewport), and `glClear` to the scissor box only. Wide points and lines are cut at the
  viewport's edge, where GL lets them reach past it (`tests/gl_viewport`).
- **SDL's OpenGL renderer** (`SDL_CreateRenderer(window, "opengl")`) runs on these (rectangle textures, framebuffer objects
  for render targets, fixed function, no shaders); the NV2A renderer stays SDL's default.

## Inside

The internals are in `xodk::graphics::gl`:

| Folder or file | What it holds |
|---|---|
| `gl.hpp`, `gl.h`, `c_api.cpp` | the native context API (`CreateContext`, `MakeCurrent`, `SwapBuffers`, `SetSwapInterval`, `SetDepthCullingEnabled`, `GetProcAddress`, ...) and its C twin |
| `framebuffer/` | framebuffer objects, renderbuffers, the draw surface and its render target, read-back (`framebuffers.*`), the window's multisampled buffers and reduction (`multisample.cpp`), the GL's own quads: reduction and drawn clears (`internal_passes.cpp`) |
| `sync/` | occlusion and timer queries on the report slots, query and fence objects (`sync.*`) |
| `state/` | the context: GL 1.5's state groups, dirty bits, initial state, lifetime and swaps (`context.cpp`), capabilities not applied (`capabilities.cpp`), fixed-function state (`fixed_function.*`), fences after objects' last draws (`resources.*`), display lists (`display_lists.*`), vertex program objects and the microcode cache (`vertex_program.*`) |
| `emit/` | the emitter: each dirty group as NV2A methods with a bound on its words, so a draw or clear is one push buffer block; glClear; fixed-function groups and two-pass draws (`fixed_function.*`); texture stages and combiners (`emit_textures.*`); the vertex program, its constants and state bindings (`emit_vertex_program.*`) |
| `texture/` | texture objects, formats and pixel conversion (`formats.cpp`, NV_texture_shader's in `shader_formats.cpp`), storage, uploads, copies and mipmaps (`images.cpp`), S3TC compression (`compression.cpp`), compressed images and DDS files as textures (`compressed_image_upload.cpp`), what each stage samples (`stages.cpp`), texture environments as combiners (`environment.cpp`), texture shader stages and consistency (`texture_shader.*`) |
| `geometry/` | immediate mode batched into inline arrays (`immediate.cpp`), array draws from buffers and staged client arrays with inline indices (`arrays.cpp`), buffer objects' memory (`buffers.*`), the staging ring (`staging.cpp`), primitive modes, attributes and vertex formats (`primitives.cpp`) |
| `text/` | the text helper (`text.hpp`, `text.h`): the built-in font's texture and glyph quads (`text_layout.*`), strings drawn in a state of their own (`text.cpp`) |
| `statistics/` | frame statistics (`frame_statistics.hpp`, `frame_statistics.h`): the CPU's clock, a ring of time stamps for the frame and its passes, draws, push buffer waits and memory (`frame_statistics.cpp`); the reports and their line (`frame_period.h`, `frame_report.cpp`) |
| `api/` | the `gl*` entry points: argument checks and state writes (or list recording); `procedures.cpp` searches the procedure table `opengl.mk` generates (`tools/generate_gl_procedure_table.py`) from every entry point defined here |
| `include/GL/`, `include/GLES/` | `GL/gl.h` (Mesa's, MIT, with `APIENTRY` and `GL_GLEXT_PROTOTYPES` set by XODK), Khronos' `glext.h` and the ES 1.1 headers (MIT) |

### Rules

- **State and draws:** a state call only writes the state and marks its group dirty; draws, clears, `glFinish` and swaps
  write the push buffer. A draw claims the 3D state (`gpu::ClaimState`: another client's drawing makes every group dirty),
  reserves the dirty groups' and its own words, writes them and ends the block (a long draw goes on in more blocks).
- **GPU memory in use** is never written over: each draw marks the textures, buffers and list vertices it reads, a fence
  after them tells when they are free, and changes wait for it or take new memory.
- **Small draws** (`tests/gl_draw_cost` measures them): a state call that sets the current value marks nothing;
  `glBindTexture` sends only its unit's stage, and rebuilds combiners and texture matrices only when what they read
  (target, base format, depth compare, a linear texture's size) changed; combiner constants go alone
  (`COMBINER_CONSTANTS`); vertex formats, array offsets and current values go only where they differ from the GPU's
  (`VertexSetupCache`); vertex programs stay resident and send only changed constants; 16-bit indices are copied as they
  are; `glDrawElements` without a range scans an element buffer's indices once until the buffer changes.
- **Out of memory** sets `GL_OUT_OF_MEMORY` and leaves the context usable: GPU memory that is not there
  (`gpu::AllocateMemory` returns null) and failed C++ allocations (`std::bad_alloc` from an object table, a copy or a
  conversion buffer) end the command with the error. Allocating entry points run through `GuardAllocations`
  (`state/state.h`); list recording and stored vertices catch their own failures; draws and swaps allocate nothing (the
  GL's own passes keep the title's state in memory the context made). `tests/gl_textures` fills GPU memory and the C
  heap, checks a texture, a list and a buffer, frees them and draws on. The GPU heap never throws and frees without
  allocating; titles built without exceptions get unwind tables (`xodk.mk`) so the GL's exceptions pass through the
  inline library code they share.
