#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-only structural fixtures; the real MIPS link is checked by make."""
from pathlib import Path
import hashlib
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from verify_server_bundle import verify


def elf(payload, flags=5, machine=8, ph_type=1):
    ident = b"\x7fELF\x01\x01\x01" + bytes(9)
    header = struct.pack("<16sHHIIIIIHHHHHH", ident, 2, machine, 1, 0x400054,
                         52, 0, 0x70001407, 52, 32, 1, 0, 0, 0)
    ph = struct.pack("<8I", ph_type, 0, 0x400000, 0x400000,
                     84 + len(payload), 84 + len(payload), flags, 4096)
    return header + ph + payload


server = elf(b"fixture code")
hotspot = b"#!/bin/sh\nexit 0\n"
payload = server + hotspot
assert verify(elf(payload), server, hotspot) == hashlib.sha256(payload).hexdigest()
for ui, helper, script in (
    (elf(payload[:-1]), server, hotspot),
    (elf(payload * 2), server, hotspot),
    (elf(payload, flags=7), server, hotspot),
    (elf(payload) + payload, server, hotspot),
    (elf(b"unrelated"), server, hotspot),
    (elf(payload), elf(b"fixture code", machine=62), hotspot),
    (elf(server + b""), server, b""),
    (elf(payload, ph_type=3), server, hotspot),
):
    try:
        verify(ui, helper, script)
    except ValueError:
        continue
    raise AssertionError("Invalid bundle accepted")
print("PASS: normal UI server bundle identity, static MIPS and load-segment checks")
