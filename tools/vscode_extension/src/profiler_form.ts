// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The Profiler form (XODK: Profiler): one panel where a run is set up before it starts. It picks the console, the
// kind of run (capture, auto, live, what-if), the frame budget, what to record, the limits and where the capture
// goes, shows the `bin/xodk profile` command the choices make, and starts it. The last choices are kept.

import * as vscode from 'vscode';
import { COUNTER_PRESETS, defaultProfilerSettings, PROFILER_PRESETS, ProfilerMode, ProfilerSettings, WHATIF_SWITCHES, withDefaults } from './profiler_options';

export const PROFILER_SETTINGS_KEY = 'xodk.profilerSettings';

// A console as the form lists it.
export interface FormConsole {
    id: string;
    name: string;
    kind: string;            // xemu, network, manual
    address?: string;        // the debugger's HOST:PORT
    problem?: string;        // why it cannot be profiled now
}

// What the form needs from the extension.
export interface ProfilerFormHost {
    consoles(): FormConsole[];
    selectedConsole(): string | undefined;
    // The fields' defaults for a console: the title's newest main.exe, where a capture and an auto run go.
    defaults(consoleId: string): { symbols: string; out: string; outDir: string; kernelSymbols: string };
    // The debugger's feature list (`xodk profile features`), or undefined when it cannot be read.
    features(consoleId: string): Promise<Record<string, boolean> | undefined>;
    // The `xodk profile` arguments for these settings, and what is wrong with them.
    preview(settings: ProfilerSettings): { command: string; problems: string[] };
    // Runs it; resolves with an error to show in the form, or undefined once the run has started or finished.
    start(settings: ProfilerSettings, report: (text: string) => void): Promise<string | undefined>;
    pick(field: string, current: string): Promise<string | undefined>;
}

let openPanel: vscode.WebviewPanel | undefined;

export function openProfilerForm(context: vscode.ExtensionContext, host: ProfilerFormHost, consoleId?: string): void {
    const saved = withDefaults(context.globalState.get(PROFILER_SETTINGS_KEY));
    if (consoleId) {
        saved.console = consoleId;
    } else if (!host.consoles().some((entry) => entry.id === saved.console)) {
        saved.console = host.selectedConsole() ?? host.consoles()[0]?.id ?? '';
    }
    if (openPanel) {
        openPanel.reveal();
        void openPanel.webview.postMessage({ type: 'select', console: saved.console });
        return;
    }
    const panel = vscode.window.createWebviewPanel('xodk.profiler', 'XODK Profiler', vscode.ViewColumn.Active,
        { enableScripts: true, retainContextWhenHidden: true });
    openPanel = panel;
    panel.webview.html = formPage();
    let settings = saved;
    let running = false;
    const post = (message: object) => void panel.webview.postMessage(message);
    const sendConsoles = () => post({ type: 'consoles', consoles: host.consoles() });
    const sendDefaults = () => {
        if (settings.console) {
            post({ type: 'defaults', defaults: host.defaults(settings.console) });
        }
    };
    const sendFeatures = async () => {
        const id = settings.console;
        if (!id) {
            return;
        }
        const supports = await host.features(id);
        post({ type: 'features', console: id, supports: supports ?? null });
    };
    const sendPreview = () => post({ type: 'preview', ...host.preview(settings) });
    panel.webview.onDidReceiveMessage(async (message: { type: string; settings?: unknown; field?: string; current?: string }) => {
        if (message.type === 'ready') {
            post({ type: 'init', settings, defaultSettings: defaultProfilerSettings(), presets: PROFILER_PRESETS, switches: WHATIF_SWITCHES, counterPresets: COUNTER_PRESETS,
                consoles: host.consoles() });
            sendDefaults();
            sendPreview();
            await sendFeatures();
        } else if (message.type === 'change' && message.settings) {
            const previous = settings.console;
            settings = withDefaults(message.settings);
            void context.globalState.update(PROFILER_SETTINGS_KEY, settings);
            if (settings.console !== previous) {
                sendDefaults();
                void sendFeatures();
            }
            sendPreview();
        } else if (message.type === 'refresh') {
            sendConsoles();
            sendDefaults();
            await sendFeatures();
        } else if (message.type === 'pick' && message.field) {
            const picked = await host.pick(message.field, message.current ?? '');
            if (picked !== undefined) {
                post({ type: 'picked', field: message.field, value: picked });
            }
        } else if (message.type === 'start' && message.settings && !running) {
            settings = withDefaults(message.settings);
            void context.globalState.update(PROFILER_SETTINGS_KEY, settings);
            running = true;
            post({ type: 'running', text: 'Starting...' });
            const error = await host.start(settings, (text) => post({ type: 'running', text }));
            running = false;
            post({ type: 'finished', error: error ?? '' });
        }
    });
    panel.onDidDispose(() => {
        openPanel = undefined;
    });
}

function nonce(): string {
    let text = '';
    const characters = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789';
    for (let index = 0; index < 32; index++) {
        text += characters.charAt(Math.floor(Math.random() * characters.length));
    }
    return text;
}

// Which runs show each part of the form: an element with one of these classes is hidden in every other run. A field
// the command of a run reads must be shown in that run, and one it does not read hidden (test/profiler_form.test.js).
export const SHOWN_IN: Record<string, ProfilerMode[]> = {
    'only-capture': ['capture'],
    'only-auto': ['auto'],
    'only-live': ['live'],
    'only-whatif': ['whatif'],
    'capture-or-auto': ['capture', 'auto'],
    'capture-or-live': ['capture', 'live'],
    'not-whatif': ['capture', 'auto', 'live'],
    'has-out': ['capture', 'auto', 'live'],
};

// The form's page. Every field has the id of its setting; the script reads them all into one settings object.
export function formPage(): string {
    const key = nonce();
    return `<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'nonce-${key}'; script-src 'nonce-${key}';">
<style nonce="${key}">
body { margin: 0; padding: 12px 18px 24px 18px; color: var(--vscode-foreground); background: var(--vscode-editor-background);
       font-family: var(--vscode-font-family); font-size: var(--vscode-font-size); max-width: 880px; }
h1 { font-size: 1.35em; margin: 0 0 2px 0; }
h2 { font-size: 1.05em; margin: 0 0 8px 0; }
.lead { opacity: 0.85; margin: 0 0 12px 0; }
section { border: 1px solid var(--vscode-panel-border); border-radius: 4px; padding: 10px 12px; margin: 0 0 10px 0; }
.modes { display: grid; grid-template-columns: repeat(4, 1fr); gap: 8px; }
.mode { border: 1px solid var(--vscode-panel-border); border-radius: 4px; padding: 8px; cursor: pointer; }
.mode input { margin: 0 6px 0 0; }
.mode b { display: inline; }
.mode small { display: block; opacity: 0.8; margin-top: 4px; }
.mode.chosen { border-color: var(--vscode-focusBorder); background: var(--vscode-list-inactiveSelectionBackground); }
.row { display: grid; grid-template-columns: 210px 1fr; gap: 6px 12px; align-items: center; margin: 6px 0; }
.row > label:first-child { opacity: 0.95; }
.inline { display: flex; gap: 8px; align-items: center; flex-wrap: wrap; }
.note { opacity: 0.75; font-size: 0.92em; }
.why { color: var(--vscode-errorForeground, var(--vscode-charts-red)); font-size: 0.92em; }
input[type=text], input[type=number], select, textarea {
    padding: 3px 6px; color: var(--vscode-input-foreground); background: var(--vscode-input-background);
    border: 1px solid var(--vscode-input-border, var(--vscode-panel-border)); font-family: inherit; font-size: inherit; }
input[type=text] { width: 100%; box-sizing: border-box; }
input.short { width: 90px; }
textarea { width: 100%; box-sizing: border-box; min-height: 3.2em; }
.checks { display: grid; grid-template-columns: 1fr; gap: 6px; }
.check { display: grid; grid-template-columns: 24px 1fr; align-items: start; }
.check .more { grid-column: 2; display: flex; gap: 8px; align-items: center; flex-wrap: wrap; margin-top: 3px; }
.check.locked label { opacity: 0.85; }
.check.off { opacity: 0.5; }
details { margin: 6px 0 0 0; }
summary { cursor: pointer; font-weight: 600; margin: 4px 0; }
button { padding: 4px 12px; color: var(--vscode-button-secondaryForeground, var(--vscode-button-foreground));
         background: var(--vscode-button-secondaryBackground, var(--vscode-button-background)); border: none; cursor: pointer; }
button.primary { color: var(--vscode-button-foreground); background: var(--vscode-button-background); font-weight: 600; padding: 6px 22px; }
button.primary:hover { background: var(--vscode-button-hoverBackground); }
button:disabled { opacity: 0.5; cursor: default; }
pre { white-space: pre-wrap; word-break: break-all; margin: 4px 0 8px 0; padding: 6px 8px;
      background: var(--vscode-textCodeBlock-background); font-family: var(--vscode-editor-font-family); }
.problems { color: var(--vscode-errorForeground, var(--vscode-charts-red)); margin: 4px 0; padding-left: 18px; }
.footer { display: flex; gap: 12px; align-items: center; }
#status.error { color: var(--vscode-errorForeground, var(--vscode-charts-red)); }
.hidden { display: none !important; }
.gap { margin: 8px 0 6px 0; }
</style>
</head>
<body>
<h1>XODK Profiler</h1>
<p class="lead">Choose what to run, check the command it makes, and press Start. The title must be running on the console.</p>

<section>
<h2>Run</h2>
<div class="modes" id="modes">
<label class="mode" data-mode="capture"><input type="radio" name="mode" value="capture"><b>Capture</b>
<small>Record for some seconds, then open the capture in the profile view.</small></label>
<label class="mode" data-mode="auto"><input type="radio" name="mode" value="auto"><b>Auto</b>
<small>A quick capture, then the one follow-up capture its verdict calls for.</small></label>
<label class="mode" data-mode="live"><input type="radio" name="mode" value="live"><b>Live</b>
<small>Follow every frame without stopping the title. Pause keeps the last seconds.</small></label>
<label class="mode" data-mode="whatif"><input type="radio" name="mode" value="whatif"><b>What-if</b>
<small>Switch parts of the GPU's work off one at a time and measure what each costs.</small></label>
</div>
</section>

<section>
<h2>Console and title</h2>
<div class="row"><label for="console">Console</label>
<div class="inline"><select id="console"></select><button id="refresh" title="List the consoles again">Refresh</button>
<span id="consoleNote" class="note"></span></div></div>
<div class="row"><label for="symbols">Title's main.exe</label>
<div class="inline"><input type="text" id="symbols"><button data-pick="symbols">Browse...</button></div></div>
<div class="row capture-or-live"><label for="kernelSymbols">Console's oxoskrnl.elf</label>
<div class="inline"><input type="text" id="kernelSymbols"><button data-pick="kernelSymbols">Browse...</button></div></div>
<div class="row capture-or-live"><span></span><span class="note">Optional: names kernel functions in the CPU samples.</span></div>
</section>

<section class="not-whatif">
<h2>Frame budget</h2>
<div class="row"><label for="budgetChoice">Judge each frame against</label>
<div class="inline"><select id="budgetChoice">
<option value="">The title's own budget (SetFrameBudget), else the display's</option>
<option value="60fps">60 fps: 16.7 ms</option>
<option value="50fps">50 fps (PAL): 20 ms</option>
<option value="30fps">30 fps: 33.3 ms</option>
<option value="25fps">25 fps (PAL): 40 ms</option>
<option value="other">Other...</option>
</select><input type="text" id="budget" class="short" placeholder="33.3 or 30fps"></div></div>
<div class="row"><span></span><span class="note">The budget is the frame time this title aims for. A frame over it by more than 3% is
over budget. The capture records which budget was used, and the profile view can change it later.</span></div>
</section>

<section class="capture-or-auto">
<h2>What to record</h2>
<div class="row only-capture"><label for="preset">Question</label>
<div class="inline"><select id="preset"></select></div></div>
<div class="row only-capture"><span></span><span class="note" id="presetNote"></span></div>
<div class="row only-auto"><label for="autoPreset">First capture</label>
<div class="inline"><select id="autoPreset"></select></div></div>
<div class="row only-auto"><span></span><span class="note" id="autoPresetNote"></span></div>
<div class="row"><label for="seconds">Record for (seconds)</label>
<div class="inline"><input type="text" id="seconds" class="short"><span class="note" id="secondsNote"></span></div></div>
<div class="only-capture">
<div class="note gap">Frames, spans, waits, the GPU's passes, memory and file calls are always recorded.
Ticked and greyed: the question records it already.</div>
<div class="checks">
<div class="check" id="check-samples"><input type="checkbox" id="samples"><div><label for="samples"><b>CPU samples</b>: where the
processor is, for the call tree, the flame graph and source lines</label>
<div class="more"><label for="sampleHz">a second</label><input type="text" id="sampleHz" class="short" placeholder="1000">
<span class="why" id="why-samples"></span></div></div></div>
<div class="check" id="check-draws"><input type="checkbox" id="draws"><div><label for="draws"><b>Draw calls</b>: each draw's CPU cost,
the state it sent and its call site (about 1.7 µs a draw more)</label></div></div>
<div class="check" id="check-frame"><input type="checkbox" id="frame"><div><label for="frame"><b>One GPU frame, draw by draw</b>: each
draw's GPU time and pixels written, the NV2A pipeline panel</label>
<div class="more"><label for="frameWhich">which frame</label><input type="text" id="frameWhich" class="short">
<span class="note">a number from now, or after-trigger</span></div></div></div>
<div class="check" id="check-pictures"><input type="checkbox" id="pictures"><div><label for="pictures"><b>Frame replay</b>: a picture
of the screen after each draw of that frame (the frame takes far longer)</label></div></div>
<div class="check" id="check-allocations"><input type="checkbox" id="allocations"><div><label for="allocations"><b>Allocations</b>: each
heap allocation with its stack, to list what is never freed</label></div></div>
<div class="check" id="check-counters"><input type="checkbox" id="countersOn"><div><label for="countersOn"><b>Hardware
counters</b>: two Pentium III events counted in every span and function</label>
<div class="more"><select id="countersPreset"></select><input type="text" id="countersEvents" placeholder="EVENT,EVENT">
<span class="why" id="why-counters"></span></div></div></div>
</div>
<details id="longDetails"><summary>Long captures and hitches</summary>
<div class="checks">
<div class="check" id="check-trigger"><input type="checkbox" id="trigger"><div><label for="trigger"><b>Wait for a slow frame</b>: keep
recording until a frame takes longer than</label>
<div class="more"><input type="text" id="triggerFrameMs" class="short" placeholder="25"><span>ms, then</span>
<input type="text" id="afterFrames" class="short" placeholder="2"><span>frames more; give up after</span>
<input type="text" id="timeout" class="short" placeholder="30"><span>s</span></div></div></div>
<div class="check"><input type="checkbox" id="stream"><div><label for="stream"><b>Stream</b>: fetch events while the title runs,
for a capture longer than the ring</label></div></div>
<div class="check"><input type="checkbox" id="fromRing"><div><label for="fromRing"><b>Read the ring as it is</b>: take what a
frozen rolling buffer holds without recording again</label></div></div>
<div class="check"><input type="checkbox" id="keepRecording"><div><label for="keepRecording"><b>Keep recording</b>: leave the
title recording after the capture</label></div></div>
</div></details>
<details id="limitDetails"><summary>Limits: the capture fails when one is broken (for scripts and checks)</summary>
<div class="row"><label for="maxFrameMs">Longest frame (ms)</label><input type="text" id="maxFrameMs" class="short"></div>
<div class="row"><label for="p99Ms">99th-percentile frame (ms)</label><input type="text" id="p99Ms" class="short"></div>
<div class="row"><label for="maxOverBudget">Frames over budget, at most</label><input type="text" id="maxOverBudget" class="short"></div>
<div class="row"><label for="spanLimits">Spans, NAME=MS a line</label><textarea id="spanLimits" placeholder="level data=5"></textarea></div>
<div class="row"><label for="counterLimits">Counters, NAME=VALUE a line</label><textarea id="counterLimits"></textarea></div>
</details>
<details id="tuningDetails"><summary>Troubleshooting and tuning (rarely needed)</summary>
<div class="row"><label for="walkReport">Stack walk report (JSON file)</label><input type="text" id="walkReport"></div>
<div class="row"><label for="rawSamples">Raw sampler records (JSON file)</label><input type="text" id="rawSamples"></div>
<div class="row"><label for="sampleIdle">Sample every tick, idle too</label><input type="checkbox" id="sampleIdle"></div>
<div class="row"><label for="sampleDepth">Stack read by a sample (KB)</label><input type="text" id="sampleDepth" class="short" placeholder="16"></div>
<div class="row"><label for="sampleWords">Stack words a sample</label><input type="text" id="sampleWords" class="short"></div>
<div class="row"><label for="sampleScan">Words found further up</label><input type="text" id="sampleScan" class="short"></div>
<div class="row"><label for="frameDraws">Most draws in the GPU frame</label><input type="text" id="frameDraws" class="short" placeholder="8191"></div>
<div class="row"><label for="ringBytes">Ring size (bytes)</label><input type="text" id="ringBytes" class="short" placeholder="2097152"></div>
</details>
</div>
</section>

<section class="only-live">
<h2>Live</h2>
<div class="row"><label for="liveSeconds">Stop after (seconds)</label>
<div class="inline"><input type="text" id="liveSeconds" class="short"><span class="note">empty: until you press Pause or close the panel</span></div></div>
</section>

<section class="only-whatif">
<h2>Switches to measure</h2>
<div class="note gap">The scene must hold still while each switch is measured. The screen looks wrong on purpose.</div>
<div class="checks" id="switches"></div>
<div class="row"><label for="whatifFrames">Frames for each switch</label><input type="text" id="whatifFrames" class="short" placeholder="60"></div>
<div class="row"><label for="whatifSite">Only the draws from</label>
<div class="inline"><input type="text" id="whatifSite" placeholder="FILE:LINE, as main.cpp:288; empty: every draw"></div></div>
</section>

<section class="has-out">
<h2 id="outHeading">Where it goes</h2>
<div class="row"><label for="out" id="outLabel">Capture file</label>
<div class="inline"><input type="text" id="out"><button data-pick="out">Browse...</button></div></div>
</section>

<section>
<h2>Command</h2>
<pre id="command"></pre>
<ul class="problems" id="problems"></ul>
<div class="footer"><button class="primary" id="start">Start</button><button id="reset">Reset to defaults</button>
<span id="status"></span></div>
</section>

<script nonce="${key}">
const SHOWN_IN = ${JSON.stringify(SHOWN_IN)};
${FORM_SCRIPT}
</script>
</body>
</html>`;
}

// The form's script (plain JavaScript, no template literals inside).
const FORM_SCRIPT = String.raw`
const vscodeApi = acquireVsCodeApi();
const byId = function (id) { return document.getElementById(id); };
let settings = null;
let presets = {};
let switches = [];
let consoles = [];
let defaults = { symbols: '', out: '', outDir: '', kernelSymbols: '' };
let supports = null;
let problems = [];
let running = false;
const TEXT_FIELDS = ['symbols', 'kernelSymbols', 'seconds', 'sampleHz', 'frameWhich', 'triggerFrameMs', 'afterFrames', 'timeout',
    'maxFrameMs', 'p99Ms', 'maxOverBudget', 'spanLimits', 'counterLimits', 'walkReport', 'rawSamples', 'sampleDepth', 'sampleWords',
    'sampleScan', 'frameDraws', 'ringBytes', 'liveSeconds', 'whatifFrames', 'whatifSite', 'out'];
const BOX_FIELDS = ['samples', 'draws', 'frame', 'pictures', 'allocations', 'stream', 'fromRing', 'trigger', 'keepRecording',
    'sampleIdle'];

function presetRecords(name) {
    const entry = presets[name];
    return { samples: !!(entry && entry.samples), draws: !!(entry && entry.draws), frame: !!(entry && entry.frame),
        allocations: !!(entry && entry.allocations), counters: !!(entry && entry.counters), trigger: !!(entry && entry.triggerFrameMs) };
}

// The frame time a capture waits for with the field empty (hitchTriggerMs in profiler_options.ts).
function hitchTriggerMs(budget) {
    const match = /^\s*(\d+(?:\.\d+)?)\s*(ms|fps|hz)?\s*$/i.exec(budget || '');
    if (!match || Number(match[1]) <= 0)
        return 25;
    const milliseconds = (match[2] || 'ms').toLowerCase() === 'ms' ? Number(match[1]) : Math.round(100000 / Number(match[1])) / 100;
    return Math.floor(milliseconds * 1.5 + 0.5);
}

// The settings as the fields show them.
function read() {
    const next = Object.assign({}, settings);
    const chosen = document.querySelector('input[name=mode]:checked');
    next.mode = chosen ? chosen.value : 'capture';
    next.console = byId('console').value;
    for (const field of TEXT_FIELDS)
        next[field] = byId(field).value;
    for (const field of BOX_FIELDS)
        next[field] = byId(field).checked;
    next.preset = byId('preset').value;
    next.autoPreset = byId('autoPreset').value;
    const choice = byId('budgetChoice').value;
    next.budget = choice === 'other' ? byId('budget').value : choice;
    if (!byId('countersOn').checked)
        next.counters = '';
    else
        next.counters = byId('countersPreset').value === 'events' ? byId('countersEvents').value : byId('countersPreset').value;
    next.whatifSwitches = switches.map(function (entry) { return byId('switch-' + entry[0]); })
        .filter(function (box) { return box.checked; }).map(function (box) { return box.value; });
    return next;
}

// The fields from the settings.
function fill() {
    for (const box of document.querySelectorAll('input[name=mode]'))
        box.checked = box.value === settings.mode;
    for (const field of TEXT_FIELDS)
        byId(field).value = settings[field] || '';
    for (const field of BOX_FIELDS)
        byId(field).checked = !!settings[field];
    byId('preset').value = settings.preset;
    byId('autoPreset').value = settings.autoPreset;
    const known = ['', '60fps', '50fps', '30fps', '25fps'];
    if (known.indexOf(settings.budget) >= 0) {
        byId('budgetChoice').value = settings.budget;
        byId('budget').value = '';
    } else {
        byId('budgetChoice').value = 'other';
        byId('budget').value = settings.budget;
    }
    byId('countersOn').checked = !!settings.counters;
    const counter = (settings.counters || '').toLowerCase();
    if (!settings.counters || byId('countersPreset').querySelector('option[value="' + counter + '"]')) {
        byId('countersPreset').value = counter || 'cache';
        byId('countersEvents').value = '';
    } else {
        byId('countersPreset').value = 'events';
        byId('countersEvents').value = settings.counters;
    }
    for (const entry of switches)
        byId('switch-' + entry[0]).checked = settings.whatifSwitches.indexOf(entry[1]) >= 0;
    fillConsoles();
    shape();
}

function fillConsoles() {
    const select = byId('console');
    select.innerHTML = '';
    for (const entry of consoles) {
        const option = document.createElement('option');
        option.value = entry.id;
        option.textContent = entry.name + (entry.kind === 'xemu' ? ' (xemu)' : '') + (entry.address ? '  ' + entry.address : '');
        select.appendChild(option);
    }
    if (consoles.length === 0) {
        const option = document.createElement('option');
        option.value = '';
        option.textContent = 'No console found: start xemu or add a console in the XODK Consoles view';
        select.appendChild(option);
    }
    select.value = settings.console;
    if (select.value !== settings.console && consoles.length > 0)
        select.value = consoles[0].id;
}

// Shows the sections and fields that apply to the chosen run, and locks what the question records already.
function shape() {
    const mode = settings.mode;
    for (const box of document.querySelectorAll('.mode'))
        box.classList.toggle('chosen', box.getAttribute('data-mode') === mode);
    const show = function (selector, on) {
        for (const element of document.querySelectorAll(selector))
            element.classList.toggle('hidden', !on);
    };
    for (const name of Object.keys(SHOWN_IN))
        show('.' + name, SHOWN_IN[name].indexOf(mode) >= 0);
    byId('outHeading').textContent = mode === 'auto' ? 'Where they go' : 'Where it goes';
    byId('outLabel').textContent = mode === 'auto' ? 'Captures folder' : mode === 'live' ? 'Pause\'s capture file' : 'Capture file';
    byId('out').placeholder = mode === 'auto' ? (defaults.outDir || 'build/profiles') : (defaults.out || 'build/profiles/...xprof');
    byId('symbols').placeholder = defaults.symbols ? defaults.symbols + ' (the newest build)' : 'the title\'s build/bin/main.exe';
    byId('kernelSymbols').placeholder = defaults.kernelSymbols || 'none';
    byId('budget').classList.toggle('hidden', byId('budgetChoice').value !== 'other');
    const preset = presets[mode === 'auto' ? settings.autoPreset : settings.preset];
    byId('presetNote').textContent = preset ? preset.question : 'Choose each option yourself below.';
    const autoPreset = presets[settings.autoPreset];
    byId('autoPresetNote').textContent = (autoPreset ? autoPreset.question + ' ' : '') + (settings.autoPreset === 'quick'
        ? 'Its verdict then picks one follow-up capture.' : 'Only a Quick look first capture takes a follow-up.');
    byId('secondsNote').textContent = preset ? 'empty: ' + preset.seconds + ' s' : 'empty: 5 s';
    if (mode === 'auto')
        byId('secondsNote').textContent += ' for the first capture; the follow-up keeps its own length';
    const implied = presetRecords(settings.preset);
    for (const name of ['samples', 'draws', 'frame', 'allocations', 'trigger']) {
        const box = byId(name);
        box.disabled = implied[name];
        if (implied[name])
            box.checked = true;
        byId('check-' + name).classList.toggle('locked', implied[name]);
    }
    byId('countersOn').disabled = implied.counters;
    if (implied.counters)
        byId('countersOn').checked = true;
    byId('check-counters').classList.toggle('locked', implied.counters);
    byId('frameWhich').placeholder = preset && preset.frame ? preset.frame : '1';
    byId('triggerFrameMs').placeholder = String(hitchTriggerMs(settings.budget));
    byId('countersEvents').classList.toggle('hidden', byId('countersPreset').value !== 'events');
    // What this console's debugger cannot do.
    const noSamples = supports && supports.sample === false;
    const noCounters = supports && supports.pmc === false;
    byId('why-samples').textContent = noSamples ? 'Unavailable: this console\'s OXOS debugger has no CPU samples (oxos_gdb 1.2.3 or later)' : '';
    byId('why-counters').textContent = noCounters ? 'Unavailable: no usable hardware counters on this console' : '';
    byId('check-samples').classList.toggle('off', !!noSamples);
    byId('check-counters').classList.toggle('off', !!noCounters);
    const target = consoles.find(function (entry) { return entry.id === settings.console; });
    byId('consoleNote').textContent = target && target.problem ? target.problem : '';
    byId('consoleNote').className = target && target.problem ? 'why' : 'note';
    const blocked = !target || !!target.problem || (mode === 'capture' && ((settings.samples || implied.samples) && noSamples ||
        (settings.counters || implied.counters) && noCounters));
    byId('start').disabled = running || problems.length > 0 || blocked;
    byId('start').textContent = mode === 'live' ? 'Start following' : mode === 'whatif' ? 'Start measuring' : 'Start';
}

function changed() {
    const before = settings.preset;
    settings = read();
    if (settings.preset !== before) {
        // What the old question recorded is not kept as if it had been ticked by hand.
        const implied = presetRecords(before);
        for (const name of ['samples', 'draws', 'frame', 'allocations', 'trigger']) {
            if (implied[name]) {
                byId(name).checked = false;
                settings[name] = false;
            }
        }
        if (implied.counters) {
            byId('countersOn').checked = false;
            settings.counters = '';
        }
    }
    shape();
    vscodeApi.postMessage({ type: 'change', settings: settings });
}

document.addEventListener('input', function (event) {
    if (event.target && event.target.id !== undefined)
        changed();
});
document.addEventListener('change', function () { changed(); });
byId('refresh').addEventListener('click', function () { vscodeApi.postMessage({ type: 'refresh' }); });
for (const button of document.querySelectorAll('button[data-pick]')) {
    button.addEventListener('click', function () {
        const field = button.getAttribute('data-pick');
        vscodeApi.postMessage({ type: 'pick', field: field === 'out' && settings.mode === 'auto' ? 'outDir' : field,
            current: byId(field).value });
    });
}
byId('reset').addEventListener('click', function () {
    const keep = settings.console;
    settings = JSON.parse(JSON.stringify(window.defaultSettings));
    settings.console = keep;
    fill();
    changed();
});
byId('start').addEventListener('click', function () {
    settings = read();
    running = true;
    shape();
    vscodeApi.postMessage({ type: 'start', settings: settings });
});

window.addEventListener('message', function (event) {
    const message = event.data;
    if (message.type === 'init') {
        settings = message.settings;
        window.defaultSettings = message.defaultSettings;
        presets = message.presets;
        switches = message.switches;
        consoles = message.consoles;
        const presetSelect = byId('preset');
        const autoSelect = byId('autoPreset');
        for (const name of Object.keys(presets)) {
            for (const select of [presetSelect, autoSelect]) {
                const option = document.createElement('option');
                option.value = name;
                option.textContent = presets[name].label + ' (' + presets[name].seconds + ' s)';
                select.appendChild(option);
            }
        }
        const custom = document.createElement('option');
        custom.value = 'custom';
        custom.textContent = 'Custom: choose the options below';
        presetSelect.appendChild(custom);
        const counterSelect = byId('countersPreset');
        for (const name of message.counterPresets) {
            const option = document.createElement('option');
            option.value = name;
            option.textContent = name;
            counterSelect.appendChild(option);
        }
        const events = document.createElement('option');
        events.value = 'events';
        events.textContent = 'two events...';
        counterSelect.appendChild(events);
        const box = byId('switches');
        for (const entry of switches) {
            const label = document.createElement('label');
            label.className = 'check';
            const input = document.createElement('input');
            input.type = 'checkbox';
            input.id = 'switch-' + entry[0];
            input.value = entry[1];
            label.appendChild(input);
            const text = document.createElement('span');
            text.textContent = entry[0] + ' ' + entry[2];
            label.appendChild(text);
            box.appendChild(label);
        }
        fill();
    } else if (message.type === 'consoles') {
        consoles = message.consoles;
        fillConsoles();
        changed();
    } else if (message.type === 'select') {
        byId('console').value = message.console;
        changed();
    } else if (message.type === 'defaults') {
        defaults = message.defaults;
        shape();
    } else if (message.type === 'features') {
        if (message.console === settings.console) {
            supports = message.supports;
            shape();
        }
    } else if (message.type === 'preview') {
        byId('command').textContent = message.command;
        problems = message.problems || [];
        const list = byId('problems');
        list.innerHTML = '';
        for (const problem of problems) {
            const item = document.createElement('li');
            item.textContent = problem;
            list.appendChild(item);
        }
        shape();
    } else if (message.type === 'picked') {
        byId(message.field === 'outDir' ? 'out' : message.field).value = message.value;
        changed();
    } else if (message.type === 'running') {
        byId('status').textContent = message.text;
        byId('status').className = '';
    } else if (message.type === 'finished') {
        running = false;
        byId('status').textContent = message.error ? 'Failed: ' + message.error : 'Done.';
        byId('status').className = message.error ? 'error' : '';
        shape();
    }
});
vscodeApi.postMessage({ type: 'ready' });
`;
