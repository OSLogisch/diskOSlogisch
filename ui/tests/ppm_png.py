import pathlib,struct,zlib
for p in pathlib.Path("screenshots").glob("*.ppm"):
    magic,dimensions,maximum,data=p.read_bytes().split(b"\n",3)
    assert magic==b"P6" and maximum==b"255"
    w,h=map(int,dimensions.split());assert len(data)==w*h*3
    def chunk(kind,data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
    raw=b"".join(b"\0"+data[y*w*3:(y+1)*w*3] for y in range(h))
    p.with_suffix(".png").write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,2,0,0,0))+chunk(b"IDAT",zlib.compress(raw))+chunk(b"IEND",b""))
    p.unlink()
