# Effects cookbook

Which NV2A feature makes which look, the sample to copy, and what it costs, for OpenGL titles. Every snippet is cut from
a sample that runs; the sample has the rest (texture making, set-up, timing). [`PERFORMANCE.md`](../PERFORMANCE.md) says
how to measure, [`opengl.md`](opengl.md) what the OpenGL has.

**Fixed function is the baseline, not the goal.** Hardware lights, `GL_ADD` cube maps and plain blended passes are what
any port gets; the NV2A's best pictures come from its register combiners, texture shaders and vertex programs, and they
usually cost less than the extra passes fixed function needs for the same look. A title's pictures make or break it as
much as its play: start a 3D title from "A default effects stack" below, give every surface a look from this page, and
spend the frame's GPU time on them until a console says the frame is full.

## Choosing the feature

Costs are GPU time on a console at 1280 x 720, each for the sample's own screen coverage ("Combining effects" below).
"measure" marks a cost not measured yet: time it with `gl::BeginPass` and `gl::EndPass` around the pass, as the samples
do (the frame statistics, [`opengl.md`](opengl.md); xemu writes no GPU times).

| The look | The NV2A feature | Sample to copy | Cost at 720p |
|---|---|---|---|
| bumpy surfaces with per-pixel diffuse and specular light | `ARB_vertex_program` (tangent-space vectors) + `NV_register_combiners2` (8 stages) | `gl_per_pixel_lighting`, `gl_bump`, `showcase/neon_alley` | `gl_per_pixel_lighting` (16-bit, 1.6): the torus 1.3 ms, the floor (most of the screen) 2.6 ms; `neon_alley`'s walls and street, 8 stages: 9.2 ms in 16-bit (texture-bound, most of the screen) |
| emissive glow, bloom | small BGRA framebuffer objects, blur by combiners averaging 4 taps, added once | `gl_glow`, `gl_envmap` | `gl_glow` (16-bit, 1.6): gathering the emitters at a quarter 0.2 ms, the blur across 0.2 ms and down 0.1 ms, adding it over the screen 1.3 ms |
| water, heat haze, ripples, glass | `NV_texture_shader` offset read (`GL_OFFSET_TEXTURE_2D_NV`, signed `GL_DSDT8_NV` offsets) | `gl_water`, `gl_post_effects` (haze), `graphics_gpu/gpu_bumpenv_ripple` | `gl_water` (16-bit, 1.6): the water, the lower half of the screen, 2.3 ms |
| chrome, glossy reflections | cube map + `GL_REFLECTION_MAP` texture coordinates, the texture matrix turning them into the world | `gl_envmap` | measure |
| a mirror floor or lake | the scene mirrored into a render target (or behind a stencil mask), front faces flipped, clip plane, lights set under the mirror | `gl_water`, `gl_stencil` | `neon_alley` puddle reflections 3.3 ms (16-bit, 256 x 128 target); `gl_water` 0.7 ms (512 x 256 target, 1.6) |
| shadows | depth texture + `ARB_shadow`, drawn with `glPolygonOffset(2, 4)` | `gl_shadow`, `showcase/neon_alley` | one title's map of its whole world: 0.8 ms at 256 x 256, about 2 ms at 512 x 512 (a power-of-two depth target is not Z-culled) |
| moving point lights (muzzle flashes, rockets, lamps) | a pass per light over only the surfaces it reaches, scissored to its sphere on screen; normalization cube map + falloff in the combiners | "Dynamic point lights" below | fights in the Quake3 port went from 33 to 43-55 fps at 720p once its lights were drawn this way |
| fog with light pools and neon | fog in the final combiner; added light faded to black by the fog | `showcase/neon_alley`, `gl_lighting` | `neon_alley` additive neon 0.8 ms (16-bit) |
| sparks, smoke, dust | point sprites (`ARB_point_sprite`, units 0 and 3), or quads past 63 pixels | `gl_particles` | `gl_particles`' whole frame at 640 x 480 (32-bit, 1.6): 1.5 to 3.2 ms as the smoke grows |
| depth of field | combiners mixing a sharp and a blurred picture by depth | `gl_post_effects` | measure |
| skinned characters | matrix palette in a vertex program | `gl_skinning` | measure |
| rim light, Fresnel edges on characters and water | a term the vertex program writes, added in the final combiner | "Rim light and Fresnel" below | one title's characters: 0.3 ms |
| colour grading, contrast, vignette | the scene's light colours, and a multiplying pass over the grid cells that darken or tint | "Colour grading and vignette" below | one title's tinted outer-ring vignette: 0.45 ms (the whole 8 x 8 grid 1.0 ms) |
| a full-screen layer | one blended pass | | about 3 ms in 32-bit, each extra texture unit about 1 ms more (1.6) |

## Hardware rules these rely on

From [`PERFORMANCE.md`](../PERFORMANCE.md) section 9 and the samples; xemu checks none of them.

- **Render targets as BGRA:** `glTexImage2D(..., GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr)`. Given as
  `GL_RGBA`, the first draw into it converts it on the CPU (about 90 ms for 640 x 360 on a 1.6).
- **Make targets at start-up:** GPU memory costs about 50 to 100 ms per MB to make; a target made at a scene's first
  frame stalls it.
- Texture offsets are 128-byte aligned and linear pitches multiples of 64 bytes: XODK's GL does both. A target of width
  w at 32 bits has a pitch of 4w: widths that are multiples of 16 waste nothing (320 and 160 at 720p).
- **A texture stage runs only while it is enabled:** keep the offset texture of a texture-shader stage bound and enabled.
  A stage that samples nothing (a clip plane, a texture-shader stage used only for its coordinates) still needs a texture
  bound; XODK's GL binds it a 4 x 4 one, a title on `xodk::graphics::gpu` binds one itself. User clip planes take the
  free stages from unit 3 down, so a draw with a clip plane has fewer units for textures.
- **Half-bias subtracts 128/255, not 1/2:** encode signed values with 0 at 128 (`round((v * 0.5 + 0.5) * 255)`).
- **Point sprites** replace the coordinates of units 0 and 3 only, and are at most 63 pixels.
- **No projective offset read:** an offset stage reads its coordinates as they are, so screen-space lookups divide by w
  per vertex (a vertex program) on a fine enough grid.
- **Z-cull** needs 24-bit depth (`SDL_GL_DEPTH_SIZE` 24, stencil 8); 16-bit depth turns it off. Draw opaque geometry
  front to back, the sky last; keep `GL_KEEP` as the stencil-fail operation.
- **Never read a picture back on the CPU** to hand it to the next effect: draw it into a render target.
- **What a vertex program can hand the combiners:** the primary colour (RGB and alpha), the secondary colour's RGB and
  the four texture coordinate sets (through texture shader stages or the textures they read). The secondary colour's
  alpha is not free: the NV2A carries the fog there, and on a console it reads as about 1. When the colours run out,
  fold scalars into vectors: scale the light's tangent-space direction by its fall-off, so one dot product gives the
  lit amount and the primary alpha stays free for a fade or a Fresnel term.
- **`glSecondaryColorPointer` takes 3 components only** (size 4 is `GL_INVALID_VALUE` and leaves the array as it was),
  and 3-byte colours are converted on the CPU: pass per-vertex extras as a float texture coordinate.
- **User clip planes and vertex programs:** the NV2A clips through texture stages, which read the coordinates a program
  writes; XODK adds the distances to the planes to ARB programs that put the projection last (`state.matrix.mvp`). An
  NV program, a position-invariant one or one with no constants left is not clipped: clip by alpha test instead
  ("Planar floor reflection").

## Per-pixel diffuse and specular with a normal map

`gl_per_pixel_lighting`. The vertex program puts the light's vector (unnormalized, into texture coordinate 2 for a
normalization cube map on unit 2) and the half vector (normalized, as the primary colour) into tangent space; the
tangent and bitangent arrive as texture coordinates 1 and 2. Unit 0 is the normal map (gloss in alpha), unit 1 the
colours. `program.env[0]` and `[1]` are the light and the eye in the object's own space, `[2]` is
(1 / range², 1, 0.5, 0).

```cpp
constexpr const char *LIGHTING_PROGRAM = R"(!!ARBvp1.0
PARAM mvp[4] = { state.matrix.mvp };
PARAM lightPosition = program.env[0];
PARAM eyePosition = program.env[1];
PARAM factors = program.env[2];
TEMP toLight, toEye, halfVector, local, scalars;
DP4 result.position.x, mvp[0], vertex.position;
DP4 result.position.y, mvp[1], vertex.position;
DP4 result.position.z, mvp[2], vertex.position;
DP4 result.position.w, mvp[3], vertex.position;
MOV result.texcoord[0], vertex.texcoord[0];
MOV result.texcoord[1], vertex.texcoord[0];
SUB toLight, lightPosition, vertex.position;
DP3 result.texcoord[2].x, vertex.texcoord[1], toLight;
DP3 result.texcoord[2].y, vertex.texcoord[2], toLight;
DP3 result.texcoord[2].z, vertex.normal, toLight;
MOV result.texcoord[2].w, factors.y;
DP3 scalars.x, toLight, toLight;
MUL scalars.y, scalars.x, factors.x;
MIN scalars.y, scalars.y, factors.y;
SUB result.color.primary.w, factors.y, scalars.y;
RSQ scalars.x, scalars.x;
MUL toLight.xyz, toLight, scalars.x;
SUB toEye, eyePosition, vertex.position;
DP3 scalars.z, toEye, toEye;
RSQ scalars.z, scalars.z;
MAD halfVector.xyz, toEye, scalars.z, toLight;
DP3 local.x, vertex.texcoord[1], halfVector;
DP3 local.y, vertex.texcoord[2], halfVector;
DP3 local.z, vertex.normal, halfVector;
DP3 scalars.w, local, local;
RSQ scalars.w, scalars.w;
MUL local.xyz, local, scalars.w;
MAD result.color.primary.xyz, local, factors.z, factors.z;
END
)";
```

The combiners: stage 0 takes both dot products, the colour portions build diffuse x light + ambient, x the surface's
colour, and the alpha portions square N.H four times (a specular power of 16) and multiply in the falloff and the gloss;
stage 7 adds the specular. `SetStage` and `SetSpecularStage` are in the sample (each sets a stage portion whole: inputs,
outputs, and with per-stage constants on, the stage's constant colour).

```cpp
glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 8);
glEnable(GL_PER_STAGE_CONSTANTS_NV);
SetStage(0, GL_RGB, normal, toLight, normal, halfVector, GL_SPARE0_NV, GL_SPARE1_NV, GL_DISCARD_NV, true);  // N.L, N.H
SetStage(0, GL_ALPHA, ZERO_ALPHA, ZERO_ALPHA, ZERO_ALPHA, ZERO_ALPHA, GL_DISCARD_NV, GL_DISCARD_NV, GL_DISCARD_NV);
SetStage(1, GL_RGB, DIFFUSE, STAGE_CONSTANT, ZERO_RGB, ZERO_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV, false, LIGHT);
SetSpecularStage(1, dotProduct, dotProduct, false);                                                       // (N.H)^2
SetStage(2, GL_RGB, DIFFUSE, FALLOFF, STAGE_CONSTANT, ONE_RGB, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, false, AMBIENT);
SetSpecularStage(2, SPECULAR, SPECULAR, false);                                                           // ^4
SetStage(3, GL_RGB, DIFFUSE, {GL_TEXTURE1_ARB, GL_UNSIGNED_IDENTITY_NV, GL_RGB}, ZERO_RGB, ZERO_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV);
SetSpecularStage(3, SPECULAR, SPECULAR, false);                                                           // ^8
SetSpecularStage(4, SPECULAR, SPECULAR, true);                                                            // ^16
SetSpecularStage(5, SPECULAR, FALLOFF, true);
SetSpecularStage(6, SPECULAR, {GL_TEXTURE0_ARB, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA}, true);                // x gloss
SetStage(7, GL_RGB, DIFFUSE, ONE_RGB, SPECULAR, STAGE_CONSTANT, GL_DISCARD_NV, GL_DISCARD_NV, GL_SPARE0_NV, false, SPECULAR_COLOUR);
SetStage(7, GL_ALPHA, ZERO_ALPHA, ZERO_ALPHA, ZERO_ALPHA, ZERO_ALPHA, GL_DISCARD_NV, GL_DISCARD_NV, GL_DISCARD_NV);
// The final combiner passes spare 0 on.
for (GLenum variable : {GL_VARIABLE_A_NV, GL_VARIABLE_B_NV, GL_VARIABLE_C_NV, GL_VARIABLE_E_NV, GL_VARIABLE_F_NV})
    glFinalCombinerInputNV(variable, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_G_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV, GL_ALPHA);
```

- `GL_EXPAND_NORMAL_NV` reads a 0-255 direction as -1 to 1; `GL_UNSIGNED_IDENTITY_NV` clamps a negative N.L to 0.
- A dot product's result is in every colour component: an alpha portion reads it as `GL_BLUE`.
- Fixed-function specular is a rational curve, not `pow`; squaring in the combiners gives a true power.
- More lights: `neon_alley` lights its walls with a lamp, a second coloured light (its vector in the secondary colour),
  a shadow map and fog in the same eight stages.
- Every combiner call other than constants rebuilds the set-up (about 110 push buffer words): set it once per material.
- **More terms in eight stages:** once a stage has read them, the secondary colour and the texture registers
  (`GL_SECONDARY_COLOR_NV`, `GL_TEXTURE0_ARB`...) can take a stage's output like the spare registers. That is how
  diffuse, a bump-mapped key light, specular, a shadow and fog fit one pass.
- **No normal maps in the art:** make them from its pictures at load or build time, the brightness as height (slopes
  of neighbouring pixels): mortar and cracks sink, faces bulge. It suits pixel art and tiles well; a flat surface
  beside bump-mapped ones looks unfinished.

## Emissive glow and bloom

`gl_glow`. The emissive parts alone go into a quarter-size target (what hides them goes in first as depth only), are
blurred across into an eighth-size target and down, and one quad adds the blur over the screen. Each blur pass reads
four bilinear taps (each the mean of two texels) and the combiners average them, so a pass covers eight texels.

```cpp
// Blurs from into to: the mean of units 0 to 3, each from's texture moved by taps[unit] texels along (stepX, stepY).
void BlurPass(const Target &from, const Target &to, const float taps[4], float stepX, float stepY)
{
    BeginFlatPass(&to, 0, 0);
    BindUnits({from.texture, from.texture, from.texture, from.texture});
    glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 3);
    SetSum(GL_COMBINER0_NV, GL_TEXTURE0_ARB, GL_TEXTURE1_ARB, GL_SPARE0_NV, GL_SCALE_BY_ONE_HALF_NV);
    SetSum(GL_COMBINER1_NV, GL_TEXTURE2_ARB, GL_TEXTURE3_ARB, GL_SPARE1_NV, GL_SCALE_BY_ONE_HALF_NV);
    SetSum(GL_COMBINER2_NV, GL_SPARE0_NV, GL_SPARE1_NV, GL_SPARE0_NV, GL_SCALE_BY_ONE_HALF_NV);
    SetFinalSpare0();
    glEnable(GL_REGISTER_COMBINERS_NV);
    std::array<std::array<float, 2>, 4> offsets{};
    for (int unit = 0; unit < 4; unit++)
        offsets[unit] = {taps[unit] * stepX / static_cast<float>(from.width), taps[unit] * stepY / static_cast<float>(from.height)};
    DrawViewportQuad(offsets);
    glDisable(GL_REGISTER_COMBINERS_NV);
    EndFlatPass();
}

// In the frame: the emissive parts, hidden by the room, then the blur and the add.
glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, glow.framebuffer);
glViewport(0, 0, glow.width, glow.height);
glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
glCallList(room);
glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
DrawNeon(time);
static const float ACROSS_TAPS[4] = {-3.0f, -1.0f, 1.0f, 3.0f};  // quarter to eighth size: between two texels
static const float DOWN_TAPS[4] = {-2.5f, -0.5f, 0.5f, 2.5f};
BlurPass(glow, across, ACROSS_TAPS, 1.0f, 0.0f);
BlurPass(across, blurred, DOWN_TAPS, 0.0f, 1.0f);
AddGlow(blurred, glow, size.x, size.y);  // WIDE_GLOW_WEIGHT x blurred + CORE_GLOW_WEIGHT x glow, one quad, GL_ONE, GL_ONE
```

- **Glow strength depends on how much of the screen emits.** `gl_glow`'s few thin bars take 4 x wide + core; a scene of
  mostly neon edges washes out at that. Start at wide + core (weights 1 and 1, combiner constants) and raise it.
- Bloom from the whole picture (`gl_envmap`): the scene goes into a target, a bright pass keeps what is over a threshold
  (`GL_COMBINE` subtract, `GL_RGB_SCALE` 4), then the same blur and add.
- Small targets cost a fraction of a full-screen layer; 320 x 180 and 160 x 90 at 720p.
- A scene drawn into a render target adds its bloom in the copy to the screen: the scene, a wide and a tight blur
  on three units and the vignette in an 8 x 8 grid's vertex colours, in the one pass that copies the target to the
  window. In the Quake3 port at 720p that cost 4.8 ms against 6.0 ms for the copy and two blended full-screen passes;
  the copy alone is 2.0 ms on one unit, 3.3 ms with the two blur units, and the quarter-size bright pass with the
  eighth-size blurs 1.5 ms.

## Bloom and glow in 16-bit colour

R5G6B5 halves the bandwidth of every pass (`neon_alley`: 21.3 to 17.0 ms a frame), and with the GPU's dithering looks
like 32-bit on a TV. But faint light added in many layers rounds away in 5 and 6 bits: a layer that adds less than one
step (1/32 of red or blue) adds nothing. So:

- gather glows, haze and light shafts in a 32-bit BGRA target (`gl_glow`'s `MakeTarget`), at a quarter or an eighth of
  the screen;
- add the gathered light to the 16-bit screen once, in one pass (`gl_glow`'s `AddGlow` reads the wide and the tight glow
  in the same pass);
- keep `GL_DITHER` on (the default).

```cpp
// The window: 16-bit colour, 24-bit depth and stencil (Z-cull works on it).
const SDL_GLAttr attributes[6] = {SDL_GL_RED_SIZE, SDL_GL_GREEN_SIZE, SDL_GL_BLUE_SIZE, SDL_GL_ALPHA_SIZE, SDL_GL_DEPTH_SIZE, SDL_GL_STENCIL_SIZE};
const int bits[6] = {5, 6, 5, 0, 24, 8};
for (int attribute = 0; attribute < 6; attribute++)
    SDL_GL_SetAttribute(attributes[attribute], bits[attribute]);

// A 32-bit target for the light, made at start-up, BGRA.
glGenTextures(1, &target.texture);
glBindTexture(GL_TEXTURE_2D, target.texture);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
glGenFramebuffersEXT(1, &target.framebuffer);
glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target.framebuffer);
glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, target.texture, 0);
if (withDepth) {
    glGenRenderbuffersEXT(1, &target.depth);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, target.depth);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, width, height);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, target.depth);
}
bool complete = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT;
glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
```

## Water, heat haze and ripples

`gl_water` (a lake), `gl_post_effects` (heat haze over a fire), `neon_alley` (puddles). Unit 0 holds signed offsets
(`GL_DSDT8_NV`, made from the slopes of a height field that repeats); the texture shader moves unit 1's read of a
picture by them, scaled by `GL_OFFSET_TEXTURE_MATRIX_NV`. Unit 1 reads the reflection (or the screen, for haze) at the
pixel's screen place, which the vertex program works out per vertex.

```cpp
const GLenum operations[4] = {GL_TEXTURE_2D, GL_OFFSET_TEXTURE_2D_NV, GL_NONE, GL_NONE};
const GLuint textures[2] = {ripples, reflection};
for (int unit = 0; unit < 4; unit++) {
    glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
    if (unit < 2) {
        glBindTexture(GL_TEXTURE_2D, textures[unit]);
        glEnable(GL_TEXTURE_2D);  // the NV2A runs a stage only while it is enabled
    }
    glTexEnvi(GL_TEXTURE_SHADER_NV, GL_SHADER_OPERATION_NV, operations[unit]);
}
glActiveTexture(GL_TEXTURE1);
glTexEnvi(GL_TEXTURE_SHADER_NV, GL_PREVIOUS_TEXTURE_INPUT_NV, GL_TEXTURE0_ARB);
const GLfloat offsetMatrix[4] = {RIPPLE_STRENGTH, 0.0f, 0.0f, RIPPLE_STRENGTH};  // 0.03 of the texture
glTexEnvfv(GL_TEXTURE_SHADER_NV, GL_OFFSET_TEXTURE_MATRIX_NV, offsetMatrix);
glActiveTexture(GL_TEXTURE0);
glEnable(GL_TEXTURE_SHADER_NV);
// Spare 0 = the reflection x a tint; final: Fresnel (primary alpha) x spare 0 + (1 - Fresnel) x deep water.
glCombinerParameterfvNV(GL_CONSTANT_COLOR0_NV, TINT);
glCombinerParameterfvNV(GL_CONSTANT_COLOR1_NV, DEEP);
glCombinerParameteriNV(GL_NUM_GENERAL_COMBINERS_NV, 1);
glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_A_NV, GL_TEXTURE1_ARB, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glCombinerInputNV(GL_COMBINER0_NV, GL_RGB, GL_VARIABLE_B_NV, GL_CONSTANT_COLOR0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glCombinerOutputNV(GL_COMBINER0_NV, GL_RGB, GL_SPARE0_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
glCombinerOutputNV(GL_COMBINER0_NV, GL_ALPHA, GL_DISCARD_NV, GL_DISCARD_NV, GL_DISCARD_NV, GL_NONE, GL_NONE, GL_FALSE, GL_FALSE, GL_FALSE);
glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_CONSTANT_COLOR1_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_G_NV, GL_ZERO, GL_UNSIGNED_INVERT_NV, GL_ALPHA);
glEnable(GL_REGISTER_COMBINERS_NV);
```

The vertex program's screen place and Fresnel term (`env[0]` the eye, `env[1]` the ripples' scroll and scale):

```
DP4 clip.x, mvp[0], vertex.position;
DP4 clip.y, mvp[1], vertex.position;
DP4 clip.z, mvp[2], vertex.position;
DP4 clip.w, mvp[3], vertex.position;
MOV result.position, clip;
MAD result.texcoord[0].xy, vertex.position.xzzz, ripple.z, ripple;
MOV result.texcoord[0].zw, constants.zzzy;
RCP scalars.w, clip.w;
MUL scalars.xy, clip, scalars.w;
MAD result.texcoord[1].xy, scalars, constants.x, constants.x;
MOV result.texcoord[1].zw, constants.zzzy;
SUB view, eyePosition, vertex.position;
DP3 scalars.x, view, view;
RSQ scalars.x, scalars.x;
MAD scalars.y, -view.y, scalars.x, constants.y;
MUL scalars.y, scalars.y, scalars.y;
MUL scalars.y, scalars.y, scalars.y;
MAD result.color.primary.w, scalars.y, constants.w, base.x;
```

- The offset read is not projective: divide by w per vertex and draw the water as a grid fine enough near the camera
  (`gl_water`'s cells shrink towards the middle).
- Offsets are in the read texture's units: 0 to 1 across for a power-of-two texture, texels for a linear one
  (`gl_post_effects` reads its 640 x 480 picture in texels).
- Heat haze: the same stages on a quad over the fire, reading the picture already drawn, its edges faded by a mask on
  unit 2 (`gl_post_effects`, `HazePass`).
- Without OpenGL, the same read is ps.1.1's `texbem` (`graphics_gpu/gpu_bumpenv_ripple`).

## Chrome and glossy reflections

`gl_envmap`. A cube map of the surroundings, read with reflection vectors the fixed function makes. They come out in eye
space; the texture matrix turns them back by the camera's rotation, into the world the cube map was made in.

```cpp
void DrawTorus(float yaw, float pitch, float spin)
{
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glRotatef(-yaw, 0.0f, 1.0f, 0.0f);   // the inverse of the camera's rotation
    glRotatef(-pitch, 1.0f, 0.0f, 0.0f);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -4.0f);
    glRotatef(pitch, 1.0f, 0.0f, 0.0f);
    glRotatef(yaw, 0.0f, 1.0f, 0.0f);
    glRotatef(spin, 1.0f, 0.3f, 0.0f);
    for (GLenum coordinate : {GL_S, GL_T, GL_R})
        glTexGeni(coordinate, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glEnable(GL_TEXTURE_GEN_R);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, torusPositions.data());
    glNormalPointer(GL_FLOAT, 0, torusNormals.data());
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(torusPositions.size() / 3));
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_GEN_R);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_TEXTURE_CUBE_MAP);
}
```

- Glossy, not mirror-like: mix the reflection with the surface's colour in the combiners (a gloss map in a texture's
  alpha picks how much), rather than `GL_ADD`, which washes out.
- Per-pixel bumpy reflections: `NV_texture_shader`'s dot-product reflect stages (`GL_DOT_PRODUCT_REFLECT_CUBE_MAP_NV`)
  read the cube map with a normal map's normals; no sample shows them yet (measure).
- The same coordinates draw the sky behind everything (`gl_envmap`'s `DrawSky`).

## Planar floor reflection

`gl_water` (into a texture, so ripples can move it), `gl_stencil` (a mirror masked by the stencil buffer). The scene is
drawn again under the camera's matrix times a mirror in the plane: the mirror reverses every triangle's winding, a clip
plane cuts away what lies below the plane, and the lights are set while the mirrored matrix is loaded, so they move with
the mirror.

```cpp
void DrawReflection(const Target &target, const Matrix4 &view, Vector3 eye, GLuint sky, GLuint pillars, float time)
{
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target.framebuffer);
    glViewport(0, 0, REFLECTION_WIDTH, REFLECTION_HEIGHT);
    glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    Matrix4 mirrored = view * xodk::math::MakeScaling(Vector3{1.0f, -1.0f, 1.0f});
    glLoadMatrixf(mirrored.Data());
    // Above the water only; glClipPlane takes the plane in the space of the matrix loaded now, the scene's.
    static const GLdouble ABOVE_WATER[4] = {0.0, 1.0, 0.0, 0.0};
    glClipPlane(GL_CLIP_PLANE0, ABOVE_WATER);
    glEnable(GL_CLIP_PLANE0);
    glFrontFace(GL_CW);
    DrawScene(mirrored, eye, sky, pillars, time);  // sets GL_LIGHT0's position under mirrored
    glFrontFace(GL_CCW);
    glDisable(GL_CLIP_PLANE0);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
}
```

- A plane in another place: `MakeTranslation({0, 0, 2 * planeZ}) * MakeScaling({1, 1, -1})` mirrors in z = planeZ
  (`gl_stencil`'s `MirrorReflection`).
- Into the screen behind a stencil mask (`gl_stencil`): mark the mirror's pixels, draw the mirrored room where they are
  marked, then clear depth and stencil together (so the depth buffer is stored compressed again) and draw the room.
- A power-of-two target (512 x 256) reads in 0 to 1 units; it need not be the screen's shape, as the lookup is by screen
  place. Half or quarter of the screen is plenty under ripples.
- **Drawn with vertex programs**, the clip plane works for ARB programs (above). Where it cannot (NV programs, or a
  clip plane stage the textures need), have the program put the signed distance to the plane into the primary colour's
  alpha, `0.5 + k (y - h)`, and alpha-test at 0.5 (`glAlphaFunc(GL_GEQUAL, 0.5f)`), which cuts exactly at the plane.

## Shadows

`gl_shadow`. The scene's depth from the light goes into a depth texture with no colour buffer, pushed back by a polygon
offset against self-shadowing; the lit pass compares each pixel's depth from the light with the map's
(`GL_COMPARE_R_TO_TEXTURE`, 1 lit, 0 in shadow).

```cpp
// A 24-bit depth texture that compares, and a framebuffer object that draws only into it.
glBindTexture(GL_TEXTURE_2D, map.texture);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE);
glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, map.framebuffer);
glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_TEXTURE_2D, map.texture, 0);
glDrawBuffer(GL_NONE);
glReadBuffer(GL_NONE);

// Pass 1, each frame: the depths seen from the light.
glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, map.framebuffer);
glViewport(0, 0, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
glClear(GL_DEPTH_BUFFER_BIT);
glEnable(GL_POLYGON_OFFSET_FILL);
glPolygonOffset(2.0f, 4.0f);
DrawScene(time);
glDisable(GL_POLYGON_OFFSET_FILL);

// The lookup: eye-linear coordinates (planes given under an identity model-view), then the texture matrix
// bias x light projection x light view x inverse camera view.
glMatrixMode(GL_TEXTURE);
glLoadIdentity();
glTranslatef(0.5f, 0.5f, 0.5f);
glScalef(0.5f, 0.5f, 0.5f);
LoadLightProjection();
glMultMatrixf(lightView.Data());
glMultMatrixf(inverseCamera.Data());
glMatrixMode(GL_MODELVIEW);
```

- `glPolygonOffset(2.0f, 4.0f)` (`gl_shadow`; factor 1 to 2, a few units) keeps lit surfaces from shadowing themselves.
- Draw the light added (`glBlendFunc(GL_ONE, GL_ONE)`, `GL_LEQUAL`) through the map over an ambient pass, or read the
  map in a combiner stage beside the lighting, as `neon_alley` does (its vertex program makes the map's coordinates and
  sets r to 0 outside the light's frustum, so the compare reads lit there).
- Depth textures are not Z-culled; a 512 x 512 map is 1 MB.

## Fog and additive light pools

GL's fog fades a surface to the fog colour. Light added on top (neon, light pools, reflections, sparks) must fade to
black instead, or it glows through the fog at full strength. With the combiners, the final combiner applies the fog: for
a lit surface `fog x lit + (1 - fog) x fog colour`, for an added layer `fog x layer` (`neon_alley`):

```cpp
// A surface: fog x lit + (1 - fog) x fog colour (the FOG register's alpha is the fog factor, GL_FOG on).
glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
// An added layer (glBlendFunc(GL_ONE, ...)): fog x layer, fading to nothing.
glFinalCombinerInputNV(GL_VARIABLE_A_NV, GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA);
glFinalCombinerInputNV(GL_VARIABLE_B_NV, GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_C_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
glFinalCombinerInputNV(GL_VARIABLE_D_NV, GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB);
```

- A vertex program gives the fog its distance through `result.fogcoord` (`neon_alley`'s programs write the eye-space
  depth); fixed function makes it itself (`gl_lighting`: `GL_LINEAR` from 5 to 14 units, the clear colour the fog's).
- With fixed function, an added layer gets a black fog colour while it draws.
- Fog culling: nothing past the fog's end needs drawing.
- A light pool on the floor is cheapest as a term in the floor's own combiners (falloff and a spot cone, as
  `neon_alley`'s lamp); a separate added pass costs a blended pass over its area.

## Particles: point sprites or quads

`gl_particles`. One vertex a particle: a `GL_POINTS` draw from arrays, each point a square of `glPointSize` pixels
shrinking with distance, the texture's coordinates run across it.

```cpp
void SetUpSprites(GLuint dot)
{
    constexpr float DISTANCE_AT_FULL_SIZE = 6.0f;
    // Size divided by sqrt(a + b d + c d^2): with c alone, size * DISTANCE_AT_FULL_SIZE / d.
    const GLfloat attenuation[3] = {0.0f, 0.0f, 1.0f / (DISTANCE_AT_FULL_SIZE * DISTANCE_AT_FULL_SIZE)};
    glActiveTexture(GL_TEXTURE0);  // GL_COORD_REPLACE works on units 0 and 3 only
    glBindTexture(GL_TEXTURE_2D, dot);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glTexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, GL_TRUE);
    glEnable(GL_POINT_SPRITE);
    glPointParameterfv(GL_POINT_DISTANCE_ATTENUATION, attenuation);
    glPointParameterf(GL_POINT_SIZE_MIN, 1.0f);
    glPointParameterf(GL_POINT_SIZE_MAX, 63.0f);
}

// Smoke over what is behind it, then sparks adding their light; both test depth but write none.
void DrawParticles()
{
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glEnable(GL_POINT_SPRITE);
    glEnable(GL_TEXTURE_2D);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    DrawSwarm(smoke, 60.0f);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    DrawSwarm(sparks, 5.0f);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_POINT_SPRITE);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}
```

- Points are at most 63 pixels: big smoke puffs, steam and anything that turns are camera-facing quads (`neon_alley`'s
  `DrawSteam`), four vertices each.
- Additive particles need no sorting; alpha-blended ones look right sorted back to front.
- Overdraw is the cost: many large blended particles near the camera fill the screen many times. Fade them out near the
  camera, skip the faintest, or draw them into a small target and add it once (as the glow).

## Rim light and Fresnel

A bright edge where a surface turns away from the eye separates characters from the background and makes water and
glass read as such. The vertex program works out `1 - N.E` (the normal against the direction to the eye, both in the
same space), squares it once or twice for a tighter edge, scales it by a colour (the sky's, the key light's) and writes
it to the secondary colour's RGB (not its alpha, which carries the fog); the final combiner adds it (`GL_SPARE0_PLUS_SECONDARY_COLOR_NV`, or the E x F product).
Per vertex is enough on characters; on water, mix the reflection over the refraction by the same term instead of adding
it. It costs a few vertex program instructions and no texture read: 0.3 ms for one title's characters with their
specular.

**Lighting models in one stage** (the Quake3 port): the vertex program does the light-grid diffuse into the primary
colour, a half-vector highlight (`LIT`) into the secondary colour and adds a rim term (`(1 - N.E)^4` times the model's
own light); one combiner stage makes `texture x (primary + secondary)`, so the highlight takes the skin's colour and dark
parts stay matt. With alpha the texture's times the primary's, the same setup serves the engine's alpha-tested and
blended model stages.

## Dynamic point lights

A light that moves (a rocket, a muzzle flash, a lamp carried along) is an added pass over what it lights. Drawn naively it
is a full blended pass a light; the Quake3 port's way at 720p on a 1.6:

- **Only the triangles it reaches:** gather the surfaces whose bounds meet the light's sphere and draw only those.
- **Only the pixels it reaches:** project the sphere's centre and radius to a screen rectangle and set `glScissor` to it
  for the light's draws (the whole screen when the sphere holds the eye).
- **All lights after the scene, together:** each light's combiner setup differs from the scene's, and switching setups
  batch by batch cost the CPU more than the light itself (the world's draws went from 2.5 to 7.2 ms of CPU with one light
  mixed in, 4.1 ms with its passes gathered after; PERFORMANCE.md section 5).
- **Per pixel:** the vertex program writes the unnormalized vector to the light, scaled by 1 / radius, as texture
  coordinates of a normalization cube map (exact direction across large faces) and as the primary colour; one combiner
  stage makes the falloff `1 - dot(v, v)`, another the bump's `N.L` from the normal map. Five general stages did it,
  with a specular power of 8 (the gloss multiply and the highlight's add in the final combiner's E x F).
- On models, lights go in as program parameters of the model's own pass: no extra draw.
- **The falloff must come from the unnormalized vector per pixel,** never from vectors normalized per vertex and
  interpolated: a light just above a large floor polygon vanishes in its middle. Leaving the specular term ungated by
  `N.L` (a slight leak on faces turned away) was acceptable.

## Colour grading and vignette

A title gets its mood from its colours: warm highlights, cool shadows, deep blacks, an edge that falls into darkness.
An additive bloom (`glBlendFunc(GL_ONE, GL_ONE)`) can only add light: it cannot tint, darken or add contrast to the scene
under it. Grading the whole scene through a render target means a full-frame copy, costly at 720p. The cheap ways:

- **Tint in the light:** fold the grade into the scene's own light, fog and ambient colours (warm key light, cool
  ambient). Changing them is a few constants a frame, and every surface follows.
- **Vignette and local tint by a multiplying pass:** `glBlendFunc(GL_ZERO, GL_SRC_COLOR)` over a grid of quads (8 x 8)
  whose vertex colours carry the darkening and the tint, with no texture, drawn only over the cells whose colours are not
  1 (the outer ring for a vignette). One title tinted each level this way for 0.45 ms at 720p; the whole grid cost 1.0 ms.
- **Fades and flashes** with the same pass's colours, or a combiner constant (`GL_CONSTANT_COLOR0_NV`, 21 push buffer
  words alone) in passes the title draws anyway.

## Life: motion that costs next to nothing

A still picture reads as cheap; a world that moves reads as rich. Most motion is a change of a matrix or a constant, a
few push buffer words each:

- Scroll textures with the texture matrix (`glMatrixMode(GL_TEXTURE)`): flowing water and lava, drifting mist (two noise
  layers moving apart, multiplied in the combiners), clouds' shadows over terrain.
- Move vertices in the vertex program: waves, grass and banners in the wind, a breathing creature; the time goes in as
  one `program.env` parameter.
- Flicker lights and pulse emissive parts with combiner constants (torches, screens, warning lights); let the glow follow.
- Spend particles where the eye goes: sparks at impacts, dust at the feet, embers above fire (`gl_particles`).

## Normal maps from pictures

Art without normal maps still gets bump mapping: take each texel's brightness as a height, the slopes to its neighbours
(right minus left, up minus down) as x and y, a strength as z, normalize, and store the direction as `0.5 + 0.5 v`
(the half-bias reading, "Hardware rules" above). Do it at load on a worker thread or once at build time; mipmap the
result, and keep gloss in its alpha (bright, smooth texels shinier). Mortar and cracks sink, faces bulge, pixel art and
tiles gain depth. A strength of 2 to 4 suits most pictures; flat textures stay flat, which is right. Smoothing the
brightness first (a 1-2-1 filter) and taking Sobel slopes gives cleaner normals from noisy pictures; store them as DXT5
(about 1 MB for a whole map's textures in the Quake3 port).

- **Smooth first:** without the 1-2-1 smoothing across and down, a picture's grain becomes relief and floors look like
  sandpaper. Scale the strength down for larger pictures.
- **Gloss from brightness** looks blotchy close up with a strong specular: a specular constant of 0.5 suited, 0.8 did not.
- **Skip the colour pipeline:** a normal map's texels must not get the gamma or intensity scaling an engine applies to
  colour textures on upload.
- **Tangents for a world made at load:** one tangent a planar face (summed over its triangles), per vertex along the
  grid's two directions for curved patches, per-vertex sums for loose triangles (each normalized first, so direction
  counts, not area). Store them as 4 bytes (`0.5 + 0.5 v`, the handedness in the fourth) read through a normalized-byte
  generic attribute (`glVertexAttribPointerARB(6, 4, GL_UNSIGNED_BYTE, GL_TRUE, ...)`), and make the bitangent with a
  cross product in the vertex program.

- **Relief from baked light, with no extra pass:** a world lit by light maps has no light direction per pixel. Store one
  per vertex (from the map's light grid, turned into the surface's tangent space) in a 4-byte vertex colour, with
  `1 - L.z` in its alpha, and make the combiners compute `light map x (N.L + (1 - L.z))`: a flat texel keeps its light
  map's brightness, and bumps light and shade toward the baked light. Sample the light grid a little off the surface
  (8 units along the normal), clamp the direction's z to at least 0.35 so light never comes from behind, and flatten it
  toward the normal by the share of the light that is ambient. A light-mapped world leaves the vertex colour unused, so
  it costs no memory.

## A default effects stack at 720p

What one 3D title (a dungeon of blocks at 1280 x 720, 60 fps) drew, and what each cost on a console. Its first version,
fixed-function lighting, fog, sprites and blob shadows, took 5 ms of a 16.7 ms frame; this took 11 to 13 in a quiet
scene, and 14 in its busiest fights (with see-through walls and grading), its worst frames about 16.4:

| The look | How | GPU time |
|---|---|---|
| surfaces bump-mapped, lit per pixel, with a half-vector specular | eight combiner stages fed by a vertex program; normal maps made from the tiles | about 5 ms for the screen |
| a lantern's shadows over the whole world | a 256 x 256 depth map, compared in the combiners | 0.8 ms |
| bloom | small targets, the combiner blur, added once | about 2 ms |
| water reflecting the world, rippled; lava churning | a planar reflection lit cheaply, moved by a texture-shader offset read; chunks outside it culled | 0.5 ms |
| mist drifting over the floor | two scrolling noise textures multiplied in the combiners | about 1 ms |
| characters with rim light and specular | combiners | 0.3 ms |
| the SDK's untimed rest | | 1 to 2 ms |

Start a 3D title from this stack and build the whole look first, even if the frame runs over. Trim it ("Quality tiers"
below) only once the look and the play are done, and ask the person before each cut ([`../AGENTS.md`](../AGENTS.md),
"How to work").
What that title cut first to hold 60 fps, each with no visible loss:

1. The shadow map at 256 x 256 instead of 512 x 512: 2 to 0.8 ms.
2. Region culling of the world's chunks ("Combining effects"): 6.5 to 5.5 ms.
3. Fewer lights per vertex in the per-pixel program (two moving lights, not three), on a partly vertex-bound pass.
4. The bloom's depth pre-pass (it hides glows behind walls, which are rarely hidden): 0.3 ms.
5. Multisampling off: 2x at 720p had cost the world pass 3.3 to 9 ms.

## Combining effects

The costs in the table are each sample's own: its screen coverage, its lights, its one effect. In a title they add up
differently:

- **Costs scale with screen coverage**, and per-vertex lighting with the vertices lit: a floor that fills the screen
  costs several times the sample's, a mesh with twice the lights or vertices about twice its lighting.
- **A mirror pass draws the scene again:** light it cheaply (2 lights, no per-pixel lighting), into a target a quarter
  of the screen or less.
- **Draw opaque things before a costly surface**, so Z-cull removes the hidden pixels before the combiners or texture
  shaders run for them.
- **Keep the costly path where it is seen:** per-pixel or texture-shader surfaces where the player looks, plain
  textured ones outside it (a plain floor outside the play area).
- **Mipmap the textures an offset read samples, bilinear** (`GL_LINEAR_MIPMAP_NEAREST`): the moved reads stay close in
  memory.
- **Blur with the combiners:** a 4-tap combiner pass (`gl_glow`'s `BlurPass`) is several times cheaper than many
  blended quads.
- **A pass that redraws only some pixels** (see-through walls, decals, highlights): let the first pass write depth only
  where it draws solid pixels (alpha test), then draw the second with `glDepthFunc(GL_LESS)` and depth writes off, so
  Z-cull rejects the pixels already drawn at equal depth before they are shaded. Both passes compute the same alpha;
  the first keeps one side of the test (`GL_GREATER`), the second the other (`GL_LEQUAL`). The second may draw more
  geometry than it needs, never a looser test, or the pixels the first left out stay black.
- **A per-vertex choice spreads over the whole face:** a fade, mask or highlight decided per vertex smears across big
  faces (a block's side is a world unit wide). Decide per object (give every vertex of a block its block's centre as an
  attribute, so the choice is the same across it) or per pixel (a screen-space mask texture, its coordinates from the
  vertex program: screen position is linear across a face).
- **Tile and voxel worlds: mesh by small regions.** Build each chunk's index list region by region (4 x 4 cells a run),
  record each region's first index and count, and draw consecutive visible regions in one call. Every pass then culls
  to what it needs: the main pass by the frustum (one title's world pass 6.5 to 5.5 ms, its edges mostly off screen),
  the reflection, the shadow map and any partial redraw.
- **A pass that redraws geometry runs its vertex program again for every vertex:** draw only the part it needs. One
  title's second pass over whole 16 x 16 chunks through a 95-instruction lighting program took about 4 ms; index lists
  built region by region (4 x 4 cells a run, drawn by offset into the element buffer) and a short vertex-lit program
  for the faded pixels brought it to about 0.5 ms.
- **Measure each pass after adding it:** `gl::BeginPass` and `gl::EndPass` put its GPU time on the frame statistics'
  line, beside the untimed rest; judge on a console.

A 720p title on a console, before and after:

| Pass | Before | After | What changed |
|---|---|---|---|
| texture-shader floor | 6.7 ms | 3.5 ms | the walls drawn first (Z-cull), the offset read only inside the play area |
| mirrored scene | 4.3 ms | 2.1 ms | 2 lights |
| glow blur | 2.9 ms | 0.46 ms | the 4-tap combiner blur in place of blended quads |
| characters | 2.3 ms | 1.5 ms | indexed, less tessellated |
| the frame's GPU time | 20.6 ms | 12.3 ms | |

## Quality tiers at 720p

A frame at 60 fps has 16.7 ms; GPU budgets below are for the GPU's whole frame, as the frame statistics measure it.

| Tier | What it draws | GPU budget at 720p |
|---|---|---|
| Base | fixed-function lighting and fog, 16-bit colour, Z24S8, a small glow (quarter and eighth size, added once) | about 4 ms: `gl_glow`'s whole frame (1.6) |
| Rich | Base + per-pixel lighting and bump maps in the combiners, cube-map reflections, a planar reflection at a quarter of the screen | about 8 to 10 ms: `gl_per_pixel_lighting` (3.9 ms) and `gl_water` (4.6 ms) together, plus the glow |
| Showcase | Rich + texture-shader water and haze, shadow maps, particles | `neon_alley` (all of it, 16-bit): 17.0 ms a frame |

What to offer first when a finished title's frame runs over, cheapest picture loss first (the person picks what goes):

1. Full-size targets: draw reflections, glows and shadow maps smaller (a quarter of the screen, 256 or 512 maps).
2. Blended full-screen layers: merge them into one pass, or into the glow's small target.
3. Particles' overdraw near the camera.
4. Shadow maps for lights far away or small on screen.
5. Specular power stages and the second light: fewer combiner stages.
6. The planar reflection: a cube map instead.

Keep the 24-bit depth buffer (Z-cull) in every tier. Colour depth is the person's choice like any other trade: 16-bit
colour gave `neon_alley` 4.3 ms a frame and half its framebuffer memory, and with the GPU's dithering and the glows
gathered in a 32-bit target it looks like 32-bit on a TV ("Bloom and glow in 16-bit colour"). At 1080i plan the effects apart: 32-bit
framebuffers take 25 MB of the 64.
