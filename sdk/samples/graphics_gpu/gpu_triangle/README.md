gpu_triangle
============

![screenshot](screenshot.png)

The GPU at its lowest level, through the push buffer API (`xodk::graphics::gpu`): a vertex program and a pixel shader,
assembled from text at start-up (`xodk::graphics::shader`, [`docs/shaders.md`](../../../docs/shaders.md)), draw a two-triangle background and a triangle
with a colour at each corner from a vertex array in contiguous memory, one frame per vertical blank. The overlay shows the
frame count and rate. No controls.

A rewrite on XODK's C++ API of nxdk's [triangle](https://github.com/XboxDev/nxdk/tree/master/samples/triangle) sample by
Matt Borgerson (2017), with changes by espes, Stefan Schmidt, Lucas Eriksson and Jannik Vogel; Cg shaders rewritten as
shader text. nxdk's samples are MIT, as nxdk (THIRD_PARTY.md); so is XODK's version.
