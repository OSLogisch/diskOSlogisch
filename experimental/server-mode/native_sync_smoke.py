#!/usr/bin/env python3
import http.client,pathlib,socket,subprocess,sys,tempfile
with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp);a=b"#EXTM3U\n#PLAYLIST:Example\none.mp3\ntwo.flac\n";b=b"#EXTM3U\n#PLAYLIST:Example\ntwo.flac\n"
    (root/"Native.m3u8").write_bytes(a);(root/"NativeIndex.txt").write_text("Native.m3u8\nNative2.m3u8\n");(root/"NativeCatalog.txt").write_text("one.mp3\ntwo.flac\nthree.mp3\n");(root/"Native2.m3u8").write_bytes(a);(root/"private.txt").write_text("not exposed")
    with socket.socket() as s:s.bind(("127.0.0.1",0));port=s.getsockname()[1]
    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root),"--native-playlist-test"],stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ");token=p.stdout.readline().split()[1]
        auth={"Authorization":"Bearer "+token,"X-Server-Preview":"1"}
        def req(path,body=None,headers=auth):
            c=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
            try:
                c.request("GET" if body is None else "PUT",path,body=body,headers=headers)
                r=c.getresponse();return r.status,r.read()
            finally:c.close()
        assert req("/api/native-index")== (200,b"Native.m3u8\nNative2.m3u8\n")
        assert req("/api/native-index",headers={})[0]==401
        assert req("/api/native-catalog")[0]==200
        page=req("/")[1]
        assert b"TRACK_MAX=1024,CATALOG_MAX=4096" in page and b"files.length>24" in page
        assert req("/api/playlist?path=Native2.m3u8")== (200,a)
        assert req("/api/files")[0]==404
        assert req("/api/download?path=private.txt")[0]==404
        assert req("/api/upload?path=other",b"x")[0]==404
        assert req("/api/playlist?path=Native.m3u8")== (200,a)
        assert req("/api/playlist?path=Native.m3u8",str(len(a)).encode()+b"\n"+a+b)[0]==200
        assert (root/"Native.m3u8").read_bytes()==b
        large=b"#EXTM3U\n#PLAYLIST:Example\n"+b"".join((f"folder-{i:04}/"+"x"*150+"/"+"y"*150+".mp3\n").encode() for i in range(1024))
        assert len(large)>256*1024
        too_large=large+b"extra.mp3\n"
        assert req("/api/playlist?path=Native.m3u8",str(len(b)).encode()+b"\n"+b+large)[0]==200
        assert req("/api/playlist?path=Native.m3u8")== (200,large)
        assert req("/api/playlist?path=Native.m3u8",str(len(large)).encode()+b"\n"+large+too_large)[0]==400
        assert (root/"Native.m3u8").read_bytes()==large
        catalog=b"#TRUNCATED\n"+b"".join((f"{i:04}-"+"x"*140+".mp3\n").encode() for i in range(4096))
        (root/"NativeCatalog.txt").write_bytes(catalog)
        assert len(catalog)>524288 and req("/api/native-catalog")== (200,catalog)
        empty=b"#EXTM3U\n#PLAYLIST:Empty\n"
        (root/"Native24.m3u8").write_bytes(empty)
        assert req("/api/playlist?path=Native24.m3u8")== (200,empty)
        assert req("/api/playlist?path=Native25.m3u8")[0]==404
        assert req("/api/playlist?path=Native01.m3u8")[0]==404
        assert req("/api/playlist?path=Native%32.m3u8")[0]==404
        assert req("/api/playlist?path=Native.m3u8",str(len(large)).encode()+b"\n"+large+empty)[0]==200
        assert req("/api/playlist?path=Native.m3u8")== (200,empty)
        import base64
        png=base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGMoXzUTAANWAbt0PVBdAAAAAElFTkSuQmCC")
        artbody=lambda old,new: str(len(empty)).encode()+b"\n"+str(len(old)).encode()+b"\n"+empty+old+new
        assert req("/api/native-art-status?path=Native24.m3u8")== (200,b"locked\n")
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(b"",png))[0]==403
        (root/"Native24.m3u8.allow-art").touch()
        assert req("/api/native-art-status?path=Native24.m3u8")== (200,b"editable\n")
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(b"",png))[0]==200
        assert req("/api/playlist-art?path=Native24.m3u8")== (200,png)
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(b"",png))[0]==409
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(png,png))[0]==200
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(png,b"invalid"))[0]==400
        assert req("/api/playlist-art?path=Native24.m3u8")== (200,png)
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(png,b""))[0]==200
        assert req("/api/playlist-art?path=Native24.m3u8")[0]==404
        assert req("/api/playlist-art?path=Native25.m3u8")[0]==404
        fresh=b"#EXTM3U\n#NEW:New playlist\n"
        (root/"Native3.m3u8").write_bytes(fresh)
        assert req("/api/playlist?path=Native3.m3u8")[0]==422
        (root/"Native3.m3u8.allow-new").touch()
        assert req("/api/playlist?path=Native3.m3u8")== (200,fresh)
        assert req("/api/playlist?path=Native3.m3u8",str(len(fresh)).encode()+b"\n"+fresh+empty)[0]==200
        deleted=b"#EXTM3U\n#DELETE:Empty\n"
        assert req("/api/playlist?path=Native3.m3u8",str(len(empty)).encode()+b"\n"+empty+deleted)[0]==400
        (root/"Native24.m3u8.allow-delete").touch()
        assert req("/api/playlist?path=Native24.m3u8",str(len(empty)).encode()+b"\n"+empty+deleted)[0]==200
        assert req("/api/playlist?path=Native24.m3u8",str(len(deleted)).encode()+b"\n"+deleted+empty)[0]==200
        jpg=base64.b64decode("/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/2wBDAQkJCQwLDBgNDRgyIRwhMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjL/wAARCAACAAIDASIAAhEBAxEB/8QAFQABAQAAAAAAAAAAAAAAAAAAAAf/xAAUEAEAAAAAAAAAAAAAAAAAAAAA/8QAFQEBAQAAAAAAAAAAAAAAAAAABQb/xAAUEQEAAAAAAAAAAAAAAAAAAAAA/9oADAMBAAIRAxEAPwCfgHE6/9k=")
        (root/"Native24.m3u8.jpg").write_bytes(jpg)
        (root/"Native24.m3u8.jpeg-art").touch()
        assert req("/api/native-art-status?path=Native24.m3u8")== (200,b"editable-jpeg\n")
        assert req("/api/playlist-art?path=Native24.m3u8")== (200,jpg)
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(jpg,png))[0]==400
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(jpg,jpg))[0]==200
        assert req("/api/playlist-art?path=Native24.m3u8",artbody(jpg,b""))[0]==200
        assert not (root/"Native24.m3u8.jpg").exists()
        print("PASS: dedicated native RAM mode, authentication, route isolation and draft update without SD files")
    finally:p.terminate();p.wait(timeout=6)
    assert p.returncode==10
