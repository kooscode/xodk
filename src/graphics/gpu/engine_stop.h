// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Stopping the GPU's engines at the register level, with no memory, interrupt or driver state behind it: the driver's
// start uses it (start_and_stop.cpp), and so does the title's start-up (src/runtime/c/start_up.cpp) for what the title
// before left running.

#pragma once

namespace xodk::graphics::gpu {

// Stops the FIFO: no channel switches, both caches' pushers and pullers off, the DMA pusher off, then a bounded wait
// for the DMA pusher and for the puller's hash look-up to finish. Returns whether both finished.
bool StopFifo();

// Stops what a title that left without stopping the GPU still has running, before this title's first allocation can be
// handed the memory it uses: a video overlay left showing is taken off the screen, and with a DMA pusher left on, a
// cache that still holds methods or a busy 3D engine, what the title had already sent is finished (bounded), the FIFO
// stops and the 3D engine gets a bounded wait. The display
// keeps scanning out the framebuffer it shows. A few register reads when nothing runs. For the start-up only: no
// thread but the entry thread exists and no driver is started.
void StopInheritedEngines();

}  // namespace xodk::graphics::gpu
