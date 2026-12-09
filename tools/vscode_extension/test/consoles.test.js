// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// Merging answers into consoles, xemu and added consoles (src/consoles.ts).

const assert = require('node:assert/strict');
const test = require('node:test');
const out = process.env.XODK_EXTENSION_OUT;
const { parseAnswer } = require(out + '/answers.js');
const { answersFor, manualConsole, mergeAnswers, withPort, xemuConsole } = require(out + '/consoles.js');

const dash = parseAnswer('xodk_dash dash=xodk_dash;version=1.0.0;console=Xbox;ip=192.0.2.10;mac=00:50:f2:12:34:06;kernel=OXOS;'
    + 'dev_folder=E:\\XODK-DEV;debugger=listening;debugger_name=oxos-gdb;debugger_port=2159', '192.0.2.10');
const gdb = parseAnswer('oxos_gdb name=oxos-gdb ip=192.0.2.11 mac=00:50:f2:12:34:07 port=2159 transport=both attached=0 waiting=0 kernel=0.5.13 '
    + 'title=\\Device\\Harddisk0\\Partition1\\Games\\Retail\\default.xbe', '192.0.2.11');

test("one console's dash and debugger are one entry", () => {
    const consoles = mergeAnswers([dash, gdb]);
    assert.equal(consoles.length, 1);
    const entry = consoles[0];
    assert.equal(entry.name, 'Xbox');
    assert.equal(entry.debuggerAddress, '192.0.2.11:2159');
    assert.equal(entry.ftpAddress, '192.0.2.10:21');
    assert.equal(entry.running, 'XODK Dash 1.0.0');
    assert.equal(entry.deployFolder, 'E:\\XODK-DEV');
});

test('the debugger alone: the running title from its answer', () => {
    const [entry] = mergeAnswers([gdb]);
    assert.equal(entry.name, 'oxos-gdb');
    assert.equal(entry.running, '\\Device\\Harddisk0\\Partition1\\Games\\Retail\\default.xbe');
    assert.equal(entry.debuggerState, 'listening');
    assert.equal(entry.ftpAddress, undefined);
});

test("the dash alone: the debugger by its name", () => {
    const [entry] = mergeAnswers([dash]);
    assert.equal(entry.debuggerAddress, 'oxos-gdb.local:2159');
});

test('two consoles stay two', () => {
    const other = parseAnswer('oxos_ftp 00:50:f2:11:22:34 192.0.2.20', '192.0.2.20');
    assert.equal(mergeAnswers([dash, gdb, other]).length, 2);
});

test('a running xemu from its status file, a stopped one without', () => {
    const status = { pid: 1, folder: '/x/xemu', name: 'xemu (xemu)', 'xodk.consoleAddress': 'localhost:12159', 'xodk.ftpAddress': 'localhost:12121',
        'xodk.ftpActiveAddress': '10.0.2.2', discoveryAddresses: ['localhost:12161', 'localhost:12162'] };
    const running = xemuConsole('/x/xemu', status, true);
    assert.equal(running.debuggerAddress, 'localhost:12159');
    assert.equal(running.ftpActiveAddress, '10.0.2.2');
    assert.deepEqual(running.discoveryAddresses, ['localhost:12161', 'localhost:12162']);
    const stopped = xemuConsole('/x/xemu', status, false);
    assert.equal(stopped.xemuRunning, false);
    assert.equal(stopped.debuggerAddress, undefined);
});

test('an added console: the port 2159 by default, a serial bridge as it is', () => {
    assert.equal(manualConsole({ debugger: '192.0.2.11' }).debuggerAddress, '192.0.2.11:2159');
    assert.equal(manualConsole({ debugger: 'localhost:2159', name: 'serial' }).name, 'serial');
    assert.equal(withPort('host:1234', 2159), 'host:1234');
    assert.deepEqual(manualConsole({ debugger: '192.0.2.11' }).discoveryAddresses, ['192.0.2.11:2161']);
});

test('a console behind a bridge or on a serial port is asked at its FTP server, its debugger is the bridge', () => {
    const bridged = manualConsole({ debugger: 'localhost:2161', ftp: '192.0.2.23', name: 'debug kit' });
    assert.equal(bridged.debuggerAddress, 'localhost:2161');
    assert.deepEqual(bridged.discoveryAddresses, ['192.0.2.23:2161']);
    const serial = manualConsole({ serial: '/dev/ttyUSB0', ftp: '192.0.2.23' });
    assert.equal(serial.id, 'serial:/dev/ttyUSB0');
    assert.equal(serial.name, '/dev/ttyUSB0');
    assert.equal(serial.serialDevice, '/dev/ttyUSB0');
    assert.equal(serial.serialBaud, 115200);
    assert.equal(serial.debuggerAddress, undefined, "the bridge's port comes when it runs");
    assert.deepEqual(serial.discoveryAddresses, ['192.0.2.23:2161']);
    assert.deepEqual(manualConsole({ serial: '/dev/ttyUSB0' }).discoveryAddresses, []);
});

test("an added console takes its own answers: from its host on any port, then all of its MAC's, not other consoles'", () => {
    const dashAnswer = parseAnswer('xodk_dash dash=xodk_dash;version=1.0.0;console=kit;ip=192.0.2.24;mac=00:50:f2:00:00:10;kernel=OXOS;'
        + 'dev_folder=E:\\XODK-DEV;debugger=installed', '192.0.2.24');
    const debuggerAnswer = parseAnswer('oxos_gdb name=kit ip=192.0.2.23 mac=00:50:f2:00:00:11 port=2159 transport=both attached=0 waiting=0 '
        + 'kernel=0.5.13 title=x', '192.0.2.23');
    const other = parseAnswer('oxos_gdb name=other ip=192.0.2.10 mac=00:50:f2:00:00:21 port=2159 transport=both attached=0 waiting=0 '
        + 'kernel=0.5.13 title=x', '192.0.2.10');
    const replies = [{ answer: dashAnswer, from: '192.0.2.24:2161' }, { answer: debuggerAnswer, from: '192.0.2.23:50123' },
        { answer: other, from: '192.0.2.10:2161' }];
    const serial = manualConsole({ debugger: 'localhost:2161', ftp: '192.0.2.23', name: 'kit (serial)' });
    assert.deepEqual(answersFor(serial, replies), [dashAnswer, debuggerAnswer]);
    const xemu = { id: 'x', name: 'xemu', source: 'xemu', discoveryAddresses: ['localhost:12161'] };
    assert.deepEqual(answersFor(xemu, [{ answer: other, from: '127.0.0.1:12161' }, { answer: dashAnswer, from: '127.0.0.1:12162' }]), [other]);
});

test('an xemu folder counts when set up, or when its status file describes an xemu that runs', () => {
    const fs = require('node:fs');
    const os = require('node:os');
    const path = require('node:path');
    const { readXemuFolder } = require(out + '/discovery.js');
    const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'xodk_xemu_'));
    try {
        assert.equal(readXemuFolder(folder), undefined);
        fs.mkdirSync(path.join(folder, 'run'));
        const status = { folder, 'xodk.consoleAddress': 'localhost:12159', discoveryAddresses: ['localhost:12161', 'localhost:12162'] };
        fs.writeFileSync(path.join(folder, 'run', 'status.json'), JSON.stringify({ ...status, pid: process.pid }));
        const running = readXemuFolder(folder);
        assert.equal(running.xemuRunning, true);
        assert.equal(running.debuggerAddress, 'localhost:12159');
        fs.writeFileSync(path.join(folder, 'run', 'status.json'), JSON.stringify({ ...status, pid: 2147483646 }));
        assert.equal(readXemuFolder(folder), undefined);
        fs.writeFileSync(path.join(folder, 'bios.bin'), '');
        assert.equal(readXemuFolder(folder).xemuRunning, false);
    } finally {
        fs.rmSync(folder, { recursive: true, force: true });
    }
});
