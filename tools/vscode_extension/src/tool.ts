// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Running make and the SDK's xodk tool, with their output in the extension's output channel.

import { spawn } from 'child_process';

export interface RunResult {
    code: number;
    output: string;
}

// Runs command; every line it prints goes to log. Ends after timeoutSeconds at the latest (the process is killed).
export function run(command: string, args: string[], cwd: string, env: Record<string, string>, log: (text: string) => void,
    timeoutSeconds = 600): Promise<RunResult> {
    return new Promise((resolve) => {
        // windowsHide: VS Code has no console, and Windows would open a console window for each program otherwise.
        const child = spawn(command, args, { cwd, env: { ...process.env, ...env }, windowsHide: true });
        let output = '';
        const timer = setTimeout(() => child.kill('SIGKILL'), timeoutSeconds * 1000);
        const take = (data: Buffer) => {
            const text = data.toString();
            output += text;
            log(text);
        };
        child.stdout.on('data', take);
        child.stderr.on('data', take);
        child.on('error', (error) => {
            clearTimeout(timer);
            resolve({ code: -1, output: output + String(error) });
        });
        child.on('close', (code) => {
            clearTimeout(timer);
            resolve({ code: code ?? -1, output });
        });
    });
}

// The last line of output that parses as JSON (the xodk tool prints its JSON as one line).
export function lastJson<T>(output: string): T | undefined {
    for (const line of output.trim().split(/\r?\n/).reverse()) {
        try {
            return JSON.parse(line) as T;
        } catch {
            continue;
        }
    }
    return undefined;
}
