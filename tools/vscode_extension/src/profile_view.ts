// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profile view: a read-only editor for `xodk profile capture`'s .xprof files. The extension turns the capture into a
// model (profile_model.ts) and sends it to the view's page, which draws it on a canvas with its own script: a timeline of
// the frames, the GPU's time for each, each thread's spans and waits, counters and marks (wheel to zoom, drag to pan,
// double-click to see it all, hover for an item), and tables of the slowest frames (click to go to one), spans by self
// time, waits, the GPU's passes and counters. Colours are VS Code's theme's.

import { spawn } from 'child_process';
import * as fs from 'fs';
import * as path from 'path';
import * as vscode from 'vscode';
import { pythonCommand } from './host';
import { buildModel, compareFlameSelf, compareModels, parseCapture, ProfileModel, spanDurationHistogram, summarizeRange } from './profile_model';

export const PROFILE_VIEW_TYPE = 'xodk.profile';

// Python for the xodk tool, as this PC names it or the xodk.pythonPath setting does.
function python(): string {
    return pythonCommand(process.platform, vscode.workspace.getConfiguration('xodk').get<string>('pythonPath', ''));
}

class ProfileDocument implements vscode.CustomDocument {
    constructor(readonly uri: vscode.Uri, readonly model: ProfileModel | undefined, readonly problem: string | undefined) {}

    dispose(): void {
        // Nothing held.
    }
}

export class ProfileEditorProvider implements vscode.CustomReadonlyEditorProvider<ProfileDocument> {
    constructor(private readonly toolPath?: string) {}

    openCustomDocument(uri: vscode.Uri): ProfileDocument {
        try {
            return new ProfileDocument(uri, buildModel(parseCapture(fs.readFileSync(uri.fsPath, 'utf8'))), undefined);
        } catch (error) {
            return new ProfileDocument(uri, undefined, error instanceof Error ? error.message : String(error));
        }
    }

    resolveCustomEditor(document: ProfileDocument, panel: vscode.WebviewPanel): void {
        panel.webview.options = { enableScripts: true };
        panel.webview.html = page(panel.webview);
        // One rules table in the tool: the report's JSON summary carries the verdict and findings, against the
        // budget chosen in the view when there is one (else the capture's own).
        const runReport = (budgetMs: number | undefined) => {
            if (!this.toolPath || !document.model)
                return;
            const args = ['-I', this.toolPath, 'profile', 'report', document.uri.fsPath, '--json', '--summary'];
            if (budgetMs !== undefined)
                args.push('--budget-ms', String(budgetMs));
            const child = spawn(python(), args, { windowsHide: true });
            let stdout = '';
            child.stdout.on('data', (data: Buffer) => { stdout += data.toString(); });
            child.on('close', (code) => {
                if (code !== 0)
                    return;
                try {
                    void panel.webview.postMessage({ type: 'reportSummary', data: JSON.parse(stdout) });
                } catch {
                    // The model's tables are still shown without the summary.
                }
            });
            child.on('error', () => {});
        };
        panel.webview.onDidReceiveMessage(async (message: { type: string; site?: string; budgetMs?: number }) => {
            if (message.type === 'source' && message.site) {
                await openSource(message.site, document.model?.titleFolder ?? '');
            } else if (message.type === 'ready') {
                void panel.webview.postMessage({ type: 'model', model: document.model, problem: document.problem });
                runReport(undefined);
            } else if (message.type === 'budget' && typeof message.budgetMs === 'number' && message.budgetMs > 0) {
                // The budget chosen in the view: the verdict and findings again, from the report run with it.
                runReport(message.budgetMs);
            } else if (message.type === 'compare' && document.model) {
                // Another capture, its measures beside this one's (compareModels, as `xodk profile compare`).
                const picked = await vscode.window.showOpenDialog({ canSelectMany: false, filters: { 'XODK profile': ['xprof'] },
                    defaultUri: vscode.Uri.file(path.dirname(document.uri.fsPath)), title: 'XODK: compare with' });
                if (!picked || picked.length === 0) {
                    return;
                }
                try {
                    const other = buildModel(parseCapture(fs.readFileSync(picked[0].fsPath, 'utf8')));
                    void panel.webview.postMessage({ type: 'comparison', file: path.basename(picked[0].fsPath),
                        openFile: path.basename(document.uri.fsPath),
                        rows: compareModels(document.model, other), flameDiff: compareFlameSelf(document.model, other) });
                } catch (error) {
                    const why = error instanceof Error ? error.message : String(error);
                    void vscode.window.showErrorMessage(`XODK: ${path.basename(picked[0].fsPath)} cannot be compared (${why})`);
                }
            } else if (message.type === 'range' && document.model) {
                const start = Number((message as { start?: number }).start), end = Number((message as { end?: number }).end);
                const id = Number((message as { id?: number }).id);
                void panel.webview.postMessage({ type: 'rangeSummary', id, summary: summarizeRange(document.model, start, end) });
            } else if (message.type === 'spanHistogram' && document.model) {
                const details = message as { id?: number; name?: string; start?: number; end?: number };
                if (details.name) {
                    const stats = spanDurationHistogram(document.model, details.name, details.start ?? -Infinity, details.end ?? Infinity);
                    void panel.webview.postMessage({ type: 'spanStats', id: details.id, name: details.name, stats });
                }
            } else if (message.type === 'disassemble' && document.model) {
                const details = message as { id?: number; functionName?: string };
                if (!details.functionName)
                    return;
                const id = details.id;
                if (!this.toolPath) {
                    void panel.webview.postMessage({ type: 'disassembly', id, error: 'the extension has no xodk tool path' });
                    return;
                }
                const child = spawn(python(), ['-I', this.toolPath, 'profile', 'disassemble', document.uri.fsPath, '--function',
                    details.functionName, '--json'], { windowsHide: true });
                let stdout = '', stderr = '';
                child.stdout.on('data', (data: Buffer) => { stdout += data.toString(); });
                child.stderr.on('data', (data: Buffer) => { stderr += data.toString(); });
                child.on('close', (code) => {
                    if (code === 0) {
                        try {
                            void panel.webview.postMessage({ type: 'disassembly', id, data: JSON.parse(stdout) });
                            return;
                        } catch (error) {
                            stderr = error instanceof Error ? error.message : String(error);
                        }
                    }
                    const why = (stdout + stderr).split('\n').map((line) => line.trim()).filter((line) => line.startsWith('xodk: error:')).pop()
                        ?? (stderr.trim().split('\n').pop() || 'disassembly failed');
                    void panel.webview.postMessage({ type: 'disassembly', id, error: why.replace(/^xodk: error: /, '') });
                });
            }
        });
    }
}

export interface LiveProfileOptions {
    debuggerAddress: string;
    symbols: string;
    out: string;      // where Pause's capture is written
    tool: string;     // the extension's copy of xodk.py
    cwd: string;
    env: Record<string, string>;
    title: string;
    extra?: string[];         // more `xodk profile live` options from the Profiler form: --budget, --seconds
    captureExtra?: string[];  // more options for Pause's capture: --kernel-symbols, --budget
}

// The live view (the Profiler form's Live run): runs `xodk profile live --json-lines` for the title on a console and draws its frame
// summaries in a rolling graph with the budget line. Pause stops the live stream and takes a normal capture of what
// the ring holds (--from-ring), opening it in the profile view.
export function openLiveProfile(options: LiveProfileOptions): void {
    const panel = vscode.window.createWebviewPanel('xodk.profileLive', `XODK Profile live: ${options.title}`,
        vscode.ViewColumn.Active, { enableScripts: true, retainContextWhenHidden: true });
    panel.webview.options = { enableScripts: true };
    panel.webview.html = livePage(panel.webview);
    let ready = false;
    const queued: object[] = [];
    const post = (message: object) => {
        if (ready)
            void panel.webview.postMessage(message);
        else
            queued.push(message);
    };
    const spawnTool = (args: string[]) => spawn(python(), ['-I', options.tool, ...args],
        { cwd: options.cwd, env: { ...process.env, ...options.env }, windowsHide: true });
    const live = spawnTool(['profile', 'live', options.debuggerAddress, '--symbols', options.symbols, '--json-lines',
        ...(options.extra ?? [])]);
    let liveText = '';
    let liveBuffer = '';
    const takeLines = (text: string, final: boolean) => {
        liveBuffer += text;
        const lines = liveBuffer.split('\n');
        liveBuffer = final ? '' : lines.pop() ?? '';
        for (const line of lines) {
            if (!line.trim())
                continue;
            try {
                post(JSON.parse(line) as object);
            } catch {
                liveText += line + '\n';
            }
        }
    };
    live.stdout.on('data', (data: Buffer) => takeLines(data.toString(), false));
    live.stderr.on('data', (data: Buffer) => {
        liveText += data.toString();
    });
    let pausing = false;
    live.on('close', (code) => {
        takeLines('', true);
        if (!pausing)
            post({ type: 'ended', code, error: code === 0 ? '' : liveText.trim().split('\n').pop() ?? '' });
    });
    const stopLive = (): Promise<void> => new Promise((resolve) => {
        if (live.exitCode !== null || live.killed) {
            resolve();
            return;
        }
        const timer = setTimeout(() => live.kill('SIGKILL'), 4000);
        live.once('close', () => {
            clearTimeout(timer);
            resolve();
        });
        // The tool ends a live capture at a `stop` line on its standard input, and detaches from the debugger as it
        // does: Windows has no signal that asks, and ending the process there would leave the debugger attached.
        live.stdin.write('stop\n');
        if (process.platform !== 'win32') {
            live.kill('SIGINT');
        }
    });
    const runCapture = (): Promise<{ code: number; output: string }> => new Promise((resolve) => {
        const capture = spawnTool(['profile', 'capture', options.debuggerAddress, '--from-ring', '--symbols', options.symbols,
            '--out', options.out, ...(options.captureExtra ?? [])]);
        let output = '';
        capture.stdout.on('data', (data: Buffer) => {
            output += data.toString();
        });
        capture.stderr.on('data', (data: Buffer) => {
            output += data.toString();
        });
        const timer = setTimeout(() => capture.kill('SIGKILL'), 120000);
        capture.on('error', (error) => {
            clearTimeout(timer);
            resolve({ code: -1, output: output + String(error) });
        });
        capture.on('close', (code) => {
            clearTimeout(timer);
            resolve({ code: code ?? -1, output });
        });
    });
    panel.webview.onDidReceiveMessage(async (message: { type: string }) => {
        if (message.type === 'ready') {
            ready = true;
            for (const queuedMessage of queued.splice(0))
                void panel.webview.postMessage(queuedMessage);
        } else if (message.type === 'pause' && !pausing) {
            pausing = true;
            post({ type: 'paused' });
            await stopLive();
            const result = await runCapture();
            if (result.code !== 0 || !fs.existsSync(options.out)) {
                const error = result.output.split('\n').reverse().find((line) => line.startsWith('xodk: error: '))
                    ?.slice('xodk: error: '.length) ?? 'no capture written';
                post({ type: 'error', message: error });
                pausing = false;
                return;
            }
            await vscode.commands.executeCommand('vscode.openWith', vscode.Uri.file(options.out), PROFILE_VIEW_TYPE);
            panel.dispose();
        }
    });
    panel.onDidDispose(() => {
        void stopLive();
    });
}

export interface WhatIfOptions {
    debuggerAddress: string;
    symbols: string;
    tool: string;
    cwd: string;
    env: Record<string, string>;
    title: string;
    // From the Profiler form: the switches, frames and call site to start with, measured at once.
    initial?: { switches: string[]; frames: number; site: string };
}

// The What-if panel: picks switches, a call site and a frame count, runs `xodk profile whatif --json` and shows the
// table of GPU, CPU and frame times before and after each switch, with the spread and the conclusion.
export function openWhatIfProfile(options: WhatIfOptions): void {
    const panel = vscode.window.createWebviewPanel('xodk.profileWhatIf', `XODK What-if: ${options.title}`,
        vscode.ViewColumn.Active, { enableScripts: true, retainContextWhenHidden: true });
    panel.webview.options = { enableScripts: true };
    panel.webview.html = whatIfPage(panel.webview);
    let running: ReturnType<typeof spawn> | undefined;
    const killRunning = () => {
        if (running && running.exitCode === null && !running.killed) {
            running.kill('SIGKILL');
        }
        running = undefined;
    };
    panel.webview.onDidReceiveMessage(async (message: { type: string; switches?: string[]; frames?: number; site?: string }) => {
        if (message.type === 'ready' && options.initial) {
            void panel.webview.postMessage({ type: 'init', ...options.initial });
            return;
        }
        if (message.type !== 'run') {
            return;
        }
        killRunning();
        const frames = Math.max(1, Math.round(Number(message.frames) || 60));
        const switches = (message.switches || []).filter((word) => typeof word === 'string' && word.length > 0);
        const args = ['profile', 'whatif', options.debuggerAddress, '--symbols', options.symbols, '--frames', String(frames), '--json'];
        if (message.site && message.site.trim()) {
            args.push('--site', message.site.trim());
        }
        args.push(...switches);
        const child = spawn(python(), ['-I', options.tool, ...args], { cwd: options.cwd, env: { ...process.env, ...options.env }, windowsHide: true });
        running = child;
        let stdout = '', stderr = '';
        const timer = setTimeout(() => child.kill('SIGKILL'), 600000);
        child.stdout.on('data', (data: Buffer) => { stdout += data.toString(); });
        child.stderr.on('data', (data: Buffer) => { stderr += data.toString(); });
        child.on('error', (error) => {
            clearTimeout(timer);
            if (running === child) {
                running = undefined;
                void panel.webview.postMessage({ type: 'error', message: String(error) });
            }
        });
        child.on('close', (code) => {
            clearTimeout(timer);
            if (running !== child) {
                return;
            }
            running = undefined;
            if (code === 0) {
                const line = stdout.trim().split('\n').reverse().find((text) => text.trim().startsWith('{'));
                try {
                    void panel.webview.postMessage({ type: 'result', data: JSON.parse(line || stdout) });
                    return;
                } catch (error) {
                    const why = error instanceof Error ? error.message : String(error);
                    void panel.webview.postMessage({ type: 'error', message: why });
                    return;
                }
            }
            const why = (stdout + '\n' + stderr).split('\n').map((text) => text.trim())
                .filter((text) => text.startsWith('xodk: error:')).pop()
                ?? (stderr.trim().split('\n').pop() || stdout.trim().split('\n').pop() || 'what-if failed');
            void panel.webview.postMessage({ type: 'error', message: why.replace(/^xodk: error: /, '') });
        });
    });
    panel.onDidDispose(() => {
        killRunning();
    });
}

// The What-if panel's page: switch checkboxes, the call site and frame count, Run, and the table.
function whatIfPage(webview: vscode.Webview): string {
    const key = nonce();
    return `<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'nonce-${key}'; script-src 'nonce-${key}';">
<style nonce="${key}">
body { margin: 0; padding: 0; color: var(--vscode-foreground); background: var(--vscode-editor-background);
       font-family: var(--vscode-font-family); font-size: var(--vscode-font-size); }
header { padding: 8px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
header h1 { font-size: 1.2em; margin: 0 0 4px 0; }
.note { opacity: 0.85; margin: 4px 0; }
.controls { margin-top: 6px; display: flex; gap: 10px; align-items: center; flex-wrap: wrap; }
.controls label { display: inline-flex; gap: 4px; align-items: center; }
.controls input[type=number] { width: 64px; }
.controls input[type=text] { width: 220px; }
.controls input { padding: 2px 6px; color: var(--vscode-input-foreground); background: var(--vscode-input-background);
                  border: 1px solid var(--vscode-input-border, var(--vscode-panel-border)); }
.controls button { padding: 2px 10px; color: var(--vscode-button-foreground); background: var(--vscode-button-background); border: none; cursor: pointer; }
.controls button:hover { background: var(--vscode-button-hoverBackground); }
.controls button:disabled { opacity: 0.5; cursor: default; }
#switches { padding: 8px 12px; display: flex; gap: 14px; flex-wrap: wrap; border-bottom: 1px solid var(--vscode-panel-border); }
#result { padding: 8px 12px; }
#result h2 { font-size: 1.05em; margin: 0 0 6px 0; }
#result table { border-collapse: collapse; width: 100%; }
#result th, #result td { text-align: left; padding: 4px 8px; border-bottom: 1px solid var(--vscode-panel-border); vertical-align: top; }
#result th { font-weight: 600; }
#result td.switch small { display: block; opacity: 0.75; }
#result td.saves { color: var(--vscode-charts-green); }
#result td.costs { color: var(--vscode-charts-red); }
#result td.muted { opacity: 0.75; }
#status { opacity: 0.9; }
.error { color: var(--vscode-errorForeground, var(--vscode-charts-red)); }
</style>
</head>
<body>
<header><h1 id="heading">What-if</h1>
<div class="note">The scene must hold still while a switch is measured; pictures are wrong on purpose.</div>
<div class="controls">
<label>frames <input id="frames" type="number" min="1" value="60"></label>
<label>site <input id="site" type="text" placeholder="FILE:LINE (every draw when empty)"></label>
<button id="run">Run what-if</button>
<span id="status">idle</span>
</div></header>
<section id="switches"></section>
<section id="result"></section>
<script nonce="${key}">
${WHATIF_SCRIPT}
</script>
</body>
</html>`;
}

// The What-if panel's script (plain JavaScript, no template literals inside).
const WHATIF_SCRIPT = String.raw`
const vscodeApi = acquireVsCodeApi();
const SWITCHES = [
    ['W1', 'one-pixel-scissor', 'one-pixel scissor', 'what is left is vertex work and state; the drop is fill'],
    ['W2', 'tiny-textures', 'tiny textures', 'the drop is texture memory traffic'],
    ['W3', 'one-combiner-stage', 'one combiner stage', 'the drop is combiner work'],
    ['W4', 'anisotropy-off', 'anisotropy off', 'the drop is anisotropic filtering'],
    ['W5', 'nearest-filtering', 'nearest filtering', 'the change compares filter cost; a rise shows mipmaps were helping'],
    ['W6', 'depth-culling-off', 'depth culling off', 'the rise is what Z-cull saves'],
    ['W7', 'skip-draws', 'skip draws', 'the drop is that call site\'s whole GPU and CPU cost'],
    ['W8', 'blending-off', 'blending off', 'the drop is the cost of reading the colour buffer back'],
];
const runButton = document.getElementById('run');
const statusLine = document.getElementById('status');
const resultBox = document.getElementById('result');
const switchBox = document.getElementById('switches');

for (const entry of SWITCHES) {
    const label = document.createElement('label');
    label.title = entry[3];
    const box = document.createElement('input');
    box.type = 'checkbox';
    box.value = entry[1];
    box.checked = true;
    box.id = 'switch-' + entry[0];
    label.appendChild(box);
    label.appendChild(document.createTextNode(' ' + entry[0] + ' ' + entry[2]));
    switchBox.appendChild(label);
}

function escapeText(text) {
    return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}

function statText(stat) {
    if (!stat)
        return '-';
    return stat.mean.toFixed(2) + '±' + stat.spread.toFixed(2);
}

function renderResult(data) {
    const frames = data.frames || 0;
    const site = data.site || {};
    let where = site.label || 'every draw';
    if (site.address)
        where += ' (0x' + Number(site.address).toString(16).padStart(8, '0') + ')';
    let html = '<h2>' + frames + ' frames a measurement, ' + escapeText(where) + '</h2>';
    if (!data.gpuAvailable) {
        html += '<p class="note">GPU time is 0 in these frames (xemu\'s fixed time stamp, or the title has no GPU timer): no GPU conclusion can be drawn.</p>';
    }
    html += '<table><tr><th>switch</th><th>GPU ms baseline -> switch</th><th>Δ GPU</th><th>CPU ms baseline -> switch</th>' +
        '<th>frame ms baseline -> switch</th><th>conclusion</th></tr>';
    for (const sw of data.switches || []) {
        const base = sw.baseline, after = sw.switched;
        const delta = sw.delta ? sw.delta.gpuMs : 0;
        let deltaClass = 'muted';
        if (sw.conclusion) {
            deltaClass = delta < 0 ? 'saves' : 'costs';
        }
        const deltaText = Math.abs(delta) < 0.005 ? '0.00' : (delta > 0 ? '+' : '') + delta.toFixed(2);
        const conclusion = sw.conclusion || ('no conclusion: ' + (sw.reason || 'within the baseline spread'));
        html += '<tr><td class="switch"><b>' + escapeText(sw.id) + '</b> ' + escapeText(sw.name) + '<small>' + escapeText(sw.does || '') +
            '</small></td><td>' + statText(base.gpuMs) + ' -&gt; ' + statText(after.gpuMs) + '</td><td class="' + deltaClass + '">' + deltaText +
            '</td><td>' + statText(base.cpuMs) + ' -&gt; ' + statText(after.cpuMs) + '</td><td>' + statText(base.frameMs) + ' -&gt; ' +
            statText(after.frameMs) + '</td><td class="' + deltaClass + '">' + escapeText(conclusion) + '</td></tr>';
    }
    html += '</table>';
    resultBox.innerHTML = html;
}

runButton.addEventListener('click', function () {
    const switches = SWITCHES.map(function (entry) { return document.getElementById('switch-' + entry[0]); })
        .filter(function (box) { return box.checked; }).map(function (box) { return box.value; });
    if (switches.length === 0) {
        statusLine.textContent = 'pick at least one switch';
        return;
    }
    runButton.disabled = true;
    statusLine.textContent = 'measuring...';
    statusLine.className = '';
    resultBox.innerHTML = '';
    vscodeApi.postMessage({ type: 'run', switches: switches, frames: Number(document.getElementById('frames').value),
        site: document.getElementById('site').value });
});

window.addEventListener('message', function (event) {
    const message = event.data;
    if (message.type === 'init') {
        // The Profiler form's choices: tick its switches, fill the frames and the site, and measure.
        for (const entry of SWITCHES)
            document.getElementById('switch-' + entry[0]).checked = (message.switches || []).indexOf(entry[1]) >= 0;
        document.getElementById('frames').value = String(message.frames || 60);
        document.getElementById('site').value = message.site || '';
        runButton.click();
    } else if (message.type === 'result') {
        runButton.disabled = false;
        statusLine.textContent = 'done';
        renderResult(message.data || {});
    } else if (message.type === 'error') {
        runButton.disabled = false;
        statusLine.textContent = 'failed: ' + (message.message || 'unknown');
        statusLine.className = 'error';
        resultBox.innerHTML = '';
    }
});
vscodeApi.postMessage({ type: 'ready' });
`;

// The live view's page: a rolling frame graph with the budget line and the spans that ended in the last second.
function livePage(webview: vscode.Webview): string {
    const key = nonce();
    return `<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'nonce-${key}'; script-src 'nonce-${key}';">
<style nonce="${key}">
body { margin: 0; padding: 0; color: var(--vscode-foreground); background: var(--vscode-editor-background);
       font-family: var(--vscode-font-family); font-size: var(--vscode-font-size); }
header { padding: 8px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
header h1 { font-size: 1.2em; margin: 0 0 4px 0; }
.chips { margin: 2px 0 4px 0; opacity: 0.9; min-height: 1.2em; }
.controls { margin-top: 6px; display: flex; gap: 10px; align-items: center; }
.controls button { padding: 2px 10px; color: var(--vscode-button-foreground); background: var(--vscode-button-background); border: none; cursor: pointer; }
.controls button:hover { background: var(--vscode-button-hoverBackground); }
.controls button:disabled { opacity: 0.5; cursor: default; }
#graph { padding: 8px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#graph canvas { display: block; width: 100%; height: 220px; }
#spans { padding: 8px 12px; }
#spans h2 { font-size: 1em; margin: 0 0 4px 0; }
#liveSpans { opacity: 0.9; }
</style>
</head>
<body>
<header><h1 id="liveHeading">Profile live</h1><div class="chips" id="liveChips"></div>
<div class="controls"><button id="livePause">Pause and capture</button><span id="liveStatus">starting...</span></div></header>
<div id="graph"><canvas id="liveCanvas"></canvas></div>
<section id="spans"><h2>Spans (last second)</h2><div id="liveSpans">(waiting)</div></section>
<script nonce="${key}">
${LIVE_SCRIPT}
</script>
</body>
</html>`;
}

// The live page's script (plain JavaScript, no template literals inside).
const LIVE_SCRIPT = String.raw`
const vscodeApi = acquireVsCodeApi();
const canvas = document.getElementById('liveCanvas');
const statusLine = document.getElementById('liveStatus');
const pauseButton = document.getElementById('livePause');
const live = { title: '', console: '', budgetMs: 16.7, frames: [] };
let drawPending = false;

function themeColor(name, fallback) {
    const value = getComputedStyle(document.body).getPropertyValue(name).trim();
    return value || fallback;
}

function milliseconds(value) {
    return value >= 100 ? value.toFixed(0) + ' ms' : value >= 10 ? value.toFixed(1) + ' ms' : value.toFixed(2) + ' ms';
}

function drawLive() {
    const width = canvas.clientWidth;
    if (width === 0)
        return;
    const ratio = window.devicePixelRatio || 1;
    const height = 220;
    canvas.width = Math.floor(width * ratio);
    canvas.height = Math.floor(height * ratio);
    const context = canvas.getContext('2d');
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.clearRect(0, 0, width, height);
    const foreground = themeColor('--vscode-foreground', '#ccc');
    const border = themeColor('--vscode-panel-border', '#444');
    const good = themeColor('--vscode-charts-green', '#89d185');
    const late = themeColor('--vscode-charts-yellow', '#cca700');
    const slow = themeColor('--vscode-charts-red', '#f14c4c');
    const left = 54, right = 12, top = 12, bottom = 22;
    const plotWidth = Math.max(width - left - right, 10);
    const plotHeight = height - top - bottom;
    const budget = live.budgetMs || 16.7;
    let maxMs = budget * 1.5;
    for (const frame of live.frames)
        maxMs = Math.max(maxMs, frame.milliseconds);
    const y = function (value) { return top + plotHeight - Math.min(value / maxMs, 1) * plotHeight; };
    context.font = '11px ' + getComputedStyle(document.body).fontFamily;
    context.textBaseline = 'middle';
    context.strokeStyle = border;
    context.lineWidth = 1;
    context.beginPath();
    context.moveTo(left, top + plotHeight);
    context.lineTo(left + plotWidth, top + plotHeight);
    context.stroke();
    context.strokeStyle = good;
    context.setLineDash([4, 4]);
    context.beginPath();
    context.moveTo(left, y(budget));
    context.lineTo(left + plotWidth, y(budget));
    context.stroke();
    context.setLineDash([]);
    context.fillStyle = foreground;
    context.fillText('budget ' + milliseconds(budget), 4, y(budget));
    context.fillText(milliseconds(maxMs), 4, top + 4);
    if (live.frames.length === 0) {
        context.fillText('waiting for frames...', left + 8, top + plotHeight / 2);
        return;
    }
    const barWidth = Math.max(plotWidth / 240, 1);
    const startX = left + plotWidth - live.frames.length * barWidth;
    for (let index = 0; index < live.frames.length; index++) {
        const frame = live.frames[index];
        const x = startX + index * barWidth;
        context.fillStyle = frame.milliseconds <= budget * 1.03 ? good : frame.milliseconds <= budget * 2.04 ? late : slow;
        const barTop = y(frame.milliseconds);
        context.fillRect(x, barTop, Math.max(barWidth - 1, 1), top + plotHeight - barTop);
    }
    const shown = live.frames;
    const average = shown.reduce(function (sum, frame) { return sum + frame.milliseconds; }, 0) / shown.length;
    const last = shown[shown.length - 1];
    document.getElementById('liveChips').textContent = 'last ' + milliseconds(last.milliseconds) + ' · average ' + milliseconds(average) +
        ' · wait ' + milliseconds(last.waitMilliseconds) + ' · GPU ' + milliseconds(last.gpuMilliseconds) + ' · ' + last.draws +
        ' draws · ' + (last.freeMemory / 1024).toFixed(0) + ' KB free';
}

window.addEventListener('message', function (event) {
    const message = event.data;
    if (message.type === 'start') {
        live.title = message.title || 'Profile live';
        live.console = message.console || '';
        live.budgetMs = message.budgetMs || 16.7;
        document.getElementById('liveHeading').textContent = (live.title || 'Profile') + (live.console ? ' on ' + live.console : '') + ' (live)';
        statusLine.textContent = 'recording live';
        drawLive();
    } else if (message.type === 'budget') {
        // The title set its own budget (SetFrameBudget): the budget line and the frame colours follow it.
        live.budgetMs = message.budgetMs || live.budgetMs;
        drawLive();
    } else if (message.type === 'frame') {
        live.frames.push(message);
        if (live.frames.length > 240)
            live.frames.splice(0, live.frames.length - 240);
        if (!drawPending) {
            drawPending = true;
            requestAnimationFrame(function () { drawPending = false; drawLive(); });
        }
    } else if (message.type === 'spans') {
        const entries = Object.entries(message.spans || {}).slice(0, 12);
        document.getElementById('liveSpans').textContent = entries.length === 0 ? '(no spans ended)'
            : entries.map(function (entry) { return entry[0] + ' ' + milliseconds(entry[1]); }).join('   ');
    } else if (message.type === 'paused') {
        statusLine.textContent = 'capturing what the ring holds...';
    } else if (message.type === 'ended') {
        statusLine.textContent = message.code === 0 ? 'ended' : ('stopped: ' + (message.error || 'live view closed'));
    } else if (message.type === 'error') {
        statusLine.textContent = 'capture failed: ' + (message.message || 'unknown');
    }
});
pauseButton.addEventListener('click', function () {
    pauseButton.disabled = true;
    statusLine.textContent = 'pausing...';
    vscodeApi.postMessage({ type: 'pause' });
});
window.addEventListener('resize', drawLive);
vscodeApi.postMessage({ type: 'ready' });
`;

// Opens the source line a site names ("function (main.cpp:69)"): the title's own files from its folder (the capture's), others
// found in the workspace by name.
async function openSource(site: string, titleFolder: string): Promise<void> {
    const found = /\(([^()]+?):(\d+)\)$/.exec(site);
    if (!found) {
        return;
    }
    const [, file, line] = found;
    let target: vscode.Uri | undefined;
    if (titleFolder && fs.existsSync(path.join(titleFolder, file))) {
        target = vscode.Uri.file(path.join(titleFolder, file));
    } else {
        target = (await vscode.workspace.findFiles('**/' + path.basename(file), '**/node_modules/**', 1))[0];
    }
    if (!target) {
        void vscode.window.showInformationMessage(`XODK: ${file} is not in this workspace`);
        return;
    }
    const position = new vscode.Position(Math.max(Number(line) - 1, 0), 0);
    await vscode.window.showTextDocument(target, { selection: new vscode.Range(position, position), preview: true, viewColumn: vscode.ViewColumn.Beside });
}

function nonce(): string {
    let text = '';
    const characters = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789';
    for (let index = 0; index < 32; index++) {
        text += characters.charAt(Math.floor(Math.random() * characters.length));
    }
    return text;
}

function page(webview: vscode.Webview): string {
    const key = nonce();
    return `<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'nonce-${key}'; script-src 'nonce-${key}';">
<style nonce="${key}">
body { margin: 0; padding: 0; color: var(--vscode-foreground); background: var(--vscode-editor-background);
       font-family: var(--vscode-font-family); font-size: var(--vscode-font-size); }
header { padding: 8px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
header h1 { font-size: 1.2em; margin: 0 0 4px 0; }
.chips span { display: inline-block; margin: 2px 12px 2px 0; opacity: 0.9; }
.chips b { font-weight: 600; }
.chips span.warning { color: var(--vscode-editorWarning-foreground, var(--vscode-charts-orange)); opacity: 1; }
.controls { margin-top: 6px; display: flex; gap: 8px; align-items: center; }
.controls input { width: 260px; padding: 2px 6px; color: var(--vscode-input-foreground); background: var(--vscode-input-background);
                  border: 1px solid var(--vscode-input-border, var(--vscode-panel-border)); }
.controls button { padding: 2px 10px; color: var(--vscode-button-foreground); background: var(--vscode-button-background); border: none;
                   cursor: pointer; }
.controls button:hover { background: var(--vscode-button-hoverBackground); }
.better { color: var(--vscode-charts-green); }
.worse { color: var(--vscode-charts-red); }
#summary { display: none; padding: 8px 12px 10px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#summary .verdict { font-weight: 600; margin-bottom: 2px; }
#summary .trust { opacity: 0.85; margin-bottom: 6px; }
#summary h2 { font-size: 1em; margin: 8px 0 4px 0; }
#summary .finding { margin: 3px 0; }
#summary .finding .cost { display: inline-block; min-width: 68px; font-variant-numeric: tabular-nums; }
#summary .finding .severity { display: inline-block; min-width: 58px; text-transform: uppercase; font-weight: 600; }
#summary .finding .where { opacity: 0.8; }
#summary .finding .fix { opacity: 0.85; margin-left: 68px; }
#summary .capture-quality { margin-bottom: 6px; }
#timeline { position: relative; border-bottom: 1px solid var(--vscode-panel-border); }
#timeline canvas { display: block; width: 100%; cursor: grab; }
#tip { position: absolute; pointer-events: none; display: none; padding: 4px 8px; white-space: nowrap;
       background: var(--vscode-editorHoverWidget-background); color: var(--vscode-editorHoverWidget-foreground);
       border: 1px solid var(--vscode-editorHoverWidget-border); }
#help { padding: 4px 12px; opacity: 0.7; font-size: 0.9em; }
#spanHist { display: none; padding: 0 12px 4px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#spanHist h2 { font-size: 1em; margin: 8px 0 4px 0; }
#spanHist canvas { display: block; width: 100%; height: 100px; cursor: pointer; }
#spanHist select { margin-left: 8px; color: var(--vscode-dropdown-foreground); background: var(--vscode-dropdown-background);
                   border: 1px solid var(--vscode-dropdown-border, var(--vscode-panel-border)); }
#spanHistInfo { opacity: 0.85; margin-top: 2px; }
#disassembly { display: none; padding: 0 12px 8px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#disassembly h2 { font-size: 1em; margin: 8px 0 4px 0; }
#disassembly table { margin-top: 4px; }
#disassembly td, #disassembly th { padding: 1px 10px 1px 4px; }
#disassembly td.instruction { text-align: left; font-family: var(--vscode-editor-font-family, monospace); }
.controls label { margin-left: 8px; cursor: pointer; }
#histogram { position: relative; display: none; padding: 0 12px 4px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#histogram h2 { font-size: 1em; margin: 8px 0 4px 0; }
#histogram canvas { display: block; width: 100%; height: 120px; }
#histTip { position: absolute; pointer-events: none; display: none; padding: 4px 8px; white-space: nowrap;
           background: var(--vscode-editorHoverWidget-background); color: var(--vscode-editorHoverWidget-foreground);
           border: 1px solid var(--vscode-editorHoverWidget-border); }
#flame { position: relative; display: none; padding: 0 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#flame h2 { font-size: 1em; margin: 8px 0 4px 0; }
#flame canvas { display: block; width: 100%; }
#flame select { margin-left: 8px; color: var(--vscode-dropdown-foreground); background: var(--vscode-dropdown-background);
                border: 1px solid var(--vscode-dropdown-border, var(--vscode-panel-border)); }
#calls { margin-bottom: 12px; }
#calls td.name { cursor: pointer; white-space: nowrap; }
#calls td.name:hover { text-decoration: underline; }
#flameTip { position: absolute; pointer-events: none; display: none; padding: 4px 8px; white-space: nowrap;
            background: var(--vscode-editorHoverWidget-background); color: var(--vscode-editorHoverWidget-foreground);
            border: 1px solid var(--vscode-editorHoverWidget-border); }
#nv2a { position: relative; display: none; padding: 0 12px 8px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#nv2a h2 { font-size: 1em; margin: 8px 0 4px 0; }
#nv2a canvas { display: block; width: 100%; cursor: pointer; }
#nv2aNote { opacity: 0.8; margin-top: 2px; }
#steps { display: none; padding: 0 12px 8px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#steps h2 { font-size: 1em; margin: 8px 0 4px 0; }
#steps .stepper { display: flex; gap: 16px; align-items: flex-start; }
#steps canvas { image-rendering: pixelated; border: 1px solid var(--vscode-panel-border); }
#steps input[type=range] { width: 100%; }
#stepInfo { min-width: 320px; }
#memory { padding: 8px 12px 10px 12px; border-bottom: 1px solid var(--vscode-panel-border); }
#memory h2 { font-size: 1em; margin: 0 0 6px 0; }
#memoryPanel { display: flex; align-items: center; gap: 32px; flex-wrap: wrap; justify-content: flex-start; }
#memoryLegend { flex: 0 0 auto; display: flex; flex-direction: column; gap: 3px; }
.memory-key { display: flex; align-items: center; gap: 6px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.memory-key i { width: 10px; height: 10px; border-radius: 2px; flex: 0 0 10px; display: inline-block; }
.memory-key .memory-name { opacity: 0.95; }
.memory-key .memory-value { font-variant-numeric: tabular-nums; }
#memoryChart { flex: 0 0 auto; display: flex; flex-direction: column; align-items: center; }
#memoryPie { width: 260px; height: 230px; display: block; }
#memoryText { margin-top: 6px; opacity: 0.9; display: flex; flex-wrap: wrap; gap: 2px 16px; }
#memoryText span { white-space: nowrap; }
#tables { display: flex; flex-wrap: wrap; gap: 24px; padding: 8px 12px 24px 12px; }
#tables section { min-width: 280px; }
#tables h2 { font-size: 1em; margin: 8px 0 4px 0; }
table { border-collapse: collapse; }
td, th { padding: 2px 10px 2px 0; text-align: right; font-variant-numeric: tabular-nums; }
td:first-child, th:first-child { text-align: left; }
th { font-weight: 600; opacity: 0.8; }
tr.go { cursor: pointer; }
td.source, span.source { cursor: pointer; color: var(--vscode-textLink-foreground, #3794ff); }
td.source:hover, span.source:hover { text-decoration: underline; }
td.stack { opacity: 0.75; font-size: 90%; }
tr.go:hover { background: var(--vscode-list-hoverBackground); }
.problem { padding: 12px; color: var(--vscode-errorForeground); }
</style>
</head>
<body>
<header><h1 id="heading">Profile</h1><div class="chips" id="chips"></div>
<div class="controls"><input id="search" type="search" placeholder="Search spans, functions, files (/)"><button id="compare">Compare with…</button>
<label title="The frame budget is the title's own target: 16.7 ms at 60 fps, 20 ms at 50 fps (PAL), 33.3 ms at 30 fps. Frames above it are over budget.">Frame budget <select id="budget"><option value="capture">from the capture</option><option value="16.7">60 fps: 16.7 ms</option><option value="20">50 fps: 20 ms</option><option value="33.3">30 fps: 33.3 ms</option><option value="40">25 fps: 40 ms</option><option value="custom">other…</option></select><input id="budgetMs" type="number" min="1" max="1000" step="0.1" style="width:5em;display:none"> ms</label>
<label title="Tables summarize the visible range of the timeline instead of the whole capture"><input type="checkbox" id="rangeTables"> Tables follow zoom</label>
<label id="flameDiffLabel" style="display:none" title="Colour the flame graph by the change in self samples a frame (after minus before)"><input type="checkbox" id="flameDiff"> Flame diff</label>
<label title="Hide SDK, C library and C++ runtime functions from the function tables; turn off to see every function"><input type="checkbox" id="titleOnly" checked> Title code only</label>
<span id="compared"></span></div></header>
<section id="summary"><div id="verdict" class="verdict"></div><div id="trust" class="trust"></div>
<div id="captureQuality" class="capture-quality"></div><div id="findings"></div></section>
<div id="timeline"><canvas id="canvas"></canvas><div id="tip"></div></div>
<section id="nv2a"><h2 id="nv2aHeading"></h2><canvas id="nv2aCanvas"></canvas><div id="nv2aNote"></div></section>
<section id="memory" style="display:none"><h2 id="memoryHeading"></h2>
<div id="memoryPanel"><div id="memoryLegend"></div><div id="memoryChart"><canvas id="memoryPie"></canvas></div></div>
<div id="memoryText"></div></section>
<div id="help">Wheel or W/S: zoom. Drag or A/D: pan. Double-click or 0: full capture. N/P: next/previous slowest frame.
Click a row in Slowest frames to jump to it.</div>
<div id="histogram"><h2 id="histHeading"></h2><canvas id="histCanvas"></canvas><div id="histTip"></div></div>
<div id="spanHist"><h2>Span durations <select id="spanSelect"></select></h2><canvas id="spanHistCanvas"></canvas><div id="spanHistInfo"></div></div>
<div id="disassembly"><h2 id="disasmHeading"></h2><div id="disasmNote"></div>
<label id="disasmFilterLabel" style="display:none;margin-left:12px"><input type="checkbox" id="disasmSampled"> only instructions with samples</label>
<table id="disasmLines"></table><table id="disasmTable"></table></div>
<div id="flame"><h2><span id="flameHeading"></span> <select id="flameThread"></select></h2><canvas id="flameCanvas"></canvas><div id="flameTip"></div>
<h2 id="callsHeading"></h2><table id="calls"></table></div>
<div id="steps"><h2 id="stepsHeading"></h2><input id="stepSlider" type="range" min="0" value="0">
<div class="stepper"><canvas id="stepCanvas"></canvas><div id="stepInfo"></div></div></div>
<div id="tables"></div>
<script nonce="${key}">
${SCRIPT}
</script>
</body>
</html>`;
}

// The page's script (plain JavaScript, no template literals inside so that this one carries it as it is).
const SCRIPT = String.raw`
const vscodeApi = acquireVsCodeApi();
const canvas = document.getElementById('canvas');
const tip = document.getElementById('tip');
const GUTTER = 240;
const RULER = 22;
const FRAME_ROW = 22;
const GPU_ROW = 22;
const SPAN_ROW = 17;
const COUNTER_ROW = 38;
const LOG_ROW = 14;
const DRAW_LANE = 12;
const RUN_ROW = 12;
const AUDIO_ROW = 22;
const TRACK_GAP = 8;
let model = null;
let view = { start: 0, end: 1 };
let rows = [];      // [{ top, height, kind, ... }] as last drawn
let hits = [];      // [{ x0, x1, y0, y1, text }] for the hover
let drag = null;
let flameHits = [];
let cpuThread = null;          // the thread the flame graph and the call tree show (null: the main thread)
let titleOnly = true;          // the function tables show title code first; SDK and library frames are hidden
const openCalls = new Set();   // the call tree's open lines, by their path of names
let search = '';           // the search box's text, lower case: what does not hold it is dimmed or left out
let comparison = null;     // { file, openFile, rows, flameDiff } once a second capture was picked
let flameDiffMap = null;   // function -> self samples a frame (second minus first)
let flameDiffOn = false;
let slowIndex = -1;        // the slow frame N and P went to last
let histHits = [];         // the histogram's bars as last drawn: { bucket, x0, x1, y0, y1, entry }
let histSelected = -1;     // the bucket clicked in the histogram (-1: none)
let rangeTables = false;   // tables summarize the visible range instead of the whole capture
let rangeSummary = null;   // the last range summary from the extension host
let rangeRequestId = 0;    // the latest range request's id (older answers are dropped)
let rangeTimer = null;
let spanStats = null;      // the selected span name's duration histogram
let spanHits = [];         // its bars as last drawn
let spanRequestId = 0;
let disasmRequestId = 0;
let disasmData = null;
let disasmError = '';
let nv2aHits = [];         // the NV2A panel's cards as last drawn: { y0, y1, card }
let step = 0;              // the draw the frame's pictures show (its place among the draws with a picture)
const STEP_SCALE = 3;      // the pictures' size on the page  // the flame graph's boxes as last drawn, for its hover
const FLAME_ROW = 16;
const FLAME_DEPTH = 40;

function themeColor(name, fallback) {
    const value = getComputedStyle(document.body).getPropertyValue(name).trim();
    return value || fallback;
}

function palette() {
    return [themeColor('--vscode-charts-blue', '#3794ff'), themeColor('--vscode-charts-purple', '#b180d7'),
        themeColor('--vscode-charts-orange', '#d18616'), themeColor('--vscode-charts-green', '#89d185'),
        themeColor('--vscode-charts-yellow', '#cca700'), themeColor('--vscode-terminal-ansiCyan', '#29b8db')];
}

function colorOf(name) {
    let hash = 0;
    for (let index = 0; index < name.length; index++)
        hash = (hash * 31 + name.charCodeAt(index)) | 0;
    const colors = palette();
    return colors[Math.abs(hash) % colors.length];
}

function milliseconds(value) {
    return value >= 100 ? value.toFixed(0) + ' ms' : value >= 10 ? value.toFixed(1) + ' ms' : value.toFixed(2) + ' ms';
}

// A count in a few characters: 53440512 is 53.4M.
function compact(value) {
    const size = Math.abs(value);
    if (size >= 1e9)
        return (value / 1e9).toFixed(1) + 'G';
    if (size >= 1e6)
        return (value / 1e6).toFixed(1) + 'M';
    return size >= 1e4 ? (value / 1e3).toFixed(1) + 'k' : String(value);
}

function escapeText(text) {
    return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}

function fit() {
    const end = model ? Math.max(model.seconds * 1000, 1) : 1;
    view = { start: 0, end: end };
}

function layout() {
    rows = [];
    let top = RULER;
    rows.push({ top: top, height: FRAME_ROW, kind: 'frames', label: 'frames' });
    top += FRAME_ROW;
    if (model.frames.some(function (frame) { return frame.gpu !== undefined; })) {
        rows.push({ top: top, height: GPU_ROW, kind: 'gpu', label: 'GPU' });
        top += GPU_ROW;
    }
    if (model.gpuLane && model.gpuLane.points.length > 0) {
        rows.push({ top: top, height: 14, kind: 'gpulane', label: 'GPU lane' });
        top += 14;
        rows.push({ top: top, height: 30, kind: 'gpubacklog', label: 'GPU backlog' });
        top += 30;
    }
    if (model.frames.some(function (frame) { return frame.counters !== undefined; })) {
        rows.push({ top: top, height: COUNTER_ROW, kind: 'framecounters', label: 'frame counters' });
        top += COUNTER_ROW;
    }
    top += TRACK_GAP;
    for (const track of model.tracks) {
        // A lane under the spans for the thread's draws, when it made any.
        const drawLane = model.draws.some(function (draw) { return draw.thread === track.thread; }) ? DRAW_LANE : 0;
        const height = track.depths * SPAN_ROW + drawLane;
        rows.push({ top: top, height: height, kind: 'track', label: track.label + ': spans', track: track, drawLane: drawLane });
        top += height + TRACK_GAP;
    }
    // One lane per thread: a bar where the thread was on the CPU, a gap where it waited. The kernel's idle thread runs
    // when no thread has work, so its lane is shown as the CPU's idle time, last and in grey.
    const runLanes = (model.runs.length > 0 ? model.runs : model.sampledRuns).slice().sort(function (a, b) {
        return runLaneOrder(a) - runLaneOrder(b);
    });
    if (runLanes.length > 0) {
        rows.push({ top: top, height: LOG_ROW, kind: 'runlegend', label: 'CPU, thread by thread' });
        top += LOG_ROW;
    }
    for (const lane of runLanes) {
        rows.push({ top: top, height: RUN_ROW, kind: 'runs', label: runLaneLabel(lane), lane: lane });
        top += RUN_ROW + 3;
    }
    if (runLanes.length > 0)
        top += TRACK_GAP - 3;
    if (model.audio) {
        rows.push({ top: top, height: AUDIO_ROW, kind: 'audio', label: 'Audio' });
        top += AUDIO_ROW + TRACK_GAP;
    }
    if (model.cpu.interrupts.length > 0) {
        rows.push({ top: top, height: LOG_ROW, kind: 'interrupts', label: 'interrupts/DPCs' });
        top += LOG_ROW + TRACK_GAP;
    }
    if (model.log.length > 0) {
        rows.push({ top: top, height: LOG_ROW, kind: 'log', label: 'Log' });
        top += LOG_ROW + TRACK_GAP;
    }
    let flat = 0;
    for (const counter of model.counters) {
        if (counter.lowest === counter.highest) {
            flat++;
            continue;
        }
        rows.push({ top: top, height: COUNTER_ROW, kind: 'counter', label: counter.name, counter: counter });
        top += COUNTER_ROW + 4;
    }
    if (flat > 0) {
        rows.push({ top: top, height: LOG_ROW, kind: 'flatcounters', label: flat + ' counter' + (flat === 1 ? '' : 's') + ' did not change' });
        top += LOG_ROW + TRACK_GAP;
    }
    return top + 8;
}

function isIdleLane(lane) {
    return lane.name === 'idle';
}

function isMainLane(lane) {
    const main = model.cpu && model.cpu.mainThread !== undefined ? model.cpu.mainThread : (model.tracks[0] ? model.tracks[0].thread : undefined);
    return lane.thread === main;
}

function runLaneOrder(lane) {
    return isMainLane(lane) ? 0 : isIdleLane(lane) ? 2 : 1;
}

// "main thread on the CPU", "SDLAudioP15 on the CPU", "CPU idle: no thread had work".
function runLaneLabel(lane) {
    const name = isIdleLane(lane) ? 'CPU idle: no thread had work' : (isMainLane(lane) && lane.name === 'main' ? 'main thread' : lane.name) + ' on the CPU';
    return lane.sampled ? name + ' (1 ms)' : name;
}

function requestRange() {
    if (!rangeTables)
        return;
    clearTimeout(rangeTimer);
    const id = ++rangeRequestId;
    const start = view.start, end = view.end;
    rangeTimer = setTimeout(function () {
        vscodeApi.postMessage({ type: 'range', id: id, start: start, end: end });
    }, 80);
}

function draw() {
    if (!model)
        return;
    drawTimeline();
    drawFlame();
    drawHistogram();
    drawMemory();
    drawSpanHistogram();
    drawNv2a();
    if (rangeTables)
        requestRange();
}

function kilobytes(value) {
    const size = Math.abs(value);
    return size >= 1024 * 1024 ? (value / 1024 / 1024).toFixed(2) + ' MB' : (value / 1024).toFixed(0) + ' KB';
}

// A fixed colour a memory block, the same in the legend and the pie chart: one orange (heap / virtual memory), no
// shared colours between blocks that appear together.
const MEMORY_COLORS = {
    'free': '#58a6ff',
    'kernel': '#bc8cff',
    'extensions': '#ff7b72',
    'extension rings': '#ff9bce',
    'title image': '#56d364',
    'virtual memory': '#f0883e',
    'heap used': '#f0883e',
    'title page tables': '#e3b341',
    'GPU memory': '#39c5cf',
    'unlisted': '#6e7681',
    'profiler': '#e3b341',
    'kernel and extensions': '#bc8cff',
    'other': '#8b949e',
};

const MEMORY_HINTS = {
    'free': 'Free physical pages the title can still obtain',
    'kernel': 'Kernel stacks, page tables, pool, file cache and resident pages',
    'extensions': 'Images of the loaded OXOS extensions, rounded up to 4 KB pages, plus one 4 KB state page each',
    'extension rings': "The debugger's log, sample and thread-switch rings",
    'title image': 'The title executable and its loaded sections',
    'virtual memory': 'The title heap inside the 64 MB virtual-memory region',
    'heap used': 'The title heap',
    'title page tables': 'The title address space page tables',
    'GPU memory': 'GPU heap regions, textures, buffers and framebuffers',
    'unlisted': 'Physical pages outside the title-visible 64 MB or not accounted by the kernel',
    'profiler': 'The profiler event ring and capture buffers',
    'kernel and extensions': 'Kernel and extension memory outside the title',
};

function memoryColor(name) {
    return MEMORY_COLORS[name] || '#8b949e';
}

function drawMemoryPie(blocks, total) {
    const pie = document.getElementById('memoryPie');
    const width = pie.clientWidth || 260;
    const height = pie.clientHeight || 230;
    const ratio = window.devicePixelRatio || 1;
    pie.width = Math.floor(width * ratio);
    pie.height = Math.floor(height * ratio);
    const context = pie.getContext('2d');
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.clearRect(0, 0, width, height);
    if (total <= 0)
        return;
    const middleX = width / 2, middleY = height / 2;
    const radius = Math.min(width, height) / 2 - 6;
    const background = themeColor('--vscode-editor-background', '#1e1e1e');
    let angle = -Math.PI / 2;
    for (const block of blocks) {
        const sweep = block.bytes / total * Math.PI * 2;
        if (sweep <= 0)
            continue;
        context.beginPath();
        context.moveTo(middleX, middleY);
        context.arc(middleX, middleY, radius, angle, angle + sweep);
        context.closePath();
        context.fillStyle = memoryColor(block.name);
        context.fill();
        if (sweep > 0.01) {
            context.strokeStyle = background;
            context.lineWidth = 1;
            context.stroke();
        }
        if (sweep >= 0.09) {
            // Brightness of the slice chooses dark or light text for its percentage.
            const color = memoryColor(block.name);
            const red = parseInt(color.slice(1, 3), 16), green = parseInt(color.slice(3, 5), 16), blue = parseInt(color.slice(5, 7), 16);
            context.fillStyle = (0.299 * red + 0.587 * green + 0.114 * blue) > 140 ? '#111111' : '#ffffff';
            context.font = '11px ' + getComputedStyle(document.body).fontFamily;
            context.textAlign = 'center';
            context.textBaseline = 'middle';
            const labelAngle = angle + sweep / 2;
            context.fillText((block.bytes / total * 100).toFixed(0) + '%',
                middleX + Math.cos(labelAngle) * radius * 0.66, middleY + Math.sin(labelAngle) * radius * 0.66);
        }
        angle += sweep;
    }
}

// The memory map at the latest snapshot: a legend on the left, a pie chart on the right (with the same colours), the
// heap/GPU/profiler details and the change since the recording's first snapshot.
function drawMemory() {
    const section = document.getElementById('memory');
    const map = model.memoryMap;
    if (!map || !map.blocks || map.blocks.length === 0) {
        section.style.display = 'none';
        return;
    }
    section.style.display = 'block';
    document.getElementById('memoryHeading').textContent = 'Memory at ' + milliseconds(map.at) + ' — ' +
        kilobytes(map.totalBytes) + ' total';
    const total = map.blocks.reduce(function (sum, block) { return sum + block.bytes; }, 0) || 1;
    const legend = document.getElementById('memoryLegend');
    legend.innerHTML = '';
    for (const block of map.blocks) {
        const color = memoryColor(block.name);
        const share = block.bytes / total;
        const item = document.createElement('div');
        item.className = 'memory-key';
        item.title = block.name + ': ' + kilobytes(block.bytes) + ' (' + (share * 100).toFixed(1) + '%)' +
            (MEMORY_HINTS[block.name] ? ' — ' + MEMORY_HINTS[block.name] : '');
        const swatch = document.createElement('i');
        swatch.style.background = color;
        const text = document.createElement('span');
        text.innerHTML = '<span class="memory-name">' + escapeText(block.name) + ':</span> ' +
            '<span class="memory-value" style="color:' + color + '">' + escapeText(kilobytes(block.bytes)) + ' (' +
            (share * 100).toFixed(1) + '%)</span>';
        item.appendChild(swatch);
        item.appendChild(text);
        legend.appendChild(item);
    }
    drawMemoryPie(map.blocks, total);
    const details = [];
    const heapColor = memoryColor('heap used');
    const gpuColor = memoryColor('GPU memory');
    const profilerColor = memoryColor('profiler');
    details.push('<span><b style="color:' + heapColor + '">Heap:</b> ' + escapeText(kilobytes(map.heapUsedBytes)) + ' used / ' +
        escapeText(kilobytes(map.heapFreeBytes)) + ' free, largest free block ' + escapeText(kilobytes(map.heapLargestFreeBytes)) +
        ' (' + map.heapFreeBlocks + ' free blocks)</span>');
    details.push('<span><b style="color:' + gpuColor + '">GPU heap:</b> ' + escapeText(kilobytes(map.gpuHeapUsedBytes)) + ' of ' +
        escapeText(kilobytes(map.gpuHeapReservedBytes)) + ' used, largest free block ' + escapeText(kilobytes(map.gpuHeapLargestFreeBytes)) +
        ' (' + map.gpuHeapAllocations + ' allocations)</span>');
    details.push('<span><b style="color:' + profilerColor + '">Profiler:</b> ' + escapeText(kilobytes(map.profilerBytes)) + '</span>');
    if (map.change) {
        const parts = [];
        for (const key of Object.keys(map.change.details)) {
            if (map.change.details[key])
                parts.push(key.replace(/Bytes$/, '').replace(/([A-Z])/g, ' $1').toLowerCase() + ' ' +
                    (map.change.details[key] > 0 ? '+' : '') + kilobytes(map.change.details[key]));
        }
        if (parts.length > 0)
            details.push('<span>Since ' + milliseconds(map.change.fromAt) + ': ' + escapeText(parts.join(', ')) + '</span>');
    }
    if (map.totalBytes > 64 * 1024 * 1024) {
        details.push('<span><b>Title memory:</b> a title can use 64 MB; on a 128 MB console the extra 64 MB is not available to it and sits outside the title-visible memory.</span>');
    }
    document.getElementById('memoryText').innerHTML = details.join('');
}

function drawTimeline() {
    const height = layout();
    const ratio = window.devicePixelRatio || 1;
    const width = canvas.clientWidth;
    canvas.style.height = height + 'px';
    canvas.width = Math.floor(width * ratio);
    canvas.height = Math.floor(height * ratio);
    const context = canvas.getContext('2d');
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    const foreground = themeColor('--vscode-foreground', '#ccc');
    const border = themeColor('--vscode-panel-border', '#444');
    const font = getComputedStyle(document.body).fontFamily;
    context.font = '11px ' + font;
    context.textBaseline = 'middle';
    context.clearRect(0, 0, width, height);
    hits = [];
    const area = width - GUTTER;
    const scale = area / (view.end - view.start);
    const x = function (time) { return GUTTER + (time - view.start) * scale; };
    const visible = function (start, end) { return end >= view.start && start <= view.end; };

    // The ruler: a tick every 1, 2 or 5 times a power of ten milliseconds.
    const rawStep = (view.end - view.start) / Math.max(area / 90, 1);
    const power = Math.pow(10, Math.floor(Math.log10(rawStep)));
    const step = [1, 2, 5, 10].map(function (factor) { return factor * power; }).find(function (value) { return value >= rawStep; });
    context.fillStyle = foreground;
    context.strokeStyle = border;
    context.globalAlpha = 0.8;
    for (let tick = Math.ceil(view.start / step) * step; tick <= view.end; tick += step) {
        const position = x(tick);
        context.beginPath();
        context.moveTo(position + 0.5, RULER - 6);
        context.lineTo(position + 0.5, height);
        context.globalAlpha = 0.15;
        context.stroke();
        context.globalAlpha = 0.8;
        // As many decimals as the step needs, so that neighbouring ticks never read the same.
        context.fillText(tick.toFixed(Math.max(0, -Math.floor(Math.log10(step)))) + ' ms', position + 3, RULER / 2);
    }
    context.globalAlpha = 1;

    const good = themeColor('--vscode-charts-green', '#89d185');
    const late = themeColor('--vscode-charts-yellow', '#cca700');
    const slow = themeColor('--vscode-charts-red', '#f14c4c');
    const waitColor = themeColor('--vscode-charts-red', '#f14c4c');
    const fileColor = themeColor('--vscode-charts-blue', '#3794ff');
    const blockColor = themeColor('--vscode-charts-purple', '#b180d7');
    const runColor = themeColor('--vscode-charts-green', '#89d185');
    const measuredColor = themeColor('--vscode-disabledForeground', '#6b6b6b');
    for (const row of rows) {
        context.fillStyle = foreground;
        context.globalAlpha = 0.85;
        context.fillText(row.label.length > 34 ? row.label.slice(0, 33) + '..' : row.label, 8, row.top + Math.min(row.height, SPAN_ROW) / 2);
        if (row.kind === 'counter') {
            // The counter's range under its name: the graph runs from the lowest value to the highest.
            context.globalAlpha = 0.6;
            context.fillText(compact(row.counter.lowest) + ' to ' + compact(row.counter.highest), 8, row.top + 24);
        }
        context.globalAlpha = 1;
        context.save();
        context.beginPath();
        context.rect(GUTTER, row.top, area, row.height);
        context.clip();
        if (row.kind === 'frames') {
            for (const frame of model.frames) {
                if (!visible(frame.start, frame.end))
                    continue;
                const length = frame.end - frame.start;
                const x0 = x(frame.start);
                const x1 = x(frame.end);
                if (frame.measured) {
                    // The frame measured draw by draw is paced by the profiler: grey and hatched, not a budget colour.
                    context.fillStyle = measuredColor;
                    context.fillRect(x0 + 0.5, row.top + 3, Math.max(x1 - x0 - 1, 1), row.height - 6);
                    context.save();
                    context.beginPath();
                    context.rect(x0 + 0.5, row.top + 3, Math.max(x1 - x0 - 1, 1), row.height - 6);
                    context.clip();
                    context.strokeStyle = foreground;
                    context.globalAlpha = 0.45;
                    context.beginPath();
                    for (let stripe = x0 - row.height; stripe < x1; stripe += 5) {
                        context.moveTo(stripe, row.top + row.height - 3);
                        context.lineTo(stripe + row.height - 6, row.top + 3);
                    }
                    context.stroke();
                    context.restore();
                } else {
                    context.fillStyle = length <= model.budgetMs * 1.03 ? good : length <= model.budgetMs * 2.04 ? late : slow;
                    context.fillRect(x0 + 0.5, row.top + 3, Math.max(x1 - x0 - 1, 1), row.height - 6);
                }
                if (!frame.measured && histSelected !== -1 && Math.floor(length) === histSelected) {
                    context.strokeStyle = foreground;
                    context.lineWidth = 2;
                    context.strokeRect(x0 + 1, row.top + 4, Math.max(x1 - x0 - 2, 1), row.height - 8);
                    context.lineWidth = 1;
                }
                if (x1 - x0 > 50) {
                    context.fillStyle = '#000';
                    context.fillText(milliseconds(length), x0 + 4, row.top + row.height / 2);
                }
                hits.push({ x0: x0, x1: x1, y0: row.top, y1: row.top + row.height, text: 'frame ' + frame.frame + ': ' + milliseconds(length) +
                    (frame.measured ? ' (measured draw by draw: its length is the profiler\'s, so it is not counted against the budget)' : '') +
                    (frame.gpu !== undefined ? ', GPU ' + milliseconds(frame.gpu) : '') +
                    (frame.cpuWaitMilliseconds !== undefined ? ', CPU waits for GPU ' + milliseconds(frame.cpuWaitMilliseconds) : '') +
                    (frame.gpuIdleMilliseconds !== undefined ? ', GPU waits for CPU (idle) ' + milliseconds(frame.gpuIdleMilliseconds) +
                        ', GPU busy ' + milliseconds(frame.gpuBusyMilliseconds) : '') });
            }
            // A thin line at each vertical blank, so a frame that missed one shows the gap.
            if (model.vblanks.length > 0) {
                context.strokeStyle = foreground;
                context.globalAlpha = 0.55;
                context.beginPath();
                for (const blank of model.vblanks) {
                    if (!visible(blank, blank))
                        continue;
                    const position = x(blank);
                    context.moveTo(position + 0.5, row.top + 2);
                    context.lineTo(position + 0.5, row.top + row.height - 2);
                }
                context.stroke();
                context.globalAlpha = 1;
            }
        } else if (row.kind === 'gpu') {
            for (const frame of model.frames) {
                if (frame.gpu === undefined || !visible(frame.start, frame.start + frame.gpu))
                    continue;
                const x0 = x(frame.start);
                context.fillStyle = border;
                context.fillRect(x0 + 0.5, row.top + 3, Math.max(frame.gpu * scale - 1, 1), row.height - 6);
                let offset = 0;
                for (const pass of frame.passes) {
                    context.fillStyle = colorOf(pass.name);
                    context.fillRect(x0 + offset * scale + 0.5, row.top + 3, Math.max(pass.milliseconds * scale - 1, 1), row.height - 6);
                    offset += pass.milliseconds;
                }
                const passes = frame.passes.map(function (pass) { return pass.name + ' ' + milliseconds(pass.milliseconds); }).join(', ');
                // The frame's GPU time runs from its first command to its last; the coloured passes are the drawing, and
                // the grey rest is the GPU waiting for the CPU to send more.
                const drawing = frame.passes.reduce(function (sum, pass) { return sum + pass.milliseconds; }, 0);
                hits.push({ x0: x0, x1: x0 + frame.gpu * scale, y0: row.top, y1: row.top + row.height,
                    text: 'GPU for frame ' + frame.frame + ': ' + milliseconds(frame.gpu) + ' from its first command to its last' +
                        (passes ? ': drawing ' + passes + (frame.gpu - drawing > 0.05 ? ', and the grey rest (' +
                            milliseconds(frame.gpu - drawing) + ') waiting for the CPU to send more' : '') : '') });
            }
        } else if (row.kind === 'gpulane') {
            const lane = model.gpuLane;
            const tickWidth = Math.max(lane.resolutionMilliseconds * scale, 1);
            for (const point of lane.points) {
                if (!visible(point.time, point.time))
                    continue;
                const px = x(point.time);
                context.fillStyle = point.busy ? runColor : border;
                context.globalAlpha = point.busy ? 0.85 : 0.5;
                context.fillRect(px, point.busy ? row.top + 1 : row.top + row.height - 3, tickWidth,
                    point.busy ? row.height - 2 : 2);
                hits.push({ x0: px, x1: px + tickWidth, y0: row.top, y1: row.top + row.height,
                    text: 'GPU ' + (point.busy ? 'busy' : 'idle') + ' at ' + milliseconds(point.time) +
                        ', backlog ' + (point.backlog / 1024).toFixed(1) + ' KB' });
            }
            context.globalAlpha = 1;
        } else if (row.kind === 'gpubacklog') {
            const lane = model.gpuLane;
            let highest = 1;
            for (const point of lane.points)
                highest = Math.max(highest, point.backlog);
            context.strokeStyle = fileColor;
            context.lineWidth = 1.5;
            context.beginPath();
            let started = false;
            for (const point of lane.points) {
                if (!visible(point.time, point.time)) {
                    started = false;
                    continue;
                }
                const px = x(point.time);
                const py = row.top + row.height - 3 - (point.backlog / highest) * (row.height - 8);
                if (started) {
                    context.lineTo(px, py);
                } else {
                    context.moveTo(px, py);
                    started = true;
                }
            }
            context.stroke();
            context.lineWidth = 1;
            context.fillStyle = fileColor;
            context.globalAlpha = 0.75;
            context.fillText('max ' + (highest / 1024).toFixed(1) + ' KB', GUTTER + 4, row.top + 8);
            context.globalAlpha = 1;
        } else if (row.kind === 'framecounters') {
            const names = model.counterEvents;
            let highest = 1;
            for (const frame of model.frames) {
                if (frame.counters)
                    highest = Math.max(highest, frame.counters[0], frame.counters[1]);
            }
            const colors = palette();
            for (let counter = 0; counter < 2; counter++) {
                context.strokeStyle = colors[counter];
                context.lineWidth = 1.5;
                context.beginPath();
                let started = false;
                for (const frame of model.frames) {
                    if (!frame.counters)
                        continue;
                    if (!visible(frame.start, frame.end)) {
                        started = false;
                        continue;
                    }
                    const px = x(frame.start);
                    const py = row.top + row.height - 3 - (frame.counters[counter] / highest) * (row.height - 6);
                    if (!started) {
                        context.moveTo(px, py);
                        started = true;
                    } else {
                        context.lineTo(px, py);
                    }
                }
                context.stroke();
            }
            context.lineWidth = 1;
            for (const frame of model.frames) {
                if (!frame.counters || !visible(frame.start, frame.end))
                    continue;
                const px = x(frame.start);
                hits.push({ x0: px - 2, x1: px + 2, y0: row.top, y1: row.top + row.height,
                    text: 'frame ' + frame.frame + ': ' + (names[0] || 'counter 0') + ' ' + frame.counters[0] + ', ' +
                        (names[1] || 'counter 1') + ' ' + frame.counters[1] });
            }
        } else if (row.kind === 'track') {
            for (const span of row.track.spans) {
                if (!visible(span.start, span.end))
                    continue;
                const x0 = x(span.start);
                const x1 = Math.max(x(span.end), x0 + 1);
                const y0 = row.top + span.depth * SPAN_ROW;
                context.fillStyle = span.wait ? waitColor : span.file ? fileColor : span.block ? blockColor : colorOf(span.name);
                context.globalAlpha = (span.wait ? 0.45 : span.file ? 0.7 : span.block ? 0.55 : 0.9) * (matches(span.name) ? 1 : 0.15);
                context.fillRect(x0, y0 + 1, x1 - x0, SPAN_ROW - 2);
                context.globalAlpha = 1;
                if (span.pauses) {
                    context.fillStyle = slow;
                    for (const pause of span.pauses) {
                        const px0 = Math.max(x0, x(pause.start));
                        const px1 = Math.min(x1, x(pause.end));
                        if (px1 > px0)
                            context.fillRect(px0, y0 + 1, Math.max(px1 - px0, 1), 2);
                    }
                }
                if (x1 - x0 > 40) {
                    context.fillStyle = span.wait || span.file || span.block ? foreground : '#000';
                    const label = span.name + ' ' + milliseconds(span.end - span.start);
                    context.fillText(label.length * 6 < x1 - x0 - 6 ? label : span.name, x0 + 4, y0 + SPAN_ROW / 2);
                }
                hits.push({ x0: x0, x1: x1, y0: y0, y1: y0 + SPAN_ROW, site: span.site, text: (span.wait ? 'waiting: ' : span.file ? 'file call: ' : span.block ? 'blocked: ' : '')
                    + span.name + ': ' + milliseconds(span.end - span.start) + ' at ' + milliseconds(span.start)
                    + (span.value !== undefined ? ', value ' + span.value : '')
                    + (span.site ? ', called from ' + span.site + (span.stack && span.stack.length > 1 ? ' <- ' + span.stack.slice(1, 3).join(' <- ') : '')
                        + '. Click to open that line.' : span.stack && span.stack.length ? ' — ' + span.stack.join(' <- ') : '')
                    + (span.running !== undefined ? '; its thread was on the CPU ' + milliseconds(span.running)
                        + (span.idle ? ', waited with the CPU idle ' + milliseconds(span.idle) : '')
                        + (span.preemptions && span.preemptions.length ? ', and lost the CPU to '
                            + span.preemptions.map(function (item) { return item.name + ' ' + milliseconds(item.milliseconds); }).join(', ') : '') : '') });
            }
            // Each draw as a tick in the lane under the spans, as tall as its cost (50 microseconds or more: the whole lane).
            for (const draw of model.draws) {
                if (draw.thread !== row.track.thread || !visible(draw.time, draw.time))
                    continue;
                const position = x(draw.time);
                const tall = Math.max(3, Math.min(1, draw.milliseconds / 0.05) * (DRAW_LANE - 2));
                context.fillStyle = foreground;
                context.globalAlpha = 0.8;
                context.fillRect(position, row.top + row.height - tall, Math.max(1, Math.min(3, draw.milliseconds * scale)), tall);
                context.globalAlpha = 1;
                const sent = model.drawGroups.filter(function (name, bit) { return (draw.groups & (1 << bit)) !== 0; }).join(', ');
                const pipeline = draw.pipeline ?
                    '; ' + draw.pipeline.primitive + (draw.pipeline.indexed ? ', indexed' : ', not indexed') + ', ' +
                    draw.pipeline.vertexSource + ', ' + draw.pipeline.vertexBytes + ' B/vertex, ' +
                    (draw.pipeline.program ? 'vertex program ' + draw.pipeline.programSerial : 'fixed function') +
                    (draw.pipeline.lights ? ', ' + draw.pipeline.lights + ' lights' : '') +
                    (draw.pipeline.textureShader ? ', texture shader' : '') +
                    (draw.pipeline.depthCulling ? '' : ', depth culling off (' + draw.pipeline.depthCullingOff.join(', ') + ')') : '';
                const findings = draw.findings && draw.findings.length ? '; findings ' + draw.findings.join(', ') : '';
                // A draw from a line of the title opens that line on a click, as a span or file call does.
                const opens = /\(([^()]+?):(\d+)\)$/.test(draw.site);
                hits.push({ x0: position - 2, x1: position + 2, y0: row.top + row.height - 10, y1: row.top + row.height,
                    site: opens ? draw.site : undefined,
                    text: 'draw: ' + (draw.milliseconds * 1000).toFixed(1) + ' µs, ' + draw.elements + ' elements, ' + draw.site +
                        (draw.gpuMilliseconds !== undefined ? '; GPU ' + draw.gpuMilliseconds.toFixed(3) + ' ms' +
                            (draw.typicalGpuMilliseconds !== undefined ? ' in the measured frame (' + draw.typicalGpuMilliseconds.toFixed(3) + ' ms on a typical frame)' : '') +
                            ', ' + draw.pixels + ' pixels' : '') +
                        (draw.includesUnmeasured ? '; GPU time includes unmeasured draws before it' : '') + pipeline + findings +
                        (sent ? '; sent ' + sent : '') + (draw.stagedBytes ? '; ' + draw.stagedBytes + ' bytes copied' : '') +
                        (opens ? '. Click to open that line' : '') });
            }
            for (const mark of model.marks) {
                if (mark.thread !== row.track.thread || !visible(mark.time, mark.time))
                    continue;
                const position = x(mark.time);
                context.fillStyle = foreground;
                context.beginPath();
                context.moveTo(position - 4, row.top);
                context.lineTo(position + 4, row.top);
                context.lineTo(position, row.top + 7);
                context.fill();
                hits.push({ x0: position - 4, x1: position + 4, y0: row.top, y1: row.top + 8,
                    text: mark.name + ' (' + mark.value + ') at ' + milliseconds(mark.time) });
            }
        } else if (row.kind === 'runlegend') {
            context.fillStyle = foreground;
            context.globalAlpha = 0.6;
            context.fillText('a bar: that thread had the CPU (one thread has it at a time).  CPU idle: no thread had work, so they were all waiting.', GUTTER + 4, row.top + LOG_ROW / 2);
            context.globalAlpha = 1;
        } else if (row.kind === 'runs') {
            const idleLane = isIdleLane(row.lane);
            context.fillStyle = idleLane ? measuredColor : runColor;
            context.globalAlpha = 0.8;
            for (const interval of row.lane.intervals) {
                if (!visible(interval.start, interval.end))
                    continue;
                const x0 = Math.max(GUTTER, x(interval.start));
                const x1 = Math.max(x(interval.end), x0 + 1);
                context.fillRect(x0, row.top + 2, x1 - x0, row.height - 4);
                hits.push({ x0: x0, x1: x1, y0: row.top, y1: row.top + row.height,
                    text: (idleLane ? 'CPU idle (no thread had work, so the kernel\'s idle thread ran) ' : runLaneLabel(row.lane) + ' ')
                        + milliseconds(interval.start) + ' to ' + milliseconds(interval.end) + ', ' + milliseconds(interval.end - interval.start)
                        + (row.lane.sampled ? ' (sampled at 1 ms)' : '') });
            }
            context.globalAlpha = 1;
        } else if (row.kind === 'audio') {
            const voices = model.counters.find(function (counter) { return counter.name === 'audio voices in use'; });
            const totals = model.counters.find(function (counter) { return counter.name === 'audio voices total'; });
            const buffered = model.counters.find(function (counter) { return counter.name === 'audio stream buffered ms'; });
            const voiceTotal = totals ? Math.max(totals.highest, totals.lowest, 1) : 256;
            const drawPoints = function (counter, maximum, color, label) {
                context.strokeStyle = color;
                context.fillStyle = color;
                context.lineWidth = 1.5;
                context.beginPath();
                let started = false;
                for (const point of counter.points) {
                    if (!visible(point[0], point[0]))
                        continue;
                    const px = x(point[0]);
                    const py = row.top + row.height - 2 - Math.max(0, point[1]) / maximum * (row.height - 5);
                    if (started)
                        context.lineTo(px, py);
                    else {
                        context.moveTo(px, py);
                        started = true;
                    }
                }
                context.stroke();
                context.lineWidth = 1;
                for (const point of counter.points) {
                    if (!visible(point[0], point[0]))
                        continue;
                    const px = x(point[0]);
                    const py = row.top + row.height - 2 - Math.max(0, point[1]) / maximum * (row.height - 5);
                    context.fillRect(px - 1, py - 1, 2, 2);
                    hits.push({ x0: px - 2, x1: px + 3, y0: row.top, y1: row.top + row.height,
                        text: label + ' ' + point[1] + ' at ' + milliseconds(point[0]) });
                }
            };
            if (voices)
                drawPoints(voices, voiceTotal, runColor, 'voices in use of ' + voiceTotal);
            if (buffered)
                drawPoints(buffered, Math.max(buffered.highest, 1), themeColor('--vscode-charts-blue', '#3794ff'), 'stream buffered ms');
            for (const mark of model.marks) {
                if (mark.name !== 'audio stream dry' || !visible(mark.time, mark.time))
                    continue;
                const position = x(mark.time);
                context.fillStyle = slow;
                context.fillRect(position, row.top + 2, 2, row.height - 4);
                hits.push({ x0: position - 2, x1: position + 4, y0: row.top, y1: row.top + row.height,
                    text: 'stream dry (' + mark.value + ') at ' + milliseconds(mark.time) });
            }
        } else if (row.kind === 'interrupts') {
            for (const entry of model.cpu.interrupts) {
                if (!visible(entry.time, entry.time))
                    continue;
                const position = x(entry.time);
                context.fillStyle = entry.level === 4 ? slow : entry.level === 3 ? late : waitColor;
                context.fillRect(position, row.top + 2, 2, row.height - 4);
                hits.push({ x0: position - 2, x1: position + 4, y0: row.top, y1: row.top + row.height,
                    text: entry.leaf + ' (' + entry.name + ') at ' + milliseconds(entry.time) });
            }
        } else if (row.kind === 'log') {
            for (const entry of model.log) {
                if (!visible(entry.time, entry.time))
                    continue;
                const position = x(entry.time);
                context.fillStyle = foreground;
                context.beginPath();
                context.moveTo(position, row.top + 2);
                context.lineTo(position + 4, row.top + 2);
                context.lineTo(position + 2, row.top + row.height - 2);
                context.fill();
                hits.push({ x0: position - 3, x1: position + 5, y0: row.top, y1: row.top + row.height,
                    text: entry.text + ' at ' + milliseconds(entry.time) });
            }
        } else if (row.kind === 'counter') {
            const counter = row.counter;
            const range = counter.highest - counter.lowest || 1;
            const y = function (value) { return row.top + row.height - 3 - (value - counter.lowest) / range * (row.height - 6); };
            context.strokeStyle = colorOf(counter.name);
            context.lineWidth = 1.5;
            context.beginPath();
            let started = false;
            for (const point of counter.points) {
                const position = x(point[0]);
                if (!started) {
                    context.moveTo(position, y(point[1]));
                    started = true;
                } else {
                    context.lineTo(position, y(point[1]));
                }
            }
            context.stroke();
            context.lineWidth = 1;
            hits.push({ x0: GUTTER, x1: width, y0: row.top, y1: row.top + row.height, counter: counter });
        }
        context.restore();
    }
}

// The threads with CPU samples, in the flame graph's heading: the main thread first, then by samples.
function showThreadChoice(cpu) {
    const select = document.getElementById('flameThread');
    if (select.options.length > 0)
        return;
    const counts = new Map();
    for (const sample of cpu.samples)
        counts.set(sample.thread, (counts.get(sample.thread) || 0) + 1);
    const threads = [...counts.keys()].sort(function (a, b) {
        return a === cpu.mainThread ? -1 : b === cpu.mainThread ? 1 : counts.get(b) - counts.get(a);
    });
    for (const thread of threads) {
        const track = model.tracks.find(function (item) { return item.thread === thread; });
        const option = document.createElement('option');
        option.value = String(thread);
        option.textContent = (track ? track.label : model.threadNames[thread] ?? (thread === cpu.mainThread ? 'main thread' : 'thread ' + thread.toString(16)))
            + ' (' + counts.get(thread) + ')';
        select.appendChild(option);
    }
    select.addEventListener('change', function () {
        cpuThread = Number(select.value);
        openCalls.clear();
        draw();
    });
}

// The line a call tree node's samples were at most (in the function, or calling from it), as a cell that opens it.
function mostlyAt(node) {
    const top = [...node.lines.entries()].sort(function (a, b) { return b[1] - a[1]; })[0];
    if (!top)
        return '<td></td>';
    const site = node.name + ' (' + top[0] + ')';
    return '<td class="source" data-site="' + escapeText(site) + '" title="open this line">' + escapeText(top[0]) +
        (top[1] < node.count ? ' (' + (top[1] / node.count * 100).toFixed(0) + '%)' : '') + '</td>';
}

// The call tree of the samples the flame graph shows: each function with its time a frame with what it calls (total)
// and in itself (self), its share, and its callees under it when its line is opened (a click). The heaviest path
// opens by itself down to where it splits.
function showCalls(root, cpu) {
    const table = document.getElementById('calls');
    const framesInView = Math.max(1, model.frames.filter(function (frame) { return frame.start >= view.start && frame.end <= view.end; }).length);
    const perSample = cpu.hz ? 1000 / cpu.hz : 1;
    document.getElementById('callsHeading').textContent = 'Call tree (ms/frame over the ' + framesInView + ' frames in view)';
    if (openCalls.size === 0) {
        let node = root;
        let path = '';
        while (node.children.size > 0) {
            const heaviest = [...node.children.values()].sort(function (a, b) { return b.count - a.count; })[0];
            if (heaviest.count < root.count * 0.05)
                break;
            path += '/' + heaviest.name;
            openCalls.add(path);
            node = heaviest;
        }
    }
    let html = '<tr><th>function</th><th>inclusive</th><th>self</th><th>share</th><th>top line</th></tr>';
    const add = function (node, path, depth) {
        const children = [...node.children.values()].sort(function (a, b) { return b.count - a.count; });
        for (const child of children) {
            if (child.count < root.count * 0.002)
                continue;
            const childPath = path + '/' + child.name;
            const inside = children.length > 0 && child.children.size > 0;
            const open = openCalls.has(childPath);
            let below = 0;
            child.children.forEach(function (grandchild) { below += grandchild.count; });
            const self = child.count - below;
            html += '<tr' + (matches(child.name) ? '' : ' style="opacity:0.4"') + '><td class="name" data-path="' + escapeText(childPath) + '" style="padding-left:' +
                (depth * 16) + 'px">' + (inside ? (open ? '▾ ' : '▸ ') : '  ') + escapeText(child.name) + '</td><td>' +
                (child.count * perSample / framesInView).toFixed(2) + ' ms</td><td>' + (self * perSample / framesInView).toFixed(2) + ' ms</td><td>' +
                (child.count / root.count * 100).toFixed(1) + '%</td>' + mostlyAt(child) + '</tr>';
            if (open)
                add(child, childPath, depth + 1);
        }
    };
    add(root, '', 0);
    table.innerHTML = html;
    table.querySelectorAll('td.source').forEach(function (cell) {
        cell.addEventListener('click', function () { vscodeApi.postMessage({ type: 'source', site: cell.getAttribute('data-site') }); });
    });
    table.querySelectorAll('td.name').forEach(function (cell) {
        cell.addEventListener('click', function () {
            const path = cell.getAttribute('data-path');
            if (openCalls.has(path))
                openCalls.delete(path);
            else
                openCalls.add(path);
            showCalls(root, cpu);
        });
    });
}

// The flame graph of the main thread's CPU samples in the timeline's range: the outermost functions at the top, each
// box as wide as its share of the samples, its callees below it.
// The frame-time histogram: one bar per 1 ms bucket, coloured like the timeline's frames against the budget line;
// clicking a bar selects the frames in that bucket (outlined on the timeline) and zooms the timeline to them.
function showHistogram() {
    const panel = document.getElementById('histogram');
    if (!model || model.frames.length === 0) {
        panel.style.display = 'none';
        return;
    }
    panel.style.display = 'block';
    document.getElementById('histHeading').textContent = 'Frame times (1 ms buckets, budget ' + milliseconds(model.budgetMs) + ')';
    drawHistogram();
}

function drawHistogram() {
    const canvas = document.getElementById('histCanvas');
    const width = canvas.clientWidth;
    if (!model || width === 0)
        return;
    const ratio = window.devicePixelRatio || 1;
    const height = 120;
    canvas.width = Math.floor(width * ratio);
    canvas.height = Math.floor(height * ratio);
    const context = canvas.getContext('2d');
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.clearRect(0, 0, width, height);
    histHits = [];
    const buckets = new Map();
    let lastBucket = 0;
    for (const frame of model.frames) {
        if (frame.measured)
            continue;
        const length = frame.end - frame.start;
        const bucket = Math.floor(length);
        lastBucket = Math.max(lastBucket, bucket);
        const entry = buckets.get(bucket) ?? { bucket: bucket, frames: [], count: 0 };
        entry.frames.push(frame);
        entry.count++;
        buckets.set(bucket, entry);
    }
    const values = [...buckets.values()].sort(function (a, b) { return a.bucket - b.bucket; });
    const maxCount = Math.max.apply(null, values.map(function (entry) { return entry.count; }));
    const left = 36;
    const right = 12;
    const top = 8;
    const bottom = 18;
    const plotWidth = Math.max(width - left - right, 10);
    const plotHeight = height - top - bottom;
    const barWidth = Math.max(plotWidth / (lastBucket + 1), 1);
    const foreground = themeColor('--vscode-foreground', '#ccc');
    const good = themeColor('--vscode-charts-green', '#89d185');
    const late = themeColor('--vscode-charts-yellow', '#cca700');
    const slow = themeColor('--vscode-charts-red', '#f14c4c');
    const y = function (count) { return top + plotHeight - (count / maxCount) * plotHeight; };
    for (const entry of values) {
        const x0 = left + entry.bucket * barWidth;
        const middle = entry.bucket + 0.5;
        context.fillStyle = middle <= model.budgetMs * 1.03 ? good : middle <= model.budgetMs * 2.04 ? late : slow;
        context.globalAlpha = histSelected === -1 || histSelected === entry.bucket ? 0.9 : 0.3;
        context.fillRect(x0, y(entry.count), Math.max(barWidth - 1, 1), top + plotHeight - y(entry.count));
        context.globalAlpha = 1;
        histHits.push({ x0: x0, x1: x0 + Math.max(barWidth, 1), y0: top, y1: top + plotHeight, entry: entry });
    }
    const budgetX = left + model.budgetMs * barWidth;
    context.strokeStyle = foreground;
    context.globalAlpha = 0.6;
    context.beginPath();
    context.moveTo(budgetX, top);
    context.lineTo(budgetX, top + plotHeight);
    context.stroke();
    context.globalAlpha = 1;
    context.fillStyle = foreground;
    context.font = '11px ' + getComputedStyle(document.body).fontFamily;
    context.textBaseline = 'middle';
    context.fillText('0 ms', left, height - 8);
    context.fillText((lastBucket + 1) + ' ms', left + plotWidth - 32, height - 8);
    context.fillText('budget ' + model.budgetMs.toFixed(1) + ' ms', Math.min(budgetX + 4, width - 96), top + 6);
    context.globalAlpha = 0.7;
    context.fillText(String(maxCount), 4, top + 4);
    context.globalAlpha = 1;
}

function histogramHit(x, y) {
    for (const hit of histHits) {
        if (x >= hit.x0 && x <= hit.x1 && y >= hit.y0 && y <= hit.y1)
            return hit;
    }
    return null;
}

document.getElementById('histCanvas').addEventListener('mousemove', function (event) {
    const tip = document.getElementById('histTip');
    const hit = histogramHit(event.offsetX, event.offsetY);
    if (!hit) {
        tip.style.display = 'none';
        return;
    }
    const panel = document.getElementById('histogram').getBoundingClientRect();
    tip.textContent = hit.entry.count + (hit.entry.count === 1 ? ' frame' : ' frames') + ' of ' + hit.entry.bucket + ' to ' +
        (hit.entry.bucket + 1) + ' ms (click to select them)';
    tip.style.display = 'block';
    tip.style.left = (event.clientX - panel.left + 12) + 'px';
    tip.style.top = (event.clientY - panel.top + 12) + 'px';
});
document.getElementById('histCanvas').addEventListener('mouseleave', function () {
    document.getElementById('histTip').style.display = 'none';
});
document.getElementById('histCanvas').addEventListener('click', function (event) {
    const hit = histogramHit(event.offsetX, event.offsetY);
    if (!hit)
        return;
    if (histSelected === hit.entry.bucket) {
        histSelected = -1;
    } else {
        histSelected = hit.entry.bucket;
        const first = hit.entry.frames[0];
        const last = hit.entry.frames[hit.entry.frames.length - 1];
        const length = last.end - first.start;
        const pad = Math.max(length * 0.1, (last.end - last.start) * 0.5);
        view = { start: Math.max(0, first.start - pad), end: last.end + pad };
    }
    draw();
});

function drawFlame() {
    const section = document.getElementById('flame');
    const cpu = model.cpu;
    if (!cpu || cpu.samples.length === 0) {
        section.style.display = 'none';
        return;
    }
    section.style.display = 'block';
    const root = { name: 'all', count: 0, children: new Map(), lines: new Map() };
    let deepest = 0;
    for (const sample of cpu.samples) {
        if (sample.thread !== (cpuThread === null ? cpu.mainThread : cpuThread) || sample.time < view.start || sample.time > view.end)
            continue;
        const stack = cpu.stacks[sample.stack] || [];
        const lines = cpu.lines[sample.stack] || [];
        root.count++;
        let node = root;
        for (let index = stack.length - 1, depth = 1; index >= 0 && depth < FLAME_DEPTH; index--, depth++) {
            let child = node.children.get(stack[index]);
            if (!child) {
                child = { name: stack[index], count: 0, children: new Map(), lines: new Map() };
                node.children.set(stack[index], child);
            }
            child.count++;
            if (lines[index])
                child.lines.set(lines[index], (child.lines.get(lines[index]) || 0) + 1);
            node = child;
            deepest = Math.max(deepest, depth);
        }
    }
    const shown = root.count;
    showThreadChoice(cpu);
    showCalls(root, cpu);
    document.getElementById('flameHeading').textContent = 'CPU samples in range: ' + shown +
        (cpu.hz ? ' (' + cpu.hz + ' Hz' + (cpu.dropped ? ', ' + cpu.dropped + ' dropped' : '') + ')' : '');
    const flameCanvas = document.getElementById('flameCanvas');
    const ratio = window.devicePixelRatio || 1;
    const width = flameCanvas.clientWidth;
    const height = (deepest + 1) * FLAME_ROW + 4;
    flameCanvas.style.height = height + 'px';
    flameCanvas.width = Math.floor(width * ratio);
    flameCanvas.height = Math.floor(height * ratio);
    const context = flameCanvas.getContext('2d');
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.font = '11px ' + getComputedStyle(document.body).fontFamily;
    context.textBaseline = 'middle';
    context.clearRect(0, 0, width, height);
    flameHits = [];
    if (shown === 0)
        return;
    const place = function (node, x0, x1, depth) {
        if (x1 - x0 < 0.5)
            return;
        const y = depth * FLAME_ROW;
        const delta = flameDiffOn && flameDiffMap ? flameDiffMap[node.name] ?? 0 : 0;
        if (depth === 0)
            context.fillStyle = themeColor('--vscode-panel-border', '#444');
        else if (flameDiffOn && flameDiffMap)
            context.fillStyle = delta > 0 ? themeColor('--vscode-charts-red', '#f14c4c') : delta < 0
                ? themeColor('--vscode-charts-blue', '#3794ff') : themeColor('--vscode-panel-border', '#666');
        else
            context.fillStyle = colorOf(node.name);
        context.globalAlpha = depth === 0 || matches(node.name) ? 0.9 : 0.15;
        if (depth > 0 && flameDiffOn && flameDiffMap && delta !== 0)
            context.globalAlpha *= 0.35 + Math.min(0.65, Math.abs(delta) * 1.5);
        context.fillRect(x0, y + 1, Math.max(x1 - x0 - 1, 1), FLAME_ROW - 2);
        context.globalAlpha = 1;
        if (x1 - x0 > 30) {
            context.fillStyle = depth === 0 ? themeColor('--vscode-foreground', '#ccc') : '#000';
            context.save();
            context.beginPath();
            context.rect(x0, y, x1 - x0 - 2, FLAME_ROW);
            context.clip();
            context.fillText(node.name, x0 + 3, y + FLAME_ROW / 2);
            context.restore();
        }
        // The line the bar's samples were at most: the hover names it, and a click opens it.
        const top = depth > 0 && node.lines ? [...node.lines.entries()].sort(function (a, b) { return b[1] - a[1]; })[0] : undefined;
        flameHits.push({ x0: x0, x1: x1, y0: y, y1: y + FLAME_ROW, site: top ? node.name + ' (' + top[0] + ')' : undefined,
            text: node.name + ': ' + node.count + ' samples, ' + (node.count / shown * 100).toFixed(1) + '%' +
            (top ? ', mostly at ' + top[0] + (top[1] < node.count ? ' (' + (top[1] / node.count * 100).toFixed(0) + '% of them)' : '') +
                '. Click to open that line' : '') +
            (flameDiffOn && flameDiffMap && depth > 0 ? ', ' + ((flameDiffMap[node.name] ?? 0) >= 0 ? '+' : '') +
                (flameDiffMap[node.name] ?? 0).toFixed(2) + ' self samples/frame (after - before)' : '') });
        let x = x0;
        const children = [...node.children.values()].sort(function (a, b) { return b.count - a.count; });
        for (const child of children) {
            const span = (x1 - x0) * child.count / node.count;
            place(child, x, x + span, depth + 1);
            x += span;
        }
    };
    place(root, 0, width, 0);
}

// The pictures of a frame's draws: the one after the draw step names, scaled up, with the draw's details beside it.
// A call site without its namespace and folders: DrawTerrain (main.cpp:288).
function shortSite(site) {
    return String(site || '').replace(/\(anonymous namespace\)::/g, '').replace(/\(([^()]*[\\/])?([^()\\/]+:\d+)\)/, '($2)');
}

function grouped(value) {
    return Math.round(value).toLocaleString('en-US');
}

// The NV2A pipeline panel's cards: the draws that carry pipeline facts, grouped by call site and by what the GPU was
// set up to do for them (vertex source and program, texture units, combiner stages, output tests). GPU time and pixels
// come from the captured frame's draws; counts are per frame over the whole capture. The costliest card comes first.
function nv2aCards() {
    if (!model || !model.nv2a)
        return [];
    const setups = new Map();
    for (const setup of model.nv2a.combinerSetups)
        setups.set(setup.setup, setup);
    const programs = new Map();
    for (const program of model.nv2a.programs)
        programs.set(program.serial, program);
    const findingNames = new Map();
    for (const finding of model.nv2a.findings)
        findingNames.set(finding.id, finding.what);
    const drawnFrames = new Set();
    const cards = new Map();
    for (const draw of model.draws) {
        const pipeline = draw.pipeline;
        if (!pipeline)
            continue;
        drawnFrames.add(draw.frame);
        const setup = setups.get(pipeline.setup);
        const units = draw.sampling ? draw.sampling.units : [];
        const key = [draw.site, pipeline.primitive, pipeline.indexed, pipeline.vertexSource, pipeline.vertexBytes, pipeline.program,
            pipeline.programSerial, pipeline.lights, pipeline.depthCulling, pipeline.blend, pipeline.alphaTest, pipeline.depthWrite,
            setup ? [setup.stages, setup.deadStages.join(','), setup.copyOnlyStages.join(','), setup.readsTextureUnits.join(',')].join('/') : '',
            units.map(function (unit) { return [unit.enabled, unit.minify, unit.anisotropy, unit.mipmaps, unit.compressed].join('/'); }).join(';')].join('|');
        let card = cards.get(key);
        if (!card) {
            card = { site: draw.site, time: draw.time, pipeline: pipeline, setup: setup || null, units: units,
                program: pipeline.program ? programs.get(pipeline.programSerial) || null : null,
                draws: 0, elements: 0, measured: 0, gpuMilliseconds: 0, measuredMilliseconds: 0, pixels: 0, findings: new Map() };
            cards.set(key, card);
        }
        card.draws++;
        card.elements += draw.elements || 0;
        if (draw.gpuMilliseconds !== undefined) {
            // The card's time is the draws' time on a typical frame; the time in the measured frame is kept beside it.
            card.measured++;
            card.gpuMilliseconds += draw.typicalGpuMilliseconds !== undefined ? draw.typicalGpuMilliseconds : draw.gpuMilliseconds;
            card.measuredMilliseconds += draw.gpuMilliseconds;
            card.pixels += draw.pixels || 0;
        }
        for (const id of draw.findings || [])
            card.findings.set(id, findingNames.get(id) || id);
    }
    // A single copy-only stage is the normal fixed-function set-up, so it is no finding without a dead stage (the report says the same).
    for (const card of cards.values()) {
        if (card.findings.has('F1') && !(card.setup && card.setup.deadStages.length > 0))
            card.findings.delete('F1');
    }
    const frames = Math.max(drawnFrames.size, 1);
    const list = [...cards.values()];
    for (const card of list) {
        card.drawsPerFrame = card.draws / frames;
        card.elementsPerFrame = card.elements / frames;
        card.slotLoad = card.program && card.program.slots ? card.program.slots * card.elementsPerFrame : 0;
    }
    list.sort(function (a, b) {
        return b.gpuMilliseconds - a.gpuMilliseconds || b.slotLoad - a.slotLoad || b.elementsPerFrame - a.elementsPerFrame;
    });
    return list;
}

const NV2A_CARD = 150;         // one card's height
const NV2A_LABEL = 84;         // the row labels' column
const NV2A_PROGRAM_SLOTS = 136;
const NV2A_STAGES = 8;
const NV2A_SHOWN = 6;          // cards drawn; the rest are counted under the panel

function showNv2a() {
    const section = document.getElementById('nv2a');
    const cards = nv2aCards();
    if (cards.length === 0) {
        section.style.display = 'none';
        return;
    }
    section.style.display = 'block';
    const measured = cards.some(function (card) { return card.measured > 0; });
    document.getElementById('nv2aHeading').textContent = 'NV2A pipeline by call site' +
        (measured ? ' (GPU time and pixels from the captured frame, costliest first)' : ' (no captured frame: capture with --for gpu for GPU time and pixels)');
    const hidden = cards.length - Math.min(cards.length, NV2A_SHOWN);
    document.getElementById('nv2aNote').textContent = 'Combiner stages: filled = its result reaches the pixel, struck = dead (computed, never used), ' +
        'striped = copy only, outline = not enabled. Click a card to open its call site.' +
        (hidden > 0 ? ' ' + hidden + ' more call site' + (hidden === 1 ? '' : 's') + ' with less GPU time are in the tables below.' : '');
    drawNv2a();
}

function drawNv2a() {
    const canvas = document.getElementById('nv2aCanvas');
    const width = canvas.clientWidth;
    if (!model || !model.nv2a || width === 0)
        return;
    const cards = nv2aCards().slice(0, NV2A_SHOWN);
    if (cards.length === 0)
        return;
    const ratio = window.devicePixelRatio || 1;
    const height = cards.length * NV2A_CARD;
    canvas.style.height = height + 'px';
    canvas.width = Math.floor(width * ratio);
    canvas.height = Math.floor(height * ratio);
    const context = canvas.getContext('2d');
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.clearRect(0, 0, width, height);
    const family = getComputedStyle(document.body).fontFamily;
    const foreground = themeColor('--vscode-foreground', '#ccc');
    const border = themeColor('--vscode-panel-border', '#555');
    const good = themeColor('--vscode-charts-green', '#89d185');
    const warn = themeColor('--vscode-charts-yellow', '#cca700');
    const bad = themeColor('--vscode-charts-red', '#f14c4c');
    const blue = themeColor('--vscode-charts-blue', '#3794ff');
    const maxGpu = Math.max.apply(null, cards.map(function (card) { return card.gpuMilliseconds; }).concat([0.001]));
    const text = function (value, x, y, color, alpha, bold) {
        context.font = (bold ? '600 ' : '') + '12px ' + family;
        context.fillStyle = color || foreground;
        context.globalAlpha = alpha === undefined ? 1 : alpha;
        context.fillText(value, x, y);
        const measuredWidth = context.measureText(value).width;
        context.globalAlpha = 1;
        return x + measuredWidth;
    };
    context.textBaseline = 'middle';
    nv2aHits = [];
    cards.forEach(function (card, index) {
        const top = index * NV2A_CARD;
        const has = function (id) { return card.findings.has(id); };
        nv2aHits.push({ y0: top, y1: top + NV2A_CARD, card: card });
        if (index > 0) {
            context.strokeStyle = border;
            context.beginPath();
            context.moveTo(0, top + 0.5);
            context.lineTo(width, top + 0.5);
            context.stroke();
        }
        // Title: the call site, then what it cost in the captured frame, and a bar of its share of the costliest card.
        let x = text(shortSite(card.site), 0, top + 14, foreground, search && !matches(card.site) ? 0.35 : 1, true);
        const screen = model.nv2a && model.nv2a.targets && model.nv2a.targets.length > 0 ? model.nv2a.targets[0].width * model.nv2a.targets[0].height : 0;
        const fill = screen > 0 && card.pixels >= 1.5 * screen ? ' (' + (card.pixels / screen).toFixed(1) + ' times the ' + model.nv2a.targets[0].width + 'x' + model.nv2a.targets[0].height + ' target)' : '';
        const slowed = card.measuredMilliseconds > card.gpuMilliseconds * 1.1 ? ' (' + milliseconds(card.measuredMilliseconds) + ' in the measured frame)' : '';
        const cost = card.measured > 0 ? milliseconds(card.gpuMilliseconds) + ' GPU' + slowed + ', ' + grouped(card.pixels) + ' pixels written' + fill : 'GPU time not captured';
        const perFrame = Math.abs(card.drawsPerFrame - Math.round(card.drawsPerFrame)) < 0.05 ? String(Math.round(card.drawsPerFrame)) : card.drawsPerFrame.toFixed(1);
        x = text('   ' + cost + ', ' + perFrame + ' draw' + (perFrame === '1' ? '' : 's') + ' a frame', x, top + 14, foreground, 0.85);
        const barLeft = NV2A_LABEL, barWidth = Math.max(width - NV2A_LABEL - 12, 40);
        context.globalAlpha = 0.25;
        context.fillStyle = border;
        context.fillRect(barLeft, top + 26, barWidth, 6);
        context.globalAlpha = 1;
        if (card.measured > 0) {
            context.fillStyle = card.gpuMilliseconds >= model.budgetMs * 0.5 ? bad : card.gpuMilliseconds >= model.budgetMs * 0.15 ? warn : blue;
            context.fillRect(barLeft, top + 26, Math.max(barWidth * card.gpuMilliseconds / maxGpu, 2), 6);
        }
        text('GPU time', 0, top + 29, foreground, 0.7);

        // Vertices: how many, how large, where from, and the vertex program's length against the NV2A's 136 slots.
        const pipeline = card.pipeline;
        let y = top + 48;
        text('Vertices', 0, y, foreground, 0.7);
        const heavy = has('F9');
        x = text(grouped(card.elementsPerFrame) + ' a frame, ' + pipeline.vertexBytes + ' B each, ' + (pipeline.indexed ? 'indexed ' : '') + pipeline.primitive +
            ' from ' + (pipeline.vertexSource === 'immediate' ? 'glBegin' : 'a ' + pipeline.vertexSource), NV2A_LABEL, y, foreground);
        if (card.program && card.program.slots) {
            const slots = card.program.slots;
            x += 16;
            const slotWidth = width < 1200 ? 1.5 : 2, stripWidth = NV2A_PROGRAM_SLOTS * slotWidth;
            context.strokeStyle = border;
            context.strokeRect(x + 0.5, y - 5.5, stripWidth, 11);
            context.fillStyle = heavy ? bad : slots > 60 ? warn : good;
            context.fillRect(x + 1, y - 5, Math.min(slots, NV2A_PROGRAM_SLOTS) * slotWidth - 1, 10);
            x += stripWidth + 8;
            text('vertex program: ' + slots + ' of ' + NV2A_PROGRAM_SLOTS + ' slots, ' + compact(Math.round(card.slotLoad)) + ' slot runs a frame',
                x, y, heavy ? bad : foreground);
        } else {
            text(',  ' + (pipeline.program ? 'vertex program' : 'fixed function' + (pipeline.lights ? ', ' + pipeline.lights + ' light' + (pipeline.lights === 1 ? '' : 's') : '')),
                x, y, foreground, 0.85);
        }

        // Textures: the four units, with what each costs to sample.
        y = top + 68;
        text('Textures', 0, y, foreground, 0.7);
        const reads = card.setup ? card.setup.readsTextureUnits.concat(card.setup.shaderReadTextureUnits || []) : null;
        const unitWidth = Math.min(Math.floor((width - NV2A_LABEL - 12) / 4) - 6, 230);
        for (let unit = 0; unit < 4; unit++) {
            const state = card.units[unit];
            const left = NV2A_LABEL + unit * (unitWidth + 6);
            const unread = state && state.enabled && reads !== null && reads.indexOf(unit) < 0;
            const costly = state && state.enabled && ((state.anisotropy > 1 && has('F4')) || (!state.mipmaps && has('F5')) || (unread && has('F2')));
            context.strokeStyle = costly ? bad : border;
            context.globalAlpha = state && state.enabled ? 1 : 0.5;
            context.strokeRect(left + 0.5, y - 8.5, unitWidth, 17);
            context.globalAlpha = 1;
            let label = unit + ': off';
            if (state && state.enabled) {
                label = unit + ': ' + state.minify + (state.mipmaps ? '' : ', no mipmaps') + (state.anisotropy > 1 ? ', ' + state.anisotropy + 'x anisotropic' : '') +
                    (state.compressed ? ', compressed' : '') + (unread ? ', never read' : '');
            }
            text(label, left + 5, y, costly ? bad : foreground, state && state.enabled ? 1 : 0.5);
        }

        // Combiners: the eight stages and the final combiner.
        y = top + 90;
        text('Combiners', 0, y, foreground, 0.7);
        const setup = card.setup;
        const box = 22, gap = 4;
        let live = 0;
        for (let stage = 0; stage < NV2A_STAGES; stage++) {
            const left = NV2A_LABEL + stage * (box + gap);
            const enabled = setup && setup.stages !== null && stage < setup.stages;
            const dead = enabled && setup.deadStages.indexOf(stage) >= 0;
            const copy = enabled && !dead && setup.copyOnlyStages.indexOf(stage) >= 0;
            if (enabled && !dead && !copy) {
                live++;
                context.fillStyle = good;
                context.fillRect(left, y - 9, box, 18);
            } else if (dead) {
                context.globalAlpha = 0.3;
                context.fillStyle = foreground;
                context.fillRect(left, y - 9, box, 18);
                context.globalAlpha = 1;
                context.strokeStyle = bad;
                context.lineWidth = 2;
                context.beginPath();
                context.moveTo(left + 2, y + 7);
                context.lineTo(left + box - 2, y - 7);
                context.stroke();
                context.lineWidth = 1;
            } else if (copy) {
                context.strokeStyle = has('F1') ? warn : border;
                context.strokeRect(left + 0.5, y - 8.5, box - 1, 17);
                context.beginPath();
                for (let stripe = 4; stripe < box; stripe += 5) {
                    context.moveTo(left + stripe, y - 8);
                    context.lineTo(left + stripe, y + 8);
                }
                context.stroke();
            } else {
                context.globalAlpha = 0.4;
                context.strokeStyle = border;
                context.strokeRect(left + 0.5, y - 8.5, box - 1, 17);
                context.globalAlpha = 1;
            }
            context.font = '11px ' + family;
            context.fillStyle = enabled && !dead && !copy ? '#000' : foreground;
            context.globalAlpha = enabled ? 1 : 0.4;
            context.fillText(String(stage), left + box / 2 - 3, y);
            context.globalAlpha = 1;
        }
        x = NV2A_LABEL + NV2A_STAGES * (box + gap) + 4;
        x = text('→', x, y, foreground, 0.7) + 6;
        context.strokeStyle = border;
        context.strokeRect(x + 0.5, y - 8.5, 40, 17);
        text('final', x + 6, y, foreground, 0.9);
        x += 52;
        if (setup && setup.stages !== null) {
            const deadCount = setup.deadStages.length, copyCount = setup.copyOnlyStages.length;
            const wasteful = has('F1');
            text(setup.stages + ' stage' + (setup.stages === 1 ? '' : 's') + ' enabled, ' + live + ' used' +
                (deadCount ? ', ' + deadCount + ' dead' : '') + (copyCount ? ', ' + copyCount + ' copy only' : '') +
                (setup.readsTextureUnits.length ? ', reads texture ' + setup.readsTextureUnits.join(' and ') : ', reads no texture'),
                x, y, wasteful ? bad : foreground);
        } else {
            text('combiner set-up not recorded', x, y, foreground, 0.6);
        }

        // Output: the tests and writes each pixel goes through.
        y = top + 112;
        text('Output', 0, y, foreground, 0.7);
        const culling = pipeline.depthCulling ? 'depth culling on' : 'depth culling off (' + pipeline.depthCullingOff.join(', ') + ')';
        x = text(culling, NV2A_LABEL, y, pipeline.depthCulling ? foreground : bad);
        x = text(', blending ' + (pipeline.blend ? 'on' : 'off') + ', alpha test ' + (pipeline.alphaTest ? 'on' : 'off') + ', depth write ' +
            (pipeline.depthWrite ? 'on' : 'off') + (pipeline.stencil ? ', stencil on' : ''), x, y, foreground, 0.85);
        y = top + 132;
        text('Findings', 0, y, foreground, 0.7);
        if (card.findings.size > 0)
            text([...card.findings.values()].join(' · '), NV2A_LABEL, y, bad);
        else
            text('none', NV2A_LABEL, y, foreground, 0.6);
    });
}

function showStep() {
    const section = document.getElementById('steps');
    const pictures = model.pictures;
    if (!pictures || pictures.draws.length === 0) {
        section.style.display = 'none';
        return;
    }
    section.style.display = 'block';
    step = Math.max(0, Math.min(step, pictures.draws.length - 1));
    const draw = pictures.draws[step];
    const picture = pictures.byOffset[draw.picture];
    document.getElementById('stepsHeading').textContent = 'Frame replay: draw ' + (step + 1) + ' of ' + pictures.draws.length +
        ' ([ and ] step)';
    const slider = document.getElementById('stepSlider');
    slider.max = String(pictures.draws.length - 1);
    slider.value = String(step);
    const stepCanvas = document.getElementById('stepCanvas');
    stepCanvas.width = picture.width;
    stepCanvas.height = picture.height;
    stepCanvas.style.width = (picture.width * STEP_SCALE) + 'px';
    stepCanvas.style.height = (picture.height * STEP_SCALE) + 'px';
    const context = stepCanvas.getContext('2d');
    const image = context.createImageData(picture.width, picture.height);
    const bytes = atob(picture.data);
    for (let index = 0; index < picture.width * picture.height; index++) {
        const pixel = bytes.charCodeAt(index * 2) | (bytes.charCodeAt(index * 2 + 1) << 8);
        const row = Math.floor(index / picture.width);
        const column = index % picture.width;
        const target = ((draw.upsideDown ? picture.height - 1 - row : row) * picture.width + column) * 4;
        image.data[target] = ((pixel >> 11) & 31) * 255 / 31;
        image.data[target + 1] = ((pixel >> 5) & 63) * 255 / 63;
        image.data[target + 2] = (pixel & 31) * 255 / 31;
        image.data[target + 3] = 255;
    }
    context.putImageData(image, 0, 0);
    const sent = model.drawGroups.filter(function (name, bit) { return (draw.groups & (1 << bit)) !== 0; });
    const lines = [['render target', picture.width + ' x ' + picture.height + ' (downscaled)'], ['span', draw.span || '(no span)'], ['call site', draw.site],
        ['CPU', (draw.milliseconds * 1000).toFixed(1) + ' µs'], ['elements', String(draw.elements)], ['state groups sent', sent.length ? sent.join(', ') : 'none'],
        ['client arrays staged', draw.stagedBytes + ' bytes']];
    document.getElementById('stepInfo').innerHTML = '<table>' + lines.map(function (line) {
        return '<tr><td>' + escapeText(line[0]) + '</td><td style="text-align:left">' + escapeText(line[1]) + '</td></tr>';
    }).join('') + '</table>';
}

function nearestValue(counter, time) {
    let best = counter.points[0];
    for (const point of counter.points) {
        if (point[0] <= time)
            best = point;
        else
            break;
    }
    return best ? best[1] : '';
}

function showTip(event) {
    const box = canvas.getBoundingClientRect();
    const px = event.clientX - box.left;
    const py = event.clientY - box.top;
    const hit = hitAt(event);
    canvas.style.cursor = hit && hit.site ? 'pointer' : 'grab';
    if (!hit) {
        tip.style.display = 'none';
        return;
    }
    const time = view.start + (px - GUTTER) / ((canvas.clientWidth - GUTTER) / (view.end - view.start));
    tip.textContent = hit.counter ? hit.counter.name + ': ' + nearestValue(hit.counter, time) + ' at ' + milliseconds(time) : hit.text;
    tip.style.display = 'block';
    tip.style.left = Math.min(px + 12, canvas.clientWidth - tip.offsetWidth - 4) + 'px';
    tip.style.top = (py + 14) + 'px';
}

canvas.addEventListener('wheel', function (event) {
    event.preventDefault();
    const box = canvas.getBoundingClientRect();
    const scale = (canvas.clientWidth - GUTTER) / (view.end - view.start);
    const at = view.start + (event.clientX - box.left - GUTTER) / scale;
    const factor = event.deltaY > 0 ? 1.25 : 0.8;
    const length = Math.max((view.end - view.start) * factor, 0.05);
    const share = (at - view.start) / (view.end - view.start);
    view = { start: at - share * length, end: at - share * length + length };
    draw();
}, { passive: false });
function hitAt(event) {
    const box = canvas.getBoundingClientRect();
    const px = event.clientX - box.left;
    const py = event.clientY - box.top;
    return [...hits].reverse().find(function (item) { return px >= item.x0 && px <= item.x1 && py >= item.y0 && py <= item.y1; });
}

canvas.addEventListener('mousedown', function (event) {
    drag = { x: event.clientX, start: view.start, end: view.end, hit: hitAt(event) };
    canvas.style.cursor = 'grabbing';
});
// A click that does not drag, on a file call or a blocking wait with a call site, opens that line in the editor.
window.addEventListener('mouseup', function (event) {
    if (drag && Math.abs(event.clientX - drag.x) < 3 && drag.hit && drag.hit.site)
        vscodeApi.postMessage({ type: 'source', site: drag.hit.site });
    drag = null;
    canvas.style.cursor = 'grab';
});
window.addEventListener('mousemove', function (event) {
    if (drag) {
        const scale = (canvas.clientWidth - GUTTER) / (drag.end - drag.start);
        const shift = (event.clientX - drag.x) / scale;
        view = { start: drag.start - shift, end: drag.end - shift };
        draw();
        return;
    }
    if (event.target === canvas)
        showTip(event);
    else
        tip.style.display = 'none';
});
canvas.addEventListener('mouseleave', function () { tip.style.display = 'none'; });
const flameCanvas = document.getElementById('flameCanvas');
const flameTip = document.getElementById('flameTip');
flameCanvas.addEventListener('mousemove', function (event) {
    const box = flameCanvas.getBoundingClientRect();
    const px = event.clientX - box.left;
    const py = event.clientY - box.top;
    const hit = flameHits.find(function (item) { return px >= item.x0 && px <= item.x1 && py >= item.y0 && py <= item.y1; });
    if (!hit) {
        flameTip.style.display = 'none';
        return;
    }
    flameTip.textContent = hit.text;
    flameTip.style.display = 'block';
    flameCanvas.style.cursor = hit.site ? 'pointer' : 'default';
    flameTip.style.left = Math.min(px + 24, flameCanvas.clientWidth - flameTip.offsetWidth) + 'px';
    flameTip.style.top = (flameCanvas.offsetTop + py + 14) + 'px';
});
flameCanvas.addEventListener('mouseleave', function () { flameTip.style.display = 'none'; });
flameCanvas.addEventListener('click', function (event) {
    const box = flameCanvas.getBoundingClientRect();
    const px = event.clientX - box.left;
    const py = event.clientY - box.top;
    const hit = flameHits.find(function (item) { return px >= item.x0 && px <= item.x1 && py >= item.y0 && py <= item.y1; });
    if (hit && hit.site)
        vscodeApi.postMessage({ type: 'source', site: hit.site });
});
canvas.addEventListener('dblclick', function () {
    fit();
    draw();
});
window.addEventListener('resize', draw);

function goToFrame(frame) {
    const length = frame.end - frame.start;
    view = { start: frame.start - length * 0.5, end: frame.end + length * 0.5 };
    draw();
    canvas.scrollIntoView({ block: 'nearest' });
}

function goToTime(time) {
    view = { start: Math.max(0, time - 100), end: time + 100 };
    draw();
    canvas.scrollIntoView({ block: 'nearest' });
}

function matches(text) {
    return !search || String(text).toLowerCase().indexOf(search) >= 0;
}

// A table of lines under a title; a click on a line calls onClick with its index. While searching, only the lines that
// hold the text stay (a table left with none is not shown).
function table(title, headings, lines, onClick, rowStyle) {
    const section = document.createElement('section');
    if (search && !onClick) {
        lines = lines.filter(function (cells) { return cells.some(function (cell) { return matches(typeof cell === 'object' ? cell.stack : cell); }); });
        if (lines.length === 0)
            section.style.display = 'none';
    }
    const tips = {
        'function': 'Function name and samples; a large self share means that function itself is the cost.',
        'inclusive': 'Time or samples while the function is on the stack, including callees.',
        'self': 'Time or samples spent in the function itself.',
        'share': 'Share of the thread or capture samples.', 'calls': 'Calls or draws a frame.',
        'span': 'Named span; large self time identifies the subsystem.',
        'longest': 'Longest single call of the span or wait.', 'line': 'Title source line responsible.',
        'where': 'Call site (function and file:line) that caused the record.',
        'advice': 'Suggested fix; read the feature page before changing code.',
        'size': 'Bytes or kilobytes; compare with free memory before adding more.',
        'created at': 'Creation call site; use it to find the upload or allocation.',
    };
    const headingCells = headings.map(function (heading) {
        const tip = tips[heading] ? ' title="' + escapeText(tips[heading]) + '"' : '';
        return '<th' + tip + '>' + escapeText(heading) + '</th>';
    }).join('');
    let html = '<h2>' + escapeText(title) + '</h2><table><tr>' + headingCells + '</tr>';
    lines.forEach(function (cells, index) {
        const style = rowStyle ? rowStyle(index) : '';
        html += '<tr' + (onClick ? ' class="go" data-index="' + index + '"' : '') + (style ? ' style="' + escapeText(style) + '"' : '') + '>' + cells.map(function (cell) {
            // A site ("function (file:line)") opens its line in the editor; a stack is shown smaller.
            if (typeof cell === 'object')
                return '<td class="stack">' + escapeText(cell.stack) + '</td>';
            if (/\([^()]+:\d+\)$/.test(cell))
                return '<td class="source" data-site="' + escapeText(cell) + '" title="open this line">' + escapeText(cell) + '</td>';
            return '<td>' + escapeText(cell) + '</td>';
        }).join('') + '</tr>';
    });
    section.innerHTML = html + '</table>';
    section.querySelectorAll('td.source').forEach(function (cell) {
        cell.addEventListener('click', function (event) {
            event.stopPropagation();
            vscodeApi.postMessage({ type: 'source', site: cell.getAttribute('data-site') });
        });
    });
    if (onClick) {
        section.querySelectorAll('tr.go').forEach(function (row) {
            row.addEventListener('click', function () { onClick(Number(row.getAttribute('data-index'))); });
        });
    }
    return section;
}

function showSpanHistogram() {
    const panel = document.getElementById('spanHist');
    const select = document.getElementById('spanSelect');
    if (!model || model.summary.spans.length === 0) {
        panel.style.display = 'none';
        return;
    }
    panel.style.display = 'block';
    if (select.options.length === 0) {
        for (const entry of model.summary.spans) {
            const option = document.createElement('option');
            option.value = entry.name;
            option.textContent = entry.name;
            select.appendChild(option);
        }
        select.addEventListener('change', function () {
            spanStats = null;
            requestSpanStats();
        });
    }
    if (!spanStats)
        requestSpanStats();
}

function requestSpanStats() {
    const select = document.getElementById('spanSelect');
    if (!model || select.options.length === 0)
        return;
    const name = select.value;
    const id = ++spanRequestId;
    vscodeApi.postMessage({ type: 'spanHistogram', id: id, name: name,
        start: rangeTables ? view.start : undefined, end: rangeTables ? view.end : undefined });
}

function drawSpanHistogram() {
    const panel = document.getElementById('spanHist');
    if (!model || model.summary.spans.length === 0)
        return;
    panel.style.display = 'block';
    const info = document.getElementById('spanHistInfo');
    const canvas = document.getElementById('spanHistCanvas');
    const width = canvas.clientWidth;
    if (width === 0)
        return;
    const height = 100;
    const ratio = window.devicePixelRatio || 1;
    canvas.width = Math.floor(width * ratio);
    canvas.height = Math.floor(height * ratio);
    const context = canvas.getContext('2d');
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.clearRect(0, 0, width, height);
    spanHits = [];
    if (!spanStats) {
        info.textContent = 'selecting...';
        return;
    }
    const stats = spanStats;
    info.textContent = stats.calls === 0 ? 'no spans of ' + stats.name + ' in range' :
        stats.calls + ' spans: p50 ' + milliseconds(stats.p50) + ', p99 ' + milliseconds(stats.p99) + ', max ' + milliseconds(stats.max) +
        ' — click a bucket to jump to a span';
    if (stats.calls === 0)
        return;
    const highest = Math.max.apply(null, stats.buckets.map(function (bucket) { return bucket.count; }).concat([1]));
    const barWidth = width / stats.buckets.length;
    const plotHeight = height - 18;
    context.font = '11px ' + getComputedStyle(document.body).fontFamily;
    context.textBaseline = 'middle';
    const color = themeColor('--vscode-charts-blue', '#3794ff');
    stats.buckets.forEach(function (bucket, index) {
        const x0 = index * barWidth;
        const barHeight = bucket.count / highest * plotHeight;
        context.fillStyle = color;
        context.globalAlpha = bucket.count > 0 ? 0.8 : 0.2;
        context.fillRect(x0 + 1, plotHeight - barHeight, Math.max(barWidth - 2, 1), Math.max(barHeight, 1));
        context.globalAlpha = 1;
        if (bucket.count > 0)
            spanHits.push({ x0: x0, x1: x0 + barWidth, bucket: bucket, index: index });
    });
    context.fillStyle = themeColor('--vscode-foreground', '#ccc');
    context.fillText(milliseconds(0), 0, height - 6);
    const lastLabel = milliseconds(stats.max);
    context.fillText(lastLabel, Math.max(0, width - context.measureText(lastLabel).width), height - 6);
}

document.getElementById('spanHistCanvas').addEventListener('click', function (event) {
    if (!model || !spanStats)
        return;
    const box = event.target.getBoundingClientRect();
    const px = event.clientX - box.left;
    const hit = spanHits.find(function (item) { return px >= item.x0 && px <= item.x1 && item.bucket.instance; });
    if (!hit)
        return;
    const instance = hit.bucket.instance;
    const pad = Math.max((instance.end - instance.start) * 0.5, 1);
    view = { start: Math.max(0, instance.start - pad), end: Math.min(model.seconds * 1000, instance.end + pad) };
    draw();
});

function showTables() {
    const tables = document.getElementById('tables');
    tables.innerHTML = '';
    if (comparison)
        tables.appendChild(comparisonTable());
    if (model.nv2a && model.nv2a.findings.length > 0) {
        const findings = model.nv2a.findings;
        tables.appendChild(table('NV2A findings', ['id', 'finding', 'draws', 'GPU ms', 'pixels', 'where', 'details', 'advice'],
            findings.map(function (finding) {
                const details = Object.keys(finding.details).map(function (name) { return name + ': ' + finding.details[name]; }).join(', ');
                // Every call site that carries the finding, the costliest first, each with the GPU time counted for it.
                const where = finding.sites.length > 1 ? finding.sites.slice(0, 3).map(function (site) {
                    return site.site + ((site.costMilliseconds || 0) > 0 ? ' (' + site.costMilliseconds.toFixed(2) + ' ms)'
                        : site.gpuMilliseconds > 0 ? ' (not counted: vertex work)' : '');
                }).join('; ') + (finding.sites.length > 3 ? '; and ' + (finding.sites.length - 3) + ' more' : '') : finding.where;
                return [finding.id, finding.what, String(finding.draws), finding.gpuMilliseconds.toFixed(2), String(finding.pixels),
                    where, details, finding.advice];
            }), function (index) {
                const finding = findings[index];
                if (finding.draw !== undefined && model.draws[finding.draw])
                    goToTime(model.draws[finding.draw].time);
            }));
    }
    if (model.nv2a && model.nv2a.targets && model.nv2a.targets.length > 0) {
        const targets = model.nv2a.targets;
        tables.appendChild(table('Render targets', ['target', 'size', 'colour / depth', 'depth buffer', 'draws', 'GPU ms', 'pixels',
            'depth culling', 'reasons'],
            targets.map(function (target) {
                let depth = target.depthFormat + ' / ' + target.depthSource;
                if (target.hasDepth) {
                    depth += ', ' + (target.depthTiled ? 'tile ' + target.depthTile : 'untiled');
                    if (target.depthCompressed)
                        depth += ', tags from ' + target.depthFirstTag;
                    if (target.swizzled)
                        depth += ', swizzled';
                }
                let culling = target.depthCulling ? 'on' : 'off';
                if (target.depthCulling && (target.titleDisabledDraws > 0 || target.stencilFailDraws > 0))
                    culling = 'on for most draws';
                return [String(target.target), target.width + ' x ' + target.height + (target.samples > 1 ? ' x' + target.samples : ''),
                    target.colorFormat, depth, String(target.draws), target.gpuMilliseconds.toFixed(2), String(target.pixels), culling,
                    target.depthCullingReasons.join(', ')];
            })));
    }
    const summary = rangeTables && rangeSummary ? rangeSummary : model.summary;
    const cpu = summary.cpu || model.cpu;
    const frames = Math.max(summary.frameCount, 1);
    const titleFunction = function (name) {
        return !/^(xodk::|SDL|std::|__|memcpy|memcmp|memset|strlen|strcmp|sinf|cosf|sin$|cos$|fmodf|reduce_fast|PusherPosition)/.test(name);
    };
    const filterTitle = function (entries) {
        return titleOnly ? entries.filter(function (entry) { return titleFunction(entry.function); }) : entries;
    };
    const visibleLog = rangeTables ? model.log.filter(function (entry) { return entry.time >= view.start && entry.time <= view.end; }) : model.log;
    // The frames measured draw by draw come last, labelled: their length is the profiler's, so they are not ranked with the title's own.
    const frameRows = summary.slowest.concat(summary.measuredFrames || []);
    tables.appendChild(table('Slowest frames', ['frame', 'time', 'GPU', 'at'], frameRows.map(function (frame) {
        return [String(frame.frame) + (frame.measured ? ' (measured draw by draw, not counted)' : ''), milliseconds(frame.end - frame.start),
            frame.gpu !== undefined ? milliseconds(frame.gpu) : '-', milliseconds(frame.start)];
    }), function (index) { goToFrame(frameRows[index]); }));
    if (visibleLog.length > 0) {
        tables.appendChild(table('Log', ['time', 'text'], visibleLog.map(function (entry) {
            return [milliseconds(entry.time), entry.text];
        }), function (index) { goToTime(visibleLog[index].time); }));
    }
    if (summary.spans.length > 0) {
        const withValue = summary.spans.some(function (entry) { return entry.totals.value !== 0; });
        const withCounters = model.counterEvents.length === 2 && summary.spans.some(function (entry) {
            return entry.totals.counters && (entry.totals.counters[0] !== 0 || entry.totals.counters[1] !== 0);
        });
        const headings = ['span', 'calls', 'inclusive', 'self', 'longest'];
        if (withValue)
            headings.push('value');
        if (withCounters)
            headings.push(model.counterEvents[0], model.counterEvents[1]);
        tables.appendChild(table('Spans (per frame)', headings, summary.spans.map(function (entry) {
            const totals = entry.totals;
            const row = [entry.name, (totals.calls / frames).toFixed(1), milliseconds(totals.milliseconds / frames),
                milliseconds(totals.selfMilliseconds / frames), milliseconds(totals.longest)];
            if (withValue)
                row.push(String(totals.value));
            if (withCounters)
                row.push(compact(totals.counters[0]), compact(totals.counters[1]));
            return row;
        })));
    }
    if (summary.waits.length > 0) {
        tables.appendChild(table('GPU waits (per frame)', ['wait', 'count', 'total', 'longest'], summary.waits.map(function (entry) {
            const totals = entry.totals;
            return [entry.name, (totals.calls / frames).toFixed(1), milliseconds(totals.milliseconds / frames), milliseconds(totals.longest)];
        })));
    }
    if (summary.passes.length > 0) {
        tables.appendChild(table('GPU passes', ['pass', 'average', 'longest'], summary.passes.map(function (pass) {
            return [pass.name, milliseconds(pass.average), milliseconds(pass.longest)];
        })));
    }
    const laneFrames = model.frames.filter(function (frame) { return frame.gpuIdleMilliseconds !== undefined; });
    if (laneFrames.length > 0 && model.gpuLane) {
        tables.appendChild(table('CPU and GPU waits per frame (sampled at ' + model.gpuLane.resolutionMilliseconds.toFixed(2) + ' ms)',
            ['frame', 'CPU waits for GPU', 'GPU busy', 'GPU waits for CPU (idle)'], laneFrames.map(function (frame) {
                return [String(frame.frame), milliseconds(frame.cpuWaitMilliseconds || 0), milliseconds(frame.gpuBusyMilliseconds || 0),
                    milliseconds(frame.gpuIdleMilliseconds || 0)];
            })));
    }
    const draws = summary.draws;
    if (draws.count > 0) {
        tables.appendChild(table('Draw calls (' + draws.perFrame.toFixed(1) + '/frame, ' + draws.averageMicroseconds.toFixed(1) + ' µs/draw CPU)',
            ['cost breakdown', 'µs/draw'], draws.parts.map(function (part) { return [part.name, part.microseconds.toFixed(1)]; })
                .concat([['elements/draw', draws.elementsPerDraw.toFixed(0)], ['client arrays staged (KB/frame)', draws.stagedKilobytesPerFrame.toFixed(1)]])));
        tables.appendChild(table('State groups sent (% of draws)', ['state group', 'draws'], draws.groupsSent.map(function (entry) {
            return [entry.name, (entry.share * 100).toFixed(0) + '%'];
        })));
        tables.appendChild(table('Draw calls by span', ['span', 'draws/frame', 'µs/draw'], draws.bySpan.map(function (entry) {
            return [entry.name, entry.perFrame.toFixed(1), entry.averageMicroseconds.toFixed(1)];
        })));
        tables.appendChild(table('Draw calls by call site', ['call site', 'draws/frame', 'CPU/frame', 'µs/draw', 'state groups sent'],
            draws.bySite.map(function (entry) {
                const sent = entry.sent.slice(0, 4).map(function (item) { return item.name + ' ' + (item.share * 100).toFixed(0) + '%'; }).join(', ');
                return [entry.site, entry.perFrame.toFixed(1), milliseconds(entry.millisecondsPerFrame), entry.averageMicroseconds.toFixed(1), sent];
            })));
    }
    const captured = summary.capturedFrame;
    const unmeasured = captured.unmeasured;
    const unmeasuredTotal = unmeasured ? unmeasured.query + unmeasured.slots + unmeasured.collecting : 0;
    if (captured.draws > 0 || unmeasuredTotal > 0) {
        const causes = [];
        if (unmeasured && unmeasured.query > 0)
            causes.push(unmeasured.query + ' title occlusion query');
        if (unmeasured && unmeasured.slots > 0)
            causes.push(unmeasured.slots + ' report slots');
        if (unmeasured && unmeasured.collecting > 0)
            causes.push(unmeasured.collecting + ' previous frame still collecting');
        const totalDraws = captured.totalDraws !== undefined ? captured.totalDraws : captured.draws + unmeasuredTotal;
        const unmeasuredNote = unmeasuredTotal > 0 ? unmeasuredTotal + ' of ' + totalDraws + ' draws unmeasured (' + causes.join(', ') + ')' : '';
        const overdraw = captured.screenPixels > 0 ? ', overdraw ' + (captured.pixels / captured.screenPixels).toFixed(2) + 'x' : '';
        if (captured.draws > 0) {
            tables.appendChild(table('Captured frame (' + captured.draws + ' draws, ' + captured.gpuMilliseconds.toFixed(2) + ' ms GPU' + overdraw +
                (unmeasuredNote ? '; ' + unmeasuredNote : '') + ')',
                ['span', 'draws', 'GPU ms', 'pixels written'], captured.bySpan.map(function (entry) {
                    return [entry.name, String(entry.draws), entry.gpuMilliseconds.toFixed(2), String(entry.pixels)];
                })));
            const warningColumn = captured.costliest.some(function (entry) { return entry.draw.includesUnmeasured; });
            const pipelineColumn = captured.costliest.some(function (entry) { return entry.draw.pipeline !== undefined; });
            const findingColumn = captured.costliest.some(function (entry) { return entry.draw.findings !== undefined; });
            const costliestHeadings = ['draw', 'GPU ms', 'pixels written', 'CPU µs', 'span', 'call site'];
            if (pipelineColumn)
                costliestHeadings.push('pipeline');
            if (findingColumn)
                costliestHeadings.push('findings');
            if (warningColumn)
                costliestHeadings.push('note');
            const setupStages = function (draw) {
                if (!draw.pipeline || !model.nv2a)
                    return null;
                const setup = model.nv2a.combinerSetups.find(function (entry) { return entry.setup === draw.pipeline.setup; });
                return setup ? setup.stages : null;
            };
            tables.appendChild(table('Most expensive draws (GPU)', costliestHeadings, captured.costliest.map(function (entry) {
                const row = [String(entry.index), (entry.draw.gpuMilliseconds || 0).toFixed(3), String(entry.draw.pixels || 0),
                    (entry.draw.milliseconds * 1000).toFixed(1), entry.draw.span || '(no span)', entry.draw.site];
                if (pipelineColumn) {
                    const pipeline = entry.draw.pipeline;
                    const stages = setupStages(entry.draw);
                    row.push(pipeline ? (stages !== null ? stages + ' stages, ' : '') + pipeline.vertexBytes + ' B/vertex, ' +
                        (pipeline.program ? 'program' : 'fixed function') + (pipeline.lights ? ', ' + pipeline.lights + ' lights' : '') : '');
                }
                if (findingColumn)
                    row.push(entry.draw.findings ? entry.draw.findings.join(', ') : '');
                if (warningColumn)
                    row.push(entry.draw.includesUnmeasured ? 'GPU time includes unmeasured draws before it' : '');
                return row;
            }), null, function (index) {
                const draw = captured.costliest[index].draw;
                if (draw.findings && draw.findings.length)
                    return 'background: rgba(241, 76, 76, 0.18)';
                const stages = setupStages(draw);
                if (stages !== null)
                    return 'background: rgba(88, 166, 255, ' + (0.04 + 0.035 * stages).toFixed(3) + ')';
                return '';
            }));
            tables.appendChild(table('GPU time by call site', ['call site', 'draws', 'GPU ms', 'pixels written'], captured.bySite.map(function (entry) {
                return [entry.name, String(entry.draws), entry.gpuMilliseconds.toFixed(2), String(entry.pixels)];
            })));
        } else {
            tables.appendChild(table('Captured frame (' + unmeasuredNote + ')', ['unmeasured draws', 'causes'],
                [[String(unmeasuredTotal), causes.join(', ')]]));
        }
    }
    const files = summary.files;
    if (files.calls > 0) {
        tables.appendChild(table('File I/O (' + files.calls + ' calls, ' + files.milliseconds.toFixed(1) + ' ms, ' + (files.readBytes / 1024).toFixed(0) +
            ' KB read)', ['path', 'ms', 'opens', 'reads', 'KB read', 'writes', 'seeks'], files.byPath.map(function (entry) {
            return [entry.path, entry.milliseconds.toFixed(1), String(entry.opens), String(entry.reads), (entry.readBytes / 1024).toFixed(0),
                String(entry.writes), String(entry.seeks)];
        })));
        tables.appendChild(table('Slowest file calls', ['call', 'path', 'ms', 'bytes', 'at', 'call site'], files.slowest.map(function (call) {
            return [call.operation, call.path, call.milliseconds.toFixed(2), String(call.bytes), milliseconds(call.at), call.from || ''];
        })));
        if (files.bySite.length > 0) {
            tables.appendChild(table('File I/O by call site', ['call site', 'calls', 'ms', 'KB', 'callers'], files.bySite.map(function (entry) {
                return [entry.site, String(entry.calls), entry.milliseconds.toFixed(1), (entry.bytes / 1024).toFixed(0),
                    { stack: entry.stack.slice(1, 5).join(' ← ') }];
            })));
        }
    }
    if (cpu.samples.length > 0) {
        const counterColumns = cpu.counterEvents.length === 2;
        const share = function (entry) {
            const row = [entry.function, (entry.share * 100).toFixed(1) + '%'];
            if (counterColumns) {
                const counters = entry.counters || [0, 0];
                row.push(compact(counters[0]), compact(counters[1]));
            }
            return row;
        };
        const threadName = function (thread) {
            const track = model.tracks.find(function (item) { return item.thread === thread; });
            return track ? track.label : model.threadNames[thread] ?? (thread === cpu.mainThread ? 'main thread' : 'thread');
        };
        const lineRows = function (entries) {
            return entries.map(function (entry) {
                return [entry.line, threadName(entry.thread), milliseconds(entry.milliseconds), (entry.share * 100).toFixed(1) + '%'];
            });
        };
        if (cpu.titleLines.length > 0) {
            tables.appendChild(table('CPU: title source lines (inclusive)', ['line', 'thread', 'ms/frame', '% of thread'],
                lineRows(cpu.titleLines)));
            tables.appendChild(table('CPU: hottest source lines (self)', ['line', 'thread', 'ms/frame', '% of thread'],
                lineRows(cpu.hottestLines)));
        }
        const selfHeadings = counterColumns ? ['function', 'self', ...cpu.counterEvents] : ['function', 'self'];
        const totalHeadings = counterColumns ? ['function', 'inclusive', ...cpu.counterEvents] : ['function', 'inclusive'];
        const selfRows = filterTitle(cpu.self);
        const totalRows = filterTitle(cpu.total);
        const barStyle = function (entries) { return function (index) { const share = entries[index] ? entries[index].share : 0; return 'background: linear-gradient(90deg, rgba(55,148,255,0.22) ' + (share * 100).toFixed(1) + '%, transparent ' + (share * 100).toFixed(1) + '%);'; }; };
        tables.appendChild(table('CPU: functions by self time (' + cpu.samples.length + ' samples)', selfHeadings, selfRows.map(share), undefined, barStyle(selfRows)));
        tables.appendChild(table('CPU: functions by inclusive time', totalHeadings, totalRows.map(share), undefined, barStyle(totalRows)));
        if (counterColumns) {
            const byCounter = cpu.self.filter(function (entry) { return entry.counters && entry.counters[0] > 0; }).slice()
                .sort(function (a, b) {
                    const left = a.counters || [0, 0];
                    const right = b.counters || [0, 0];
                    return (right[0] - left[0]) || (right[1] - left[1]);
                });
            tables.appendChild(table('CPU: functions by ' + cpu.counterEvents[0] + ' (self)', ['function', ...cpu.counterEvents],
                byCounter.map(function (entry) {
                    const counters = entry.counters || [0, 0];
                    return [entry.function, compact(counters[0]), compact(counters[1])];
                })));
        }
        tables.appendChild(table('CPU by span', ['span', 'samples', 'top functions'], cpu.bySpan.slice(0, 20).map(function (entry) {
            const mostly = entry.functions.slice(0, 2).map(function (item) { return item.function + ' ' + item.samples; });
            return [entry.span, String(entry.samples), mostly.join(', ')];
        })));
        tables.appendChild(table('Disassemble a function', ['function', 'self samples', 'share'],
            cpu.self.slice(0, 12).map(function (entry) { return [entry.function, String(entry.samples), (entry.share * 100).toFixed(1) + '%']; }),
            function (index) { requestDisassembly(cpu.self[index].function, cpu); }));
    }
    const memory = summary.memory;
    const kilobytes = function (bytes) { return (bytes / 1024).toFixed(0) + ' KB'; };
    const marks = [['min free memory', memory.freeMemoryLowest], ['peak heap', memory.heapUsedHighest],
        ['peak GPU heap', memory.gpuHeapUsedHighest], ['peak staging per frame', memory.stagingBytesAFrameHighest],
        ['peak push buffer per frame', memory.pushBufferBytesAFrameHighest]].filter(function (entry) { return entry[1] !== null; });
    if (marks.length > 0) {
        tables.appendChild(table('Memory (high-water marks)', ['', ''], marks.map(function (entry) { return [entry[0], kilobytes(entry[1])]; })));
    }
    const allocations = summary.allocations;
    if (allocations.made > 0) {
        tables.appendChild(table('Outstanding allocations (' + kilobytes(allocations.outstandingBytes) + ' in ' + allocations.outstanding + ' of ' + allocations.made +
            ' made during the capture' + (allocations.untracked ? ', ' + allocations.untracked + ' untracked' : '') + ')',
        ['call site', 'count', 'size', 'frames', 'callers'], allocations.bySite.map(function (entry) {
            return [entry.site, String(entry.count), kilobytes(entry.bytes), entry.firstFrame + ' to ' + entry.lastFrame,
                { stack: entry.stack.slice(1, 5).join(' ← ') }];
        })));
    }
    const resources = summary.resources;
    if (resources.count > 0) {
        tables.appendChild(table('Resources at ' + (resources.at / 1000).toFixed(2) + ' s (' + kilobytes(resources.bytes) + ')',
            ['kind', 'count', 'size'], resources.byKind.map(function (entry) { return [entry.kind, String(entry.count), kilobytes(entry.bytes)]; })));
        tables.appendChild(table('Largest resources', ['resource', 'size', 'shape', 'format', 'created at'], resources.largest.map(function (resource) {
            const shape = resource.width ? resource.width + ' x ' + resource.height + (resource.depth > 1 ? ' x ' + resource.depth : '') +
                (resource.kind === 'texture' ? ', ' + resource.levels + ' levels' : '') + (resource.faces > 1 ? ', ' + resource.faces + ' faces' : '') : '';
            return [resource.kind + (resource.name ? ' ' + resource.name : ''), kilobytes(resource.bytes), shape, resource.format, resource.madeAt || ''];
        })));
    }
    if (model.counters.length > 0) {
        tables.appendChild(table('Counters', ['counter', 'lowest', 'highest', 'last'], model.counters.map(function (counter) {
            return [counter.name, String(counter.lowest), String(counter.highest), String(counter.points[counter.points.length - 1][1])];
        })));
    }
}

function requestDisassembly(name, cpu) {
    if (!model)
        return;
    const id = ++disasmRequestId;
    disasmData = null;
    disasmError = '';
    const panel = document.getElementById('disassembly');
    panel.style.display = 'block';
    document.getElementById('disasmHeading').textContent = 'Disassembly: ' + name;
    document.getElementById('disasmNote').textContent = 'disassembling...';
    document.getElementById('disasmLines').innerHTML = '';
    document.getElementById('disasmTable').innerHTML = '';
    document.getElementById('disasmFilterLabel').style.display = 'none';
    disasmData = null;
    vscodeApi.postMessage({ type: 'disassemble', id: id, functionName: name });
}

function renderDisassembly() {
    const data = disasmData;
    if (!data)
        return;
    const counters = data.counters || [];
    const onlySampled = document.getElementById('disasmSampled').checked;
    let lineHtml = '<tr><th>source line</th><th>samples</th>' +
        counters.map(function (name) { return '<th>' + escapeText(name) + '</th>'; }).join('') + '</tr>';
    for (const entry of data.lines || []) {
        lineHtml += '<tr><td>' + escapeText(entry.line) + '</td><td>' + entry.samples + '</td>' +
            counters.map(function (_name, index) { return '<td>' + (entry.counters ? entry.counters[index] : '') + '</td>'; }).join('') + '</tr>';
    }
    document.getElementById('disasmLines').innerHTML = lineHtml;
    let html = '<tr><th>address</th><th>samples</th>' + counters.map(function (name) { return '<th>' + escapeText(name) + '</th>'; }).join('') +
        '<th>source line</th><th>instruction</th></tr>';
    for (const item of data.instructions) {
        if (onlySampled && item.samples === 0 && !(item.counters && (item.counters[0] || item.counters[1])))
            continue;
        html += '<tr><td>' + escapeText(item.address) + '</td><td>' + item.samples + '</td>' +
            counters.map(function (_name, index) { return '<td>' + (item.counters ? item.counters[index] : '') + '</td>'; }).join('') +
            '<td>' + escapeText(item.line) + '</td><td class="instruction">' + escapeText(item.instruction) + '</td></tr>';
    }
    document.getElementById('disasmTable').innerHTML = html;
}

function showDisassembly(data) {
    if (data.error) {
        disasmError = data.error;
        document.getElementById('disasmNote').textContent = 'cannot disassemble: ' + data.error;
        document.getElementById('disasmLines').innerHTML = '';
        document.getElementById('disasmTable').innerHTML = '';
        document.getElementById('disasmFilterLabel').style.display = 'none';
        return;
    }
    disasmData = data;
    disasmError = '';
    document.getElementById('disasmNote').textContent = data.samples + ' of ' + data.capturedSamples + ' samples in this function; ' +
        'disassembled from ' + (data.inlined && data.containingFunction ? data.containingFunction + ' (inlined)' : 'main.exe') +
        '; at ' + (data.samplingMilliseconds || 1) + ' ms sampling the per-instruction and per-line figures are statistical' +
        (data.hasInstructionPointers ? '' : ' (the capture has no per-sample instruction pointers)') +
        (data.counters ? '; counters ' + data.counters.join(', ') : '');
    const filter = document.getElementById('disasmFilterLabel');
    filter.style.display = (data.counters || data.instructions.some(function (item) { return item.samples > 0; })) ? 'inline' : 'none';
    renderDisassembly();
}

document.getElementById('disasmSampled').addEventListener('change', renderDisassembly);

function showHeader() {
    const summary = model.summary;
    document.getElementById('heading').textContent = (model.title || 'Profile') + (model.console ? ' on ' + model.console : '');
    const chips = [
        ['captured', model.capturedAt || '-'],
        ['length', model.seconds.toFixed(2) + ' s'],
        ['frames', String(summary.frameCount)],
        ['frame', 'average ' + milliseconds(summary.averageFrame) + ', longest ' + milliseconds(summary.longestFrame)],
    ];
    const over = model.frames.filter(function (frame) { return !frame.measured && frame.end - frame.start > model.budgetMs * 1.03; }).length;
    chips.push(['budget', milliseconds(model.budgetMs) + ' (' + model.budgetSource + '), ' + over + ' of ' + summary.frameCount + ' frames over']);
    if (summary.gpuFrames > 0)
        chips.push(['GPU', 'average ' + milliseconds(summary.averageGpu) + ', longest ' + milliseconds(summary.longestGpu)]);
    if (model.overwritten > 0)
        chips.push(['ring overflow', model.overwritten + ' events lost']);
    if (model.eventsApartMs !== null && model.eventsApartMs > 100)
        chips.push(['out of step', 'the CPU samples, GPU lane and CPU rows are ' + (model.eventsApartMs / 1000).toFixed(2) +
            ' s away from the events, which are from another recording: take the capture again', 'warning']);
    document.getElementById('chips').innerHTML = chips.map(function (chip) {
        return '<span' + (chip[2] ? ' class="' + chip[2] + '"' : '') + '>' + escapeText(chip[0]) + ': <b>' + escapeText(chip[1]) + '</b></span>';
    }).join('');
}

// The comparison's rows as a table: each measure before (the open capture) and after (the compared one), and the
// change, a rise in time or memory red, a fall green (free memory the other way round).
function comparisonTable() {
    const shown = function (value, unit) { return value === null ? '-' : value.toFixed(2) + (unit ? ' ' + unit : ''); };
    const section = document.createElement('section');
    const title = comparison.openFile
        ? 'Compare: before ' + escapeText(comparison.openFile) + ', after ' + escapeText(comparison.file)
        : 'Compared with ' + escapeText(comparison.file);
    let html = '<h2>' + title + '</h2><table><tr><th>measure</th><th>before</th><th>after</th><th>change</th></tr>';
    let heading = null;
    for (const row of comparison.rows) {
        if (!matches(row.name) && !matches(row.section))
            continue;
        if (row.section !== heading) {
            heading = row.section;
            html += '<tr><th>' + escapeText(heading) + '</th><th></th><th></th><th></th></tr>';
        }
        let change = '';
        let kind = '';
        if (row.a !== null && row.b !== null) {
            const delta = row.b - row.a;
            change = (delta >= 0 ? '+' : '') + delta.toFixed(2) + (row.a ? ' (' + (delta >= 0 ? '+' : '') + (delta / row.a * 100).toFixed(0) + '%)' : '');
            const higherIsWorse = row.name !== 'least free memory';
            if (Math.abs(delta) > Math.abs(row.a) * 0.02)
                kind = (delta > 0) === higherIsWorse ? 'worse' : 'better';
        }
        html += '<tr><td>' + escapeText(row.name) + '</td><td>' + shown(row.a, row.unit) + '</td><td>' + shown(row.b, row.unit) + '</td><td class="' + kind +
            '">' + escapeText(change) + '</td></tr>';
    }
    section.innerHTML = html + '</table>';
    return section;
}

function zoomBy(factor) {
    const middle = (view.start + view.end) / 2;
    const length = Math.max((view.end - view.start) * factor, 0.05);
    view = { start: middle - length / 2, end: middle + length / 2 };
    draw();
}

function panBy(share) {
    const shift = (view.end - view.start) * share;
    view = { start: view.start + shift, end: view.end + shift };
    draw();
}

const searchBox = document.getElementById('search');
searchBox.addEventListener('input', function () {
    search = searchBox.value.trim().toLowerCase();
    showTables();
    draw();
});
document.getElementById('spanHistCanvas').addEventListener('mousemove', function (event) {
    if (!model || !spanStats)
        return;
    const box = event.target.getBoundingClientRect();
    const px = event.clientX - box.left;
    const hit = spanHits.find(function (item) { return px >= item.x0 && px <= item.x1; });
    document.getElementById('spanHistInfo').textContent = hit ? 'bucket ' + milliseconds(hit.bucket.start) + ' to ' +
        milliseconds(hit.bucket.end) + ': ' + hit.bucket.count + ' spans' : '';
});
document.getElementById('rangeTables').addEventListener('change', function (event) {
    rangeTables = event.target.checked;
    rangeSummary = null;
    spanStats = null;
    if (rangeTables)
        requestRange();
    else {
        showTables();
        requestSpanStats();
    }
});
document.getElementById('flameDiff').addEventListener('change', function (event) {
    flameDiffOn = event.target.checked;
    draw();
});
document.getElementById('stepSlider').addEventListener('input', function (event) {
    step = Number(event.target.value);
    showStep();
});
document.getElementById('nv2aCanvas').addEventListener('click', function (event) {
    const box = event.target.getBoundingClientRect();
    const py = event.clientY - box.top;
    const hit = nv2aHits.find(function (item) { return py >= item.y0 && py < item.y1; });
    if (hit) {
        goToTime(hit.card.time);
        vscodeApi.postMessage({ type: 'source', site: hit.card.site });
    }
});
document.getElementById('compare').addEventListener('click', function () { vscodeApi.postMessage({ type: 'compare' }); });
window.addEventListener('keydown', function (event) {
    if (!model || event.target === searchBox || event.ctrlKey || event.metaKey || event.altKey)
        return;
    const key = event.key.toLowerCase();
    if (key === 'w' || key === '+' || key === '=')
        zoomBy(0.8);
    else if (key === 's' || key === '-')
        zoomBy(1.25);
    else if (key === 'a' || key === 'arrowleft')
        panBy(-0.2);
    else if (key === 'd' || key === 'arrowright')
        panBy(0.2);
    else if (key === '0' || key === 'home') {
        fit();
        draw();
    } else if ((key === 'n' || key === 'p') && model.summary.slowest.length > 0) {
        const count = model.summary.slowest.length;
        slowIndex = key === 'n' ? (slowIndex + 1) % count : (slowIndex - 1 + count) % count;
        goToFrame(model.summary.slowest[slowIndex]);
    } else if ((key === '[' || key === ']') && model.pictures.draws.length > 0) {
        step += key === ']' ? 1 : -1;
        showStep();
    } else if (key === '/') {
        searchBox.focus();
    } else {
        return;
    }
    event.preventDefault();
});

function showReportSummary(data) {
    const section = document.getElementById('summary');
    if (!section || !data)
        return;
    section.style.display = 'block';
    const verdict = data.verdict || {};
    document.getElementById('verdict').textContent = verdict.summary || '';
    document.getElementById('trust').textContent = 'Trust: ' + (verdict.trustSummary || '');
    const qualityBox = document.getElementById('captureQuality');
    const findingsBox = document.getElementById('findings');
    qualityBox.innerHTML = '';
    findingsBox.innerHTML = '';
    const findings = data.findings || [];
    const quality = findings.filter(function (finding) { return finding.category === 'capture'; });
    const performance = findings.filter(function (finding) { return finding.category !== 'capture'; });
    if (quality.length) {
        qualityBox.innerHTML = '<b>Capture quality</b>';
        for (const finding of quality) {
            const line = document.createElement('div');
            line.className = 'finding';
            line.textContent = finding.severity.toUpperCase() + ': ' + finding.summary;
            qualityBox.appendChild(line);
        }
    }
    if (performance.length) {
        const heading = document.createElement('h2');
        heading.textContent = 'Findings (ms a frame they cost)';
        findingsBox.appendChild(heading);
        for (const finding of performance) {
            const line = document.createElement('div');
            line.className = 'finding';
            const cost = document.createElement('span');
            cost.className = 'cost';
            cost.textContent = finding.costMsPerFrame > 0 ? finding.costMsPerFrame.toFixed(2) + ' ms' : '-';
            const severity = document.createElement('span');
            severity.className = 'severity';
            severity.textContent = finding.severity;
            const summary = document.createElement('span');
            summary.textContent = finding.summary + ' ';
            const where = document.createElement('span');
            where.className = 'where';
            // Each call site the finding names is a link that opens its line.
            (finding.where || []).forEach(function (site, index) {
                if (index > 0)
                    where.appendChild(document.createTextNode(', '));
                const part = document.createElement('span');
                part.textContent = site;
                if (/\([^()]+:\d+\)$/.test(site)) {
                    part.className = 'source';
                    part.title = 'open this line';
                    part.addEventListener('click', function () { vscodeApi.postMessage({ type: 'source', site: site }); });
                }
                where.appendChild(part);
            });
            line.appendChild(cost);
            line.appendChild(severity);
            line.appendChild(summary);
            line.appendChild(where);
            findingsBox.appendChild(line);
            const fix = document.createElement('div');
            fix.className = 'fix';
            fix.textContent = (finding.fix || []).join(' ') + (finding.learn ? ' (' + finding.learn + ')' : '');
            findingsBox.appendChild(fix);
        }
        if (verdict.next) {
            const next = document.createElement('div');
            next.className = 'trust';
            next.textContent = 'Next: ' + verdict.next;
            findingsBox.appendChild(next);
        }
    } else {
        findingsBox.innerHTML = '<b>Findings:</b> none.';
    }
}

window.addEventListener('message', function (event) {
    const message = event.data;
    if (message.type === 'reportSummary') {
        showReportSummary(message.data);
        return;
    }
    if (message.type === 'comparison') {
        comparison = { file: message.file, openFile: message.openFile, rows: message.rows };
        flameDiffMap = message.flameDiff || null;
        document.getElementById('flameDiffLabel').style.display = 'inline';
        document.getElementById('compared').textContent = 'compared with ' + message.file;
        showTables();
        draw();
        return;
    }
    if (message.type === 'rangeSummary') {
        if (message.id === rangeRequestId && rangeTables) {
            rangeSummary = message.summary;
            showTables();
            requestSpanStats();
        }
        return;
    }
    if (message.type === 'spanStats') {
        if (message.id === spanRequestId) {
            spanStats = message.stats;
            drawSpanHistogram();
        }
        return;
    }
    if (message.type === 'disassembly') {
        if (message.id === disasmRequestId)
            showDisassembly(message.data ? message.data : { error: message.error || 'disassembly failed' });
        return;
    }
    if (message.type !== 'model')
        return;
    if (!message.model) {
        document.body.innerHTML = '<div class="problem">This file cannot be shown: ' + escapeText(message.problem || 'unknown') + '</div>';
        return;
    }
    model = message.model;
    captureBudget = { ms: model.budgetMs, source: model.budgetSource };
    document.getElementById('budget').options[0].textContent = 'from the capture: ' + milliseconds(model.budgetMs);
    rangeSummary = null;
    spanStats = null;
    fit();
    showHeader();
    showHistogram();
    showSpanHistogram();
    showNv2a();
    showStep();
    showTables();
    draw();
});
document.getElementById('titleOnly').addEventListener('change', function (event) { titleOnly = event.target.checked; showTables(); });
// The frame budget control: a preset or a number of milliseconds. The frame colours, the histogram's budget line, the
// NV2A cards and the budget chip follow at once; the verdict and findings come back from the report run with it.
let captureBudget = null;
function setBudget(ms, source) {
    if (!model || !(ms > 0))
        return;
    model.budgetMs = ms;
    model.budgetSource = source;
    showHeader();
    showHistogram();
    showNv2a();
    draw();
    vscodeApi.postMessage({ type: 'budget', budgetMs: ms });
}
document.getElementById('budget').addEventListener('change', function (event) {
    const choice = event.target.value;
    const box = document.getElementById('budgetMs');
    box.style.display = choice === 'custom' ? 'inline' : 'none';
    if (choice === 'capture' && captureBudget)
        setBudget(captureBudget.ms, captureBudget.source);
    else if (choice === 'custom')
        box.focus();
    else
        setBudget(Number(choice), 'chosen in the view');
});
document.getElementById('budgetMs').addEventListener('change', function (event) {
    setBudget(Number(event.target.value), 'chosen in the view');
});
vscodeApi.postMessage({ type: 'ready' });
`;
