// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What differs between the PCs the extension runs on (Linux, macOS, Windows), as data: the programs it runs by name,
// how the tool's output is split into lines, how a pad server is reached, and the serial ports Windows lists. No VS
// Code here, so the unit tests run it (test/host.test.js).

// Python as the extension starts it for the xodk tool: the xodk.pythonPath setting, else python3, or python on Windows
// (where python.org's installer names it so, and python3 is the Microsoft Store's stub).
export function pythonCommand(platform: string, configured: string): string {
    return configured.trim() || (platform === 'win32' ? 'python' : 'python3');
}

// make as the extension starts it for a title: the xodk.makePath setting, else make on the PATH.
export function makeCommand(configured: string): string {
    return configured.trim() || 'make';
}

// What separates the folders of a search path on the host (gdb's solib-search-path): ; on Windows, where a path has a
// colon of its own, : elsewhere.
export function searchPathSeparator(platform: string): string {
    return platform === 'win32' ? ';' : ':';
}

// The lines of a program's output, without the CR a Windows program ends them with.
export function outputLines(output: string): string[] {
    return output.split(/\r?\n/);
}

// The last line of output that says something (make and the tool print what the extension asked for last).
export function lastLine(output: string): string {
    return outputLines(output.trim()).pop() ?? '';
}

// Where a pad server listens, from what `xodk pad ... socket` prints and an xemu's status file names: a unix socket's
// path, or on Windows, where the tool serves on TCP instead, 127.0.0.1:PORT. undefined for anything else (an error
// line).
export type PadEndpoint = { path: string } | { host: string; port: number };

export function padEndpoint(text: string): PadEndpoint | undefined {
    const local = /^(127\.0\.0\.1|localhost):(\d{1,5})$/.exec(text.trim());
    if (local) {
        const port = Number(local[2]);
        return port >= 1 && port <= 65535 ? { host: '127.0.0.1', port } : undefined;
    }
    return text.startsWith('/') ? { path: text.trim() } : undefined;
}

// The serial ports Windows lists, from `reg query HKLM\HARDWARE\DEVICEMAP\SERIALCOMM` (a line "    \Device\VCP0
// REG_SZ    COM3" for each): the COM names in numeric order, each with the driver's device as its description.
export function windowsSerialPorts(listing: string): Array<{ path: string; description: string }> {
    const found: Array<{ path: string; description: string }> = [];
    for (const line of outputLines(listing)) {
        const entry = /^\s+(.+?)\s+REG_SZ\s+(COM\d+)\s*$/.exec(line);
        if (entry) {
            found.push({ path: entry[2], description: entry[1] });
        }
    }
    return found.sort((first, second) => Number(first.path.slice(3)) - Number(second.path.slice(3)));
}

// gdb.exe in the first folder of the PATH that has it (PATH's text, its separator): the full path, as the C/C++
// extension starts the debugger without a shell. undefined when no folder has it.
export function findOnPath(program: string, searchPath: string, separator: string, exists: (file: string) => boolean): string | undefined {
    for (const folder of searchPath.split(separator)) {
        const trimmed = folder.trim().replace(/^"(.*)"$/, '$1');
        if (!trimmed) {
            continue;
        }
        const candidate = `${trimmed.replace(/[\\/]+$/, '')}${separator === ';' ? '\\' : '/'}${program}`;
        if (exists(candidate)) {
            return candidate;
        }
    }
    return undefined;
}
