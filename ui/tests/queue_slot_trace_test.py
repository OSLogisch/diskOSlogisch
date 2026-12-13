#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the standalone read-only slot diagnostic with SQLite fixtures."""
import pathlib
import re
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
        CREATE TABLE CUSTOM_PLAYLIST_INDEX(LIST_ID INTEGER PRIMARY KEY, LIST_NAME TEXT);
        INSERT INTO CUSTOM_PLAYLIST_INDEX VALUES(-1000,'diskos-book');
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
    original = check(path, "stock=3 slot=3 equal=1")
    assert "registry=owned first_id=-1000" in original.stdout
    assert "slot_id_order=1 shuffle=unavailable" in original.stdout
    def field(result, name):
        return re.search(r"\b" + name + r"=([0-9a-f]+)", result.stdout).group(1)
    # Same content, different row identities: detect a same-order rebuild.
    db.execute("UPDATE LIST_SONG_0 SET ID=ID+10")
    db.commit()
    rebuilt = check(path, "stock=3 slot=3 equal=1")
    assert field(original, "stock_hash") == field(rebuilt, "stock_hash")
    assert field(original, "stock_ids") != field(rebuilt, "stock_ids")
    assert field(original, "slot_ids") == field(rebuilt, "slot_ids")
    db.execute("UPDATE LIST_SONG_0 SET ID=ID-10")
    db.commit()
    before = path.read_bytes()
    check(path, "registry=owned first_id=-1000")
    assert path.read_bytes() == before
    # Shuffle evidence is independent of base order and current mode.
    db.executescript("CREATE TABLE LIST_SONG_3(ID INTEGER PRIMARY KEY, POS_ID INTEGER);"
                     "INSERT INTO LIST_SONG_3 VALUES(1,1),(2,3),(3,2);")
    shuffled = check(path, "shuffle=valid shuffle_count=3")
    db.executescript("UPDATE LIST_SONG_3 SET POS_ID=2 WHERE ID=2;"
                     "UPDATE LIST_SONG_3 SET POS_ID=3 WHERE ID=3;")
    sequential = check(path, "shuffle=valid shuffle_count=3")
    assert field(shuffled, "stock_hash") == field(sequential, "stock_hash")
    assert field(shuffled, "shuffle_hash") != field(sequential, "shuffle_hash")
    db.execute("UPDATE LIST_SONG_3 SET POS_ID=2 WHERE ID=3"); db.commit()
    check(path, "shuffle=invalid shuffle_count=3")
    db.execute("DELETE FROM LIST_SONG_3 WHERE ID=3"); db.commit()
    check(path, "shuffle=invalid shuffle_count=2")
    db.execute("DELETE FROM LIST_SONG_3"); db.commit()
    check(path, "shuffle=empty shuffle_count=0")
    # Ownership is independent of matching playback content.
    db.execute("UPDATE CUSTOM_PLAYLIST_INDEX SET LIST_NAME='private name'")
    db.commit()
    foreign = check(path, "registry=foreign first_id=-1000")
    assert "private name" not in foreign.stdout
    db.execute("UPDATE CUSTOM_PLAYLIST_INDEX SET LIST_NAME='diskos-book'")
    db.execute("INSERT INTO CUSTOM_PLAYLIST_INDEX VALUES(-1001,'other')")
    db.commit()
    check(path, "registry=preceded first_id=-1001")
    db.execute("DELETE FROM CUSTOM_PLAYLIST_INDEX")
    db.commit()
    check(path, "registry=orphaned first_id=0")
    reset([], [])
    check(path, "registry=empty first_id=0")
    db.execute("INSERT INTO CUSTOM_PLAYLIST_INDEX VALUES(1,'normal')")
    db.commit()
    check(path, "registry=absent first_id=1")
    db.execute("INSERT INTO CUSTOM_PLAYLIST_INDEX VALUES(-1000,'diskos-book')")
    db.commit()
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
    reset([a], [a])
    config = pathlib.Path(folder) / "sysconfig.db"
    settings = sqlite3.connect(config)
    settings.executescript("CREATE TABLE SYSCONFIG(ID INTEGER PRIMARY KEY, PLAY_MODE, FOLDER_JUMP);"
                           "INSERT INTO SYSCONFIG VALUES(1,1,0);")
    before_cfg = config.read_bytes()
    result = run(path, "1", "100", str(config))
    assert result.returncode == 0 and "saved_mode=1 folder_jump=0" in result.stdout
    assert config.read_bytes() == before_cfg
    settings.execute("UPDATE SYSCONFIG SET PLAY_MODE=9,FOLDER_JUMP=NULL"); settings.commit()
    assert "saved_mode=-1 folder_jump=-1" in run(path,"1","100",str(config)).stdout
    settings.execute("BEGIN EXCLUSIVE")
    assert "saved_mode=-1 folder_jump=-1" in run(path,"1","100",str(config)).stdout
    settings.rollback(); settings.close()
    missing_config = pathlib.Path(folder) / "missing-config.db"
    assert "saved_mode=-1 folder_jump=-1" in run(path,"1","100",str(missing_config)).stdout
    assert not missing_config.exists()
    # Modern schema: full sorted copy candidate may differ from the old
    # unordered projection. No metadata or paths enter the trace output.
    reset([a, b], [b, a])
    for name in ("NAME", "TITLE", "ALBUM", "ARTIST", "GENRE", "DISC", "OFFSET",
                 "DURATION", "ADD_TIME", "ALBUM_ARTIST", "IS_M3U", "M3U_PATH",
                 "NAME_CODE", "TITLE_CODE"):
        db.execute(f"ALTER TABLE CUSTOM_PLAYLIST ADD COLUMN {name}")
    db.execute("UPDATE CUSTOM_PLAYLIST SET TITLE='private title',NAME_CODE=x'00000001',TITLE_CODE=x'00000001' WHERE ID=1")
    db.execute("UPDATE CUSTOM_PLAYLIST SET TITLE='other title',NAME_CODE=x'00000000',TITLE_CODE=x'00000000' WHERE ID=2")
    db.commit()
    before = path.read_bytes()
    sorted_copy = check(path, "copy_order=binary-candidate copy_equal=1")
    assert "stock=2 slot=2 equal=0" in sorted_copy.stdout
    assert "private title" not in sorted_copy.stdout and "/a.flac" not in sorted_copy.stdout
    assert path.read_bytes() == before
    assert "copy_source_equal=-1" in sorted_copy.stdout
    db.execute("ALTER TABLE LIST_SONG_0 ADD COLUMN POS_ID INTEGER")
    db.execute("ALTER TABLE LIST_SONG_0 ADD COLUMN SONG_TYPE INTEGER")
    db.execute("UPDATE LIST_SONG_0 SET POS_ID=3-ID,SONG_TYPE=5")
    db.commit()
    before = path.read_bytes()
    check(path, "copy_equal=1 copy_source_equal=1")
    assert path.read_bytes() == before
    # Same paths and order, but an earlier copy's source ID or wrong type.
    db.execute("UPDATE LIST_SONG_0 SET POS_ID=POS_ID+100")
    db.commit()
    check(path, "copy_equal=1 copy_source_equal=0")
    db.execute("UPDATE LIST_SONG_0 SET POS_ID=3-ID,SONG_TYPE=1")
    db.commit()
    check(path, "copy_equal=1 copy_source_equal=0")
    db.execute("UPDATE LIST_SONG_0 SET SONG_TYPE=5")
    db.commit()
    check(path, "copy_equal=1 copy_source_equal=1")
    db.close()

print("queue slot diagnostic: content, row identity, registry, rollback and error scenarios passed")
