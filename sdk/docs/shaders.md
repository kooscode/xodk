# Shaders: `xodk::graphics::shader`

Vertex programs and pixel setups for the NV2A without writing its methods by hand (`<xodk/graphics/shader.hpp>`, C API
`<xodk/graphics/shader.h>`). Text is assembled when the title runs; the assemblers report errors with a line and a column.
The samples `gpu_triangle`, `gpu_mesh`, `gpu_bumpenv_ripple` and `sdl3_shader` use them.

## Vertex programs

```cpp
shader::VertexProgram program;
if (program.Assemble(text) != shader::AssembleResult::SUCCESS)
    std::printf("%s\n", program.GetDiagnostic().message);   // line 4, column 9: mad reads c0 and c1: ...
program.Load();             // microcode into program memory from slot 0 (Load(address) for another place)
program.Bind();             // run it for the draws that follow; loads the constants the text defines
program.SetConstantMatrix("modelViewProjection", matrix.Data());
shader::UseFixedFunction(); // back to the fixed-function pipeline
```

Three syntaxes, picked by the first line; their front ends share one intermediate form and one NV2A back end:

| First line | Syntax |
|---|---|
| `!!ARBvp1.0` | ARB_vertex_program (below): `DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;`, ending with `END` |
| `!!VP1.0`, `!!VP1.1` | NVIDIA's NV_vertex_program and NV_vertex_program1_1: `DP4 o[HPOS].x, c[0], v[OPOS];`, ending with `END` |
| `vs.1.0`, `vs.1.1` (also `xvs.1.1`, `vs_1_1`) | Direct3D 8's vs.1.1 instruction set, one instruction a line, `;` or `//` comments |

**Instructions.** vs.1.1: `mov add sub mad mul rcp rcc rsq dp3 dp4 dph dst lit min max slt sge expp logp`, the macros
`exp log frc m4x4 m4x3 m3x4 m3x3 m3x2`, `nop`, `def cN, x, y, z, w`, and `mov a0.x, src` (the address register).
Direct3D 9's `dcl_*` lines are accepted and ignored. NV: `ARL MOV MUL ADD MAD RCP RSQ DP3 DP4 DST LIT MIN MAX SLT SGE EXP
LOG`, and with `!!VP1.1` also `DPH RCC SUB ABS`. `OPTION NV_position_invariant;` is not supported.

**Registers.**

| | vs.1.1 | NV_vertex_program |
|---|---|---|
| attributes | `v0`-`v15`, the NV2A's numbers (v0 position, v2 normal, v3 diffuse, v4 specular, v9-v12 texture coordinates 0-3) | `v[0]`-`v[15]` or `v[OPOS]`, `v[WGHT]`, `v[NRML]`, `v[COL0]`, `v[COL1]`, `v[FOGC]`, `v[TEX0]`-`v[TEX7]`; v[8] (TEX0) to v[14] are the NV2A's v9 to v15, v[15] its v8 (`shader::GENERIC_ATTRIBUTE_REGISTERS`, as OpenGL's generic attributes) |
| temporaries | `r0`-`r11`; `r12` reads oPos | `R0`-`R11`; `R12` reads o[HPOS] |
| constants | `c-96`-`c95`, `c[N]`, `c[a0.x + N]`, `c[N + a0.x]` | `c[N]` (-96 to 95), `c[A0.x]`, `c[A0.x + N]`, `c[A0.x - N]` |
| outputs | `oPos oD0 oD1 oB0 oB1 oFog oPts oT0-oT3` | `o[HPOS] o[COL0] o[COL1] o[BFC0] o[BFC1] o[FOGC] o[PSIZ] o[TEX0]-o[TEX3]` |

Constant register cN is the NV2A's constant slot N + 96 in both syntaxes, as Direct3D numbers them on the Xbox: c-38
and c-37 are the viewport scale and offset `gpu::SetViewport` writes.

**The viewport transform.** The NV2A applies no viewport transform and no divide by w to a program's oPos. By default
(`VertexProgramOptions::viewportTransform`) the assembler appends two slots that do it, so a program writes oPos in clip
space like a program for other hardware, with depth 0 (near) to 1 (far) as `xodk::math`'s projections give it:

```
mul oPos.xyz, r12, c-38     ; with rcc r1.x, r12.w in the same slot
mad oPos.xyz, r12, r1.x, c-37
```

`gpu::SetViewport` sets c-38 and c-37 (`gpu::Initialize` sets the whole framebuffer with depth 0 to 1). A program that
writes screen positions itself (a matrix with the viewport in it, and its own divide) turns the option off.

**Rules the NV2A sets**, checked with an error at the instruction:
- an instruction reads one constant register (the same one twice is fine) and one attribute;
- rcp, rcc, rsq, expp, logp, exp, log and `mov a0.x` read one component: write it (`.x`, `.y`, `.z` or `.w`);
- write masks are x, y, z, w in that order; a swizzle is one to four components (the last one repeats);
- 136 slots, the viewport transform's two included; `exp`, `log`, `frc` and the matrix macros take several;
- the matrix macros cannot write a register they read; `frc`, and `exp`/`log` into an output, need a temporary the
  program does not use.

**Pairing.** Each slot runs a MAC operation (`mov mul add mad dp3 dph dp4 dst min max slt sge`, `mov a0.x`) and an ILU
operation (`rcp rcc rsq expp logp lit`) side by side. With `VertexProgramOptions::pairInstructions` (the default) the
assembler puts neighbouring ones together where the result stays the same; a vs.1.1 line starting with `+` asks for it,
and is an error when the two cannot share a slot. A pair reads its sources before either writes; a paired ILU operation
writes only r1 (or an output), and the MAC operation of a pair cannot write r1; one output per slot.

**exp, log.** vs.1.1's `exp` and `log` give `expp`'s and `logp`'s z component (2^x and log2 x at the NV2A's precision)
in every component written. `frc` takes `expp`'s fraction (y).

**Constants by name.** A comment of the form `constant NAME cN [COUNT]` names COUNT registers from cN on (any comment
style: `; constant modelViewProjection c0 4`, `# constant light c4`; words after it are commentary). cgc's `#var ... : c[N], COUNT : ...` lines name
them too, and its `#const c[N] = x y z w` lines define values as `def` does. `SetConstant(name, vectors, count)` writes
four floats a vector; `SetConstantMatrix(name, matrix)` writes a 4 x 4 matrix of `xodk::math`'s (columns) as four rows,
for programs that use `m4x4` or `dp4` with one row a register. A program that multiplies a vector by columns
(`mul r0, v0.y, c1` ...) takes `SetConstant(name, matrix.Data(), 4)`. `shader::SetConstants(register, ...)` and
`shader::SetConstantMatrix(register, ...)` write by register number.

**ARB_vertex_program** follows the extension's grammar (case-sensitive; `#` comments): `OPTION ARB_position_invariant;`,
`ATTRIB`, `PARAM` (single and arrays), `TEMP`, `ADDRESS`, `OUTPUT`, `ALIAS`, every vertex attribute but
`vertex.matrixindex` and `vertex.weight[n > 0]` (no matrix palettes or vertex blending), every result, every state
binding (materials, lights, light model and products, texture generation planes, fog, clip planes, point parameters,
the model-view, projection, MVP, texture and program matrices with `.inverse`, `.transpose`, `.invtrans` and rows),
`program.env[n]` and `program.local[n]`, numbers, relative addressing (`arr[a.x + n]`) and all 27 instructions.
`GetParameters()` lists the parameters: each binding (a number, `program.env[n]`, `program.local[n]` or OpenGL state)
takes one constant register from c0 on, the same binding once; `Bind` loads the numbers, the OpenGL engine the rest (a
title that assembles ARB text itself sets the others with `SetConstants`). The NV2A's rules are met for the text: the
temporaries get r0-r11 by their live ranges, an instruction that reads two parameters or two attributes moves one into a
temporary first, and the instructions the NV2A lacks are built from its own:

| ARB | NV2A |
|---|---|
| `SUB`, `ABS` | `ADD` with the source negated, `MAX(x, -x)` |
| `FLR`, `FRC` | per component, `EXP`'s fraction (y), subtracted for `FLR` |
| `EX2`, `LG2`, `POW` | `EXP`'s and `LOG`'s z (2^x and log2 x at the NV2A's precision), `POW` as 2^(y log2 x) |
| `XPD` | `MUL` and `MAD` (w not written) |
| `SWZ` | moves of the source (plus and minus) and of a constant (0, 1, 0, 0) |

Limits: 128 instructions, 12 temporaries, 96 parameters, 1 address register, 16 attributes, and the 136 slots of the
NV2A with the viewport transform. A position-invariant program computes oPos first as the fixed-function pipeline does:
the position times its transform (a parameter of four rows, `StateItem::POSITION_ROW`, viewport included), divided by
w; the viewport transform is then not appended.

## Pixel setups

`shader::PixelSetup` is the NV2A's whole pixel pipeline: four texture shader stages (`textureStages`, each a
`TextureStageMode` with its input stage, dot mapping, clip-plane signs and bump matrix), up to eight general combiner
stages (`stages`, `stageCount`; each an RGB and an alpha `CombinerPortion` of four inputs, three outputs, scale, dot
products, mux, and two constants) and the final combiner (`finalCombiner`). Fill it in code (`Validate` checks it), or
from ps.1.x text:

```cpp
shader::PixelSetup pixels;
pixels.Assemble("ps.1.1\n tex t0\n texbem t1, t0\n mov r0.rgb, t1\n +mov r0.a, t0\n");
pixels.textureStages[1].bumpMatrix[0] = 0.0625f;   // what text cannot say
pixels.Bind();
```

`Bind` sends every combiner, the final combiner, the texture shader stages and the bump matrices in one push buffer
block (`Write` writes them into a title's own block). A stage mode the hardware cannot run in its place is sent as NONE.

**ps.1.x on the NV2A** (`ps.1.0` to `ps.1.3`, also `xps.1.1`): one texture shader stage per texture instruction and one
general combiner stage per arithmetic instruction (an `.rgb` instruction and a `+` co-issued `.a` one share a stage); r0
goes out through the final combiner.

| Texture instruction | Stage mode |
|---|---|
| `tex tN` | PROJECT_2D (PROJECT_3D or CUBE_MAP when `PixelSetupOptions::textures[N]` says so) |
| `texcoord tN` | PASS_THROUGH |
| `texkill tN` | CLIP_PLANE (kills the pixel when a coordinate is below 0) |
| `texbem tN, tM`, `texbeml tN, tM` | BUMP_ENVIRONMENT_MAP(_LUMINANCE), reading tM; the matrix, scale and offset in `textureStages[N]` |
| `texreg2ar tN, tM`, `texreg2gb tN, tM` | DEPENDENT_AR, DEPENDENT_GB |
| `texm3x2pad tN, tM`, `texm3x2tex tN+1, tM` | DOT_PRODUCT, DOT_ST |
| `texm3x3pad t1, tM`, `texm3x3pad t2, tM`, `texm3x3tex t3, tM` / `texm3x3vspec t3, tM` | DOT_PRODUCT twice, then DOT_STR_CUBE (DOT_STR_3D for a 3D texture) / DOT_REFLECT_SPECULAR |

`tM_bx2` in a dot product reads tM as -1 to 1 (dot mapping MINUS_ONE_TO_ONE_D3D). Texture instructions come first, one
per stage, in order. Not supported, with the reason in the message: `texm3x3spec` (its constant eye vector),
ps.1.2-1.4's own instructions (`texdp3`, `texm3x3`, `dp4`, `cmp`, ...) and the Xbox assembler's `xmma`/`xfc` family (fill
`stages` and `finalCombiner` in code instead).

| Arithmetic | Combiner (AB = A·B, CD = C·D) |
|---|---|
| `mov d, s` | A = s, B = 1, AB to d |
| `mul d, s0, s1` | A = s0, B = s1, AB to d |
| `add d, s0, s1` / `sub` | s0·1 + s1·(1 or -1), the sum to d |
| `mad d, s0, s1, s2` | s0·s1 + s2·1 |
| `lrp d, s0, s1, s2` | s0·s1 + (1 - s0)·s2 (s0 without modifiers, read as 0 to 1) |
| `dp3 d, s0, s1` | the RGB dot product A·B; with `.rgba` (or no mask) also into alpha (blue to alpha); never `.a` alone |
| `cnd d, r0.a, s1, s2` | the mux: s1 when r0.a is at least 0.5, else s2 |
| `nop`, `def cN, r, g, b, a` | nothing; a constant's value (0 to 1: the combiners' constants cannot be negative) |

Source modifiers `-s`, `1-s`, `s_bias`, `s_bx2`, `-s_bias`, `-s_bx2` are the input mappings; `.a` reads alpha, `.b` blue
(in alpha instructions). Instruction modifiers: `_x2`, `_x4`, `_d2`, `_bias` (also before `_x2`), and `_sat`: the
combiners keep every result between -1 and 1, so a register written with `_sat` is read back without its sign. A stage
reads at most two constants, c0-c7 by value: each stage has its own pair (`SetConstant(N, rgba)` changes cN in every stage
that reads it).

## With SDL's renderer

The NV2A renderer publishes its GPU handles as properties: the renderer's `"XODK.renderer.gpu_state_owner"`, a
texture's `"XODK.texture.gpu_memory"`, `"XODK.texture.gpu_address"`, `"XODK.texture.gpu_pitch"` and
`"XODK.texture.gpu_format"`. Call `SDL_FlushRenderer` before drawing with `xodk::graphics::shader` and the GPU directly;
SDL sends its own state again when it next draws. `samples/sdl3_shader` (in the SDK) does this.
