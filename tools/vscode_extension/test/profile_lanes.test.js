// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The view's lanes share one clock: the title's events, the debugger's CPU samples (the GPU lane and interrupts come from
// them) and the thread switches (the CPU rows). A capture whose events come from another recording than its samples
// cannot line up, and the model says how far apart they are so the view can say so; every sample capture lines up.

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const out = process.env.XODK_EXTENSION_OUT;
const { buildModel, eventsApartMs } = require(out + '/profile_model.js');

const cycles = 733333835;
const tsc = (milliseconds) => Math.round(milliseconds * cycles / 1000);

// 2 s of 40 ms frames on thread 7, then CPU samples and switches starting `offset` ms after the first event.
function capture(offset) {
    const events = [[1, tsc(0), 7, 1, 0, cycles, 60000]];
    let sequence = 2;
    for (let frame = 1; frame <= 50; frame++)
        events.push([sequence++, tsc(frame * 40), 7, 6, 0, frame, 0]);
    const samples = [], gpu = [], switches = [];
    for (let index = 0; index < 1000; index++) {
        samples.push([tsc(offset + 20 + index * 1.9), 7, 0]);
        gpu.push([0x80000 + index * 64, 0x80000 + index * 64 + 4096, index % 3 === 0 ? 0 : 1]);
    }
    for (let index = 0; index < 100; index++)
        switches.push([tsc(offset + 10 + index * 19), index % 2 ? 9 : 7, index % 2 ? 7 : 9, 1, 0, 0, 0]);
    return {
        format: 'xodk-profile', version: 1, cyclesPerSecond: cycles, title: 'T', console: 'C', names: ['', 'main', 'Work'],
        events, threads: [[7, 1], [9, 2]], pushBuffer: { base: 0x80000, size: 1 << 20 },
        cpuSamples: { hz: 1000, words: 64, dropped: 0, stacks: [[2, 1]], samples, gpu }, switches,
    };
}

function lanesInside(model, last) {
    const gpu = model.gpuLane ? model.gpuLane.points.map((point) => point.time) : [];
    const runs = model.runs.flatMap((lane) => lane.intervals.map((interval) => interval.start));
    return { gpu, runs, inside: [...gpu, ...runs].every((time) => time >= 0 && time <= last + 1) };
}

test('the GPU lane and CPU rows line up with the events of the same recording', () => {
    const model = buildModel(capture(0));
    const { gpu, runs, inside } = lanesInside(model, 2000);
    assert.equal(model.eventsApartMs, 0);
    assert.ok(gpu.length === 1000 && runs.length > 0 && inside, `GPU lane ${gpu[0]}..${gpu[gpu.length - 1]} ms`);
    assert.ok(Math.abs(gpu[0] - 20) < 0.01, `the first GPU point is at ${gpu[0]} ms`);
});

test('events from another recording than the samples are reported as apart (the 1.2 s of a stale ring)', () => {
    const stale = capture(3190);
    assert.ok(Math.abs(eventsApartMs(stale) - 1200) < 0.01, `apart ${eventsApartMs(stale)} ms`);
    const model = buildModel(stale);
    assert.ok(Math.abs(model.eventsApartMs - 1200) < 0.01);
    assert.equal(lanesInside(model, 2000).inside, false);
});

test("every sample's before and after captures line up", () => {
    const root = path.resolve(__dirname, '..', '..', '..', 'sdk', 'samples', 'perf_profiler');
    const files = fs.readdirSync(root).flatMap((sample) => ['before', 'after'].map((name) => path.join(root, sample, 'captures', name + '.xprof')))
        .filter((file) => fs.existsSync(file));
    assert.ok(files.length >= 16, `${files.length} captures`);
    for (const file of files) {
        const model = buildModel(JSON.parse(fs.readFileSync(file, 'utf8')));
        const last = Math.max(...model.frames.map((frame) => frame.end), model.seconds * 1000);
        assert.equal(model.eventsApartMs === null || model.eventsApartMs === 0, true, `${file}: apart ${model.eventsApartMs} ms`);
        const gpu = model.gpuLane ? model.gpuLane.points.map((point) => point.time) : [];
        assert.ok(gpu.every((time) => time >= 0 && time <= last + 1), `${file}: GPU lane outside 0..${last} ms`);
        const starts = model.runs.flatMap((lane) => lane.intervals.map((interval) => interval.start)).filter((time) => time <= last);
        assert.ok(model.runs.length === 0 || starts.length > 0, `${file}: no CPU row inside the events`);
    }
});
