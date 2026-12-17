#!/usr/bin/env python3
import http.client
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import time
from urllib.parse import quote

with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp)/"music"
    root.mkdir()
    (root/"existing.flac").write_bytes(b"original")
    (root/"escape").symlink_to(tmp,target_is_directory=True)
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        port=s.getsockname()[1]
    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root),"--write-test"],stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ")
        code=p.stdout.readline().strip().split()[1]
        auth={"Authorization":"Bearer "+code}
        guard={**auth,"X-Server-Preview":"1"}
        def req(method,path,headers=None,body=None):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
            try:
                conn.request(method,path,body=body,headers=headers or {})
                r=conn.getresponse()
                return r.status,r.read()
            finally:
                conn.close()
        assert req("GET","/api/capabilities",auth)==(200,b"write-test\n")
        def download_headers(extra=None,method="GET"):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
            try:
                conn.request(method,"/api/download?path=existing.flac",headers={**auth,**(extra or {})})
                r=conn.getresponse()
                return r.status,r.read(),r.getheader("ETag")
            finally:
                conn.close()
        _,_,tag=download_headers()
        assert download_headers({"X-Server-Preview":"1"},method="HEAD")==(200,b"",tag)
        assert download_headers({"Range":"bytes=0-1","If-Range":tag})[:2]==(206,b"or")
        assert req("POST","/api/mkdir?path=etag-invalidation",guard)[0]==201
        assert download_headers({"Range":"bytes=0-1","If-Range":tag})[:2]==(200,b"original")
        assert download_headers()[2]!=tag
        folder=quote("Album ü",safe="")
        mk="/api/mkdir?path="+folder
        assert req("POST",mk,auth)[0]==403
        assert req("POST",mk,{"X-Server-Preview":"1"})[0]==401
        assert req("POST",mk,guard)[0]==201
        assert req("POST",mk,guard)[0]==409
        path="/api/upload?path="+folder+"/"+quote("01 # song.flac",safe="")
        data=bytes(range(256))*16385
        assert req("PUT",path,guard,data)[0]==201
        song=root/"Album ü"/"01 # song.flac"
        assert song.read_bytes()==data
        assert req("PUT",path,guard,b"new")[0]==409
        assert song.read_bytes()==data
        assert req("PUT","/api/upload?path=existing.flac",guard,b"new")[0]==409
        assert (root/"existing.flac").read_bytes()==b"original"
        assert req("PUT","/api/upload?path=empty.mp3",guard,b"")[0]==201
        assert (root/"empty.mp3").stat().st_size==0
        assert req("PUT","/api/upload?path=blocked",auth,b"abc")[0]==403
        # Deliberately split rejected request headers and body across TCP writes.
        for _ in range(8):
            with socket.create_connection(("127.0.0.1",port),timeout=5) as s:
                s.sendall(("PUT /api/upload?path=blocked HTTP/1.1\r\n"
                           f"Host: 127.0.0.1:{port}\r\nAuthorization: Bearer {code}\r\n"
                           "Content-Length: 3\r\n\r\n").encode())
                time.sleep(0.01)
                s.sendall(b"abc")
                chunks=[]
                while True:
                    b=s.recv(4096)
                    if not b:break
                    chunks.append(b)
                response=b"".join(chunks)
                assert b"403 Forbidden" in response and response.endswith(b"Write guard required\n")
        assert not (root/"blocked").exists()
        for invalid in ("../bad","%2e%2e/bad","%00",".hidden","/absolute"):
            assert req("PUT","/api/upload?path="+invalid,guard,b"x")[0]==400
        assert req("PUT","/api/upload?path=escape/outside",guard,b"x")[0]==404
        assert not (pathlib.Path(tmp)/"outside").exists()
        # Truncated body must not publish a destination or leave a temp file.
        for length,status in ((50000,503),((1<<32)+37,503),(1<<63,400)):
            with socket.create_connection(("127.0.0.1",port),timeout=5) as s:
                s.sendall(("PUT /api/upload?path=partial.flac HTTP/1.1\r\n"
                           f"Host: 127.0.0.1:{port}\r\nAuthorization: Bearer {code}\r\n"
                           f"X-Server-Preview: 1\r\nContent-Length: {length}\r\n\r\n").encode()+b"\x00partial")
                s.shutdown(socket.SHUT_WR)
                with s.makefile("rb") as response:
                    assert response.readline().startswith(f"HTTP/1.1 {status} ".encode())
                    response.read()
        assert req("GET","/api/files",auth)[0]==200
        assert not (root/"partial.flac").exists()
        assert not list(root.rglob(".diskos-upload-*"))
        resume="/api/upload-resume?path=resume.flac"
        resume_id="abc0"*8
        resume_headers={**guard,"X-Upload-ID":resume_id,"X-Upload-Size":"8"}
        def chunk(at,content,path=resume,headers=resume_headers):
            return req("PUT",path,{**headers,"X-Upload-Offset":str(at)},content)
        assert req("GET",resume,{k:v for k,v in resume_headers.items() if k!="Authorization"})[0]==401
        assert req("GET",resume,resume_headers)[0]==404
        assert chunk(0,b"first")== (200,b"5\n")
        def verify(at,content,path=resume,headers=resume_headers):
            return req("POST",path,{**headers,"X-Upload-Offset":str(at)},content)
        assert verify(0,b"first")== (200,b"5\n")
        assert verify(1,b"irs")== (200,b"4\n")
        assert verify(0,b"wrong")[0]==409
        assert verify(4,b"te")[0]==409
        assert verify(0,b"")[0]==400
        assert verify(0,b"first",headers={**resume_headers,"X-Upload-Size":"9"})[0]==409
        assert verify(0,b"first",headers={k:v for k,v in resume_headers.items() if k!="Authorization"})[0]==401
        assert req("GET",resume,resume_headers)==(200,b"5\n")
        assert not (root/"resume.flac").exists()
        assert not b".diskos-resume" in req("GET","/api/files",auth)[1]
        assert chunk(3,b"abc")[0]==409
        assert req("GET",resume.replace("resume.flac","other.flac"),resume_headers)[0]==409
        assert req("GET",resume,{**resume_headers,"X-Upload-Size":"7"})[0]==409
        with socket.create_connection(("127.0.0.1",port),timeout=5) as s:
            headers="".join(f"{name}: {value}\r\n" for name,value in resume_headers.items())
            s.sendall((f"PUT {resume} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n{headers}"
                       "X-Upload-Offset: 5\r\nContent-Length: 3\r\n\r\nX").encode())
            s.shutdown(socket.SHUT_WR)
            while s.recv(4096): pass
        assert req("GET",resume,resume_headers)==(200,b"5\n")
        assert not (root/"resume.flac").exists()
        assert chunk(5,b"end")[0]==201
        assert (root/"resume.flac").read_bytes()==b"firstend"
        assert not list(root.glob(".diskos-resume-*"))
        assert req("GET",resume,resume_headers)[0]==409
        assert verify(0,b"firstend")== (200,b"8\n")
        assert verify(0,b"firstbad")[0]==409
        assert verify(0,b"firstend",headers={**resume_headers,"X-Upload-Size":"9"})[0]==409
        assert (root/"resume.flac").read_bytes()==b"firstend"
        conn=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
        try:
            conn.request("POST",resume,body=b"first",headers={**resume_headers,"X-Upload-Offset":"0"})
            response=conn.getresponse()
            validator=response.getheader("ETag")
            assert response.status==200 and validator and response.getheader("X-Upload-Target")=="final"
            assert response.read()==b"5\n"
        finally:
            conn.close()
        pinned_headers={**resume_headers,"If-Match":validator}
        assert verify(5,b"end",headers=pinned_headers)==(200,b"8\n")
        # The second slice alone still matches this replacement.
        substitute=root/"substitute.flac"
        substitute.write_bytes(b"otherend")
        substitute.replace(root/"resume.flac")
        assert verify(5,b"end",headers=pinned_headers)[0]==412
        assert (root/"resume.flac").read_bytes()==b"otherend"
        (root/"resume.flac").write_bytes(b"firstend")
        empty_resume="/api/upload-resume?path=empty-resume.flac"
        empty_headers={**guard,"X-Upload-ID":"e0e0"*8,"X-Upload-Size":"0"}
        assert req("GET",empty_resume,empty_headers)[0]==404
        assert chunk(0,b"",empty_resume,empty_headers)[0]==201
        assert (root/"empty-resume.flac").read_bytes()==b""
        assert req("GET",empty_resume,empty_headers)[0]==409
        assert verify(0,b"",empty_resume,empty_headers)==(200,b"0\n")
        assert chunk(0,b"",empty_resume,empty_headers)[0]==409
        assert verify(0,b"",resume,empty_headers)[0]==409
        assert chunk(0,b"x",empty_resume,empty_headers)[0]==400
        assert verify(0,b"",resume,resume_headers)[0]==400
        assert not list(root.glob(".diskos-resume-*"))
        # A persisted empty checkpoint can be resumed after a restart.
        staged_empty=root/(".diskos-resume-"+empty_headers["X-Upload-ID"])
        staged_empty.mkdir()
        (staged_empty/"data").touch()
        (staged_empty/"checkpoint").write_bytes(b"0 0\nempty-pending.flac\n")
        pending_empty="/api/upload-resume?path=empty-pending.flac"
        assert req("GET",pending_empty,empty_headers)==(200,b"0\n")
        status,records=req("GET","/api/transfers?path=",guard)
        assert status==200 and b"empty-pending.flac\t0\t0\tpartial" in records
        assert chunk(0,b"",pending_empty,empty_headers)[0]==201
        assert (root/"empty-pending.flac").read_bytes()==b"" and not staged_empty.exists()
        wide={**resume_headers,"X-Upload-Size":str((1<<32)+1)}
        discard=resume.replace("resume.flac","discard.flac")
        assert chunk(0,b"a",discard,wide)==(200,b"1\n")
        staged=root/(".diskos-resume-"+resume_id)
        (staged/"checkpoint.new").mkdir()
        assert req("DELETE",discard,wide)[0]==503
        assert (staged/"data").read_bytes()==b"a" and (staged/"checkpoint").is_file()
        (staged/"checkpoint.new").rmdir()
        assert req("DELETE",discard,wide)[0]==204
        assert req("GET",discard,wide)[0]==404
        inventory="/api/transfers?path="
        assert req("GET",inventory,auth)[0]==403
        assert req("GET",inventory,{"X-Server-Preview":"1"})[0]==401
        assert req("GET",inventory,guard)==(200,b"")
        assert chunk(0,b"a",discard,wide)==(200,b"1\n")
        assert req("GET",inventory,guard)==(200,(resume_id+"\tdiscard.flac\t1\t"+str((1<<32)+1)+"\tpartial\n").encode())
        (staged/"foreign").write_bytes(b"untouched")
        assert b"\tblocked\n" in req("GET",inventory,guard)[1]
        discard_inventory=inventory+"&discard="+resume_id
        assert req("POST",discard_inventory,guard)[0]==409
        assert (staged/"foreign").read_bytes()==b"untouched"
        (staged/"foreign").unlink()
        assert req("POST",inventory+"&discard=../bad",guard)[0]==400
        assert req("POST",discard_inventory,guard,b"x")[0]==400
        assert req("POST",discard_inventory,guard)[0]==204
        assert not staged.exists()
        # Invalid checkpoints can be discarded by ID without knowing the source.
        staged.mkdir();(staged/"data").write_bytes(b"stale")
        (staged/"checkpoint").write_bytes(b"bad checkpoint")
        assert b"\tincomplete\n" in req("GET",inventory,guard)[1]
        assert req("POST",discard_inventory,guard)[0]==204
        assert (root/"resume.flac").read_bytes()==b"firstend"
        # A durable last checkpoint can be committed after the previous
        # response or final rename was interrupted, without sending bytes again.
        recover=resume.replace("resume.flac","recover.flac")
        assert chunk(0,b"first",recover)==(200,b"5\n")
        (staged/"data").write_bytes(b"firstend")
        (staged/"checkpoint").write_text("184467440737095516160 8\nrecover.flac\n")
        assert req("GET",recover,resume_headers)[0]==409
        (staged/"checkpoint").write_text("8 8\nrecover.flac\n")
        assert req("GET",recover,resume_headers)==(200,b"8\n")
        assert chunk(8,b"",recover)[0]==201
        assert (root/"recover.flac").read_bytes()==b"firstend" and not staged.exists()
        trash="/api/trash"
        nested=root/"Trash ü"/"disc 2"
        nested.mkdir(parents=True);(nested/"song.flac").write_bytes(b"safe")
        old=quote("Trash ü",safe="")
        assert req("POST",trash+"?path="+old,auth)[0]==403
        assert req("POST",trash+"?path="+old,guard)[0]==200
        assert not nested.exists()
        code_line=req("GET",trash,guard)[1].decode().strip()
        item,original=code_line.split("\t");assert original==old
        assert req("GET","/api/download?path=.diskos-trash/"+item+"/payload",auth)[0]==400
        (root/"Trash ü").mkdir()
        assert req("POST",trash+"?restore="+item,guard)[0]==409
        (root/"Trash ü").rmdir()
        assert req("POST",trash+"?restore="+item,guard)[0]==200
        assert (nested/"song.flac").read_bytes()==b"safe"
        assert req("GET",trash,guard)==(200,b"")
        # Stable paging, then invalidate a cursor after a successful restore.
        for i in range(17):
            name=f"trashed-{i}.flac"
            (root/name).write_bytes(b"x")
            assert req("POST",trash+"?path="+name,guard)[0]==200
        page=req("GET",trash,guard)[1].decode().splitlines()
        cursor=page[-1].split("\t")[1]
        assert page[-1].startswith(">\t") and len(page)==17
        status,body=req("GET",trash+"?after="+cursor,guard)
        assert status==200 and len(body.splitlines())==1
        assert req("GET",trash+"?after=bogus",guard)[0]==400
        for entry in page[:-1]:
            assert req("POST",trash+"?restore="+entry.split("\t")[0],guard)[0]==200
        assert req("GET",trash+"?after="+cursor,guard)[0]==409
        last=req("GET",trash,guard)[1].decode().strip().split("\t")[0]
        assert req("POST",trash+"?restore="+last,guard)[0]==200
        assert req("GET",trash,guard)==(200,b"")
        # Irreversible nested purge, admission checks, and crash recovery.
        (nested/"song.flac").write_bytes(b"purge")
        assert req("POST",trash+"?path="+old,guard)[0]==200
        item=req("GET",trash,guard)[1].decode().split("\t")[0]
        purge=trash+"?purge="+item
        assert req("POST",purge,auth)[0]==403
        assert req("POST",purge,{"X-Server-Preview":"1"})[0]==401
        assert req("POST",purge,guard,b"x")[0]==400
        assert req("POST",trash+"?purge=../bad",guard)[0]==400
        assert req("POST",purge,guard)[0]==200
        assert not (root/".diskos-trash"/item).exists()
        assert req("POST",trash+"?restore="+item,guard)[0]==404
        # An unsafe subtree must be rejected without deleting its contents.
        protected=root/"protected"
        protected.mkdir();(protected/"safe.flac").write_bytes(b"safe")
        (protected/"link").symlink_to(tmp,target_is_directory=True)
        assert req("POST",trash+"?path=protected",guard)[0]==200
        item=req("GET",trash,guard)[1].decode().split("\t")[0]
        slot=root/".diskos-trash"/item
        assert req("POST",trash+"?purge="+item,guard)[0]==409
        assert (slot/"payload"/"safe.flac").read_bytes()==b"safe"
        assert req("POST",trash+"?restore="+item,guard)[0]==200
        assert (protected/"link").is_symlink()
        # Simulated interruption after durable intent, with partial data left.
        (root/"retry.flac").write_bytes(b"remaining")
        assert req("POST",trash+"?path=retry.flac",guard)[0]==200
        item=req("GET",trash,guard)[1].decode().split("\t")[0]
        slot=root/".diskos-trash"/item
        (slot/"original").rename(slot/"purging")
        assert b"\tpurging\n" in req("GET",trash,guard)[1]
        assert req("POST",trash+"?restore="+item,guard)[0]==404
        assert req("POST",trash+"?purge="+item,guard)[0]==200
        assert req("GET",trash,guard)==(200,b"")
        # Ambiguous framing is rejected before touching the filesystem.
        with socket.create_connection(("127.0.0.1",port),timeout=5) as s:
            s.sendall(("PUT /api/upload?path=ambiguous.flac HTTP/1.1\r\n"
                       f"Host: 127.0.0.1:{port}\r\nAuthorization: Bearer {code}\r\n"
                       "X-Server-Preview: 1\r\nContent-Length: 0\r\nContent-Length: 1\r\n\r\n").encode())
            assert b"400" in s.recv(4096)
        assert not (root/"ambiguous.flac").exists()
        assert req("GET","/api/download?path="+folder+"/"+quote(song.name,safe=""),auth)[1]==data
        # Move and rename files/folders, copy exact bytes, refuse replacement.
        def op(action,source,dest=None,headers=guard):
            return req("POST","/api/"+action+"?path="+source+("&to="+dest if dest is not None else ""),headers)[0]
        assert op("move","empty.mp3","renamed.mp3",auth)==403
        assert op("move","empty.mp3","renamed.mp3")==200
        assert not (root/"empty.mp3").exists() and (root/"renamed.mp3").is_file()
        assert op("move","renamed.mp3","existing.flac")==409
        assert (root/"existing.flac").read_bytes()==b"original"
        assert op("copy",folder+"/"+quote(song.name,safe=""),"copy.flac")==201
        assert (root/"copy.flac").read_bytes()==data
        assert op("copy","copy.flac","existing.flac")==409
        (song.parent/"Disc 2").mkdir()
        (song.parent/"Disc 2"/"next.flac").write_bytes(b"nested")
        assert op("copy",folder,folder+"/self")==409
        assert op("copy",folder,"foldercopy")==201
        assert (root/"foldercopy"/"Disc 2"/"next.flac").read_bytes()==b"nested"
        assert (root/"foldercopy"/song.name).read_bytes()==data
        assert op("copy",folder,"foldercopy")==409
        # A recursively copied tree must not create children that the API
        # cannot address due to its 1024-byte path limit.
        prefix="/".join(["a"*240]*4)
        (root/prefix).mkdir(parents=True)
        (root/"long-source").mkdir()
        (root/"long-source"/("b"*80+".flac")).write_bytes(b"safe")
        assert op("copy","long-source",prefix+"/copy")==409
        assert not (root/prefix/"copy").exists()
        assert not list(root.rglob(".diskos-copy-*"))
        (song.parent/"unsafe").symlink_to(tmp,target_is_directory=True)
        assert op("copy",folder,"unsafe-copy")==409
        (song.parent/"unsafe").unlink()
        assert not (root/"unsafe-copy").exists() and not list(root.rglob(".diskos-copy-*"))
        assert op("move","copy.flac",folder+"/copy.flac")==200
        assert not (root/"copy.flac").exists()
        assert op("move",folder,"Moved")==200
        assert (root/"Moved"/"copy.flac").read_bytes()==data
        assert op("move","Moved","Moved/inside")==409
        assert op("move","Moved/copy.flac","escape/out")==404
        assert op("copy","escape/out","bad")==404
        assert op("delete","escape")==404
        assert op("delete","Moved")==409
        assert op("delete","Moved/copy.flac")==200
        assert op("delete","Moved/"+quote(song.name,safe=""))==200
        assert op("delete","Moved/Disc%202/next.flac")==200
        assert op("delete","Moved/Disc%202")==200
        assert op("delete","Moved")==200
        assert op("delete","renamed.mp3",headers=auth)==403
        assert op("delete","renamed.mp3")==200
        assert op("delete","renamed.mp3")==404
        assert op("delete","%2e%2e")==400
        assert not list(root.rglob(".diskos-upload-*"))
        assert (root/"existing.flac").read_bytes()==b"original"
        print("PASS: opt-in writes, folder creation, streaming binary upload, no replace, empty files, write guard, traversal, interrupted upload cleanup, framing, move/rename, copy, guarded deletion")
    finally:
        p.terminate()
        p.wait(timeout=6)
