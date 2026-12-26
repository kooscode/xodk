gpu_mesh
========

![screenshot](screenshot.png)

Real geometry with a texture and lighting through the push buffer API (`xodk::graphics::gpu`): an extruded "XODK" tumbles
at speeds that drift to new random targets every three seconds. An NV_vertex_program lights it per vertex (one point
light: ambient, diffuse, specular) and a ps.1.1 shader textures it, both assembled at start-up (`xodk::graphics::shader`,
[`docs/shaders.md`](../../../docs/shaders.md)); matrices from `xodk::math`. The overlay shows the frame count and rate. For the first ten seconds the
model holds the same pose as gl_mesh, so captures of the two compare. No controls.

A rewrite on XODK's C++ API of nxdk's [mesh](https://github.com/XboxDev/nxdk/tree/master/samples/mesh) sample by Matt
Borgerson (2018), with changes by Jannik Vogel, Lucas Eriksson and Stefan Schmidt; Cg shaders rewritten as shader text,
math on `xodk::math`. nxdk's samples are MIT, as nxdk (THIRD_PARTY.md); so is XODK's version. The model and texture are
XODK's own: `gen_text_mesh.py` draws the letters from lines and ellipse arcs (no font) and extrudes them into `verts.h`;
`gen_texture.py` makes `texture.h`'s brushed steel from seeded noise (Python with numpy; the mesh also needs mapbox_earcut).
