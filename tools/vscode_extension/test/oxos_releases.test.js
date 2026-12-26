// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// Create New Xemu Instance: the OXOS releases to pick from (src/oxos_releases.ts).

const assert = require('node:assert/strict');
const test = require('node:test');
const { releaseArguments, releaseChoices } = require(process.env.XODK_EXTENSION_OUT + '/oxos_releases.js');

test('the newest release comes first, a pre-release or not', () => {
    const choices = releaseChoices([{ tag: 'v0.6.11-BETA', prerelease: true, published: '2026-12-19' },
        { tag: 'v0.6.10', prerelease: false, published: '2026-12-13' }]);
    assert.deepEqual(choices, [{ label: 'OXOS v0.6.11-BETA', description: 'pre-release, 2026-12-19, newest', tag: 'v0.6.11-BETA' },
        { label: 'OXOS v0.6.10', description: 'release, 2026-12-13', tag: 'v0.6.10' }]);
});

test('a release without a tag or a date', () => {
    assert.deepEqual(releaseChoices([{ tag: '', prerelease: false, published: '' }]), []);
    assert.deepEqual(releaseChoices([{ tag: 'v0.6.9', prerelease: false, published: '' }]),
        [{ label: 'OXOS v0.6.9', description: 'release, newest', tag: 'v0.6.9' }]);
});

test('the release picked becomes the tool\'s argument', () => {
    assert.deepEqual(releaseArguments('v0.6.10'), ['--oxos-release', 'v0.6.10']);
    assert.deepEqual(releaseArguments(undefined), []);
});
