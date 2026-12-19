#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the exact server and hotspot payload inside the normal MIPS UI."""
import argparse
import hashlib
from pathlib import Path
import struct


def read_only_loads(data, label):
    if len(data) < 52 or data[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError(f"{label}: expected ELF32 little-endian")
    kind, machine, version, entry, phoff, _, _, ehsize, entsize, count, *_ = struct.unpack_from(
        "<HHIIIIIHHHHHH", data, 16)
    if (kind, machine, version, ehsize, entsize) != (2, 8, 1, 52, 32) or not count:
        raise ValueError(f"{label}: expected a static MIPS executable")
    if phoff < ehsize or phoff + entsize * count > len(data):
        raise ValueError(f"{label}: invalid program header bounds")
    entry_ok = False
    loads = []
    for index in range(count):
        tag, offset, address, _, size, memsize, flags, _ = struct.unpack_from(
            "<8I", data, phoff + entsize * index)
        if tag == 3:
            raise ValueError(f"{label}: dynamic interpreter is not permitted")
        if tag != 1:
            continue
        if size > memsize or offset > len(data) or size > len(data) - offset:
            raise ValueError(f"{label}: invalid load bounds")
        if flags & 1 and address <= entry < address + size:
            entry_ok = True
        if flags & 4 and not flags & 2:
            loads.append((offset, offset + size))
    if not entry_ok:
        raise ValueError(f"{label}: entry is not backed by executable bytes")
    return loads


def verify(ui, server, hotspot):
    loads = read_only_loads(ui, "mq_ui")
    read_only_loads(server, "server")
    if not hotspot.startswith(b"#!/bin/sh\n") or b"\x00" in hotspot:
        raise ValueError("hotspot: expected a nonempty shell script")
    payload = server + hotspot
    at = ui.find(payload)
    if at < 0 or ui.find(payload, at + 1) >= 0:
        raise ValueError("mq_ui: missing or duplicated exact server/hotspot bundle")
    if not any(start <= at and at + len(payload) <= end for start, end in loads):
        raise ValueError("mq_ui: server/hotspot bundle is not in a read-only load segment")
    return hashlib.sha256(payload).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ui", type=Path)
    parser.add_argument("server", type=Path)
    parser.add_argument("hotspot", type=Path)
    args = parser.parse_args()
    try:
        digest = verify(args.ui.read_bytes(), args.server.read_bytes(), args.hotspot.read_bytes())
    except (OSError, ValueError, struct.error) as e:
        parser.exit(1, f"server bundle verification refused: {e}\n")
    print(f"Verified embedded server + hotspot SHA-256: {digest}")


if __name__ == "__main__":
    main()
