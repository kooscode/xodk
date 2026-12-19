#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Makes a memory unit image for xemu: a raw 8 MB unit (512-byte sectors) holding one FATX volume, laid out as
src/console/storage/format_volume.cpp formats one (https://xboxdevwiki.net/FATX): a 4 KiB superblock, a 16-bit cluster
table rounded up to 4 KiB, then 16 KiB clusters numbered from 1, the top folder in cluster 1.

    python3 -I make_unit_image.py OUT.img [--file LOCAL=\\FOLDER\\NAME ...] [--pattern \\FOLDER\\NAME:BYTES ...] [--scatter]

--file copies a file from this machine; --pattern makes one of the byte pattern tests/memory_units/main.cpp checks
(byte i = i * 7 + 3 + i / 4096, modulo 256). Folders on the way are made. --scatter places each file's clusters apart and
out of order, as a unit written and erased many times has them. With no file arguments it makes the test's unit:
\\readme.txt and a 1 MB \\OMOS\\BIOS\\test 1m.bin, scattered."""

import argparse
import struct
import sys

UNIT_BYTES = 8 * 1024 * 1024
SECTOR_BYTES = 512
UNIT_SECTOR_BYTES = 4096  # the sector FATX counts clusters in on a memory unit
CLUSTER_BYTES = 16384
SUPERBLOCK_BYTES = 4096
CLUSTER_COUNT = UNIT_BYTES // CLUSTER_BYTES + 1  # the table's entries, the reserved first one included
TABLE_BYTES = (CLUSTER_COUNT * 2 + 4095) // 4096 * 4096
DATA_START = SUPERBLOCK_BYTES + TABLE_BYTES
END_OF_CHAIN = 0xFFFF
ENTRY_BYTES = 64
ATTRIBUTE_DIRECTORY = 0x10
# 2026-12-13 12:00:00 as a FAT date and time, the year counted from 2000.
STAMP_DATE = ((2026 - 2000) << 9) | (12 << 5) | 13
STAMP_TIME = 12 << 11


def pattern(size):
    return bytes((index * 7 + 3 + (index >> 12)) & 0xFF for index in range(size))


class Unit:
    """The image being built: the cluster table, and each folder's entries (written at the end)."""

    def __init__(self, scatter):
        self.image = bytearray(UNIT_BYTES)
        self.table = [0] * CLUSTER_COUNT
        self.table[0] = 0xFFF8
        self.table[1] = END_OF_CHAIN
        self.folders = {"": (1, [])}  # folder path (lower case) -> (first cluster, entries)
        self.scatter = scatter
        self.next = 2

    def allocate(self, count):
        """count free clusters: in a row, or with --scatter spread out and out of order."""
        if not self.scatter or count == 1:
            clusters = list(range(self.next, self.next + count))
            self.next += count
        else:
            # Every third free cluster, from the far end of the run backwards, so the chain never runs on.
            run = list(range(self.next, self.next + count * 3))
            clusters = list(reversed(run[::3]))
            self.next += count * 3
        if self.next >= CLUSTER_COUNT:
            sys.exit("the files do not fit on the unit")
        for index, cluster in enumerate(clusters):
            self.table[cluster] = clusters[index + 1] if index + 1 < len(clusters) else END_OF_CHAIN
        return clusters

    def offset(self, cluster):
        return DATA_START + (cluster - 1) * CLUSTER_BYTES

    def folder(self, path):
        """The folder at path (parts separated by backslashes), made when missing; its first cluster."""
        key = path.lower()
        if key in self.folders:
            return self.folders[key][0]
        parent, _, name = path.rpartition("\\")
        parent_cluster = self.folder(parent)
        cluster = self.allocate(1)[0]
        self.folders[key] = (cluster, [])
        self.folders[parent.lower()][1].append((name, ATTRIBUTE_DIRECTORY, cluster, 0))
        return cluster

    def add_file(self, path, data):
        folder, _, name = path.strip("\\").rpartition("\\")
        self.folder(folder)
        clusters = self.allocate(max(1, -(-len(data) // CLUSTER_BYTES)))
        for index, cluster in enumerate(clusters):
            piece = data[index * CLUSTER_BYTES:(index + 1) * CLUSTER_BYTES]
            self.image[self.offset(cluster):self.offset(cluster) + len(piece)] = piece
        self.folders[folder.lower()][1].append((name, 0, clusters[0], len(data)))

    def finish(self):
        # As the console formats a memory unit, the superblock counts a cluster in 4 KiB sectors (4 for 16 KiB).
        superblock = struct.pack("<4sIIIH", b"FATX", 0x0DDC0FFE, CLUSTER_BYTES // UNIT_SECTOR_BYTES, 1, 0)
        self.image[0:SUPERBLOCK_BYTES] = superblock + b"\xff" * (SUPERBLOCK_BYTES - len(superblock))
        self.image[SUPERBLOCK_BYTES:SUPERBLOCK_BYTES + CLUSTER_COUNT * 2] = struct.pack(f"<{CLUSTER_COUNT}H", *self.table)
        for cluster, entries in self.folders.values():
            data = bytearray(b"\xff" * CLUSTER_BYTES)
            if len(entries) > CLUSTER_BYTES // ENTRY_BYTES:
                sys.exit("too many entries in one folder")
            for index, (name, attributes, first, size) in enumerate(entries):
                encoded = name.encode("ascii")
                if not 0 < len(encoded) <= 42:
                    sys.exit(f"a FATX name has 1 to 42 characters: {name}")
                data[index * ENTRY_BYTES:(index + 1) * ENTRY_BYTES] = struct.pack(
                    "<BB42sIIHHHHHH", len(encoded), attributes, encoded.ljust(42, b"\xff"), first, size, STAMP_TIME, STAMP_DATE,
                    STAMP_TIME, STAMP_DATE, STAMP_TIME, STAMP_DATE)
            self.image[self.offset(cluster):self.offset(cluster) + CLUSTER_BYTES] = data
        return bytes(self.image)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out")
    parser.add_argument("--file", action="append", default=[], help="LOCAL=\\FOLDER\\NAME")
    parser.add_argument("--pattern", action="append", default=[], help="\\FOLDER\\NAME:BYTES")
    parser.add_argument("--scatter", action="store_true")
    arguments = parser.parse_args()
    files, patterns, scatter = arguments.file, arguments.pattern, arguments.scatter
    test_unit = not files and not patterns
    if test_unit:
        patterns, scatter = ["\\OMOS\\BIOS\\test 1m.bin:1048576"], True
    unit = Unit(scatter)
    for spec in patterns:
        path, _, size = spec.rpartition(":")
        unit.add_file(path, pattern(int(size)))
    for spec in files:
        local, _, path = spec.partition("=")
        with open(local, "rb") as source:
            unit.add_file(path, source.read())
    if test_unit:
        unit.add_file("\\readme.txt", b"A memory unit for XODK's tests.\r\n")
    with open(arguments.out, "wb") as out:
        out.write(unit.finish())
    return 0


if __name__ == "__main__":
    sys.exit(main())
