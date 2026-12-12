#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Find bounded static evidence about slot consumers in an ELF32 LE mq_player.

This is a locator, not a decompiler: direct pointer and LUI+ADDIU/ORI
matches are candidates. Indirect references, GOT loads and external code
may be missed. Never infer lifetime or authorize writes from these results.
"""
import argparse
import collections
import hashlib
import pathlib
import re
import struct

SQL = re.compile(rb"(?:CUSTOM_PLAYLIST(?:_INDEX)?|LIST_SONG_[0-9%d]+)", re.I)
ASCII = re.compile(rb"[ -~]{8,1024}\x00")
LIMIT = 256


def inspect(data):
    if len(data) < 52 or data[:6] != b"\x7fELF\x01\x01":
        raise ValueError("expected ELF32 little-endian")
    hdr = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    if hdr[2] != 8 or hdr[9] < 32 or not 0 < hdr[10] <= 128:
        raise ValueError("not a bounded MIPS ELF")
    off, stride, count = hdr[5], hdr[9], hdr[10]
    if off + stride * count > len(data):
        raise ValueError("truncated program headers")
    loads = []
    for i in range(count):
        typ, start, va, _, size, _, flags, _ = struct.unpack_from("<IIIIIIII", data, off + i * stride)
        if typ == 1:
            if start + size > len(data):
                raise ValueError("truncated load segment")
            loads.append((start, va, size, flags))
    candidates = {}
    for start, va, size, flags in loads:
        # MIPS linkers often put .rodata in the same R-X PT_LOAD as text.
        # A relevant NUL-terminated SQL literal is a candidate in either.
        for m in ASCII.finditer(data, start, start + size):
            raw = m.group()[:-1]
            if not SQL.search(raw) or not re.search(rb"\b(?:SELECT|INSERT|DELETE|UPDATE|CREATE|DROP)\b", raw, re.I):
                continue
            address = va + m.start() - start
            candidates[address] = raw.decode("ascii")
            if len(candidates) > LIMIT:
                raise ValueError("too many SQL candidates")
    refs = collections.defaultdict(list)
    highs = {a >> 16 for a in candidates} | {((a + 0x8000) >> 16) & 0xffff for a in candidates}
    for start, va, size, flags in loads:
        if not flags & 1:
            continue
        words = struct.unpack_from("<" + "I" * (size // 4), data, start)
        for i, w in enumerate(words):
            if w >> 26 != 15 or (w & 0xffff) not in highs:
                continue
            reg = (w >> 16) & 31
            hi = (w & 0xffff) << 16
            # Small window, heuristic only. Stop on a second LUI to the
            # same register; no claim to resolve control flow or clobbers.
            for j in range(i + 1, min(i + 7, len(words))):
                n = words[j]
                op, rs, rt, imm = n >> 26, (n >> 21) & 31, (n >> 16) & 31, n & 0xffff
                if op == 15 and rt == reg:
                    break
                if rs == reg and op in (9, 13):
                    addr = (hi + (imm - 65536 if op == 9 and imm >= 32768 else imm)) & 0xffffffff
                    if addr in candidates and len(refs[addr]) < 16:
                        refs[addr].append(va + i * 4)
    return candidates, refs


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("elf", type=pathlib.Path)
    a = p.parse_args()
    if a.elf.stat().st_size > 32 * (1 << 20):
        raise ValueError("ELF too large")
    data = a.elf.read_bytes()
    candidates, refs = inspect(data)
    print("stock ELF SHA256:", hashlib.sha256(data).hexdigest())
    print("SQL candidates:", len(candidates))
    for addr, sql in sorted(candidates.items()):
        loc = ",".join(f"0x{x:08x}" for x in refs[addr]) or "none-direct"
        # Only a bounded, relevant snippet, not a stock binary/disassembly dump.
        print(f"SQL 0x{addr:08x} refs={loc} {sql[:240]}")
    print("Static candidates only; slot release NOT proven.")


if __name__ == "__main__":
    main()
