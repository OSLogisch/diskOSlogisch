#!/usr/bin/env python3
"""Managed HTTP navigation, access-code continuity and fixed route isolation."""
import http.client
import os
import pathlib
import socket
import subprocess
import sys

root = pathlib.Path(sys.argv[2])
hotspot = sys.argv[3:] == ["--hotspot-until-exit"]
assert len(sys.argv)==3 or hotspot
draft = root / "music" / ".native"
draft.mkdir(parents=True, exist_ok=True)
(draft / "Native.m3u8").write_text("#EXTM3U\n#PLAYLIST:Example\none.mp3\n")
(draft / "NativeIndex.txt").write_text("Native.m3u8\n")
(draft / "NativeCatalog.txt").write_text("one.mp3\n")
with socket.socket() as sock:
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]

def start(view, code=None):
    env = dict(os.environ, DISKOS_MANAGE_VIEW=view)
    env.pop("DISKOS_MANAGE_CODE", None)
    if code:
        env["DISKOS_MANAGE_CODE"] = code
    p = subprocess.Popen([sys.argv[1], "127.0.0.1", str(port), str(draft),
                          "--managed-native"]+(["--hotspot-until-exit"] if hotspot else []), stdout=subprocess.PIPE, text=True, env=env)
    try:
        assert p.stdout.readline().startswith("URL ")
        token = p.stdout.readline().split()[1]
        return p, token
    except BaseException:
        p.kill()
        p.wait()
        raise

def req(path, method="GET", headers=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    try:
        c.request(method, path, headers=headers or {})
        r = c.getresponse()
        return r.status, r.read(), r.getheader("Set-Cookie")
    finally:
        c.close()

p, token = start("native/1/1")
try:
    assert req("/api/manage-view")[0] == 401
    auth = {"Authorization": "Bearer " + token}
    assert req("/api/session", "POST", auth)[0] == 204
    cookie = {"Cookie": "diskos_preview=" + token}
    guard = dict(cookie, **{"X-Server-Preview": "1"})
    first = req("/api/manage-view", headers=cookie)
    assert first[0] == 200 and first[1].startswith(b"native/1/1 ")
    assert req("/api/files", headers=cookie)[0] == 404
    assert req("/api/manage-switch?view=native/2/3", "POST")[0] == 401
    assert req("/api/manage-switch?view=native/2/3", "POST", cookie)[0] == 400
    for bad in ("native/0/1", "native/4294967296/1", "files/2/1", "native/1/1/x"):
        assert req("/api/manage-switch?view=" + bad, "POST", guard)[0] == 400
    assert not (root / "manage-switch").exists()
    assert req("/api/manage-switch?view=native/2/3", "POST", guard)[0] == 202
    assert p.wait(timeout=6) == 0
    marker = root / "manage-switch"
    assert marker.read_text() == "native/2/3"
    marker.unlink()
finally:
    if p.poll() is None:
        p.terminate()
        p.wait(timeout=6)

p, resumed = start("native/2/3", token)
try:
    assert resumed == token
    second = req("/api/manage-view", headers=cookie)
    assert second[0] == 200 and second[1].startswith(b"native/2/3 ")
    assert second[1].split()[1] != first[1].split()[1]
    assert req("/api/native-index", headers=cookie)[0] == 200
    assert req("/api/manage-switch?view=native/2/3", "POST", guard)[0] == 202
    assert p.wait(timeout=6) == 0
    assert (root / "manage-switch").read_text() == "native/2/3"
    (root / "manage-switch").unlink()
finally:
    if p.poll() is None:
        p.terminate()
        p.wait(timeout=6)
p, resumed = start("native/2/3", token)
try:
    assert resumed == token
    assert req("/api/manage-switch?view=files/1/1", "POST", guard)[0] == 202
    assert p.wait(timeout=6) == 0
    assert (root / "manage-switch").read_text() == "files/1/1"
    (root / "manage-switch").unlink()
finally:
    if p.poll() is None:
        p.terminate()
        p.wait(timeout=6)
print("PASS: managed navigation, auth, page validation, child restart, apply and cookie continuity ("+("hotspot" if hotspot else "station")+")")
