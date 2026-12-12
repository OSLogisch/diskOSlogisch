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
print("stock SQL locator: 6 fixture scenarios passed (not lifetime proof)")
