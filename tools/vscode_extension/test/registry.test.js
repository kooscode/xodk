// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// The consoles view's state over scans (src/registry.ts): what counts, labels and details, greying and dropping.

const assert = require('node:assert/strict');
const test = require('node:test');
const out = process.env.XODK_EXTENSION_OUT;
const { parseAnswer } = require(out + '/answers.js');
const { ConsoleRegistry, DROP_MS, STALE_MS, drivePath, titleNameFrom } = require(out + '/registry.js');
const { xemuConsole } = require(out + '/consoles.js');

const dash = parseAnswer('xodk_dash dash=xodk_dash;version=1.0.0;console=oxos-gdb;ip=192.0.2.10;mac=00:50:f2:12:34:06;kernel=OXOS 0.5.13;'
    + 'dev_folder=E:\\XODK-DEV;debugger=listening;debugger_name=oxos-gdb;debugger_port=2159', '192.0.2.10');
const debuggerFor = (title, extra = '') => parseAnswer(`oxos_gdb name=oxos-gdb ip=192.0.2.11 mac=00:50:f2:12:34:07 port=2159 transport=both `
    + `attached=0 waiting=0 kernel=0.5.13 ${extra}title=${title}`, '192.0.2.11');
const DASH_PATH = '\\Device\\Harddisk0\\Partition2\\OXOS\\apps\\xodk_dash.xbe';
const GAME_PATH = '\\Device\\Harddisk0\\Partition1\\Games\\Sample Title\\default.xbe';

test('the dash and its debugger: one console, labelled with the dash, its dev builds, the details in order', () => {
    const registry = new ConsoleRegistry();
    registry.observeNetwork([dash, debuggerFor(DASH_PATH)], 1000);
    const [entry] = registry.consoles(1000);
    registry.setBuilds(entry.id, ['threads', 'mesh'], 'E:\\XODK-DEV', 1500);
    const [shown] = registry.consoles(1500);
    assert.equal(shown.label, 'oxos-gdb (XODK Dash)');
    assert.deepEqual(shown.builds, ['threads', 'mesh']);
    assert.deepEqual(shown.details, ['Active: XODK Dash', 'Video: unknown', 'Location: C:\\OXOS\\apps\\xodk_dash.xbe', 'Debugger: LAN (192.0.2.11)',
        'FTP: 192.0.2.10', 'Kernel: 0.5.13']);
    assert.equal(shown.stale, false);
});

test('another title starts: the dash, its dev builds and its folder go at once', () => {
    const registry = new ConsoleRegistry();
    registry.observeNetwork([dash, debuggerFor(DASH_PATH)], 1000);
    registry.setBuilds(registry.consoles(1000)[0].id, ['threads'], 'E:\\XODK-DEV', 1100);
    registry.observeNetwork([debuggerFor(GAME_PATH, 'attached=1 ')], 6000);
    const [shown] = registry.consoles(6000);
    assert.equal(shown.label, 'oxos-gdb (Sample Title)');
    assert.equal(shown.dashAnswering, false);
    assert.deepEqual(shown.builds, []);
    assert.equal(shown.deployFolderShown, undefined);
    assert.equal(shown.details[0], 'Active: Sample Title');
    assert.equal(shown.details[2], 'Location: E:\\Games\\Sample Title\\default.xbe');
    assert.equal(shown.details[3], 'Debugger: LAN (192.0.2.11)');
    assert.equal(shown.details[4], 'FTP: Not Running');
});

test('the video mode the debugger names shows between Active and Location', () => {
    const registry = new ConsoleRegistry();
    registry.observeNetwork([debuggerFor(GAME_PATH, 'video=1080i video_aspect=16:9 ')], 1000);
    assert.equal(registry.consoles(1000)[0].details[1], 'Video: 1080i (16:9)');
    registry.observeNetwork([debuggerFor(GAME_PATH, 'video=480p video_aspect=4:3 widescreen_setting=on ')], 3000);
    assert.equal(registry.consoles(3000)[0].details[1], 'Video: 480p (16:9)');
    registry.observeNetwork([debuggerFor(GAME_PATH, 'video=480p video_aspect=4:3 widescreen_setting=off ')], 4000);
    assert.equal(registry.consoles(4000)[0].details[1], 'Video: 480p (4:3)');
    registry.observeNetwork([debuggerFor(GAME_PATH, 'video=off ')], 6000);
    assert.equal(registry.consoles(6000)[0].details[1], 'Video: off');
});

test('one lost answer from the dash does not blank it while the debugger names no other title', () => {
    const registry = new ConsoleRegistry();
    registry.observeNetwork([dash, debuggerFor('')], 1000);
    registry.observeNetwork([debuggerFor('')], 6000);
    assert.equal(registry.consoles(6000)[0].dashAnswering, true);
    registry.observeNetwork([debuggerFor('')], 11000);
    assert.equal(registry.consoles(11000)[0].dashAnswering, false, 'two scans without it: gone');
});

test('the title name: title_name, then a TDATA title ID, the disc, the folder', () => {
    assert.equal(titleNameFrom(debuggerFor(GAME_PATH, 'title_id=58440001 title_name=Some%20Name '), false), 'Some Name');
    assert.equal(titleNameFrom(debuggerFor('\\Device\\Harddisk0\\Partition1\\TDATA\\58440001\\$u\\default.xbe'), false), 'title 58440001');
    assert.equal(titleNameFrom(debuggerFor('\\Device\\CdRom0\\default.xbe'), false), 'the disc');
    assert.equal(titleNameFrom(debuggerFor(GAME_PATH), false), 'Sample Title');
    assert.equal(titleNameFrom(debuggerFor(''), false), undefined);
    assert.equal(titleNameFrom(debuggerFor(GAME_PATH), true), 'XODK Dash');
});

test('a console that stops answering greys, then drops out; a configured one stays, greyed', () => {
    const registry = new ConsoleRegistry();
    registry.observeNetwork([dash], 0);
    const xemu = xemuConsole('/x/xemu', { pid: 1, folder: '/x/xemu', 'xodk.consoleAddress': 'localhost:12159' }, true);
    registry.observeConfigured(xemu, [], 0);
    registry.observeNetwork([], STALE_MS + 1000);
    registry.observeConfigured(xemu, [], STALE_MS + 1000);
    const greyed = registry.consoles(STALE_MS + 1000);
    assert.equal(greyed.find((entry) => entry.source === 'network').stale, true);
    assert.equal(greyed.find((entry) => entry.source === 'network').secondsSinceSeen, 11);
    assert.equal(greyed.find((entry) => entry.source === 'xemu').details[3], 'Debugger: Not Connected');
    const later = registry.consoles(DROP_MS + 1000);
    assert.equal(later.filter((entry) => entry.source === 'network').length, 0);
    assert.equal(later.filter((entry) => entry.source === 'xemu').length, 1);
    registry.keepConfigured(new Set());
    assert.equal(registry.consoles(DROP_MS + 1000).length, 0);
});

test("an xemu's own answers keep its forwarded addresses", () => {
    const registry = new ConsoleRegistry();
    const xemu = xemuConsole('/x/xemu', { pid: 1, folder: '/x/xemu', 'xodk.consoleAddress': 'localhost:12159', 'xodk.ftpAddress': 'localhost:12121' }, true);
    registry.observeConfigured(xemu, [debuggerFor(GAME_PATH)], 1000);
    const [shown] = registry.consoles(1000);
    assert.equal(shown.debuggerAddress, 'localhost:12159');
    assert.equal(shown.label, 'xemu (xemu) (Sample Title)');
});

test('the label and Active line use title_name, then the title ID, then the path', () => {
    const named = new ConsoleRegistry();
    named.observeNetwork([debuggerFor(GAME_PATH, 'title_id=58440001 title_name=Sample%20Title ')], 1000);
    assert.equal(named.consoles(1000)[0].label, 'oxos-gdb (Sample Title)');
    assert.equal(named.consoles(1000)[0].details[0], 'Active: Sample Title');
    const numbered = new ConsoleRegistry();
    numbered.observeNetwork([debuggerFor('\\Device\\Harddisk0\\Partition1\\$u\\default.xbe', 'title_id=58440001 title_name= ')], 1000);
    assert.equal(numbered.consoles(1000)[0].label, 'oxos-gdb (title 58440001)');
});

test("the FTP server answer of a launcher goes with it when another title runs", () => {
    const registry = new ConsoleRegistry();
    const ftp = parseAnswer('oxos_ftp 00:50:f2:12:34:06 192.0.2.10', '192.0.2.10');
    registry.observeNetwork([dash, ftp, debuggerFor(DASH_PATH)], 1000);
    registry.observeNetwork([debuggerFor(GAME_PATH)], 6000);
    const [shown] = registry.consoles(6000);
    assert.equal(shown.ftpAnswering, false);
    assert.equal(shown.dashAnswering, false);
    assert.equal(shown.debuggerAnswering, true);
});

test('a console kept for serial stays listed when the network goes quiet, with its name and FTP server', () => {
    const registry = new ConsoleRegistry();
    registry.observeNetwork([dash], 0);
    const [entry] = registry.consoles(0);
    registry.keep(new Set([entry.id]));
    registry.observeNetwork([], STALE_MS + 1000);
    registry.observeNetwork([], DROP_MS + 1000);
    const [kept] = registry.consoles(DROP_MS + 1000);
    assert.equal(kept.id, entry.id);
    assert.equal(kept.name, 'oxos-gdb');
    assert.equal(kept.ftpAddress, entry.ftpAddress);
    assert.equal(kept.dashAnswering, false);
    registry.keep(new Set());
    assert.equal(registry.consoles(DROP_MS + 1000).length, 0);
});

test("an added console behind a bridge shows the dash's answers and sends titles to the dash's FTP server", () => {
    const { manualConsole } = require(out + '/consoles.js');
    const registry = new ConsoleRegistry();
    const added = manualConsole({ debugger: 'localhost:2161', ftp: '192.0.2.11', name: 'kit (serial)' });
    registry.observeConfigured(added, [dash], 1000);
    const [shown] = registry.consoles(1000);
    assert.equal(shown.label, 'kit (serial) (XODK Dash)');
    assert.equal(shown.dashAnswering, true);
    assert.equal(shown.debuggerAddress, 'localhost:2161');
    assert.equal(shown.ftpAddress, '192.0.2.10:21');
});

test('kernel paths show as drive paths', () => {
    assert.equal(drivePath('\\Device\\Harddisk0\\Partition2\\OXOS\\apps\\xodk_dash.xbe'), 'C:\\OXOS\\apps\\xodk_dash.xbe');
    assert.equal(drivePath('\\Device\\Harddisk0\\Partition1\\XODK-DEV\\triangle\\default.xbe'), 'E:\\XODK-DEV\\triangle\\default.xbe');
    assert.equal(drivePath('\\Device\\HARDDISK0\\partition6\\Apps\\a.xbe'), 'F:\\Apps\\a.xbe');
    assert.equal(drivePath('\\Device\\Harddisk0\\Partition7'), 'G:\\');
    assert.equal(drivePath('\\Device\\CdRom0\\default.xbe'), 'D:\\default.xbe');
    assert.equal(drivePath('\\Device\\Harddisk0\\Partition9\\x.xbe'), '\\Device\\Harddisk0\\Partition9\\x.xbe');
    assert.equal(drivePath('\\Device\\Harddisk0\\Partition10\\x.xbe'), '\\Device\\Harddisk0\\Partition10\\x.xbe');
});

test("the dash's title folders: as SITE TITLES lists them, else the deploy folder's builds", () => {
    const registry = new ConsoleRegistry();
    registry.observeNetwork([dash, debuggerFor(DASH_PATH)], 1000);
    const [entry] = registry.consoles(1000);
    const folders = [
        { folder: 'E:\\XODK-DEV', deploy: true, titles: [{ folder: 'E:\\XODK-DEV\\mesh', xbes: [{ path: 'E:\\XODK-DEV\\mesh\\default.xbe', name: 'Mesh' }] }] },
        { folder: 'F:\\Games', deploy: false, titles: [] },
    ];
    registry.setBuilds(entry.id, ['mesh'], 'E:\\XODK-DEV', 1500, folders);
    assert.deepEqual(registry.consoles(1500)[0].titleFolders, folders);
    registry.setBuilds(entry.id, ['threads'], 'E:\\XODK-DEV', 1600);
    assert.deepEqual(registry.consoles(1600)[0].titleFolders, [{ folder: 'E:\\XODK-DEV', deploy: true,
        titles: [{ folder: 'E:\\XODK-DEV\\threads', xbes: [{ path: 'E:\\XODK-DEV\\threads\\default.xbe', name: 'threads' }] }] }]);
});

test("listed titles stay while the dash keeps answering, and go when it starts again with another build", () => {
    const withBuild = (build) => parseAnswer('xodk_dash dash=xodk_dash;version=1.0.2;build=' + build + ';console=oxos-gdb;ip=192.0.2.10;'
        + 'mac=00:50:f2:12:34:06;kernel=OXOS 0.5.13;dev_folder=E:\\XODK-DEV;debugger=installed;debugger_name=oxos-gdb;debugger_port=2159', '192.0.2.10');
    const registry = new ConsoleRegistry();
    registry.observeNetwork([withBuild('A'), debuggerFor(DASH_PATH)], 1000);
    const id = registry.consoles(1000)[0].id;
    assert.equal(registry.consoles(1000)[0].titlesListed, false);
    registry.setBuilds(id, ['mesh'], 'E:\\XODK-DEV', 1500);
    registry.observeNetwork([withBuild('A'), debuggerFor(DASH_PATH)], 6000);
    assert.equal(registry.consoles(6000)[0].titlesListed, true);
    assert.deepEqual(registry.consoles(6000)[0].builds, ['mesh']);
    registry.observeNetwork([withBuild('B'), debuggerFor(DASH_PATH)], 11000);
    assert.equal(registry.consoles(11000)[0].titlesListed, false);
});
