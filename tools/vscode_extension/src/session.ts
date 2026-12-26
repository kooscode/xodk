// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What F5 (an "xodk" debug configuration) does, as data: the steps to run before gdb (build and deploy, or wait for the
// debugger and name the title) and the cppdbg configuration it becomes. No VS Code here, so the unit tests check the
// resolution (test/session.test.js) and the xemu test runs the very same plan (test/end_to_end.js).

import { Console } from './consoles';
import { findOnPath, searchPathSeparator } from './host';

export const DEFAULT_DEPLOY_FOLDER = 'E:\\XODK-DEV';

export interface TitlePaths {
    // The title's folder (its Makefile), its debug build's symbols (main.elf) and the SDK's folder.
    folder: string;
    symbols: string;
    sdk: string;
}

// Where the plan finds the xodk tool (the extension's own copy) and, for a session without symbols, the empty i386 ELF
// that stands in for the program cppdbg requires (emptyElf); the programs it runs the tool and the build with (python3
// and make unless named), and the host (process.platform; win32 changes how gdb's search path is written).
export interface Helpers {
    tool: string;
    emptyElf: string;
    python?: string;
    make?: string;
    platform?: string;
}

export interface SessionSettings {
    gdbPath: string;
    oxosSymbols: string;
    deployFolder: string;
}

export interface Step {
    label: string;
    command: string;
    args: string[];
    cwd: string;
    env: Record<string, string>;
}

export interface Plan {
    steps: Step[];
    cppdbg: Record<string, unknown>;
}

// The deploy folder's last part names the title's folder for the debugger's title filter (\XODK-DEV\NAME\).
export function titleFilter(deployFolder: string, name: string): string {
    const parts = deployFolder.replace(/\//g, '\\').split(':').pop()!.split('\\').filter((part) => part);
    return `\\${parts.join('\\')}\\${name}\\`;
}

// The title's name on the console: its folder's name, as make's XODK_DEPLOY_NAME.
export function titleName(folder: string): string {
    return folder.replace(/[\\/]+$/, '').split(/[\\/]/).pop() ?? folder;
}

// gdb for the i386 when xodk.gdbPath names none: gdb-multiarch on Linux; on macOS Homebrew's i386-elf-gdb, by the
// path Homebrew installs it at (a VS Code started from the Dock may not have Homebrew on its PATH); on Windows the
// gdb.exe on the PATH (w64devkit's, which reads main.elf), by its full path.
export function defaultGdb(platform: string, exists: (file: string) => boolean, searchPath = ''): string {
    if (platform === 'win32') {
        return findOnPath('gdb.exe', searchPath, ';', exists) ?? 'gdb';
    }
    const places = platform === 'darwin' ? ['/opt/homebrew/bin/i386-elf-gdb', '/usr/local/bin/i386-elf-gdb'] : ['/usr/bin/gdb-multiarch'];
    return places.find(exists) ?? (platform === 'darwin' ? 'i386-elf-gdb' : 'gdb-multiarch');
}

// gdb's solib-search-path: the folders of xodk.oxosSymbols, then for an xemu what `xodk xemu setup` unpacked from its
// OXOS release, as the debugger's library list names them: FOLDER/symbols (oxoskrnl.elf) and FOLDER/symbols/extensions
// (the .xos files). Those are PE files, which a gdb built for ELF alone (Homebrew's i386-elf-gdb) reports an error for
// at every attach, so it gets the kernel's folder only. The folders are separated as the host's PATH is.
export function symbolFolders(oxosSymbols: string, target: Console, gdbPath: string, platform = ''): string {
    const symbols = target.xemuFolder ? `${target.xemuFolder}/symbols` : '';
    const extensions = symbols && !/-elf-gdb[^\\/]*$/.test(gdbPath) ? `${symbols}/extensions` : '';
    return [oxosSymbols, symbols, extensions].filter((folder) => folder).join(searchPathSeparator(platform));
}

// Why a title's folder did not give its paths: make's own words (LLVM not installed, no Makefile, make missing), as
// "not an XODK title" alone sends the reader to the wrong place.
export function titleProblem(folder: string, output: string): string {
    const lines = output.split('\n').map((line) => line.trim()).filter((line) => line);
    const reason = lines.length > 0 ? lines.slice(-3).join(' ') : 'make printed nothing';
    return `${folder}: make print-sdk print-symbols failed, so the title's SDK and symbols are not known: ${reason}`;
}

// The setup commands every XODK debug session gives gdb (as sdk/vscode/manual/launch.json has them).
export function setupCommands(oxosSymbols: string): Array<Record<string, unknown>> {
    return [
        { text: 'set confirm off' },
        { text: 'set remotetimeout 10' },
        { text: '-enable-pretty-printing', ignoreFailures: true },
        { text: 'set sysroot' },
        { text: `set solib-search-path ${oxosSymbols}`, ignoreFailures: true },
    ];
}

// The plan for request "launch" (build, deploy, the title waiting for gdb), "run" (the release build built, deployed and
// started at once with the debugger's wait for gdb off: no gdb follows), "attach" with a title (wait for the
// debugger, tell it which title the symbols are for), or "attach" without one (title undefined: no symbols, for whatever
// runs, a retail title too: wait for the debugger and attach; no title named, no breakpoints).
export function planSession(request: string, name: string, target: Console, title: TitlePaths | undefined, settings: SessionSettings,
    helpers: Helpers): Plan {
    // (A run goes through the launcher's FTP server alone when the console has no debugger.)
    if (!target.debuggerAddress && request !== 'run') {
        throw new Error(`${target.name} has no debugger address`);
    }
    if (!title && request !== 'attach') {
        throw new Error('debugging a title needs its folder (open it in VS Code)');
    }
    const debuggerAddress = target.debuggerAddress ?? '';
    const deployFolder = settings.deployFolder || target.deployFolder || '';
    const environment: Record<string, string> = {
        XODK_CONSOLE: debuggerAddress,
        XODK_FTP: target.ftpAddress ?? '',
        XODK_FTP_ACTIVE: target.ftpActiveAddress ?? '',
        XODK_DEPLOY_FOLDER: settings.deployFolder,
        XODK_GDB: settings.gdbPath,
    };
    const tool = ['-I', helpers.tool];
    const python = helpers.python ?? 'python3';
    const cwd = title?.folder ?? helpers.emptyElf.replace(/[\\/][^\\/]*$/, '');
    const wait: Step = {
        label: "waiting for the console's debugger",
        command: python,
        args: [...tool, 'wait', debuggerAddress],
        cwd,
        env: environment,
    };
    let steps: Step[];
    if (!title) {
        steps = [wait];
    } else if (request === 'attach') {
        steps = [wait, {
            label: 'naming the title for the debugger',
            command: python,
            args: [...tool, 'monitor', debuggerAddress, 'title', titleFilter(deployFolder || DEFAULT_DEPLOY_FOLDER, titleName(title.folder))],
            cwd,
            env: environment,
        }];
    } else if (request === 'run') {
        steps = [{ label: 'building, sending and starting the title', command: helpers.make ?? 'make', args: ['-j8', 'run'], cwd, env: environment }];
    } else {
        steps = [{ label: 'building and sending the title', command: helpers.make ?? 'make', args: ['-j8', 'XODK_DEBUG=yes', 'deploy'], cwd,
            env: environment }];
    }
    const cppdbg = {
        type: 'cppdbg',
        request: 'launch',
        name,
        program: title?.symbols ?? helpers.emptyElf,
        cwd,
        MIMode: 'gdb',
        miDebuggerPath: settings.gdbPath,
        miDebuggerServerAddress: debuggerAddress,
        useExtendedRemote: true,
        stopAtEntry: false,
        setupCommands: setupCommands(symbolFolders(settings.oxosSymbols, target, settings.gdbPath, helpers.platform)),
    };
    return { steps, cppdbg };
}
