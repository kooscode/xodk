// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profile view's model (src/profile_model.ts): the capture of tests/xodk_tool_host's profile checks gives the same
// numbers as `xodk profile report` there (a 10 ms frame, spans on two threads, one with a 3 ms child, a 2 ms wait, a
// 3 ms pass), plus what only the view needs: spans by depth, the main thread, the GPU time on its frame, counters and
// marks.

const assert = require('node:assert/strict');
const test = require('node:test');
const out = process.env.XODK_EXTENSION_OUT;
const { buildModel, compareFlameSelf, compareModels, parseCapture, summarizeRange, spanDurationHistogram } = require(out + '/profile_model.js');

const million = 1000000;
const capture = {
    format: 'xodk-profile', version: 1, cyclesPerSecond: 1000 * million, title: 'T', console: 'C',
    names: ['', 'outer', 'inner', 'swap', 'pass', 'n', 'm', 'OpenGL', 'texture', 'D:\\data.bin', 'Work', 'main'],
    events: [[1, 0, 7, 1, 0, 1000 * million, 0], [2, 0, 7, 6, 0, 1, 0],
        [3, 1 * million, 7, 2, 1, 0, 0], [4, 2 * million, 7, 2, 2, 0, 0],
        [31, 3 * million, 7, 11, 0, 25771803776, 0], [32, 3 * million, 7, 12, 0, [1000, 200, 300, 400], 10], [33, 3 * million, 7, 13, 0, 257, 2],
        [34, 4 * million, 7, 14, 0, [31, 250000, 1234], 0],
        [35, 4 * million, 7, 15, 7, 1, 0], [36, 4 * million, 7, 16, 8, 21845 + 3 * 2 ** 32, 7], [37, 4 * million, 7, 17, 0, [64, 32, 1, 0x83F3], 1],
        [38, 4 * million, 7, 18, 9, 0, 1], [39, 4.5 * million, 7, 19, 9, 4096, 1],
        [40, 4.6 * million, 7, 20, 0, [31, 0, 1], 0],
        [5, 5 * million, 7, 3, 2, 0, 0],
        [6, 6 * million, 7, 3, 1, 0, 0], [7, 7 * million, 7, 7, 3, 0, 0], [8, 9 * million, 7, 8, 3, 0, 0],
        [9, 10 * million, 7, 5, 5, 4, 0], [10, 10 * million, 7, 4, 6, 0, 0], [11, 10 * million, 7, 6, 0, 2, 0],
        [12, 11 * million, 7, 9, 0, 4 * million, 2], [13, 11 * million, 7, 10, 4, 3 * million, 2],
        [14, 12 * million, 9, 2, 1, 0, 0], [15, 13 * million, 9, 3, 1, 0, 0]],
    // One picture (a red and a blue pixel), of the draw at sequence 31.
    pictures: { format: 'RGB565', items: [[0, 2, 1, 'APgfAA==']] },
    // Two samples of Work called from main: one inside inner (2 to 5 ms), one in the swap's wait (in no span).
    cpuSamples: { hz: 1000, words: 64, dropped: 0, stacks: [[10, 11]], samples: [[2.5 * million, 7, 0], [7.5 * million, 7, 0]] },
};

test('the same numbers as xodk profile report', () => {
    const model = buildModel(parseCapture(JSON.stringify(capture)));
    const summary = model.summary;
    assert.equal(summary.frameCount, 1);
    assert.equal(summary.averageFrame, 10);
    const outer = summary.spans.find((entry) => entry.name === 'outer').totals;
    const inner = summary.spans.find((entry) => entry.name === 'inner').totals;
    assert.equal(outer.calls, 2);
    assert.equal(outer.milliseconds, 6);
    assert.equal(outer.selfMilliseconds, 3);
    assert.equal(inner.milliseconds, 3);
    assert.equal(summary.waits[0].name, 'swap');
    assert.equal(summary.waits[0].totals.milliseconds, 2);
    assert.equal(summary.gpuFrames, 1);
    assert.equal(summary.averageGpu, 4);
    assert.deepEqual(summary.passes, [{ name: 'pass', average: 3, longest: 3, frames: 1 }]);
});

test('frames, tracks by thread and depth, counters and marks', () => {
    const model = buildModel(capture);
    assert.deepEqual(model.frames, [{ frame: 2, start: 0, end: 10, gpu: 4, passes: [{ name: 'pass', milliseconds: 3 }] }]);
    assert.equal(model.tracks[0].label, 'main thread');
    assert.equal(model.tracks[1].label, 'thread 1');
    const spans = model.tracks[0].spans;
    assert.deepEqual(spans.map((span) => [span.name, span.start, span.end, span.depth, span.wait]),
        [['outer', 1, 6, 0, false], ['inner', 2, 5, 1, false], ['read D:\\data.bin', 4, 4.5, 2, false], ['swap', 7, 9, 0, true]]);
    // The file call is drawn below the two spans open around it.
    assert.equal(model.tracks[0].depths, 3);
    assert.deepEqual(model.counters, [{ name: 'n', points: [[10, 4]], lowest: 4, highest: 4 }]);
    assert.deepEqual(model.marks, [{ name: 'm', time: 10, value: 0, thread: 7 }]);
    assert.equal(model.seconds, 0.013);
});

test('thread names from NameThread label the tracks', () => {
    const named = buildModel({ ...capture, threads: [[7, 'main'], [9, 'worker']] });
    assert.equal(named.tracks[0].label, 'main');
    assert.equal(named.tracks[1].label, 'worker');
    assert.deepEqual(named.threadNames, { 7: 'main', 9: 'worker' });
    const shared = buildModel({ ...capture, threads: [[7, 'same'], [9, 'same']] });
    assert.deepEqual(shared.tracks.map((track) => track.label), ['same (00000007)', 'same (00000009)']);
});

test('the frame budget: the capture\'s, else the START event\'s refresh rate', () => {
    assert.equal(buildModel(capture).budgetMs, 16.7);
    assert.equal(buildModel({ ...capture, budgetMs: 12.5 }).budgetMs, 12.5);
    const refreshed = { ...capture, events: capture.events.map((event) => event[0] === 1 ? [...event.slice(0, 6), 50000] : event) };
    assert.equal(buildModel(refreshed).budgetMs, 20);
    assert.equal(buildModel(refreshed).budgetSource, 'the display\'s 50 Hz');
    assert.equal(buildModel(capture).budgetSource, 'assumed: the capture holds no refresh rate');
});

test('the frame budget: the title\'s own target (FRAME_BUDGET) wins over the display, the given one over both', () => {
    const refreshed = { ...capture, events: capture.events.map((event) => event[0] === 1 ? [...event.slice(0, 6), 60000] : event) };
    // SetFrameBudget(33.3f) at the start, then 40 ms (25 fps): the latest wins.
    const titled = { ...refreshed, events: [...refreshed.events, [60, 1 * million, 7, 29, 0, 33300, 0], [61, 2 * million, 7, 29, 0, 40000, 0]] };
    assert.equal(buildModel(titled).budgetMs, 40);
    assert.equal(buildModel(titled).budgetSource, 'set by the title');
    // SetFrameBudget(0) goes back to the display's frame period.
    const reset = { ...titled, events: [...titled.events, [62, 3 * million, 7, 29, 0, 0, 0]] };
    assert.equal(buildModel(reset).budgetMs, 16.7);
    assert.equal(buildModel(reset).budgetSource, 'the display\'s 60 Hz');
    const given = buildModel({ ...titled, budgetMs: 33.3, budgetSource: '--budget' });
    assert.equal(given.budgetMs, 33.3);
    assert.equal(given.budgetSource, '--budget');
});

test('hardware counters: per-function deltas, and the frame and span counter events', () => {
    const counted = {
        ...capture,
        events: [...capture.events, [50, 14 * million, 7, 24, 0, [5, 6], 2], [51, 14 * million, 7, 25, 2, [30, 40], 0]],
        cpuSamples: { ...capture.cpuSamples, counters: { events: ['INST_RETIRED', 'CPU_CLK_UNHALTED'], deltas: [[0, 0], [100, 200]] } },
    };
    const model = buildModel(counted);
    assert.deepEqual(model.counterEvents, ['INST_RETIRED', 'CPU_CLK_UNHALTED']);
    const work = model.cpu.self.find((entry) => entry.function === 'Work');
    assert.deepEqual(work.counters, [100, 200]);
    assert.deepEqual(model.frames[0].counters, [5, 6]);
    const inner = model.summary.spans.find((entry) => entry.name === 'inner');
    assert.deepEqual(inner.totals.counters, [30, 40]);
    const rows = compareModels(model, model);
    assert.deepEqual(rows.filter((row) => row.section === 'hardware counters (per frame)').map((row) => [row.name, row.a]),
        [['CPU_CLK_UNHALTED', 6], ['INST_RETIRED', 5]]);
    assert.deepEqual(rows.filter((row) => row.section === 'hardware counters by span (per frame)').map((row) => [row.name, row.a]),
        [['inner CPU_CLK_UNHALTED', 40], ['inner INST_RETIRED', 30]]);
});

test('samples at dispatch level or above go to the interrupts row', () => {
    const leveled = { ...capture, cpuSamples: { ...capture.cpuSamples, levels: [0, 3] } };
    const interrupts = buildModel(leveled).cpu.interrupts;
    assert.deepEqual(interrupts, [{ time: 7.5, level: 3, name: 'kernel dispatch', leaf: 'Work' }]);
});

test('blocking waits draw as wait bars with their call stack', () => {
    const blocked = {
        ...capture,
        names: [...capture.names, 'Work', 'main'],
        codeFrames: [[10, 11, 1]],
        callStacks: [[0]],
        events: [...capture.events, [60, 2.5 * million, 7, 26, 0x12345678, 1, 0], [61, 4.5 * million, 7, 27, 0x12345678, 0, 0]],
    };
    const model = buildModel(blocked);
    const span = model.tracks[0].spans.find((item) => item.block);
    assert.ok(span);
    assert.equal(span.name, 'sleep');
    assert.equal(span.start, 2.5);
    assert.equal(span.end, 4.5);
    assert.deepEqual(span.stack, ['Work (main)']);
    assert.equal(span.object, 0x12345678);
});

test('thread switch records give exact run lanes and split each span', () => {
    assert.deepEqual(buildModel(capture).runs, []);
    const switched = buildModel({
        ...capture,
        threads: [[0x100, 'thread 00000100', 2, 0, 10, 5], [7, 'main', 2, 8, 50, 20], [9, 'worker', 5, 8, 20, 3]],
        switches: [[0, 0x100, 7, 2, 0], [4 * million, 7, 9, 1, 0], [5.5 * million, 9, 7, 1, 0], [10 * million, 7, 9, 1, 0]],
    });
    assert.deepEqual(switched.runs, [
        { thread: 7, name: 'main', intervals: [{ start: 0, end: 4 }, { start: 5.5, end: 10 }] },
        { thread: 9, name: 'worker', intervals: [{ start: 4, end: 5.5 }, { start: 10, end: 13 }] },
    ]);
    const outer = switched.tracks[0].spans.find((span) => span.name === 'outer' && span.start === 1);
    assert.equal(outer.running, 3.5);
    assert.equal(outer.preempted, 1.5);
    assert.deepEqual(outer.pauses, [{ start: 4, end: 5.5, name: 'worker' }]);
    assert.deepEqual(outer.preemptions, [{ name: 'worker', milliseconds: 1.5 }]);
    const inner = switched.tracks[0].spans.find((span) => span.name === 'inner');
    assert.equal(inner.running, 2);
    assert.equal(inner.preempted, 1);
    assert.deepEqual(inner.pauses, [{ start: 4, end: 5, name: 'worker' }]);
    const wait = switched.tracks[0].spans.find((span) => span.wait);
    assert.equal(wait.running, undefined);
    // While the idle thread ran, the main thread was waiting and nothing took the CPU from it: that time is the span's
    // idle time, not a preemption.
    const idled = buildModel({
        ...capture,
        threads: [[0x100, 'thread 00000100', 2, 0, 10, 5], [7, 'main', 2, 8, 50, 20], [9, 'worker', 5, 8, 20, 3]],
        switches: [[0, 0x100, 7, 2, 0], [2 * million, 7, 0x100, 5, 0], [3 * million, 0x100, 7, 1, 0], [4 * million, 7, 9, 1, 0],
            [5.5 * million, 9, 7, 1, 0], [10 * million, 7, 9, 1, 0]],
    });
    assert.deepEqual(idled.runs.map((lane) => lane.name), ['main', 'idle', 'worker']);
    const idledOuter = idled.tracks[0].spans.find((span) => span.name === 'outer' && span.start === 1);
    assert.equal(idledOuter.running, 2.5);
    assert.equal(idledOuter.idle, 1);
    assert.deepEqual(idledOuter.preemptions, [{ name: 'worker', milliseconds: 1.5 }]);
    const workerSpan = switched.tracks[1].spans[0];
    assert.equal(workerSpan.running, 1);
    assert.equal(workerSpan.preempted, 0);
    assert.equal(workerSpan.pauses, undefined);
});

test('sampled run lanes from --sample-idle (sampler mode all) are the fallback', () => {
    const sampled = buildModel({
        ...capture,
        threads: [[0x100, 'thread 00000100', 2, 0, 10, 5], [7, 'main', 2, 8, 50, 20], [9, 'worker', 5, 8, 20, 3]],
        cpuSamples: { ...capture.cpuSamples, mode: 'all', samples: [[1 * million, 0x100, 0], [2 * million, 7, 0],
            [4 * million, 9, 0], [5 * million, 7, 0]] },
    });
    assert.deepEqual(sampled.runs, []);
    assert.deepEqual(sampled.sampledRuns, [
        { thread: 0x100, name: 'idle', intervals: [{ start: 1, end: 2 }], sampled: true },
        { thread: 7, name: 'main', intervals: [{ start: 2, end: 4 }, { start: 5, end: 13 }], sampled: true },
        { thread: 9, name: 'worker', intervals: [{ start: 4, end: 5 }], sampled: true },
    ]);
});

test('range summaries follow the visible time range', () => {
    const model = buildModel(capture);
    const full = summarizeRange(model, 0, 13);
    assert.equal(full.frameCount, 1);
    assert.equal(full.spans.find((entry) => entry.name === 'outer').totals.selfMilliseconds, 3);
    assert.equal(full.spans.find((entry) => entry.name === 'inner').totals.milliseconds, 3);
    assert.equal(full.waits[0].totals.milliseconds, 2);
    assert.equal(full.draws.count, 1);
    assert.equal(full.files.calls, 1);
    assert.equal(full.cpu.samples.length, 2);
    const zoomed = summarizeRange(model, 2, 5);
    assert.equal(zoomed.frameCount, 1);
    assert.equal(zoomed.averageFrame, 3);
    const outer = zoomed.spans.find((entry) => entry.name === 'outer').totals;
    const inner = zoomed.spans.find((entry) => entry.name === 'inner').totals;
    assert.equal(outer.milliseconds, 3);
    assert.equal(outer.selfMilliseconds, 0);
    assert.equal(inner.milliseconds, 3);
    assert.equal(zoomed.waits.length, 0);
    assert.equal(zoomed.draws.count, 1);
    assert.equal(zoomed.files.calls, 1);
    assert.equal(zoomed.cpu.samples.length, 1);
});

test('span duration histograms: buckets, p50, p99 and a jump instance', () => {
    const model = buildModel(capture);
    const stats = spanDurationHistogram(model, 'outer');
    assert.equal(stats.calls, 2);
    assert.equal(stats.max, 5);
    assert.equal(stats.p50, 3);
    assert.ok(Math.abs(stats.p99 - 4.96) < 1e-9);
    assert.equal(stats.buckets.length, 20);
    assert.equal(stats.buckets.reduce((sum, bucket) => sum + bucket.count, 0), 2);
    const shortest = stats.buckets.find((bucket) => bucket.instance && bucket.instance.start === 12);
    assert.ok(shortest && shortest.count === 1);
    assert.equal(spanDurationHistogram(model, 'outer', 0, 6).calls, 1);
});

test('vertical blank marks place on the frames row by their event time', () => {
    const blanked = { ...capture, events: [...capture.events, [16, 8 * million, 7, 23, 0, 0, 0]] };
    assert.deepEqual(buildModel(blanked).vblanks, [8]);
});

test('debug output lines place on the timeline by their event', () => {
    const model = buildModel({ ...capture, log: [[17, 'profile: log line 90']] });
    assert.deepEqual(model.log, [{ time: 9, text: 'profile: log line 90' }]);
    const console_ = buildModel({ ...capture, log: [[17, 'profile: log line 90']],
        consoleLog: [[4 * million, 'kernel: boot'], [14 * million, 'extension: done']] });
    assert.deepEqual(console_.log, [{ time: 4, text: 'kernel: boot' }, { time: 9, text: 'profile: log line 90' },
        { time: 14, text: 'extension: done' }]);
});

test('a span value from Scope::SetValue: on the span and summed per name', () => {
    const valued = { ...capture, events: capture.events.map((event) => event[0] === 5 ? [...event.slice(0, 5), 42, event[6]] : event) };
    const model = buildModel(valued);
    const inner = model.tracks[0].spans.find((span) => span.name === 'inner');
    assert.equal(inner.value, 42);
    assert.equal(model.summary.spans.find((entry) => entry.name === 'inner').totals.value, 42);
    assert.equal(model.summary.spans.find((entry) => entry.name === 'outer').totals.value, 0);
});

test('a draw: its cost by part, the state it sent, its span', () => {
    const draws = buildModel(capture).summary.draws;
    assert.equal(draws.count, 1);
    assert.equal(draws.perFrame, 1);
    assert.equal(draws.averageMicroseconds, 2000);
    assert.equal(draws.elementsPerDraw, 6);
    assert.deepEqual(draws.parts.map((part) => [part.name, Math.round(part.microseconds * 100) / 100]),
        [['other state', 0.1], ['vertex program', 0.2], ['texture stages', 0.3], ['combiners', 0.4], ['client-array staging', 0.16],
            ['draw checks', 0], ['GPU claim and texture bindings', 0], ['vertex setup', 0], ['push buffer block', 0],
            ['rest of the draw call', 1998.84]]);
    assert.deepEqual(draws.groupsSent, [{ name: 'transform', share: 1 }, { name: 'blend', share: 1 }]);
    assert.deepEqual(draws.bySpan, [{ name: 'inner', perFrame: 1, averageMicroseconds: 2000 }]);
    assert.equal(draws.stagedKilobytesPerFrame, 128 / 1024);
});

test('a captured frame: each draw\'s GPU time and pixels', () => {
    const frame = buildModel(capture).summary.capturedFrame;
    assert.equal(frame.draws, 1);
    assert.equal(frame.gpuMilliseconds, 0.25);
    assert.equal(frame.pixels, 1234);
    assert.deepEqual(frame.bySpan, [{ name: 'inner', draws: 1, gpuMilliseconds: 0.25, pixels: 1234 }]);
});

test('a captured frame: unmeasured draws by cause and the warning on a draw after them', () => {
    const names = [...capture.names, 'captured frame unmeasured: query', 'captured frame unmeasured: slots',
        'captured frame unmeasured: collecting'];
    const events = capture.events.map((event) => [...event]);
    const pictureAt = events.findIndex((event) => event[0] === 40);
    events.splice(pictureAt + 1, 0,
        [50, 4.7 * million, 7, 11, 0, 1000000 + 6 * 2 ** 32, 0],
        [51, 4.8 * million, 7, 11, 0, 2000000 + 6 * 2 ** 32, 0],
        [52, 4.9 * million, 7, 14, 0, [51, 500000, 10], 0]);
    const frameAt = events.findIndex((event) => event[3] === 6 && event[5] === 2);
    events.splice(frameAt + 1, 0,
        [60, 10.1 * million, 7, 5, names.length - 3, 1, 0],
        [61, 10.2 * million, 7, 5, names.length - 2, 0, 0],
        [62, 10.3 * million, 7, 5, names.length - 1, 0, 0]);
    const model = buildModel({ ...capture, names, events });
    const frame = model.summary.capturedFrame;
    assert.equal(frame.draws, 2);
    assert.equal(frame.totalDraws, 3);
    assert.deepEqual(frame.unmeasured, { query: 1, slots: 0, collecting: 0 });
    assert.equal(frame.costliest[0].draw.includesUnmeasured, true);
    assert.equal(frame.costliest[1].draw.includesUnmeasured, undefined);
    assert.ok(!model.counters.some((counter) => counter.name.startsWith('captured frame unmeasured')));
});

test('NV2A pipeline records: combiner set-ups, programs, sampling and findings', () => {
    const setupValue = 2 | (0 << 8) | (1 << 16) | (3 << 20) | (1 << 24) | (0xA << 40) | (4 << 48);
    const programValue = 0 | (0x9 << 2) | (0x9 << 18) | (10 << 34);
    const depthFacts = 12;
    const flags = 1 | 4 | 8 | (0xF << 4);
    const pipelineValue = 23 | (16 << 16) | (depthFacts << 24) + flags * 0x100000000;
    const pipelineExtra = 4 | (1 << 4) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 12);
    const unit0 = 1 | (1 << 2) | (1 << 4) | (2 << 5) | (1 << 9) | (3 << 13);
    const unit1 = 1 | 2 | (1 << 4) | (1 << 7) | (1 << 9) | (1 << 13);
    const sampling = (unit1 * 65536 + unit0);
    const events = capture.events.map((event) => [...event]);
    const after = events.findIndex((event) => event[0] === 34) + 1;
    events.splice(after, 0,
        [70, 4.1 * million, 7, 64, 7, [setupValue % 0x100000000, Math.floor(setupValue / 0x100000000)], 2],
        [71, 4.1 * million, 7, 65, 23, programValue, 16],
        [72, 4.1 * million, 7, 66, 7, pipelineValue, pipelineExtra],
        [73, 4.2 * million, 7, 67, 0, [sampling % 0x100000000, Math.floor(sampling / 0x100000000)], 0]);
    const model = buildModel({ ...capture, events });
    assert.ok(model.nv2a);
    assert.equal(model.nv2a.combinerSetups.length, 1);
    assert.deepEqual(model.nv2a.combinerSetups[0].deadStages, [1]);
    assert.deepEqual(model.nv2a.combinerSetups[0].enabledTextureUnits, [0, 1]);
    assert.equal(model.nv2a.programs[0].serial, 23);
    assert.equal(model.nv2a.programs[0].vertexLoad, 96);
    assert.equal(model.nv2a.drawPipeline.depthCulling.depth16, 1);
    assert.deepEqual(model.nv2a.findings.map((finding) => finding.id), ['F1', 'F2', 'F4', 'F5', 'F6', 'F7', 'F10']);
    assert.equal(model.nv2a.findings.find((finding) => finding.id === 'F10').details['16-bit depth, title turned it off'], 1);
    assert.ok(model.draws[0].findings.includes('F1'));
    assert.equal(model.draws[0].pipeline.primitive, 'triangles');
});

test('NV2A render targets, geometry and the N4 findings', () => {
    function packTarget({ width = 640, height = 480, samples = 0, color = 3, depth = 2, hasColor = true, hasDepth = true,
        hasStencil = true, swizzled = false, tiled = true, compressed = true, source = 1, tile = 1, firstTag = 0 } = {}) {
        let value = BigInt(width & 0xFFF) | (BigInt(height & 0xFFF) << 12n) | (BigInt(samples & 3) << 24n) |
            (BigInt(color & 0xF) << 26n) | (BigInt(depth & 3) << 30n);
        const flags = (hasColor ? 1 : 0) | (hasDepth ? 2 : 0) | (hasStencil ? 4 : 0) | (swizzled ? 8 : 0) | (tiled ? 0x20 : 0) |
            (compressed ? 0x40 : 0);
        value |= BigInt(flags) << 33n;
        value |= BigInt(source & 7) << 40n;
        value |= BigInt(tiled ? tile : 0) << 43n;
        value |= BigInt(tiled && compressed ? firstTag : 0) << 46n;
        return [Number(value & 0xFFFFFFFFn), Number(value >> 32n)];
    }
    const names = [...capture.names, 'depth-only clears leaving stencil a frame', 'DrawMesh (main.cpp:90)'];
    const clearName = names.length - 2, meshName = names.length - 1;
    const events = capture.events.map((event) => [...event]);
    const drawAt = events.findIndex((event) => event[0] === 31);
    events.splice(drawAt, 0, [88, 2.4 * million, 7, 68, 1, packTarget(), 0]);
    const fatPipeline = ((40 << 16) | (1 << 24)) + (1 | 4) * 2 ** 32;
    const indexedPipeline = ((24 << 16) | (1 << 24)) + 4 * 2 ** 32;
    events.push(
        [90, 2.5 * million, 7, 68, 2, packTarget({ width: 256, height: 256, swizzled: true, tiled: false, compressed: false,
            source: 4, hasStencil: false }), 0],
        [91, 3.5 * million, 7, 11, meshName, 7200 * 2 ** 32 + 1000, 0],
        [92, 3.5 * million, 7, 66, 1, fatPipeline, 4 | (1 << 13)],
        [93, 3.5 * million, 7, 14, 0, [91, 2000000, 12000], 0],
        [94, 3.6 * million, 7, 11, meshName, 9000 * 2 ** 32 + 1000, 0],
        [95, 3.6 * million, 7, 66, 1, indexedPipeline, 4 | (1 << 4)],
        [96, 3.6 * million, 7, 69, 0, [9000, 3000], 16],
        [97, 3.6 * million, 7, 14, 0, [94, 1000000, 30000], 0],
        [98, 3.7 * million, 7, 5, clearName, 2, 0],
    );
    const model = buildModel({ ...capture, names, events });
    assert.ok(model.nv2a);
    assert.deepEqual(model.nv2a.targets.map((target) => [target.target, target.width, target.height, target.depthSource,
        target.depthTiled, target.depthTile, target.depthCompressed, target.depthCulling, target.depthCullingReasons.length]),
        [[1, 640, 480, 'window', true, 1, true, true, 0],
            [2, 256, 256, 'depth texture', false, null, false, false, 3]]);
    assert.deepEqual(model.nv2a.findings.map((finding) => finding.id), ['F12', 'F13', 'F14', 'F15', 'F16', 'F17']);
    assert.deepEqual(model.nv2a.findings.find((finding) => finding.id === 'F12').details,
        { clears: 2, 'frames with clears': 1 });
    assert.equal(model.nv2a.drawPipeline.depthAlwaysWriteOn, 1);
    assert.equal(model.nv2a.drawPipeline.byVertexBytes['40'], 1);
    const indexed = model.draws.find((draw) => draw.geometry);
    assert.deepEqual([indexed.geometry.misses, indexed.geometry.triangles, indexed.geometry.missRatio, indexed.geometry.cacheSize],
        [9000, 3000, 3, 16]);
    assert.ok(indexed.findings.includes('F16'));
    assert.ok(model.draws.find((draw) => draw.pipeline && draw.pipeline.depthAlwaysWrite).findings.includes('F13'));
});

test('GPU lane, backlog and the CPU and GPU waits per frame', () => {
    const base = 0x01000000, size = 0x1000;
    const tickets = [[0x100, 0x500, 1], [0x200, 0x500, 1], [0x400, 0x600, 1], [0x800, 0xA00, 1], [0x900, 0xC00, 1], [0xF00, 0xF00, 0]];
    const events = [
        [1, 0, 7, 1, 0, 1000 * million, 0], [2, 0, 7, 6, 0, 1, 0],
        [3, 2 * million, 7, 11, 0, 1000 + 6 * 2 ** 32, 0], [4, 2 * million, 7, 70, 0, 0x100, 0],
        [5, 8 * million, 7, 7, 0, 0, 0], [6, 9 * million, 7, 8, 0, 0, 0],
        [7, 10 * million, 7, 6, 0, 2, 0], [8, 10 * million, 7, 71, 0, 0xF00, 1],
    ];
    const model = buildModel({
        format: 'xodk-profile', version: 1, cyclesPerSecond: 1000 * million, names: ['', 'swap'],
        pushBuffer: { base, size }, events,
        cpuSamples: { hz: 1000, words: 16, mode: 'all', dropped: 0, stacks: [[]],
            samples: [1, 2, 3, 4, 5, 6].map((t) => [t * million, 7, 0]),
            gpu: tickets.map(([off, put, busy]) => [base + off, base + put, busy]) },
    });
    assert.ok(model.gpuLane);
    assert.equal(model.gpuLane.resolutionMilliseconds, 1);
    assert.deepEqual(model.gpuLane.points.map((point) => [point.busy, point.backlog]),
        [[true, 0x400], [true, 0x300], [true, 0x200], [true, 0x200], [true, 0x300], [false, 0]]);
    assert.deepEqual(model.gpuLane.points.map((point) => point.time), [1, 2, 3, 4, 5, 6]);
    assert.equal(model.draws[0].pushBufferPosition, 0x100);
    assert.equal(model.frames[0].cpuWaitMilliseconds, 1);
    assert.equal(model.frames[0].gpuBusyMilliseconds, 5);
    assert.equal(model.frames[0].gpuIdleMilliseconds, 1);
});

test('a resource inventory: by kind and the largest, with its shape', () => {
    const resources = buildModel(capture).summary.resources;
    assert.equal(resources.count, 1);
    assert.deepEqual(resources.byKind, [{ kind: 'texture', count: 1, bytes: 21845 }]);
    assert.deepEqual(resources.largest[0], { kind: 'texture', name: 3, bytes: 21845, levels: 7, width: 64, height: 32, depth: 1, format: 'DXT5', faces: 1 });
});

test('file calls: by path, and drawn on their thread', () => {
    const model = buildModel(capture);
    assert.equal(model.summary.files.calls, 1);
    assert.deepEqual(model.summary.files.byPath, [{ path: 'D:\\data.bin', milliseconds: 0.5, opens: 0, reads: 1, readBytes: 4096, writes: 0,
        writtenBytes: 0, seeks: 0, failed: 0 }]);
    assert.ok(model.tracks[0].spans.some((span) => span.file && span.name === 'read D:\\data.bin'));
});

test('CPU samples: their stacks, the spans they fell in, the functions ranked', () => {
    const cpu = buildModel(capture).cpu;
    assert.equal(cpu.mainThread, 7);
    assert.deepEqual(cpu.stacks, [['Work', 'main']]);
    assert.deepEqual(cpu.samples.map((sample) => [sample.time, sample.span]), [[2.5, 'inner'], [7.5, '(no span)']]);
    assert.deepEqual(cpu.self, [{ function: 'Work', samples: 2, share: 1 }]);
    assert.deepEqual(cpu.bySpan.map((entry) => entry.span).sort(), ['(no span)', 'inner']);
});

test('two captures compared: the rows `xodk profile compare` gives', () => {
    const model = buildModel(capture);
    const rows = compareModels(model, model);
    assert.deepEqual(rows.map((row) => [row.section, row.name, Math.round(row.a * 1e6) / 1e6]), [['frames', 'average', 10], ['frames', 'longest', 10],
        ['frames', 'GPU average', 4], ['GPU passes', 'pass', 3], ['spans (self, ms/frame)', 'inner', 3], ['spans (self, ms/frame)', 'outer', 3],
        ['GPU waits (ms/frame)', 'swap', 2], ['draws', 'per frame', 1], ['draws', 'CPU per draw', 2000], ['CPU self time', 'Work', 100],
        ['CPU self samples (per frame)', 'Work', 2], ['files', 'calls', 1], ['files', 'total time', 0.5], ['files', 'bytes read', 4], ['resources', 'texture', 21.333008]]);
    assert.ok(rows.every((row) => row.a === row.b));
});

test('pictures of a frame\'s draws: each linked to its draw', () => {
    const pictures = buildModel(capture).pictures;
    assert.equal(pictures.byOffset[0].width, 2);
    assert.equal(pictures.draws.length, 1);
    assert.equal(pictures.draws[0].picture, 0);
    assert.equal(pictures.draws[0].upsideDown, true);
    assert.equal(pictures.draws[0].span, 'inner');
});

// The same capture with lines (code frames), as tests/xodk_tool_host checks it: draws by the line that called the GL, a
// file call and the outstanding allocations by the title's line that made them, and the title's lines in the CPU samples.
test('where costs come from: draw sites, file call stacks, outstanding allocations and the title\'s lines', () => {
    const lined = JSON.parse(JSON.stringify(capture));
    const name = (text) => lined.names.push(text) - 1;
    lined.events[4][4] = name('DrawCrates (main.cpp:40)');
    lined.events[11][5] = 1;
    lined.codeFrames = [[name('fread'), name('stdio.c:10'), 0], [name('LoadPart'), name('main.cpp:80'), 2], [11, name('main.cpp:200'), 2],
        [name('malloc'), name('heap.cpp:50'), 0], [name('KeepBuffer'), name('main.cpp:120'), 2], [10, name('main.cpp:30'), 2]];
    lined.callStacks = [[0, 1, 2], [3, 4, 2]];
    lined.allocations = { made: 10, untracked: 0, bytesMade: 5000, records: 100, outstanding: [[300, 0, 1], [200, 1, 1]] };
    lined.cpuSamples.frameStacks = [[5, 2]];
    const model = buildModel(lined);
    assert.equal(model.summary.draws.bySite[0].site, 'DrawCrates (main.cpp:40)');
    assert.equal(model.summary.capturedFrame.costliest[0].draw.site, 'DrawCrates (main.cpp:40)');
    assert.equal(model.summary.files.bySite[0].site, 'LoadPart (main.cpp:80)');
    assert.deepEqual(model.summary.files.bySite[0].stack, ['LoadPart (main.cpp:80)', 'main (main.cpp:200)']);
    // The file call's bar on the timeline carries the same call site, which a click opens.
    const fileSpan = model.tracks[0].spans.find((span) => span.file);
    assert.equal(fileSpan.site, 'LoadPart (main.cpp:80)');
    assert.deepEqual(fileSpan.stack, ['LoadPart (main.cpp:80)', 'main (main.cpp:200)']);
    const held = model.summary.allocations;
    assert.deepEqual([held.outstanding, held.outstandingBytes, held.bySite[0].site, held.bySite[0].count, held.bySite[0].firstFrame, held.bySite[0].lastFrame],
        [2, 500, 'KeepBuffer (main.cpp:120)', 2, 0, 1]);
    assert.deepEqual([model.cpu.titleLines[0].line, model.cpu.titleLines[0].samples], ['Work (main.cpp:30)', 2]);
    assert.deepEqual(model.cpu.lines[0], ['main.cpp:30', 'main.cpp:200']);
});

test('memory map, free-block histograms and audio figures', () => {
    const counted = {
        format: 'xodk-profile', version: 1, cyclesPerSecond: 1000 * million, names: ['', 'OpenGL', 'texture', 'audio voices in use',
            'audio voices total', 'audio stream buffered ms', 'audio stream dry'],
        events: [
            [1, 0, 7, 15, 1, 1, 2], [2, 0, 7, 16, 2, 150 + 3 * 2 ** 32, 1],
            [3, 5 * million, 7, 5, 3, 4, 0], [4, 5 * million, 7, 5, 4, 256, 0], [5, 5 * million, 7, 5, 5, 42, 0],
            [6, 6 * million, 7, 4, 6, 1, 0],
        ],
        memorySnapshots: [
            { time: 1 * million, snapshot: 1, frame: 1, titleImageBytes: 4096, heapUsedBytes: 1000, heapFreeBytes: 500,
                heapLargestFreeBytes: 300, heapFreeBlocks: 4, gpuHeapUsedBytes: 200, gpuHeapReservedBytes: 400,
                gpuHeapLargestFreeBytes: 150, gpuHeapAllocations: 2, gpuHeapRegions: 1, profilerBytes: 100,
                freeMemoryBytes: 10000, totalMemoryBytes: 16384, heapHistogram: [1, 2, 1, 0, 0, 0, 0, 0],
                gpuHistogram: [0, 0, 1, 0, 0, 0, 0, 0] },
            { time: 9 * million, snapshot: 2, frame: 10, titleImageBytes: 4096, heapUsedBytes: 1200, heapFreeBytes: 300,
                heapLargestFreeBytes: 200, heapFreeBlocks: 3, gpuHeapUsedBytes: 250, gpuHeapReservedBytes: 400,
                gpuHeapLargestFreeBytes: 100, gpuHeapAllocations: 3, gpuHeapRegions: 1, profilerBytes: 100,
                freeMemoryBytes: 9700, totalMemoryBytes: 16384, heapHistogram: [0, 1, 2, 0, 0, 0, 0, 0],
                gpuHistogram: [0, 1, 0, 0, 0, 0, 0, 0] },
        ],
    };
    const model = buildModel(counted);
    assert.equal(model.memoryMap.at, 9);
    assert.deepEqual(model.memoryMap.blocks, [
        { name: 'free', bytes: 9700 }, { name: 'title image', bytes: 4096 }, { name: 'heap used', bytes: 1100 },
        { name: 'profiler', bytes: 100 }, { name: 'GPU memory', bytes: 400 }, { name: 'kernel and extensions', bytes: 988 },
    ]);
    assert.equal(model.memoryMap.change.details.heapUsedBytes, 200);
    assert.equal(model.memoryMap.change.details.freeBytes, -300);
    assert.deepEqual(model.memoryMap.fragmentation.heap.histogram, [0, 1, 2, 0, 0, 0, 0, 0]);
    assert.equal(model.memoryMap.resourcesByKind.texture.bytes, 150);
    assert.equal(model.memoryMap.fragmentation.gpu.freeBlocks, 1);
    assert.equal(model.audio.voicesInUse.max, 4);
    assert.equal(model.audio.voicesTotal, 256);
    assert.equal(model.audio.streamBufferedMilliseconds.max, 42);
    assert.equal(model.audio.dryMarks, 1);
});

test('differential flame colouring: self samples a frame against a compared capture', () => {
    const first = buildModel(capture);
    const second = buildModel({ ...capture, cpuSamples: { ...capture.cpuSamples,
        samples: [[2.5 * million, 7, 0], [3.5 * million, 7, 0], [4.5 * million, 7, 0], [7.5 * million, 7, 0]] } });
    const diff = compareFlameSelf(first, second);
    assert.equal(diff.Work, 2);
    assert.equal(diff.main, undefined);
    const reverse = compareFlameSelf(second, first);
    assert.equal(reverse.Work, -2);
});

test('another file or another version is refused', () => {
    assert.throws(() => parseCapture('{"format":"other","events":[],"names":[]}'), /not an XODK profile capture/);
    assert.throws(() => parseCapture('{"format":"xodk-profile","version":2,"events":[],"names":[]}'), /version 2/);
});

// The shipped NV2A sample captures, read as `xodk profile report` reads them: the frame measured draw by draw is marked
// and left out of the frame statistics, and an NV2A finding's call sites come costliest first.
test('the frame measured draw by draw is marked and not counted; NV2A finding sites come costliest first', () => {
    const fs = require('node:fs');
    const path = require('node:path');
    const captures = path.join(__dirname, '..', '..', '..', 'sdk', 'samples', 'perf_profiler', 'nv2a_pipeline', 'captures');
    const after = buildModel(parseCapture(fs.readFileSync(path.join(captures, 'after.xprof'), 'utf8')));
    const measured = after.frames.filter((frame) => frame.measured);
    assert.equal(measured.length, 1);
    assert.ok(measured[0].end - measured[0].start > after.budgetMs * 1.03);
    assert.deepEqual(after.summary.measuredFrames, measured);
    assert.ok(after.summary.longestFrame <= after.budgetMs * 1.03);
    assert.ok(after.summary.slowest.every((frame) => !frame.measured));
    // The fixed capture has no NV2A finding, in the view as in the report (the two use the same thresholds).
    assert.deepEqual(after.nv2a.findings.map((entry) => entry.id), []);
    const before = buildModel(parseCapture(fs.readFileSync(path.join(captures, 'before.xprof'), 'utf8')));
    const finding = (id) => before.nv2a.findings.find((entry) => entry.id === id);
    assert.match(finding('F1').where, /main\.cpp:264/);
    assert.match(finding('F1').sites[1].site, /main\.cpp:288/);
    assert.equal(finding('F1').sites[1].costMilliseconds, 0);
    assert.ok(finding('F1').sites[1].gpuMilliseconds > 50);
    assert.match(finding('F9').where, /main\.cpp:288/);
    assert.ok(finding('F9').sites[0].costMilliseconds > 50);
});
