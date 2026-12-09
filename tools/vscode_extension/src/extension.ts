// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK's VS Code extension: the XODK Consoles view (consoles found on the network, xemus, consoles added by hand; each
// with what runs, its debugger and its dev builds), the active console in the status bar, actions on a console, and the
// "xodk" debug type: F5 builds the title's debug version, sends it to the active console with the SDK's xodk tool and
// becomes a cppdbg session attached to the console's debugger (no debug adapter of its own).

import { ChildProcess, spawn } from 'child_process';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import * as vscode from 'vscode';
import { emptyI386Elf } from './empty_elf';
import { DEBUGGER_PORT } from './answers';
import { answersFor, Console, ManualConsole, manualConsole, withPort } from './consoles';
import { addRecent, childPath, consolePath, isXbe, launchArguments, launchWay, parentFolder } from './launch';
import { ConsoleRegistry, ConsoleState, Title, TitleFolder, TitleXbe } from './registry';
import { readXemuFolder, scanNetwork } from './discovery';
import { Helpers, planSession, SessionSettings, TitlePaths } from './session';
import { lastJson, run } from './tool';
import { ControllerAction, ControllerTarget, controllerFollows, showController } from './virtual_pad';
import { bridgeLine, debuggerWentQuiet, SerialFacts, takeSerialLine, withSerialPort } from './transport';
import { Answer, parseAnswer } from './answers';

// --- State

const SELECTED_KEY = 'xodk.selectedConsole';
// The consoles found on the network that are debugged over a serial port of this PC: console id -> serial device, kept
// across windows.
const SERIAL_KEY = 'xodk.serialPorts';

let output: vscode.OutputChannel;
let statusItem: vscode.StatusBarItem;
let context: vscode.ExtensionContext;
// What the scans heard (registry.ts), and the consoles as they are after the latest one.
const registry = new ConsoleRegistry();
let consoles: ConsoleState[] = [];
// Consoles whose dev builds are being listed now (one `xodk console info` at a time each).
const listing = new Set<string>();
// Consoles whose titles are listed again at the next scan: after a deploy, launch, delete or deploy folder change, or
// a title folder opened for the first time. Otherwise the titles are listed once when the dash starts answering, not
// at every scan (a list that changed under an open folder would close it).
const titlesWanted = new Set<string>();
// The tree items opened once (their ids).
const openedOnce = new Set<string>();
// While the view shows: a scan every AUTO_REFRESH_MS.
const AUTO_REFRESH_MS = 5000;
let refreshing = false;
let consolesView: ConsolesView | undefined;
// The serial bridges this window runs (`xodk serial-bridge`), by device: the port gdb connects to once it listens, or why
// it stopped. A bridge that stopped is tried again after BRIDGE_RETRY_MS.
interface Bridge {
    process: ChildProcess;
    port?: number;
    error?: string;
    endedAt?: number;
    // The kernel and the title the console's serial log named last.
    facts: SerialFacts;
    // What the debugger said runs when the bridge started (`monitor info`), until the log names a newer title or boot.
    status?: Answer;
}

// The debugger's answer over a console's serial port, while it is the latest word.
function serialStatus(device: string | undefined): Answer[] {
    const status = device ? bridges.get(device)?.status : undefined;
    return status ? [status] : [];
}
const bridges = new Map<string, Bridge>();
const BRIDGE_RETRY_MS = 30000;
// The consoles' serial logs, as the bridges print them.
let serialLog: vscode.OutputChannel;
// Consoles with an action under way (a deploy, a launch, starting the dash, a debug session): a second one is refused,
// since two at once leave the console's debugger in a state it does not recover from.
const busy = new Set<string>();
// The XODK debug sessions, by the token their cppdbg configuration carries (xodkSession): the console, and whether
// ending the session stops the title (XODK Debug Dash started in its place) or only detaches gdb.
interface XodkSession {
    target: Console;
    stopTitle: boolean;
}
const sessions = new Map<string, XodkSession>();
// The tokens of the sessions VS Code started.
const started = new Set<string>();
const SESSION_START_MS = 30000;
let nextSessionToken = 1;

interface ConsoleDetails {
    facts: Record<string, string>;
    deployFolder: string;
    builds: string[];
    titleFolders?: TitleFolder[];
}

function settings(): vscode.WorkspaceConfiguration {
    return vscode.workspace.getConfiguration('xodk');
}

function log(text: string): void {
    output.append(text);
}

function selectedConsole(): Console | undefined {
    const id = context.workspaceState.get<string>(SELECTED_KEY);
    return consoles.find((entry) => entry.id === id);
}

// --- The SDK and the title

// The SDK's folder: the setting, else what the workspace's title builds against (make print-sdk).
async function sdkFolder(titleFolder?: string): Promise<string | undefined> {
    const configured = settings().get<string>('sdkPath', '');
    if (configured) {
        return configured;
    }
    const folder = titleFolder ?? vscode.workspace.workspaceFolders?.[0]?.uri.fsPath;
    if (!folder) {
        return undefined;
    }
    const printed = await run('make', ['-s', '--no-print-directory', 'print-sdk'], folder, {}, () => undefined, 300);
    return printed.code === 0 ? printed.output.trim().split('\n').pop() : undefined;
}

async function titlePaths(folder: string): Promise<TitlePaths> {
    const printed = await run('make', ['-s', '--no-print-directory', 'XODK_DEBUG=yes', 'print-sdk', 'print-symbols'], folder, {}, () => undefined, 300);
    const lines = printed.output.trim().split('\n');
    if (printed.code !== 0 || lines.length < 2) {
        throw new Error(`${folder} is not an XODK title (make print-sdk print-symbols failed)`);
    }
    const symbols = lines[lines.length - 1].replace(/main\.exe$/, 'main.elf');
    return { sdk: lines[lines.length - 2], symbols, folder };
}

// The extension's own copy of the SDK's xodk tool (in the .vsix), so the console actions need no SDK or open folder,
// and the empty program of a session without symbols, written once into the extension's storage.
function helpers(): Helpers {
    const storage = context.globalStorageUri.fsPath;
    const emptyElf = path.join(storage, 'no_symbols.elf');
    if (!fs.existsSync(emptyElf)) {
        fs.mkdirSync(storage, { recursive: true });
        fs.writeFileSync(emptyElf, emptyI386Elf());
    }
    return { tool: path.join(context.extensionPath, 'tool', 'xodk.py'), emptyElf };
}

// The tool's environment for a console: on a serial port, its messages name the port rather than the helper's local address.
function debuggerNaming(target: Console | undefined): Record<string, string> {
    const device = target ? serialDeviceOf(target) : undefined;
    // An xemu's folder tells the tool its forwarded ports (the debugger's discovery port: log, remote pad).
    const folder: Record<string, string> = target?.xemuFolder ? { XODK_XEMU_FOLDER: target.xemuFolder } : {};
    return device ? { ...folder, XODK_DEBUGGER_NAME: `serial port ${device}` } : folder;
}

async function tool(args: string[], quiet = false, target?: Console): Promise<{ code: number; output: string }> {
    const environment: Record<string, string> = { ...debuggerNaming(target) };
    const xemu = settings().get<string>('xemuPath', '');
    if (xemu) {
        environment.XODK_XEMU = xemu;
    }
    return run('python3', ['-I', helpers().tool, ...args], context.globalStorageUri.fsPath, environment, quiet ? () => undefined : log);
}

function ftpArguments(target: Console): string[] {
    return ['--ftp', target.ftpAddress!, ...(target.ftpActiveAddress ? ['--active-address', target.ftpActiveAddress] : []),
        ...(settings().get<string>('deployFolder', '') ? ['--folder', settings().get<string>('deployFolder', '')] : [])];
}

// --- Screenshots

// What a debug session's adapter said last: whether the title is stopped, and the debug console's output while a
// screenshot listens for `monitor display`'s answer.
interface SessionWatch {
    stopped: boolean;
    listener?: (text: string) => void;
    stoppedWaiters: (() => void)[];
}
const watches = new Map<string, SessionWatch>();

function watchOf(session: vscode.DebugSession): SessionWatch {
    let watch = watches.get(session.id);
    if (!watch) {
        watch = { stopped: false, stoppedWaiters: [] };
        watches.set(session.id, watch);
    }
    return watch;
}

const sessionTracker: vscode.DebugAdapterTrackerFactory = {
    createDebugAdapterTracker(session: vscode.DebugSession) {
        return {
            onDidSendMessage(message: { type?: string; event?: string; body?: { output?: string } }) {
                if (message.type !== 'event') {
                    return;
                }
                const watch = watchOf(session);
                if (message.event === 'stopped') {
                    watch.stopped = true;
                    watch.stoppedWaiters.splice(0).forEach((resolve) => resolve());
                } else if (message.event === 'continued') {
                    watch.stopped = false;
                } else if (message.event === 'output' && message.body?.output) {
                    watch.listener?.(message.body.output);
                }
            },
            onExit() {
                watches.delete(session.id);
            },
        };
    },
};

// The XODK debug session on target, if one runs.
function sessionOn(target: Console): vscode.DebugSession | undefined {
    const session = vscode.debug.activeDebugSession;
    const token = session?.configuration.xodkSession as string | undefined;
    return token !== undefined && sessions.get(token)?.target.id === target.id ? session : undefined;
}

// Where screenshots go: the workspace's build/screenshots (all build output under build/), else the user's home folder.
function screenshotPath(target: Console): string {
    const workspace = vscode.workspace.workspaceFolders?.[0]?.uri.fsPath;
    const folder = workspace ? path.join(workspace, 'build', 'screenshots') : os.homedir();
    fs.mkdirSync(folder, { recursive: true });
    const stamp = new Date().toISOString().replace(/[-:]/g, '').replace('T', '_').slice(0, 15);
    const name = (target.name || 'console').replace(/[^A-Za-z0-9_.-]+/g, '_');
    return path.join(folder, `${name}_${stamp}.png`);
}

// The debugger's line naming the frame on screen (tools/xodk/xodk.py, parse_display), whole: the tool reads the aspect
// fields after the format too.
const DISPLAY_LINE = /framebuffer\s+(none|0x[0-9a-fA-F]+\s+width\s+\d+\s+height\s+\d+\s+pitch\s+\d+\s+format\s+\w+)[^\r\n]*/;
const BYTES_PER_PIXEL: Record<string, number> = { X8R8G8B8: 4, R5G6B5: 2, X1R5G5B5: 2 };
// The GPU's linear view of memory: tiled buffers read untiled through it.
const LINEAR_VIEW = 0xF0000000;
const READ_CHUNK = 0x10000;

// Inside a debug session gdb owns the console's debugger: the frame is read through the session (paused for it if it
// runs, resumed afterwards), then the SDK's tool makes the PNG.
async function screenshotThroughSession(session: vscode.DebugSession, out: string): Promise<boolean> {
    const watch = watchOf(session);
    const wasRunning = !watch.stopped;
    let threadId = 0;
    if (wasRunning) {
        const stopped = new Promise<void>((resolve) => watch.stoppedWaiters.push(resolve));
        const threads = await session.customRequest('threads') as { threads: { id: number }[] };
        threadId = threads.threads[0]?.id ?? 0;
        await session.customRequest('pause', { threadId });
        await Promise.race([stopped, new Promise((resolve) => setTimeout(resolve, 5000))]);
    }
    try {
        let said = '';
        watch.listener = (text) => said += text;
        await Promise.resolve(session.customRequest('evaluate', { expression: '-exec monitor display', context: 'repl' })).catch(() => undefined);
        for (let waited = 0; !DISPLAY_LINE.test(said) && waited < 3000; waited += 100) {
            await new Promise((resolve) => setTimeout(resolve, 100));
        }
        watch.listener = undefined;
        const line = said.match(DISPLAY_LINE);
        if (!line) {
            void vscode.window.showErrorMessage('XODK: the console\'s debugger has no `monitor display` (screenshots need OXOS 0.6.8 or later)');
            return false;
        }
        const fields = line[1].split(/\s+/);
        if (fields[0] === 'none') {
            // A debugger that adds the video registers after `none` has a display on that it cannot read.
            void vscode.window.showErrorMessage(`XODK: Screenshot failed (${/none\s+\S/.test(line[0]) ? `\`monitor display\`: ${line[0].trim()}` : 'the console\'s display is off'})`);
            return false;
        }
        const physical = parseInt(fields[0], 16);
        const width = Number(fields[2]);
        const height = Number(fields[4]);
        const pitch = Number(fields[6]);
        const length = pitch * (height - 1) + width * (BYTES_PER_PIXEL[fields[8]] ?? 4);
        const pixels = Buffer.alloc(length);
        for (let offset = 0; offset < length; offset += READ_CHUNK) {
            const count = Math.min(READ_CHUNK, length - offset);
            const reply = await session.customRequest('readMemory', { memoryReference: `0x${(LINEAR_VIEW + physical + offset).toString(16)}`, count }) as
                { data?: string };
            Buffer.from(reply.data ?? '', 'base64').copy(pixels, offset);
        }
        const raw = `${out}.raw`;
        fs.writeFileSync(raw, pixels);
        const result = await tool(['screenshot', '--pixels', raw, '--display', line[0], out]);
        fs.rmSync(raw, { force: true });
        return result.code === 0;
    } finally {
        watch.listener = undefined;
        if (wasRunning) {
            await Promise.resolve(session.customRequest('continue', { threadId })).catch(() => undefined);
        }
    }
}

async function takeScreenshot(target: Console): Promise<void> {
    const out = screenshotPath(target);
    const session = sessionOn(target);
    const taken = await vscode.window.withProgress({ location: vscode.ProgressLocation.Notification, title: 'XODK: taking a screenshot' }, async () => {
        if (session) {
            return screenshotThroughSession(session, out);
        }
        if (!target.debuggerAddress) {
            void vscode.window.showErrorMessage(`XODK: screenshots need ${target.name}'s debugger on the network`);
            return false;
        }
        let ok = false;
        await exclusive(target, async () => {
            const result = await tool(['screenshot', target.debuggerAddress!, out], false, target);
            ok = result.code === 0;
            if (!ok) {
                // The tool's own reason, in the message itself.
                const reason = result.output.split('\n').reverse().find((line) => line.startsWith('xodk: error: '))?.slice('xodk: error: '.length);
                void vscode.window.showErrorMessage(`XODK: Screenshot failed (${reason ?? 'see the XODK output'})`);
            }
        });
        return ok;
    });
    if (taken && fs.existsSync(out)) {
        // In the editor area itself (xodk.screenshotBeside: in a split beside it).
        const column = settings().get<boolean>('screenshotBeside', false) ? vscode.ViewColumn.Beside : vscode.ViewColumn.Active;
        await vscode.commands.executeCommand('vscode.open', vscode.Uri.file(out), { preview: false, viewColumn: column });
    }
}

// --- Network or serial

function serialPorts(): Record<string, string> {
    return context.globalState.get<Record<string, string>>(SERIAL_KEY, {});
}

// The serial port a console is debugged over: the one it was added with, or the one chosen for a network console.
function serialDeviceOf(entry: Console): string | undefined {
    return entry.serialDevice ?? serialPorts()[entry.id];
}

// A serial device as the view shows it: the node it stands for (/dev/serial/by-id/... is /dev/ttyACM0).
function shownDevice(device: string): string {
    try {
        return fs.realpathSync(device);
    } catch {
        return device;
    }
}

// The consoles as the actions use them: one debugged over a serial port has this window's bridge for it as its debugger.
function currentConsoles(now: number): ConsoleState[] {
    return registry.consoles(now).map((entry) => {
        const device = serialDeviceOf(entry);
        if (!device) {
            return entry;
        }
        const running = bridges.get(device);
        return withSerialPort(entry, shownDevice(device), running?.endedAt === undefined ? running?.port : undefined, running?.facts);
    });
}

// Starts the bridge for a console on a serial port, unless one runs (or stopped less than BRIDGE_RETRY_MS ago).
function startBridge(device: string, baud: number): void {
    const existing = bridges.get(device);
    if (existing && (existing.endedAt === undefined || Date.now() - existing.endedAt < BRIDGE_RETRY_MS)) {
        return;
    }
    const child = spawn('python3', ['-I', helpers().tool, 'serial-bridge', device, '--port', '0', '--baud', String(baud), '--status']);
    const bridge: Bridge = { process: child, facts: {} };
    bridges.set(device, bridge);
    let pending = '';
    child.stdout.on('data', (data: Buffer) => {
        pending += data.toString();
        const lines = pending.split('\n');
        pending = lines.pop() ?? '';
        for (const line of lines) {
            const status = /^xodk: status: (oxos_gdb .*)$/.exec(line);
            if (status) {
                bridge.status = parseAnswer(status[1], '');
                void (consolesView && refreshConsoles(consolesView));
                continue;
            }
            const parsed = bridgeLine(line);
            if (parsed.port !== undefined) {
                bridge.port = parsed.port;
                consoles = currentConsoles(Date.now());
                consolesView?.changed();
            }
            bridge.error = parsed.error ?? bridge.error;
            if (line.startsWith('console: ')) {
                const text = line.slice('console: '.length);
                const before = bridge.facts;
                bridge.facts = takeSerialLine(before, text);
                if (bridge.facts !== before) {
                    bridge.status = undefined; // a newer title or a boot than the debugger's answer
                    consoles = currentConsoles(Date.now());
                    consolesView?.changed();
                }
            }
            serialLog.appendLine(`${device}: ${line.replace(/^console: /, '')}`);
        }
    });
    child.stderr.on('data', (data: Buffer) => serialLog.append(data.toString()));
    child.on('error', (error) => {
        bridge.error = String(error);
    });
    child.on('close', () => {
        bridge.endedAt = Date.now();
        bridge.error = bridge.error ?? 'the bridge stopped';
        consoles = currentConsoles(Date.now());
        consolesView?.changed();
    });
}

function stopBridge(device: string): void {
    const bridge = bridges.get(device);
    bridges.delete(device);
    if (bridge && bridge.endedAt === undefined) {
        bridge.process.kill('SIGTERM');
    }
}

// Debug over serial…: a network console debugged over a serial port of this PC (chosen here), or back over the network.
async function useSerialPort(target: Console, serial: boolean, view: ConsolesView): Promise<void> {
    const ports = { ...serialPorts() };
    if (serial) {
        const device = await pickSerialDevice();
        if (!device) {
            return;
        }
        ports[target.id] = device;
    } else {
        delete ports[target.id];
    }
    await context.globalState.update(SERIAL_KEY, ports);
    await refreshConsoles(view);
    updateStatus();
}

// --- Finding the consoles

// A scan: the network and each configured console asked, the registry told what came back, the view redrawn; then the
// dev builds of the consoles whose XODK Dash answered listed again over FTP.
async function refreshConsoles(view: ConsolesView): Promise<void> {
    if (refreshing) {
        return;
    }
    refreshing = true;
    try {
        const xemus = settings().get<string[]>('xemuFolders', ['~/.xodk/xemu'])
            .map((folder) => readXemuFolder(folder))
            .filter((entry): entry is Console => entry !== undefined);
        const manual = settings().get<ManualConsole[]>('consoles', []).map((entry) => manualConsole(entry));
        for (const entry of manual) {
            if (entry.serialDevice) {
                startBridge(entry.serialDevice, entry.serialBaud ?? 115200);
            }
        }
        // Bridges no console uses any more stop.
        for (const device of [...bridges.keys()]) {
            if (!manual.some((entry) => entry.serialDevice === device) && !Object.values(serialPorts()).includes(device)) {
                stopBridge(device);
            }
        }
        const known = [...xemus, ...manual];
        const direct = known.flatMap((entry) => entry.discoveryAddresses ?? []);
        const replies = await scanNetwork(settings().get<number>('discoveryMilliseconds', 1500), direct);
        const now = Date.now();
        // Answers to a configured console's own addresses describe it; the rest are consoles found on the network.
        const ownAnswers = (entry: Console) => [...answersFor(entry, replies), ...serialStatus(entry.serialDevice)];
        const claimed = new Set(known.flatMap((entry) => ownAnswers(entry)));
        // A network console debugged over a serial port: its debugger's answer over serial joins it by its MAC address.
        const overSerial = Object.values(serialPorts()).flatMap((device) => serialStatus(device));
        registry.observeNetwork([...replies.map((reply) => reply.answer).filter((answer) => !claimed.has(answer)), ...overSerial], now);
        for (const entry of known) {
            registry.observeConfigured(entry, ownAnswers(entry), now);
        }
        registry.keepConfigured(new Set(known.map((entry) => entry.id)));
        // Consoles debugged over serial stay listed while their title holds the network card; their bridges run.
        const ports = serialPorts();
        registry.keep(new Set(Object.keys(ports)));
        for (const device of Object.values(ports)) {
            startBridge(device, 115200);
        }
        consoles = currentConsoles(now);
        view.changed();
        updateStatus();
        const toList = consoles.filter((entry) => entry.dashAnswering && entry.ftpAddress && !listing.has(entry.id)
            && (!entry.titlesListed || titlesWanted.has(entry.id)));
        await Promise.all(toList.map(async (entry) => {
            listing.add(entry.id);
            titlesWanted.delete(entry.id);
            try {
                const answer = await tool(['console', 'info', ...ftpArguments(entry)], true).catch(() => undefined);
                const info = answer && answer.code === 0 ? lastJson<ConsoleDetails>(answer.output) : undefined;
                if (info) {
                    registry.setBuilds(entry.id, info.builds, info.deployFolder, Date.now(), info.titleFolders);
                }
            } finally {
                listing.delete(entry.id);
            }
        }));
        consoles = currentConsoles(Date.now());
        view.changed();
    } finally {
        refreshing = false;
    }
}

function updateStatus(): void {
    const target = selectedConsole();
    statusItem.text = target ? `$(vm) XODK: ${target.name}` : '$(vm) XODK: no console';
    statusItem.tooltip = target ? `${target.debuggerAddress ?? 'no debugger'} - click to choose another console` : 'Choose the console to debug on';
    statusItem.show();
}

async function pickConsole(): Promise<Console | undefined> {
    if (consoles.length === 1) {
        return consoles[0];
    }
    const picked = await vscode.window.showQuickPick(consoles.map((entry) => ({ label: entry.label, description: entry.debuggerAddress ?? '', entry })),
        { placeHolder: 'The console to debug on' });
    return picked?.entry;
}

function select(target: Console): void {
    void context.workspaceState.update(SELECTED_KEY, target.id);
    updateStatus();
    controllerFollows(controllerTarget(target));
}

// What the Virtual Controller drives for a console: an xemu's virtual pad, or OXOS's remote pad through the tool's relay
// for the chosen port (it starts one when none runs). An xemu started without the virtual pad (by other tools) gets the
// remote pad too, through its forwarded debugger ports.
function controllerTarget(target: Console): ControllerTarget {
    const act = (action: ControllerAction) => void controllerAction(target, action);
    const debuggerAddress = target.debuggerAddress;
    if (!debuggerAddress) {
        return { id: target.id, name: target.name, xemuFolder: target.xemuFolder, act };
    }
    return {
        id: target.id, name: target.name, xemuFolder: target.xemuFolder, act, socketFor: async (player: number) => {
            const result = await tool(['pad', '--console', debuggerAddress, '--player', String(player), 'socket'], true, target);
            const socketPath = result.output.trim().split('\n').pop() ?? '';
            if (result.code !== 0 || !socketPath.startsWith('/')) {
                void vscode.window.showErrorMessage(`XODK: the console's remote pad did not start: ${result.output.trim()}`);
                return undefined;
            }
            return socketPath;
        },
    };
}

// The controller panel's buttons, for the console as the last scan found it: the same actions as the Consoles view's
// (each asks first), with Power Off stopping an xemu.
async function controllerAction(target: Console, action: ControllerAction): Promise<void> {
    const entry = consoles.find((known) => known.id === target.id) ?? target;
    if (action === 'screenshot') {
        await takeScreenshot(entry);
    } else if (action === 'reboot') {
        await vscode.commands.executeCommand('xodk.reboot', { entry });
    } else if (entry.xemuFolder) {
        if (await confirm(`Stop ${entry.name}?`)) {
            await vscode.commands.executeCommand('xodk.stopXemu', { entry });
        }
    } else {
        await vscode.commands.executeCommand('xodk.powerOff', { entry });
    }
}

// Whether this user can make a virtual input device (Linux uinput): xemu's virtual pad needs it.
function uinputWritable(): boolean {
    if (process.platform !== 'linux') {
        return false;
    }
    try {
        fs.accessSync('/dev/uinput', fs.constants.W_OK);
        return true;
    } catch {
        return false;
    }
}

// --- The view

// A console: "NAME (ACTIVE TITLE)"; greyed when it has not answered for a while.
class ConsoleItem extends vscode.TreeItem {
    constructor(readonly entry: ConsoleState, selected: boolean) {
        super(entry.label, vscode.TreeItemCollapsibleState.Collapsed);
        // Ids that stay across scans keep what is open open.
        this.id = entry.id;
        const seen = entry.stale ? (entry.secondsSinceSeen === undefined ? 'not seen' : `not seen for ${entry.secondsSinceSeen} s`) : '';
        const serial = serialDeviceOf(entry) !== undefined;
        this.description = [selected ? 'active console' : '', serial ? 'serial' : '', serial ? '' : seen].filter((part) => part).join(', ');
        const ftpLine = entry.ftpAddress && `FTP: ${entry.ftpAddress}${entry.ftpActiveAddress ? ` (active, back to ${entry.ftpActiveAddress})` : ''}`;
        this.tooltip = [...entry.details, ftpLine]
            .filter((line) => line).join('\n');
        // A console whose XODK Dash answers but whose debugger is turned off (OXOS ships it off): Enable Debugger.
        const debuggerOff = entry.ftpAddress !== undefined && entry.debuggerState === 'disabled';
        this.contextValue = (entry.source === 'xemu' ? (entry.xemuRunning ? 'xodkConsole.xemuRunning' : 'xodkConsole.xemuStopped')
            : (entry.source === 'manual' ? 'xodkConsole.manual' : 'xodkConsole')
                + (entry.serialDevice ? '.port' : serialPorts()[entry.id] ? '.serial' : '')) + (debuggerOff ? '.debuggerOff' : '');
        if (debuggerOff)
            this.description = [this.description, 'debugger off'].filter((part) => part).join(', ');
        this.iconPath = new vscode.ThemeIcon(entry.source === 'xemu' ? 'vm' : 'device-desktop',
            entry.stale ? new vscode.ThemeColor('disabledForeground') : undefined);
        this.command = { command: 'xodk.selectConsole', title: 'Make active', arguments: [this] };
    }
}

// The Titles group, there only while the console's XODK Dash answers: its title folders.
class TitlesItem extends vscode.TreeItem {
    constructor(readonly entry: ConsoleState) {
        super('Titles', vscode.TreeItemCollapsibleState.Expanded);
        this.id = `${entry.id}/titles`;
        this.iconPath = new vscode.ThemeIcon('library');
    }
}

// A title folder by its path, "(Deploy Target)" after the one deploys go to; the others can be made that one.
class TitleFolderItem extends vscode.TreeItem {
    constructor(readonly entry: ConsoleState, readonly titleFolder: TitleFolder) {
        super(titleFolder.deploy ? `${titleFolder.folder} (Deploy Target)` : titleFolder.folder,
            titleFolder.deploy ? vscode.TreeItemCollapsibleState.Expanded : vscode.TreeItemCollapsibleState.Collapsed);
        this.id = `${entry.id}/folder/${titleFolder.folder.toLowerCase()}`;
        this.contextValue = titleFolder.deploy ? 'xodkTitleFolder.deploy' : 'xodkTitleFolder';
        this.iconPath = titleFolder.deploy ? new vscode.ThemeIcon('folder-active', new vscode.ThemeColor('charts.green')) : new vscode.ThemeIcon('folder');
        this.description = titleFolder.titles.length === 0 ? 'no titles' : '';
        this.tooltip = titleFolder.deploy ? `${titleFolder.folder}: development builds are deployed here` : titleFolder.folder;
    }
}

// A title by its folder's path, with its XBEs under it (each launched on its own); in the deploy folder a development
// build, deleted with its folder.
class BuildItem extends vscode.TreeItem {
    // The title's folder on the console (E:\XODK-DEV\NAME) and its own name (NAME).
    readonly folder: string;
    readonly build: string;

    constructor(readonly entry: ConsoleState, readonly title: Title, readonly deploy: boolean) {
        super(title.folder, vscode.TreeItemCollapsibleState.Collapsed);
        this.id = `${entry.id}/title/${title.folder.toLowerCase()}`;
        this.folder = title.folder;
        this.build = title.folder.slice(title.folder.lastIndexOf('\\') + 1);
        this.contextValue = deploy ? 'xodkBuild' : 'xodkTitle';
        this.iconPath = new vscode.ThemeIcon('package');
        this.description = title.xbes.length === 1 && title.xbes[0].name !== this.build ? title.xbes[0].name : '';
        this.tooltip = title.xbes.map((xbe) => `${xbe.path}: ${xbe.name}`).join('\n');
    }
}

// One of a title's XBEs: its file name, its title name beside it.
class XbeItem extends vscode.TreeItem {
    constructor(readonly entry: ConsoleState, readonly xbe: TitleXbe) {
        super(xbe.path.slice(xbe.path.lastIndexOf('\\') + 1), vscode.TreeItemCollapsibleState.None);
        this.id = `${entry.id}/xbe/${xbe.path.toLowerCase()}`;
        this.contextValue = 'xodkXbe';
        this.iconPath = new vscode.ThemeIcon('file-binary');
        this.description = xbe.name;
        this.tooltip = xbe.path;
    }
}

class ConsolesView implements vscode.TreeDataProvider<vscode.TreeItem> {
    private readonly emitter = new vscode.EventEmitter<void>();
    readonly onDidChangeTreeData = this.emitter.event;

    changed(): void {
        this.emitter.fire();
    }

    getTreeItem(item: vscode.TreeItem): vscode.TreeItem {
        return item;
    }

    getChildren(item?: vscode.TreeItem): vscode.TreeItem[] {
        if (!item) {
            const selected = selectedConsole();
            return consoles.map((entry) => new ConsoleItem(entry, entry.id === selected?.id));
        }
        if (item instanceof TitlesItem) {
            return item.entry.titleFolders.map((titleFolder) => new TitleFolderItem(item.entry, titleFolder));
        }
        if (item instanceof TitleFolderItem) {
            return item.titleFolder.titles.map((title) => new BuildItem(item.entry, title, item.titleFolder.deploy));
        }
        if (item instanceof BuildItem) {
            return item.title.xbes.map((xbe) => new XbeItem(item.entry, xbe));
        }
        if (!(item instanceof ConsoleItem)) {
            return [];
        }
        // The current entry (the item may be from before the latest scan).
        const entry = consoles.find((candidate) => candidate.id === item.entry.id) ?? item.entry;
        const lines = entry.details.map((line) => new vscode.TreeItem(line));
        return entry.dashAnswering ? [...lines, new TitlesItem(entry)] : lines;
    }
}

// --- The debug type

class DebugConfigurations implements vscode.DebugConfigurationProvider {
    provideDebugConfigurations(): vscode.DebugConfiguration[] {
        return [
            { type: 'xodk', request: 'launch', name: 'XODK: debug on the console' },
            { type: 'xodk', request: 'attach', name: 'XODK: attach to the console' },
        ];
    }

    resolveDebugConfiguration(_folder: vscode.WorkspaceFolder | undefined, configuration: vscode.DebugConfiguration): vscode.DebugConfiguration {
        if (!configuration.type && !configuration.request) {
            return { type: 'xodk', request: 'launch', name: 'XODK: debug on the console' };
        }
        return configuration;
    }

    async resolveDebugConfigurationWithSubstitutedVariables(folder: vscode.WorkspaceFolder | undefined,
        configuration: vscode.DebugConfiguration): Promise<vscode.DebugConfiguration | undefined> {
        // A title's folder gives its symbols; an attach without one (no folder open, or symbols: false) has none.
        const titleFolder = configuration.symbols === false ? undefined : configuration.title ?? folder?.uri.fsPath;
        if (!titleFolder && configuration.request !== 'attach') {
            void vscode.window.showErrorMessage('XODK: open a title (the folder with its Makefile) to debug it');
            return undefined;
        }
        const target = await chooseTarget(configuration.console);
        if (!target) {
            return undefined;
        }
        const problem = serialProblem(target);
        if (problem) {
            void vscode.window.showErrorMessage(`XODK: ${target.name}: ${problem}`);
            return undefined;
        }
        if (!claim(target)) {
            return undefined;
        }
        let handedOver = false;
        select(target);
        const sessionSettings: SessionSettings = {
            gdbPath: settings().get<string>('gdbPath', '/usr/bin/gdb-multiarch'),
            oxosSymbols: settings().get<string>('oxosSymbols', ''),
            deployFolder: settings().get<string>('deployFolder', ''),
        };
        try {
            // An attach from a folder that is not a title goes on without the title's symbols (the kernel's and the
            // extensions' still come from the console); a launch needs the title.
            let paths: TitlePaths | undefined;
            if (titleFolder) {
                try {
                    paths = await titlePaths(titleFolder);
                } catch (error) {
                    if (configuration.request !== 'attach') {
                        throw error;
                    }
                    log(`${titleFolder} is not an XODK title: attaching without the title's symbols\n`);
                }
            }
            const plan = planSession(configuration.request, configuration.name, target, paths, sessionSettings, helpers());
            output.show(true);
            const succeeded = await vscode.window.withProgress({ location: vscode.ProgressLocation.Notification, title: `XODK: ${target.name}` },
                async (progress) => {
                    for (const step of plan.steps) {
                        progress.report({ message: step.label });
                        log(`> ${step.command} ${step.args.join(' ')}\n`);
                        const result = await run(step.command, step.args, step.cwd, { ...step.env, ...debuggerNaming(target) }, log);
                        if (result.code !== 0) {
                            offerSerial(target, `${step.label} failed`, result.output);
                            return false;
                        }
                    }
                    return true;
                });
            if (!succeeded) {
                return undefined;
            }
            // The console stays claimed while the session runs; its end (onDidTerminateDebugSession) frees it. A launched
            // title is stopped then, an attached one left running.
            const token = String(nextSessionToken++);
            sessions.set(token, { target, stopTitle: configuration.request === 'launch' });
            handedOver = true;
            // A session that never starts (cppdbg missing or refusing the configuration) does not end either: free the
            // console after SESSION_START_MS.
            setTimeout(() => {
                if (sessions.has(token) && !started.has(token)) {
                    sessions.delete(token);
                    busy.delete(target.id);
                }
            }, SESSION_START_MS);
            return { ...plan.cppdbg, xodkSession: token } as unknown as vscode.DebugConfiguration;
        } catch (error) {
            void vscode.window.showErrorMessage(`XODK: ${String(error)}`);
            return undefined;
        } finally {
            if (!handedOver) {
                busy.delete(target.id);
            }
        }
    }
}

// The console a session is for: one named in the configuration (its name, id or debugger address), else the active
// one, else the only one, else the consoleAddress settings, else the user's choice.
async function chooseTarget(named?: string): Promise<Console | undefined> {
    if (named) {
        const found = consoles.find((entry) => entry.name === named || entry.id === named || entry.debuggerAddress === named);
        return found ?? manualConsole({ name: named, debugger: named });
    }
    const selected = selectedConsole();
    if (selected) {
        return selected;
    }
    const address = settings().get<string>('consoleAddress', '');
    if (consoles.length === 0 && address) {
        return manualConsole({ debugger: withPort(address, DEBUGGER_PORT), ftp: settings().get<string>('ftpAddress', '') || undefined,
            ftpActiveAddress: settings().get<string>('ftpActiveAddress', '') || undefined });
    }
    const picked = await pickConsole();
    if (!picked) {
        void vscode.window.showErrorMessage('XODK: no console to debug on; add one in the XODK Consoles view');
    }
    return picked;
}

// The error of a failed step; when the network debugger went quiet (a title that holds the network card), with a button
// that switches the console to serial.
function offerSerial(target: Console, message: string, toolOutput: string): void {
    if (target.source === 'xemu' || serialDeviceOf(target) !== undefined || !debuggerWentQuiet(toolOutput)) {
        void vscode.window.showErrorMessage(`XODK: ${message} (see the XODK output)`);
        return;
    }
    const SWITCH = 'Debug over serial';
    void vscode.window.showErrorMessage(`XODK: ${message}: the debugger does not answer on the network. A title that holds the network card `
        + 'for itself needs serial (a bridge on this PC).', SWITCH).then((answer) => {
        if (answer === SWITCH && consolesView) {
            void useSerialPort(target, true, consolesView);
        }
    });
}

// --- Actions on a console

// Claims the console for an action; false (and a message) while another one is under way there.
function claim(target: Console): boolean {
    if (busy.has(target.id)) {
        void vscode.window.showWarningMessage(`XODK: ${target.name} is busy (a deploy, a launch or a debug session); wait for it to end`);
        return false;
    }
    busy.add(target.id);
    return true;
}

// Runs an action that holds the console while it runs.
async function exclusive(target: Console, action: () => Promise<unknown>): Promise<void> {
    if (!claim(target)) {
        return;
    }
    try {
        await action();
    } finally {
        busy.delete(target.id);
    }
}

// Starts XODK Debug Dash on the console, which ends the title that runs (OXOS's FTP server when the dash is missing).
function dashArguments(target: Console): string[] {
    return ['console', 'dash', ...(target.ftpAddress ? ['--ftp', target.ftpAddress] : []),
        ...(target.ftpActiveAddress ? ['--active-address', target.ftpActiveAddress] : []),
        ...(target.debuggerAddress ? ['--console', target.debuggerAddress] : [])];
}

// Why a console on a serial port has no debugger now (its helper is starting or stopped), or undefined.
function serialProblem(target: Console): string | undefined {
    const device = serialDeviceOf(target);
    if (!device || target.debuggerAddress) {
        return undefined;
    }
    const bridge = bridges.get(device);
    return `the serial port ${device} is not open: ${bridge?.error ?? 'the helper is starting'} (see the "XODK serial" output)`;
}

async function startDash(target: Console, view: ConsolesView): Promise<void> {
    const problem = serialProblem(target);
    if (problem) {
        void vscode.window.showErrorMessage(`XODK: ${target.name}: ${problem}`);
        return;
    }
    await exclusive(target, () => toolAction('starting XODK Debug Dash', dashArguments(target), view, target));
}

// The XODK session to end and how: stopTitle true starts the dash after gdb detaches, false leaves the title running.
async function endSession(stopTitle: boolean): Promise<void> {
    const session = vscode.debug.activeDebugSession;
    const entry = session && sessions.get(String(session.configuration.xodkSession));
    if (!session || !entry) {
        return;
    }
    entry.stopTitle = stopTitle;
    await vscode.debug.stopDebugging(session);
}

// Starts a session on the console: "launch" (the open title, built and sent), "attach" (with the open title's symbols, or
// none when no folder is open) or "attach" with symbols false (none: any title, a retail one too).
async function startDebugging(item: ConsoleItem, request: string, symbols = true): Promise<void> {
    select(item.entry);
    const folder = vscode.workspace.workspaceFolders?.[0];
    const name = request === 'launch' ? 'XODK: debug on the console'
        : symbols && folder ? 'XODK: attach to the console' : `XODK: ${item.entry.name} (no symbols)`;
    await vscode.debug.startDebugging(folder, { type: 'xodk', request, name, console: item.entry.id, ...(symbols ? {} : { symbols: false }) });
}

// Runs the tool with a progress notification; whether it succeeded.
async function toolAction(label: string, args: string[], view: ConsolesView, target?: Console): Promise<boolean> {
    output.show(true);
    const result = await vscode.window.withProgress({ location: vscode.ProgressLocation.Notification, title: `XODK: ${label}` },
        () => tool(args, false, target));
    if (result.code !== 0 && result.output.includes(XEMU_MISSING)) {
        void showXemuMissing();
    } else if (result.code !== 0) {
        void vscode.window.showErrorMessage(`XODK: ${label} failed (see the XODK output)`);
    }
    await refreshConsoles(view);
    return result.code === 0;
}

// What the tool says when it finds no xemu (tools/xodk/xodk.py, find_xemu).
const XEMU_MISSING = 'xemu is not installed';

// No xemu on this PC: where to get it, or where to say it is.
async function showXemuMissing(): Promise<void> {
    const download = 'Get xemu';
    const setPath = 'Set xemu\'s Path';
    const choice = await vscode.window.showErrorMessage('XODK: xemu is not installed (or not where xodk.xemuPath says). Install it from xemu.app ' +
        '(Linux: the AppImage, made executable, as xemu on the PATH; macOS: brew install --cask xemu), or set its path; then try again.',
        download, setPath);
    if (choice === download) {
        void vscode.env.openExternal(vscode.Uri.parse('https://xemu.app'));
    } else if (choice === setPath) {
        void vscode.commands.executeCommand('workbench.action.openSettings', 'xodk.xemuPath');
    }
}

// --- Launch XBE…

// The tool's error line ("xodk: error: ...") without its prefix, or the last line it printed.
function toolError(output: string): string {
    const lines = output.trim().split('\n');
    const error = lines.reverse().find((line) => line.startsWith('xodk: error: '));
    return error ? error.slice('xodk: error: '.length) : lines[0] ?? 'failed';
}

// Browse… over the launcher's FTP server, from the drives' list down to an XBE (or a folder, for its default.xbe).
async function browseConsole(target: ConsoleState): Promise<string | undefined> {
    let folder = '';
    for (;;) {
        const listed = await tool(['console', 'list', folder || '/', '--ftp', target.ftpAddress!,
            ...(target.ftpActiveAddress ? ['--active-address', target.ftpActiveAddress] : [])], true);
        const entries = lastJson<Array<{ name: string; folder: boolean }>>(listed.output);
        if (listed.code !== 0 || !entries) {
            void vscode.window.showErrorMessage(`XODK: ${folder || 'the drives'}: ${toolError(listed.output)}`);
            return undefined;
        }
        const parent = parentFolder(folder);
        const items = [
            ...(parent !== undefined ? [{ label: '$(arrow-up) ..', target: parent, launch: false }] : []),
            ...(folder !== '' && entries.some((entry) => entry.name.toLowerCase() === 'default.xbe')
                ? [{ label: '$(play) Launch this folder', description: 'its default.xbe', target: folder, launch: true }] : []),
            ...entries.filter((entry) => entry.folder || isXbe(entry.name)).map((entry) => ({
                label: `${entry.folder ? '$(folder)' : '$(file-binary)'} ${entry.name}`,
                target: childPath(folder, entry.name),
                launch: !entry.folder,
            })),
        ];
        const picked = await vscode.window.showQuickPick(items, { placeHolder: folder || "The console's drives" });
        if (!picked) {
            return undefined;
        }
        if (picked.launch) {
            return picked.target;
        }
        folder = picked.target;
    }
}

// Asks for a path on the console (recent ones first, Browse… while the launcher answers) and starts it.
async function launchXbe(item: ConsoleItem, view: ConsolesView): Promise<void> {
    const target = consoles.find((entry) => entry.id === item.entry.id) ?? item.entry;
    if (launchWay(target) === 'none') {
        void vscode.window.showErrorMessage(`XODK: neither a launcher nor a debugger answers on ${target.name}`);
        return;
    }
    const recentKey = `xodk.recentXbe.${target.id}`;
    const recent = context.globalState.get<string[]>(recentKey, []);
    const BROWSE = '$(folder-opened) Browse…';
    const picker = vscode.window.createQuickPick();
    picker.title = `Launch an XBE on ${target.name}`;
    picker.placeholder = 'A path on the console: F:\\Games\\Title\\default.xbe, or a folder for its default.xbe';
    picker.items = [...recent.map((path) => ({ label: path, description: 'recent' })),
        ...(launchWay(target) === 'launcher' ? [{ label: BROWSE }] : [])];
    const chosen = await new Promise<string | undefined>((resolve) => {
        picker.onDidAccept(() => {
            resolve(picker.selectedItems[0]?.label ?? picker.value);
            picker.hide();
        });
        picker.onDidHide(() => resolve(undefined));
        picker.show();
    });
    picker.dispose();
    if (!chosen) {
        return;
    }
    const typed = chosen === BROWSE ? await browseConsole(target) : chosen;
    if (!typed) {
        return;
    }
    const { path, error } = consolePath(typed);
    if (!path) {
        void vscode.window.showErrorMessage(`XODK: ${error}`);
        return;
    }
    const args = launchArguments(target, path)!;
    if (!claim(target)) {
        return;
    }
    let result: { code: number; output: string };
    try {
        result = await vscode.window.withProgress({ location: vscode.ProgressLocation.Notification, title: `XODK: starting ${path}` },
            () => tool(args, false, target));
    } finally {
        busy.delete(target.id);
    }
    if (result.code !== 0) {
        void vscode.window.showErrorMessage(`XODK: ${toolError(result.output)}`);
        return;
    }
    await context.globalState.update(recentKey, addRecent(recent, path));
    // The new title shows once it runs and the debugger names it.
    for (const delay of [3000, 6000]) {
        await new Promise((resolve) => setTimeout(resolve, delay));
        await refreshConsoles(view);
    }
}

// The serial ports on this PC: by id where the system names them (Linux), else the USB serial devices (and macOS's cu.*).
function serialDevices(): Array<{ path: string; description: string }> {
    const found: Array<{ path: string; description: string }> = [];
    const named = new Set<string>();
    try {
        for (const name of fs.readdirSync('/dev/serial/by-id')) {
            const path = `/dev/serial/by-id/${name}`;
            const real = fs.realpathSync(path);
            named.add(real);
            found.push({ path, description: real });
        }
    } catch {
        // no /dev/serial/by-id (no USB serial device, or not Linux)
    }
    try {
        for (const name of fs.readdirSync('/dev')) {
            if (/^(ttyUSB\d+|ttyACM\d+|cu\.usb.*)$/.test(name) && !named.has(`/dev/${name}`)) {
                found.push({ path: `/dev/${name}`, description: '' });
            }
        }
    } catch {
        // no /dev
    }
    return found;
}

// The processes other than this window's helpers that have a serial device open (Linux, from /proc): "PID COMMAND".
function portUsers(device: string): string[] {
    const ours = new Set([...bridges.values()].map((bridge) => bridge.process.pid));
    let real: string;
    let processes: string[];
    try {
        real = fs.realpathSync(device);
        processes = fs.readdirSync('/proc').filter((entry) => /^\d+$/.test(entry) && !ours.has(Number(entry)));
    } catch {
        return [];
    }
    const users: string[] = [];
    for (const pid of processes) {
        try {
            if (fs.readdirSync(`/proc/${pid}/fd`).some((fd) => fs.readlinkSync(`/proc/${pid}/fd/${fd}`) === real)) {
                users.push(`${pid} ${fs.readFileSync(`/proc/${pid}/cmdline`, 'latin1').split('\0').join(' ').trim().slice(0, 80)}`);
            }
        } catch {
            // gone, or another user's
        }
    }
    return users;
}

async function pickSerialDevice(): Promise<string | undefined> {
    const TYPE = '$(edit) Type a path…';
    const picked = await vscode.window.showQuickPick([...serialDevices().map((device) => {
        const users = portUsers(device.path);
        return { label: device.path, description: [device.description, users.length ? `in use by ${users[0]}` : ''].filter((part) => part).join(', ') };
    }),
        { label: TYPE, description: '' }], { placeHolder: "The serial port on the console's COM1 (115200 8N1)" });
    if (!picked) {
        return undefined;
    }
    return picked.label === TYPE ? (await vscode.window.showInputBox({ prompt: 'The serial device', value: '/dev/ttyUSB0' })) || undefined : picked.label;
}

// + in the view: a console on the network (a debug IP, NAME.local) or on a serial port of this PC (the extension runs the
// bridge). A console on serial is listed even while
// the title it runs holds the network card.
async function addConsole(): Promise<void> {
    const way = await vscode.window.showQuickPick([
        { label: '$(globe) Network', description: 'its debug IP or NAME.local', way: 'network' },
        { label: '$(plug) Serial port', description: "a serial adapter on this PC, on the console's COM1", way: 'serial' },
    ], { placeHolder: 'How gdb reaches the console' });
    if (!way) {
        return;
    }
    let entry: ManualConsole;
    if (way.way === 'serial') {
        const device = await pickSerialDevice();
        if (!device) {
            return;
        }
        entry = { serial: device };
    } else {
        const debuggerAddress = await vscode.window.showInputBox({ prompt: "The console's debugger: HOST[:PORT] (its debug IP or NAME.local)" });
        if (!debuggerAddress) {
            return;
        }
        entry = { debugger: debuggerAddress };
    }
    // Over serial the network is optional: debugging what runs needs none; sending titles needs the launcher's FTP server.
    let ftp: string | undefined;
    if (way.way === 'network') {
        ftp = await vscode.window.showInputBox({ prompt: 'Its FTP server, HOST[:PORT] (empty: none)' });
    } else {
        const also = await vscode.window.showQuickPick([
            { label: 'Debug only', description: 'attach to what runs; no network needed', network: false },
            { label: 'Also send titles over the network', description: "Deploy & Launch through its launcher's FTP server", network: true },
        ], { placeHolder: 'The network for this console' });
        if (!also) {
            return;
        }
        if (also.network) {
            ftp = await vscode.window.showInputBox({ prompt: "The console's IP (its launcher's FTP server)" });
            if (!ftp) {
                return;
            }
        }
    }
    const suggested = entry.serial ? `Xbox on ${path.basename(entry.serial)}` : entry.debugger!;
    const name = await vscode.window.showInputBox({ prompt: 'A name for it', value: suggested });
    const entries = settings().get<ManualConsole[]>('consoles', []);
    entries.push({ ...entry, name: name || suggested, ...(ftp ? { ftp } : {}) });
    await settings().update('consoles', entries, vscode.ConfigurationTarget.Global);
}

async function removeConsole(item: ConsoleItem): Promise<void> {
    const entries = settings().get<ManualConsole[]>('consoles', []);
    await settings().update('consoles', entries.filter((entry) => manualConsole(entry).id !== item.entry.id), vscode.ConfigurationTarget.Global);
}

async function confirm(question: string, detail?: string, answer = 'Yes'): Promise<boolean> {
    return (await vscode.window.showWarningMessage(question, { modal: true, detail }, answer)) === answer;
}

// --- Activation

export function activate(extensionContext: vscode.ExtensionContext): void {
    context = extensionContext;
    output = vscode.window.createOutputChannel('XODK');
    serialLog = vscode.window.createOutputChannel('XODK serial');
    statusItem = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 50);
    statusItem.command = 'xodk.pickConsole';
    const view = new ConsolesView();
    consolesView = view;
    const needsFtp = (item: { entry: Console } | undefined): boolean => {
        if (!item) {
            void vscode.window.showErrorMessage('XODK: pick it in the XODK Consoles view first');
            return false;
        }
        if (!item.entry.ftpAddress) {
            void vscode.window.showErrorMessage(`XODK: ${item.entry.name} has no FTP server (its launcher)`);
            return false;
        }
        return true;
    };
    const register = (name: string, handler: (...args: never[]) => unknown) => context.subscriptions.push(vscode.commands.registerCommand(name, handler));
    const tree = vscode.window.createTreeView('xodkConsoles', { treeDataProvider: view });
    // The item a command acts on: the one VS Code passes (a menu or an inline button), else the one selected in the
    // view (a keybinding or the Command Palette pass none).
    const chosen = <T>(item: T | undefined, kind: new (...args: never[]) => T): T | undefined =>
        item ?? tree.selection.find((selected): selected is vscode.TreeItem & T => selected instanceof kind);
    // A title folder or title opened for the first time lists the console's titles again.
    context.subscriptions.push(tree.onDidExpandElement((event) => {
        const item = event.element;
        if ((item instanceof TitleFolderItem || item instanceof BuildItem) && item.id && !openedOnce.has(item.id)) {
            openedOnce.add(item.id);
            titlesWanted.add(item.entry.id);
            void refreshConsoles(view);
        }
    }));
    // A scan every AUTO_REFRESH_MS while the view shows.
    const timer = setInterval(() => {
        if (tree.visible) {
            void refreshConsoles(view);
        }
    }, AUTO_REFRESH_MS);
    context.subscriptions.push({ dispose: () => clearInterval(timer) }, tree, tree.onDidChangeVisibility((event) => {
        if (event.visible) {
            void refreshConsoles(view);
        }
    }));
    context.subscriptions.push(output, serialLog, statusItem, { dispose: () => [...bridges.keys()].forEach((device) => stopBridge(device)) },
        vscode.debug.registerDebugConfigurationProvider('xodk', new DebugConfigurations()),
        vscode.debug.registerDebugAdapterTrackerFactory('cppdbg', sessionTracker),
        vscode.workspace.onDidChangeConfiguration((event) => {
            if (event.affectsConfiguration('xodk')) {
                void refreshConsoles(view);
            }
        }));
    register('xodk.refreshConsoles', () => refreshConsoles(view));
    register('xodk.addConsole', () => addConsole());
    register('xodk.removeConsole', (item: ConsoleItem) => removeConsole(item));
    register('xodk.selectConsole', (item: ConsoleItem) => {
        select(item.entry);
        view.changed();
    });
    register('xodk.pickConsole', async () => {
        const picked = await pickConsole();
        if (picked) {
            select(picked);
            view.changed();
        }
    });
    register('xodk.attach', (item: ConsoleItem) => startDebugging(item, 'attach'));
    register('xodk.attachWithoutSymbols', (item: ConsoleItem) => startDebugging(item, 'attach', false));
    register('xodk.deployAndLaunch', (item: ConsoleItem) => startDebugging(item, 'launch'));
    register('xodk.launchXbe', (item: ConsoleItem) => launchXbe(item, view));
    // A development build by its name (the deploy folder's), another title by its folder (its default.xbe), an XBE by its path.
    const launchOnConsole = (entry: ConsoleState, what: string, shown: string) => {
        titlesWanted.add(entry.id);
        return exclusive(entry, () => toolAction(`starting ${shown}`,
            ['console', 'launch', what, ...ftpArguments(entry), ...(entry.debuggerAddress ? ['--console', entry.debuggerAddress] : [])], view));
    };
    const launchBuild = (given?: BuildItem) => {
        const item = chosen(given, BuildItem);
        return needsFtp(item) && item && launchOnConsole(item.entry, item.deploy ? item.build : item.folder, item.folder);
    };
    register('xodk.launchTitleXbe', (given?: XbeItem) => {
        const item = chosen(given, XbeItem);
        return needsFtp(item) && item && launchOnConsole(item.entry, item.xbe.path, item.xbe.path);
    });
    register('xodk.setDeployFolder', async (given?: TitleFolderItem) => {
        const item = chosen(given, TitleFolderItem);
        if (!needsFtp(item) || !item) {
            return;
        }
        titlesWanted.add(item.entry.id);
        await toolAction(`making ${item.titleFolder.folder} the deploy folder`,
            ['console', 'deploy-folder', item.titleFolder.folder, ...ftpArguments(item.entry)], view);
        await refreshConsoles(view);
    });
    const deleteBuild = async (given?: BuildItem) => {
        const item = chosen(given, BuildItem);
        if (!needsFtp(item) || !item || !item.deploy
            || !await confirm(`Delete ${item.folder} on ${item.entry.name}?`, 'Deletes the folder and all its contents. This cannot be undone.', 'Delete')) {
            return;
        }
        titlesWanted.add(item.entry.id);
        await toolAction(`deleting ${item.folder}`, ['console', 'delete', item.build, ...ftpArguments(item.entry)], view);
    };
    register('xodk.launchBuild', launchBuild);
    register('xodk.deleteBuild', deleteBuild);
    register('xodk.buildMenu', async (item: BuildItem) => {
        const launch = { label: `$(play) Launch ${item.build}`, detail: `Run it on ${item.entry.name} (no debugger and no deployment)` };
        const remove = { label: `$(trash) Delete ${item.build}`, detail: `Delete folder and all its contents: ${item.folder}` };
        const picked = await vscode.window.showQuickPick(item.deploy ? [launch, remove] : [launch], { title: `${item.build} (${item.folder})` });
        if (picked === launch) {
            await launchBuild(item);
        } else if (picked === remove) {
            await deleteBuild(item);
        }
    });
    register('xodk.reboot', async (item: ConsoleItem) => needsFtp(item) && await confirm(`Restart ${item.entry.name}?`) &&
        exclusive(item.entry, () => toolAction('restarting the console', ['console', 'reboot', ...ftpArguments(item.entry)], view)));
    // One controller panel: it drives the console chosen (or, from the palette, the active one) and follows the active
    // console as it changes.
    register('xodk.virtualController', (item?: ConsoleItem) => {
        const target = chosen(item, ConsoleItem)?.entry ?? selectedConsole();
        if (!target) {
            void vscode.window.showErrorMessage('XODK: pick a console first');
            return;
        }
        if (chosen(item, ConsoleItem)) {
            select(target);
        }
        showController(controllerTarget(target));
    });
    register('xodk.enableDebugger', async (item: ConsoleItem) => needsFtp(item) &&
        await confirm(`Turn the debugger (oxos_gdb) on and restart ${item.entry.name}?`) &&
        exclusive(item.entry, () => toolAction('turning the debugger on and restarting the console',
            ['console', 'extension', 'oxos_gdb', 'on', '--reboot', ...ftpArguments(item.entry)], view)));
    register('xodk.powerOff', async (item: ConsoleItem) => needsFtp(item) && await confirm(`Switch ${item.entry.name} off?`) &&
        exclusive(item.entry, () => toolAction('switching the console off', ['console', 'poweroff', ...ftpArguments(item.entry)], view)));
    register('xodk.startDash', (item: ConsoleItem) => startDash(item.entry, view));
    register('xodk.useSerial', (item: ConsoleItem) => useSerialPort(item.entry, true, view));
    register('xodk.useNetwork', (item: ConsoleItem) => useSerialPort(item.entry, false, view));
    register('xodk.screenshot', (given?: ConsoleItem) => {
        const target = chosen(given, ConsoleItem)?.entry ?? selectedConsole();
        return target ? takeScreenshot(target) : vscode.window.showErrorMessage('XODK: pick a console first');
    });
    register('xodk.stopTitle', () => endSession(true));
    register('xodk.detach', () => endSession(false));
    // The Stop and Detach buttons show while an XODK session is the active one.
    const showButtons = (session: vscode.DebugSession | undefined) =>
        vscode.commands.executeCommand('setContext', 'xodk.debugging', session?.configuration.xodkSession !== undefined);
    context.subscriptions.push(vscode.debug.onDidChangeActiveDebugSession(showButtons),
        vscode.debug.onDidStartDebugSession((session) => {
            if (session.configuration.xodkSession !== undefined) {
                started.add(String(session.configuration.xodkSession));
                // A deploy came before the session: the console's titles are listed again.
                const entry = sessions.get(String(session.configuration.xodkSession));
                if (entry) {
                    titlesWanted.add(entry.target.id);
                }
            }
        }),
        vscode.debug.onDidTerminateDebugSession((session) => {
            const token = session.configuration.xodkSession;
            const entry = token === undefined ? undefined : sessions.get(String(token));
            if (!entry) {
                return;
            }
            sessions.delete(String(token));
            started.delete(String(token));
            busy.delete(entry.target.id);
            void showButtons(vscode.debug.activeDebugSession);
            if (entry.stopTitle) {
                void startDash(entry.target, view);
            }
        }));
    register('xodk.showActivity', async (item: ConsoleItem) => {
        if (!needsFtp(item)) {
            return;
        }
        const result = await tool(['console', 'info', ...ftpArguments(item.entry)], true);
        const info = lastJson<ConsoleDetails>(result.output);
        output.appendLine(`--- ${item.entry.name}`);
        output.appendLine(info ? Object.entries(info.facts).map(([key, value]) => `${key}: ${value}`).join('\n') : result.output);
        output.show(true);
    });
    // Started with its window (xodk.xemuWindow): the console to watch while titles run on it.
    const startXemu = (folder: string, name: string) => toolAction(`starting ${name}`, ['xemu', 'start', folder,
        ...(settings().get<string>('xemuPath', '') ? ['--xemu', settings().get<string>('xemuPath', '')] : []),
        ...(settings().get<boolean>('xemuWindow', true) ? ['--window'] : []),
        // The virtual pad for the Virtual Controller panel and `xodk pad`, where Linux lets this user make one.
        ...(settings().get<boolean>('xemuVirtualPad', true) && uinputWritable() ? ['--pad'] : [])], view);
    // A new xemu instance in folder: OXOS's latest release (its BIOS, and its xemu disk with OXOS installed) with its
    // debugger turned on and the SDK's own XODK Dash, made without a window. Whether it was made.
    const createXemu = async (folder: string): Promise<boolean> => {
        // The tool inside this extension has no SDK beside it: the SDK's dash is named.
        const sdk = await sdkFolder().catch(() => undefined);
        const dash = sdk ? path.join(sdk, 'tools', 'xodk_dash', 'xodk_dash.xbe') : undefined;
        return toolAction('creating a new xemu instance (downloads OXOS\'s latest release, then boots it once without a window)',
            ['xemu', 'setup', folder, ...(dash && fs.existsSync(dash) ? ['--launcher-xbe', dash] : [])], view);
    };
    const defaultXemuFolder = () => settings().get<string[]>('xemuFolders', ['~/.xodk/xemu'])[0] ?? '~/.xodk/xemu';
    // Start Xemu: an instance's own, or (from the view's title, the welcome or the palette) the first folder's, created
    // first when there is none.
    register('xodk.startXemu', async (item?: ConsoleItem) => {
        const folder = item?.entry.xemuFolder ?? defaultXemuFolder();
        if (readXemuFolder(folder) === undefined && !await createXemu(folder)) {
            return;
        }
        await startXemu(folder, item?.entry.name ?? 'xemu');
    });
    register('xodk.setupXemu', async (item?: ConsoleItem) => {
        const folder = item?.entry.xemuFolder ?? defaultXemuFolder();
        if (readXemuFolder(folder) !== undefined && !await confirm(`Create a new xemu instance in ${folder}?`,
            'It replaces the one there: its disk becomes the latest OXOS release\'s xemu disk, and what was on it is lost.', 'Create New')) {
            return;
        }
        if (!await createXemu(folder)) {
            return;
        }
        const start = 'Start Xemu';
        const choice = await vscode.window.showInformationMessage(`XODK: a new xemu instance is ready in ${folder}: OXOS with its debugger on ` +
            'and XODK Dash.', start);
        if (choice === start) {
            await startXemu(folder, 'xemu');
        }
    });
    register('xodk.stopXemu', (item: ConsoleItem) => toolAction(`stopping ${item.entry.name}`, ['xemu', 'stop', item.entry.xemuFolder!], view));
    updateStatus();
    void refreshConsoles(view);
}

export function deactivate(): void {
    // The serial bridges stop with the window; xemu is stopped by its own action.
    for (const device of [...bridges.keys()]) {
        stopBridge(device);
    }
}
