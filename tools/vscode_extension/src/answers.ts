// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The answers consoles give on UDP port 2161, and XODK Dash's SITE INFO: parsed into facts, with no VS Code in them so
// that the unit tests run them under plain Node (test/answers.test.js).
//   "XODK?"     -> "xodk_dash KEY=VALUE;KEY=VALUE;..."  (XODK Dash: its facts, as SITE INFO has them)
//   "OXOS-GDB?" -> "oxos_gdb name=N ip=A mac=M port=P transport=T attached=0|1 waiting=0|1 kernel=V [video=MODE
//                  video_aspect=16:9|4:3 widescreen_setting=on|off] title=PATH"
//                  (OXOS's debugger; title is last and may hold spaces)
//   "OXOS?"     -> "oxos_ftp MAC IP"  (OXOS's FTP server)

export const DISCOVERY_PORT = 2161;
export const DISCOVERY_QUESTIONS = ['XODK?', 'OXOS-GDB?', 'OXOS?'];
export const DEBUGGER_PORT = 2159;
export const FTP_PORT = 21;

// XODK Dash on a console.
export interface DashAnswer {
    kind: 'dash';
    ip: string;
    mac: string;
    facts: Record<string, string>;
}

// OXOS's debugger on a console.
export interface DebuggerAnswer {
    kind: 'debugger';
    name: string;
    ip: string;
    mac: string;
    port: number;
    transport: string;
    attached: boolean;
    waiting: boolean;
    kernel: string;
    title: string;
    // The running title's ID (8 hex digits) and name, when the debugger says them (title_id=, title_name=
    // percent-encoded; empty before the launch's title loads, absent from older debuggers).
    titleId?: string;
    titleName?: string;
    // The video mode (video=480i|576i|480p|720p|1080i|vga|off), its aspect (video_aspect=16:9|4:3: the output's
    // widescreen line) and the console's widescreen setting (widescreen_setting=on|off); absent from older debuggers.
    video?: string;
    videoAspect?: string;
    widescreenSetting?: string;
}

// OXOS's FTP server on a console.
export interface FtpAnswer {
    kind: 'ftp';
    ip: string;
    mac: string;
}

export type Answer = DashAnswer | DebuggerAnswer | FtpAnswer;

// KEY=VALUE pairs separated by ';' (XODK Dash's facts); a leading FTP reply code ("200 ") is skipped.
export function parseFacts(text: string): Record<string, string> {
    const facts: Record<string, string> = {};
    const body = /^\d{3}[ -]/.test(text) ? text.slice(4) : text;
    for (const item of body.trim().split(';')) {
        const equals = item.indexOf('=');
        if (equals > 0) {
            facts[item.slice(0, equals).trim()] = item.slice(equals + 1).trim();
        }
    }
    return facts;
}

// The debugger's KEY=VALUE words, separated by spaces, title last (the rest of the line).
function parseDebuggerWords(text: string): Record<string, string> {
    const words: Record<string, string> = {};
    const titleAt = text.indexOf(' title=');
    const head = titleAt >= 0 ? text.slice(0, titleAt) : text;
    for (const word of head.trim().split(/\s+/)) {
        const equals = word.indexOf('=');
        if (equals > 0) {
            words[word.slice(0, equals)] = word.slice(equals + 1);
        }
    }
    words.title = titleAt >= 0 ? text.slice(titleAt + ' title='.length).replace(/[\r\n]+$/, '') : '';
    return words;
}

// One datagram from port 2161, from sender (its address), or undefined when it is none of the three answers.
export function parseAnswer(text: string, sender: string): Answer | undefined {
    if (text.startsWith('xodk_dash ')) {
        const facts = parseFacts(text.slice('xodk_dash '.length));
        return { kind: 'dash', ip: facts.ip || sender, mac: normaliseMac(facts.mac || ''), facts };
    }
    if (text.startsWith('oxos_gdb ')) {
        const words = parseDebuggerWords(text.slice('oxos_gdb '.length));
        return {
            kind: 'debugger',
            name: words.name || '',
            ip: words.ip || sender,
            mac: normaliseMac(words.mac || ''),
            port: Number(words.port) || DEBUGGER_PORT,
            transport: words.transport || '',
            attached: words.attached === '1',
            waiting: words.waiting === '1',
            kernel: words.kernel || '',
            title: words.title,
            ...(words.title_id ? { titleId: words.title_id } : {}),
            ...(words.title_name ? { titleName: decodeTitleName(words.title_name) } : {}),
            ...(words.video ? { video: words.video } : {}),
            ...(words.video_aspect ? { videoAspect: words.video_aspect } : {}),
            ...(words.widescreen_setting ? { widescreenSetting: words.widescreen_setting } : {}),
        };
    }
    const words = text.trim().split(/\s+/);
    if (words.length === 3 && words[0] === 'oxos_ftp') {
        return { kind: 'ftp', ip: words[2], mac: normaliseMac(words[1]) };
    }
    return undefined;
}

// title_name's percent-encoding undone (a broken escape leaves the text as it came).
function decodeTitleName(text: string): string {
    try {
        return decodeURIComponent(text);
    } catch {
        return text;
    }
}

// A MAC address in lower case with ':' between its bytes ("" when it is not one).
export function normaliseMac(mac: string): string {
    const bytes = mac.toLowerCase().split(/[:-]/);
    if (bytes.length !== 6 || bytes.some((byte) => !/^[0-9a-f]{1,2}$/.test(byte))) {
        return '';
    }
    return bytes.map((byte) => byte.padStart(2, '0')).join(':');
}

// The console a MAC address belongs to: the debugger's is the console's with bit 0 of the last byte set, the title's
// (and so XODK Dash's) with it clear, so both map to the address with it clear.
export function consoleMac(mac: string): string {
    const normal = normaliseMac(mac);
    if (normal === '') {
        return '';
    }
    const last = parseInt(normal.slice(-2), 16) & ~1;
    return normal.slice(0, -2) + last.toString(16).padStart(2, '0');
}
