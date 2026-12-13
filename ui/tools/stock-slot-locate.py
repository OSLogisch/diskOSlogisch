#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Find bounded static evidence about slot consumers in an ELF32 LE mq_player.

This is a locator, not a decompiler: LUI+ADDIU/ORI matches and symbol
ranges are candidates. Indirect references, GOT loads and external code
may be missed. Never infer lifetime or authorize writes from these results.
"""
import argparse
import collections
import hashlib
import pathlib
import re
import struct

SQL = re.compile(rb"(?:CUSTOM_PLAYLIST(?:_INDEX)?|LIST_SONG_[0-9%d]+)", re.I)
ASCII = re.compile(rb"[ -~\t\r\n]{8,2048}\x00")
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
            if not SQL.search(raw) or not re.search(rb"\b(?:SELECT|INSERT|DELETE|UPDATE|CREATE|DROP|FROM|JOIN|REFERENCES)\b", raw, re.I):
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


def function_symbols(data):
    """Defined, sized ELF function symbols only; no guesses for stripped text."""
    hdr = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    off, stride, count = hdr[6], hdr[11], hdr[12]
    if not off and not count:
        return []
    if stride < 40 or not 0 < count <= 512 or off + stride * count > len(data):
        raise ValueError("invalid section headers")
    sections = [struct.unpack_from("<IIIIIIIIII", data, off + i * stride)
                for i in range(count)]
    result = set()
    for sec in sections:
        _, typ, _, _, start, size, link, _, _, entry = sec
        if typ not in (2, 11):  # SYMTAB or DYNSYM
            continue
        if entry < 16 or size % entry or size // entry > 200000 or start + size > len(data) or link >= count:
            raise ValueError("invalid symbol table")
        strings = sections[link]
        if strings[1] != 3 or strings[4] + strings[5] > len(data):
            raise ValueError("invalid symbol strings")
        base, end = strings[4], strings[4] + strings[5]
        for at in range(start, start + size, entry):
            name, value, length, info, _, shndx = struct.unpack_from("<IIIBBH", data, at)
            if info & 15 != 2 or not length or not value or not 0 < shndx < count:
                continue
            if not sections[shndx][2] & 4 or value + length > 0x100000000:
                continue
            if name >= strings[5]:
                continue
            stop = data.find(b"\0", base + name, min(end, base + name + 512))
            if stop < 0:
                continue
            label = data[base + name:stop].decode("ascii", errors="replace")
            if label:
                result.add((value, value + length, label))
    return sorted(result)


def symbol_at(symbols, address):
    # Aliases/overlapping functions are possible. Prefer the smallest
    # explicitly sized containing range; do not attribute gaps to a symbol.
    matches = [s for s in symbols if s[0] <= address < s[1]]
    if not matches:
        return None
    start, _, label = min(matches, key=lambda s: (s[1] - s[0], s[2]))
    return f"{label[:160]}+0x{address-start:x}"


def copy_shape(sql):
    normalized = " ".join(sql.split())
    if not re.search(r"\bINSERT\s+INTO\s+LIST_SONG_", normalized, re.I):
        return None
    if re.search(r"\bFROM\s+CUSTOM_PLAYLIST\b", normalized, re.I):
        source = "custom-playlist"
    elif re.search(r"\bFROM\s+SONG\b", normalized, re.I):
        source = "song"
    elif "%" in normalized:
        source = "formatted/other"
    else:
        source = "other"
    return source, bool(re.search(r"\bORDER\s+BY\b", normalized, re.I))


def literal_at(data, addr):
    """Resolve a bounded NUL-terminated ASCII fragment through a file-backed load."""
    hdr = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    for i in range(hdr[10]):
        typ, start, va, _, size, _, _, _ = struct.unpack_from("<IIIIIIII", data, hdr[5] + i * hdr[9])
        if typ == 1 and va <= addr < va + size and start + size <= len(data):
            pos = start + addr - va
            end = data.find(b"\0", pos, min(start + size, pos + 1024))
            if end >= pos:
                raw = data[pos:end]
                if all(32 <= c <= 126 or c in (9, 10, 13) for c in raw):
                    return raw.decode("ascii")
    return None


def direct_call_sites(data, targets):
    """Direct JAL candidates in executable sections only; no indirect calls."""
    hdr = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    off, stride, count = hdr[6], hdr[11], hdr[12]
    if stride < 40 or not 0 < count <= 512 or off + stride * count > len(data):
        raise ValueError("missing or invalid executable section table")
    result = {target: [] for target in targets}
    for i in range(count):
        _, typ, flags, va, start, size, _, _, _, _ = struct.unpack_from("<IIIIIIIIII", data, off + i * stride)
        if typ != 1 or not flags & 4:
            continue
        if start + size > len(data) or va % 4:
            raise ValueError("invalid executable section")
        for at, (word,) in enumerate(struct.iter_unpack("<I", data[start:start + size - size % 4])):
            pc = va + at * 4
            if word >> 26 == 3:
                target = ((pc + 4) & 0xf0000000) | ((word & 0x03ffffff) << 2)
            else:
                continue
            if target in result:
                if len(result[target]) >= 128:
                    raise ValueError("too many direct call sites")
                result[target].append(pc)
    return result


def pinned_copy_evidence(data):
    # Derived from the pinned V2.57 disassembly, including ADDIU sign
    # extension. These are static locations, not portable function names.
    expected = "a5a6740435758bb3f3d008a4306c93a463c6634318957bbf32086bd7b00fabbc"
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError("copy evidence requires exact pinned V2.57 mq_player")
    for addr in (0x6ad010, 0x6ba644, 0x6ba77c, 0x6ba79c, 0x6ba8e4, 0x6ba90c):
        literal = literal_at(data, addr)
        print(f"COPY_LITERAL 0x{addr:08x} {literal if literal is not None else 'unresolved'}")
    for target, sites in direct_call_sites(data, (0x4391e8, 0x439410)).items():
        print(f"COPY_CALLERS 0x{target:08x} " + (",".join(f"0x{pc:08x}" for pc in sites) or "none-direct"))
    print("Direct calls only; other readers and lifetime remain unresolved.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("elf", type=pathlib.Path)
    p.add_argument("--copy-evidence", action="store_true")
    a = p.parse_args()
    if a.elf.stat().st_size > 32 * (1 << 20):
        raise ValueError("ELF too large")
    data = a.elf.read_bytes()
    candidates, refs = inspect(data)
    print("stock ELF SHA256:", hashlib.sha256(data).hexdigest())
    symbols = function_symbols(data)
    print("SQL candidates:", len(candidates))
    print("Defined sized function symbols:", len(symbols))
    for addr, sql in sorted(candidates.items()):
        loc = ",".join(f"0x{x:08x}" for x in refs[addr]) or "none-direct"
        # Only a bounded, relevant snippet, not a stock binary/disassembly dump.
        compact = " ".join(sql.split())
        print(f"SQL 0x{addr:08x} refs={loc} {compact[:240]}")
        shape = copy_shape(sql)
        if shape:
            # Only the SQL suffix is relevant to order; avoid binary dumps.
            print(f"  COPY source={shape[0]} explicit_order={int(shape[1])} suffix={compact[-180:]}")
        if "CUSTOM_PLAYLIST" in compact.upper() or shape:
            for address in refs[addr]:
                symbol = symbol_at(symbols, address)
                if symbol:
                    print(f"  REF 0x{address:08x} function={symbol}")
    if a.copy_evidence:
        pinned_copy_evidence(data)
    print("Static candidates only; slot release NOT proven.")


if __name__ == "__main__":
    main()
