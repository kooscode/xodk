// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The virtual controller: a panel with an Xbox pad drawn in it (buttons, d-pad, sticks, triggers, and keys while it has
// focus) that drives controller port 1 of a running xemu, through the virtual pad `xodk xemu start` makes (its pad
// server's unix socket, the one `xodk pad` uses). One panel a console; closing it lets everything go.

import * as fs from 'fs';
import * as net from 'net';
import * as path from 'path';
import * as vscode from 'vscode';
import { resolveXemuFolder } from './discovery';
import { padEndpoint } from './host';
import { KEYS, lineFor, padSocketOf, PadMessage } from './pad_protocol';

const panels = new Map<string, vscode.WebviewPanel>();

// Why an xemu has no virtual pad, in words for the panel.
function missingPadReason(): string {
    if (process.platform !== 'linux') {
        return 'The virtual controller drives xemu through a Linux virtual input device (uinput): on this system it is not there.';
    }
    try {
        fs.accessSync('/dev/uinput', fs.constants.W_OK);
    } catch {
        return 'This user cannot write /dev/uinput, so xemu was started without its virtual pad. `bin/xodk doctor` prints the '
            + 'commands that allow it (they need root); then stop and start this xemu.';
    }
    return 'This xemu was started without its virtual pad. Stop it and start it again (the XODK view starts xemu with its pad '
        + 'when the setting xodk.xemuVirtualPad is on).';
}

// The socket of the running xemu in folder, from its run/status.json.
function padSocket(folder: string): string | undefined {
    try {
        return padSocketOf(JSON.parse(fs.readFileSync(path.join(resolveXemuFolder(folder), 'run', 'status.json'), 'utf8')));
    } catch {
        return undefined;
    }
}

// A connection to the pad server: lines out, an answer line each; errors and closes go to report.
class PadConnection {
    private socket: net.Socket | undefined;
    private pending = '';

    constructor(private readonly socketPath: string, private readonly report: (text: string, ok: boolean) => void,
        private readonly lost?: (reason: string) => void) {}

    send(line: string): void {
        if (!this.socket || this.socket.destroyed) {
            this.open();
        }
        this.socket!.write(`${line}\n`);
    }

    close(): void {
        if (this.socket && !this.socket.destroyed) {
            this.socket.end('release\n');
        }
        this.socket = undefined;
    }

    private open(): void {
        // A unix socket's path, or on Windows the local TCP port the tool's pad server listens on.
        const endpoint = padEndpoint(this.socketPath);
        const socket = endpoint && 'port' in endpoint ? net.createConnection(endpoint.port, endpoint.host) : net.createConnection(this.socketPath);
        socket.setEncoding('utf8');
        socket.on('connect', () => this.report('connected to the virtual pad', true));
        socket.on('data', (data: string) => {
            this.pending += data;
            let end;
            while ((end = this.pending.indexOf('\n')) >= 0) {
                const answer = this.pending.slice(0, end);
                this.pending = this.pending.slice(end + 1);
                if (answer.startsWith('error')) {
                    this.report(answer, false);
                }
            }
        });
        socket.on('error', (error) => {
            if (this.lost) {
                this.lost(error.message);
            } else {
                this.report(`the virtual pad does not answer (${error.message}): is this xemu still running?`, false);
            }
        });
        socket.on('close', () => {
            if (this.socket === socket) {
                this.socket = undefined;
            }
        });
        this.socket = socket;
    }
}

// What the controller drives: an xemu (its folder: the virtual pad `xodk xemu start` made, port 1 only) or a real console
// (socketFor(player): its pad relay's socket for a port, `xodk pad --console HOST --player N socket`, which starts the
// relay and plugs OXOS's remote pad in there; it needs oxos_gdb and oxos_usb on).
export interface ControllerTarget {
    id: string;
    name: string;
    xemuFolder?: string;
    socketFor?: (player: number) => Promise<string | undefined>;
    // The buttons at the top of the panel: the console restarted, switched off (an xemu stopped), or its screen saved.
    act?: (action: ControllerAction) => void;
}

export type ControllerAction = 'reboot' | 'powerOff' | 'screenshot';
const ACTIONS: ControllerAction[] = ['reboot', 'powerOff', 'screenshot'];

// The one controller panel, and what it drives now.
let panel: vscode.WebviewPanel | undefined;
let current: ControllerTarget | undefined;
let connection: PadConnection | undefined;
// Whether the connection is a console's relay (pulled out when the panel leaves it) or xemu's pad (left plugged in).
let connectionIsConsole = false;
// The console's port the pad is on, and when the relay was last started again after it went away.
let currentPlayer = 1;
let lastRestart = 0;

// Shows the controller for target: the one panel, opened when there is none, moved to target when it drives another.
export function showController(target: ControllerTarget): void {
    if (!panel) {
        const media = vscode.extensions.getExtension('xodk.xodk')?.extensionUri;
        panel = vscode.window.createWebviewPanel('xodkVirtualController', 'Controller', vscode.ViewColumn.Beside,
            { enableScripts: true, retainContextWhenHidden: true, localResourceRoots: media ? [vscode.Uri.joinPath(media, 'media')] : [] });
        panel.webview.onDidReceiveMessage((message: PadMessage | { kind: 'port'; player: number } | { kind: 'action'; action: ControllerAction }) => {
            if (message.kind === 'action') {
                if (ACTIONS.includes(message.action)) {
                    current?.act?.(message.action);
                }
                return;
            }
            if (message.kind === 'port') {
                const player = Number(message.player);
                if (current?.socketFor && player >= 1 && player <= 4) {
                    void usePort(player);
                }
                return;
            }
            const line = lineFor(message);
            if (line && connection) {
                connection.send(line);
            }
        });
        panel.onDidDispose(() => {
            leave();
            panel = undefined;
            current = undefined;
        });
        drive(target);
    } else if (current?.id !== target.id) {
        drive(target);
    }
    panel.reveal(undefined, true);
}

// The console selected in the XODK view changed: an open controller follows it.
export function controllerFollows(target: ControllerTarget | undefined): void {
    if (panel && target && current?.id !== target.id) {
        drive(target);
    }
}

// Lets go of what the controller drove: a console's pad is pulled out, xemu's left plugged in at rest.
function leave(): void {
    if (connection) {
        connection.send(connectionIsConsole ? 'unplug' : 'release');
        connection.close();
        connection = undefined;
    }
}

function status(text: string, ok: boolean): void {
    void panel?.webview.postMessage({ kind: 'status', text, ok });
}

// Moves the pad to another port of the console: pulled out of the old one, plugged into the new one (its relay starts).
async function usePort(player: number): Promise<void> {
    leave();
    const target = current;
    const socketPath = target?.socketFor ? await target.socketFor(player) : undefined;
    if (target !== current) {
        return;  // the controller moved to another console meanwhile
    }
    if (!socketPath) {
        status(`port ${player}: the pad did not start`, false);
        return;
    }
    currentPlayer = player;
    // A relay that went away (its console restarted, or it was stopped) is started again, at most every 10 s.
    connection = new PadConnection(socketPath, status, (reason) => {
        if (Date.now() - lastRestart < 10000) {
            status(`the console's pad relay does not answer (${reason})`, false);
            return;
        }
        lastRestart = Date.now();
        status('the console\'s pad relay went away: starting it again', false);
        connection = undefined;
        void usePort(currentPlayer);
    });
    connectionIsConsole = true;
    connection.send('plug');
    connection.send('release');
    status(`plugged in on port ${player}`, true);
}

// Drives target from now on: the page drawn again for it, and its pad connected.
function drive(target: ControllerTarget): void {
    leave();
    current = target;
    const media = vscode.extensions.getExtension('xodk.xodk')?.extensionUri;
    const logo = media ? panel!.webview.asWebviewUri(vscode.Uri.joinPath(media, 'media', 'xodk_logo.png')).toString() : '';
    panel!.title = `Controller: ${target.name}`;
    const xemuPad = target.xemuFolder ? padSocket(target.xemuFolder) : undefined;
    if (xemuPad) {
        panel!.webview.html = page(panel!.webview, target.name, '', logo, false);
        connection = new PadConnection(xemuPad, status);
        connectionIsConsole = false;
        connection.send('release');
    } else if (target.xemuFolder && !target.socketFor) {
        panel!.webview.html = page(panel!.webview, target.name, missingPadReason(), logo, false);
    } else if (target.socketFor) {
        // A console, or an xemu without the virtual pad: OXOS's remote pad (oxos_gdb and oxos_usb on).
        panel!.webview.html = page(panel!.webview, target.name, '', logo, true);
        void usePort(1);
    } else {
        panel!.webview.html = page(panel!.webview, target.name,
            `${target.name}'s debugger does not answer: a console's controller is driven through its debugger (OXOS's remote pad).`, logo, false);
    }
}

// The panel's page: a controller drawn in SVG (shell, wells, d-pad) with HTML controls placed on it, and a script that
// sends each change (pointer, keys) as a message. HOLD latches: while it is on, a button stays down once pressed and a
// stick or trigger stays where it is let go, until RELEASE lets everything go (chords such as LT + RT + BACK + BLACK).
function page(webview: vscode.Webview, name: string, problem: string, logo: string, choosePort: boolean): string {
    const nonce = Array.from({ length: 24 }, () => Math.floor(Math.random() * 36).toString(36)).join('');
    const escape = (text: string) => text.replace(/[&<>"]/g, (character) => `&#${character.charCodeAt(0)};`);
    // Placement by centre (x, y) on the 760 x 470 controller: the page's policy allows no style attributes, so the
    // script applies data-at.
    const at = (x: number, y: number, width: number, height: number) => `left:${x - width / 2}px;top:${y - height / 2}px`;
    const face = (control: string, x: number, y: number, key: string) =>
        `<button class="face ${control.toLowerCase()}" data-control="${control}" data-at="${at(x, y, 54, 54)}" title="${control} (key ${key})"><span>${control}</span></button>`;
    const round = (control: string, x: number, y: number, key: string) =>
        `<button class="round ${control.toLowerCase()}" data-control="${control}" data-at="${at(x, y, 40, 40)}" title="${control} (key ${key})"></button>`;
    const pill = (control: string, x: number, y: number, key: string) =>
        `<button class="pill" data-control="${control}" data-at="${at(x, y, 46, 18)}" title="${control} (key ${key})"></button>`;
    const arm = (control: string, x: number, y: number, key: string) =>
        `<button class="arm ${control.toLowerCase()}" data-control="${control}" data-at="${at(x, y, 34, 34)}" title="${control} (key ${key})"></button>`;
    const stick = (side: string, x: number, y: number, click: string) =>
        `<div class="stick" data-x="STICK_${side}_X" data-y="STICK_${side}_Y" data-at="${at(x, y, 104, 104)}" title="drag; click for ${click === 'LEFT_THUMB' ? 'L3' : 'R3'}"><div class="knob" data-control="${click}"></div></div>`;
    const trigger = (control: string, label: string, x: number, key: string, side: string) =>
        `<div class="trigger ${side}" data-control="${control}" data-at="${at(x, 97, 156, 104)}" title="${label}: click along the bar or slide it for how far it is pulled (key ${key})">`
        + `<span>${label}</span><div class="track"><div class="fill"></div><div class="thumb"></div></div><b class="value">0%</b></div>`;
    const caption = (text: string, x: number, y: number) => `<div class="caption" data-at="${at(x, y, 60, 14)}">${text}</div>`;
    return `<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src ${webview.cspSource}; style-src 'nonce-${nonce}'; script-src 'nonce-${nonce}';">
<style nonce="${nonce}">
body { font-family: var(--vscode-font-family); color: var(--vscode-foreground); user-select: none; margin: 0; padding: 8px 18px 18px; }
.top { display: flex; align-items: center; gap: 6px; margin-bottom: 6px; font-size: 14px; }
.top .name { font-weight: 600; color: var(--vscode-testing-iconPassed, #73c991); }
.top .port { display: flex; align-items: center; gap: 8px; }
.actions { display: flex; gap: 8px; padding-bottom: 10px; margin-bottom: 10px; border-bottom: 1px solid var(--vscode-panel-border, #555); }
.actions button { height: 26px; padding: 0 14px; border-radius: 13px; font-weight: 700; letter-spacing: 1px; font-size: 11px;
                       background: var(--vscode-button-secondaryBackground, #3a3d42); color: var(--vscode-button-secondaryForeground, #eee);
                       box-shadow: 0 2px 0 rgba(0,0,0,0.4); }
.actions button:hover { filter: brightness(1.15); }
.actions button { white-space: nowrap; flex: none; }
.actions button.shot { background: #1f6fd1; color: #ffffff; }
.actions button.reboot { background: #e0b11a; color: #2a1f00; }
.actions button.power { background: #c4302b; color: #ffffff; }
.top select { font: inherit; font-size: 15px; font-weight: 700; min-width: 72px; height: 28px; padding: 0 8px; cursor: pointer;
              background: var(--vscode-dropdown-background); color: var(--vscode-dropdown-foreground);
              border: 2px solid var(--vscode-focusBorder, #3794ff); border-radius: 4px; }
.stage { position: relative; overflow: visible; }
.controller { position: relative; width: 760px; height: 470px; transform-origin: 0 0; }
.controller > svg { position: absolute; left: 0; top: 0; pointer-events: none; }
.controller > :not(svg) { position: absolute; }
button { font: inherit; cursor: pointer; border: none; padding: 0; outline: none; }
/* Face buttons: glossy domes in the pad's colours. */
.face { width: 54px; height: 54px; border-radius: 50%; color: rgba(255,255,255,0.92); font-weight: 800; font-size: 19px;
        box-shadow: 0 4px 0 rgba(0,0,0,0.55), 0 6px 10px rgba(0,0,0,0.6), inset 0 -6px 10px rgba(0,0,0,0.35), inset 0 6px 8px rgba(255,255,255,0.35);
        text-shadow: 0 1px 2px rgba(0,0,0,0.6); transition: transform 0.05s, box-shadow 0.05s; }
.face.a { background: radial-gradient(circle at 38% 30%, #8ff09a 0%, #2fb344 45%, #13691f 100%); }
.face.b { background: radial-gradient(circle at 38% 30%, #ff9a8f 0%, #e33a2e 45%, #8a1410 100%); }
.face.x { background: radial-gradient(circle at 38% 30%, #9cc7ff 0%, #2f78e0 45%, #133f87 100%); }
.face.y { background: radial-gradient(circle at 38% 30%, #fff3a6 0%, #f2c21b 45%, #9c7404 100%); color: rgba(60,40,0,0.85); text-shadow: none; }
.round { width: 40px; height: 40px; border-radius: 50%; box-shadow: 0 3px 0 rgba(0,0,0,0.6), 0 5px 8px rgba(0,0,0,0.55), inset 0 4px 6px rgba(255,255,255,0.25); }
.round.black { background: radial-gradient(circle at 38% 30%, #55585e, #121315 70%); }
.round.white { background: radial-gradient(circle at 38% 30%, #ffffff, #c9cbcf 70%); }
.pill { width: 46px; height: 18px; border-radius: 9px; background: linear-gradient(#4a4e55, #26292e);
        box-shadow: 0 2px 0 rgba(0,0,0,0.6), inset 0 1px 2px rgba(255,255,255,0.2); }
.arm { width: 34px; height: 34px; background: transparent; }
.arm.on { background: rgba(120,200,255,0.35); border-radius: 6px; }
.caption { font-size: 13px; letter-spacing: 1px; color: #9aa0a8; text-align: center; width: 60px; pointer-events: none; font-weight: 700; }
.stick { width: 104px; height: 104px; border-radius: 50%; touch-action: none; cursor: grab;
         background: radial-gradient(circle, #0b0c0e 55%, #1b1d21 72%, #2f3238 100%); box-shadow: inset 0 4px 10px rgba(0,0,0,0.9), 0 1px 0 rgba(255,255,255,0.08); }
.knob { position: absolute; width: 60px; height: 60px; left: 22px; top: 22px; border-radius: 50%;
        background: radial-gradient(circle at 50% 50%, #3a3d43 0 38%, #2a2d32 39% 100%);
        box-shadow: 0 5px 8px rgba(0,0,0,0.75), inset 0 2px 3px rgba(255,255,255,0.18), inset 0 -3px 5px rgba(0,0,0,0.5); }
.knob::after { content: ''; position: absolute; inset: 9px; border-radius: 50%;
               background: repeating-radial-gradient(circle, #34373d 0 2px, #2b2e33 2px 4px); }
/* The triggers stand behind the shell's shoulders, tilted with them; their lower part is hidden behind the shell. */
.trigger { width: 156px; height: 104px; border-radius: 60px 60px 12px 12px / 34px 34px 12px 12px; overflow: hidden; cursor: pointer;
           touch-action: none; border: 2px solid #0c0d0f; background: linear-gradient(#5a5f67, #33363c 40%, #1f2125);
           box-shadow: inset 0 3px 3px rgba(255,255,255,0.2); }
.trigger.left { transform: rotate(-11deg); }
.trigger.right { transform: rotate(11deg); }
.trigger span { position: absolute; left: 16px; top: 8px; font-size: 14px; font-weight: 800; letter-spacing: 1px; color: #c2c8d0; }
.trigger .value { position: absolute; right: 12px; top: 9px; font-size: 12px; color: #9fd47f; font-weight: 700; width: 32px; text-align: right; }
.trigger .track { position: absolute; left: 46px; right: 48px; top: 12px; height: 11px; border-radius: 6px; background: #121316;
                  box-shadow: inset 0 2px 3px rgba(0,0,0,0.8); }
.trigger .fill { position: absolute; left: 0; top: 0; bottom: 0; width: 0; border-radius: 6px; background: linear-gradient(90deg, #47a81c, #8bea52); }
/* LT runs the other way, so both triggers start (0%) at the middle of the controller and pull outward. */
.trigger.left .fill { left: auto; right: 0; background: linear-gradient(270deg, #47a81c, #8bea52); }
.trigger.left .thumb { left: calc(100% - 8px); }
/* RT mirrors LT: its name at the outer end, its amount at the inner one, as LT's. */
.trigger.right span { left: auto; right: 16px; }
.trigger.right .value { right: auto; left: 12px; text-align: left; }
.trigger.right .track { left: 48px; right: 46px; }
.trigger .thumb { position: absolute; top: -5px; left: -8px; width: 16px; height: 21px; border-radius: 5px; background: linear-gradient(#e8eaed, #9da2a9);
                  box-shadow: 0 2px 4px rgba(0,0,0,0.7); }
.logo { width: 84px; height: 84px; border-radius: 50%; box-shadow: 0 0 18px rgba(116,230,60,0.35), 0 3px 8px rgba(0,0,0,0.7); pointer-events: none; }
/* Pressed and held. */
.face.on, .round.on, .pill.on { transform: translateY(3px); box-shadow: 0 1px 0 rgba(0,0,0,0.55), 0 2px 4px rgba(0,0,0,0.6), inset 0 -4px 8px rgba(0,0,0,0.4); filter: brightness(1.25); }
.knob.on { filter: brightness(1.5); }
.latched { box-shadow: 0 0 0 3px #ffb02e, 0 0 16px 3px rgba(255,176,46,0.8) !important; }
.arm.latched { border-radius: 6px; }
.bar { display: flex; gap: 12px; align-items: center; margin-top: 4px; padding-left: 14px; }
.bar button { height: 34px; padding: 0 22px; border-radius: 17px; font-weight: 800; letter-spacing: 1.5px; font-size: 13px;
              background: var(--vscode-button-secondaryBackground, #3a3d42); color: var(--vscode-button-secondaryForeground, #eee);
              box-shadow: 0 2px 0 rgba(0,0,0,0.4); }
.bar button:hover { filter: brightness(1.15); }
#hold { min-width: 150px; background: #1f6fd1; color: #ffffff; }
#plug { min-width: 130px; }
#plug.plugged { background: #2f7d32; color: #eaffea; }
.controller.unplugged { opacity: 0.45; filter: grayscale(0.8); pointer-events: none; }
#hold.active { background: #ffb02e; color: #241a00; box-shadow: 0 0 14px rgba(255,176,46,0.7); }
#status { font-size: 12px; opacity: 0.85; text-align: left; margin: 2px 0 8px 14px; min-height: 1em; overflow-wrap: anywhere; }
#status.bad { color: var(--vscode-errorForeground); opacity: 1; }
details { margin: 12px 0 0 14px; font-size: 12px; opacity: 0.8; }
details table { border-collapse: collapse; margin-top: 6px; }
details td { padding: 1px 14px 1px 0; }
kbd { font-family: var(--vscode-editor-font-family, monospace); background: var(--vscode-textCodeBlock-background, #333); border-radius: 3px; padding: 0 4px; }
</style></head><body>
<div class="actions">
  <button class="shot" data-action="screenshot" title="Save the console's screen as a PNG and open it">SCREENSHOT</button>
  <button class="reboot" data-action="reboot" title="Restart the console">REBOOT</button>
  <button class="power" data-action="powerOff" title="Switch the console off (an xemu is stopped)">POWER OFF</button>
</div>
<div class="top"><b>Console:</b> <span class="name">${escape(name)}</span></div>
<div class="top">${choosePort
        ? '<label class="port"><b>Controller:</b> <select id="port"><option>1</option><option>2</option><option>3</option><option>4</option></select></label>'
        : '<span class="port"><b>Controller:</b> 1</span>'}</div>
${problem ? `<p id="status" class="bad">${escape(problem)}</p>` : `
<div class="stage"><div class="controller">
  ${trigger('TRIGGER_LEFT', 'LT', 170, 'Q', 'left')}
  ${trigger('TRIGGER_RIGHT', 'RT', 590, 'E', 'right')}
  <svg width="760" height="470" viewBox="0 0 760 470" aria-hidden="true">
    <defs>
      <linearGradient id="shell" x1="0" y1="0" x2="0" y2="1">
        <stop offset="0" stop-color="#4a4e56"/><stop offset="0.45" stop-color="#30333a"/><stop offset="1" stop-color="#17191c"/>
      </linearGradient>
      <radialGradient id="sheen" cx="0.5" cy="0.15" r="0.6"><stop offset="0" stop-color="#ffffff" stop-opacity="0.13"/><stop offset="1" stop-color="#ffffff" stop-opacity="0"/></radialGradient>
      <radialGradient id="well" cx="0.5" cy="0.45" r="0.55"><stop offset="0.7" stop-color="#0f1013"/><stop offset="1" stop-color="#262930"/></radialGradient>
      <linearGradient id="cross" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#4b4f57"/><stop offset="1" stop-color="#23262b"/></linearGradient>
      <filter id="shadow" x="-10%" y="-10%" width="120%" height="130%"><feDropShadow dx="0" dy="8" stdDeviation="9" flood-color="#000" flood-opacity="0.6"/></filter>
    </defs>
    <path filter="url(#shadow)" fill="url(#shell)" stroke="#0c0d0f" stroke-width="3" d="
      M 168 82 C 250 58 510 58 592 82 C 680 104 730 178 745 270 C 758 352 742 438 682 452
      C 630 464 598 430 572 392 C 548 356 500 338 380 338 C 260 338 212 356 188 392
      C 162 430 130 464 78 452 C 18 438 2 352 15 270 C 30 178 80 104 168 82 Z"/>
    <path fill="url(#sheen)" d="M 168 82 C 250 58 510 58 592 82 C 680 104 730 178 745 270 L 15 270 C 30 178 80 104 168 82 Z"/>
    <circle cx="380" cy="138" r="50" fill="url(#well)"/>
    <circle cx="180" cy="180" r="62" fill="url(#well)"/>
    <circle cx="478" cy="300" r="58" fill="url(#well)"/>
    <circle cx="588" cy="172" r="86" fill="#1b1d21" opacity="0.65"/>
    <circle cx="282" cy="300" r="58" fill="url(#well)"/>
    <path fill="url(#cross)" stroke="#0e0f11" stroke-width="2" d="M 265 252 h 34 v 31 h 31 v 34 h -31 v 31 h -34 v -31 h -31 v -34 h 31 z"/>
    <circle cx="282" cy="300" r="7" fill="#1a1c20"/>
    <path fill="#8a9099" d="M 282 260 l 7 10 h -14 z M 282 340 l 7 -10 h -14 z M 242 300 l 10 -7 v 14 z M 322 300 l -10 -7 v 14 z"/>
  </svg>
  ${logo ? `<img class="logo" src="${logo}" alt="XODK" data-at="${at(380, 138, 84, 84)}">` : ''}
  ${stick('LEFT', 180, 180, 'LEFT_THUMB')}
  ${stick('RIGHT', 478, 300, 'RIGHT_THUMB')}
  ${arm('UP', 282, 269, '&uarr;')}${arm('DOWN', 282, 331, '&darr;')}${arm('LEFT', 251, 300, '&larr;')}${arm('RIGHT', 313, 300, '&rarr;')}
  ${pill('BACK', 338, 206, 'Backspace')}${pill('START', 422, 206, 'Enter')}
  ${caption('BACK', 338, 224)}${caption('START', 422, 224)}
  ${face('Y', 588, 118, 'I')}${face('X', 534, 172, 'U')}${face('B', 642, 172, 'K')}${face('A', 588, 226, 'Space')}
  ${round('WHITE', 626, 296, 'O')}${round('BLACK', 676, 270, 'L')}
  ${caption('WHITE', 626, 324)}${caption('BLACK', 676, 298)}
</div></div>
<div id="status"></div>
<div class="bar">
  <button id="plug" class="plugged" title="Pull the pad out, or plug it in again (it starts plugged in)">PLUGGED IN</button>
  <button id="hold" title="HOLD: buttons stay down, sticks and triggers stay where they are left. Click again to release everything">HOLD</button>
</div>
<details><summary>Keys (while this panel has focus)</summary><table>
  <tr><td><kbd>Space</kbd> / <kbd>J</kbd> A</td><td><kbd>K</kbd> B</td><td><kbd>U</kbd> X</td><td><kbd>I</kbd> Y</td></tr>
  <tr><td><kbd>O</kbd> WHITE</td><td><kbd>L</kbd> BLACK</td><td><kbd>Enter</kbd> START</td><td><kbd>Backspace</kbd> BACK</td></tr>
  <tr><td><kbd>W A S D</kbd> left stick</td><td>arrows: right stick</td><td><kbd>T F G H</kbd> / numpad: d-pad</td><td><kbd>Q</kbd> / <kbd>E</kbd> LT / RT</td></tr>
  <tr><td>click a stick: L3 / R3</td></tr>
</table></details>`}
<script nonce="${nonce}">
const vscode = acquireVsCodeApi();
const KEYS = ${JSON.stringify(KEYS)};
let holding = false;
const latched = new Set();
document.querySelectorAll('[data-at]').forEach((element) => {
    for (const part of element.dataset.at.split(';')) {
        const [property, value] = part.split(':');
        element.style[property] = value;
    }
});
const send = (control, value) => vscode.postMessage({ kind: 'set', control, value });
document.querySelectorAll('button[data-action]').forEach((element) =>
    element.addEventListener('click', () => vscode.postMessage({ kind: 'action', action: element.dataset.action })));
const each = (control, act) => document.querySelectorAll('[data-control="' + control + '"]').forEach(act);
const shown = (control, on) => each(control, (element) => element.classList.toggle('on', on));
const mark = (control, on) => each(control, (element) => element.classList.toggle('latched', on));
const press = (control) => {
    send(control, 1);
    shown(control, true);
    if (holding) { latched.add(control); mark(control, true); }
};
const lift = (control) => {
    if (latched.has(control)) return;
    send(control, 0);
    shown(control, false);
};
document.querySelectorAll('button[data-control]').forEach((element) => {
    const control = element.dataset.control;
    element.addEventListener('pointerdown', (event) => { event.preventDefault(); element.setPointerCapture?.(event.pointerId); press(control); });
    element.addEventListener('pointerup', () => lift(control));
    element.addEventListener('pointercancel', () => lift(control));
});
// A trigger: click anywhere along its bar for that much pull, or slide along it; it springs back unless HOLD is on.
document.querySelectorAll('.trigger').forEach((element) => {
    const control = element.dataset.control;
    const track = element.querySelector('.track');
    const fill = element.querySelector('.fill');
    const thumb = element.querySelector('.thumb');
    const shownValue = element.querySelector('.value');
    const mirrored = element.classList.contains('left');
    let dragging = false;
    const set = (value) => {
        fill.style.width = (value * 100) + '%';
        thumb.style.left = 'calc(' + ((mirrored ? 1 - value : value) * 100) + '% - 8px)';
        shownValue.textContent = Math.round(value * 100) + '%';
        send(control, value);
        element.classList.toggle('on', value > 0);
    };
    const at = (event) => {
        // Along the bar (tilted a little with the trigger; its width on screen is close enough).
        const box = track.getBoundingClientRect();
        const along = Math.min(1, Math.max(0, (event.clientX - box.left) / box.width));
        return Math.round((mirrored ? 1 - along : along) * 100) / 100;
    };
    element.addEventListener('pointerdown', (event) => { event.preventDefault(); dragging = true; element.setPointerCapture(event.pointerId); set(at(event)); });
    element.addEventListener('pointermove', (event) => { if (dragging) set(at(event)); });
    const end = () => {
        if (!dragging) return;
        dragging = false;
        if (holding) { latched.add(control); element.classList.add('latched'); } else { set(0); }
    };
    element.addEventListener('pointerup', end);
    element.addEventListener('pointercancel', end);
    element.reset = () => set(0);
});
document.querySelectorAll('.stick').forEach((stick) => {
    const knob = stick.querySelector('.knob');
    const radius = 34;
    let dragging = false, moved = false;
    const place = (x, y) => {
        knob.style.left = (22 + x * radius) + 'px';
        knob.style.top = (22 - y * radius) + 'px';
        send(stick.dataset.x, x);
        send(stick.dataset.y, y);
    };
    const move = (event) => {
        if (!dragging) return;
        const box = stick.getBoundingClientRect();
        const reach = radius * box.width / 104;
        let x = (event.clientX - box.left - box.width / 2) / reach;
        let y = -(event.clientY - box.top - box.height / 2) / reach;
        const length = Math.hypot(x, y);
        if (length > 1) { x /= length; y /= length; }
        if (length > 0.15) moved = true;
        if (moved) place(Math.round(x * 100) / 100, Math.round(y * 100) / 100);
    };
    stick.addEventListener('pointerdown', (event) => { dragging = true; moved = false; stick.setPointerCapture(event.pointerId); move(event); });
    stick.addEventListener('pointermove', move);
    const end = () => {
        if (!dragging) return;
        dragging = false;
        if (!moved) {
            const click = knob.dataset.control;
            press(click);
            if (!holding) setTimeout(() => lift(click), 150);
        } else if (holding) {
            stick.classList.add('latched');
        } else {
            place(0, 0);
        }
    };
    stick.addEventListener('pointerup', end);
    stick.addEventListener('pointercancel', end);
});
const heldKeys = new Set();
window.addEventListener('keydown', (event) => {
    const key = KEYS[event.code];
    if (!key || event.repeat) return;
    event.preventDefault();
    heldKeys.add(event.code);
    send(key.control, key.value);
    shown(key.control, true);
    if (holding) { latched.add(key.control); mark(key.control, true); }
});
window.addEventListener('keyup', (event) => {
    const key = KEYS[event.code];
    if (!key) return;
    heldKeys.delete(event.code);
    if (latched.has(key.control)) return;
    if (![...heldKeys].some((code) => KEYS[code].control === key.control)) { send(key.control, 0); shown(key.control, false); }
});
const releaseAll = () => {
    heldKeys.clear();
    latched.clear();
    vscode.postMessage({ kind: 'release' });
    document.querySelectorAll('.on, .latched').forEach((element) => element.classList.remove('on', 'latched'));
    document.querySelectorAll('.trigger').forEach((trigger) => trigger.reset?.());
    document.querySelectorAll('.knob').forEach((knob) => { knob.style.left = '22px'; knob.style.top = '22px'; });
};
// One button: HOLD turns latching on (amber, "HOLDING - RELEASE"); clicked again it lets everything go and turns it off.
const hold = document.getElementById('hold');
hold?.addEventListener('click', () => {
    if (holding) releaseAll();
    holding = !holding;
    hold.classList.toggle('active', holding);
    hold.textContent = holding ? 'HOLDING \u2013 RELEASE' : 'HOLD';
});
// The port the pad is on (a console): changing it pulls the pad out of the old port and plugs it into the new one.
document.getElementById('port')?.addEventListener('change', (event) => {
    releaseAll();
    plug?.classList.add('plugged');
    if (plug) plug.textContent = 'PLUGGED IN';
    document.querySelector('.controller')?.classList.remove('unplugged');
    vscode.postMessage({ kind: 'port', player: Number(event.target.value) });
});
// PLUGGED IN / UNPLUGGED: the pad as the title sees it, plugged in or pulled out (pulled out, nothing can be pressed).
const plug = document.getElementById('plug');
plug?.addEventListener('click', () => {
    const plugged = !plug.classList.contains('plugged');
    if (!plugged) {
        releaseAll();
        holding = false;
        hold?.classList.remove('active');
        if (hold) hold.textContent = 'HOLD';
    }
    vscode.postMessage({ kind: plugged ? 'plug' : 'unplug' });
    plug.classList.toggle('plugged', plugged);
    plug.textContent = plugged ? 'PLUGGED IN' : 'UNPLUGGED';
    document.querySelector('.controller')?.classList.toggle('unplugged', !plugged);
});
// The controller fits the panel: at most 0.62 of its drawn size, smaller in a narrow or short panel.
const TRIGGER_ROOM = 0;  // drawn pixels above the shell, where the triggers stand
const stage = document.querySelector('.stage');
const controller = document.querySelector('.controller');
const fit = () => {
    if (!stage || !controller) return;
    const scale = Math.max(0.3, Math.min(0.62, (window.innerWidth - 36) / 760, (window.innerHeight - 140) / (470 + TRIGGER_ROOM)));
    controller.style.transform = 'scale(' + scale + ') translateY(' + TRIGGER_ROOM + 'px)';
    stage.style.width = (760 * scale) + 'px';
    stage.style.height = ((470 + TRIGGER_ROOM) * scale) + 'px';
    // Messages sit under the controller, as wide as it is.
    const status = document.getElementById('status');
    if (status) status.style.width = (760 * scale - 14) + 'px';
};
window.addEventListener('resize', fit);
fit();
window.addEventListener('blur', () => { if (!holding) releaseAll(); });
window.addEventListener('message', (event) => {
    const status = document.getElementById('status');
    if (status && event.data.kind === 'status') { status.textContent = event.data.text; status.className = event.data.ok ? '' : 'bad'; }
});
</script></body></html>`;
}
