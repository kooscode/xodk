// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// The manifest against the extension's code (package.json, src/extension.ts): the commands it contributes are the ones
// registered, and the actions that take a console or an xemu instance away show only where they apply.

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const out = process.env.XODK_EXTENSION_OUT;
const manifest = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'package.json'), 'utf8'));
const menus = manifest.contributes.menus;

// Whether a view/item/context entry shows on a tree item with this contextValue (its `viewItem == VALUE` or
// `viewItem =~ /REGEX/` clause).
function showsOn(entry, viewItem) {
    const equal = /viewItem == (\S+)/.exec(entry.when);
    const pattern = /viewItem =~ \/(.+)\/$/.exec(entry.when);
    return equal ? equal[1] === viewItem : pattern !== null && new RegExp(pattern[1]).test(viewItem);
}

function shownOn(command, viewItem) {
    return menus['view/item/context'].some((entry) => entry.command === command && showsOn(entry, viewItem));
}

test('the commands the manifest contributes are the ones the extension registers', () => {
    const source = fs.readFileSync(path.join(out, 'extension.js'), 'utf8');
    const registered = [...source.matchAll(/register\('([^']+)'/g)].map((match) => match[1]).sort();
    assert.deepEqual(manifest.contributes.commands.map((entry) => entry.command).sort(), registered);
});

test('Delete Xemu Instance shows on a stopped xemu only', () => {
    assert.equal(shownOn('xodk.deleteXemu', 'xodkConsole.xemuStopped'), true);
    for (const viewItem of ['xodkConsole.xemuRunning', 'xodkConsole', 'xodkConsole.manual', 'xodkConsole.manual.port', 'xodkBuild']) {
        assert.equal(shownOn('xodk.deleteXemu', viewItem), false, viewItem);
    }
});

test('Remove the console shows on a console added by hand only', () => {
    for (const viewItem of ['xodkConsole.manual', 'xodkConsole.manual.port', 'xodkConsole.manual.serial.debuggerOff']) {
        assert.equal(shownOn('xodk.removeConsole', viewItem), true, viewItem);
    }
    for (const viewItem of ['xodkConsole', 'xodkConsole.serial', 'xodkConsole.xemuStopped', 'xodkConsole.xemuRunning']) {
        assert.equal(shownOn('xodk.removeConsole', viewItem), false, viewItem);
    }
});

test('the actions that need a tree item stay out of the Command Palette', () => {
    for (const command of ['xodk.deleteXemu', 'xodk.removeConsole', 'xodk.stopXemu']) {
        assert.equal(menus.commandPalette.find((entry) => entry.command === command)?.when, 'false', command);
    }
});

test('the settings that name the programs the extension runs are declared', () => {
    const source = fs.readFileSync(path.join(out, 'extension.js'), 'utf8');
    for (const setting of ['pythonPath', 'makePath', 'gdbPath', 'xemuPath']) {
        assert.equal(manifest.contributes.configuration.properties[`xodk.${setting}`]?.type, 'string', setting);
        assert.ok(source.includes(`'${setting}'`), `${setting} is read`);
    }
});
