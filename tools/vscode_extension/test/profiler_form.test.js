// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Profiler form's page (src/profiler_form.ts) against the commands it makes (src/profiler_options.ts): in each
// kind of run, every field the command reads is on show, and every field on show is read by something. A field that
// is hidden in a run that needs it is a choice the person cannot make; one that is shown and ignored is a choice that
// does nothing (as Custom did in an auto run, with its options hidden and the run taking Quick look).

const assert = require('node:assert/strict');
const test = require('node:test');
const Module = require('node:module');
const out = process.env.XODK_EXTENSION_OUT;

// profiler_form.js imports vscode for the panel; the page itself needs none of it.
const load = Module._load;
Module._load = function (request, ...rest) {
    return request === 'vscode' ? {} : load.call(this, request, ...rest);
};
const { formPage, SHOWN_IN } = require(out + '/profiler_form.js');
Module._load = load;
const { defaultProfilerSettings, profilerCommand, withDefaults, PROFILER_PRESETS } = require(out + '/profiler_options.js');

const MODES = ['capture', 'auto', 'live', 'whatif'];
const VOID = new Set(['input', 'br', 'meta', 'hr', 'img', 'link']);

// Each element with an id, with the runs it is shown in: those every SHOWN_IN class on it and its parents allows.
function shownIn(page) {
    const html = page.replace(/<script[\s\S]*?<\/script>/g, '').replace(/<style[\s\S]*?<\/style>/g, '');
    const stack = [];
    const found = new Map();
    for (const match of html.matchAll(/<(\/?)([a-zA-Z0-9]+)([^>]*)>/g)) {
        const [, closing, name, attributes] = match;
        const tag = name.toLowerCase();
        if (closing) {
            while (stack.length && stack.pop().tag !== tag) {
                // An element closed by its parent's end tag.
            }
            continue;
        }
        const classes = (/\bclass="([^"]*)"/.exec(attributes)?.[1] ?? '').split(/\s+/).filter(Boolean);
        const element = { tag, classes };
        const id = /\bid="([^"]*)"/.exec(attributes)?.[1];
        if (id) {
            let modes = new Set(MODES);
            for (const each of [...stack, element]) {
                for (const name of each.classes) {
                    if (SHOWN_IN[name]) {
                        modes = new Set([...modes].filter((mode) => SHOWN_IN[name].includes(mode)));
                    }
                }
            }
            found.set(id, modes);
        }
        if (!VOID.has(tag)) {
            stack.push(element);
        }
    }
    return found;
}

const SHOWN = shownIn(formPage());

// The element that holds each setting, and a value that differs from the default and that the tool takes.
const FIELDS = {
    budget: ['budgetChoice', '30fps'],
    preset: ['preset', 'cpu'],
    autoPreset: ['autoPreset', 'cpu'],
    seconds: ['seconds', '7'],
    samples: ['samples', true],
    sampleHz: ['sampleHz', '500', { samples: true }],
    draws: ['draws', true],
    frame: ['frame', true],
    frameWhich: ['frameWhich', '3', { frame: true }],
    pictures: ['pictures', true],
    allocations: ['allocations', true],
    counters: ['countersOn', 'cache'],
    stream: ['stream', true],
    fromRing: ['fromRing', true],
    trigger: ['trigger', true],
    triggerFrameMs: ['triggerFrameMs', '30', { trigger: true }],
    afterFrames: ['afterFrames', '4', { trigger: true }],
    timeout: ['timeout', '9', { trigger: true }],
    keepRecording: ['keepRecording', true],
    maxFrameMs: ['maxFrameMs', '20'],
    p99Ms: ['p99Ms', '18'],
    maxOverBudget: ['maxOverBudget', '2'],
    spanLimits: ['spanLimits', 'level data=5'],
    counterLimits: ['counterLimits', 'L2_LINES_IN=1000'],
    walkReport: ['walkReport', 'walk.json'],
    rawSamples: ['rawSamples', 'raw.json'],
    sampleIdle: ['sampleIdle', true],
    sampleDepth: ['sampleDepth', '8'],
    sampleWords: ['sampleWords', '64'],
    sampleScan: ['sampleScan', '32'],
    frameDraws: ['frameDraws', '4000'],
    ringBytes: ['ringBytes', '4194304'],
    liveSeconds: ['liveSeconds', '30'],
    whatifSwitches: ['switches', ['tiny-textures']],
    whatifFrames: ['whatifFrames', '30'],
    whatifSite: ['whatifSite', 'main.cpp:288'],
};

function command(mode, changes) {
    const settings = Object.assign(defaultProfilerSettings(), { mode }, changes);
    return profilerCommand(settings, 'xemu.local:2159', 'build/bin/main.exe', 'build/profiles/a.xprof', '').args.join(' ');
}

test('every setting has its field on the page', () => {
    const settings = Object.keys(defaultProfilerSettings());
    const elsewhere = ['mode', 'console', 'symbols', 'kernelSymbols', 'out'];
    assert.deepEqual(settings.filter((name) => !FIELDS[name] && !elsewhere.includes(name)), []);
    for (const [name, [id]] of Object.entries(FIELDS)) {
        assert.ok(SHOWN.has(id), `${name}: no element with id ${id}`);
    }
    for (const id of ['modes', 'console', 'symbols', 'kernelSymbols', 'out']) {
        assert.ok(SHOWN.has(id), `no element with id ${id}`);
    }
});

for (const mode of MODES) {
    test(`${mode}: the fields on show are the ones its command reads`, () => {
        const problems = [];
        for (const [name, [id, value, needs]] of Object.entries(FIELDS)) {
            const base = command(mode, needs ?? {});
            const changed = command(mode, Object.assign({}, needs, { [name]: value }));
            const read = base !== changed;
            const shown = SHOWN.get(id).has(mode);
            if (read && !shown) {
                problems.push(`${name} changes the command but is hidden`);
            }
            if (!read && shown) {
                problems.push(`${name} is on show but changes nothing`);
            }
        }
        assert.deepEqual(problems, []);
    });
}

test('the title, the kernel symbols and the output show where they are used', () => {
    assert.deepEqual([...SHOWN.get('symbols')], MODES);
    // Live passes the kernel symbols and the file to the capture Pause takes (extension.ts), not to `profile live`.
    assert.deepEqual([...SHOWN.get('kernelSymbols')].sort(), ['capture', 'live']);
    assert.deepEqual([...SHOWN.get('out')].sort(), ['auto', 'capture', 'live']);
    const kernel = profilerCommand(Object.assign(defaultProfilerSettings(), { mode: 'capture' }), 'h', 's', 'o', 'k.elf').args;
    assert.ok(kernel.includes('--kernel-symbols'));
});

test('capture with Custom: every option is on show and reaches the command', () => {
    const custom = { preset: 'custom' };
    for (const [name, flag] of [['samples', '--samples'], ['draws', '--draws'], ['frame', '--frame'], ['pictures', '--pictures'],
                                ['allocations', '--allocations'], ['counters', '--counters']]) {
        assert.ok(SHOWN.get(FIELDS[name][0]).has('capture'), `${name} hidden`);
        const args = command('capture', Object.assign({}, custom, { [name]: FIELDS[name][1] }));
        assert.ok(args.includes(flag), `${name}: ${args}`);
        assert.ok(!args.includes('--for'), args);
    }
});

test('auto offers the questions, not Custom, and runs the one chosen', () => {
    assert.ok(!SHOWN.get('preset').has('auto'));
    assert.ok(SHOWN.get('autoPreset').has('auto'));
    for (const name of Object.keys(PROFILER_PRESETS)) {
        assert.match(command('auto', { autoPreset: name }), new RegExp(`--for ${name} `));
    }
    // The capture's Custom does not leak into an auto run, and a saved Custom for auto falls back to Quick look.
    assert.match(command('auto', { preset: 'custom', samples: true }), /--for quick /);
    assert.equal(withDefaults({ autoPreset: 'custom' }).autoPreset, 'quick');
    const odd = profilerCommand(Object.assign(defaultProfilerSettings(), { mode: 'auto', autoPreset: 'custom' }), 'h', 's', 'o', '');
    assert.ok(odd.problems.length > 0);
});
