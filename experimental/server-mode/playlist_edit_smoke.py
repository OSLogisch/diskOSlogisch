#!/usr/bin/env python3
import http.client,pathlib,socket,subprocess,sys,tempfile
with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp)
    a=b"#EXTM3U\n#PLAYLIST:Test\none.mp3\ntwo.flac\n"
    b=b"#EXTM3U\n#PLAYLIST:Test\ntwo.flac\none.mp3\n"
    (root/"Test.m3u8").write_bytes(a)
    (root/"one.mp3").write_bytes(b"one")
    (root/"two.flac").write_bytes(b"two")
    (root/"Other.m3u8").write_bytes(a)
    with socket.socket() as s:s.bind(("127.0.0.1",0));port=s.getsockname()[1]
    p=subprocess.Popen([sys.argv[1],"127.0.0.1",str(port),str(root),"--write-test"],stdout=subprocess.PIPE,text=True)
    try:
        assert p.stdout.readline().startswith("URL ")
        token=p.stdout.readline().split()[1]
        auth={"Authorization":"Bearer "+token,"X-Server-Preview":"1"}
        def req(name="Test.m3u8",body=None,headers=auth,endpoint="playlist"):
            c=http.client.HTTPConnection("127.0.0.1",port,timeout=10)
            try:
                c.request("GET" if body is None else "PUT","/api/"+endpoint+"?path="+name,body=body,headers=headers)
                r=c.getresponse();return r.status,r.read()
            finally:c.close()
        def update(old,new):return req(body=str(len(old)).encode()+b"\n"+old+new)
        assert req()==(200,a)
        assert req(headers={})[0]==401
        assert req("Other.m3u8")[0]==422
        assert req(endpoint="playlist-art")[0]==404
        assert update(a,b)[0]==200 and (root/"Test.m3u8").read_bytes()==b
        assert update(a,a)[0]==409 and (root/"Test.m3u8").read_bytes()==b
        assert update(b,a.replace(b"one.mp3",b"missing.mp3"))[0]==409
        assert update(b,a.replace(b"one.mp3",b"../bad.mp3"))[0]==400
        assert update(b,a.replace(b"one.mp3",b"two.flac"))[0]==400
        assert (root/"Test.m3u8").read_bytes()==b
        print("PASS: canonical playlist read/update, exact snapshot conflicts, order, missing paths and traversal refusal")
    finally:p.terminate();p.wait(timeout=6)
    assert p.returncode==10
