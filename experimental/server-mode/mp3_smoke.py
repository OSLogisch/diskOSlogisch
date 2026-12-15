#!/usr/bin/env python3
import http.client, pathlib, socket, subprocess, sys, tempfile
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
    (root/"four.mp3").write_bytes(tag(frame(b"TIT2",b"\x03Old")+apic+unknown)+audio)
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
        def req(name,body=None):
            conn=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
            try:
                conn.request("GET" if body is None else "PUT","/api/tags?path="+name,body=body,headers=auth)
                r=conn.getresponse();return r.status,r.read()
            finally:conn.close()
        def edit(name,patch):return req(name,patch.encode())[0]
        assert req("four.mp3")== (200,b"TITLE\tOld\n")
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
        for patch in ("LYRICS\tX","ARTIST\tA\nARTIST\tB"):
            before=(root/"four.mp3").read_bytes();assert edit("four.mp3",patch)==400 and (root/"four.mp3").read_bytes()==before
        assert edit("real.mp3","TITLE\t"+quote("New ü 😀",safe="")+"\nARTIST\tTest")==200
        assert split(real.read_bytes())[1]==real_audio
        assert pcm()==pcm_before
        assert b"TITLE\tNew%20%C3%BC%20%F0%9F%98%80" in req("real.mp3")[1]
        assert not list(root.rglob(".diskos-tag-*"))
        print("PASS: ID3v2.3/v2.4 text, Unicode, untagged audio, unknown frames and audio preservation, unsafe tag refusal")
    finally:p.terminate();p.wait(timeout=6)
    assert p.returncode==10
