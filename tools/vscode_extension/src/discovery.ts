// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Finding consoles: the broadcast scan on UDP 2161 and the xemu folders' status files.

import * as dgram from 'dgram';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import { Answer, DISCOVERY_PORT, DISCOVERY_QUESTIONS, parseAnswer } from './answers';
import { Console, XemuStatus, xemuConsole } from './consoles';

// Asks the three questions (the limited broadcast 255.255.255.255, which OXOS's debugger answers and a subnet broadcast
// does not reach, and each HOST:PORT in direct) and collects the answers for milliseconds, each with where it came from.
export function scanNetwork(milliseconds: number, direct: string[] = []): Promise<Array<{ answer: Answer; from: string }>> {
    return new Promise((resolve) => {
        const answers: Array<{ answer: Answer; from: string }> = [];
        const socket = dgram.createSocket('udp4');
        const finish = () => {
            socket.close();
            resolve(answers);
        };
        socket.on('error', finish);
        socket.on('message', (message, sender) => {
            const answer = parseAnswer(message.toString('latin1'), sender.address);
            if (answer) {
                answers.push({ answer, from: `${sender.address}:${sender.port}` });
            }
        });
        socket.bind(0, () => {
            socket.setBroadcast(true);
            for (const question of DISCOVERY_QUESTIONS) {
                socket.send(question, DISCOVERY_PORT, '255.255.255.255');
                for (const address of direct) {
                    const [host, port] = [address.replace(/:\d+$/, ''), Number(address.split(':').pop())];
                    socket.send(question, port || DISCOVERY_PORT, host === 'localhost' ? '127.0.0.1' : host);
                }
            }
            setTimeout(finish, milliseconds);
        });
    });
}

function processAlive(pid: number): boolean {
    try {
        process.kill(pid, 0);
        return true;
    } catch {
        return false;
    }
}

// An xemu folder as the xodk.xemuFolders setting names it, as a path: "~" is the home folder, the one the xodk tool
// takes for it (HOME, on Windows the user's profile folder).
export function resolveXemuFolder(folder: string): string {
    return folder.startsWith('~') ? path.join(os.homedir(), folder.slice(1)) : folder;
}

// An xemu folder: one `xodk xemu setup` made (running or not), or one whose run/status.json describes an xemu that runs
// (started by other tools, with their own BIOS); undefined otherwise.
export function readXemuFolder(folder: string): Console | undefined {
    const resolved = resolveXemuFolder(folder);
    let status: XemuStatus | undefined;
    try {
        status = JSON.parse(fs.readFileSync(path.join(resolved, 'run', 'status.json'), 'utf8')) as XemuStatus;
    } catch {
        status = undefined;
    }
    const alive = status !== undefined && typeof status.pid === 'number' && processAlive(status.pid);
    if (!alive && !fs.existsSync(path.join(resolved, 'bios.bin'))) {
        return undefined;
    }
    return xemuConsole(resolved, status, alive);
}
