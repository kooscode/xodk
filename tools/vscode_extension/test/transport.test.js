// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// Debugging over a serial port: the console's debugger becomes the extension's bridge (src/transport.ts).

const assert = require('node:assert/strict');
const test = require('node:test');
const { debuggerWentQuiet } = require(process.env.XODK_EXTENSION_OUT + '/transport.js');

const base = { id: 'n', name: 'xbox', source: 'network', label: '', stale: false, builds: [], dashAnswering: false, ftpAnswering: false,
    debuggerAnswering: false, ftpAddress: '192.168.1.80:21', debuggerAddress: '192.168.1.80:2159',
    details: ['Active: x', 'Debugger: Not Connected', 'Kernel: DEV'] };

test('a debugger that went quiet is told apart from other failures', () => {
    assert.equal(debuggerWentQuiet('xodk: error: the debugger at 192.168.1.80:2159 did not answer within 90 s'), true);
    assert.equal(debuggerWentQuiet('make: *** [main.o] Error 1'), false);
});

test('a console on a serial port: the bridge is its debugger once it listens, else the view says why not', () => {
    const { bridgeLine, withSerialPort } = require(process.env.XODK_EXTENSION_OUT + '/transport.js');
    const running = withSerialPort(base, '/dev/ttyUSB0', 40001);
    assert.equal(running.debuggerAddress, 'localhost:40001');
    assert.equal(running.details[1], 'Debugger: Serial (/dev/ttyUSB0)');
    const failed = withSerialPort(base, '/dev/ttyUSB0', undefined);
    assert.equal(failed.debuggerAddress, undefined);
    assert.equal(failed.details[1], 'Debugger: Not Connected');
    assert.deepEqual(bridgeLine('xodk: serial bridge for /dev/ttyUSB0 on 127.0.0.1:40001'), { port: 40001 });
    assert.deepEqual(bridgeLine('xodk: error: /dev/ttyUSB0: permission denied'), { error: '/dev/ttyUSB0: permission denied' });
    assert.deepEqual(bridgeLine('console: OXOS kernel'), {});
});

test("a serial console's details come from its serial log when the network says nothing", () => {
    const { takeSerialLine, withSerialPort } = require(process.env.XODK_EXTENSION_OUT + '/transport.js');
    let facts = takeSerialLine({}, 'OXOS kernel (Nov 29 2026 17:59:23): quick boot');
    facts = takeSerialLine(facts, 'boot: title launcher');
    facts = takeSerialLine(facts, 'load \\Device\\CdRom0\\default.xbe: an extension starts \\Device\\x.xbe in its place');
    assert.deepEqual(facts, { kernel: 'OXOS (Nov 29 2026 17:59:23)' });
    facts = takeSerialLine(facts, 'load \\Device\\Harddisk0\\Partition1\\Apps\\Tool\\default.xbe: 0x0');
    const unknown = { ...base, label: 'xbox', details: ['Active: unknown', 'Location: unknown', 'Debugger: Not Connected', 'Kernel: unknown'] };
    const shown = withSerialPort(unknown, '/dev/ttyUSB0', 40001, facts);
    assert.equal(shown.label, 'xbox (Tool)');
    assert.deepEqual(shown.details, ['Active: Tool', 'Location: E:\\Apps\\Tool\\default.xbe',
        'Debugger: Serial (/dev/ttyUSB0)', 'Kernel: OXOS (Nov 29 2026 17:59:23)']);
    assert.deepEqual(takeSerialLine(facts, 'OXOS kernel (Nov 30 2026 09:00:00): cold boot'), { kernel: 'OXOS (Nov 30 2026 09:00:00)' },
        'a boot forgets the title');
});

