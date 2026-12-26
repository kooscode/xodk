// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Profiler form's settings and the `xodk profile` command they make (no VS Code here, so the tests can run it).
// One run is one of four modes: capture (record some seconds and open the capture), auto (a quick capture and the
// one follow-up its verdict calls for), live (follow the running title; Pause keeps what the ring holds) and what-if
// (switch parts of the GPU's work off one at a time). Every option of those four commands has a field here.

export type ProfilerMode = 'capture' | 'auto' | 'live' | 'whatif';
export type ProfilerPreset = 'quick' | 'cpu' | 'draws' | 'gpu' | 'memory' | 'hitch' | 'counters' | 'custom';

export interface ProfilerSettings {
    mode: ProfilerMode;
    console: string;          // the console's id in the XODK Consoles view
    symbols: string;          // the running title's main.exe; empty: the workspace's newest build
    kernelSymbols: string;    // the console's oxoskrnl.elf; empty: the xodk.kernelSymbols setting
    budget: string;           // empty: the title's own (SetFrameBudget), else the display's; else 33.3, 33.3ms, 30fps, 50hz
    // Capture and auto
    preset: ProfilerPreset;   // capture: a question, or custom (the options below)
    autoPreset: Exclude<ProfilerPreset, 'custom'>;  // auto: its first capture's question (follow-ups only from quick)
    seconds: string;          // empty: the preset's length
    out: string;              // empty: build/profiles/<console>_<date>.xprof (auto: the folder build/profiles)
    // What to record (capture), on top of what the preset records
    samples: boolean;
    sampleHz: string;         // empty: 1000
    draws: boolean;
    frame: boolean;
    frameWhich: string;       // N frames from now, or after-trigger; empty: the question's, else 1
    pictures: boolean;
    allocations: boolean;
    counters: string;         // empty: none; a preset (cache, branches, ...) or EVENT,EVENT
    // Long captures and hitches
    stream: boolean;
    fromRing: boolean;
    trigger: boolean;
    triggerFrameMs: string;   // empty: hitchTriggerMs of the budget
    afterFrames: string;
    timeout: string;
    keepRecording: boolean;
    // Limits: the capture fails when one is broken
    maxFrameMs: string;
    p99Ms: string;
    maxOverBudget: string;
    spanLimits: string;       // NAME=MS, one a line
    counterLimits: string;    // NAME=VALUE, one a line
    // Troubleshooting and tuning
    walkReport: string;
    rawSamples: string;
    sampleIdle: boolean;
    sampleDepth: string;
    sampleWords: string;
    sampleScan: string;
    frameDraws: string;
    ringBytes: string;
    // Live
    liveSeconds: string;      // empty: until Pause or the panel closes
    // What-if
    whatifSwitches: string[];
    whatifFrames: string;
    whatifSite: string;
}

// What each preset records and for how long (PROFILE_PRESETS in tools/xodk/xodk.py). Explicit options add to it.
export const PROFILER_PRESETS: Record<Exclude<ProfilerPreset, 'custom'>, {
    label: string; seconds: number; samples?: boolean; draws?: boolean; frame?: string; allocations?: boolean;
    counters?: string; triggerFrameMs?: number; question: string;
}> = {
    quick: { label: 'Quick look', seconds: 5, question: 'Is it over budget, and is it the CPU, the GPU or a wait?' },
    cpu: { label: 'CPU', seconds: 5, samples: true, question: 'Which function and line take the CPU time?' },
    draws: { label: 'Draw calls', seconds: 2, draws: true, samples: true, question: 'What does each draw cost the CPU?' },
    gpu: { label: 'GPU frame', seconds: 3, frame: '1', question: 'What does each draw cost the GPU, and where is the overdraw?' },
    memory: { label: 'Memory', seconds: 8, allocations: true, question: 'Where is the memory, and what is never freed?' },
    hitch: { label: 'Catch a hitch', seconds: 3, frame: 'after-trigger', triggerFrameMs: 25, samples: true,
        question: 'What happens in the odd slow frame?' },
    counters: { label: 'Cache and branch counters', seconds: 5, counters: 'cache', samples: true,
        question: 'Why is this loop slow: cache misses, branches, stalls?' },
};

export const COUNTER_PRESETS = ['cache', 'branches', 'ipc', 'stalls', 'float', 'bus'];

// The what-if switches (`xodk profile whatif`), W1 to W8.
export const WHATIF_SWITCHES: [string, string, string][] = [
    ['W1', 'one-pixel-scissor', 'one-pixel scissor'],
    ['W2', 'tiny-textures', 'tiny textures'],
    ['W3', 'one-combiner-stage', 'one combiner stage'],
    ['W4', 'anisotropy-off', 'anisotropy off'],
    ['W5', 'nearest-filtering', 'nearest filtering'],
    ['W6', 'depth-culling-off', 'depth culling off'],
    ['W7', 'skip-draws', 'skip draws'],
    ['W8', 'blending-off', 'blending off'],
];

export function defaultProfilerSettings(): ProfilerSettings {
    return {
        mode: 'capture', console: '', symbols: '', kernelSymbols: '', budget: '',
        preset: 'quick', autoPreset: 'quick', seconds: '', out: '',
        samples: false, sampleHz: '', draws: false, frame: false, frameWhich: '', pictures: false, allocations: false, counters: '',
        stream: false, fromRing: false, trigger: false, triggerFrameMs: '', afterFrames: '', timeout: '', keepRecording: false,
        maxFrameMs: '', p99Ms: '', maxOverBudget: '', spanLimits: '', counterLimits: '',
        walkReport: '', rawSamples: '', sampleIdle: false, sampleDepth: '', sampleWords: '', sampleScan: '', frameDraws: '',
        ringBytes: '',
        liveSeconds: '',
        whatifSwitches: WHATIF_SWITCHES.map((entry) => entry[1]), whatifFrames: '60', whatifSite: '',
    };
}

// Saved settings with any field they lack (an older version's) from the defaults, and wrong types dropped.
export function withDefaults(saved: unknown): ProfilerSettings {
    const settings = defaultProfilerSettings();
    if (!saved || typeof saved !== 'object') {
        return settings;
    }
    const given = saved as Record<string, unknown>;
    const target = settings as unknown as Record<string, unknown>;
    for (const key of Object.keys(settings)) {
        const value = given[key];
        if (Array.isArray(target[key])) {
            if (Array.isArray(value) && value.every((item) => typeof item === 'string')) {
                target[key] = value;
            }
        } else if (value !== undefined && typeof value === typeof target[key]) {
            target[key] = value;
        }
    }
    if (!['capture', 'auto', 'live', 'whatif'].includes(settings.mode)) {
        settings.mode = 'capture';
    }
    if (settings.preset !== 'custom' && !(settings.preset in PROFILER_PRESETS)) {
        settings.preset = 'quick';
    }
    if (!(settings.autoPreset in PROFILER_PRESETS)) {
        settings.autoPreset = 'quick';
    }
    return settings;
}

// The frame budget in milliseconds for `--budget` (as `xodk profile` reads it), or undefined when the text is not one.
export function parseBudget(text: string): number | undefined {
    const match = /^\s*(\d+(?:\.\d+)?)\s*(ms|fps|hz)?\s*$/i.exec(text);
    if (!match || Number(match[1]) <= 0) {
        return undefined;
    }
    const value = Number(match[1]);
    return (match[2] ?? 'ms').toLowerCase() === 'ms' ? value : Math.round(100000 / value) / 100;
}

// The frame time a capture waits for when the field is empty: one and a half budgets, or the hitch preset's 25 ms with
// no budget given (profile_apply_preset in tools/xodk/xodk.py), so a 30 fps title's ordinary frames do not trigger it.
export function hitchTriggerMs(budget: string): number {
    const milliseconds = parseBudget(budget);
    return milliseconds === undefined ? PROFILER_PRESETS.hitch.triggerFrameMs ?? 25 : Math.floor(milliseconds * 1.5 + 0.5);
}

// What the chosen preset records, for the form to show ticked and locked.
export function presetRecords(preset: ProfilerPreset): { samples: boolean; draws: boolean; frame: boolean; allocations: boolean;
                                                         counters: boolean; trigger: boolean } {
    const entry = preset === 'custom' ? undefined : PROFILER_PRESETS[preset];
    return { samples: !!entry?.samples, draws: !!entry?.draws, frame: entry?.frame !== undefined,
        allocations: !!entry?.allocations, counters: entry?.counters !== undefined, trigger: entry?.triggerFrameMs !== undefined };
}

export interface ProfilerCommand {
    args: string[];           // after `xodk`: profile capture HOST ...
    problems: string[];       // fields the tool would refuse, in words
}

const NUMBER = /^\s*\d+(?:\.\d+)?\s*$/;
const WHOLE = /^\s*\d+\s*$/;

// The `xodk profile` command for these settings, on the debugger at host, with the title's symbols and where the
// capture goes (both already chosen: the form fills the empty fields before it calls this).
export function profilerCommand(settings: ProfilerSettings, host: string, symbols: string, out: string,
                                kernelSymbols: string): ProfilerCommand {
    const args: string[] = [];
    const problems: string[] = [];
    const number = (value: string, option: string, name: string, whole = false) => {
        const text = value.trim();
        if (!text) {
            return;
        }
        if (!(whole ? WHOLE : NUMBER).test(text) || Number(text) <= 0) {
            problems.push(`${name}: give ${whole ? 'a whole number' : 'a number'}`);
            return;
        }
        args.push(option, text);
    };
    const budget = settings.budget.trim();
    const budgetArgs: string[] = [];
    if (budget) {
        if (parseBudget(budget) === undefined) {
            problems.push('Frame budget: give milliseconds (33.3) or a frame rate (30fps, 50hz)');
        } else {
            budgetArgs.push('--budget', budget.replace(/\s+/g, ''));
        }
    }
    if (settings.mode === 'live') {
        args.push('profile', 'live', host, '--symbols', symbols, '--json-lines', ...budgetArgs);
        number(settings.liveSeconds, '--seconds', 'Stop after');
        return { args, problems };
    }
    if (settings.mode === 'whatif') {
        args.push('profile', 'whatif', host, '--symbols', symbols, '--json');
        number(settings.whatifFrames, '--frames', 'Frames for each switch', true);
        const site = settings.whatifSite.trim();
        if (site) {
            if (!/^.+:\d+$/.test(site)) {
                problems.push('Call site: give FILE:LINE, as main.cpp:288');
            } else {
                args.push('--site', site);
            }
        }
        const known = new Set(WHATIF_SWITCHES.map((entry) => entry[1]));
        const switches = settings.whatifSwitches.filter((name) => known.has(name));
        if (switches.length === 0) {
            problems.push('Switches: tick at least one');
        }
        args.push(...switches);
        return { args, problems };
    }
    if (settings.mode === 'auto') {
        // `profile auto` takes a question, not single options: its follow-up capture chooses its own.
        if (!(settings.autoPreset in PROFILER_PRESETS)) {
            problems.push('First capture: choose one of the questions');
        }
        args.push('profile', 'auto', host, '--symbols', symbols, '--for', settings.autoPreset);
        number(settings.seconds, '--seconds', 'Record for');
        args.push(...budgetArgs, '--out-dir', out, '--json');
        return { args, problems };
    }
    args.push('profile', 'capture', host);
    const preset = settings.preset === 'custom' ? undefined : PROFILER_PRESETS[settings.preset];
    if (preset) {
        args.push('--for', settings.preset);
    }
    number(settings.seconds, '--seconds', 'Record for');
    args.push('--symbols', symbols);
    if (kernelSymbols) {
        args.push('--kernel-symbols', kernelSymbols);
    }
    args.push('--out', out, ...budgetArgs);
    // What to record: only what the preset does not already record.
    const implied = presetRecords(settings.preset);
    if (settings.draws && !implied.draws) {
        args.push('--draws');
    }
    if (settings.samples || implied.samples) {
        const hz = settings.sampleHz.trim();
        if (hz && !WHOLE.test(hz)) {
            problems.push('Samples a second: give a whole number');
        } else if (hz || !implied.samples) {
            args.push('--samples', ...(hz ? [hz] : []));
        }
    }
    if (settings.allocations && !implied.allocations) {
        args.push('--allocations');
    }
    const counters = settings.counters.trim();
    if (counters) {
        if (!COUNTER_PRESETS.includes(counters.toLowerCase()) && !/^[A-Za-z0-9_]+\s*,\s*[A-Za-z0-9_]+$/.test(counters)) {
            problems.push(`Counters: give a preset (${COUNTER_PRESETS.join(', ')}) or two events, EVENT,EVENT`);
        } else {
            args.push('--counters', counters.replace(/\s+/g, ''));
        }
    }
    if (settings.frame) {
        const which = settings.frameWhich.trim() || preset?.frame || '1';
        if (!/^(\d+|after-trigger)$/.test(which)) {
            problems.push('Which frame: give a frame number or after-trigger');
        } else if (!implied.frame || which !== preset?.frame) {
            args.push('--frame', which);
        }
    }
    if (settings.pictures) {
        args.push('--pictures');
    }
    if (settings.stream) {
        args.push('--stream');
    }
    if (settings.fromRing) {
        args.push('--from-ring');
    }
    if (settings.trigger && !settings.fromRing) {
        // The hitch preset waits for the usual time by itself; any other time, or any other preset, names it.
        const usual = hitchTriggerMs(budget);
        const value = settings.triggerFrameMs.trim() || String(usual);
        if (!NUMBER.test(value) || Number(value) <= 0) {
            problems.push('Wait for a frame longer than: give milliseconds');
        } else if (!implied.trigger || Number(value) !== usual) {
            args.push('--trigger-frame-ms', value);
        }
        number(settings.afterFrames, '--after-frames', 'Frames after the slow one', true);
        number(settings.timeout, '--timeout', 'Give up after');
    }
    if (settings.keepRecording) {
        args.push('--keep-recording');
    }
    number(settings.maxFrameMs, '--max-frame-ms', 'Longest frame');
    number(settings.p99Ms, '--p99-ms', '99th-percentile frame');
    const overBudget = settings.maxOverBudget.trim();
    if (overBudget) {
        if (!WHOLE.test(overBudget)) {
            problems.push('Frames over budget: give a whole number');
        } else {
            args.push('--max-over-budget', overBudget);
        }
    }
    for (const line of settings.spanLimits.split('\n').map((text) => text.trim()).filter(Boolean)) {
        if (!/^.+=\d+(?:\.\d+)?$/.test(line)) {
            problems.push(`Span limit ${line}: give NAME=MS`);
        } else {
            args.push('--span', line);
        }
    }
    for (const line of settings.counterLimits.split('\n').map((text) => text.trim()).filter(Boolean)) {
        if (!/^.+=\d+(?:\.\d+)?$/.test(line)) {
            problems.push(`Counter limit ${line}: give NAME=VALUE`);
        } else {
            args.push('--counter', line);
        }
    }
    if (settings.walkReport.trim()) {
        args.push('--walk-report', settings.walkReport.trim());
    }
    if (settings.rawSamples.trim()) {
        args.push('--raw-samples', settings.rawSamples.trim());
    }
    if (settings.sampleIdle) {
        args.push('--sample-idle');
    }
    number(settings.sampleDepth, '--sample-depth', 'Stack depth (KB)', true);
    number(settings.sampleWords, '--sample-words', 'Stack words a sample', true);
    const scan = settings.sampleScan.trim();
    if (scan) {
        if (!WHOLE.test(scan)) {
            problems.push('Words found further up: give a whole number');
        } else {
            args.push('--sample-scan', scan);
        }
    }
    number(settings.frameDraws, '--frame-draws', 'Most draws in the frame', true);
    number(settings.ringBytes, '--ring-bytes', 'Ring size (bytes)', true);
    return { args, problems };
}

// The command as someone would type it in the title's folder, for the form to show: `bin/xodk profile ...`.
export function commandLine(args: string[]): string {
    const quote = (word: string) => /^[A-Za-z0-9_./:=,@+-]+$/.test(word) ? word : `'${word.replace(/'/g, `'\\''`)}'`;
    return ['bin/xodk', ...args.filter((word) => word !== '--json-lines' && word !== '--json').map(quote)].join(' ');
}
