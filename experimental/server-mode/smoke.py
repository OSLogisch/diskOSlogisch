#!/usr/bin/env python3
import http.client
import pathlib
import socket
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp)/"music"
    root.mkdir()
    (root/"album").mkdir()
    (root/"song.flac").write_bytes(b"test")
    (root/"<script>.mp3").write_bytes(b"test")
    (root/".hidden").write_bytes(b"secret")
    (root/"escape").symlink_to("/etc/passwd")
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        port=s.getsockname()[1]
    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root)],stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ")
        code=p.stdout.readline().strip().split()[1]
        assert len(code)==32
        def request(path, headers=None, method="GET"):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=6)
            try:
                conn.request(method,path,headers=headers or {})
                r=conn.getresponse()
                return r.status,r.read(),r.getheader("Cache-Control")
            finally:
                conn.close()
        auth={"Authorization":"Bearer "+code}
        status,body,cache=request("/")
        assert status==200 and b"Server Preview" in body and cache=="no-store"
        assert code.encode() not in body
        assert request("/api/files")[0]==401
        assert request("/api/files",{"Authorization":"Bearer "+"0"*32})[0]==401
        assert request("/api/files",{**auth,"Host":"attacker.example"})[0]==400
        status,body,_=request("/api/files",auth)
        assert status==200 and b"album" in body and b"song.flac" in body
        assert b"<script>.mp3" in body and b"escape" not in body and b".hidden" not in body
        assert request("/api/files",auth,"DELETE")[0]==405
        assert request("/api/../etc/passwd",auth)[0]==404
        assert request("/api/files",auth)[0]==200
        assert (root/"song.flac").read_bytes()==b"test"
        print("PASS: browser shell, authentication, host guard, read-only listing, symlink exclusion, repeat request, mutation refusal")
    finally:
        p.terminate()
        p.wait(timeout=6)
