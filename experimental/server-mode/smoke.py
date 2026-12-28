#!/usr/bin/env python3
import http.client
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
from urllib.parse import quote

with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp)/"music"
    root.mkdir()
    album=root/"album ü &"
    album.mkdir()
    track=album/"01 # Song.flac"
    content=bytes(range(256))*16385
    track.write_bytes(content)
    (root/"empty").touch()
    large_offset=(1<<32)+37
    with (root/"large.bin").open("wb") as sparse:
        sparse.seek(large_offset)
        sparse.write(b"end")
    (root/"song.flac").write_bytes(b"test")
    (root/"<script>.mp3").write_bytes(b"test")
    many=root/"many"
    many.mkdir()
    entries={f"track{n:04d}.flac" for n in range(4200)}
    for entry in sorted(entries):
        (many/entry).touch()
    for n in range(1100):
        (many/f".hidden{n}").touch()
    (root/".hidden").write_bytes(b"secret")
    (root/"escape").symlink_to("/etc/passwd")
    (root/"outside").symlink_to("/etc",target_is_directory=True)
    (album/"escape").symlink_to("/etc/passwd")
    os.link(root/"song.flac",root/"hardlink")
    os.mkfifo(root/"pipe")
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        port=s.getsockname()[1]
    bad_sd=subprocess.run([sys.argv[1],"127.0.0.1",str(port),str(root),"--sd-library-read"],check=False)
    assert bad_sd.returncode==2
    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root)],stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ")
        code=p.stdout.readline().strip().split()[1]
        assert len(code)==6 and set(code)<=set("0123456789ABCDEFGHJKMNPQRSTVWXYZ")
        def request(path, headers=None, method="GET"):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=8)
            try:
                conn.request(method,path,headers=headers or {})
                r=conn.getresponse()
                return r.status,r.read(),dict(r.getheaders())
            finally:
                conn.close()
        auth={"Authorization":"Bearer "+code}
        status,body,h=request("/")
        assert status==200 and b"diskOSlogisch Server Mode" in body and h["Cache-Control"]=="no-store"
        assert code.encode() not in body
        assert request("/api/files")[0]==401
        assert request("/api/capabilities",auth)[1]==b"read-only\n"
        assert request("/api/summaries?path=missing.mp3")[0]==401
        assert request("/api/summaries?path=missing.mp3&path=%2e%2e",auth)[0]==400
        assert request("/api/summaries?path="+"&path=".join(["missing.mp3"]*9),auth)[0]==400
        assert request("/api/summaries?path=missing.mp3&path=escape&path=pipe",auth)[:2]==(200,b"@404\n@415\n@415\n")
        assert request("/api/library-revision")[0]==401
        revision=request("/api/library-revision",auth)[1]
        assert len(revision.split(b"-")[0])==32 and revision.endswith(b"-0\n")
        assert request("/api/storage")[0]==401
        st,body,_=request("/api/storage",auth)
        used,total=map(int,body.split());assert st==200 and 0<=used<=total and total>0
        assert request("/api/mkdir?path=blocked",{**auth,"X-Server-Preview":"1"},"POST")[0]==403
        assert not (root/"blocked").exists()
        assert request("/api/files",{"Authorization":"Bearer "+"0"*32})[0]==401
        wrong=("1" if code[0]=="0" else "0")+code[1:]
        assert request("/api/session",{"Authorization":"Bearer "+wrong},"POST")[0]==401
        assert request("/api/files",{**auth,"Host":"attacker.example"})[0]==400
        assert request("/api/session",method="POST")[0]==401
        status,body,h=request("/api/session",auth,"POST")
        assert status==204 and "HttpOnly" in h["Set-Cookie"] and "SameSite=Strict" in h["Set-Cookie"]
        cookie={"Cookie":h["Set-Cookie"].split(";")[0]}
        status,body,_=request("/api/files",cookie)
        folder=quote(album.name,safe="")
        name=quote(track.name,safe="")
        assert status==200 and ("D\t"+folder).encode() in body
        assert b"%3Cscript%3E.mp3" in body
        for forbidden in (b"escape",b".hidden",b"outside",b"hardlink",b"song.flac",b"pipe"):
            assert forbidden not in body
        status,body,_=request("/api/files?path="+folder,cookie)
        assert status==200 and ("F\t"+name).encode() in body and b"escape" not in body
        route="/api/files?path=many"
        seen=set()
        cursors=set()
        next_page=route
        while next_page:
            status,body,_=request(next_page,cookie)
            assert status==200, (status,body)
            next_page=None
            rows=body.decode().splitlines()
            assert len(rows)<=65
            for kind,entry in (row.split("\t",1) for row in rows):
                if kind==">":
                    assert entry not in cursors
                    cursors.add(entry)
                    next_page=route+"&after="+entry
                else:
                    assert kind=="F" and entry not in seen
                    seen.add(entry)
        assert seen==entries and len(cursors)>60
        cursor=next(iter(cursors))
        assert request(route+"&after="+cursor)[0]==401
        assert request(route+"&after=invalid",cookie)[0]==400
        assert request("/api/files?path="+folder+"&after="+cursor,cookie)[0]==409
        (many/"new.flac").touch()
        assert request(route+"&after="+cursor,cookie)[0]==409
        target="/api/download?path="+folder+"/"+name
        assert request(target)[0]==401
        status,body,h=request(target,cookie)
        assert status==200 and body==content and int(h["Content-Length"])==len(content)
        assert "attachment" in h["Content-Disposition"] and name in h["Content-Disposition"]
        assert h["Accept-Ranges"]=="bytes"
        head_status,head_body,head_headers=request(target,{**cookie,"Range":"bytes=1-2"},method="HEAD")
        assert head_status==200 and head_body==b""
        for field in ("Content-Length","ETag","Accept-Ranges","Content-Disposition"):
            assert head_headers[field]==h[field]
        assert "Content-Range" not in head_headers
        assert request(target,method="HEAD")[0]==401
        assert request("/api/download?path=missing",cookie,method="HEAD")[0]==404
        assert request("/api/download?path=escape",cookie,method="HEAD")[0]==404
        assert request("/api/download?path=empty",cookie,method="HEAD")[2]["Content-Length"]=="0"
        assert request("/api/download?path=large.bin",cookie,method="HEAD")[2]["Content-Length"]==str(large_offset+3)
        # http.client suppresses HEAD bodies on its own; assert the wire has
        # only headers even for rejected requests.
        for raw_target,raw_headers,expected in ((target,cookie,200),(target,{},401),
                                                ("/api/download?path=missing",cookie,404)):
            wire=(f"HEAD {raw_target} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n"+
                  "".join(f"{k}: {v}\r\n" for k,v in raw_headers.items())+"\r\n")
            with socket.create_connection(("127.0.0.1",port),timeout=4) as peer:
                peer.sendall(wire.encode("ascii"))
                chunks=[]
                while chunk:=peer.recv(4096):
                    chunks.append(chunk)
            headers,payload=b"".join(chunks).split(b"\r\n\r\n",1)
            assert headers.startswith(f"HTTP/1.1 {expected} ".encode()) and not payload
        for value,first,last in (
            ("bytes=16383-16385",16383,16385),
            ("bytes=4194304-",4194304,len(content)-1),
            ("bytes=-13",len(content)-13,len(content)-1),
            ("bytes=1-999999999999999999999",1,len(content)-1),
            ("bytes=-999999999999999999999",0,len(content)-1),
        ):
            status,body,h=request(target,{**cookie,"Range":value})
            assert status==206 and body==content[first:last+1]
            assert h["Content-Range"]==f"bytes {first}-{last}/{len(content)}"
            assert int(h["Content-Length"])==len(body)
        for path,size,value in ((target,len(content),"bytes=999999999999999999999-"),(target,len(content),"bytes=-0"),("/api/download?path=empty",0,"bytes=0-")):
            status,body,h=request(path,{**cookie,"Range":value})
            assert status==416 and not body and h["Content-Range"]==f"bytes */{size}"
        for value in ("bytes=2-1","bytes=1-2,4-5","bytes=-","items=1-2"):
            status,body,h=request(target,{**cookie,"Range":value})
            assert status==200 and body==content and "Content-Range" not in h
        tag=request(target,cookie)[2]["ETag"]
        assert tag.startswith('"') and tag.endswith('"') and code not in tag
        assert request(target,{**cookie,"Range":"bytes=1-2","If-Range":tag})[:2]==(206,content[1:3])
        assert request(target,{**cookie,"Range":"bytes=1-2","If-Range":'"unknown"'})[:2]==(200,content)
        # A same-length external replacement changes the validator even
        # though external writes are outside the ownership contract.
        before=track.stat()
        track.write_bytes(b"x"+content[1:])
        os.utime(track,ns=(before.st_atime_ns,before.st_mtime_ns))
        status,body,new_headers=request(target,{**cookie,"Range":"bytes=1-2","If-Range":tag})
        assert status==200 and body==b"x"+content[1:] and new_headers["ETag"]!=tag
        track.write_bytes(content)
        assert request(target,{"Range":"bytes=1-2"})[0]==401
        status,body,h=request("/api/download?path=large.bin",{**cookie,"Range":f"bytes={large_offset}-"})
        assert status==206 and body==b"end"
        assert h["Content-Range"]==f"bytes {large_offset}-{large_offset+2}/{large_offset+3}"
        assert request("/api/download?path=escape",{**cookie,"Range":"bytes=1-2"})[0]==404

        # Two throttled multi-GiB sparse streams must coexist without
        # blocking the listener or allocating another file-sized buffer.
        streams=[];responses=[]
        try:
            for _ in range(2):
                c=http.client.HTTPConnection("127.0.0.1",port,timeout=8)
                streams.append(c);c.request("GET","/api/download?path=large.bin",headers=cookie)
                r=c.getresponse();responses.append(r);assert r.status==200 and r.read(32)==bytes(32)
            assert request(target,cookie,method="HEAD")[0]==200
            assert request(target,cookie)[0]==503
        finally:
            for r in responses:r.close()
            for c in streams:c.close()
        # The slots are recovered after disconnects.
        for _ in range(10):
            status,body,_h=request(target,{**cookie,"Range":"bytes=0-15"})
            if status==206:break
            import time;time.sleep(.1)
        assert status==206 and body==content[:16]

        for invalid in ("../etc/passwd","%2e%2e/etc/passwd","/etc/passwd","%2Fetc","album//file","%00","%ZZ",".hidden","a%5Cb"):
            assert request("/api/download?path="+invalid,cookie)[0]==400,invalid
        for absent in ("escape","outside/passwd","pipe","hardlink",folder,folder+"/escape"):
            assert request("/api/download?path="+absent,cookie)[0]==404,absent
        assert request("/api/files?path=outside",cookie)[0]==404
        assert request("/api/files",auth,"DELETE")[0]==405
        assert request("/api/logout",cookie,"POST")[0]==405
        status,_,h=request("/api/logout",{**cookie,"X-Server-Preview":"1"},"POST")
        assert status==204 and "Max-Age=0" in h["Set-Cookie"]
        assert request("/api/files")[0]==401
        assert track.read_bytes()==content and (root/"song.flac").read_bytes()==b"test"
        print("PASS: browser shell, session, nested browsing, encoded names, exact streaming download, path guards, symlink/hardlink/FIFO exclusion, mutation refusal")
    finally:
        p.terminate()
        p.wait(timeout=6)

    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root),"--write-test","--hotspot-until-exit"],
                       stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ")
        code=p.stdout.readline().strip().split()[1]
        status,_,headers=request("/api/session",{"Authorization":"Bearer "+code},"POST")
        assert status==204 and "Max-Age=" not in headers["Set-Cookie"]
        cookie={"Cookie":headers["Set-Cookie"].split(";")[0]}
        assert request("/api/files",cookie)[0]==200
        wrong=("1" if code[0]=="0" else "0")+code[1:]
        for i in range(5):
            h={"Authorization":"Bearer "+wrong} if i%2==0 else {"Cookie":"diskos_preview="+wrong}
            assert request("/api/files",h)[0]==401
            if i<4: assert request("/api/files",cookie)[0]==200
        assert request("/api/files",cookie)[0]==429
        assert request("/api/session",{"Authorization":"Bearer "+code},"POST")[0]==429
        assert request("/api/files",{"Authorization":"Bearer "+wrong})[0]==429
        assert request("/api/files",{"Cookie":"diskos_preview="+wrong})[0]==429
        assert request("/")[0]==200 and request("/api/files")[0]==401
        print("PASS: six-character access code and shared bearer/cookie guess limit")
    finally:
        p.terminate()
        assert p.wait(timeout=6)==0
