// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A profile capture (`xodk profile capture`'s .xprof file) turned into what the profile view draws: frames with their
// CPU and GPU times, each thread's spans and waits nested by depth, counters over time and marks, and the summary
// (slowest frames, spans by self time, waits, the GPU's passes). The numbers are the same as `xodk profile report`'s
// (tools/xodk/xodk.py, profile_report_data); test/profile_model.test.js checks both against one capture. Times are
// milliseconds from the capture's first event.

export interface Capture {
    format: string;
    version: number;
    cyclesPerSecond: number;
    title?: string;
    titleFolder?: string;  // the title's folder on the PC that captured it, for opening its lines
    console?: string;
    kernel?: string;
    capturedAt?: string;
    overwritten?: number;
    names: string[];
    // [sequence, time in cycles, thread, type, name index, value, extra]; a draw's parts (DRAW_PARTS) and a resource's shape
    // (RESOURCE_SHAPE) have four values, a captured draw (DRAW_GPU) three
    events: (number | number[])[][];
    // CPU samples (xodk profile capture --samples): the stacks, each a list of name indexes innermost first, and the
    // samples as [time in cycles, thread, stack index].
    // frameStacks: the same stacks as codeFrames indexes, with their lines (captures since lines were recorded).
    cpuSamples?: { hz: number; words: number; scan?: number; mode?: string; dropped: number; stacks: number[][]; frameStacks?: number[][];
        samples: number[][]; levels?: number[]; counters?: { events: [string, string]; deltas: number[][] };
        gpu?: ([number, number, number] | null)[] };  // [GpuGet, GpuPut, busy] per sample
    // The push buffer ring (state block version 12): physical base address and size in bytes.
    pushBuffer?: { base: number; size: number };
    // Counter totals without CPU samples (capture --counters without --samples): two OXOS-PMC info reads.
    pmc?: { events: [string, string]; totals: [number, number]; seconds: number };
    pictures?: { format: string; items: [number, number, number, string][] };  // [offset, width, height, base64]
    // The functions of the capture's stacks: [function name index, "file:line" name index, kind (CODE_KIND)].
    codeFrames?: number[][];
    // Stacks of file calls (FILE_BEGIN's value is an index here plus 1) and allocations, as codeFrames indexes innermost first.
    callStacks?: number[][];
    // The allocations (--allocations): made while recording, those with no record, their bytes, the records, and the ones
    // outstanding at the end (made while recording, not freed) as [bytes, frame, callStacks index].
    allocations?: { made: number; untracked: number; bytesMade: number; records: number; outstanding: number[][] };
    // The title's threads: [thread, name] from xodk::profile::NameThread, and with the debugger's thread list
    // [thread, name, state, priority, switches, kernelMilliseconds].
    threads?: [number, string, ...(number | null)[]][];
    // The thread switch records (contract C4b): [time in cycles, old thread, new thread, old state, wait reason], with
    // [counter0, counter1] appended when captured with counter snapshots.
    switches?: number[][];
    switchDropped?: number;
    // The debug output lines: [index into events, text].
    log?: [number, string][];
    // The frame budget in milliseconds and where it came from (xodk profile capture --budget, else the title's
    // SetFrameBudget, else the display's frame period).
    budgetMs?: number;
    budgetSource?: string;
    // The memory snapshots of the recorder (state block version 9): time, snapshot, frame, image, heap, GPU heap,
    // profiler and free/total memory, and the heap's and GPU heap's free-block histograms.
    memorySnapshots?: {
        time: number; snapshot: number; frame: number; titleImageBytes: number; heapUsedBytes: number; heapFreeBytes: number;
        heapLargestFreeBytes: number; heapFreeBlocks: number; gpuHeapUsedBytes: number; gpuHeapReservedBytes: number;
        gpuHeapLargestFreeBytes: number; gpuHeapAllocations: number; gpuHeapRegions: number; profilerBytes: number;
        freeMemoryBytes: number; totalMemoryBytes: number; heapHistogram: number[]; gpuHistogram: number[];
    }[];
    // OXOS-MEMORY? (contract C6): the memory the kernel and extensions hold, in 4 KB pages.
    oxosMemory?: Record<string, number>;
    // The console's debug output lines from OXOS-LOGTIMES?/OXOS-LOG? (contract C5): [time in cycles, text].
    consoleLog?: [number, string][];
}

// The kinds of code a frame is in: the C and C++ libraries, the runtime and the profiler; the SDK's and other libraries';
// the title's own (tools/xodk/xodk.py, TitleCode).
export const CODE_KIND = { LIBRARY: 0, OTHER: 1, OWN: 2 } as const;

export interface CodeFrame {
    function: string;
    location: string;  // "main.cpp:69": from the title's folder for its own code, else the file's name; '' when unknown
    kind: number;
}

// Where a cost comes from: the innermost frame in the title's own code, else the innermost outside the C and C++
// libraries, as "function (file:line)" (xodk.py's profile_site_label).
export function siteOf(frames: CodeFrame[]): string {
    const chosen = frames.find((frame) => frame.kind === CODE_KIND.OWN) ?? frames.find((frame) => frame.kind === CODE_KIND.OTHER) ?? frames[0];
    return chosen ? labelOf(chosen) : '?';
}

export function labelOf(frame: CodeFrame): string {
    return frame.location ? `${frame.function} (${frame.location})` : frame.function;
}

// A stack for people, innermost first, from the first frame outside the libraries outwards (xodk.py's profile_stack_labels).
export function stackLabels(frames: CodeFrame[], limit = 12): string[] {
    const start = Math.max(0, frames.findIndex((frame) => frame.kind !== CODE_KIND.LIBRARY));
    return frames.slice(start, start + limit).filter((frame) => !frame.function.startsWith('(deeper')).map(labelOf);
}

export interface Allocations {
    made: number;
    perFrame: number;
    bytesMade: number;
    outstanding: number;
    outstandingBytes: number;
    untracked: number;
    // The outstanding ones by where they were allocated, most bytes first.
    bySite: { site: string; count: number; bytes: number; firstFrame: number; lastFrame: number; stack: string[] }[];
    // The allocations and frees a frame (COUNT events), and with --allocations the churn by call site.
    churn?: {
        frames: number; allocations: number; frees: number; bytesAllocated: number; bytesFreed: number;
        perFrame: { allocations: number; frees: number; bytesAllocated: number; bytesFreed: number };
        bySite: { site: string; allocations: number; bytes: number; frees: number; freedBytes: number; stack: string[] }[];
    };
}

export interface AudioSummary {
    voicesInUse: { min: number; max: number; average: number; last: number; samples: number } | null;
    voicesTotal: number | null;
    streamBufferedMilliseconds: { min: number; max: number; average: number; last: number; samples: number } | null;
    dryMarks: number;
    dspLoadPermille: { min: number; max: number; average: number; last: number; samples: number } | null;
}

export interface MemoryMap {
    snapshot: number;
    frame: number;
    at: number;  // milliseconds from the capture's start
    totalBytes: number;
    freeBytes: number;
    kernelAndExtensionsBytes: number;
    titleImageBytes: number;
    heapUsedBytes: number;
    heapFreeBytes: number;
    heapLargestFreeBytes: number;
    heapFreeBlocks: number;
    gpuHeapUsedBytes: number;
    gpuHeapReservedBytes: number;
    gpuHeapLargestFreeBytes: number;
    gpuHeapAllocations: number;
    gpuHeapRegions: number;
    profilerBytes: number;
    resourcesByKind: Record<string, { count: number; bytes: number }>;
    blocks: { name: string; bytes: number }[];
    fragmentation: { heap: { histogram: number[]; largestBytes: number; freeBlocks: number; bounds: string[] };
        gpu: { histogram: number[]; largestBytes: number; freeBlocks: number; bounds: string[] } };
    oxos: Record<string, number> | null;
    change?: { fromAt: number; toAt: number; details: Record<string, number>; blocks: Record<string, number> };
}

export interface CpuSample {
    time: number;    // milliseconds from the capture's start
    thread: number;
    stack: number;   // into Cpu.stacks
    span: string;    // the innermost span open on its thread then
    level?: number;  // index into SAMPLE_LEVELS, when the capture has it
    counters?: [number, number];  // the sample's hardware counter deltas, when counted
}

// A sample's context from the sampler's Where and IRQL fields (xodk.py's PROFILE_SAMPLE_LEVELS).
export const SAMPLE_LEVELS = ['title passive', 'title dispatch or above', 'kernel passive or APC', 'kernel dispatch',
    'kernel above dispatch', 'OXOS extension'] as const;

export interface InterruptSample {
    time: number;  // milliseconds from the capture's start
    level: number;  // index into SAMPLE_LEVELS
    name: string;
    leaf: string;  // the innermost function on its stack
}

export interface Cpu {
    hz: number;
    dropped: number;
    mainThread: number;
    stacks: string[][];  // function names, innermost first
    lines: string[][];   // each stack frame's "file:line" ('' when unknown), as stacks
    frameKinds?: number[][];  // each stack frame's kind (CODE_KIND), as stacks, when the capture has code frames
    samples: CpuSample[];
    // Samples at dispatch level or above: the title's and the kernel's DPCs and interrupt routines.
    interrupts: InterruptSample[];
    // Each thread's lines: the title's own its samples were in or called from, and the hottest anywhere.
    titleLines: { line: string; thread: number; samples: number; share: number; milliseconds: number }[];
    hottestLines: { line: string; thread: number; samples: number; share: number; milliseconds: number }[];
    counterEvents: string[];  // the two hardware counter events, when the capture counted them
    self: { function: string; samples: number; share: number; counters?: [number, number] }[];   // where the processor was, most first
    total: { function: string; samples: number; share: number; counters?: [number, number] }[];  // on the stack, most first
    bySpan: { span: string; samples: number; functions: { function: string; samples: number }[] }[];
}

// The event types of <xodk/profile/profile.hpp> (EventType).
// The frame budget is the title's own target, never a fixed 60 fps: the budget given when capturing (--budget),
// else the title's SetFrameBudget (FRAME_BUDGET events, the latest wins), else the display's frame period, else
// 16.7 ms when the capture says nothing (an old capture).
export function frameBudget(given: number | undefined, givenSource: string | undefined, titleMicroseconds: number,
    refreshMilliHz: number): { milliseconds: number; source: string } {
    if (given !== undefined && given > 0)
        return { milliseconds: given, source: givenSource || 'recorded with the capture' };
    if (titleMicroseconds > 0)
        return { milliseconds: Math.round(titleMicroseconds / 10) / 100, source: 'set by the title' };
    if (refreshMilliHz > 0) {
        const hz = refreshMilliHz / 1000;
        return { milliseconds: Math.round(1000000 / refreshMilliHz * 10) / 10, source: 'the display\'s ' + hz + ' Hz' };
    }
    return { milliseconds: 16.7, source: 'assumed: the capture holds no refresh rate' };
}

export const EVENT = {
    START: 1, BEGIN: 2, END: 3, MARK: 4, COUNT: 5, FRAME: 6, WAIT_BEGIN: 7, WAIT_END: 8, GPU_FRAME: 9, GPU_PASS: 10,
    DRAW: 11, DRAW_PARTS: 12, DRAW_STATE: 13, DRAW_GPU: 14, SNAPSHOT: 15, RESOURCE: 16, RESOURCE_SHAPE: 17,
    FILE_BEGIN: 18, FILE_END: 19, DRAW_PICTURE: 20, DRAW_SETUP: 21, LOG: 22, VBLANK: 23, FRAME_COUNTERS: 24,
    SCOPE_COUNTERS: 25, BLOCK_BEGIN: 26, BLOCK_END: 27, FILE_OFFSET: 28, FRAME_BUDGET: 29,
    PIPELINE_COMBINERS: 64, PIPELINE_PROGRAM: 65, DRAW_PIPELINE: 66, DRAW_SAMPLING: 67,
    TARGET: 68, DRAW_GEOMETRY: 69, DRAW_POSITION: 70, FRAME_POSITION: 71,
} as const;

// What a thread is blocked on (BLOCK_BEGIN and BLOCK_END extra; BlockKind in profile.hpp).
export const BLOCK_KINDS = ['sleep', 'critical section', 'event', 'semaphore', 'mutex', 'thread join', 'other'] as const;

const FILE_OPERATIONS = ['open', 'read', 'write', 'seek'];

export interface FileCall {
    path: string;
    operation: string;
    milliseconds: number;
    bytes: number;  // -1: failed
    at: number;     // milliseconds from the capture's start
    from?: string;     // the title's line that made it (with a stack recorded)
    stack?: string[];  // the stack above the call, innermost first
}

export interface FilePath {
    path: string;
    milliseconds: number;
    opens: number;
    reads: number;
    readBytes: number;
    writes: number;
    writtenBytes: number;
    seeks: number;
    failed: number;
}

export interface Files {
    calls: number;
    milliseconds: number;
    readBytes: number;
    writtenBytes: number;
    byPath: FilePath[];   // by time, largest first
    slowest: FileCall[];
    bySite: { site: string; calls: number; milliseconds: number; bytes: number; paths: string[]; stack: string[] }[];
}

// The GL formats and buffer usages a resource inventory names (tools/xodk/xodk.py has the same table).
const FORMATS: Record<number, string> = {
    1: '1 component', 2: '2 components', 3: 'RGB', 4: 'RGBA', 0x1902: 'DEPTH_COMPONENT', 0x1906: 'ALPHA', 0x1907: 'RGB', 0x1908: 'RGBA',
    0x1909: 'LUMINANCE', 0x190A: 'LUMINANCE_ALPHA', 0x803C: 'ALPHA8', 0x8040: 'LUMINANCE8',
    0x8045: 'LUMINANCE8_ALPHA8', 0x8050: 'RGB5', 0x8051: 'RGB8', 0x8056: 'RGBA4', 0x8057: 'RGB5_A1', 0x8058: 'RGBA8',
    0x80E1: 'BGRA', 0x81A5: 'DEPTH_COMPONENT16', 0x81A6: 'DEPTH_COMPONENT24', 0x83F0: 'DXT1', 0x83F1: 'DXT1 (alpha)', 0x83F2: 'DXT3',
    0x83F3: 'DXT5', 0x88F0: 'DEPTH24_STENCIL8', 0x88E0: 'stream draw', 0x88E4: 'static draw', 0x88E8: 'dynamic draw', 0x8D62: 'RGB565',
};

function formatName(code: number): string {
    return code === 0 ? '' : FORMATS[code] ?? '0x' + code.toString(16).toUpperCase().padStart(4, '0');
}

export interface Resource {
    kind: string;
    name: number;
    bytes: number;
    levels: number;
    width: number;
    height: number;
    depth: number;
    format: string;
    faces: number;
    madeAt?: string;  // the line that made it (a texture's upload)
}

export interface Resources {
    at: number;  // milliseconds from the capture's start
    count: number;
    bytes: number;
    byKind: { kind: string; count: number; bytes: number }[];  // largest first
    largest: Resource[];
}

// The high-water marks from the counters (bytes; null when the capture has no such counter).
export interface Memory {
    freeMemoryLowest: number | null;
    heapUsedHighest: number | null;
    gpuHeapUsedHighest: number | null;
    stagingBytesAFrameHighest: number | null;
    pushBufferBytesAFrameHighest: number | null;
}

// The state groups a draw sent (DRAW_STATE's bits, <xodk/profile/profile.hpp> DrawGroup).
export const DRAW_GROUPS = ['transform', 'texture matrices', 'lights', 'fog', 'texture stages', 'combiners', 'combiner constants', 'raster',
    'blend', 'depth', 'stencil', 'scissor', 'vertex program', 'program constants', 'viewport', 'other'];

// The counters a captured frame writes for its unmeasured draws, by cause.
const UNMEASURED_COUNTERS: Record<string, 'query' | 'slots' | 'collecting'> = {
    'captured frame unmeasured: query': 'query', 'captured frame unmeasured: slots': 'slots',
    'captured frame unmeasured: collecting': 'collecting',
};

// The parts of a draw's time (DRAW_PARTS, then the arrays' time, then DRAW_SETUP's). The console times the program,
// texture stages and combiners inside the state it sends; the model takes them out of it, so the parts add up ("other
// state"), and what none covers is the rest of the draw call.
export const DRAW_PARTS = ['other state', 'vertex program', 'texture stages', 'combiners', 'client-array staging', 'draw checks',
    'GPU claim and texture bindings', 'vertex setup', 'push buffer block'];

export interface Draw {
    time: number;          // when the call ended
    thread: number;
    span: string;          // the innermost span open on its thread
    site: string;          // the line that called the GL ("(the SDK's own)" for its own draws)
    milliseconds: number;
    elements: number;
    parts: number[];       // milliseconds, in DRAW_PARTS' order
    groups: number;        // DRAW_GROUPS' bits
    stagedBytes: number;
    // In a captured frame (xodk profile capture --frame): the GPU's time for it (from the end of the draw before) and
    // the pixels it wrote.
    gpuMilliseconds?: number;
    pixels?: number;
    // Set when the measured frame ran the draw slower than a typical frame: the draw's share of what its span's GPU
    // pass takes on the other frames (the median), as in `xodk profile report`.
    typicalGpuMilliseconds?: number;
    // In the pictures' frame (xodk profile capture --pictures): the picture of the render target after it.
    picture?: number;
    upsideDown?: boolean;
    // In a captured frame: the frame it was drawn in, and whether its GPU time includes unmeasured draws before it.
    frame?: number;
    includesUnmeasured?: boolean;
    // The NV2A pipeline facts recorded for it (--draws), its texture sampling state, the vertex cache model of a
    // captured indexed draw, the render target it was drawn into and the findings it triggers.
    pipeline?: DrawPipelineFacts;
    sampling?: SamplingState;
    geometry?: DrawGeometry;
    target?: number;
    pushBufferPosition?: number;  // byte offset in the push buffer ring where the draw's block starts
    findings?: string[];
}

export interface DrawGeometry {
    misses: number;
    triangles: number;
    missRatio: number;
    cacheSize: number;
}

export interface Nv2aTarget {
    target: number;
    width: number;
    height: number;
    samples: number;
    colorFormat: string;
    depthFormat: string;
    hasColor: boolean;
    hasDepth: boolean;
    hasStencil: boolean;
    swizzled: boolean;
    colorStandIn: boolean;
    depthTiled: boolean;
    depthCompressed: boolean;
    depthSource: string;
    depthTile: number | null;
    depthFirstTag: number | null;
    multisampleFilter: string;
    draws: number;
    vertices: number;
    pixels: number;
    gpuMilliseconds: number;
    titleDisabledDraws: number;
    stencilFailDraws: number;
    depthCulling: boolean;
    depthCullingReasons: string[];
}

export interface DrawPipelineFacts {
    setup: number;
    primitive: string;
    indexed: boolean;
    vertexSource: string;
    program: boolean;
    programSerial: number;
    lights: number;
    textureShader: boolean;
    vertexBytes: number;
    depthCulling: boolean;
    depthCullingOff: string[];
    blend: boolean;
    alphaTest: boolean;
    depthWrite: boolean;
    stencil: boolean;
    colorWriteMask: number;
    depthAlwaysWrite: boolean;
}

export interface SamplingUnit {
    enabled: boolean;
    mipmaps: boolean;
    minify: string;
    magnifyLinear: boolean;
    anisotropy: number;
    swizzled: boolean;
    compressed: boolean;
    shaderMode: string;
    clipPlane: boolean;
    sizeClass: number;
}

export interface SamplingState {
    units: SamplingUnit[];
    runsWithoutTexture: number[];
}

export interface Nv2aCombinerSetup {
    setup: number;
    stages: number | null;
    deadStages: number[];
    copyOnlyStages: number[];
    readsTextureUnits: number[];
    enabledTextureUnits: number[];
    shaderReadTextureUnits: number[];
    constantsRead: number[][];
    finalInputs: string[];
    readsFog: boolean;
    readsSecondary: boolean;
    perStageConstants: boolean;
    unknown?: boolean;
    draws: number;
    vertices: number;
    gpuMilliseconds: number;
    pixels: number;
    where: string;
}

export interface Nv2aProgram {
    serial: number;
    slots: number | null;
    kind: string;
    attributesRead: number[];
    outputsWritten: (string | number)[];
    constantsRead: number | null;
    unknown?: boolean;
    draws: number;
    vertices: number;
    vertexLoad: number | null;
    vertexLoadPerFrame: number | null;
    gpuMilliseconds: number;
    pixels: number;
    where: string;
}

export interface Nv2aDrawPipelineSummary {
    draws: number;
    byPrimitive: Record<string, number>;
    indexed: number;
    nonIndexed: number;
    byVertexSource: Record<string, number>;
    byVertexBytes: Record<string, number>;
    depthCulling: { on: number; off: number; stencilFail: number; depth16: number; titleOff: number };
    blendOn: number;
    alphaTestOn: number;
    depthWriteOn: number;
    stencilOn: number;
    depthAlwaysWriteOn: number;
    byShader: { fixedFunction: number; program: number };
    byStageCount: { stages: number; draws: number; pixels: number; gpuMilliseconds: number }[];
}

export interface Nv2aSamplingSummary {
    draws: number;
    byFilter: { minify: string; anisotropy: number; draws: number; pixels: number; gpuMilliseconds: number }[];
    byAnisotropy: { anisotropy: number; draws: number; pixels: number; gpuMilliseconds: number }[];
    byMinify: { minify: string; draws: number; pixels: number; gpuMilliseconds: number }[];
    units: Record<string, number>;
}

export interface Nv2aFinding {
    id: string;
    what: string;
    where: string;
    draws: number;
    pixels: number;
    gpuMilliseconds: number;
    // Costliest first. costMilliseconds leaves out, for a per-pixel finding, the draws whose GPU time is vertex work.
    sites: { site: string; draws: number; pixels: number; gpuMilliseconds: number; costMilliseconds?: number }[];
    advice: string;
    details: Record<string, number>;
    draw?: number;
}

export interface Nv2aSummary {
    combinerSetups: Nv2aCombinerSetup[];
    programs: Nv2aProgram[];
    drawPipeline: Nv2aDrawPipelineSummary;
    sampling: Nv2aSamplingSummary;
    targets: Nv2aTarget[];
    findings: Nv2aFinding[];
}

// The pictures of a frame's draws: RGB565, base64, rows top to bottom as the memory held them, each of its own size (the
// targets of one frame differ), by its offset in the console's picture memory (Draw.picture).
export interface Pictures {
    byOffset: Record<number, { width: number; height: number; data: string }>;
    draws: Draw[];  // the draws with a picture, in the order they were drawn
}

export interface CapturedFrame {
    draws: number;
    totalDraws?: number;
    unmeasured?: { query: number; slots: number; collecting: number };
    frame?: number;
    gpuMilliseconds: number;
    pixels: number;
    screenPixels: number;
    bySpan: { name: string; draws: number; gpuMilliseconds: number; pixels: number }[];
    bySite: { name: string; draws: number; gpuMilliseconds: number; pixels: number }[];
    costliest: { index: number; draw: Draw }[];  // by GPU time, largest first
}

export interface DrawSummary {
    count: number;
    perFrame: number;
    averageMicroseconds: number;
    elementsPerDraw: number;
    parts: { name: string; microseconds: number }[];
    stagedKilobytesPerFrame: number;
    groupsSent: { name: string; share: number }[];  // the share of draws that sent each, largest first
    bySpan: { name: string; perFrame: number; averageMicroseconds: number }[];
    // Where the draws were made, most CPU time first: draws a frame, CPU time a frame and each, and the state they sent.
    bySite: { site: string; span: string; perFrame: number; millisecondsPerFrame: number; averageMicroseconds: number;
        sent: { name: string; share: number }[] }[];
}

export interface Span {
    name: string;
    start: number;
    end: number;
    depth: number;
    wait: boolean;
    file?: boolean;  // a file call: name is "read PATH" and so on
    block?: boolean; // a blocking wait (BLOCK_BEGIN/BLOCK_END); name is the block kind
    stack?: string[];  // the wait's or file call's call stack, innermost first
    site?: string;     // the title's line that made the file call or blocking wait ("function (file:line)"), when recorded
    object?: number;   // the blocked object's address
    value?: number;  // the value the title attached to the span (Scope::SetValue), when not 0
    // With the thread switch records: the time the span's thread ran and did not run, and the stretches another thread
    // took over during it.
    running?: number;
    preempted?: number;
    pauses?: { start: number; end: number; name: string }[];
    preemptions?: { name: string; milliseconds: number }[];
    // The part of the time off the CPU when no thread had work (the idle thread ran): the thread was waiting, for a
    // file, the display, a lock or a timer, and nothing took the CPU from it.
    idle?: number;
}

export interface RunInterval {
    start: number;  // milliseconds from the capture's start
    end: number;
}

export interface ThreadRunLane {
    thread: number;
    name: string;
    intervals: RunInterval[];
    sampled?: boolean;  // from 1 ms CPU samples in sampler mode all (capture --sample-idle)
}

export interface Track {
    thread: number;
    label: string;
    spans: Span[];
    depths: number;  // rows the spans take (deepest nesting plus one)
}

export interface Frame {
    frame: number;
    start: number;
    end: number;
    gpu?: number;  // the GPU's time for the frame, when read
    passes: { name: string; milliseconds: number }[];
    counters?: [number, number];  // the frame's FRAME_COUNTERS deltas
    // From the GPU sampler's get/put fields: time the main thread waited for the GPU, and the GPU's busy
    // and idle time in the frame at the sampling resolution.
    cpuWaitMilliseconds?: number;
    gpuBusyMilliseconds?: number;
    gpuIdleMilliseconds?: number;
    // The frame the profiler measured draw by draw: it waits for the GPU after every draw, so its length is the
    // profiler's and not the title's, and it is left out of the frame statistics.
    measured?: boolean;
}

export interface GpuLanePoint {
    time: number;     // milliseconds from the capture's start
    busy: boolean;
    backlog: number;  // bytes between the FIFO's get and put pointers, unwrapped with the ring's size
}

export interface GpuLane {
    hz: number;
    resolutionMilliseconds: number;
    points: GpuLanePoint[];
}

export interface Counter {
    name: string;
    points: [number, number][];  // time, value
    lowest: number;
    highest: number;
}

export interface MarkPoint {
    name: string;
    time: number;
    value: number;
    thread: number;
}

export interface LogEntry {
    time: number;  // milliseconds from the capture's start
    text: string;
}

export interface Totals {
    calls: number;
    milliseconds: number;
    selfMilliseconds: number;
    longest: number;
    value: number;  // the sum of the spans' Scope::SetValue values
    counters: [number, number];  // the sum of the spans' SCOPE_COUNTERS deltas
}

export interface Summary {
    frameCount: number;
    averageFrame: number;
    longestFrame: number;
    slowest: Frame[];
    measuredFrames: Frame[];  // frames measured draw by draw: not in frameCount's statistics (average, longest, slowest)
    gpuFrames: number;
    averageGpu: number;
    longestGpu: number;
    passes: { name: string; average: number; longest: number; frames: number }[];
    spans: { name: string; totals: Totals }[];  // by self time, largest first
    waits: { name: string; totals: Totals }[];  // by total time, largest first
    draws: DrawSummary;
    capturedFrame: CapturedFrame;
    memory: Memory;
    resources: Resources;
    files: Files;
    allocations: Allocations;
    cpu?: Cpu;  // set by summarizeRange: the CPU samples within the range
}

export interface ProfileModel {
    title: string;
    titleFolder: string;  // where the title's own files are (the capture's), for opening a line
    console: string;
    capturedAt: string;
    seconds: number;
    overwritten: number;
    // How far (ms) the title's events are from the debugger's CPU samples and thread switches (0: they overlap; null:
    // none of those). Over a tenth of a second, the events are from another recording and the lanes do not line up.
    eventsApartMs: number | null;
    budgetMs: number;  // the frame budget in milliseconds: frames above it are over budget
    budgetSource: string;  // where the budget came from: '--budget', 'set by the title', the display's rate or assumed
    frames: Frame[];
    tracks: Track[];
    runs: ThreadRunLane[];  // exact per-thread run lanes from the switch records (empty without them)
    sampledRuns: ThreadRunLane[];  // fallback run lanes from 1 ms CPU samples (mode all, --sample-idle)
    threadNames: Record<number, string>;  // NameThread names by thread id, disambiguated
    counterEvents: string[];  // the two hardware counter events (--counters), empty without them
    counters: Counter[];
    marks: MarkPoint[];
    log: LogEntry[];
    vblanks: number[];  // vertical blank times in milliseconds from the capture's start
    draws: Draw[];
    drawGroups: string[];  // DRAW_GROUPS, for the view's page
    cpu: Cpu;
    fileCalls: FileCall[];  // every file call of the capture (for range summaries)
    pictures: Pictures;
    audio: AudioSummary | null;
    memoryMap: MemoryMap | null;
    nv2a: Nv2aSummary | null;
    gpuLane: GpuLane | null;  // the GPU's busy/idle ticks and backlog, with the GPU sampler's fields
    summary: Summary;
}

// The capture in text: a parse error or another file says why.
export function parseCapture(text: string): Capture {
    const capture = JSON.parse(text) as Capture;
    if (capture.format !== 'xodk-profile' || !Array.isArray(capture.events) || !Array.isArray(capture.names)) {
        throw new Error('not an XODK profile capture');
    }
    if (capture.version !== 1) {
        throw new Error(`a profile capture of format version ${capture.version}; this view reads version 1`);
    }
    return capture;
}

// An open span on a thread's stack: its name, start (cycles) and its children's total (cycles).
interface Open {
    name: string;
    start: number;
    children: number;
    wait: boolean;
}

function addTotals(table: Map<string, Totals>, name: string, total: number, self: number, value = 0): void {
    const entry = table.get(name) ?? { calls: 0, milliseconds: 0, selfMilliseconds: 0, longest: 0, value: 0, counters: [0, 0] as [number, number] };
    entry.calls += 1;
    entry.milliseconds += total;
    entry.selfMilliseconds += self;
    entry.longest = Math.max(entry.longest, total);
    entry.value += value;
    table.set(name, entry);
}

const DRAW_PRIMITIVES = ['points', 'lines', 'line loop', 'line strip', 'triangles', 'triangle strip', 'triangle fan', 'quads',
    'quad strip', 'polygon'];
const VERTEX_SOURCES = ['buffer', 'client arrays', 'immediate', 'display list'];
const PROGRAM_KINDS = ['ARB', 'NV', 'clip-plane variant'];
const PROGRAM_OUTPUTS: Record<number, string> = {
    0: 'position', 3: 'diffuse', 4: 'specular', 5: 'fog', 6: 'point size', 7: 'back diffuse', 8: 'back specular',
    9: 'texcoord 0', 10: 'texcoord 1', 11: 'texcoord 2', 12: 'texcoord 3',
};
const MINIFY_CLASSES = ['nearest', 'linear', 'mip nearest', 'mip linear'];
const SHADER_MODE_CLASSES = ['none', 'plain', 'dependent read', 'dot product', 'cull or clip plane', 'depth replace'];
// The same thresholds as the NV2A rules of `xodk profile report` (PROFILE_FINDING_RULES in tools/xodk/xodk.py).
const FINDING_DEFAULTS = {
    longStageCount: 4, longStageMinPixels: 10000, largeTextureSizeClass: 3, linearTextureSizeClass: 2,
    heavyProgramLoad: 2000000, heavyLightingLoad: 20000, alwaysDepthMinPixels: 10000, largeMeshVertices: 1000,
    fatVertexBytes: 32, vertexCacheMissRatio: 1.5,
};

function unpackWords(value: number | number[]): [number, number] {
    if (Array.isArray(value)) {
        return [value[0] >>> 0, value[1] >>> 0];
    }
    return [value >>> 0, Math.floor(value / 0x100000000) >>> 0];
}

function bitsOf(value: number, count = 32): number[] {
    const result: number[] = [];
    for (let index = 0; index < count; index++) {
        if (Math.floor(value / 2 ** index) % 2 === 1) {
            result.push(index);
        }
    }
    return result;
}

const TARGET_COLOR_FORMATS = ['none', 'RGB565', 'RGB555', 'RGBA8888', 'RGB888', 'RGBA4444', 'other'];
const TARGET_DEPTH_FORMATS = ['none', 'Z16', 'Z24S8'];
const TARGET_DEPTH_SOURCES = ['none', 'window', 'multisampled', 'renderbuffer', 'depth texture'];

function decodeTarget(target: number, value: number | number[]): Nv2aTarget {
    const [low, high] = unpackWords(value);
    const samplesCode = (low >>> 24) & 0x3;
    const colorCode = (low >>> 26) & 0xF;
    const depthCode = (low >>> 30) & 0x3;
    const flags = (high >>> 1) & 0x7F;   // bits 33-39 of the 64-bit value are bits 1-7 of the high word
    const depthSourceCode = (high >>> 8) & 0x7;
    const tile = (high >>> 11) & 0x7;
    const firstTag = (high >>> 14) & 0x1FFFF;
    const filterNicest = ((high >>> 31) & 1) !== 0;
    const tiled = (flags & 0x20) !== 0;
    const compressed = (flags & 0x40) !== 0;
    return {
        target, width: low & 0xFFF, height: (low >>> 12) & 0xFFF, samples: [1, 2, 4, 4][samplesCode] ?? 1,
        colorFormat: TARGET_COLOR_FORMATS[colorCode] ?? '?', depthFormat: TARGET_DEPTH_FORMATS[depthCode] ?? '?',
        hasColor: (flags & 1) !== 0, hasDepth: (flags & 2) !== 0, hasStencil: (flags & 4) !== 0,
        swizzled: (flags & 8) !== 0, colorStandIn: (flags & 0x10) !== 0, depthTiled: tiled, depthCompressed: compressed,
        depthSource: TARGET_DEPTH_SOURCES[depthSourceCode] ?? '?', depthTile: tiled ? tile : null,
        depthFirstTag: compressed ? firstTag : null, multisampleFilter: filterNicest ? 'convolution' : 'tent',
        draws: 0, vertices: 0, pixels: 0, gpuMilliseconds: 0, titleDisabledDraws: 0, stencilFailDraws: 0,
        depthCulling: true, depthCullingReasons: [],
    };
}

function decodeGeometry(value: number | number[], extra: number): DrawGeometry {
    const [misses, triangles] = unpackWords(value);
    return { misses, triangles, missRatio: triangles > 0 ? misses / triangles : 0, cacheSize: extra };
}

function targetCullingReasons(target: Nv2aTarget): string[] {
    const reasons: string[] = [];
    if (!target.hasDepth || target.depthFormat === 'none') {
        reasons.push('no depth buffer');
        return reasons;
    }
    if (target.depthFormat === 'Z16')
        reasons.push('16-bit depth');
    if (target.depthSource === 'depth texture')
        reasons.push('depth texture');
    if (target.swizzled)
        reasons.push('power-of-two (swizzled) depth target');
    if (!target.depthTiled)
        reasons.push('not tiled');
    return reasons;
}

function decodeCombinerSetup(setup: number, stageCount: number, value: number | number[]): Nv2aCombinerSetup {
    const [low, high] = unpackWords(value);
    const dead = low & 0xFF;
    const copy = (low >>> 8) & 0xFF;
    const reads = (low >>> 16) & 0xF;
    const enabled = (low >>> 20) & 0xF;
    const constants = ((low >>> 24) & 0xFF) | ((high & 0xFF) << 8);
    const finalInputs = (high >>> 8) & 0xFF;
    const flags = (high >>> 16) & 0x7;
    const shaderReads = (high >>> 19) & 0xF;
    const constantsRead: number[][] = [];
    for (let stage = 0; stage < stageCount; stage++) {
        for (let constant = 0; constant < 2; constant++) {
            if ((constants >>> (stage * 2 + constant)) & 1) {
                constantsRead.push([stage, constant]);
            }
        }
    }
    return {
        setup, stages: stageCount, deadStages: bitsOf(dead, stageCount), copyOnlyStages: bitsOf(copy, stageCount),
        readsTextureUnits: bitsOf(reads, 4), enabledTextureUnits: bitsOf(enabled, 4),
        shaderReadTextureUnits: bitsOf(shaderReads, 4), constantsRead,
        finalInputs: [...'ABCDEFG'].filter((_, index) => ((finalInputs >> index) & 1) !== 0),
        readsFog: (flags & 1) !== 0, readsSecondary: (flags & 2) !== 0, perStageConstants: (flags & 4) !== 0,
        draws: 0, vertices: 0, gpuMilliseconds: 0, pixels: 0, where: '',
    };
}

function decodeProgram(serial: number, slots: number, value: number | number[]): Nv2aProgram {
    const number = Array.isArray(value) ? value[0] + value[1] * 0x100000000 : value;
    const kind = number % 4;
    const attributes = Math.floor(number / 4) % 0x10000;
    const outputs = Math.floor(number / 262144) % 0x10000;
    const constants = Math.floor(number / 17179869184) % 0x100;
    return {
        serial, slots, kind: PROGRAM_KINDS[kind] ?? '?', attributesRead: bitsOf(attributes, 16),
        outputsWritten: bitsOf(outputs, 16).map((index) => PROGRAM_OUTPUTS[index] ?? index),
        constantsRead: constants, draws: 0, vertices: 0, vertexLoad: null, vertexLoadPerFrame: null,
        gpuMilliseconds: 0, pixels: 0, where: '',
    };
}

function decodeDrawPipeline(setup: number, value: number | number[], extra: number): DrawPipelineFacts {
    const number = Array.isArray(value) ? value[0] + value[1] * 0x100000000 : value;
    const flags = Math.floor(number / 0x100000000) & 0xFF;
    const depth = Math.floor(number / 0x1000000) & 0xFF;
    const primitive = extra & 0xF;
    const reasons: string[] = [];
    if ((depth & 1) === 0) {
        if ((depth & 2) !== 0)
            reasons.push('stencil fail operation');
        if ((depth & 4) !== 0)
            reasons.push('16-bit depth');
        if ((depth & 8) !== 0)
            reasons.push('title turned it off');
    }
    return {
        setup, primitive: DRAW_PRIMITIVES[primitive] ?? '?', indexed: (extra & 0x10) !== 0,
        vertexSource: VERTEX_SOURCES[(extra >>> 5) & 0x3] ?? '?', program: (extra & 0x80) !== 0,
        programSerial: number % 0x10000, lights: (extra >>> 8) & 0xF, textureShader: (extra & 0x1000) !== 0,
        vertexBytes: Math.floor(number / 0x10000) & 0xFF, depthCulling: (depth & 1) !== 0, depthCullingOff: reasons,
        blend: (flags & 1) !== 0, alphaTest: (flags & 2) !== 0, depthWrite: (flags & 4) !== 0, stencil: (flags & 8) !== 0,
        colorWriteMask: (flags >>> 4) & 0xF, depthAlwaysWrite: (extra & 0x2000) !== 0,
    };
}

function decodeSampling(value: number | number[], extra: number): SamplingState {
    const [low, high] = unpackWords(value);
    const units: SamplingUnit[] = [];
    for (let unit = 0; unit < 4; unit++) {
        const bits = unit < 2 ? (low >>> (unit * 16)) & 0xFFFF : (high >>> ((unit - 2) * 16)) & 0xFFFF;
        const shaderMode = (bits >>> 9) & 0x7;
        units.push({
            enabled: (bits & 1) !== 0, mipmaps: (bits & 2) !== 0, minify: MINIFY_CLASSES[(bits >>> 2) & 0x3] ?? '?',
            magnifyLinear: (bits & 0x10) !== 0, anisotropy: 1 << ((bits >>> 5) & 0x3), swizzled: (bits & 0x80) !== 0,
            compressed: (bits & 0x100) !== 0, shaderMode: SHADER_MODE_CLASSES[shaderMode] ?? '?',
            clipPlane: (bits & 0x1000) !== 0, sizeClass: (bits >>> 13) & 0x7,
        });
    }
    const runs: number[] = [];
    for (let unit = 0; unit < 4; unit++) {
        if (((extra >>> unit) & 1) !== 0)
            runs.push(unit);
    }
    return { units, runsWithoutTexture: runs };
}

interface FindingSite { site: string; draws: number; pixels: number; gpuMilliseconds: number; costMilliseconds?: number; }
// The findings whose cost is paid per pixel: combiner stages, texture reads and filtering, texture shaders.
const PIXEL_FINDINGS = new Set(['F1', 'F2', 'F3', 'F4', 'F5', 'F6', 'F7', 'F8']);
// A measured draw covering at most this share of its target, with a heavy vertex load, spends its GPU time on vertices.
const VERTEX_BOUND_PIXEL_SHARE = 0.25;
interface FindingBuilder {
    measured?: Map<number, { site: string; gpuMilliseconds: number; pixels: number; target?: number }>;
    id: string;
    what: string;
    advice: string;
    indices: Set<number>;
    sites: Map<string, FindingSite>;
    details: Record<string, number>;
    events?: number;
}

function summarizeNv2a(draws: Draw[], combinerSetups: Map<number, Nv2aCombinerSetup>, programs: Map<number, Nv2aProgram>,
    unmeasured: CapturedFrame['unmeasured'] | undefined, frameCount: number, targets: Map<number, Nv2aTarget>,
    counters: Map<string, Counter>): Nv2aSummary | null {
    const clearPoints = counters.get('depth-only clears leaving stencil a frame')?.points ?? [];
    const totalClears = clearPoints.reduce((sum, point) => sum + Math.max(0, point[1]), 0);
    if (combinerSetups.size === 0 && programs.size === 0 && targets.size === 0 && totalClears === 0
        && !draws.some((draw) => draw.pipeline !== undefined || draw.sampling !== undefined || draw.geometry !== undefined)) {
        return null;
    }
    const targetRows = [...targets.values()].sort((a, b) => a.target - b.target);
    for (const target of targetRows) {
        target.depthCullingReasons = targetCullingReasons(target);
        target.depthCulling = target.depthCullingReasons.length === 0;
    }
    const targetByNumber = new Map<number, Nv2aTarget>(targetRows.map((target) => [target.target, target]));
    const setups = new Map<number, Nv2aCombinerSetup>();
    for (const [number, setup] of combinerSetups) {
        setups.set(number, { ...setup, deadStages: [...setup.deadStages], copyOnlyStages: [...setup.copyOnlyStages],
            readsTextureUnits: [...setup.readsTextureUnits], enabledTextureUnits: [...setup.enabledTextureUnits],
            shaderReadTextureUnits: [...setup.shaderReadTextureUnits], finalInputs: [...setup.finalInputs], draws: 0, vertices: 0,
            gpuMilliseconds: 0, pixels: 0, where: '' });
    }
    const programsByLow16 = new Map<number, number[]>();
    for (const [serial, program] of programs) {
        program.draws = 0;
        program.vertices = 0;
        program.gpuMilliseconds = 0;
        program.pixels = 0;
        program.where = '';
        const list = programsByLow16.get(serial & 0xFFFF) ?? [];
        list.push(serial);
        programsByLow16.set(serial & 0xFFFF, list);
    }
    const unresolvedPrograms = new Map<number, Nv2aProgram & { indices: number[] }>();
    const programIndices = new Map<number, number[]>();
    const siteDraws = new Map<Map<string, number>, Map<string, number>>();
    const drawPipeline: Nv2aDrawPipelineSummary = {
        draws: 0, byPrimitive: {}, indexed: 0, nonIndexed: 0, byVertexSource: {}, byVertexBytes: {},
        depthCulling: { on: 0, off: 0, stencilFail: 0, depth16: 0, titleOff: 0 },
        blendOn: 0, alphaTestOn: 0, depthWriteOn: 0, stencilOn: 0, depthAlwaysWriteOn: 0,
        byShader: { fixedFunction: 0, program: 0 }, byStageCount: [],
    };
    const stageCounts = new Map<number, { stages: number; draws: number; pixels: number; gpuMilliseconds: number }>();
    const sampling: Nv2aSamplingSummary = {
        draws: 0, byFilter: [], byAnisotropy: [], byMinify: [],
        units: { enabled: 0, anisotropic: 0, noMipmaps: 0, linear: 0, compressed: 0, textureShader: 0, clipPlane: 0, runsWithoutTexture: 0 },
    };
    const filterStats = new Map<string, { minify: string; anisotropy: number; draws: number; pixels: number; gpuMilliseconds: number }>();
    const anisotropyStats = new Map<number, { anisotropy: number; draws: number; pixels: number; gpuMilliseconds: number }>();
    const minifyStats = new Map<string, { minify: string; draws: number; pixels: number; gpuMilliseconds: number }>();
    const findings = new Map<string, FindingBuilder>();
    const finding = (id: string, what: string, advice: string): FindingBuilder => {
        let builder = findings.get(id);
        if (!builder) {
            builder = { id, what, advice, indices: new Set(), sites: new Map(), details: {} };
            findings.set(id, builder);
        }
        return builder;
    };
    const addFinding = (builder: FindingBuilder, draw: Draw, index: number, detail?: string) => {
        if (builder.indices.has(index))
            return;
        builder.indices.add(index);
        const site = draw.site || "(the SDK's own)";
        const entry = builder.sites.get(site) ?? { site, draws: 0, pixels: 0, gpuMilliseconds: 0 };
        entry.draws += 1;
        if (draw.gpuMilliseconds !== undefined) {
            entry.pixels += draw.pixels ?? 0;
            entry.gpuMilliseconds += draw.gpuMilliseconds;
            builder.measured = builder.measured ?? new Map();
            builder.measured.set(index, { site, gpuMilliseconds: draw.gpuMilliseconds, pixels: draw.pixels ?? 0, target: draw.target });
        }
        builder.sites.set(site, entry);
        if (detail !== undefined)
            builder.details[detail] = (builder.details[detail] ?? 0) + 1;
    };
    const addSiteCount = (map: Map<string, number>, site: string) => {
        map.set(site, (map.get(site) ?? 0) + 1);
    };
    const updateSetupTopSite = (setup: Nv2aCombinerSetup, sites: Map<string, number>) => {
        // handled below through the top site map
    };
    const setupSites = new Map<number, Map<string, number>>();
    const programSites = new Map<number, Map<string, number>>();
    for (let index = 0; index < draws.length; index++) {
        const draw = draws[index];
        const pipeline = draw.pipeline;
        const samplingState = draw.sampling;
        const captured = draw.gpuMilliseconds !== undefined;
        const pixels = captured ? draw.pixels ?? 0 : 0;
        const gpuMs = captured ? draw.gpuMilliseconds ?? 0 : 0;
        const targetRow = draw.target !== undefined ? targetByNumber.get(draw.target) : undefined;
        if (targetRow) {
            targetRow.draws += 1;
            targetRow.vertices += draw.elements;
            if (captured) {
                targetRow.pixels += pixels;
                targetRow.gpuMilliseconds += gpuMs;
            }
            if (draw.pipeline) {
                if (draw.pipeline.depthCullingOff.includes('title turned it off'))
                    targetRow.titleDisabledDraws += 1;
                if (draw.pipeline.depthCullingOff.includes('stencil fail operation'))
                    targetRow.stencilFailDraws += 1;
            }
        }
        let setup: Nv2aCombinerSetup | undefined;
        if (pipeline !== undefined) {
            drawPipeline.draws += 1;
            drawPipeline.byPrimitive[pipeline.primitive] = (drawPipeline.byPrimitive[pipeline.primitive] ?? 0) + 1;
            if (pipeline.indexed)
                drawPipeline.indexed += 1;
            else
                drawPipeline.nonIndexed += 1;
            drawPipeline.byVertexSource[pipeline.vertexSource] = (drawPipeline.byVertexSource[pipeline.vertexSource] ?? 0) + 1;
            const vertexBytesKey = String(pipeline.vertexBytes);
            drawPipeline.byVertexBytes[vertexBytesKey] = (drawPipeline.byVertexBytes[vertexBytesKey] ?? 0) + 1;
            if (pipeline.program)
                drawPipeline.byShader.program += 1;
            else
                drawPipeline.byShader.fixedFunction += 1;
            if (pipeline.blend)
                drawPipeline.blendOn += 1;
            if (pipeline.alphaTest)
                drawPipeline.alphaTestOn += 1;
            if (pipeline.depthWrite)
                drawPipeline.depthWriteOn += 1;
            if (pipeline.stencil)
                drawPipeline.stencilOn += 1;
            if (pipeline.depthAlwaysWrite && pipeline.depthWrite)
                drawPipeline.depthAlwaysWriteOn += 1;
            if (pipeline.depthCulling)
                drawPipeline.depthCulling.on += 1;
            else {
                drawPipeline.depthCulling.off += 1;
                if (pipeline.depthCullingOff.includes('stencil fail operation'))
                    drawPipeline.depthCulling.stencilFail += 1;
                if (pipeline.depthCullingOff.includes('16-bit depth'))
                    drawPipeline.depthCulling.depth16 += 1;
                if (pipeline.depthCullingOff.includes('title turned it off'))
                    drawPipeline.depthCulling.titleOff += 1;
            }
            setup = setups.get(pipeline.setup);
            if (!setup) {
                setup = { setup: pipeline.setup, stages: null, deadStages: [], copyOnlyStages: [], readsTextureUnits: [],
                    enabledTextureUnits: [], shaderReadTextureUnits: [], constantsRead: [], finalInputs: [], readsFog: false,
                    readsSecondary: false, perStageConstants: false, unknown: true, draws: 0, vertices: 0, gpuMilliseconds: 0,
                    pixels: 0, where: '' };
                setups.set(pipeline.setup, setup);
            }
            setup.draws += 1;
            setup.vertices += draw.elements;
            setup.gpuMilliseconds += gpuMs;
            setup.pixels += pixels;
            const sites = setupSites.get(pipeline.setup) ?? new Map<string, number>();
            addSiteCount(sites, draw.site);
            setupSites.set(pipeline.setup, sites);
            if (captured) {
                const stages = setup.stages ?? 0;
                const entry = stageCounts.get(stages) ?? { stages, draws: 0, pixels: 0, gpuMilliseconds: 0 };
                entry.draws += 1;
                entry.pixels += pixels;
                entry.gpuMilliseconds += gpuMs;
                stageCounts.set(stages, entry);
            }
            if (pipeline.program) {
                const serial = pipeline.programSerial;
                const candidates = programsByLow16.get(serial) ?? [];
                const key = candidates.length > 0 ? candidates[0] : -1 - serial;
                let program: Nv2aProgram | undefined = candidates.length > 0 ? programs.get(key) : unresolvedPrograms.get(key);
                if (!program) {
                    program = { serial, slots: null, kind: 'unknown', attributesRead: [], outputsWritten: [], constantsRead: null,
                        unknown: true, draws: 0, vertices: 0, vertexLoad: null, vertexLoadPerFrame: null, gpuMilliseconds: 0,
                        pixels: 0, where: '' } as Nv2aProgram;
                    unresolvedPrograms.set(key, program as Nv2aProgram & { indices: number[] });
                }
                program.draws += 1;
                program.vertices += draw.elements;
                program.gpuMilliseconds += gpuMs;
                program.pixels += pixels;
                const sites = programSites.get(key) ?? new Map<string, number>();
                addSiteCount(sites, draw.site);
                programSites.set(key, sites);
                const indices = programIndices.get(key) ?? [];
                indices.push(index);
                programIndices.set(key, indices);
                if (program.slots !== null && pipeline.program && program.slots * draw.elements >= FINDING_DEFAULTS.heavyProgramLoad) {
                    addFinding(finding('F9', 'heavy vertex load', 'PERFORMANCE.md section 4: shorten vertex programs or reduce vertices; rank programs by slots times vertices.'),
                        draw, index);
                }
            } else if (pipeline.lights > 0 && pipeline.lights * draw.elements >= FINDING_DEFAULTS.heavyLightingLoad) {
                addFinding(finding('F9', 'heavy vertex load', 'PERFORMANCE.md section 4: reduce enabled lights or vertices (fixed-function lighting is per vertex).'),
                    draw, index, `${pipeline.lights} lights`);
            }
            if (setup.deadStages.length > 0 || setup.copyOnlyStages.length > 0) {
                if (!captured || pixels > 0) {
                    const f1 = finding('F1', 'dead or copy-only combiner stage', 'PERFORMANCE.md section 4: merge passes into the combiners; remove stages whose outputs nothing reads.');
                    addFinding(f1, draw, index);
                    if (setup.deadStages.length > 0)
                        f1.details['dead stages'] = (f1.details['dead stages'] ?? 0) + setup.deadStages.length;
                    if (setup.copyOnlyStages.length > 0)
                        f1.details['copy-only stages'] = (f1.details['copy-only stages'] ?? 0) + setup.copyOnlyStages.length;
                }
            }
            const unread = setup.enabledTextureUnits.filter((unit) => !setup!.readsTextureUnits.includes(unit)
                && !setup!.shaderReadTextureUnits.includes(unit));
            if (unread.length > 0) {
                addFinding(finding('F2', 'texture bound but never read', 'PERFORMANCE.md section 4: disable unused texture units or read their stage; every enabled stage costs texture setup and reads.'),
                    draw, index, unread.length === 1 ? `unit ${unread[0]}` : 'units');
            }
            const stages = setup.stages ?? 0;
            if (stages >= FINDING_DEFAULTS.longStageCount && captured && pixels >= FINDING_DEFAULTS.longStageMinPixels) {
                addFinding(finding('F3', 'long combiner set-up over many pixels', 'PERFORMANCE.md section 4: fewer general stages cost less fill; merge passes into fewer combiners.'),
                    draw, index, `${stages} stages`);
            }
            if (!pipeline.depthCulling) {
                const reasons = pipeline.depthCullingOff.length > 0 ? pipeline.depthCullingOff.join(', ') : 'off';
                addFinding(finding('F10', 'depth culling off', 'PERFORMANCE.md section 4: keep Z-cull on; prefer Z24S8, avoid stencil fail operations and do not disable culling.'),
                    draw, index, reasons);
            }
            if (pipeline.depthAlwaysWrite && pipeline.depthWrite && captured && pixels >= FINDING_DEFAULTS.alwaysDepthMinPixels) {
                addFinding(finding('F13', 'GL_ALWAYS with depth writes', 'PERFORMANCE.md section 4: avoid GL_ALWAYS with depth writes on big surfaces; the packets cannot be stored compressed.'),
                    draw, index);
            }
            if (pipeline.primitive === 'triangles' && !pipeline.indexed && draw.elements >= FINDING_DEFAULTS.largeMeshVertices) {
                addFinding(finding('F14', 'unindexed triangle lists on large meshes', 'PERFORMANCE.md section 7: index the mesh (glDrawElements or glDrawRangeElements with 16-bit indices) so shared vertices are transformed once.'),
                    draw, index);
            }
            if (pipeline.vertexBytes > FINDING_DEFAULTS.fatVertexBytes && draw.elements >= FINDING_DEFAULTS.largeMeshVertices) {
                addFinding(finding('F15', 'fat vertices on large meshes', 'PERFORMANCE.md section 7: compact vertex formats (4-byte colours, 16-bit components, fewer attributes) to cut vertex fetch and staging bandwidth.'),
                    draw, index, `${pipeline.vertexBytes} bytes a vertex`);
            }
            if (draw.geometry && draw.geometry.triangles > 0 && draw.elements >= FINDING_DEFAULTS.largeMeshVertices
                && draw.geometry.missRatio > FINDING_DEFAULTS.vertexCacheMissRatio) {
                addFinding(finding('F16', 'poor index order for the vertex cache', 'PERFORMANCE.md section 7: order indices so each triangle reuses recently used vertices (a vertex-cache-aware reorder); measure with the FIFO cache model.'),
                    draw, index);
            }
            if (targetRow && !targetRow.depthCulling) {
                const reason = targetRow.depthCullingReasons[0] ?? 'not cullable';
                addFinding(finding('F17', 'render target whose depth buffer cannot be culled', 'PERFORMANCE.md section 4: use a tiled Z24S8 depth buffer: the window\'s, a depth renderbuffer up to the fifth, not power-of-two, not 16-bit, not a depth texture.'),
                    draw, index, reason);
            }
        }
        if (samplingState !== undefined) {
            sampling.draws += 1;
            const pairs = new Set<string>();
            const anisotropies = new Set<number>();
            const minifies = new Set<string>();
            let shaderChain = 0;
            let run = 0;
            for (let unitIndex = 0; unitIndex < samplingState.units.length; unitIndex++) {
                const unit = samplingState.units[unitIndex];
                if (unit.enabled) {
                    sampling.units.enabled += 1;
                    pairs.add(unit.minify + ',' + unit.anisotropy);
                    anisotropies.add(unit.anisotropy);
                    minifies.add(unit.minify);
                    if (unit.anisotropy > 1)
                        sampling.units.anisotropic += 1;
                    if (!unit.mipmaps)
                        sampling.units.noMipmaps += 1;
                    if (!unit.swizzled)
                        sampling.units.linear += 1;
                    if (unit.compressed)
                        sampling.units.compressed += 1;
                    if (unit.shaderMode !== 'none')
                        sampling.units.textureShader += 1;
                    if (unit.clipPlane)
                        sampling.units.clipPlane += 1;
                }
                if (samplingState.runsWithoutTexture.includes(unitIndex))
                    sampling.units.runsWithoutTexture += 1;
                if (unit.shaderMode === 'dependent read' || unit.shaderMode === 'dot product') {
                    run += 1;
                    shaderChain = Math.max(shaderChain, run);
                } else {
                    run = 0;
                }
            }
            for (const pair of pairs) {
                const [minify, rawAnisotropy] = pair.split(',');
                const anisotropy = Number(rawAnisotropy);
                const key = pair;
                const entry = filterStats.get(key) ?? { minify, anisotropy, draws: 0, pixels: 0, gpuMilliseconds: 0 };
                entry.draws += 1;
                entry.pixels += pixels;
                entry.gpuMilliseconds += gpuMs;
                filterStats.set(key, entry);
            }
            for (const anisotropy of anisotropies) {
                const entry = anisotropyStats.get(anisotropy) ?? { anisotropy, draws: 0, pixels: 0, gpuMilliseconds: 0 };
                entry.draws += 1;
                entry.pixels += pixels;
                entry.gpuMilliseconds += gpuMs;
                anisotropyStats.set(anisotropy, entry);
            }
            for (const minify of minifies) {
                const entry = minifyStats.get(minify) ?? { minify, draws: 0, pixels: 0, gpuMilliseconds: 0 };
                entry.draws += 1;
                entry.pixels += pixels;
                entry.gpuMilliseconds += gpuMs;
                minifyStats.set(minify, entry);
            }
            const enabled = samplingState.units.filter((unit) => unit.enabled);
            if (enabled.some((unit) => unit.anisotropy > 1)) {
                addFinding(finding('F4', 'anisotropic filtering on', 'PERFORMANCE.md section 7: leave anisotropic filtering off unless the surface needs it.'),
                    draw, index);
            }
            if (enabled.some((unit) => !unit.mipmaps && unit.sizeClass >= FINDING_DEFAULTS.largeTextureSizeClass)) {
                addFinding(finding('F5', 'large texture without mipmaps', 'PERFORMANCE.md section 7: mipmap anything minified; use power-of-two swizzled textures.'),
                    draw, index);
            }
            if (enabled.some((unit) => !unit.swizzled && !unit.compressed && unit.sizeClass >= FINDING_DEFAULTS.linearTextureSizeClass)) {
                addFinding(finding('F6', 'linear (non-power-of-two) texture', 'PERFORMANCE.md section 7: power-of-two swizzled textures sample fastest.'),
                    draw, index);
            }
            if (pipeline !== undefined && pipeline.textureShader && setup !== undefined && setup.stages !== null) {
                const reads = new Set([...setup.readsTextureUnits, ...setup.shaderReadTextureUnits]);
                const unread = samplingState.units.map((unit, unitIndex) => unit.shaderMode !== 'none' && !reads.has(unitIndex) ? unitIndex : -1).filter((value) => value >= 0);
                if (unread.length > 0) {
                    const f7 = finding('F7', 'texture shader stage with no effect', 'PERFORMANCE.md section 4: disable texture shader stages whose result nothing reads.');
                    addFinding(f7, draw, index);
                    if (shaderChain > 1)
                        f7.details['longest dependent-read chain'] = Math.max(f7.details['longest dependent-read chain'] ?? 0, shaderChain);
                }
            }
            const clipStages = samplingState.units.filter((unit) => unit.clipPlane).length;
            if (clipStages > 0) {
                addFinding(finding('F8', 'clip planes taking texture stages', 'PERFORMANCE.md section 4: clip planes occupy texture stages and their coordinate generation.'),
                    draw, index, `${clipStages} stage(s)`);
            }
        }
    }
    for (const [key, program] of programs) {
        if (program.slots !== null && (program.vertices / Math.max(frameCount, 1)) * program.slots >= FINDING_DEFAULTS.heavyProgramLoad) {
            for (const index of programIndices.get(key) ?? []) {
                addFinding(finding('F9', 'heavy vertex load', 'PERFORMANCE.md section 4: shorten vertex programs or reduce vertices; rank programs by slots times vertices.'),
                    draws[index], index);
            }
        }
    }
    if (totalClears > 0) {
        const builder = finding('F12', 'depth-only clear after stencil was written',
            'PERFORMANCE.md section 4: clear depth and stencil together (or while no draw has written stencil); a depth-only clear leaves the buffer uncompressed.');
        builder.events = totalClears;
        builder.sites.set('glClear (depth only)', { site: 'glClear (depth only)', draws: totalClears, pixels: 0, gpuMilliseconds: 0 });
        builder.details.clears = totalClears;
        builder.details['frames with clears'] = clearPoints.filter((point) => point[1] > 0).length;
    }
    if (unmeasured !== undefined) {
        const total = unmeasured.query + unmeasured.slots + unmeasured.collecting;
        if (total > 0) {
            const builder: FindingBuilder = { id: 'F11', what: 'unmeasured draws in the captured frame',
                advice: "docs/profiler.md, GPU frame: shorten the captured frame, raise --frame-draws, or end the title's pixel query before the captured frame.",
                indices: new Set(), sites: new Map(), details: {} };
            for (let index = 0; index < total; index++)
                builder.indices.add(-1 - index);
            builder.sites.set('frame capture', { site: 'frame capture', draws: total, pixels: 0, gpuMilliseconds: 0 });
            for (const [cause, count] of Object.entries(unmeasured)) {
                if (count > 0)
                    builder.details[cause] = count;
            }
            findings.set('F11', builder);
        }
    }
    // As in `xodk profile report`: a measured draw with a heavy vertex load that covers a small part of its target spends
    // its GPU time on vertices, so the per-pixel findings list its call site without counting its time. A finding's
    // call sites come costliest first.
    const vertexBound = new Set<number>();
    for (const [index, entry] of findings.get('F9')?.measured ?? []) {
        const target = entry.target !== undefined ? targets.get(entry.target) : undefined;
        const targetPixels = target ? target.width * target.height : 0;
        if (targetPixels > 0 && entry.pixels <= targetPixels * VERTEX_BOUND_PIXEL_SHARE)
            vertexBound.add(index);
    }
    const finishedFindings: Nv2aFinding[] = [];
    for (const id of [...findings.keys()].sort((a, b) => Number(a.slice(1)) - Number(b.slice(1)))) {
        const builder = findings.get(id)!;
        if (builder.indices.size === 0 && (builder.events ?? 0) === 0)
            continue;
        for (const site of builder.sites.values())
            site.costMilliseconds = 0;
        for (const [index, entry] of builder.measured ?? []) {
            if (!(PIXEL_FINDINGS.has(id) && vertexBound.has(index)))
                builder.sites.get(entry.site)!.costMilliseconds! += entry.gpuMilliseconds;
        }
        const sites = [...builder.sites.values()].sort((a, b) => (b.costMilliseconds ?? 0) - (a.costMilliseconds ?? 0)
            || b.gpuMilliseconds - a.gpuMilliseconds || b.pixels - a.pixels || b.draws - a.draws || a.site.localeCompare(b.site));
        const finding: Nv2aFinding = {
            id, what: builder.what, where: sites[0]?.site ?? '', draws: builder.indices.size > 0 ? builder.indices.size : builder.events ?? 0,
            pixels: sites.reduce((sum, site) => sum + site.pixels, 0),
            gpuMilliseconds: sites.reduce((sum, site) => sum + site.gpuMilliseconds, 0),
            sites: sites.slice(0, 8), advice: builder.advice, details: builder.details,
        };
        const firstDraw = [...builder.indices].filter((value) => value >= 0).sort((a, b) => a - b)[0];
        if (firstDraw !== undefined) {
            finding.draw = firstDraw;
            for (const drawIndex of builder.indices) {
                if (drawIndex >= 0) {
                    const draw = draws[drawIndex];
                    draw.findings = draw.findings ?? [];
                    if (!draw.findings.includes(id))
                        draw.findings.push(id);
                }
            }
        }
        finishedFindings.push(finding);
    }
    const setupRows = [...setups.values()].map((setup) => {
        const sites = setupSites.get(setup.setup);
        if (sites && sites.size > 0) {
            setup.where = [...sites.entries()].sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0]))[0][0];
        }
        return setup;
    }).sort((a, b) => b.draws - a.draws || b.gpuMilliseconds - a.gpuMilliseconds || a.setup - b.setup);
    const programRows = [...programs.values()].map((program) => {
        const key = [...programs.keys()].find((candidate) => programs.get(candidate) === program)!;
        program.vertexLoad = program.slots !== null ? program.slots * program.vertices : null;
        program.vertexLoadPerFrame = program.vertexLoad !== null ? program.vertexLoad / Math.max(frameCount, 1) : null;
        const sites = programSites.get(key);
        if (sites && sites.size > 0) {
            program.where = [...sites.entries()].sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0]))[0][0];
        }
        return program;
    }).sort((a, b) => (b.vertexLoad ?? 0) - (a.vertexLoad ?? 0) || b.draws - a.draws);
    drawPipeline.byStageCount = [...stageCounts.values()].sort((a, b) => a.stages - b.stages);
    sampling.byFilter = [...filterStats.values()].sort((a, b) => b.draws - a.draws);
    sampling.byAnisotropy = [...anisotropyStats.values()].sort((a, b) => a.anisotropy - b.anisotropy);
    sampling.byMinify = [...minifyStats.values()].sort((a, b) => a.minify.localeCompare(b.minify));
    return { combinerSetups: setupRows, programs: programRows, drawPipeline, sampling, targets: targetRows, findings: finishedFindings };
}

// The GPU lane from the sampler's get/put fields: each sample's busy flag and the backlog between get
// and put, unwrapped with the push buffer ring's size.
function summarizeGpuLane(capture: Capture, at: (time: number) => number): GpuLane | null {
    const cpu = capture.cpuSamples;
    const fields = cpu?.gpu;
    const region = capture.pushBuffer;
    if (!cpu || !fields || fields.length !== cpu.samples.length || !region || !region.size)
        return null;
    const size = region.size, base = region.base;
    const points: GpuLanePoint[] = [];
    let lastGet: number | undefined, lastPut: number | undefined, getUnwrapped = 0, putUnwrapped = 0;
    for (let index = 0; index < cpu.samples.length; index++) {
        const field = fields[index];
        if (!field)
            continue;
        const rawGet = field[0] & 0x03FFFFFF, rawPut = field[1] & 0x03FFFFFF;
        const getOffset = ((rawGet - base) % size + size) % size;
        const putOffset = ((rawPut - base) % size + size) % size;
        if (lastGet === undefined || lastPut === undefined) {
            getUnwrapped = getOffset;
            putUnwrapped = putOffset;
        } else {
            getUnwrapped += (getOffset - lastGet + size) % size;
            putUnwrapped += (putOffset - lastPut + size) % size;
        }
        lastGet = getOffset;
        lastPut = putOffset;
        points.push({ time: at(cpu.samples[index][0] as number), busy: field[2] !== 0, backlog: Math.max(0, putUnwrapped - getUnwrapped) });
    }
    if (points.length === 0)
        return null;
    return { hz: cpu.hz || 1000, resolutionMilliseconds: 1000 / (cpu.hz || 1000), points };
}

// How far (ms) the title's events are from the debugger's CPU samples and thread switches, which share the events'
// clock: 0 when they overlap, null without samples or switches. A title that could not start recording keeps its last
// recording in the ring, so a capture that read it holds events from another time than its samples.
export function eventsApartMs(capture: Capture): number | null {
    const cyclesPerMillisecond = (capture.cyclesPerSecond || 0) / 1000;
    let eventFirst = Infinity, eventLast = -Infinity, otherFirst = Infinity, otherLast = -Infinity;
    for (const event of capture.events) {
        const time = event[1] as number;
        eventFirst = Math.min(eventFirst, time);
        eventLast = Math.max(eventLast, time);
    }
    const others = [...(capture.cpuSamples?.samples ?? []), ...(capture.switches ?? [])];
    for (const record of others) {
        const time = record[0] as number;
        otherFirst = Math.min(otherFirst, time);
        otherLast = Math.max(otherLast, time);
    }
    if (eventFirst === Infinity || otherFirst === Infinity || cyclesPerMillisecond <= 0)
        return null;
    return Math.max(otherFirst - eventLast, eventFirst - otherLast, 0) / cyclesPerMillisecond;
}

export function buildModel(capture: Capture): ProfileModel {
    const cyclesPerMillisecond = capture.cyclesPerSecond / 1000;
    const first = capture.events.length > 0 ? capture.events[0][1] as number : 0;
    const at = (time: number) => (time - first) / cyclesPerMillisecond;
    const frames: Frame[] = [];
    const framesByNumber = new Map<number, Frame>();
    const threadOrder: number[] = [];
    const spansByThread = new Map<number, Span[]>();
    const stacks = new Map<number, Open[]>();
    const waitStacks = new Map<number, Open[]>();
    const spanTotals = new Map<string, Totals>();
    const waitTotals = new Map<string, Totals>();
    const counters = new Map<string, Counter>();
    const marks: MarkPoint[] = [];
    const draws: Draw[] = [];
    const lastDraw = new Map<number, Draw>();
    const drawsBySequence = new Map<number, Draw>();
    const combinerSetups = new Map<number, Nv2aCombinerSetup>();
    const programs = new Map<number, Nv2aProgram>();
    const samplingByThread = new Map<number, SamplingState>();
    const targets = new Map<number, Nv2aTarget>();
    const targetByThread = new Map<number, number>();
    let screenPixels = 0;
    // Each owner's last inventory (a newer one replaces it), and the list the next resource joins.
    const snapshots = new Map<string, { at: number; resources: Resource[] }>();
    let lastResources: Resource[] | undefined;
    const fileStacks = new Map<number, { path: string; start: number; operation: string; stack: number }[]>();
    const codeFrames: CodeFrame[] = (capture.codeFrames ?? []).map(([functionIndex, locationIndex, kind]) =>
        ({ function: capture.names[functionIndex] ?? '?', location: capture.names[locationIndex] ?? '', kind }));
    const framesOf = (stack: number[] | undefined) => (stack ?? []).map((index) => codeFrames[index]).filter((frame) => frame !== undefined);
    const fileCalls: FileCall[] = [];
    const blockStacks = new Map<number, { kind: number; object: number; start: number; stack: number }[]>();
    const vblanks: number[] = [];
    const frameThreads = new Map<number, number>();
    let lastFrameTime: number | undefined;
    let refreshMilliHz = 0;
    let titleBudgetMicroseconds = 0;
    let currentFrameNumber = 1;
    let lastFrameValue = 0;
    let unmeasuredCounts: CapturedFrame['unmeasured'];
    let unmeasuredFrame: number | undefined;
    for (const event of capture.events) {
        const [sequence, time, thread, type, nameIndex, , extra] = event as number[];
        const value = typeof event[5] === 'number' ? event[5] : 0;
        const name = capture.names[nameIndex] ?? '';
        if (!spansByThread.has(thread)) {
            spansByThread.set(thread, []);
            threadOrder.push(thread);
        }
        switch (type) {
        case EVENT.START:
            refreshMilliHz = extra;
            break;
        case EVENT.FRAME_BUDGET:
            titleBudgetMicroseconds = value;
            break;
        case EVENT.FRAME: {
            frameThreads.set(thread, (frameThreads.get(thread) ?? 0) + 1);
            if (lastFrameTime !== undefined) {
                const frame: Frame = { frame: value, start: at(lastFrameTime), end: at(time), passes: [] };
                frames.push(frame);
                framesByNumber.set(value & 0xFFFF, frame);
            }
            lastFrameTime = time;
            lastFrameValue = value;
            currentFrameNumber = value + 1;
            break;
        }
        case EVENT.BEGIN:
        case EVENT.WAIT_BEGIN: {
            const table = type === EVENT.BEGIN ? stacks : waitStacks;
            const stack = table.get(thread) ?? [];
            stack.push({ name, start: time, children: 0, wait: type === EVENT.WAIT_BEGIN });
            table.set(thread, stack);
            break;
        }
        case EVENT.END:
        case EVENT.WAIT_END: {
            const stack = (type === EVENT.END ? stacks : waitStacks).get(thread);
            const opened = stack?.pop();
            if (!opened) {
                break;
            }
            const total = time - opened.start;
            const spanValue = type === EVENT.END ? value : 0;
            addTotals(type === EVENT.END ? spanTotals : waitTotals, opened.name, total / cyclesPerMillisecond,
                (total - opened.children) / cyclesPerMillisecond, spanValue);
            if (stack && stack.length > 0) {
                stack[stack.length - 1].children += total;
            }
            // Waits are drawn below the spans open around them.
            const depth = (stacks.get(thread)?.length ?? 0) + (type === EVENT.WAIT_END ? (stack?.length ?? 0) : 0);
            spansByThread.get(thread)!.push({ name: opened.name, start: at(opened.start), end: at(time), depth, wait: opened.wait,
                ...(spanValue !== 0 ? { value: spanValue } : {}) });
            break;
        }
        case EVENT.GPU_FRAME: {
            const frame = framesByNumber.get(extra);
            if (frame) {
                frame.gpu = value / 1e6;
            }
            break;
        }
        case EVENT.GPU_PASS: {
            framesByNumber.get(extra)?.passes.push({ name, milliseconds: value / 1e6 });
            break;
        }
        case EVENT.COUNT: {
            if (name in UNMEASURED_COUNTERS) {
                unmeasuredCounts = unmeasuredCounts ?? { query: 0, slots: 0, collecting: 0 };
                unmeasuredCounts[UNMEASURED_COUNTERS[name]] = value;
                unmeasuredFrame = lastFrameValue || Math.max(0, currentFrameNumber - 1);
                break;
            }
            const counter = counters.get(name) ?? { name, points: [], lowest: value, highest: value };
            counter.points.push([at(time), value]);
            counter.lowest = Math.min(counter.lowest, value);
            counter.highest = Math.max(counter.highest, value);
            counters.set(name, counter);
            if (name === 'screen pixels')
                screenPixels = value;
            break;
        }
        case EVENT.MARK:
            marks.push({ name, time: at(time), value, thread });
            break;
        case EVENT.VBLANK:
            vblanks.push(at(time));
            break;
        case EVENT.FRAME_COUNTERS: {
            const fields = event[5];
            if (Array.isArray(fields)) {
                const frame = framesByNumber.get(extra);
                if (frame)
                    frame.counters = [fields[0], fields[1]];
            }
            break;
        }
        case EVENT.SCOPE_COUNTERS: {
            const fields = event[5];
            if (Array.isArray(fields)) {
                const totals = spanTotals.get(name);
                if (totals) {
                    totals.counters[0] += fields[0];
                    totals.counters[1] += fields[1];
                }
            }
            break;
        }
        case EVENT.DRAW: {
            const open = stacks.get(thread) ?? [];
            const cycles = value % 0x100000000;
            const draw: Draw = { time: at(time), thread, span: open.length > 0 ? open[open.length - 1].name : '', site: name || "(the SDK's own)",
                milliseconds: cycles / cyclesPerMillisecond,
                elements: Math.floor(value / 0x100000000), parts: new Array(DRAW_PARTS.length).fill(0), groups: 0, stagedBytes: 0,
                frame: currentFrameNumber };
            if (samplingByThread.has(thread))
                draw.sampling = samplingByThread.get(thread);
            if (targetByThread.has(thread))
                draw.target = targetByThread.get(thread);
            draws.push(draw);
            lastDraw.set(thread, draw);
            drawsBySequence.set(sequence, draw);
            break;
        }
        case EVENT.BLOCK_BEGIN: {
            // nameIndex holds the blocked object's address, value the stack's index in callStacks plus 1.
            const stack = blockStacks.get(thread) ?? [];
            stack.push({ kind: extra, object: nameIndex, start: time, stack: value });
            blockStacks.set(thread, stack);
            break;
        }
        case EVENT.BLOCK_END: {
            const stack = blockStacks.get(thread);
            const opened = stack?.pop();
            if (!stack || !opened)
                break;
            const depth = (stacks.get(thread)?.length ?? 0) + (waitStacks.get(thread)?.length ?? 0) + stack.length;
            const frames = opened.stack > 0 ? framesOf(capture.callStacks?.[opened.stack - 1]) : [];
            spansByThread.get(thread)!.push({ name: BLOCK_KINDS[opened.kind] ?? 'other', start: at(opened.start), end: at(time), depth,
                wait: false, block: true, stack: stackLabels(frames), site: frames.length > 0 ? siteOf(frames) : undefined, object: opened.object });
            break;
        }
        case EVENT.FILE_BEGIN: {
            const stack = fileStacks.get(thread) ?? [];
            stack.push({ path: name, start: time, operation: FILE_OPERATIONS[extra] ?? '?', stack: value });
            fileStacks.set(thread, stack);
            break;
        }
        case EVENT.FILE_END: {
            const opened = fileStacks.get(thread)?.pop();
            if (!opened) {
                break;
            }
            const call: FileCall = { path: opened.path, operation: opened.operation, milliseconds: (time - opened.start) / cyclesPerMillisecond,
                bytes: value, at: at(opened.start) };
            const callStack = opened.stack > 0 ? capture.callStacks?.[opened.stack - 1] : undefined;
            if (callStack) {
                call.from = siteOf(framesOf(callStack));
                call.stack = stackLabels(framesOf(callStack));
            }
            fileCalls.push(call);
            // Drawn below the thread's open spans and waits.
            const depth = (stacks.get(thread)?.length ?? 0) + (waitStacks.get(thread)?.length ?? 0);
            spansByThread.get(thread)?.push({ name: opened.operation + ' ' + opened.path, start: at(opened.start), end: at(time), depth, wait: false,
                file: true, stack: call.stack, site: call.from });
            break;
        }
        case EVENT.SNAPSHOT: {
            const snapshot = { at: at(time), resources: [] as Resource[] };
            snapshots.set(name, snapshot);
            lastResources = snapshot.resources;
            break;
        }
        case EVENT.RESOURCE:
            lastResources?.push({ kind: name, name: Math.floor(value / 0x100000000), bytes: value % 0x100000000, levels: extra,
                width: 0, height: 0, depth: 0, format: '', faces: 0 });
            break;
        case EVENT.RESOURCE_SHAPE: {
            const resource = lastResources?.[lastResources.length - 1];
            const shape = event[5];
            if (resource && Array.isArray(shape)) {
                [resource.width, resource.height, resource.depth] = shape;
                resource.format = formatName(shape[3]);
                resource.faces = extra;
                if (name) {
                    resource.madeAt = name;
                }
            }
            break;
        }
        case EVENT.DRAW_PICTURE: {
            const fields = event[5];
            const draw = Array.isArray(fields) ? drawsBySequence.get(fields[0]) : undefined;
            if (draw && Array.isArray(fields)) {
                draw.picture = fields[1];
                draw.upsideDown = fields[2] === 1;
            }
            break;
        }
        case EVENT.DRAW_GPU: {
            const fields = event[5];
            const draw = Array.isArray(fields) ? drawsBySequence.get(fields[0]) : undefined;
            if (draw && Array.isArray(fields)) {
                draw.gpuMilliseconds = fields[1] / 1e6;
                draw.pixels = fields[2];
            }
            break;
        }
        case EVENT.PIPELINE_COMBINERS:
            combinerSetups.set(nameIndex, decodeCombinerSetup(nameIndex, extra, event[5] as number | number[]));
            break;
        case EVENT.PIPELINE_PROGRAM:
            programs.set(nameIndex, decodeProgram(nameIndex, extra, event[5] as number));
            break;
        case EVENT.DRAW_PIPELINE: {
            const draw = lastDraw.get(thread);
            if (draw) {
                draw.pipeline = decodeDrawPipeline(nameIndex, event[5] as number | number[], extra);
            }
            break;
        }
        case EVENT.DRAW_SAMPLING: {
            const state = decodeSampling(event[5] as number | number[], extra);
            samplingByThread.set(thread, state);
            const draw = lastDraw.get(thread);
            if (draw)
                draw.sampling = state;
            break;
        }
        case EVENT.TARGET: {
            const target = decodeTarget(nameIndex, event[5] as number | number[]);
            targets.set(nameIndex, target);
            targetByThread.set(thread, nameIndex);
            break;
        }
        case EVENT.DRAW_GEOMETRY: {
            const draw = lastDraw.get(thread);
            if (draw)
                draw.geometry = decodeGeometry(event[5] as number | number[], extra);
            break;
        }
        case EVENT.DRAW_POSITION: {
            const draw = lastDraw.get(thread);
            if (draw)
                draw.pushBufferPosition = value;
            break;
        }
        case EVENT.FRAME_POSITION:
            break;
        case EVENT.DRAW_PARTS: {
            const draw = lastDraw.get(thread);
            const fields = event[5];
            if (draw && Array.isArray(fields)) {
                const [state, program, stages, combiners] = fields;
                const other = Math.max(0, state - program - stages - combiners);
                const timed = [other, program, stages, combiners, extra * 16].map((cycles) => cycles / cyclesPerMillisecond);
                draw.parts.splice(0, timed.length, ...timed);
            }
            break;
        }
        case EVENT.DRAW_SETUP: {
            const draw = lastDraw.get(thread);
            const fields = event[5];
            if (draw && Array.isArray(fields)) {
                draw.parts.splice(5, 4, ...fields.map((cycles: number) => cycles / cyclesPerMillisecond));
            }
            break;
        }
        case EVENT.DRAW_STATE: {
            const draw = lastDraw.get(thread);
            if (draw) {
                draw.groups = value;
                draw.stagedBytes = extra * 64;
            }
            break;
        }
        default:
            break;
        }
    }
    // The thread that ends the frames is the main one; the others are numbered in the order they first appear, unless
    // NameThread named them.
    const mainThread = [...frameThreads.entries()].sort((a, b) => b[1] - a[1])[0]?.[0];
    const recorded = new Map<number, string>();
    for (const entry of capture.threads ?? []) {
        if (Array.isArray(entry) && entry.length >= 2)
            recorded.set(entry[0], String(entry[1]));
    }
    const nameCounts = new Map<string, number>();
    for (const name of recorded.values())
        nameCounts.set(name, (nameCounts.get(name) ?? 0) + 1);
    const threadNames: Record<number, string> = {};
    for (const [thread, name] of recorded)
        threadNames[thread] = (nameCounts.get(name) ?? 0) > 1 ? `${name} (${thread.toString(16).padStart(8, '0')})` : name;
    let workerNumber = 0;
    const tracks: Track[] = threadOrder
        .filter((thread) => thread === mainThread || spansByThread.get(thread)!.length > 0)
        .map((thread) => {
            const spans = spansByThread.get(thread)!.sort((a, b) => a.start - b.start);
            const label = threadNames[thread] ?? (thread === mainThread ? 'main thread' : `thread ${++workerNumber}`);
            return { thread, label, spans, depths: spans.reduce((deepest, span) => Math.max(deepest, span.depth + 1), 1) };
        });
    tracks.sort((a, b) => (a.thread === mainThread ? -1 : b.thread === mainThread ? 1 : 0));
    // The thread switch records: each new thread runs from its switch until the next, so the records give exact run
    // lanes and split each span into the time its thread ran and the stretches another took over.
    const captureEndMs = capture.events.length > 0 ? at(capture.events[capture.events.length - 1][1] as number) : 0;
    const trackLabels = new Map<number, string>(tracks.map((track) => [track.thread, track.label] as [number, string]));
    const idleEntry = capture.threads && capture.threads.length > 0 && capture.threads[0].length >= 6 ? capture.threads[0][0] : undefined;
    const nameOfThread = (thread: number): string => {
        const placeholder = `thread ${thread.toString(16).padStart(8, '0')}`;
        const recordedName = threadNames[thread];
        if (thread === idleEntry && (!recordedName || recordedName === placeholder))
            return 'idle';
        return trackLabels.get(thread) ?? recordedName ?? placeholder;
    };
    const switchRecords = (capture.switches ?? []).filter((entry) => Array.isArray(entry) && entry.length >= 3);
    const runMap = new Map<number, RunInterval[]>();
    const addRun = (thread: number, start: number, end: number): void => {
        const first = Math.max(0, start);
        const last = Math.min(captureEndMs, end);
        if (last > first) {
            const list = runMap.get(thread) ?? [];
            list.push({ start: first, end: last });
            runMap.set(thread, list);
        }
    };
    let previousSwitch: { time: number; thread: number } | undefined;
    const laneOrder: number[] = [];
    for (const record of switchRecords) {
        const time = at(record[0]);
        if (previousSwitch && time > previousSwitch.time)
            addRun(previousSwitch.thread, previousSwitch.time, time);
        previousSwitch = { time, thread: record[2] };
        if (!laneOrder.includes(record[2]))
            laneOrder.push(record[2]);
    }
    if (previousSwitch)
        addRun(previousSwitch.thread, previousSwitch.time, captureEndMs);
    const runs: ThreadRunLane[] = laneOrder.filter((thread) => runMap.has(thread)).map((thread) => ({
        thread, name: nameOfThread(thread), intervals: runMap.get(thread)!,
    }));
    const overlapsOf = (intervals: RunInterval[], start: number, end: number): RunInterval[] => {
        let low = 0;
        let high = intervals.length;
        while (low < high) {
            const middle = (low + high) >> 1;
            if (intervals[middle].end <= start)
                low = middle + 1;
            else
                high = middle;
        }
        const found: RunInterval[] = [];
        for (let index = low; index < intervals.length && intervals[index].start < end; index++) {
            const from = Math.max(start, intervals[index].start);
            const to = Math.min(end, intervals[index].end);
            if (to > from)
                found.push({ start: from, end: to });
        }
        return found;
    };
    if (runs.length > 0) {
        for (const track of tracks) {
            for (const span of track.spans) {
                if (span.wait || span.file || span.block)
                    continue;
                const own = overlapsOf(runMap.get(track.thread) ?? [], span.start, span.end);
                const running = own.reduce((sum, piece) => sum + piece.end - piece.start, 0);
                span.running = running;
                span.preempted = Math.max(0, span.end - span.start - running);
                const pauses: { start: number; end: number; name: string }[] = [];
                const byThread = new Map<number, number>();
                for (const [other, intervals] of runMap) {
                    if (other === track.thread)
                        continue;
                    if (other === idleEntry) {
                        span.idle = overlapsOf(intervals, span.start, span.end).reduce((sum, piece) => sum + piece.end - piece.start, 0);
                        continue;
                    }
                    for (const piece of overlapsOf(intervals, span.start, span.end)) {
                        pauses.push({ start: piece.start, end: piece.end, name: nameOfThread(other) });
                        byThread.set(other, (byThread.get(other) ?? 0) + piece.end - piece.start);
                    }
                }
                pauses.sort((a, b) => a.start - b.start);
                if (pauses.length > 0) {
                    span.pauses = pauses;
                    span.preemptions = [...byThread.entries()].map(([thread, milliseconds]) => ({ name: nameOfThread(thread), milliseconds }))
                        .sort((a, b) => b.milliseconds - a.milliseconds);
                }
            }
        }
    }
    const sampledRuns: ThreadRunLane[] = [];
    if (switchRecords.length === 0 && capture.cpuSamples?.mode === 'all' && (capture.cpuSamples.samples?.length ?? 0) > 1) {
        const points = capture.cpuSamples!.samples.slice().sort((a, b) => a[0] - b[0]);
        const sampleRuns = new Map<number, RunInterval[]>();
        const sampledOrder: number[] = [];
        const addSampled = (thread: number, start: number, end: number): void => {
            const first = Math.max(0, start);
            const last = Math.min(captureEndMs, end);
            if (last <= first)
                return;
            const list = sampleRuns.get(thread) ?? [];
            const previous = list[list.length - 1];
            if (previous && Math.abs(previous.end - first) < 1e-9)
                previous.end = last;
            else
                list.push({ start: first, end: last });
            sampleRuns.set(thread, list);
            if (!sampledOrder.includes(thread))
                sampledOrder.push(thread);
        };
        for (let index = 0; index < points.length; index++) {
            const time = at(points[index][0]);
            const next = index + 1 < points.length ? at(points[index + 1][0]) : captureEndMs;
            addSampled(points[index][1], time, next);
        }
        for (const thread of sampledOrder)
            sampledRuns.push({ thread, name: nameOfThread(thread), intervals: sampleRuns.get(thread)!, sampled: true });
    }
    const measuredDraws = draws.filter((draw) => draw.gpuMilliseconds !== undefined);
    const capturedFrameNumber = unmeasuredCounts ? unmeasuredFrame : measuredDraws[0]?.frame;
    // The measured frame's draws on a typical frame: where a span's draws add up to more than its GPU pass takes on
    // the other frames (the median of the pass over the capture), each is scaled down by the same factor.
    const measuredBySpan = new Map<string, { total: number; frames: Set<number | undefined> }>();
    for (const draw of measuredDraws) {
        const entry = measuredBySpan.get(draw.span) ?? { total: 0, frames: new Set() };
        entry.total += draw.gpuMilliseconds ?? 0;
        entry.frames.add(draw.frame);
        measuredBySpan.set(draw.span, entry);
    }
    for (const [span, entry] of measuredBySpan) {
        const values: number[] = [];
        for (const frame of frames) {
            for (const pass of frame.passes) {
                if (pass.name === span)
                    values.push(pass.milliseconds);
            }
        }
        values.sort((a, b) => a - b);
        const measuredMs = entry.total / Math.max(entry.frames.size, 1);
        if (values.length < 4 || measuredMs <= 0)
            continue;
        const typical = (values[Math.floor((values.length - 1) / 2)] + values[Math.floor(values.length / 2)]) / 2;
        if (typical >= measuredMs * 0.9)
            continue;
        for (const draw of measuredDraws) {
            if (draw.span === span)
                draw.typicalGpuMilliseconds = (draw.gpuMilliseconds ?? 0) * typical / measuredMs;
        }
    }
    // Mark the frames measured draw by draw (as `xodk profile report` does): they stay in the frames row and out of
    // the frame statistics, unless they are most of the capture.
    const measuredNumbers = new Set<number>();
    for (const draw of measuredDraws) {
        if (draw.frame !== undefined)
            measuredNumbers.add(draw.frame);
    }
    if (unmeasuredCounts && unmeasuredFrame !== undefined)
        measuredNumbers.add(unmeasuredFrame);
    const measuredFrames = frames.filter((frame) => measuredNumbers.has(frame.frame));
    if (measuredFrames.length > 0 && measuredFrames.length * 2 <= frames.length) {
        for (const frame of measuredFrames)
            frame.measured = true;
    }
    if (unmeasuredCounts) {
        // A measured draw's GPU time runs from the report after the draw before to its own report: unmeasured draws
        // between the two are charged to it. Unmeasured draws before the first measured draw are before its first
        // report and are not charged to it.
        let seenMeasured = false;
        let pendingUnmeasured = false;
        for (const draw of draws) {
            if (capturedFrameNumber !== undefined && draw.frame !== capturedFrameNumber)
                continue;
            if (draw.gpuMilliseconds !== undefined) {
                if (pendingUnmeasured)
                    draw.includesUnmeasured = true;
                pendingUnmeasured = false;
                seenMeasured = true;
            } else if (seenMeasured) {
                pendingUnmeasured = true;
            }
        }
    }
    const gpuLane = summarizeGpuLane(capture, at);
    if (gpuLane) {
        const mainTrack = tracks.find((track) => track.thread === mainThread);
        const waitSpans = mainTrack ? mainTrack.spans.filter((span) => span.wait) : [];
        for (const frame of frames) {
            let waited = 0;
            for (const span of waitSpans) {
                const overlap = Math.min(span.end, frame.end) - Math.max(span.start, frame.start);
                if (overlap > 0)
                    waited += overlap;
            }
            frame.cpuWaitMilliseconds = waited;
            let busy = 0, idle = 0;
            for (const point of gpuLane.points) {
                if (point.time < frame.start || point.time > frame.end)
                    continue;
                if (point.busy)
                    busy++;
                else
                    idle++;
            }
            frame.gpuBusyMilliseconds = busy * gpuLane.resolutionMilliseconds;
            frame.gpuIdleMilliseconds = idle * gpuLane.resolutionMilliseconds;
        }
    }
    const nv2a = summarizeNv2a(draws, combinerSetups, programs, unmeasuredCounts, Math.max(frames.length, 1), targets, counters);
    const seconds = captureEndMs / 1000;
    const budget = frameBudget(capture.budgetMs, capture.budgetSource, titleBudgetMicroseconds, refreshMilliHz);
    const budgetMs = budget.milliseconds;
    const log: LogEntry[] = [];
    for (const entry of capture.log ?? []) {
        if (Array.isArray(entry) && entry.length >= 2) {
            const event = capture.events[entry[0]];
            if (Array.isArray(event))
                log.push({ time: at(event[1] as number), text: String(entry[1]) });
        }
    }
    for (const entry of capture.consoleLog ?? []) {
        if (Array.isArray(entry) && entry.length >= 2)
            log.push({ time: at(entry[0]), text: String(entry[1]) });
    }
    log.sort((a, b) => a.time - b.time);
    return {
        title: capture.title ?? '',
        titleFolder: capture.titleFolder ?? '',
        console: capture.console ?? '',
        capturedAt: capture.capturedAt ?? '',
        seconds,
        overwritten: capture.overwritten ?? 0,
        eventsApartMs: eventsApartMs(capture),
        budgetMs,
        budgetSource: budget.source,
        frames,
        tracks,
        runs,
        sampledRuns,
        threadNames,
        counterEvents: capture.cpuSamples?.counters?.events ?? capture.pmc?.events ?? [],
        counters: [...counters.values()],
        marks,
        log,
        vblanks,
        draws,
        drawGroups: DRAW_GROUPS,
        cpu: buildCpu(capture, at, spansByThread, mainThread ?? 0, codeFrames, Math.max(frames.length, 1)),
        fileCalls,
        pictures: picturesOf(capture, draws),
        audio: summarizeAudio(counters, marks),
        memoryMap: summarizeMemoryMap(capture, snapshots, at),
        nv2a,
        gpuLane,
        summary: summarize(frames, spanTotals, waitTotals, draws, screenPixels, counters, snapshots, fileCalls,
            summarizeAllocations(capture, framesOf, Math.max(frames.length, 1)), unmeasuredCounts, capturedFrameNumber),
    };
}

// The outstanding allocations by where they were allocated (xodk.py's profile_allocation_summary).
function summarizeAllocations(capture: Capture, framesOf: (stack: number[] | undefined) => CodeFrame[], frameCount: number): Allocations {
    const allocations = capture.allocations;
    if (!allocations) {
        return { made: 0, perFrame: 0, bytesMade: 0, outstanding: 0, outstandingBytes: 0, untracked: 0, bySite: [] };
    }
    const sites = new Map<string, Allocations['bySite'][number]>();
    for (const [bytes, frame, stack] of allocations.outstanding) {
        const frames = framesOf(capture.callStacks?.[stack]);
        const site = frames.length > 0 ? siteOf(frames) : '?';
        const entry = sites.get(site) ?? { site, count: 0, bytes: 0, firstFrame: frame, lastFrame: frame, stack: stackLabels(frames) };
        entry.count += 1;
        entry.bytes += bytes;
        entry.firstFrame = Math.min(entry.firstFrame, frame);
        entry.lastFrame = Math.max(entry.lastFrame, frame);
        sites.set(site, entry);
    }
    return {
        made: allocations.made,
        perFrame: allocations.made / frameCount,
        bytesMade: allocations.bytesMade,
        outstanding: allocations.outstanding.length,
        outstandingBytes: allocations.outstanding.reduce((sum, entry) => sum + entry[0], 0),
        untracked: allocations.untracked,
        bySite: [...sites.values()].sort((a, b) => b.bytes - a.bytes).slice(0, 30),
    };
}

// The CPU samples with their stacks by name, each placed in the innermost span open on its thread at its time, and
// the functions ranked by self and total samples (the numbers `xodk profile report` gives).
function buildCpu(capture: Capture, at: (time: number) => number, spansByThread: Map<number, Span[]>, mainThread: number,
    codeFrames: CodeFrame[], frameCount: number): Cpu {
    const cpu = capture.cpuSamples;
    if (!cpu || cpu.samples.length === 0) {
        return { hz: 0, dropped: 0, mainThread, stacks: [], lines: [], samples: [], interrupts: [], counterEvents: [], titleLines: [], hottestLines: [],
            self: [], total: [], bySpan: [] };
    }
    const frameStacks = cpu.frameStacks && codeFrames.length > 0
        ? cpu.frameStacks.map((stack) => stack.map((index) => codeFrames[index] ?? { function: '?', location: '', kind: CODE_KIND.OTHER }))
        : undefined;
    const stacks = frameStacks ? frameStacks.map((stack) => stack.map((frame) => frame.function))
        : cpu.stacks.map((stack) => stack.map((index) => capture.names[index] ?? '?'));
    const lines = frameStacks ? frameStacks.map((stack) => stack.map((frame) => frame.location)) : stacks.map((stack) => stack.map(() => ''));
    // Each thread's spans (not waits or file calls) by start, for finding the one a sample fell in.
    const spansOf = new Map<number, Span[]>();
    for (const [thread, spans] of spansByThread) {
        spansOf.set(thread, spans.filter((span) => !span.wait && !span.file).sort((a, b) => a.start - b.start));
    }
    const spanAt = (thread: number, time: number): string => {
        const spans = spansOf.get(thread) ?? [];
        let low = 0;
        let high = spans.length;
        while (low < high) {
            const middle = (low + high) >> 1;
            if (spans[middle].start <= time) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        // The latest started span that has not ended is the innermost (spans nest).
        for (let index = low - 1; index >= 0 && index >= low - 400; index--) {
            if (spans[index].end >= time) {
                return spans[index].name;
            }
        }
        return '(no span)';
    };
    const samples: CpuSample[] = cpu.samples.map(([time, thread, stack], index) => {
        const milliseconds = at(time);
        const level = cpu.levels?.[index];
        const counters = cpu.counters?.deltas?.[index];
        return { time: milliseconds, thread, stack, span: spanAt(thread, milliseconds),
            ...(level !== undefined ? { level } : {}), ...(counters ? { counters: [counters[0], counters[1]] as [number, number] } : {}) };
    });
    const interrupts: InterruptSample[] = [];
    cpu.samples.forEach(([time], index) => {
        const level = cpu.levels?.[index];
        if (level === 1 || level === 3 || level === 4) {
            const stack = stacks[samples[index].stack] ?? [];
            interrupts.push({ time: samples[index].time, level, name: SAMPLE_LEVELS[level], leaf: stack[0] ?? '?' });
        }
    });
    const selfCounts = new Map<string, number>();
    const totalCounts = new Map<string, number>();
    const spanCounts = new Map<string, Map<string, number>>();
    const selfCounters = new Map<string, [number, number]>();
    const totalCounters = new Map<string, [number, number]>();
    const counterData = cpu.counters && cpu.counters.deltas.length === samples.length ? cpu.counters : undefined;
    const addCounter = (table: Map<string, [number, number]>, name: string, delta: number[]) => {
        const entry = table.get(name) ?? [0, 0] as [number, number];
        entry[0] += delta[0];
        entry[1] += delta[1];
        table.set(name, entry);
    };
    for (let index = 0; index < samples.length; index++) {
        const sample = samples[index];
        const stack = stacks[sample.stack] ?? [];
        const leaf = stack[0] ?? '?';
        selfCounts.set(leaf, (selfCounts.get(leaf) ?? 0) + 1);
        if (counterData)
            addCounter(selfCounters, leaf, counterData.deltas[index]);
        for (const name of new Set(stack)) {
            totalCounts.set(name, (totalCounts.get(name) ?? 0) + 1);
            if (counterData)
                addCounter(totalCounters, name, counterData.deltas[index]);
        }
        const inSpan = spanCounts.get(sample.span) ?? new Map<string, number>();
        inSpan.set(leaf, (inSpan.get(leaf) ?? 0) + 1);
        spanCounts.set(sample.span, inSpan);
    }
    const counterEvents = counterData ? [...counterData.events] : [];
    const ranked = (counts: Map<string, number>, counterTable: Map<string, [number, number]>) => [...counts.entries()].sort((a, b) => b[1] - a[1]).slice(0, 30)
        .map(([name, number]) => ({ function: name, samples: number, share: number / samples.length,
            ...(counterData ? { counters: counterTable.get(name) ?? [0, 0] as [number, number] } : {}) }));
    // Each thread's lines: the innermost one in the title's own code (with what it calls) and the innermost anywhere.
    const titleCounts = new Map<string, number>();
    const hottestCounts = new Map<string, number>();
    const threadSamples = new Map<number, number>();
    if (frameStacks) {
        for (const sample of samples) {
            const frames = frameStacks[sample.stack] ?? [];
            threadSamples.set(sample.thread, (threadSamples.get(sample.thread) ?? 0) + 1);
            const own = frames.find((frame) => frame.kind === CODE_KIND.OWN);
            if (own) {
                const key = sample.thread + '\n' + labelOf(own);
                titleCounts.set(key, (titleCounts.get(key) ?? 0) + 1);
            }
            if (frames.length > 0) {
                const key = sample.thread + '\n' + labelOf(frames[0]);
                hottestCounts.set(key, (hottestCounts.get(key) ?? 0) + 1);
            }
        }
    }
    const perSample = 1000 / (cpu.hz || 1000);
    const lineList = (counts: Map<string, number>) => [...counts.entries()].sort((a, b) => b[1] - a[1]).slice(0, 20).map(([key, number]) => {
        const [thread, line] = key.split('\n');
        return { line, thread: Number(thread), samples: number, share: number / (threadSamples.get(Number(thread)) ?? 1),
            milliseconds: number * perSample / frameCount };
    });
    return {
        hz: cpu.hz,
        dropped: cpu.dropped,
        mainThread,
        stacks,
        lines,
        ...(frameStacks ? { frameKinds: frameStacks.map((stack) => stack.map((frame) => frame.kind)) } : {}),
        samples,
        interrupts,
        counterEvents,
        titleLines: lineList(titleCounts),
        hottestLines: lineList(hottestCounts),
        self: ranked(selfCounts, selfCounters),
        total: ranked(totalCounts, totalCounters),
        bySpan: [...spanCounts.entries()].map(([span, counts]) => ({
            span,
            samples: [...counts.values()].reduce((sum, number) => sum + number, 0),
            functions: [...counts.entries()].sort((a, b) => b[1] - a[1]).slice(0, 8).map(([name, number]) => ({ function: name, samples: number })),
        })).sort((a, b) => b.samples - a.samples),
    };
}

function picturesOf(capture: Capture, draws: Draw[]): Pictures {
    const byOffset: Pictures['byOffset'] = {};
    for (const [offset, width, height, data] of capture.pictures?.items ?? []) {
        byOffset[offset] = { width, height, data };
    }
    return { byOffset, draws: draws.filter((draw) => draw.picture !== undefined && byOffset[draw.picture] !== undefined) };
}

function summarizeFiles(calls: FileCall[]): Files {
    const paths = new Map<string, FilePath>();
    for (const call of calls) {
        const entry = paths.get(call.path) ?? { path: call.path, milliseconds: 0, opens: 0, reads: 0, readBytes: 0, writes: 0, writtenBytes: 0,
            seeks: 0, failed: 0 };
        entry.milliseconds += call.milliseconds;
        if (call.bytes < 0) {
            entry.failed += 1;
        }
        if (call.operation === 'open') {
            entry.opens += 1;
        } else if (call.operation === 'read') {
            entry.reads += 1;
            entry.readBytes += Math.max(call.bytes, 0);
        } else if (call.operation === 'write') {
            entry.writes += 1;
            entry.writtenBytes += Math.max(call.bytes, 0);
        } else if (call.operation === 'seek') {
            entry.seeks += 1;
        }
        paths.set(call.path, entry);
    }
    const byPath = [...paths.values()].sort((a, b) => b.milliseconds - a.milliseconds);
    const sites = new Map<string, { site: string; calls: number; milliseconds: number; bytes: number; paths: Set<string>; stack: string[] }>();
    for (const call of calls) {
        if (call.from === undefined) {
            continue;
        }
        const entry = sites.get(call.from) ?? { site: call.from, calls: 0, milliseconds: 0, bytes: 0, paths: new Set<string>(), stack: call.stack ?? [] };
        entry.calls += 1;
        entry.milliseconds += call.milliseconds;
        entry.bytes += call.operation === 'read' || call.operation === 'write' ? Math.max(call.bytes, 0) : 0;
        entry.paths.add(call.path);
        sites.set(call.from, entry);
    }
    return {
        bySite: [...sites.values()].sort((a, b) => b.milliseconds - a.milliseconds).slice(0, 20)
            .map((entry) => ({ ...entry, paths: [...entry.paths].sort() })),
        calls: calls.length,
        milliseconds: calls.reduce((sum, call) => sum + call.milliseconds, 0),
        readBytes: byPath.reduce((sum, entry) => sum + entry.readBytes, 0),
        writtenBytes: byPath.reduce((sum, entry) => sum + entry.writtenBytes, 0),
        byPath,
        slowest: [...calls].sort((a, b) => b.milliseconds - a.milliseconds).slice(0, 20),
    };
}

function summarizeMemory(counters: Map<string, Counter>): Memory {
    const lowest = (name: string) => counters.get(name)?.lowest ?? null;
    const highest = (name: string) => counters.get(name)?.highest ?? null;
    return {
        freeMemoryLowest: lowest('free memory'),
        heapUsedHighest: highest('heap used'),
        gpuHeapUsedHighest: highest('GPU heap used'),
        stagingBytesAFrameHighest: highest('staging bytes a frame'),
        pushBufferBytesAFrameHighest: highest('push buffer bytes a frame'),
    };
}

function summarizeResources(snapshots: Map<string, { at: number; resources: Resource[] }>): Resources {
    const resources = [...snapshots.values()].flatMap((snapshot) => snapshot.resources);
    const kinds = new Map<string, { count: number; bytes: number }>();
    for (const resource of resources) {
        const entry = kinds.get(resource.kind) ?? { count: 0, bytes: 0 };
        entry.count += 1;
        entry.bytes += resource.bytes;
        kinds.set(resource.kind, entry);
    }
    return {
        at: Math.max(0, ...[...snapshots.values()].map((snapshot) => snapshot.at)),
        count: resources.length,
        bytes: resources.reduce((sum, resource) => sum + resource.bytes, 0),
        byKind: [...kinds.entries()].map(([kind, entry]) => ({ kind, ...entry })).sort((a, b) => b.bytes - a.bytes),
        largest: [...resources].sort((a, b) => b.bytes - a.bytes).slice(0, 30),
    };
}

function summarizeCapturedFrame(draws: Draw[], screenPixels: number, unmeasured?: CapturedFrame['unmeasured'],
    capturedFrameNumber?: number): CapturedFrame {
    const measured = draws.filter((draw) => draw.gpuMilliseconds !== undefined);
    const spans = new Map<string, { draws: number; gpuMilliseconds: number; pixels: number }>();
    const sites = new Map<string, { draws: number; gpuMilliseconds: number; pixels: number }>();
    for (const draw of measured) {
        for (const [table, key] of [[spans, draw.span || '(no span)'], [sites, draw.site]] as const) {
            const entry = table.get(key) ?? { draws: 0, gpuMilliseconds: 0, pixels: 0 };
            entry.draws += 1;
            entry.gpuMilliseconds += draw.gpuMilliseconds ?? 0;
            entry.pixels += draw.pixels ?? 0;
            table.set(key, entry);
        }
    }
    const unmeasuredTotal = unmeasured ? unmeasured.query + unmeasured.slots + unmeasured.collecting : 0;
    return {
        draws: measured.length,
        ...(unmeasured !== undefined ? { unmeasured, totalDraws: measured.length + unmeasuredTotal } : {}),
        ...(capturedFrameNumber !== undefined ? { frame: capturedFrameNumber } : {}),
        gpuMilliseconds: measured.reduce((sum, draw) => sum + (draw.gpuMilliseconds ?? 0), 0),
        pixels: measured.reduce((sum, draw) => sum + (draw.pixels ?? 0), 0),
        screenPixels,
        bySpan: [...spans.entries()].map(([name, entry]) => ({ name, ...entry })).sort((a, b) => b.gpuMilliseconds - a.gpuMilliseconds),
        bySite: [...sites.entries()].map(([name, entry]) => ({ name, ...entry })).sort((a, b) => b.gpuMilliseconds - a.gpuMilliseconds),
        costliest: measured.map((draw, index) => ({ index, draw }))
            .sort((a, b) => (b.draw.gpuMilliseconds ?? 0) - (a.draw.gpuMilliseconds ?? 0) || (b.draw.pixels ?? 0) - (a.draw.pixels ?? 0)).slice(0, 20),
    };
}

function summarizeDraws(draws: Draw[], frameCount: number): DrawSummary {
    const count = draws.length;
    const frames = Math.max(frameCount, 1);
    const perDraw = (total: number) => (count > 0 ? total / count * 1000 : 0);
    const spans = new Map<string, { draws: number; milliseconds: number }>();
    const sites = new Map<string, { span: string; draws: number; milliseconds: number; groups: number[] }>();
    for (const draw of draws) {
        const entry = spans.get(draw.span || '(no span)') ?? { draws: 0, milliseconds: 0 };
        entry.draws += 1;
        entry.milliseconds += draw.milliseconds;
        spans.set(draw.span || '(no span)', entry);
        const site = sites.get(draw.site) ?? { span: draw.span || '(no span)', draws: 0, milliseconds: 0, groups: DRAW_GROUPS.map(() => 0) };
        site.draws += 1;
        site.milliseconds += draw.milliseconds;
        DRAW_GROUPS.forEach((name, bit) => {
            if ((draw.groups & (1 << bit)) !== 0) {
                site.groups[bit] += 1;
            }
        });
        sites.set(draw.site, site);
    }
    return {
        count,
        perFrame: count / frames,
        averageMicroseconds: perDraw(draws.reduce((sum, draw) => sum + draw.milliseconds, 0)),
        elementsPerDraw: count > 0 ? draws.reduce((sum, draw) => sum + draw.elements, 0) / count : 0,
        parts: [...DRAW_PARTS.map((name, index) => ({ name, microseconds: perDraw(draws.reduce((sum, draw) => sum + draw.parts[index], 0)) })),
            { name: 'rest of the draw call', microseconds: perDraw(draws.reduce((sum, draw) => sum + Math.max(0, draw.milliseconds
                - draw.parts.reduce((total, part) => total + part, 0)), 0)) }],
        stagedKilobytesPerFrame: draws.reduce((sum, draw) => sum + draw.stagedBytes, 0) / frames / 1024,
        groupsSent: DRAW_GROUPS.map((name, bit) => ({ name, share: count > 0 ? draws.filter((draw) => (draw.groups & (1 << bit)) !== 0).length / count : 0 }))
            .filter((entry) => entry.share > 0).sort((a, b) => b.share - a.share),
        bySpan: [...spans.entries()].sort((a, b) => b[1].milliseconds - a[1].milliseconds)
            .map(([name, entry]) => ({ name, perFrame: entry.draws / frames, averageMicroseconds: entry.milliseconds / entry.draws * 1000 })),
        bySite: [...sites.entries()].sort((a, b) => b[1].milliseconds - a[1].milliseconds).slice(0, 30)
            .map(([site, entry]) => ({ site, span: entry.span, perFrame: entry.draws / frames, millisecondsPerFrame: entry.milliseconds / frames,
                averageMicroseconds: entry.milliseconds / entry.draws * 1000,
                sent: DRAW_GROUPS.map((name, bit) => ({ name, share: entry.groups[bit] / entry.draws })).filter((item) => item.share > 0)
                    .sort((a, b) => b.share - a.share) })),
    };
}

const MEMORY_BOUND_LABELS = ['<= 256 B', '<= 1 KB', '<= 4 KB', '<= 16 KB', '<= 64 KB', '<= 256 KB', '<= 1 MB', '> 1 MB'];

function summarizeAudio(counters: Map<string, Counter>, marks: MarkPoint[]): AudioSummary | null {
    const values = (name: string): number[] => (counters.get(name)?.points ?? []).map((point) => point[1]);
    const describe = function (list: number[]) {
        if (list.length === 0)
            return null;
        return { min: Math.min(...list), max: Math.max(...list), average: list.reduce((sum, value) => sum + value, 0) / list.length,
            last: list[list.length - 1], samples: list.length };
    };
    const voices = values('audio voices in use');
    const totals = values('audio voices total');
    const buffered = values('audio stream buffered ms');
    const dsp = values('audio dsp load');
    const dry = marks.filter((mark) => mark.name === 'audio stream dry').length;
    if (voices.length === 0 && totals.length === 0 && buffered.length === 0 && dsp.length === 0 && dry === 0)
        return null;
    return { voicesInUse: describe(voices), voicesTotal: totals.length > 0 ? Math.max(...totals) : null,
        streamBufferedMilliseconds: describe(buffered), dryMarks: dry, dspLoadPermille: describe(dsp) };
}

function summarizeMemoryMap(capture: Capture, snapshots: Map<string, { at: number; resources: Resource[] }>,
    at: (time: number) => number): MemoryMap | null {
    const memorySnapshots = capture.memorySnapshots;
    if (!memorySnapshots || memorySnapshots.length === 0)
        return null;
    const oxos = capture.oxosMemory ?? null;
    const page = 4096;
    const kinds: Record<string, { count: number; bytes: number }> = {};
    for (const snapshot of snapshots.values()) {
        for (const resource of snapshot.resources) {
            const entry = kinds[resource.kind] ?? { count: 0, bytes: 0 };
            entry.count++;
            entry.bytes += resource.bytes;
            kinds[resource.kind] = entry;
        }
    }
    const entries: MemoryMap[] = memorySnapshots.map((memory) => {
        const blocks: { name: string; bytes: number }[] = [];
        let kernelAndExtensions = 0;
        if (oxos) {
            const mapping: [string, string][] = [['free', 'free'], ['kernel', 'kernel'], ['extensions', 'extensions'],
                ['extension rings', 'extension_rings'], ['title image', 'image'], ['virtual memory', 'virtual'],
                ['title page tables', 'title_pagetables'], ['GPU memory', 'contiguous'], ['unlisted', 'unlisted']];
            for (const [label, key] of mapping) {
                if ((oxos[key] ?? 0) * page > 0)
                    blocks.push({ name: label, bytes: oxos[key] * page });
            }
            kernelAndExtensions = ((oxos.kernel ?? 0) + (oxos.extensions ?? 0) + (oxos.extension_rings ?? 0)) * page;
        } else {
            const image = memory.titleImageBytes, heap = memory.heapUsedBytes;
            const profiler = Math.min(memory.profilerBytes, heap), gpu = memory.gpuHeapReservedBytes;
            const free = memory.freeMemoryBytes, total = memory.totalMemoryBytes;
            const other = Math.max(0, total - free - image - heap - gpu);
            const parts: [string, number][] = [['free', free], ['title image', image], ['heap used', Math.max(0, heap - profiler)],
                ['profiler', profiler], ['GPU memory', gpu], ['kernel and extensions', other]];
            for (const [label, bytes] of parts) {
                if (bytes > 0)
                    blocks.push({ name: label, bytes });
            }
            kernelAndExtensions = other;
        }
        return {
            snapshot: memory.snapshot, frame: memory.frame, at: Math.max(0, at(memory.time)),
            totalBytes: memory.totalMemoryBytes, freeBytes: memory.freeMemoryBytes, kernelAndExtensionsBytes: kernelAndExtensions,
            titleImageBytes: memory.titleImageBytes, heapUsedBytes: memory.heapUsedBytes, heapFreeBytes: memory.heapFreeBytes,
            heapLargestFreeBytes: memory.heapLargestFreeBytes, heapFreeBlocks: memory.heapFreeBlocks,
            gpuHeapUsedBytes: memory.gpuHeapUsedBytes, gpuHeapReservedBytes: memory.gpuHeapReservedBytes,
            gpuHeapLargestFreeBytes: memory.gpuHeapLargestFreeBytes, gpuHeapAllocations: memory.gpuHeapAllocations,
            gpuHeapRegions: memory.gpuHeapRegions, profilerBytes: memory.profilerBytes, resourcesByKind: kinds, blocks,
            fragmentation: {
                heap: { histogram: memory.heapHistogram, largestBytes: memory.heapLargestFreeBytes, freeBlocks: memory.heapFreeBlocks, bounds: MEMORY_BOUND_LABELS },
                gpu: { histogram: memory.gpuHistogram, largestBytes: memory.gpuHeapLargestFreeBytes,
                    freeBlocks: memory.gpuHistogram.reduce((sum, count) => sum + count, 0), bounds: MEMORY_BOUND_LABELS },
            },
            oxos,
        };
    });
    const latest = entries[entries.length - 1];
    if (entries.length > 1) {
        const first = entries[0];
        const keys = ['titleImageBytes', 'heapUsedBytes', 'heapFreeBytes', 'gpuHeapUsedBytes', 'gpuHeapReservedBytes', 'profilerBytes', 'freeBytes'];
        const details: Record<string, number> = {};
        for (const key of keys)
            details[key] = (latest[key as keyof MemoryMap] as number) - (first[key as keyof MemoryMap] as number);
        const firstBlocks = new Map(first.blocks.map((block) => [block.name, block.bytes] as [string, number]));
        const lastBlocks = new Map(latest.blocks.map((block) => [block.name, block.bytes] as [string, number]));
        const names = [...new Set([...firstBlocks.keys(), ...lastBlocks.keys()])].sort();
        const blocks: Record<string, number> = {};
        for (const name of names)
            blocks[name] = (lastBlocks.get(name) ?? 0) - (firstBlocks.get(name) ?? 0);
        latest.change = { fromAt: first.at, toAt: latest.at, details, blocks };
    }
    return latest;
}

function summarize(frames: Frame[], spanTotals: Map<string, Totals>, waitTotals: Map<string, Totals>, draws: Draw[],
    screenPixels: number, counters: Map<string, Counter>, snapshots: Map<string, { at: number; resources: Resource[] }>,
    fileCalls: FileCall[], allocations: Allocations, unmeasured?: CapturedFrame['unmeasured'], capturedFrameNumber?: number): Summary {
    const counted = frames.filter((frame) => !frame.measured);
    const times = counted.map((frame) => frame.end - frame.start);
    const gpuFrames = frames.filter((frame) => frame.gpu !== undefined);
    const passes = new Map<string, { total: number; longest: number; frames: number }>();
    for (const frame of gpuFrames) {
        for (const pass of frame.passes) {
            const entry = passes.get(pass.name) ?? { total: 0, longest: 0, frames: 0 };
            entry.total += pass.milliseconds;
            entry.longest = Math.max(entry.longest, pass.milliseconds);
            entry.frames += 1;
            passes.set(pass.name, entry);
        }
    }
    return {
        frameCount: frames.length,
        averageFrame: times.length > 0 ? times.reduce((sum, time) => sum + time, 0) / times.length : 0,
        longestFrame: times.length > 0 ? Math.max(...times) : 0,
        slowest: [...counted].sort((a, b) => (b.end - b.start) - (a.end - a.start)).slice(0, 10),
        measuredFrames: frames.filter((frame) => frame.measured),
        gpuFrames: gpuFrames.length,
        averageGpu: gpuFrames.length > 0 ? gpuFrames.reduce((sum, frame) => sum + frame.gpu!, 0) / gpuFrames.length : 0,
        longestGpu: gpuFrames.length > 0 ? Math.max(...gpuFrames.map((frame) => frame.gpu!)) : 0,
        passes: [...passes.entries()].map(([name, entry]) => ({ name, average: entry.total / entry.frames, longest: entry.longest, frames: entry.frames })),
        spans: [...spanTotals.entries()].map(([name, totals]) => ({ name, totals })).sort((a, b) => b.totals.selfMilliseconds - a.totals.selfMilliseconds),
        waits: [...waitTotals.entries()].map(([name, totals]) => ({ name, totals })).sort((a, b) => b.totals.milliseconds - a.totals.milliseconds),
        draws: summarizeDraws(draws, frames.length),
        capturedFrame: summarizeCapturedFrame(draws, screenPixels, unmeasured, capturedFrameNumber),
        memory: summarizeMemory(counters),
        resources: summarizeResources(snapshots),
        files: summarizeFiles(fileCalls),
        allocations,
    };
}

// --- Summaries for a time range (the view's "Tables follow zoom")

function rangeCpu(cpu: Cpu, start: number, end: number, frameCount: number): Cpu {
    const samples = cpu.samples.filter((sample) => sample.time >= start && sample.time <= end);
    const selfCounts = new Map<string, number>();
    const totalCounts = new Map<string, number>();
    const spanCounts = new Map<string, Map<string, number>>();
    const selfCounters = new Map<string, [number, number]>();
    const totalCounters = new Map<string, [number, number]>();
    const hasCounters = samples.some((sample) => sample.counters !== undefined);
    const addCounter = (table: Map<string, [number, number]>, name: string, delta: [number, number]) => {
        const entry = table.get(name) ?? [0, 0] as [number, number];
        entry[0] += delta[0];
        entry[1] += delta[1];
        table.set(name, entry);
    };
    for (const sample of samples) {
        const stack = cpu.stacks[sample.stack] ?? [];
        const leaf = stack[0] ?? '?';
        selfCounts.set(leaf, (selfCounts.get(leaf) ?? 0) + 1);
        if (sample.counters)
            addCounter(selfCounters, leaf, sample.counters);
        for (const name of new Set(stack)) {
            totalCounts.set(name, (totalCounts.get(name) ?? 0) + 1);
            if (sample.counters)
                addCounter(totalCounters, name, sample.counters);
        }
        const inSpan = spanCounts.get(sample.span) ?? new Map<string, number>();
        inSpan.set(leaf, (inSpan.get(leaf) ?? 0) + 1);
        spanCounts.set(sample.span, inSpan);
    }
    const ranked = (counts: Map<string, number>, counterTable: Map<string, [number, number]>) => [...counts.entries()].sort((a, b) => b[1] - a[1]).slice(0, 30)
        .map(([name, number]) => ({ function: name, samples: number, share: number / Math.max(samples.length, 1),
            ...(hasCounters ? { counters: counterTable.get(name) ?? [0, 0] as [number, number] } : {}) }));
    const titleCounts = new Map<string, number>();
    const hottestCounts = new Map<string, number>();
    const threadSamples = new Map<number, number>();
    if (cpu.frameKinds) {
        for (const sample of samples) {
            const functions = cpu.stacks[sample.stack] ?? [];
            const lines = cpu.lines[sample.stack] ?? [];
            const kinds = cpu.frameKinds[sample.stack] ?? [];
            threadSamples.set(sample.thread, (threadSamples.get(sample.thread) ?? 0) + 1);
            const own = kinds.findIndex((kind) => kind === CODE_KIND.OWN);
            const labelAt = (index: number) => lines[index] ? `${functions[index]} (${lines[index]})` : functions[index] ?? '?';
            if (own >= 0) {
                const key = sample.thread + '\n' + labelAt(own);
                titleCounts.set(key, (titleCounts.get(key) ?? 0) + 1);
            }
            if (functions.length > 0) {
                const key = sample.thread + '\n' + labelAt(0);
                hottestCounts.set(key, (hottestCounts.get(key) ?? 0) + 1);
            }
        }
    }
    const perSample = 1000 / (cpu.hz || 1000);
    const lineList = (counts: Map<string, number>) => [...counts.entries()].sort((a, b) => b[1] - a[1]).slice(0, 20).map(([key, number]) => {
        const [thread, line] = key.split('\n');
        return { line, thread: Number(thread), samples: number, share: number / (threadSamples.get(Number(thread)) ?? 1),
            milliseconds: number * perSample / Math.max(frameCount, 1) };
    });
    const interrupts: InterruptSample[] = [];
    for (const sample of samples) {
        const level = sample.level;
        if (level === 1 || level === 3 || level === 4) {
            const stack = cpu.stacks[sample.stack] ?? [];
            interrupts.push({ time: sample.time, level, name: SAMPLE_LEVELS[level], leaf: stack[0] ?? '?' });
        }
    }
    return {
        hz: cpu.hz, dropped: cpu.dropped, mainThread: cpu.mainThread, stacks: cpu.stacks, lines: cpu.lines,
        ...(cpu.frameKinds ? { frameKinds: cpu.frameKinds } : {}), samples, interrupts, counterEvents: cpu.counterEvents,
        titleLines: lineList(titleCounts), hottestLines: lineList(hottestCounts),
        self: ranked(selfCounts, selfCounters), total: ranked(totalCounts, totalCounters),
        bySpan: [...spanCounts.entries()].map(([span, counts]) => ({
            span, samples: [...counts.values()].reduce((sum, number) => sum + number, 0),
            functions: [...counts.entries()].sort((a, b) => b[1] - a[1]).slice(0, 8).map(([name, number]) => ({ function: name, samples: number })),
        })).sort((a, b) => b.samples - a.samples),
    };
}

// The capture's summary over a time range (tables follow the timeline's zoom): frames, spans, waits, draws, CPU, files
// and counters are clipped to [start, end] (milliseconds from the capture's start); snapshots and allocations are as
// their snapshots recorded them.
export function summarizeRange(model: ProfileModel, start: number, end: number): Summary {
    if (!(end > start))
        return model.summary;
    const frames = model.frames.filter((frame) => frame.end >= start && frame.start <= end)
        .map((frame) => ({ ...frame, start: Math.max(frame.start, start), end: Math.min(frame.end, end) }));
    const spanTotals = new Map<string, Totals>();
    const waitTotals = new Map<string, Totals>();
    for (const track of model.tracks) {
        const spans = [...track.spans].sort((a, b) => a.start - b.start || a.depth - b.depth);
        const open: { span: Span; clipped: number; own: number }[] = [];
        const finish = () => {
            const top = open.pop()!;
            if (open.length > 0)
                open[open.length - 1].own -= top.clipped;
            if (top.clipped > 0) {
                if (top.span.wait)
                    addTotals(waitTotals, top.span.name, top.clipped, Math.max(0, top.own), 0);
                else if (!top.span.file && !top.span.block)
                    addTotals(spanTotals, top.span.name, top.clipped, Math.max(0, top.own), top.span.value ?? 0);
            }
        };
        for (const span of spans) {
            if (span.wait || span.file || span.block)
                continue;
            while (open.length > 0 && span.start >= open[open.length - 1].span.end)
                finish();
            const clipped = Math.max(0, Math.min(end, span.end) - Math.max(start, span.start));
            open.push({ span, clipped, own: clipped });
        }
        while (open.length > 0)
            finish();
        for (const span of spans) {
            if (!span.wait)
                continue;
            const clipped = Math.max(0, Math.min(end, span.end) - Math.max(start, span.start));
            if (clipped > 0)
                addTotals(waitTotals, span.name, clipped, clipped, 0);
        }
    }
    const draws = model.draws.filter((draw) => draw.time >= start && draw.time <= end);
    const fileCalls = model.fileCalls.filter((call) => call.at + call.milliseconds >= start && call.at <= end);
    const counters = new Map<string, Counter>();
    for (const counter of model.counters) {
        const points = counter.points.filter((point) => point[0] >= start && point[0] <= end);
        if (points.length > 0) {
            const values = points.map((point) => point[1]);
            counters.set(counter.name, { name: counter.name, points, lowest: Math.min(...values), highest: Math.max(...values) });
        }
    }
    const gpuFrames = frames.filter((frame) => frame.gpu !== undefined);
    const passes = new Map<string, { total: number; longest: number; frames: number }>();
    for (const frame of gpuFrames) {
        for (const pass of frame.passes) {
            const entry = passes.get(pass.name) ?? { total: 0, longest: 0, frames: 0 };
            entry.total += pass.milliseconds;
            entry.longest = Math.max(entry.longest, pass.milliseconds);
            entry.frames += 1;
            passes.set(pass.name, entry);
        }
    }
    const counted = frames.filter((frame) => !frame.measured);
    const times = counted.map((frame) => frame.end - frame.start);
    const screenPixels = model.summary.capturedFrame.screenPixels;
    const captured = model.summary.capturedFrame;
    const capturedInRange = captured.frame !== undefined && model.draws.some((draw) => draw.frame === captured.frame && draw.time >= start && draw.time <= end);
    return {
        frameCount: frames.length,
        averageFrame: times.length > 0 ? times.reduce((sum, time) => sum + time, 0) / times.length : 0,
        longestFrame: times.length > 0 ? Math.max(...times) : 0,
        slowest: [...counted].sort((a, b) => (b.end - b.start) - (a.end - a.start)).slice(0, 10),
        measuredFrames: frames.filter((frame) => frame.measured),
        gpuFrames: gpuFrames.length,
        averageGpu: gpuFrames.length > 0 ? gpuFrames.reduce((sum, frame) => sum + frame.gpu!, 0) / gpuFrames.length : 0,
        longestGpu: gpuFrames.length > 0 ? Math.max(...gpuFrames.map((frame) => frame.gpu!)) : 0,
        passes: [...passes.entries()].map(([name, entry]) => ({ name, average: entry.total / entry.frames, longest: entry.longest, frames: entry.frames })),
        spans: [...spanTotals.entries()].map(([name, totals]) => ({ name, totals })).sort((a, b) => b.totals.selfMilliseconds - a.totals.selfMilliseconds),
        waits: [...waitTotals.entries()].map(([name, totals]) => ({ name, totals })).sort((a, b) => b.totals.milliseconds - a.totals.milliseconds),
        draws: summarizeDraws(draws, frames.length),
        capturedFrame: summarizeCapturedFrame(draws, screenPixels, capturedInRange ? captured.unmeasured : undefined,
            capturedInRange ? captured.frame : undefined),
        memory: summarizeMemory(counters),
        resources: model.summary.resources,
        files: summarizeFiles(fileCalls),
        allocations: model.summary.allocations,
        cpu: rangeCpu(model.cpu, start, end, frames.length),
    };
}

// The duration histogram of a span name: its spans' durations within a range (the whole capture when omitted),
// in equal buckets, with p50, p99 and max, and each bucket's first span instance for jumping to it.
export interface SpanDurationStats {
    name: string;
    calls: number;
    buckets: { start: number; end: number; count: number; instance?: { start: number; end: number; thread: number } }[];
    p50: number;
    p99: number;
    max: number;
    instances: { start: number; end: number; duration: number; thread: number }[];
}

export function spanDurationHistogram(model: ProfileModel, name: string, start = -Infinity, end = Infinity): SpanDurationStats {
    const instances: { start: number; end: number; duration: number; thread: number }[] = [];
    for (const track of model.tracks) {
        for (const span of track.spans) {
            if (span.wait || span.file || span.block || span.name !== name)
                continue;
            if (span.end < start || span.start > end)
                continue;
            instances.push({ start: span.start, end: span.end, duration: span.end - span.start, thread: track.thread });
        }
    }
    instances.sort((a, b) => a.duration - b.duration);
    if (instances.length === 0)
        return { name, calls: 0, buckets: [], p50: 0, p99: 0, max: 0, instances: [] };
    const durations = instances.map((instance) => instance.duration);
    const percentile = (fraction: number) => {
        const position = (durations.length - 1) * fraction;
        const lower = Math.floor(position);
        const upper = Math.min(lower + 1, durations.length - 1);
        return durations[lower] + (durations[upper] - durations[lower]) * (position - lower);
    };
    const max = durations[durations.length - 1];
    const width = max > 0 ? max / 20 : 1;
    const buckets = Array.from({ length: 20 }, (_, index) => ({ start: index * width, end: (index + 1) * width, count: 0,
        instance: undefined as SpanDurationStats['buckets'][number]['instance'] }));
    for (const instance of instances) {
        const index = Math.min(19, Math.floor(instance.duration / width));
        buckets[index].count += 1;
        if (!buckets[index].instance)
            buckets[index].instance = { start: instance.start, end: instance.end, thread: instance.thread };
    }
    return { name, calls: instances.length, buckets, p50: percentile(0.5), p99: percentile(0.99), max, instances };
}

// --- Comparing two captures

// One line of a comparison: a measure in the first capture and in the second (null where one has none).
export interface ComparisonRow {
    section: string;
    name: string;
    a: number | null;
    b: number | null;
    unit: string;  // 'ms', 'us', 'KB', '%' or ''
}

// The measures of two captures side by side, in the same order and with the same names as `xodk profile compare`:
// frames, the GPU's passes, spans and waits a frame, draws, where the processor was, memory and files.
export function compareModels(first: ProfileModel, second: ProfileModel): ComparisonRow[] {
    const rows: ComparisonRow[] = [];
    const add = (section: string, name: string, a: number | null, b: number | null, unit: string) => {
        rows.push({ section, name, a, b, unit });
    };
    const perFrame = (model: ProfileModel) => Math.max(model.summary.frameCount, 1);
    add('frames', 'average', first.summary.averageFrame, second.summary.averageFrame, 'ms');
    add('frames', 'longest', first.summary.longestFrame, second.summary.longestFrame, 'ms');
    add('frames', 'GPU average', first.summary.gpuFrames ? first.summary.averageGpu : null, second.summary.gpuFrames ? second.summary.averageGpu : null, 'ms');
    // Each list's names in both captures, the larger values first.
    const both = <T>(left: T[], right: T[], name: (item: T) => string, value: (item: T) => number, section: string, unit: string) => {
        const values = new Map<string, [number | null, number | null]>();
        for (const item of left) {
            values.set(name(item), [value(item), null]);
        }
        for (const item of right) {
            values.set(name(item), [values.get(name(item))?.[0] ?? null, value(item)]);
        }
        [...values.entries()].sort((x, y) => Math.max(y[1][0] ?? 0, y[1][1] ?? 0) - Math.max(x[1][0] ?? 0, x[1][1] ?? 0))
            .forEach(([key, [a, b]]) => add(section, key, a, b, unit));
    };
    both(first.summary.passes, second.summary.passes, (pass) => pass.name, (pass) => pass.average, 'GPU passes', 'ms');
    both(first.summary.spans.map((span) => ({ name: span.name, value: span.totals.selfMilliseconds / perFrame(first) })),
        second.summary.spans.map((span) => ({ name: span.name, value: span.totals.selfMilliseconds / perFrame(second) })),
        (span) => span.name, (span) => span.value, 'spans (self, ms/frame)', 'ms');
    both(first.summary.waits.map((wait) => ({ name: wait.name, value: wait.totals.milliseconds / perFrame(first) })),
        second.summary.waits.map((wait) => ({ name: wait.name, value: wait.totals.milliseconds / perFrame(second) })),
        (wait) => wait.name, (wait) => wait.value, 'GPU waits (ms/frame)', 'ms');
    if (first.summary.draws.count > 0 || second.summary.draws.count > 0) {
        const drawsOf = (model: ProfileModel) => (model.summary.draws.count > 0 ? model.summary.draws : null);
        add('draws', 'per frame', drawsOf(first)?.perFrame ?? null, drawsOf(second)?.perFrame ?? null, '');
        add('draws', 'CPU per draw', drawsOf(first)?.averageMicroseconds ?? null, drawsOf(second)?.averageMicroseconds ?? null, 'µs');
    }
    const top = (model: ProfileModel) => model.cpu.self.slice(0, 10).map((entry) => ({ name: entry.function, value: entry.share * 100 }));
    both(top(first), top(second), (entry) => entry.name, (entry) => entry.value, 'CPU self time', '%');
    const selfPerFrame = (model: ProfileModel) => model.cpu.self.slice(0, 10)
        .map((entry) => ({ name: entry.function, value: entry.samples / perFrame(model) }));
    both(selfPerFrame(first), selfPerFrame(second), (entry) => entry.name, (entry) => entry.value, 'CPU self samples (per frame)', '');
    const counterEvents = first.counterEvents.length === 2 ? first.counterEvents : second.counterEvents;
    if (counterEvents.length === 2) {
        const frameCounters = (model: ProfileModel) => {
            const counted = model.frames.filter((frame) => frame.counters !== undefined);
            if (counted.length === 0)
                return [];
            return counterEvents.map((name, index) => ({ name, value: counted.reduce((sum, frame) => sum + (frame.counters?.[index] ?? 0), 0) / counted.length }));
        };
        both(frameCounters(first), frameCounters(second), (entry) => entry.name, (entry) => entry.value, 'hardware counters (per frame)', '');
        const spanCounters = (model: ProfileModel) => {
            const frames_ = Math.max(model.summary.frameCount, 1);
            const result: { name: string; value: number }[] = [];
            for (const entry of model.summary.spans) {
                counterEvents.forEach((event, index) => {
                    if (entry.totals.counters[index] !== 0)
                        result.push({ name: entry.name + ' ' + event, value: entry.totals.counters[index] / frames_ });
                });
            }
            return result;
        };
        both(spanCounters(first), spanCounters(second), (entry) => entry.name, (entry) => entry.value,
            'hardware counters by span (per frame)', '');
    }
    const memory: [string, keyof Memory][] = [['min free memory', 'freeMemoryLowest'], ['peak heap', 'heapUsedHighest'],
        ['peak GPU heap', 'gpuHeapUsedHighest']];
    for (const [label, key] of memory) {
        const a = first.summary.memory[key];
        const b = second.summary.memory[key];
        if (a !== null || b !== null) {
            add('memory', label, a === null ? null : a / 1024, b === null ? null : b / 1024, 'KB');
        }
    }
    if (first.summary.allocations.made > 0 || second.summary.allocations.made > 0) {
        add('allocations', 'outstanding at end', first.summary.allocations.outstandingBytes / 1024, second.summary.allocations.outstandingBytes / 1024, 'KB');
        add('allocations', 'per frame', first.summary.allocations.perFrame, second.summary.allocations.perFrame, '');
    }
    if (first.summary.files.calls > 0 || second.summary.files.calls > 0) {
        add('files', 'calls', first.summary.files.calls, second.summary.files.calls, '');
        add('files', 'total time', first.summary.files.milliseconds, second.summary.files.milliseconds, 'ms');
        add('files', 'bytes read', first.summary.files.readBytes / 1024, second.summary.files.readBytes / 1024, 'KB');
    }
    both(first.summary.resources.byKind.map((entry) => ({ name: entry.kind, value: entry.bytes / 1024 })),
        second.summary.resources.byKind.map((entry) => ({ name: entry.kind, value: entry.bytes / 1024 })),
        (entry) => entry.name, (entry) => entry.value, 'resources', 'KB');
    both(first.summary.allocations.bySite.map((entry) => ({ name: entry.site, value: entry.bytes / 1024 })),
        second.summary.allocations.bySite.map((entry) => ({ name: entry.site, value: entry.bytes / 1024 })),
        (entry) => entry.name, (entry) => entry.value, 'outstanding allocations by site', 'KB');
    return rows;
}

// A differential flame graph's colouring: each function's self samples a frame in second minus first (positive:
// the second capture spends more samples there). Feedback from compareModels' CPU self rows.
export function compareFlameSelf(first: ProfileModel, second: ProfileModel): Record<string, number> {
    const counts = (model: ProfileModel) => {
        const result = new Map<string, number>();
        const frames = Math.max(model.summary.frameCount, 1);
        for (const entry of model.cpu.self)
            result.set(entry.function, (result.get(entry.function) ?? 0) + entry.samples / frames);
        return result;
    };
    const left = counts(first), right = counts(second);
    const diff: Record<string, number> = {};
    for (const name of new Set([...left.keys(), ...right.keys()]))
        diff[name] = (right.get(name) ?? 0) - (left.get(name) ?? 0);
    return diff;
}
