#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the standalone read-only slot diagnostic with SQLite fixtures."""
import pathlib
import sqlite3
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def run(path, *args):
    return subprocess.run(
        [binary, str(path), *(args or ("1", "100"))],
        text=True, capture_output=True, check=False, timeout=10,
    )


def check(path, expected, status=0):
    result = run(path)
    assert result.returncode == status, (result.returncode, result.stdout, result.stderr)
    assert expected in result.stdout, result.stdout
    return result


with tempfile.TemporaryDirectory() as folder:
    path = pathlib.Path(folder) / "song.db"
    db = sqlite3.connect(path)
    db.executescript("""
        CREATE TABLE LIST_SONG_0(ID INTEGER PRIMARY KEY, PATH TEXT, TRACK INTEGER, IS_CUE INTEGER, IS_ISO INTEGER);
        CREATE TABLE CUSTOM_PLAYLIST(ID INTEGER PRIMARY KEY, PLAYLIST_ID INTEGER, PATH TEXT, TRACK INTEGER, IS_CUE INTEGER, IS_ISO INTEGER);
    """)

    def reset(stock, slot):
        db.executescript("DELETE FROM LIST_SONG_0; DELETE FROM CUSTOM_PLAYLIST;")
        db.executemany("INSERT INTO LIST_SONG_0 VALUES(?,?,?,?,?)",
                       [(i, *x) for i, x in enumerate(stock, 1)])
        db.executemany("INSERT INTO CUSTOM_PLAYLIST VALUES(?,?,?,?,?,?)",
                       [(i, -1000, *x) for i, x in enumerate(slot, 1)])
        db.commit()

    a = ("/a.flac", 7, 0, 0)
    b = ("/cue.flac", 2, 1, 0)
    c = ("/cue.flac", 3, 1, 0)
    reset([a, a, b], [a, a, b])
    before = path.read_bytes()
    check(path, "stock=3 slot=3 equal=1")
    assert path.read_bytes() == before
    reset([a, b], [a, c])
    check(path, "stock=2 slot=2 equal=0")
    reset([a, b], [b, a])
    check(path, "stock=2 slot=2 equal=0")
    reset([a, a], [a])
    check(path, "stock=2 slot=1 equal=0")
    reset([], [])
    check(path, "stock=0 slot=0 equal=0")
    bad = ("bad\x00path", 0, 0, 0)
    reset([bad], [bad])
    check(path, "unavailable=invalid-row", 1)
    reset([a] * 4097, [a] * 4097)
    check(path, "unavailable=limit", 1)
    reset([a], [a])
    db.execute("BEGIN EXCLUSIVE")
    check(path, "unavailable=sqlite", 1)
    db.rollback()
    missing = pathlib.Path(folder) / "missing.db"
    check(missing, "unavailable=sqlite", 1)
    assert not missing.exists()
    assert run(path, "0", "100").returncode == 2
    db.close()

print("queue slot diagnostic: 10 fixture scenarios passed")
