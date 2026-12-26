// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// What differs between Linux, macOS and Windows (src/host.ts).

const assert = require('node:assert/strict');
const test = require('node:test');
const { findOnPath, lastLine, makeCommand, outputLines, padEndpoint, pythonCommand, searchPathSeparator, windowsSerialPorts } =
    require(process.env.XODK_EXTENSION_OUT + '/host.js');

test('Python is python3, on Windows python, and the setting wins', () => {
    assert.equal(pythonCommand('linux', ''), 'python3');
    assert.equal(pythonCommand('darwin', ''), 'python3');
    assert.equal(pythonCommand('win32', ''), 'python');
    assert.equal(pythonCommand('win32', ' C:\\Python313\\python.exe '), 'C:\\Python313\\python.exe');
    assert.equal(pythonCommand('linux', '/opt/python/bin/python3'), '/opt/python/bin/python3');
    assert.equal(makeCommand(''), 'make');
    assert.equal(makeCommand('C:\\w64devkit\\bin\\make.exe'), 'C:\\w64devkit\\bin\\make.exe');
});

test("gdb's search path is separated as the host's PATH", () => {
    assert.equal(searchPathSeparator('win32'), ';');
    assert.equal(searchPathSeparator('linux'), ':');
    assert.equal(searchPathSeparator('darwin'), ':');
    assert.equal(searchPathSeparator(''), ':');
});

test('output is split into lines with or without CR', () => {
    assert.deepEqual(outputLines('C:/sdk/xodk\r\nC:/title/build/debug/bin/main.exe\r\n'), ['C:/sdk/xodk', 'C:/title/build/debug/bin/main.exe', '']);
    assert.deepEqual(outputLines('one\ntwo'), ['one', 'two']);
    assert.equal(lastLine('xodk: waiting\r\n127.0.0.1:50123\r\n'), '127.0.0.1:50123');
    assert.equal(lastLine('/home/me/.xodk/consoles/kit/pad.sock\n'), '/home/me/.xodk/consoles/kit/pad.sock');
    assert.equal(lastLine(''), '');
});

test("a pad server is a unix socket's path, or on Windows a local TCP port", () => {
    assert.deepEqual(padEndpoint('/home/me/.xodk/xemu/run/pad.sock'), { path: '/home/me/.xodk/xemu/run/pad.sock' });
    assert.deepEqual(padEndpoint('127.0.0.1:50123'), { host: '127.0.0.1', port: 50123 });
    assert.deepEqual(padEndpoint('localhost:50123\r'), { host: '127.0.0.1', port: 50123 });
    assert.equal(padEndpoint('127.0.0.1:0'), undefined);
    assert.equal(padEndpoint('127.0.0.1:70000'), undefined);
    assert.equal(padEndpoint('192.168.1.20:50123'), undefined);
    assert.equal(padEndpoint("xodk: error: the console's pad relay did not start"), undefined);
    assert.equal(padEndpoint(''), undefined);
});

test("Windows's serial ports come from its registry listing, in numeric order", () => {
    const listing = '\r\nHKEY_LOCAL_MACHINE\\HARDWARE\\DEVICEMAP\\SERIALCOMM\r\n'
        + '    \\Device\\VCP0    REG_SZ    COM12\r\n'
        + '    \\Device\\Serial0    REG_SZ    COM1\r\n'
        + '    \\Device\\Silabser0    REG_SZ    COM3\r\n\r\n';
    assert.deepEqual(windowsSerialPorts(listing), [
        { path: 'COM1', description: '\\Device\\Serial0' },
        { path: 'COM3', description: '\\Device\\Silabser0' },
        { path: 'COM12', description: '\\Device\\VCP0' }]);
    assert.deepEqual(windowsSerialPorts('ERROR: The system was unable to find the specified registry key or value.\r\n'), []);
});

test('a program is found in the first folder of the PATH that has it', () => {
    const files = new Set(['C:\\w64devkit\\bin\\gdb.exe', 'C:\\mingw64\\bin\\gdb.exe', '/usr/bin/gdb']);
    const exists = (file) => files.has(file);
    assert.equal(findOnPath('gdb.exe', 'C:\\Windows\\system32;"C:\\w64devkit\\bin\\";C:\\mingw64\\bin', ';', exists), 'C:\\w64devkit\\bin\\gdb.exe');
    assert.equal(findOnPath('gdb.exe', 'C:\\Windows\\system32;;', ';', exists), undefined);
    assert.equal(findOnPath('gdb', '/usr/local/bin:/usr/bin', ':', exists), '/usr/bin/gdb');
    assert.equal(findOnPath('gdb.exe', '', ';', exists), undefined);
});
