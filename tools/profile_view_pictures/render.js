// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Draws the profile view's canvases from a .xprof capture, outside VS Code, for the pictures in the docs: loads the
// compiled view (out/, see README.md), runs its page in jsdom with a canvas, answers the page's messages the way the
// extension does, and writes each canvas the page shows as a PNG, plus view.json with the text of the summary panel
// and tables. Nothing is drawn here: every pixel comes from the view's own code.
//   node render.js CAPTURE.xprof OUTDIR [--compare OTHER.xprof] [--width 1040] [--zoom START_MS END_MS] [--hover TEXT]
// --hover moves the mouse over the first thing on the timeline whose hover text starts with TEXT (and that starts
// inside the window, where there is one), the way a person
// would, and writes the text the view's hover box then shows, with where it is, to view.json as "hover". A TEXT that
// starts "flame:" looks in the flame graph instead.
const fs = require('fs');
const path = require('path');
const Module = require('module');
const { execFileSync } = require('child_process');
const { JSDOM } = require('jsdom');

const args = process.argv.slice(2);
const capture = path.resolve(args[0]);
const outDir = path.resolve(args[1]);
const option = (name, count = 1) => {
    const at = args.indexOf(name);
    return at < 0 ? null : args.slice(at + 1, at + 1 + count);
};
const width = Number((option('--width') || [1040])[0]);
const compareWith = option('--compare');
const zoom = option('--zoom', 2);
const hover = option('--hover');
const tool = process.env.XODK_TOOL || path.join(__dirname, '..', 'xodk', 'xodk.py');
const outJs = process.env.XODK_EXTENSION_OUT || path.join(__dirname, 'out');

// The extension's `vscode` module: only what profile_view.js touches when it opens one document.
const realLoad = Module._load;
let pickedFile = null;
const vscodeStub = {
    Uri: { file: (fsPath) => ({ fsPath }) },
    window: {
        showOpenDialog: async () => (pickedFile ? [{ fsPath: pickedFile }] : undefined),
        showErrorMessage: (text) => { console.error('view error:', text); },
    },
    ViewColumn: { Active: 1 },
};
Module._load = function (request, parent, isMain) {
    if (request === 'vscode')
        return vscodeStub;
    return realLoad.call(this, request, parent, isMain);
};
const view = require(path.join(outJs, 'profile_view.js'));

const DARK = {
    '--vscode-foreground': '#cccccc', '--vscode-editor-background': '#1f1f1f', '--vscode-panel-border': '#3c3c3c',
    '--vscode-charts-green': '#89d185', '--vscode-charts-red': '#f14c4c', '--vscode-charts-blue': '#3794ff',
    '--vscode-charts-yellow': '#cca700', '--vscode-charts-orange': '#d18616', '--vscode-charts-purple': '#b180d7',
    '--vscode-descriptionForeground': '#9d9d9d', '--vscode-editorHoverWidget-background': '#252526',
    '--vscode-font-family': 'Inter, DejaVu Sans, sans-serif', '--vscode-font-size': '13px',
    '--vscode-editor-font-family': 'DejaVu Sans Mono, monospace', '--vscode-errorForeground': '#f85149',
    '--vscode-list-hoverBackground': '#2a2d2e', '--vscode-textLink-foreground': '#3794ff',
};

async function main() {
    const provider = new view.ProfileEditorProvider(tool);
    const document = provider.openCustomDocument({ fsPath: capture });
    if (document.problem)
        throw new Error(document.problem);
    let html = '';
    let handler = null;
    let dom = null;
    const toPage = [];
    const deliver = (message) => {
        if (!dom) {
            toPage.push(message);
            return;
        }
        dom.window.dispatchEvent(new dom.window.MessageEvent('message', { data: JSON.parse(JSON.stringify(message)) }));
    };
    const panel = {
        webview: {
            options: {}, cspSource: 'none',
            set html(value) { html = value; }, get html() { return html; },
            onDidReceiveMessage(callback) { handler = callback; },
            postMessage(message) { deliver(message); return Promise.resolve(true); },
        },
        onDidDispose() {},
    };
    provider.resolveCustomEditor(document, panel);
    html = html.replace(/<meta http-equiv="Content-Security-Policy"[^>]*>/, '');
    dom = new JSDOM(html, {
        runScripts: 'dangerously', pretendToBeVisual: true,
        beforeParse(window) {
            window.acquireVsCodeApi = () => ({
                postMessage(message) { setImmediate(() => handler && handler(message)); },
                getState() { return undefined; }, setState() {},
            });
            window.devicePixelRatio = 1;
            // jsdom has no layout: every block is as wide as the panel, and a canvas is as tall as its style or CSS says.
            const heights = { histCanvas: 120, spanHistCanvas: 100, memoryPie: 230 };
            const widths = { memoryPie: 260 };
            Object.defineProperty(window.HTMLElement.prototype, 'clientWidth', {
                get() { return widths[this.id] || (this.tagName === 'CANVAS' ? width - (this.id === 'canvas' ? 0 : 24) : width); },
            });
            Object.defineProperty(window.HTMLElement.prototype, 'clientHeight', {
                get() { return heights[this.id] || parseFloat(this.style.height) || this.height || 0; },
            });
            Object.defineProperty(window.HTMLElement.prototype, 'offsetWidth', { get() { return 200; } });
            window.HTMLElement.prototype.getBoundingClientRect = function () {
                return { left: 0, top: 0, right: this.clientWidth, bottom: this.clientHeight, width: this.clientWidth, height: this.clientHeight };
            };
            const realComputed = window.getComputedStyle.bind(window);
            window.getComputedStyle = (element) => {
                const style = realComputed(element);
                const get = style.getPropertyValue.bind(style);
                style.getPropertyValue = (name) => (name in DARK ? DARK[name] : get(name));
                if (element === window.document.body)
                    Object.defineProperty(style, 'fontFamily', { get() { return DARK['--vscode-font-family']; } });
                return style;
            };
        },
    });
    const window = dom.window;
    for (const message of toPage)
        deliver(message);
    const settle = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
    await settle(300);
    // The verdict and findings, from the tool as the extension asks for them (the provider spawns it too; wait for both).
    await settle(4000);
    if (compareWith) {
        pickedFile = path.resolve(compareWith[0]);
        window.document.getElementById('compare').click();
        await settle(1500);
    }
    if (zoom) {
        window.eval(`view = { start: ${Number(zoom[0])}, end: ${Number(zoom[1])} }; draw();`);
        await settle(300);
    }
    let hovered = null;
    if (hover) {
        const flame = hover[0].startsWith('flame:');
        const wanted = flame ? hover[0].slice('flame:'.length) : hover[0];
        // On the timeline, the first match that starts inside the window: one cut by its left edge shows only part.
        const all = window.eval(flame ? 'flameHits' : 'hits');
        const matching = all.filter((hit) => typeof hit.text === 'string' && hit.text.startsWith(wanted));
        const rowLeft = (hit) => Math.min(...all.filter((other) => other.y0 === hit.y0).map((other) => other.x0));
        const found = (flame ? undefined : matching.find((hit) => hit.x0 > rowLeft(hit) + 1)) ?? matching[0];
        if (!found)
            throw new Error(`nothing in the ${flame ? 'flame graph' : 'timeline'} has hover text starting "${wanted}"`);
        const canvas = window.document.getElementById(flame ? 'flameCanvas' : 'canvas');
        const x = (found.x0 + found.x1) / 2;
        const y = (found.y0 + found.y1) / 2;
        canvas.dispatchEvent(new window.MouseEvent('mousemove', { clientX: x, clientY: y, bubbles: true }));
        const tip = window.document.getElementById(flame ? 'flameTip' : 'tip');
        if (tip.style.display !== 'block')
            throw new Error('the view showed no hover box');
        hovered = { canvas: canvas.id, x, y, text: tip.textContent };
    }
    fs.mkdirSync(outDir, { recursive: true });
    const written = [];
    for (const canvas of window.document.querySelectorAll('canvas')) {
        if (!canvas.width || !canvas.height)
            continue;
        const shown = (element) => {
            for (let node = element; node && node.style; node = node.parentElement) {
                if (node.style.display === 'none')
                    return false;
            }
            return true;
        };
        if (!shown(canvas))
            continue;
        const file = path.join(outDir, (canvas.id || 'canvas') + '.png');
        fs.writeFileSync(file, (canvas.toBuffer ? canvas.toBuffer('image/png') : Buffer.from(canvas.toDataURL('image/png').split(',')[1], 'base64')));
        written.push(`${canvas.id} ${canvas.width}x${canvas.height}`);
    }
    // The DOM parts (summary panel, tables), as text: for the docs' tables and for checking.
    const text = {};
    text.heading = window.document.getElementById('heading').textContent;
    text.chips = window.document.getElementById('chips').textContent;
    text.verdict = window.document.getElementById('verdict').textContent;
    text.trust = window.document.getElementById('trust').textContent;
    text.findings = Array.from(window.document.querySelectorAll('#findings .finding')).map((node) => node.textContent);
    text.tables = Array.from(window.document.querySelectorAll('#tables section')).map((section) => ({
        title: section.querySelector('h2') ? section.querySelector('h2').textContent : '',
        rows: Array.from(section.querySelectorAll('tr')).slice(0, 14).map((row) => Array.from(row.children).map((cell) => cell.textContent)),
    }));
    text.flameHeading = window.document.getElementById('flameHeading').textContent;
    text.stepInfo = window.document.getElementById('stepInfo').textContent;
    text.memoryText = window.document.getElementById('memoryText').textContent;
    text.hover = hovered;
    fs.writeFileSync(path.join(outDir, 'view.json'), JSON.stringify(text, null, 1));
    console.log(written.join('; '));
    process.exit(0);
}

main().catch((error) => { console.error(error); process.exit(1); });
