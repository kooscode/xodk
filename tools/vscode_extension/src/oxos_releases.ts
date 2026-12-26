// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors
// The OXOS releases a new xemu instance can be made from (`xodk xemu releases --json`), as a list to pick from.

export interface OxosRelease {
    tag: string;
    prerelease: boolean;
    published: string;
}

export interface OxosReleaseChoice {
    label: string;
    description: string;
    tag: string;
}

// The tool lists the releases newest first, so the first choice is the newest, a pre-release or not: the one a quick
// pick has selected when it opens.
export function releaseChoices(releases: OxosRelease[]): OxosReleaseChoice[] {
    return releases.filter((release) => release.tag).map((release, index) => {
        const notes = [release.prerelease ? 'pre-release' : 'release', release.published, index === 0 ? 'newest' : ''];
        return { label: `OXOS ${release.tag}`, description: notes.filter((note) => note).join(', '), tag: release.tag };
    });
}

// `xodk xemu setup`'s arguments for the release picked; none leaves the choice to the tool (its newest).
export function releaseArguments(tag: string | undefined): string[] {
    return tag ? ['--oxos-release', tag] : [];
}
