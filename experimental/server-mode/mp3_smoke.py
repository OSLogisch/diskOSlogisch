#!/usr/bin/env python3
import http.client, pathlib, socket, subprocess, sys, tempfile, struct, zlib
from urllib.parse import quote

def sync(n):return bytes((n>>s)&127 for s in (21,14,7,0))
def frame(id,body,ver=4):return id+(sync(len(body)) if ver==4 else len(body).to_bytes(4,"big"))+b"\0\0"+body
def tag(frames,ver=4):return b"ID3"+bytes([ver,0,0])+sync(len(frames))+frames
def split(raw):
    n=0
    for b in raw[6:10]:n=(n<<7)|b
    return raw[10:10+n],raw[10+n:]
with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp)
    audio=b"\xff\xfb\x90\x64"+bytes(range(256))*100
    apic=frame(b"APIC",b"\0image/jpeg\0\x03\0opaque image")
    unknown=frame(b"TXXX",b"\x03Other\0Keep")
    back=frame(b"APIC",b"\0image/jpeg\0\x04\0back image")
    (root/"four.mp3").write_bytes(tag(frame(b"TIT2",b"\x03Old")+apic+back+unknown)+audio)
    def chunk(kind,data):return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data))
    png=b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",1,1,8,2,0,0,0))+chunk(b"IDAT",zlib.compress(b"\0\xff\0\0"))+chunk(b"IEND",b"")
    old3=frame(b"TIT2",b"\x01\xff\xfe"+ "Alt ü".encode("utf-16le"),3)
    (root/"three.mp3").write_bytes(tag(old3,3)+audio)
    (root/"bare.mp3").write_bytes(audio)
    (root/"legacy.mp3").write_bytes(tag(b"")+audio+b"TAG"+bytes(125))
    (root/"bad.mp3").write_bytes(b"not music")
    (root/"flag.mp3").write_bytes(b"ID3\x04\x00\x80"+sync(0)+audio)
    real=root/"real.mp3"
    subprocess.run(["ffmpeg","-v","error","-f","lavfi","-i","sine=frequency=440:sample_rate=44100:duration=1","-c:a","libmp3lame","-id3v2_version","3","-write_id3v1","0","-metadata","title=Original","-y",str(real)],check=True)
    real_audio=split(real.read_bytes())[1]
    def pcm():return subprocess.check_output(["ffmpeg","-v","error","-i",str(real),"-map","0:a:0","-f","s16le","-"])
    pcm_before=pcm()
    with socket.socket() as s:s.bind(("127.0.0.1",0));port=s.getsockname()[1]
    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root),"--write-test"],stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ")
        code=p.stdout.readline().split()[1];auth={"Authorization":"Bearer "+code,"X-Server-Preview":"1"}
        def req(name,body=None,endpoint='tags'):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
            try:
                conn.request("GET" if body is None else "PUT","/api/"+endpoint+"?path="+name,body=body,headers=auth)
                r=conn.getresponse();return r.status,r.read()
            finally:conn.close()
        def edit(name,patch):return req(name,patch.encode())[0]
        assert req("four.mp3")== (200,b"TITLE\tOld\n")
        # Large artwork must not be read into the summary buffer, while the
        # frame structure, flags, padding and text remain just as strict.
        for ver in (3,4):
            text=frame(b"TIT2",b"\x00Large cover",ver)+frame(b"TXXX",b"\x00RELEASETYPE\0album",ver)
            art=frame(b"APIC",b"\0image/jpeg\0\x03\0"+bytes(1024*1024),ver)
            name=f"large-{ver}.mp3"
            original=tag(art+text+bytes(128),ver)+audio
            (root/name).write_bytes(original)
            expected=(200,b"TITLE\tLarge%20cover\nRELEASETYPE\talbum\n")
            status,summary=req(name,endpoint="summary")
            assert status==200 and req(name)==expected and summary.startswith(expected[1])
            fingerprint=summary[len(expected[1]):]
            assert fingerprint.startswith(b"COVERHASH\t") and len(fingerprint)==27 and fingerprint.endswith(b"\n")
            assert int(fingerprint[10:26],16)>0
            assert req(name,endpoint="summaries")== (200,b"@200\n"+summary)
            assert (root/name).read_bytes()==original
            for i,broken in enumerate((art+text+b"\0\x01",art+text+frame(b"PRIV",b"bad",ver)[:8]+b"\0\x01bad",art+text+b"TIT2"+b"\x7f\x7f\x7f\x7f\0\0x")):
                bad=f"large-bad-{ver}-{i}.mp3";(root/bad).write_bytes(tag(broken,ver)+audio)
                assert req(bad,endpoint="summary")[0]==422 and req(bad)[0]==422

        names=("four.mp3","three.mp3","bare.mp3","bad.mp3","real.mp3")
        expected=b"".join(f"@{status}\n".encode()+(body if status==200 else b"") for status,body in (req(name,endpoint="summary") for name in names))
        assert req("&path=".join(names),endpoint="summaries")== (200,expected)
        assert edit("four.mp3","TITLE\tNew%20%C3%BC\nARTIST\tA")==200
        b,a=split((root/"four.mp3").read_bytes());assert a==audio and apic in b and unknown in b
        assert b"TITLE\tNew%20%C3%BC" in req("four.mp3")[1]
        assert edit("four.mp3","ARTIST")==200 and b"ARTIST" not in req("four.mp3")[1]
        assert req("three.mp3")== (200,b"TITLE\tAlt%20%C3%BC\n")
        assert edit("three.mp3","TITLE\t"+quote("Neu 😀",safe="")+"\nDATE\t2026")==200
        assert b"TITLE\tNeu%20%F0%9F%98%80" in req("three.mp3")[1]
        assert (root/"three.mp3").read_bytes()[3]==3 and split((root/"three.mp3").read_bytes())[1]==audio
        assert edit("three.mp3","DATE\t2026-12")==400
        assert edit("bare.mp3","ALBUM\tNew")==200 and split((root/"bare.mp3").read_bytes())[1]==audio
        for name in ("bad.mp3","flag.mp3","legacy.mp3"):
            before=(root/name).read_bytes();assert edit(name,"TITLE\tX")==422 and (root/name).read_bytes()==before
        for patch in ("UNSYNCEDLYRICS\tX","ARTIST\tA\nARTIST\tB","SYNCEDLYRICS\tbad"):
            before=(root/"four.mp3").read_bytes();assert edit("four.mp3",patch)==400 and (root/"four.mp3").read_bytes()==before
        assert edit("real.mp3","TITLE\t"+quote("New ü 😀",safe="")+"\nARTIST\tTest")==200
        assert split(real.read_bytes())[1]==real_audio
        assert pcm()==pcm_before
        assert b"TITLE\tNew%20%C3%BC%20%F0%9F%98%80" in req("real.mp3")[1]
        lyric="first ü\nsecond 😀"
        synced="[00:01.23]first ü\n[01:02.345]second 😀"
        for name in ("four.mp3","three.mp3","real.mp3"):
            assert edit(name,"RELEASETYPE\tEP\nLYRICS\t"+quote(lyric,safe="")+"\nSYNCEDLYRICS\t"+quote(synced,safe=""))==200
            status,body=req(name);assert status==200
            assert b"RELEASETYPE\tEP\n" in body and ("LYRICS\t"+quote(lyric,safe="")).encode() in body
            assert ("SYNCEDLYRICS\t"+quote("[00:01.230]first ü\n[01:02.345]second 😀\n",safe="")).encode() in body
            before=(root/name).read_bytes()
            assert edit(name,"SYNCEDLYRICS\t"+quote("[00:03.00]a\n[00:02.00]b",safe=""))==400
            assert (root/name).read_bytes()==before
            assert req(name,png,"cover")[0]==200
            assert req(name,endpoint="art")== (200,png)
            assert req(name,endpoint="cover")== (200,b"1\n")
            assert req(name,lyric.encode(),"lrc")[0]==201
            assert req(name,endpoint="lrc")== (200,lyric.encode())
            assert req(name,b"","cover")[0]==200 and req(name,endpoint="cover")== (200,b"0\n")
            assert req(name,endpoint="art")[0]==404
            assert edit(name,"LYRICS\nSYNCEDLYRICS\nRELEASETYPE")==200
            assert b"LYRICS\t" not in req(name)[1] and b"RELEASETYPE\t" not in req(name)[1]
        b,a=split((root/"four.mp3").read_bytes());assert a==audio and back in b and unknown in b and apic not in b
        assert split(real.read_bytes())[1]==real_audio and pcm()==pcm_before
        # Picard's alternate release type description is read and replaced.
        (root/"alias.mp3").write_bytes(tag(frame(b"TXXX",b"\x03MUSICBRAINZ_ALBUMTYPE\0single"))+audio)
        assert req("alias.mp3")== (200,b"RELEASETYPE\tsingle\n")
        assert req("alias.mp3",endpoint="summary")== (200,b"RELEASETYPE\tsingle\n")
        multi=tag(frame(b"TPE1",b"\x03Alice\0Bob")+frame(b"TPE2",b"\x03Alice")+frame(b"TXXX",b"\x03RELEASETYPE\0album"))+audio
        (root/"multi.mp3").write_bytes(multi)
        status,summary=req("multi.mp3",endpoint="summary")
        assert status==200 and b"ARTIST\tAlice%3B%20Bob\n" in summary and b"RELEASETYPE\talbum\n" in summary
        assert req("multi.mp3")[0]==422 and (root/"multi.mp3").read_bytes()==multi
        assert edit("alias.mp3","RELEASETYPE\talbum")==200
        assert b"MUSICBRAINZ_ALBUMTYPE" not in (root/"alias.mp3").read_bytes()
        assert req("alias.mp3")== (200,b"RELEASETYPE\talbum\n")
        (root/"alias2.mp3").write_bytes(tag(frame(b"TXXX",b"\x03MUSICBRAINZ ALBUM TYPE\0single"))+audio)
        assert req("alias2.mp3")== (200,b"RELEASETYPE\tsingle\n")
        assert edit("alias2.mp3","RELEASETYPE\talbum")==200
        assert req("alias2.mp3")== (200,b"RELEASETYPE\talbum\n")
        # Normalized SYLT must fit the read limit; reject instead of producing
        # a file that the editor cannot reopen. Empty short timestamps are legal.
        before=(root/"four.mp3").read_bytes()
        long_sync="[0:00.00]\n"*1600
        assert edit("four.mp3","SYNCEDLYRICS\t"+quote(long_sync,safe=""))==400
        assert (root/"four.mp3").read_bytes()==before
        assert edit("four.mp3","SYNCEDLYRICS\t"+quote("[0:00.00]",safe=""))==200
        assert b"SYNCEDLYRICS\t%5B00%3A00.000%5D%0A" in req("four.mp3")[1]
        (root/"many.mp3").write_bytes(tag(unknown*4096)+audio)
        before=(root/"many.mp3").read_bytes()
        assert edit("many.mp3","TITLE\tX")==422 and (root/"many.mp3").read_bytes()==before
        assert req("many.mp3",png,"cover")[0]==422 and (root/"many.mp3").read_bytes()==before
        status,summary=req("four.mp3",endpoint="summary")
        assert status==200 and b"TITLE\tNew%20%C3%BC" in summary and b"SYNCEDLYRICS" not in summary
        assert not list(root.rglob(".diskos-tag-*"))
        print("PASS: ID3v2.3/v2.4 text, Unicode, untagged audio, unknown frames and audio preservation, unsafe tag refusal")
    finally:p.terminate();p.wait(timeout=6)
    assert p.returncode==10
