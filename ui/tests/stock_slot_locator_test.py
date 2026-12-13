#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import pathlib
import struct

path = pathlib.Path(__file__).resolve().parents[1] / "tools" / "stock-slot-locate.py"
spec = importlib.util.spec_from_file_location("locator", path)
locator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(locator)


def elf(flags=5, signed=True):
    data = bytearray(0x300)
    ident = b"\x7fELF\x01\x01\x01" + bytes(9)
    struct.pack_into("<16sHHIIIIIHHHHHH", data, 0, ident, 2, 8, 1, 0x400000,
                     52, 0, 0, 52, 32, 1, 0, 0, 0)
    va = 0x408000 if signed else 0x400000
    struct.pack_into("<IIIIIIII", data, 52, 1, 0x100, va, va, 0x200, 0x200, flags, 0x100)
    addr = va + 0x80
    high = ((addr + 0x8000) >> 16) if signed else addr >> 16
    lui = (15 << 26) | (4 << 16) | high
    low = ((9 if signed else 13) << 26) | (4 << 21) | (4 << 16) | (addr & 0xffff)
    struct.pack_into("<II", data, 0x100, lui, low)
    sql = b"SELECT PATH FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?\0"
    data[0x180:0x180 + len(sql)] = sql
    return bytes(data), addr, va


for signed in (True, False):
    data, addr, va = elf(signed=signed)
    sql, refs = locator.inspect(data)
    assert addr in sql and refs[addr] == [va], (sql, refs)
data, addr, va = elf(flags=4)
sql, refs = locator.inspect(data)
assert addr in sql and not refs[addr]
for bad in (b"not elf", elf()[0][:60], elf()[0][:300]):
    try:
        locator.inspect(bad)
    except ValueError:
        pass
    else:
        raise AssertionError("truncated/invalid ELF accepted")
data, addr, va = elf()
multiline = bytearray(data)
raw = b"INSERT INTO LIST_SONG_%d (PATH)\nSELECT PATH FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=? ORDER BY ID\0"
multiline[0x180:0x180+len(raw)] = raw
sql, refs = locator.inspect(bytes(multiline))
assert refs[addr] == [va]
assert locator.copy_shape(sql[addr]) == ("custom-playlist", True)
assert locator.copy_shape("INSERT INTO LIST_SONG_0 SELECT PATH FROM CUSTOM_PLAYLIST") == ("custom-playlist", False)
assert locator.copy_shape("INSERT INTO LIST_SONG_%d %s %s") == ("formatted/other", False)
assert locator.copy_shape("SELECT PATH FROM CUSTOM_PLAYLIST") is None
assert locator.function_symbols(data) == []
# Synthetic, bounded ELF section/symbol table with one sized function.
sym = bytearray(data) + bytearray(0x300)
struct.pack_into("<I", sym, 32, 0x300)  # e_shoff
struct.pack_into("<HH", sym, 46, 40, 4)
struct.pack_into("<IIIIIIIIII", sym, 0x300+40, 0, 1, 6, va, 0x100, 0x80, 0, 0, 4, 0)
struct.pack_into("<IIIIIIIIII", sym, 0x300+80, 0, 3, 0, 0, 0x410, 16, 0, 0, 1, 0)
struct.pack_into("<IIIIIIIIII", sym, 0x300+120, 0, 2, 0, 0, 0x430, 32, 2, 0, 4, 16)
sym[0x410:0x410+16] = b"\0copy_function\0\0"
struct.pack_into("<IIIBBH", sym, 0x440, 1, va, 16, 0x12, 0, 1)
symbols = locator.function_symbols(bytes(sym))
assert locator.symbol_at(symbols, va+4) == "copy_function+0x4", symbols
assert locator.symbol_at(symbols, va+16) is None
try:
    locator.function_symbols(bytes(sym[:0x420]))
except ValueError:
    pass
else:
    raise AssertionError("truncated symbol table accepted")
assert locator.literal_at(data, addr).startswith("SELECT PATH")
assert locator.literal_at(data, 0x100) is None
# A JAL in .text is a candidate; an identical word in non-executable
# bytes outside the section is not. Check the MIPS high PC nibble rule.
target=0x401234
word=(3<<26)|((target>>2)&0x03ffffff)
struct.pack_into("<I",sym,0x104,word)
struct.pack_into("<I",sym,0x180,word)
assert locator.direct_call_sites(bytes(sym),[target,0x400000])=={target:[va+4],0x400000:[]}
try:
    locator.pinned_copy_evidence(data)
except ValueError:
    pass
else:
    raise AssertionError("unpinned stock binary accepted")
print("stock SQL locator: reference, multiline, copy-shape, symbol and direct-call fixtures passed (not lifetime proof)")
