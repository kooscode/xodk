gpu_bumpenv_ripple
==================

![screenshot](screenshot.png)

A picture, and below it the same picture as rippling water: texture stage 1 runs in bump-environment mode (ps.1.1's
`texbem t1, t0`), offsetting each pixel's coordinates by a signed DS/DT map (G8B8, made from `media/waves.png`'s red and
green) in stage 0, which the vertex program scrolls. The vs.1.1 program and both ps.1.1 setups are assembled at start-up
with `xodk::graphics::shader` ([`docs/shaders.md`](../../../docs/shaders.md)); the bump matrix, which text cannot give, is set in code
(`textureStages[1].bumpMatrix`). No controls.

A port of `bumpenv_ripple` from Voxel9's [xbox-xgu-examples](https://github.com/Voxel9/xbox-xgu-examples) (2020,
CC0-1.0), its Cg and nvparse shaders rewritten as text; `media/waves.png` comes from there too (CC0-1.0).
`media/xodk.png` is XODK's own, drawn by `gen_logo.py`.
