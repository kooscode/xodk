// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Debugging a console over serial: a title that does not share the network card with the debugger (a retail title built
// before XDK 4721, a title with its own network card driver) silences the debugger on the network while it runs, so gdb
// goes through a serial port of this PC instead, by the bridge the extension runs for it (`xodk serial-bridge`). Files
// and the launcher still go over the network. No VS Code here, so the unit tests run it (test/transport.test.js).

import { DebuggerAnswer } from './answers';
import { ConsoleState, drivePath, titleNameFrom } from './registry';

// Whether a failed step's output says the network debugger went quiet (the title took the card): worth offering serial.
export function debuggerWentQuiet(output: string): boolean {
    return /did not answer within|does not answer|Connection refused|timed out/i.test(output);
}

// What the console's serial log says, read as the bridge passes it on (nothing is asked: a packet would stop the title):
// the kernel from its banner at each boot ("OXOS kernel (BUILD): ..."), the title from each start ("load PATH: 0x0").
export interface SerialFacts {
    kernel?: string;
    titlePath?: string;
}

export function takeSerialLine(facts: SerialFacts, line: string): SerialFacts {
    const banner = /^OXOS kernel \(([^)]*)\)/.exec(line);
    if (banner) {
        return { kernel: `OXOS (${banner[1]})` };
    }
    const started = /^load (.+): 0x0$/.exec(line);
    return started ? { ...facts, titlePath: started[1] } : facts;
}

// A console on a serial port of this PC: its debugger is the extension's helper once it listens (port). The view says
// "Serial (DEVICE)" then, "Not Connected" otherwise; what the network does not tell comes from the serial log.
export function withSerialPort(target: ConsoleState, device: string, port: number | undefined, facts: SerialFacts = {}): ConsoleState {
    const titleName = facts.titlePath !== undefined
        ? titleNameFrom({ title: facts.titlePath } as DebuggerAnswer, false) ?? facts.titlePath : undefined;
    const known = (line: string, prefix: string, value: string | undefined) =>
        line.startsWith(prefix) && line.endsWith('unknown') && value !== undefined ? `${prefix} ${value}` : line;
    const fromNetwork = target.details.some((line) => line.startsWith('Active:') && !line.endsWith('unknown'));
    return {
        ...target,
        label: !fromNetwork && titleName !== undefined ? `${target.name} (${titleName})` : target.label,
        running: fromNetwork ? target.running : titleName ?? target.running,
        debuggerAddress: port !== undefined ? `localhost:${port}` : undefined,
        debuggerAnswering: port !== undefined,
        details: target.details.map((line) => line.startsWith('Debugger:') ? (port !== undefined ? `Debugger: Serial (${device})` : 'Debugger: Not Connected')
            : known(known(known(line, 'Active:', titleName ?? (port !== undefined ? 'unknown until a title starts (the serial log names it)' : undefined)),
                'Location:', facts.titlePath !== undefined ? drivePath(facts.titlePath) : undefined), 'Kernel:', facts.kernel)),
    };
}

// The serial bridge's first line names its port; an error line says why it stopped.
export function bridgeLine(line: string): { port?: number; error?: string } {
    const listening = /^xodk: serial bridge for .* on 127\.0\.0\.1:(\d+)$/.exec(line);
    if (listening) {
        return { port: Number(listening[1]) };
    }
    return line.startsWith('xodk: error: ') ? { error: line.slice('xodk: error: '.length) } : {};
}
