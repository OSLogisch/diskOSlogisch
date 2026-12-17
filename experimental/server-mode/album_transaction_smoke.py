#!/usr/bin/env python3
"""Exercise album commits and recovery at the journal's durable boundaries."""
import http.client
import socket
import subprocess
import sys
import tempfile
from pathlib import Path

FLAC = b"fLaC\x80\0\0\x22" + bytes(34) + b"audio"
DRAFT = ".diskos-tag-1-1"
PENDING = ".diskos-album-pending"
COMMITTED = ".diskos-album-committed"


def start(root):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    process = subprocess.Popen(
        [sys.argv[1], "127.0.0.1", str(port), str(root), "--write-test"],
        stdout=subprocess.PIPE, text=True,
    )
    assert process.stdout.readline().startswith("URL ")
    return process, port, process.stdout.readline().split()[1]


def stop(process, status):
    process.terminate()
    assert process.wait(timeout=10) == status


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    first = root / "first track.flac"
    second = root / "second.flac"
    first.write_bytes(FLAC)
    second.write_bytes(b"malformed")
    proc, port, code = start(root)

    def request(payload, guard=True, target="album-tags"):
        headers = {"Authorization": f"Bearer {code}"}
        if guard:
            headers["X-Server-Preview"] = "1"
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        try:
            conn.request("PUT", f"/api/{target}", payload, headers)
            response = conn.getresponse()
            response.read()
            return response.status
        finally:
            conn.close()

    paths = b"first%20track.flac\nsecond.flac\n\n"
    patch = b"ALBUM\tJoint"
    assert request(paths + patch, guard=False) == 403
    assert request(paths + b"TITLE\tForbidden") == 400
    assert request(b"second.flac\nsecond.flac\n\n" + patch) == 400
    assert request(paths + patch) == 422
    assert first.read_bytes() == FLAC and second.read_bytes() == b"malformed"
    assert not list(root.glob(".diskos-*"))
    second.write_bytes(FLAC)
    assert request(paths + patch) == 200
    assert b"ALBUM=Joint" in first.read_bytes() == second.read_bytes()
    assert request(paths, target="album-cover") == 200
    assert not list(root.glob(".diskos-*"))
    stop(proc, 10)

    for journal, exchanged, expected, status in [
        (PENDING, False, b"original", 0),
        (PENDING, True, b"original", 0),
        (COMMITTED, True, b"replacement", 10),
    ]:
        temp = root / DRAFT
        first.write_bytes(b"original")
        temp.write_bytes(b"replacement")
        (root / journal).write_text(
            f"{first.stat().st_ino} {temp.stat().st_ino} {DRAFT} first%20track.flac\n"
        )
        if exchanged:
            first.rename(root / "swap")
            temp.rename(first)
            (root / "swap").rename(temp)
        proc, _, _ = start(root)
        assert first.read_bytes() == expected
        assert not list(root.glob(".diskos-*"))
        stop(proc, status)

    for journal, live, staged, old, expected, status in [
        (PENDING, b"original", b"replacement", None, b"original", 0),
        (PENDING, None, b"replacement", b"original", b"original", 0),
        (PENDING, b"replacement", None, b"original", b"original", 0),
        (COMMITTED, b"replacement", None, b"original", b"replacement", 10),
    ]:
        first.unlink(missing_ok=True)
        for path, data in [(first, live), (root / DRAFT, staged), (root / ".diskos-album-old-1-1", old)]:
            if data is not None:
                path.write_bytes(data)
        (root / journal).write_text(f"V2 {DRAFT} first%20track.flac\n")
        proc, _, _ = start(root)
        assert first.read_bytes() == expected
        assert not list(root.glob(".diskos-*"))
        stop(proc, status)

print("album transaction smoke passed")
