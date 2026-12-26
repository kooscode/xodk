// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The consoles the XODK Consoles view shows (registry.ts keeps them over scans): those that answered on port 2161 (XODK
// Dash, OXOS's debugger and FTP server replies of one console merged by its MAC address), the xemus `xodk xemu start`
// runs (their run/status.json), and the ones the user added. Plain data, no VS Code, so the unit tests run it (test/consoles.test.js).

import { Answer, consoleMac, DEBUGGER_PORT, FTP_PORT } from './answers';

export type ConsoleSource = 'network' | 'xemu' | 'manual';

export interface Console {
    id: string;
    name: string;
    source: ConsoleSource;
    ip?: string;
    // The debugger, HOST:PORT; the launcher's FTP server, HOST:PORT; the address the console connects back to for
    // active-mode FTP (xemu's NAT), empty for passive.
    debuggerAddress?: string;
    ftpAddress?: string;
    ftpActiveAddress?: string;
    // What runs: the launcher, or the title the debugger names.
    running?: string;
    // The debugger: "attached", "waiting", "listening", "installed", "none", or unknown.
    debuggerState?: string;
    kernel?: string;
    deployFolder?: string;
    // xemu: its folder, and whether it runs.
    xemuFolder?: string;
    xemuRunning?: boolean;
    // A console reached over a serial port on this PC: the device and its speed (the extension's bridge gives the
    // debugger's address).
    serialDevice?: string;
    serialBaud?: number;
    // HOST:PORT addresses the discovery questions go to directly (xemu's forwarded UDP ports; an added console's
    // debugger at port 2161), for consoles a broadcast does not reach.
    discoveryAddresses?: string[];
}

// An xemu's run/status.json as `xodk xemu start` writes it.
export interface XemuStatus {
    pid: number;
    folder: string;
    name?: string;
    'xodk.consoleAddress'?: string;
    'xodk.ftpAddress'?: string;
    'xodk.ftpActiveAddress'?: string;
    emulatorGdbAddress?: string;
    discoveryAddresses?: string[];
}

// A console the user added (setting xodk.consoles): its debugger on the network (debugger), or a serial port on this PC
// that the extension runs a bridge for (serial, at baud).
export interface ManualConsole {
    name?: string;
    debugger?: string;
    serial?: string;
    baud?: number;
    ftp?: string;
    ftpActiveAddress?: string;
}

// The debugger's address with its port (2159 when none is given).
export function withPort(address: string, port: number): string {
    return /:\d+$/.test(address) ? address : `${address}:${port}`;
}

// One entry per console from the answers of a scan.
export function mergeAnswers(answers: Answer[]): Console[] {
    const byMac = new Map<string, Console>();
    for (const answer of answers) {
        const key = consoleMac(answer.mac) || `ip:${answer.ip}`;
        const entry = byMac.get(key) ?? { id: key, name: answer.ip, source: 'network' as ConsoleSource };
        byMac.set(key, entry);
        if (answer.kind === 'dash') {
            const facts = answer.facts;
            entry.name = facts.console || entry.name;
            entry.ip = answer.ip;
            entry.ftpAddress = `${answer.ip}:${FTP_PORT}`;
            entry.running = `XODK Dash ${facts.version ?? ''}`.trim();
            entry.debuggerState = entry.debuggerState === 'attached' || entry.debuggerState === 'waiting' ? entry.debuggerState : facts.debugger;
            entry.kernel = entry.kernel ?? facts.kernel;
            entry.deployFolder = facts.dev_folder;
            if (!entry.debuggerAddress && facts.debugger_name && facts.debugger !== 'none') {
                const name = facts.debugger_name.endsWith('.local') ? facts.debugger_name : `${facts.debugger_name}.local`;
                entry.debuggerAddress = withPort(name, Number(facts.debugger_port) || DEBUGGER_PORT);
            }
        } else if (answer.kind === 'debugger') {
            entry.debuggerAddress = `${answer.ip}:${answer.port}`;
            entry.debuggerState = answer.attached ? 'attached' : answer.waiting ? 'waiting' : 'listening';
            entry.kernel = answer.kernel || entry.kernel;
            if (!entry.ip) {
                entry.ip = answer.ip;
            }
            if (entry.name === answer.ip || entry.name === entry.ip) {
                entry.name = answer.name || entry.name;
            }
            // The running title, when XODK Dash is not what runs.
            if (!entry.running?.startsWith('XODK Dash') && answer.title) {
                entry.running = answer.title;
            }
        } else {
            entry.ip = entry.ip ?? answer.ip;
            entry.ftpAddress = entry.ftpAddress ?? `${answer.ip}:${FTP_PORT}`;
            entry.running = entry.running ?? 'OXOS FTP server';
        }
    }
    return [...byMac.values()];
}

// An xemu folder as a console: running (from its status file, when its process lives) or stopped (set up).
export function xemuConsole(folder: string, status: XemuStatus | undefined, alive: boolean): Console {
    const name = status?.name ?? `xemu (${folder.split(/[\\/]/).filter((part) => part).pop() ?? folder})`;
    if (!status || !alive) {
        return { id: `xemu:${folder}`, name, source: 'xemu', xemuFolder: folder, xemuRunning: false, running: 'stopped' };
    }
    return {
        id: `xemu:${folder}`,
        name,
        source: 'xemu',
        ip: 'localhost',
        debuggerAddress: status['xodk.consoleAddress'] ?? status.emulatorGdbAddress,
        ftpAddress: status['xodk.ftpAddress'],
        ftpActiveAddress: status['xodk.ftpActiveAddress'],
        xemuFolder: folder,
        xemuRunning: true,
        running: status.emulatorGdbAddress ? "a disc under xemu's GDB server" : undefined,
        discoveryAddresses: status.discoveryAddresses,
    };
}

// The xodk.xemuFolders setting as VS Code's inspect gives it: the workspace's list replaces the user's, which replaces
// the default.
export interface XemuFoldersSetting {
    workspaceValue?: unknown;
    globalValue?: unknown;
}

export interface XemuFoldersChange {
    scope: 'workspace' | 'user';
    // The scope's new list; undefined clears the setting there, so the scope below it (or the default) applies again.
    folders: string[] | undefined;
}

// The changes that take an xemu folder (a path; resolve makes one of a list's entry) out of xodk.xemuFolders: one for
// each scope whose list names it. A list left empty is cleared instead: an empty list would hide the default folder's
// instance from the view while Start Xemu still creates it there. None when only the default names the folder.
export function xemuFoldersWithout(setting: XemuFoldersSetting, folder: string, resolve: (entry: string) => string): XemuFoldersChange[] {
    const changes: XemuFoldersChange[] = [];
    for (const [scope, value] of [['workspace', setting.workspaceValue], ['user', setting.globalValue]] as const) {
        const listed = Array.isArray(value) ? value.filter((entry): entry is string => typeof entry === 'string') : [];
        const others = listed.filter((entry) => resolve(entry) !== folder);
        if (others.length < listed.length) {
            changes.push({ scope, folders: others.length > 0 ? others : undefined });
        }
    }
    return changes;
}

// Whether a host is this PC (a bridge's address says nothing about where the console is).
export function isLoopback(host: string): boolean {
    return /^(localhost|127\.|\[?::1\]?$)/i.test(host);
}

export function manualConsole(entry: ManualConsole): Console {
    const ftpAddress = entry.ftp ? withPort(entry.ftp, FTP_PORT) : undefined;
    const debuggerAddress = entry.debugger && !entry.serial ? withPort(entry.debugger, DEBUGGER_PORT) : undefined;
    // The discovery questions go to the console: its debugger's host, else its FTP server's (a console behind a bridge).
    const hosts = [debuggerAddress, ftpAddress].map((address) => address?.replace(/:\d+$/, ''))
        .filter((host): host is string => host !== undefined && !isLoopback(host));
    return {
        id: entry.serial ? `serial:${entry.serial}` : `manual:${debuggerAddress ?? ''}`,
        name: entry.name || entry.serial || debuggerAddress || 'console',
        source: 'manual',
        debuggerAddress,
        serialDevice: entry.serial,
        serialBaud: entry.serial ? entry.baud ?? 115200 : undefined,
        ftpAddress,
        ftpActiveAddress: entry.ftpActiveAddress || undefined,
        discoveryAddresses: [...new Set(hosts.slice(0, 1))].map((host) => `${host}:2161`),
    };
}

// The answers of one scan that describe a configured console: those from the addresses it was asked at (host and port
// for one on this PC, an xemu's forwarded ports; the host alone for a real console, which may answer from another port
// or, for the title sharing the card, from the title's own address), then every other answer from the same console
// (its MAC address, the debugger's and the title's alike).
export function answersFor(entry: Console, replies: Array<{ answer: Answer; from: string }>): Answer[] {
    const local = (address: string) => address.replace(/^localhost(?=:|$)/, '127.0.0.1');
    const addresses = (entry.discoveryAddresses ?? []).map(local);
    const remote = addresses.filter((address) => !isLoopback(address.replace(/:\d+$/, '')));
    const asked = replies.filter((reply) => addresses.some((address) => {
        const host = address.replace(/:\d+$/, '');
        return isLoopback(host) ? address === reply.from : host === reply.from.replace(/:\d+$/, '') || host === reply.answer.ip;
    }));
    const macs = new Set(remote.length > 0 ? asked.map((reply) => consoleMac(reply.answer.mac)).filter((mac) => mac !== '') : []);
    return replies.filter((reply) => asked.includes(reply) || macs.has(consoleMac(reply.answer.mac))).map((reply) => reply.answer);
}
