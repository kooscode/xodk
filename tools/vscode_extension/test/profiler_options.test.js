// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Profiler form's commands (src/profiler_options.ts): each mode's arguments, what a preset already records, the
// budget, the limits, the problems the form shows, saved settings from an older version, and that xodk's own argument
// parser takes every command the form makes.

const assert = require('node:assert/strict');
const test = require('node:test');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const out = process.env.XODK_EXTENSION_OUT;
const { commandLine, defaultProfilerSettings, hitchTriggerMs, parseBudget, presetRecords, profilerCommand, withDefaults,
    WHATIF_SWITCHES } =
    require(out + '/profiler_options.js');

const TOOL = path.join(__dirname, '..', '..', 'xodk', 'xodk.py');

function settings(changes) {
    return Object.assign(defaultProfilerSettings(), changes);
}

function command(changes, kernel = '') {
    return profilerCommand(settings(changes), 'xemu.local:2159', 'build/bin/main.exe', 'build/profiles/a.xprof', kernel);
}

// What xodk's parser makes of the arguments: its namespace as JSON, without running the command.
function parsed(args) {
    const script = [
        'import argparse, json, sys, importlib.util',
        'spec = importlib.util.spec_from_file_location("xodk", sys.argv[1])',
        'xodk = importlib.util.module_from_spec(spec)',
        'spec.loader.exec_module(xodk)',
        'original = argparse.ArgumentParser.parse_args',
        'class Parsed(Exception): pass',
        'def parse(self, args=None, namespace=None):',
        '    result = original(self, args, namespace)',
        '    print(json.dumps({key: value for key, value in vars(result).items() if not callable(value)}, default=str))',
        '    raise Parsed()',
        'argparse.ArgumentParser.parse_args = parse',
        'sys.argv = ["xodk"] + sys.argv[2:]',
        'try:',
        '    xodk.main()',
        'except Parsed:',
        '    pass',
    ].join('\n');
    const result = spawnSync('python3', ['-I', '-c', script, TOOL, ...args], { encoding: 'utf8' });
    assert.equal(result.status, 0, result.stderr);
    return JSON.parse(result.stdout.trim().split('\n').pop());
}

test('a quick capture is the preset, the symbols and the file', () => {
    const made = command({});
    assert.deepEqual(made.problems, []);
    assert.deepEqual(made.args, ['profile', 'capture', 'xemu.local:2159', '--for', 'quick', '--symbols', 'build/bin/main.exe',
        '--out', 'build/profiles/a.xprof']);
});

test('a preset\'s own options are not repeated, and what is added to it is', () => {
    assert.deepEqual(presetRecords('cpu'), { samples: true, draws: false, frame: false, allocations: false, counters: false, trigger: false });
    let made = command({ preset: 'cpu', samples: true, draws: true });
    assert.deepEqual(made.args.slice(3), ['--for', 'cpu', '--symbols', 'build/bin/main.exe', '--out', 'build/profiles/a.xprof', '--draws']);
    made = command({ preset: 'cpu', samples: true, sampleHz: '500' });
    assert.deepEqual(made.args.slice(-2), ['--samples', '500']);
    made = command({ preset: 'gpu', frame: true, frameWhich: '1' });
    assert.ok(!made.args.includes('--frame'));
    made = command({ preset: 'gpu', frame: true, frameWhich: '30', pictures: true });
    assert.deepEqual(made.args.slice(-3), ['--frame', '30', '--pictures']);
    for (const frameWhich of ['', 'after-trigger']) {
        made = command({ preset: 'hitch', samples: true, trigger: true, triggerFrameMs: '25', frame: true, frameWhich });
        assert.deepEqual(made.args.slice(3), ['--for', 'hitch', '--symbols', 'build/bin/main.exe', '--out', 'build/profiles/a.xprof']);
    }
    made = command({ preset: 'hitch', trigger: true, triggerFrameMs: '40', afterFrames: '4', timeout: '60' });
    assert.deepEqual(made.args.slice(-6), ['--trigger-frame-ms', '40', '--after-frames', '4', '--timeout', '60']);
});

test('a hitch waits for one and a half budgets, as the tool\'s own preset does', () => {
    // With the field empty the hitch preset names no time: the tool works out the same one from --budget.
    for (const budget of ['', '30fps']) {
        const made = command({ preset: 'hitch', trigger: true, budget });
        assert.ok(!made.args.includes('--trigger-frame-ms'), budget);
        assert.deepEqual(made.problems, []);
    }
    // A time typed in the field is the person's, also the 25 ms a 30 fps title's every frame is over.
    let made = command({ preset: 'hitch', trigger: true, triggerFrameMs: '25', budget: '30fps' });
    assert.deepEqual(made.args.slice(-2), ['--trigger-frame-ms', '25']);
    made = command({ preset: 'hitch', trigger: true, triggerFrameMs: '50', budget: '30fps' });
    assert.ok(!made.args.includes('--trigger-frame-ms'));
    // Another kind of capture that waits for a slow frame names the time, since only the hitch preset has one.
    made = command({ preset: 'cpu', trigger: true, budget: '30fps' });
    assert.deepEqual(made.args.slice(-2), ['--trigger-frame-ms', '50']);
    made = command({ preset: 'cpu', trigger: true });
    assert.deepEqual(made.args.slice(-2), ['--trigger-frame-ms', '25']);
    const budgets = ['', '60fps', '50fps', '30fps', '25fps', '15', '17', '33.3', '40ms', '50hz'];
    const script = [
        'import argparse, json, sys, importlib.util',
        'spec = importlib.util.spec_from_file_location("xodk", sys.argv[1])',
        'xodk = importlib.util.module_from_spec(spec)',
        'spec.loader.exec_module(xodk)',
        'def trigger(budget):',
        '    space = argparse.Namespace(capture_for="hitch", trigger_frame_ms=None, budget_ms=xodk.profile_parse_budget(budget) if budget else None)',
        '    for name in ("seconds", "samples", "draws", "frame", "allocations", "counters"):',
        '        setattr(space, name, None)',
        '    return xodk.profile_apply_preset(space).trigger_frame_ms',
        'print(json.dumps([trigger(budget) for budget in json.loads(sys.argv[2])]))',
    ].join('\n');
    const run = spawnSync('python3', ['-I', '-c', script, TOOL, JSON.stringify(budgets)], { encoding: 'utf8' });
    assert.equal(run.status, 0, run.stderr);
    assert.deepEqual(budgets.map(hitchTriggerMs), JSON.parse(run.stdout));
    assert.deepEqual(budgets.map(hitchTriggerMs), [25, 25, 30, 50, 60, 23, 26, 50, 60, 30]);
});

test('a custom capture has every option it ticks, the budget and the kernel symbols', () => {
    const made = command({ preset: 'custom', seconds: '10', budget: '30fps', samples: true, sampleHz: '2000', draws: true,
        frame: true, frameWhich: '2', pictures: true, allocations: true, counters: 'branches', stream: true, keepRecording: true },
    'oxoskrnl.elf');
    assert.deepEqual(made.problems, []);
    assert.deepEqual(made.args, ['profile', 'capture', 'xemu.local:2159', '--seconds', '10', '--symbols', 'build/bin/main.exe',
        '--kernel-symbols', 'oxoskrnl.elf', '--out', 'build/profiles/a.xprof', '--budget', '30fps', '--draws', '--samples', '2000',
        '--allocations', '--counters', 'branches', '--frame', '2', '--pictures', '--stream', '--keep-recording']);
});

test('limits and tuning become their options', () => {
    const made = command({ maxFrameMs: '20', p99Ms: '17.5', maxOverBudget: '0', spanLimits: 'level data=5\n\nphysics=2.5',
        counterLimits: 'L2_LINES_IN=10000', sampleIdle: true, sampleDepth: '32', sampleWords: '64', sampleScan: '0', frameDraws: '4096',
        ringBytes: '4194304', walkReport: 'walk.json', rawSamples: 'raw.json' });
    assert.deepEqual(made.problems, []);
    assert.deepEqual(made.args.slice(9), ['--max-frame-ms', '20', '--p99-ms', '17.5', '--max-over-budget', '0', '--span', 'level data=5',
        '--span', 'physics=2.5', '--counter', 'L2_LINES_IN=10000', '--walk-report', 'walk.json', '--raw-samples', 'raw.json',
        '--sample-idle', '--sample-depth', '32', '--sample-words', '64', '--sample-scan', '0', '--frame-draws', '4096',
        '--ring-bytes', '4194304']);
});

test('what the tool would refuse is listed, field by field', () => {
    const made = command({ budget: 'fast', seconds: 'five', counters: 'cache,', spanLimits: 'level data', frame: true,
        frameWhich: 'next', maxOverBudget: '1.5' });
    assert.deepEqual(made.problems, [
        'Frame budget: give milliseconds (33.3) or a frame rate (30fps, 50hz)',
        'Record for: give a number',
        'Counters: give a preset (cache, branches, ipc, stalls, float, bus) or two events, EVENT,EVENT',
        'Which frame: give a frame number or after-trigger',
        'Frames over budget: give a whole number',
        'Span limit level data: give NAME=MS',
    ]);
});

test('the budget reads as xodk profile reads it', () => {
    assert.equal(parseBudget('33.3'), 33.3);
    assert.equal(parseBudget('16.7ms'), 16.7);
    assert.equal(parseBudget('30fps'), 33.33);
    assert.equal(parseBudget('50 Hz'), 20);
    assert.equal(parseBudget('fast'), undefined);
    assert.equal(parseBudget('0'), undefined);
});

test('live, auto and what-if runs', () => {
    assert.deepEqual(command({ mode: 'live', budget: '50fps', liveSeconds: '20' }).args,
        ['profile', 'live', 'xemu.local:2159', '--symbols', 'build/bin/main.exe', '--json-lines', '--budget', '50fps', '--seconds', '20']);
    assert.deepEqual(profilerCommand(settings({ mode: 'auto', autoPreset: 'gpu', budget: '33.3' }), 'H', 'S', 'build/profiles', '').args,
        ['profile', 'auto', 'H', '--symbols', 'S', '--for', 'gpu', '--budget', '33.3', '--out-dir', 'build/profiles', '--json']);
    assert.deepEqual(command({ mode: 'whatif', whatifSwitches: ['anisotropy-off', 'one-combiner-stage'], whatifFrames: '120',
        whatifSite: 'main.cpp:288' }).args,
    ['profile', 'whatif', 'xemu.local:2159', '--symbols', 'build/bin/main.exe', '--json', '--frames', '120', '--site', 'main.cpp:288',
        'anisotropy-off', 'one-combiner-stage']);
    assert.deepEqual(command({ mode: 'whatif', whatifSwitches: [], whatifSite: 'main.cpp' }).problems,
        ['Call site: give FILE:LINE, as main.cpp:288', 'Switches: tick at least one']);
});

test('saved settings from an older version keep what fits and take defaults for the rest', () => {
    const restored = withDefaults({ mode: 'sideways', preset: 'everything', budget: '30fps', samples: 'yes', whatifSwitches: ['W1', 2] });
    assert.equal(restored.mode, 'capture');
    assert.equal(restored.preset, 'quick');
    assert.equal(restored.budget, '30fps');
    assert.equal(restored.samples, false);
    assert.deepEqual(restored.whatifSwitches, WHATIF_SWITCHES.map((entry) => entry[1]));
    assert.deepEqual(withDefaults(undefined), defaultProfilerSettings());
});

test('the command shown is the one to type', () => {
    assert.equal(commandLine(['profile', 'capture', 'H', '--span', 'level data=5', '--symbols', "it's/main.exe"]),
        "bin/xodk profile capture H --span 'level data=5' --symbols 'it'\\''s/main.exe'");
    assert.equal(commandLine(['profile', 'live', 'H', '--json-lines', '--budget', '30fps']), 'bin/xodk profile live H --budget 30fps');
});

test('xodk\'s own parser takes every command the form makes', () => {
    let space = parsed(command({ preset: 'custom', seconds: '10', budget: '30fps', samples: true, sampleHz: '2000', draws: true,
        frame: true, frameWhich: '2', pictures: true, allocations: true, counters: 'branches', stream: true, keepRecording: true,
        maxFrameMs: '20', spanLimits: 'level data=5', sampleDepth: '32', ringBytes: '4194304' }, 'oxoskrnl.elf').args);
    assert.equal(space.debugger, 'xemu.local:2159');
    assert.equal(space.seconds, 10);
    assert.equal(space.budget_ms, 33.33);
    assert.equal(space.samples, 2000);
    assert.equal(space.draws, true);
    assert.equal(space.frame, '2');
    assert.equal(space.pictures, true);
    assert.equal(space.allocations, true);
    assert.equal(space.counters, 'branches');
    assert.equal(space.stream, true);
    assert.equal(space.kernel_symbols, 'oxoskrnl.elf');
    assert.equal(space.out, 'build/profiles/a.xprof');
    space = parsed(command({ preset: 'cpu', samples: true }).args);
    assert.equal(space.capture_for, 'cpu');
    space = parsed(command({ preset: 'hitch', trigger: true, triggerFrameMs: '40', afterFrames: '4' }).args);
    assert.equal(space.trigger_frame_ms, 40);
    space = parsed(command({ mode: 'live', budget: '50fps', liveSeconds: '20' }).args);
    assert.equal(space.budget_ms, 20);
    assert.equal(space.json_lines, true);
    space = parsed(profilerCommand(settings({ mode: 'auto', autoPreset: 'gpu' }), 'H', 'S', 'build/profiles', '').args);
    assert.equal(space.out_dir, 'build/profiles');
    space = parsed(command({ mode: 'whatif', whatifSwitches: ['anisotropy-off'], whatifFrames: '30', whatifSite: 'main.cpp:288' }).args);
    assert.equal(space.frames, 30);
    assert.equal(space.site, 'main.cpp:288');
    assert.deepEqual(space.switches, ['anisotropy-off']);
});
