#!/usr/bin/env python3
import http.client, pathlib, socket, subprocess, sys, tempfile, struct, wave, hashlib, zlib
from urllib.parse import quote

def le(n): return struct.pack("<I",n)
def comments(values):
    vendor=b"test-vendor"
    return le(len(vendor))+vendor+le(len(values))+b"".join(le(len(v))+v for v in values)
def block(kind,data,last=False):
    return bytes([kind|(128 if last else 0)])+len(data).to_bytes(3,"big")+data
def split(raw):
    assert raw[:4]==b"fLaC"
    blocks=[];at=4
    while True:
        kind=raw[at];n=int.from_bytes(raw[at+1:at+4],"big")
        blocks.append((kind&127,raw[at+4:at+4+n]));at+=4+n
        if kind&128:return blocks,raw[at:]
def values(raw):
    n=struct.unpack_from("<I",raw)[0];vendor=raw[4:4+n];at=4+n
    count=struct.unpack_from("<I",raw,at)[0];at+=4;result=[]
    for _ in range(count):
        n=struct.unpack_from("<I",raw,at)[0];at+=4;result.append(raw[at:at+n]);at+=n
    assert at==len(raw);return vendor,result

with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp)
    stream=bytes(34);audio=b"\xff\xf8"+bytes(range(256))*300
    orig=[b"TITLE=Old",b"artist=First",b"ARTIST=Second",b"ALBUM=Keep",b"X-UNKNOWN=\x00\xff",b"GENRE=Rock"]
    picture=b"picture payload preserved byte for byte"
    (root/"test.flac").write_bytes(b"fLaC"+block(0,stream)+block(4,comments(orig))+block(6,picture)+block(1,b"\x00"*100,True)+audio)
    (root/"no.flac").write_bytes(b"fLaC"+block(0,stream,True)+audio)
    (root/"bad.flac").write_bytes(b"fLaC"+block(0,stream)+block(4,b"\x00"*3,True)+audio)
    (root/"duplicate.flac").write_bytes(b"fLaC"+block(0,stream)+block(4,comments(orig))+block(4,comments(orig),True)+audio)
    (root/"other.mp3").write_bytes(b"untouched")
    def chunk(kind,data):return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data))
    png=b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",1,1,8,2,0,0,0))+chunk(b"IDAT",zlib.compress(b"\0\xff\0\0"))+chunk(b"IEND",b"")
    back=struct.pack(">I",4)+b"back cover opaque bytes"
    front=struct.pack(">I",3)+b"old front opaque bytes"
    (root/"cover.flac").write_bytes(b"fLaC"+block(0,stream)+block(6,front)+block(4,comments(orig))+block(6,back,True)+audio)
    # Actual FLAC encoder/decoder fixture, not just container bytes.
    wav=root/"source.wav"
    with wave.open(str(wav),"wb") as w:
        w.setparams((1,2,44100,0,"NONE","not compressed"))
        w.writeframes(b"".join(struct.pack("<h",(i*37)%65536-32768) for i in range(44100)))
    real=root/"real.flac"
    subprocess.run(["flac","-s","-f","-o",str(real),str(wav)],check=True)
    real_audio=split(real.read_bytes())[1]
    with socket.socket() as s:s.bind(("127.0.0.1",0));port=s.getsockname()[1]
    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root),"--write-test"],stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ")
        code=p.stdout.readline().split()[1]
        auth={"Authorization":"Bearer "+code}
        guard={**auth,"X-Server-Preview":"1"}
        def req(name,method="GET",body=None,headers=guard,endpoint="tags"):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
            try:
                conn.request(method,"/api/"+endpoint+"?path="+quote(name,safe="/"),body=body,headers=headers)
                r=conn.getresponse();return r.status,r.read()
            finally:conn.close()
        def save(name,patch,headers=guard):return req(name,"PUT",patch.encode(),headers)[0]
        assert req("test.flac",headers={})[0]==401
        names=("test.flac","no.flac","bad.flac","missing.flac")
        expected=b"".join(f"@{status}\n".encode()+(body if status==200 else b"") for status,body in (req(name,endpoint="summary") for name in names))
        conn=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
        try:
            conn.request("GET","/api/summaries?path="+"&path=".join(names),headers=auth)
            r=conn.getresponse();assert r.status==200 and r.read()==expected
        finally:conn.close()
        assert save("test.flac","TITLE\tNew",auth)==403
        assert req("test.flac")[0]==200 and b"ARTIST\tFirst\nARTIST\tSecond\n" in req("test.flac")[1]
        assert save("test.flac","TITLE\tNew%20%C3%BC\nARTIST\tOne\nARTIST\tTwo\nGENRE")==200
        b,a=split((root/"test.flac").read_bytes())
        assert a==audio and b[0]==(0,stream) and b[2]==(6,picture) and b[3]==(1,b"\0"*100)
        vendor,tags=values(b[1][1])
        assert vendor==b"test-vendor" and tags==[b"ALBUM=Keep",b"X-UNKNOWN=\x00\xff",b"TITLE=New \xc3\xbc",b"ARTIST=One",b"ARTIST=Two"]
        prefix=b"ID3\x04\x00\x00\x00\x00\x00\x04"+b"\x00"*4
        alias=root/"alias.flac"
        alias.write_bytes(prefix+b"fLaC"+block(0,stream)+block(4,comments([b"RELEASE TYPE=EP",b"MUSICBRAINZ_ALBUMTYPE=single",b"ALBUM=Keep"]),True)+audio)
        assert b"RELEASETYPE\tEP\n" in req("alias.flac")[1]
        assert save("alias.flac","RELEASETYPE\tAlbum")==200
        raw=alias.read_bytes();assert raw.startswith(prefix)
        b,a=split(raw[len(prefix):]);assert a==audio and values(b[1][1])[1]==[b"ALBUM=Keep",b"RELEASETYPE=Album"]
        assert req("alias.flac","PUT",png,endpoint="cover")[0]==200
        raw=alias.read_bytes();assert raw.startswith(prefix) and split(raw[len(prefix):])[1]==audio
        assert save("no.flac","ALBUM\tInserted")==200
        b,a=split((root/"no.flac").read_bytes());assert b[0]==(0,stream) and b[1][0]==4 and a==audio
        for bad in ("TITLE\t%00","TITLE\t%C0%AF","TITLE\t%ZZ","TITLE\nTITLE\tX","OTHER\tX","TITLE\t"):
            before=(root/"test.flac").read_bytes()
            assert save("test.flac",bad)==400 and (root/"test.flac").read_bytes()==before
        for name in ("bad.flac","duplicate.flac"):
            before=(root/name).read_bytes();assert req(name)[0]==422 and save(name,"TITLE\tX")==422 and (root/name).read_bytes()==before
        assert save("other.mp3","TITLE\tX")==422
        assert save("../escape.flac","TITLE\tX")==400
        assert save("real.flac","TITLE\tReal%20song\nARTIST\tA\nARTIST\tB")==200
        assert split(real.read_bytes())[1]==real_audio
        subprocess.run(["flac","-s","-t",str(real)],check=True)
        decoded=subprocess.check_output(["flac","-s","-d","-c","--force-raw-format","--endian=little","--sign=signed",str(real)])
        with wave.open(str(wav),"rb") as w:assert hashlib.sha256(decoded).digest()==hashlib.sha256(w.readframes(w.getnframes())).digest()
        lyric="[00:01.00]first\n[00:02.00]second ü"
        assert save("real.flac","SYNCEDLYRICS\t"+quote(lyric,safe=""))==200
        assert ("SYNCEDLYRICS\t"+quote(lyric,safe="")).encode() in req("real.flac")[1]
        assert split(real.read_bytes())[1]==real_audio
        def cover_req(name,method="GET",body=None,headers=guard):return req(name,method,body,headers,endpoint="cover")
        assert cover_req("cover.flac")== (200,b"1\n")
        before=(root/"cover.flac").read_bytes()
        assert cover_req("cover.flac","PUT",png,auth)[0]==403
        assert cover_req("cover.flac","PUT",b"not png")[0]==400
        assert cover_req("cover.flac","PUT",png[:-1]+b"\0")[0]==400
        assert (root/"cover.flac").read_bytes()==before
        assert cover_req("cover.flac","PUT",png)[0]==200
        b,a=split((root/"cover.flac").read_bytes())
        assert a==audio and b[:3]==[(0,stream),(4,comments(orig)),(6,back)]
        assert b[3][0]==6 and b[3][1][:4]==struct.pack(">I",3) and b[3][1][41:]==png
        assert req("cover.flac",endpoint="art")== (200,png)
        assert req("cover.flac",headers={},endpoint="art")[0]==401
        assert cover_req("cover.flac","PUT",b"")[0]==200
        assert req("cover.flac",endpoint="art")[0]==404
        assert cover_req("cover.flac")== (200,b"0\n")
        assert split((root/"cover.flac").read_bytes())== ([(0,stream),(4,comments(orig)),(6,back)],audio)
        assert cover_req("real.flac","PUT",png)[0]==200
        subprocess.run(["flac","-s","-t",str(real)],check=True)
        assert split(real.read_bytes())[1]==real_audio
        # Album patch uses per-file transactions; each track's own metadata survives.
        (root/"Album"/"Disc 2").mkdir(parents=True)
        for rel,title,num,disc in (("Album/01.flac","One","1","1"),("Album/Disc 2/02.flac","Two","2","2")):
            tags=[("TITLE="+title).encode(),("TRACKNUMBER="+num).encode(),("DISCNUMBER="+disc).encode(),b"LYRICS=own text",b"ALBUM=Old"]
            (root/rel).write_bytes(b"fLaC"+block(0,stream)+block(4,comments(tags),True)+audio)
            assert save(rel,"ALBUM\tNew%20album\nALBUMARTIST\tShared")==200
            bb,aa=split((root/rel).read_bytes());_,tags_after=values(bb[1][1])
            assert aa==audio and tags_after[:4]==tags[:4] and b"ALBUM=New album" in tags_after and b"ALBUMARTIST=Shared" in tags_after
        assert req("real.flac",endpoint="lrc")[0]==404
        lyric_bytes=lyric.encode()
        assert req("real.flac","PUT",lyric_bytes,auth,endpoint="lrc")[0]==403
        assert req("real.flac","PUT",lyric_bytes,endpoint="lrc")[0]==201
        assert req("real.flac",endpoint="lrc")== (200,lyric_bytes)
        assert req("real.flac","PUT",b"\xff",endpoint="lrc")[0]==400
        assert (root/"real.lrc").read_bytes()==lyric_bytes
        assert req("real.flac","PUT",b"[00:00.00]updated\n",endpoint="lrc")[0]==200
        assert (root/"real.lrc").read_bytes()==b"[00:00.00]updated\n"
        (root/"no.lrc").symlink_to(root/"real.lrc")
        assert req("no.flac","PUT",b"bad",endpoint="lrc")[0]==422
        assert req("no.flac",endpoint="lrc")[0]==422
        assert split(real.read_bytes())[1]==real_audio
        # A file at the metadata block count limit cannot accept a new
        # comment or picture block unless an existing one is replaced.
        many=root/"many.flac"
        many.write_bytes(b"fLaC"+block(0,stream)+block(1,b"")*1022+block(1,b"",True)+audio)
        before=many.read_bytes()
        assert save("many.flac","TITLE\tX")==422 and many.read_bytes()==before
        assert cover_req("many.flac","PUT",png)[0]==422 and many.read_bytes()==before
        status,summary=req("real.flac",endpoint="summary")
        assert status==200 and b"TITLE\tReal%20song" in summary and b"SYNCEDLYRICS" not in summary
        assert req("real.flac",headers={},endpoint="summary")[0]==401
        assert not list(root.rglob(".diskos-tag-*"))
        print("PASS: FLAC reads, repeated artists, patch/clear, unknown tags/vendor/picture/audio preservation, insertion, malformed rejection and real FLAC decode equality")
    finally:p.terminate();p.wait(timeout=6)
    assert p.returncode==10
