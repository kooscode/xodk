// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// F5's resolution into steps and a cppdbg configuration (src/session.ts).

const assert = require('node:assert/strict');
const test = require('node:test');
const { defaultGdb, planSession, symbolFolders, titleFilter, titleName, titleProblem } = require(process.env.XODK_EXTENSION_OUT + '/session.js');

const xemu = { id: 'xemu:/x', name: 'xemu', source: 'xemu', debuggerAddress: 'localhost:12159', ftpAddress: 'localhost:12121', ftpActiveAddress: '10.0.2.2' };
const title = { folder: '/work/threads', symbols: '/work/build/debug/bin/main.elf', sdk: '/sdk' };
const settings = { gdbPath: '/usr/bin/gdb-multiarch', oxosSymbols: '/oxos', deployFolder: '' };
const helpers = { tool: '/ext/tool/xodk.py', emptyElf: '/storage/no_symbols.elf' };

test('launch: build and deploy with the console as make settings, then cppdbg on its debugger', () => {
    const plan = planSession('launch', 'XODK: debug on the console', xemu, title, settings, helpers);
    assert.equal(plan.steps.length, 1);
    assert.deepEqual(plan.steps[0].args, ['-j8', 'XODK_DEBUG=yes', 'deploy']);
    assert.equal(plan.steps[0].env.XODK_CONSOLE, 'localhost:12159');
    assert.equal(plan.steps[0].env.XODK_FTP, 'localhost:12121');
    assert.equal(plan.steps[0].env.XODK_FTP_ACTIVE, '10.0.2.2');
    assert.equal(plan.cppdbg.type, 'cppdbg');
    assert.equal(plan.cppdbg.program, '/work/build/debug/bin/main.elf');
    assert.equal(plan.cppdbg.miDebuggerServerAddress, 'localhost:12159');
    assert.equal(plan.cppdbg.useExtendedRemote, true);
    assert.ok(plan.cppdbg.setupCommands.some((command) => command.text === 'set solib-search-path /oxos'));
});

test('run: the release build built, sent and started with no wait for gdb', () => {
    const plan = planSession('run', 'XODK: debug on the console', xemu, title, settings, helpers);
    assert.equal(plan.steps.length, 1);
    assert.deepEqual(plan.steps[0].args, ['-j8', 'run']);
    assert.equal(plan.steps[0].env.XODK_CONSOLE, 'localhost:12159');
    assert.equal(plan.steps[0].env.XODK_FTP, 'localhost:12121');
});

test('attach with a title: wait, then name the title for the debugger', () => {
    const plan = planSession('attach', 'a', { ...xemu, deployFolder: 'E:\\Dev\\Mine' }, title, settings, helpers);
    assert.deepEqual(plan.steps.map((step) => step.args.slice(2, 3)[0]), ['wait', 'monitor']);
    assert.deepEqual(plan.steps[1].args.slice(-2), ['title', '\\Dev\\Mine\\threads\\']);
    assert.equal(plan.cppdbg.program, '/work/build/debug/bin/main.elf');
});

test('attach without symbols: only the wait, the empty program, no title named', () => {
    const plan = planSession('attach', 'a', xemu, undefined, settings, helpers);
    assert.equal(plan.steps.length, 1);
    assert.equal(plan.steps[0].args[2], 'wait');
    assert.equal(plan.cppdbg.program, '/storage/no_symbols.elf');
    assert.equal(plan.cppdbg.cwd, '/storage');
    assert.ok(!JSON.stringify(plan).includes('monitor'));
});

test('the plan runs the Python and make it is given, python3 and make otherwise', () => {
    const named = { ...helpers, python: 'python', make: 'C:\\w64devkit\\bin\\make.exe', platform: 'win32' };
    assert.equal(planSession('launch', 'a', xemu, title, settings, named).steps[0].command, 'C:\\w64devkit\\bin\\make.exe');
    assert.deepEqual(planSession('attach', 'a', xemu, title, settings, named).steps.map((step) => step.command), ['python', 'python']);
    assert.equal(planSession('launch', 'a', xemu, title, settings, helpers).steps[0].command, 'make');
    assert.deepEqual(planSession('attach', 'a', xemu, title, settings, helpers).steps.map((step) => step.command), ['python3', 'python3']);
});

test('a launch needs a title, a console a debugger', () => {
    assert.throws(() => planSession('launch', 'a', xemu, undefined, settings, helpers));
    assert.throws(() => planSession('launch', 'a', { id: 'x', name: 'x', source: 'manual' }, title, settings, helpers));
});

test("the title's name and the debugger's filter", () => {
    assert.equal(titleName('/work/samples/system/threads/'), 'threads');
    assert.equal(titleFilter('E:\\XODK-DEV', 'threads'), '\\XODK-DEV\\threads\\');
});

test('gdb when the setting names none: gdb-multiarch on Linux, Homebrew\'s i386-elf-gdb on macOS', () => {
    assert.equal(defaultGdb('linux', (file) => file === '/usr/bin/gdb-multiarch'), '/usr/bin/gdb-multiarch');
    assert.equal(defaultGdb('linux', () => false), 'gdb-multiarch');
    assert.equal(defaultGdb('darwin', (file) => file === '/opt/homebrew/bin/i386-elf-gdb'), '/opt/homebrew/bin/i386-elf-gdb');
    assert.equal(defaultGdb('darwin', (file) => file === '/usr/local/bin/i386-elf-gdb'), '/usr/local/bin/i386-elf-gdb');
    assert.equal(defaultGdb('darwin', (file) => file === '/usr/bin/gdb-multiarch'), 'i386-elf-gdb');
});

test('gdb on Windows when the setting names none: the gdb.exe on the PATH, by its full path', () => {
    const exists = (file) => file === 'C:\\w64devkit\\bin\\gdb.exe';
    assert.equal(defaultGdb('win32', exists, 'C:\\Windows\\system32;C:\\w64devkit\\bin'), 'C:\\w64devkit\\bin\\gdb.exe');
    assert.equal(defaultGdb('win32', exists, 'C:\\Windows\\system32'), 'gdb');
    assert.equal(defaultGdb('win32', () => true), 'gdb');
});

test('an xemu\'s own kernel and extension symbols follow the setting\'s folders in gdb\'s search path', () => {
    const folder = { ...xemu, xemuFolder: '/home/me/.xodk/xemu' };
    const both = '/home/me/.xodk/xemu/symbols:/home/me/.xodk/xemu/symbols/extensions';
    assert.equal(symbolFolders('', folder, '/usr/bin/gdb-multiarch'), both);
    assert.equal(symbolFolders('/oxos:/more', folder, 'gdb-multiarch'), `/oxos:/more:${both}`);
    assert.equal(symbolFolders('/oxos', { id: 'c', name: 'console', source: 'network' }, 'gdb-multiarch'), '/oxos');
    // The extensions are PE files: a gdb built for ELF alone gets the kernel's folder only.
    assert.equal(symbolFolders('', folder, '/opt/homebrew/bin/i386-elf-gdb'), '/home/me/.xodk/xemu/symbols');
    const plan = planSession('launch', 'XODK: debug on the console', folder, title, { ...settings, oxosSymbols: '' }, helpers);
    assert.ok(plan.cppdbg.setupCommands.some((command) => command.text === `set solib-search-path ${both}`));
    // Windows: a path has a colon of its own, and gdb separates the folders with ; there.
    const windows = { ...xemu, xemuFolder: 'C:\\Users\\me\\.xodk\\xemu' };
    const windowsBoth = 'C:\\Users\\me\\.xodk\\xemu/symbols;C:\\Users\\me\\.xodk\\xemu/symbols/extensions';
    assert.equal(symbolFolders('D:\\oxos', windows, 'C:\\w64devkit\\bin\\gdb.exe', 'win32'), `D:\\oxos;${windowsBoth}`);
    const windowsPlan = planSession('launch', 'a', windows, title, { ...settings, oxosSymbols: '' }, { ...helpers, platform: 'win32' });
    assert.ok(windowsPlan.cppdbg.setupCommands.some((command) => command.text === `set solib-search-path ${windowsBoth}`));
});

test('a title whose make fails is reported with make\'s own words', () => {
    const missing = 'xodk/make/toolchain.mk:30: *** XODK needs LLVM 21: brew install llvm@21 lld@21, or set XODK_LLVM to the folder that holds bin/clang.  Stop.\n';
    assert.match(titleProblem('/work/hello_world', missing), /^\/work\/hello_world: make print-sdk print-symbols failed.*XODK needs LLVM 21: brew install llvm@21 lld@21/);
    assert.match(titleProblem('/work/notes', "make: *** No rule to make target `print-sdk'.  Stop.\n"), /No rule to make target/);
    assert.match(titleProblem('/work/notes', ''), /make printed nothing$/);
});
