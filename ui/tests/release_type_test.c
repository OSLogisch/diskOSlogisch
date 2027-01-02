/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../release_type.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static enum release_kind tag(const char *s){return release_tag(s,strlen(s));}
static void le(FILE *f,uint32_t n){for(int i=0;i<4;i++)fputc((int)((n>>(8*i))&255),f);}
static void header(FILE *f,unsigned type,unsigned n){fputc((int)type,f);fputc((int)(n>>16),f);fputc((int)((n>>8)&255),f);fputc((int)(n&255),f);}
static void ogg_page(FILE *f,unsigned flags,unsigned seq,const unsigned char *data,unsigned n,int corrupt){
    assert(n<=255);
    unsigned char page[28+255]={ 'O','g','g','S',0 };
    page[5]=(unsigned char)flags;page[14]=1;page[18]=(unsigned char)seq;
    page[26]=1;page[27]=(unsigned char)n;
    memcpy(page+28,data,n);
    uint32_t crc=0;
    for(unsigned i=0;i<28+n;i++){
        crc^=(uint32_t)page[i]<<24;
        for(int bit=0;bit<8;bit++)crc=(crc<<1)^((crc>>31)?0x04c11db7u:0);
    }
    if(corrupt)crc^=1;
    for(unsigned i=0;i<4;i++)page[22+i]=(unsigned char)(crc>>(8*i));
    assert(fwrite(page,1,28+n,f)==28+n);
}
static FILE *ogg_fixture(int opus,int corrupt){
    FILE *f=tmpfile();assert(f);
    const unsigned char vorbis[30]={1,'v','o','r','b','i','s'};
    const unsigned char head[19]={'O','p','u','s','H','e','a','d',1,2};
    ogg_page(f,2,0,opus?head:vorbis,opus?sizeof head:sizeof vorbis,0);
    unsigned char packet[512]={0};
    size_t prefix=opus?8:7;
    memcpy(packet,opus?"OpusTags":"\003vorbis",prefix);
    packet[prefix]=250;                     /* padding in the vendor spans pages */
    size_t count=prefix+4+250;
    packet[count]=1;
    static const char tag[]="RELEASETYPE=ep";
    packet[count+4]=sizeof tag-1;
    memcpy(packet+count+8,tag,sizeof tag-1);
    unsigned end=(unsigned)(count+8+sizeof tag-1);
    if(!opus)packet[end++]=1;
    ogg_page(f,0,1,packet,255,0);
    ogg_page(f,1,2,packet+255,end-255,corrupt);
    rewind(f);
    return f;
}
static FILE *ape_fixture(const char *value,unsigned n,int trailing,unsigned flags,int malformed){
    FILE *f=tmpfile();assert(f);
    static const char key[]="MUSICBRAINZ_ALBUMTYPE";
    assert(fwrite("MAC ",1,4,f)==4);
    le(f,n+(malformed?1:0));le(f,flags);
    assert(fwrite(key,1,sizeof key,f)==sizeof key);
    assert(fwrite(value,1,n,f)==n);
    assert(fwrite("APETAGEX",1,8,f)==8);
    le(f,2000);le(f,32+8+sizeof key+n);le(f,1);le(f,0);le(f,0);le(f,0);
    if(trailing){
        assert(fwrite("TAG",1,3,f)==3);
        for(int i=0;i<125;i++)assert(fputc(0,f)!=EOF);
    }
    rewind(f);return f;
}
static FILE *fixture(const char *a,const char *b,int corrupt){
    FILE *f=tmpfile();assert(f);
    fwrite("fLaC",1,4,f);header(f,0,34);
    for(int i=0;i<34;i++)fputc(0,f);
    unsigned al=(unsigned)strlen(a),bl=(unsigned)strlen(b);
    header(f,0x84,16+al+bl);
    le(f,0);le(f,2);le(f,al);fwrite(a,1,al,f);
    le(f,corrupt?bl+1:bl);fwrite(b,1,bl,f);
    rewind(f);return f;
}
static void sync4(unsigned char *b,unsigned n){for(unsigned i=0;i<4;i++)b[i]=(unsigned char)((n>>(21-7*i))&127);}
static FILE *id3fixture(unsigned ver,const unsigned char *body,unsigned n,int broken){
    FILE *f=tmpfile();assert(f);
    unsigned char tag[10]={'I','D','3',(unsigned char)ver,0,0,0,0,0,0};sync4(tag+6,10+n+(broken?20:0));
    unsigned char frame[10]={'T','X','X','X',0,0,0,0,0,0};
    if(ver==4)sync4(frame+4,n);else for(unsigned i=0;i<4;i++)frame[4+i]=(unsigned char)(n>>(24-8*i));
    assert(fwrite(tag,1,10,f)==10&&fwrite(frame,1,10,f)==10&&fwrite(body,1,n,f)==n);rewind(f);return f;
}
static void chunk_size(FILE *f,int wave,uint32_t n){
    if(wave)le(f,n);
    else for(int i=3;i>=0;i--)assert(fputc((int)((n>>(8*i))&255),f)!=EOF);
}
static FILE *chunked_fixture(int wave,int malformed){
    static const unsigned char body[]="\x03" "RELEASETYPE\0ep";
    FILE *tagfile=id3fixture(4,body,sizeof body-1,0),*f=tmpfile();
    assert(f);
    uint32_t tag_size=20+sizeof body-1;
    assert(fwrite(wave?"RIFF":"FORM",1,4,f)==4);
    chunk_size(f,wave,4+10+8+tag_size+(tag_size&1u));
    assert(fwrite(wave?"WAVE":"AIFF",1,4,f)==4);
    assert(fwrite(wave?"data":"SSND",1,4,f)==4);
    chunk_size(f,wave,1);
    assert(fputc(1,f)!=EOF&&fputc(0,f)!=EOF);
    assert(fwrite(wave?"id3 ":"ID3 ",1,4,f)==4);
    chunk_size(f,wave,tag_size-(malformed==1?2:0));
    for(int c;(c=fgetc(tagfile))!=EOF;)assert(fputc(c,f)!=EOF);
    if((tag_size&1u)&&malformed!=2)assert(fputc(0,f)!=EOF);
    fclose(tagfile);rewind(f);
    return f;
}
static FILE *prefixed(unsigned ver,unsigned flags,int malformed){
    FILE *src=fixture("TITLE=Example","RELEASETYPE=album",0),*dst=tmpfile();assert(dst);
    unsigned char h[10]={'I','D','3',(unsigned char)ver,0,(unsigned char)flags,0,0,0,0};
    sync4(h+6,malformed==1?4096:8);
    if(malformed==2)h[6]=0x80;
    assert(fwrite(h,1,10,dst)==10&&fwrite("12345678",1,8,dst)==8);
    if(ver==4&&(flags&0x10)){
        memcpy(h,malformed==3?"BAD":"3DI",3);assert(fwrite(h,1,10,dst)==10);
    }
    for(int ch;(ch=fgetc(src))!=EOF;)assert(fputc(ch,dst)!=EOF);
    fclose(src);rewind(dst);return dst;
}
static void be(FILE *f,uint32_t n){for(int i=3;i>=0;i--)assert(fputc((int)((n>>(i*8))&255),f)!=EOF);}
static void le64(FILE *f,uint64_t n){le(f,(uint32_t)n);le(f,(uint32_t)(n>>32));}
static void be64(FILE *f,uint64_t n){be(f,(uint32_t)(n>>32));be(f,(uint32_t)n);}
static long atom(FILE *f,const char *type){long p=ftell(f);assert(p>=0);be(f,0);assert(fwrite(type,1,4,f)==4);return p;}
static void finish_atom(FILE *f,long p){long e=ftell(f);assert(e>=p+8&&!fseek(f,p,SEEK_SET));be(f,(uint32_t)(e-p));assert(!fseek(f,e,SEEK_SET));}
static FILE *mp4_fixture(int keyed,int broken){
    FILE *f=tmpfile();assert(f);
    long moov=atom(f,"moov"),udta=atom(f,"udta"),meta=atom(f,"meta");be(f,0);
    if(keyed){
        long keys=atom(f,"keys");be(f,0);be(f,1);be(f,8+9);assert(fwrite("mdtaALBUMTYPE",1,13,f)==13);finish_atom(f,keys);
    }
    long ilst=atom(f,"ilst"),item=atom(f,keyed?"\0\0\0\1":"----");
    if(!keyed){
        long mean=atom(f,"mean");be(f,0);assert(fwrite("com.apple.iTunes",1,16,f)==16);finish_atom(f,mean);
        long name=atom(f,"name");be(f,0);assert(fwrite("MusicBrainz Album Type",1,sizeof("MusicBrainz Album Type")-1,f)==sizeof("MusicBrainz Album Type")-1);finish_atom(f,name);
    }
    long data=atom(f,"data");be(f,1);be(f,0);assert(fwrite("Album",1,5,f)==5);
    finish_atom(f,data);finish_atom(f,item);finish_atom(f,ilst);finish_atom(f,meta);finish_atom(f,udta);finish_atom(f,moov);
    if(broken){assert(!fseek(f,0,SEEK_SET));be(f,0x7fffffff);}
    rewind(f);return f;
}
static FILE *dsd_fixture(int dsf,int broken){
    static const unsigned char body[]="\x03" "ALBUMTYPE\0EP";
    FILE *tagfile=id3fixture(4,body,sizeof body-1,0),*f=tmpfile();assert(f);
    unsigned n=20+sizeof body-1;
    if(dsf){
        assert(fwrite("DSD ",1,4,f)==4);le64(f,28);le64(f,28+n);le64(f,broken?99999:28);
    }else{
        assert(fwrite("FRM8",1,4,f)==4);be64(f,4+12+n+(n&1u));
        assert(fwrite("DSD ID3 ",1,8,f)==8);be64(f,n+(broken?4:0));
    }
    for(int c;(c=fgetc(tagfile))!=EOF;)assert(fputc(c,f)!=EOF);
    if(!dsf&&(n&1u))assert(fputc(0,f)!=EOF);
    fclose(tagfile);rewind(f);return f;
}
static void u16(FILE *f,unsigned n){assert(fputc(n&255,f)!=EOF&&fputc((n>>8)&255,f)!=EOF);}
static void utf16(FILE *f,const char *s){do{u16(f,(unsigned char)*s);}while(*s++);}
static FILE *asf_fixture(int broken){
    static const unsigned char hdr[]={0x30,0x26,0xb2,0x75,0x8e,0x66,0xcf,0x11,0xa6,0xd9,0,0xaa,0,0x62,0xce,0x6c};
    static const unsigned char desc[]={0x40,0xa4,0xd0,0xd2,0x07,0xe3,0xd2,0x11,0x97,0xf0,0,0xa0,0xc9,0x5e,0xa8,0x50};
    const char key[]="WM/AlbumType",value[]="Single";
    uint64_t n=24+2+2+sizeof key*2+4+sizeof value*2;
    FILE *f=tmpfile();assert(f);
    assert(fwrite(hdr,1,16,f)==16);le64(f,30+n);le(f,1);assert(fputc(1,f)!=EOF&&fputc(2,f)!=EOF);
    assert(fwrite(desc,1,16,f)==16);le64(f,n);u16(f,1);
    u16(f,sizeof key*2);utf16(f,key);u16(f,0);u16(f,sizeof value*2+(broken?2:0));utf16(f,value);
    rewind(f);return f;
}
static void extended_formats(void){
    enum release_kind k;
    for(int keyed=0;keyed<2;keyed++){
        FILE *f=mp4_fixture(keyed,0);assert(release_mp4_read(f,&k)&&k==RELEASE_ALBUM);fclose(f);
        f=mp4_fixture(keyed,1);assert(!release_mp4_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
        f=dsd_fixture(keyed,0);assert((keyed?release_dsf_read:release_dff_read)(f,&k)&&k==RELEASE_EP);fclose(f);
        f=dsd_fixture(keyed,1);assert(!(keyed?release_dsf_read:release_dff_read)(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    }
    FILE *f=asf_fixture(0);assert(release_asf_read(f,&k)&&k==RELEASE_SINGLE);fclose(f);
    f=asf_fixture(1);assert(!release_asf_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    assert(release_reader_for_path("Example.M4A")==release_mp4_read);
    assert(release_reader_for_path("Example.wv")==release_ape_read);
    assert(release_reader_for_path("Example.aac")==release_mp3_read);
    assert(release_reader_for_path("Example.dsf")==release_dsf_read);
    assert(release_reader_for_path("Example.wma")==release_asf_read);
    assert(!release_reader_for_path("Example.m4b"));
}
int main(int argc,char **argv){
    /* Also exercise real encoder-produced FLAC files, not only synthetic blocks. */
    if(argc==2){
        FILE *real=fopen(argv[1],"rb");assert(real);
        enum release_kind actual=RELEASE_UNKNOWN;
        assert(release_flac_read(real,&actual)&&actual==RELEASE_ALBUM);
        fclose(real);puts("real FLAC: explicit album tag recognized");return 0;
    }
    assert(tag("RELEASETYPE=Podcast")==RELEASE_PODCAST);
    assert(tag("RELEASETYPE=podcast; album")==RELEASE_CONFLICT);
    assert(tag("RELEASETYPE=Album Live")==RELEASE_ALBUM);
    assert(tag("RELEASETYPE=EP\tSingle")==RELEASE_CONFLICT);
    assert(tag("RELEASETYPE=albumish")==RELEASE_UNKNOWN);
    assert(tag("RELEASETYPE=Album;Compilation")==RELEASE_ALBUM);
    assert(tag("musicbrainz_albumtype=EP")==RELEASE_EP);
    assert(tag("RELEASETYPE= Single / Live")==RELEASE_SINGLE);
    assert(tag("RELEASETYPE=compilation;remix")==RELEASE_UNKNOWN);
    assert(tag("TITLE=Single")==RELEASE_UNKNOWN);
    assert(tag("RELEASETYPE=Album")==RELEASE_ALBUM);
    assert(tag("ALBUMTYPE=album")==RELEASE_ALBUM);
    static const char multi[]="RELEASETYPE=album\0live";
    assert(release_tag(multi,sizeof multi-1)==RELEASE_ALBUM);
    assert(tag("MusicBrainz Album Type=Album")==RELEASE_ALBUM);
    assert(tag("RELEASE_TYPE= Album ")==RELEASE_ALBUM);
    assert(tag("RELEASE TYPE=Album")==RELEASE_ALBUM);
    assert(tag("MUSICBRAINZ_ALBUM_TYPE=album")==RELEASE_ALBUM);
    assert(tag("RELEASETYPE=single;ep")==RELEASE_CONFLICT);
    assert(release_merge(RELEASE_ALBUM,RELEASE_UNKNOWN)==RELEASE_ALBUM);
    assert(release_merge(RELEASE_EP,RELEASE_SINGLE)==RELEASE_CONFLICT);
    FILE *f=fixture("TITLE=Album","RELEASETYPE=single",0);
    assert(release_flac(f)==RELEASE_SINGLE);fclose(f);
    f=fixture("MUSICBRAINZ_ALBUMTYPE=ep","RELEASETYPE=album",0);
    assert(release_flac(f)==RELEASE_CONFLICT);fclose(f);
    f=fixture("TITLE=Album","RELEASETYPE=single",1);
    assert(release_flac(f)==RELEASE_UNKNOWN);fclose(f);
    f=tmpfile();assert(f);fwrite("bad!",1,4,f);rewind(f);
    assert(release_flac(f)==RELEASE_UNKNOWN);fclose(f);
    /* Seeking past a truncated final metadata block must not cache Unknown. */
    f=tmpfile();assert(f);fwrite("fLaC",1,4,f);header(f,0,34);
    for(int i=0;i<34;i++)fputc(0,f);
    header(f,0x86,4000);fputc(0,f);rewind(f);
    enum release_kind k=RELEASE_ALBUM;assert(!release_flac_read(f,&k) && k==RELEASE_UNKNOWN);fclose(f);
    f=tmpfile();assert(f);fwrite("fLaC",1,4,f);header(f,0x80,34);
    for(int i=0;i<34;i++)fputc(0,f);
    rewind(f);assert(release_flac_read(f,&k) && k==RELEASE_UNKNOWN);fclose(f);
    /* Long unrelated tags are harmless; a long release field may hide a
     * conflicting primary type and must not be silently ignored. */
    char longtag[400];memset(longtag,' ',sizeof longtag);
    memcpy(longtag,"RELEASETYPE=ep;",15);longtag[sizeof longtag-1]=0;
    f=fixture("RELEASETYPE=album",longtag,0);
    assert(!release_flac_read(f,&k) && k==RELEASE_UNKNOWN);fclose(f);
    memcpy(longtag,"LYRICS=",7);memset(longtag+7,'x',sizeof longtag-8);
    f=fixture("RELEASETYPE=album",longtag,0);
    assert(release_flac_read(f,&k) && k==RELEASE_ALBUM);fclose(f);
    for(int type=0;type<=127;type+=127){
        f=tmpfile();assert(f);fwrite("fLaC",1,4,f);header(f,0,34);
        for(int i=0;i<34;i++)fputc(0,f);
        header(f,0x80|type,34);
        for(int i=0;i<34;i++)fputc(0,f);
        rewind(f);assert(!release_flac_read(f,&k) && k==RELEASE_UNKNOWN);fclose(f);
    }
    /* Match the reported FLAC's block order and sizes without copying audio,
     * artwork, or private metadata. The final padding follows a large cover. */
    f=tmpfile();assert(f);
    fwrite("fLaC",1,4,f);header(f,0,34);
    for(int i=0;i<34;i++)fputc(0,f);
    header(f,3,54);for(int i=0;i<54;i++)fputc(0,f);
    const char *type_tag="RELEASETYPE=album";
    unsigned type_len=(unsigned)strlen(type_tag);
    header(f,4,12+type_len);le(f,0);le(f,1);le(f,type_len);fwrite(type_tag,1,type_len,f);
    header(f,6,259477);for(int i=0;i<259477;i++)fputc(0,f);
    header(f,0x81,8207);for(int i=0;i<8207;i++)fputc(0,f);
    rewind(f);assert(release_flac_read(f,&k)&&k==RELEASE_ALBUM);fclose(f);
    f=prefixed(3,0,0);assert(release_flac_read(f,&k)&&k==RELEASE_ALBUM);fclose(f);
    f=prefixed(4,0x10,0);assert(release_flac_read(f,&k)&&k==RELEASE_ALBUM);fclose(f);
    for(int bad=1;bad<=3;bad++){
        f=prefixed(4,0x10,bad);assert(!release_flac_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    }
    f=prefixed(3,0x10,0);assert(!release_flac_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    static const unsigned char id4[]="\x03" "RELEASETYPE\0ep";
    f=id3fixture(4,id4,sizeof id4-1,0);assert(release_mp3_read(f,&k)&&k==RELEASE_EP);fclose(f);
    static const unsigned char alias[]="\x03" "MUSICBRAINZ_ALBUMTYPE\0single\0album";
    f=id3fixture(4,alias,sizeof alias-1,0);assert(release_mp3_read(f,&k)&&k==RELEASE_CONFLICT);fclose(f);
    static const unsigned char id3[]={1,255,254,'R',0,'E',0,'L',0,'E',0,'A',0,'S',0,'E',0,'T',0,'Y',0,'P',0,'E',0,0,0,255,254,'a',0,'l',0,'b',0,'u',0,'m',0};
    f=id3fixture(3,id3,sizeof id3,0);assert(release_mp3_read(f,&k)&&k==RELEASE_ALBUM);fclose(f);
    f=id3fixture(4,id4,sizeof id4-1,1);assert(!release_mp3_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    static const unsigned char picard[]="\x03" "MusicBrainz Album Type\0Album";
    f=id3fixture(4,picard,sizeof picard-1,0);assert(release_mp3_read(f,&k)&&k==RELEASE_ALBUM);fclose(f);
    static const unsigned char other[]="\x03" "OTHER\0ep";
    f=id3fixture(4,other,sizeof other-1,0);assert(release_mp3_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    for(int wave=0;wave<=1;wave++){
        f=chunked_fixture(wave,0);assert(release_chunked_id3_read(f,&k)&&k==RELEASE_EP);fclose(f);
        for(int bad=1;bad<=2;bad++){
            f=chunked_fixture(wave,bad);
            assert(!release_chunked_id3_read(f,&k)&&k==RELEASE_UNKNOWN);
            fclose(f);
        }
    }
    f=ape_fixture("album",5,0,0,0);assert(release_ape_read(f,&k)&&k==RELEASE_ALBUM);fclose(f);
    f=ape_fixture("ep\0single",9,1,0,0);assert(release_ape_read(f,&k)&&k==RELEASE_CONFLICT);fclose(f);
    f=ape_fixture("album",5,0,2,0);assert(release_ape_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    f=ape_fixture("album",5,1,0,1);assert(!release_ape_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    for(int opus=0;opus<=1;opus++){
        f=ogg_fixture(opus,0);assert(release_ogg_read(f,&k)&&k==RELEASE_EP);fclose(f);
        f=ogg_fixture(opus,1);assert(!release_ogg_read(f,&k)&&k==RELEASE_UNKNOWN);fclose(f);
    }
    extended_formats();
    puts("release types: explicit tags, secondary types, conflicting and malformed FLAC/ID3 metadata passed");
    return 0;
}
