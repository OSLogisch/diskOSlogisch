/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#include "release_type.h"
#include "audiodur.h"
#include <stdint.h>
#include <string.h>
#include <strings.h>
static int eq(const char *s,size_t n,const char *word){
    size_t k=strlen(word);if(n!=k)return 0;
    for(size_t i=0;i<n;i++){
        unsigned char c=(unsigned char)s[i],w=(unsigned char)word[i];
        if(c>='A' && c<='Z')c=(unsigned char)(c+'a'-'A');
        if(w>='A' && w<='Z')w=(unsigned char)(w+'a'-'A');
        if(c!=w)return 0;
    }
    return 1;
}
/* Explicit aliases used by Vorbis comments and ID3 TXXX writers (including Picard). */
static int release_key(const char *s,size_t n){
    return eq(s,n,"RELEASETYPE")||eq(s,n,"RELEASE TYPE")||eq(s,n,"RELEASE_TYPE")||
           eq(s,n,"MUSICBRAINZ_ALBUMTYPE")||eq(s,n,"MUSICBRAINZ ALBUM TYPE")||
           eq(s,n,"MUSICBRAINZ_ALBUM_TYPE")||eq(s,n,"ALBUMTYPE")||
           eq(s,n,"ALBUM TYPE")||eq(s,n,"ALBUM_TYPE");
}
enum release_kind release_merge(enum release_kind a,enum release_kind b){
    if(a==RELEASE_CONFLICT || b==RELEASE_CONFLICT)return RELEASE_CONFLICT;
    if(a==RELEASE_UNKNOWN)return b;
    if(b==RELEASE_UNKNOWN || a==b)return a;
    return RELEASE_CONFLICT;
}
static int space(char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';}
static enum release_kind release_value(const char *p,size_t n){
    const char *end=p+n;
    enum release_kind kind=RELEASE_UNKNOWN;
    while(p<end){
        const char *q=p;
        while(q<end && *q!=';' && *q!='/' && *q!=',' && *q!=0)q++;
        const char *a=p,*b=q;
        while(a<b && space(*a))a++;
        if(b-a>=3&&!memcmp(a,"\xef\xbb\xbf",3))a+=3;
        while(a<b && space(*a))a++;
        while(b>a && space(b[-1]))b--;
        enum release_kind k=eq(a,(size_t)(b-a),"album")?RELEASE_ALBUM:
            eq(a,(size_t)(b-a),"ep")?RELEASE_EP:eq(a,(size_t)(b-a),"single")?RELEASE_SINGLE:RELEASE_UNKNOWN;
        kind=release_merge(kind,k);
        p=q<end?q+1:q;
    }
    return kind;
}
enum release_kind release_tag(const char *tag,size_t n){
    const char *sep=tag?memchr(tag,'=',n):NULL;
    if(!sep||!release_key(tag,(size_t)(sep-tag)))return RELEASE_UNKNOWN;
    return release_value(sep+1,n-(size_t)(sep-tag)-1);
}
static int skip(FILE *f,uint32_t *left,uint32_t n){
    if(n>*left || fseek(f,(long)n,SEEK_CUR)!=0)return 0;
    *left-=n;return 1;
}
static int read_bytes(FILE *f,uint32_t *left,void *out,uint32_t n){
    if(n>*left || fread(out,1,n,f)!=n)return 0;
    *left-=n;return 1;
}
static int le32(FILE *f,uint32_t *left,uint32_t *out){
    unsigned char b[4];
    if(!read_bytes(f,left,b,4))return 0;
    *out=(uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;
    return 1;
}
static int comments(FILE *f,uint32_t left,enum release_kind *out){
    uint32_t vendor,n,len;
    if(!le32(f,&left,&vendor) || !skip(f,&left,vendor) || !le32(f,&left,&n) || n>left/4 || n>65536)return 0;
    enum release_kind kind=RELEASE_UNKNOWN;
    for(uint32_t i=0;i<n;i++){
        if(!le32(f,&left,&len))return 0;
        char text[256];
        if(len<=sizeof text){
            if(!read_bytes(f,&left,text,len))return 0;
            kind=release_merge(kind,release_tag(text,len));
        }else{
            /* Unrelated large tags (lyrics, etc.) can be skipped, but never
             * silently ignore an oversized classification field. */
            char prefix[32];
            if(!read_bytes(f,&left,prefix,sizeof prefix))return 0;
            const char *sep=memchr(prefix,'=',sizeof prefix);
            if(sep && release_key(prefix,(size_t)(sep-prefix)))return 0;
            if(!skip(f,&left,len-sizeof prefix))return 0;
        }
    }
    if(left)return 0; /* malformed Vorbis-comment block */
    *out=kind;return 1;
}
/* Some taggers prepend ID3 to FLAC. Skip only a bounded, structurally
 * valid ID3 header; never interpret its frames as native FLAC release tags. */
static int rel_sync(const unsigned char *p,uint32_t *n);
static int flac_marker(FILE *fp){
    unsigned char h[10],footer[10],marker[4];
    if(!fp||fread(h,1,4,fp)!=4)return 0;
    if(!memcmp(h,"fLaC",4))return 1;
    if(memcmp(h,"ID3",3)||fread(h+4,1,6,fp)!=6)return 0;
    uint32_t size;
    unsigned v=h[3],flags=h[5];
    if((v!=3&&v!=4)||h[4]==255||
       (flags&(v==3?0x1fu:0x0fu))||!rel_sync(h+6,&size)||
       size>16u*1024u*1024u)return 0;
    if(fseek(fp,(long)size,SEEK_CUR)!=0)return 0;
    if(v==4&&(flags&0x10)){
        if(fread(footer,1,10,fp)!=10||memcmp(footer,"3DI",3)||
           memcmp(footer+3,h+3,7))return 0;
    }
    return fread(marker,1,4,fp)==4&&!memcmp(marker,"fLaC",4);
}
int release_flac_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    unsigned char b[4];enum release_kind kind=RELEASE_UNKNOWN;
    if(!flac_marker(fp))return 0;
    for(unsigned block=0;block<256;block++){
        if(fread(b,1,4,fp)!=4)return 0;
        unsigned type=b[0]&127,last=b[0]&128;
        uint32_t len=(uint32_t)b[1]<<16|(uint32_t)b[2]<<8|b[3];
        if(!block && (type!=0 || len!=34))return 0;
        /* STREAMINFO must occur exactly once and type 127 is forbidden. */
        if((block && type==0) || type==127)return 0;
        if(type==4){
            enum release_kind k;
            if(!comments(fp,len,&k))return 0;
            kind=release_merge(kind,k);
        }else if(fseek(fp,(long)len,SEEK_CUR)!=0)return 0;
        if(last){
            /* fseek can succeed beyond EOF, e.g. a truncated final picture,
             * padding, or oversized comment. Probe its last byte before
             * letting the persistent index trust this metadata. */
            if(len && (fseek(fp,-1,SEEK_CUR)!=0 || fgetc(fp)==EOF))return 0;
            *out=kind;return 1;
        }
    }
    return 0;
}

enum release_kind release_flac(FILE *fp){
    enum release_kind kind=RELEASE_UNKNOWN;
    return release_flac_read(fp,&kind)?kind:RELEASE_UNKNOWN;
}

/* Bounded ID3 release classification. Only TXXX text is loaded; skip large
 * artwork/lyrics without allocating them. Unqualified tag transformations
 * (unsync, footer, extended headers, compressed/encrypted TXXX) fail closed. */
#define REL_ID3_MAX (16u*1024u*1024u)
static uint32_t rel_be(const unsigned char *p){
    return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];
}
static int rel_sync(const unsigned char *p,uint32_t *n){
    if((p[0]|p[1]|p[2]|p[3])&128)return 0;
    *n=(uint32_t)p[0]<<21|(uint32_t)p[1]<<14|(uint32_t)p[2]<<7|p[3];return 1;
}
static int rel_id(const unsigned char *p){
    for(int i=0;i<4;i++)if(!((p[i]>='A'&&p[i]<='Z')||(p[i]>='0'&&p[i]<='9')))return 0;
    return 1;
}
static int rel_ascii(const unsigned char *p,size_t n,unsigned enc,int *order,int descriptor,
                     char *out,size_t cap,size_t *consumed){
    size_t i=0,w=0,step=enc==1||enc==2?2:1;
    if(enc==2)*order=0;
    if(enc==1&&n>=2){
        if(p[0]==255&&p[1]==254){*order=1;i=2;}
        else if(p[0]==254&&p[1]==255){*order=0;i=2;}
    }
    if(enc==1&&*order<0)return 0;
    if(step==2&&(n-i)%2)return 0;
    for(;i+step<=n;i+=step){
        unsigned ch=step==1?p[i]:*order?(unsigned)p[i]|(unsigned)p[i+1]<<8:(unsigned)p[i]<<8|p[i+1];
        if(!ch&&descriptor){out[w]=0;*consumed=i+step;return 1;}
        if(w+1>=cap)return 0;
        out[w++]=!ch?';':ch<128?(char)ch:'?';
    }
    if(descriptor)return 0;
    out[w]=0;*consumed=i;return 1;
}
static int rel_txxx(const unsigned char *b,size_t n,unsigned ver,enum release_kind *kind){
    if(n<2||b[0]>3||(ver==3&&b[0]>1))return 0;
    char desc[4096],val[4096];size_t off,ignored;int order=-1;
    if(!rel_ascii(b+1,n-1,b[0],&order,1,desc,sizeof desc,&off))return 0;
    size_t dn=strlen(desc);
    if(!release_key(desc,dn))return 1;
    if(!rel_ascii(b+1+off,n-1-off,b[0],&order,0,val,sizeof val,&ignored))return 0;
    char tag[4110];int z=snprintf(tag,sizeof tag,"RELEASETYPE=%s",val);
    if(z<0||(size_t)z>=sizeof tag)return 0;
    *kind=release_merge(*kind,release_tag(tag,(size_t)z));return 1;
}
static int id3_release(FILE *fp,uint32_t extent,int optional,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    unsigned char h[10];if(!fp||extent<sizeof h)return 0;
    size_t got=fread(h,1,10,fp);
    if(got<3)return 0;
    if(memcmp(h,"ID3",3))return optional&&!ferror(fp);
    uint32_t left;
    if(got!=10||(h[3]!=3&&h[3]!=4)||h[4]||h[5]||!rel_sync(h+6,&left)||
       left>REL_ID3_MAX||left>extent-10)return 0;
    unsigned ver=h[3];
    /* A seek alone may succeed past EOF. Verify the last metadata byte. */
    if(left&&(fseek(fp,(long)left-1,SEEK_CUR)||fgetc(fp)==EOF||fseek(fp,-(long)left,SEEK_CUR)))return 0;
    enum release_kind kind=RELEASE_UNKNOWN;
    for(unsigned count=0;left;count++){
        if(count>4096)return 0;
        unsigned char frame[10];if(left<10){
            while(left--){if(fgetc(fp)!=0)return 0;}
            break;
        }
        if(!read_bytes(fp,&left,frame,10))return 0;
        if(!frame[0]){
            for(unsigned i=0;i<10;i++)if(frame[i])return 0;
            unsigned char pad[512];
            while(left){uint32_t n=left>sizeof pad?sizeof pad:left;if(!read_bytes(fp,&left,pad,n))return 0;for(uint32_t i=0;i<n;i++)if(pad[i])return 0;}
            break;
        }
        uint32_t size=0;
        if(!rel_id(frame)||(ver==4?!rel_sync(frame+4,&size):(size=rel_be(frame+4),0))||!size||size>left)return 0;
        if(!memcmp(frame,"TXXX",4)){
            unsigned char body[4096];
            if(frame[8]||frame[9])return 0;
            uint32_t take=size>sizeof body?sizeof body:size;
            if(!read_bytes(fp,&left,body,take))return 0;
            if(size>take){
                char desc[256];size_t consumed;int order=-1;
                if(body[0]>3||(ver==3&&body[0]>1)||
                   !rel_ascii(body+1,(take-1)&(body[0]==1||body[0]==2?~1u:~0u),
                              body[0],&order,1,desc,sizeof desc,&consumed)||
                   release_key(desc,strlen(desc))||!skip(fp,&left,size-take))return 0;
            }else if(!rel_txxx(body,size,ver,&kind))return 0;
        }else if(!skip(fp,&left,size))return 0;
    }
    *out=kind;return 1;
}

int release_mp3_read(FILE *fp,enum release_kind *out){
    return id3_release(fp,UINT32_MAX,1,out);
}

static uint32_t rel_le(const unsigned char *p){
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}

int release_chunked_id3_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    unsigned char header[12];
    if(!fp||fread(header,1,sizeof header,fp)!=sizeof header)return 0;
    int wave=!memcmp(header,"RIFF",4)&&!memcmp(header+8,"WAVE",4);
    if(!wave&&(memcmp(header,"FORM",4)||
       (memcmp(header+8,"AIFF",4)&&memcmp(header+8,"AIFC",4))))return 0;
    uint32_t extent=wave?rel_le(header+4):rel_be(header+4);
    if(extent<4||fseeko(fp,0,SEEK_END))return 0;
    off_t size=ftello(fp);
    if(size<0||(uint64_t)size<8u+(uint64_t)extent||fseeko(fp,12,SEEK_SET))return 0;
    enum release_kind kind=RELEASE_UNKNOWN;
    uint32_t left=extent-4;
    for(unsigned count=0;left;count++){
        unsigned char chunk[8];
        if(count>=4096||!read_bytes(fp,&left,chunk,sizeof chunk))return 0;
        uint32_t len=wave?rel_le(chunk+4):rel_be(chunk+4);
        uint64_t padded=(uint64_t)len+(len&1u);
        if(padded>left)return 0;
        if(!memcmp(chunk,"ID3 ",4)||(wave&&!memcmp(chunk,"id3 ",4))){
            off_t start=ftello(fp);
            enum release_kind next;
            if(start<0||len<10||!id3_release(fp,len,0,&next)||
               fseeko(fp,start+(off_t)padded,SEEK_SET))return 0;
            kind=release_merge(kind,next);
        }else if(fseeko(fp,(off_t)padded,SEEK_CUR))return 0;
        left-=(uint32_t)padded;
    }
    *out=kind;
    return 1;
}

int release_ape_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    if(!fp||fseeko(fp,0,SEEK_END))return 0;
    off_t end=ftello(fp);
    if(end<0)return 0;
    if(end<32)return 1;
    unsigned char footer[32];
    if(fseeko(fp,end-32,SEEK_SET)||fread(footer,1,32,fp)!=32)return 0;
    if(memcmp(footer,"APETAGEX",8)){
        if(end<160)return 1;
        char marker[3];
        if(fseeko(fp,end-128,SEEK_SET)||fread(marker,1,3,fp)!=3)return 0;
        if(memcmp(marker,"TAG",3))return 1;
        end-=128;
        if(fseeko(fp,end-32,SEEK_SET)||fread(footer,1,32,fp)!=32)return 0;
        if(memcmp(footer,"APETAGEX",8))return 1;
    }
    uint32_t size=rel_le(footer+12),count=rel_le(footer+16);
    uint32_t flags=rel_le(footer+20);
    if(rel_le(footer+8)!=2000||size<32||size>1024u*1024u||size>(uint64_t)end||
       count>512||(flags&~0x80000000u)||fseeko(fp,end-size,SEEK_SET))return 0;
    enum release_kind kind=RELEASE_UNKNOWN;
    uint32_t left=size-32;
    for(uint32_t i=0;i<count;i++){
        uint32_t len,item_flags;
        if(!le32(fp,&left,&len)||!le32(fp,&left,&item_flags)||(item_flags&~7u))return 0;
        char key[256];
        size_t key_len=0;
        for(;;){
            unsigned char c;
            if(!read_bytes(fp,&left,&c,1))return 0;
            if(!c)break;
            if(c<0x20||c>0x7e||key_len==sizeof key-1)return 0;
            key[key_len++]=(char)c;
        }
        if(key_len<2||len>left)return 0;
        if((item_flags&6u)||!release_key(key,key_len)){
            if(!skip(fp,&left,len))return 0;
            continue;
        }
        char value[256];
        if(len>sizeof value||!read_bytes(fp,&left,value,len))return 0;
        for(size_t at=0;at<len;){
            const char *sep=memchr(value+at,0,len-at);
            size_t n=sep?(size_t)(sep-(value+at)):len-at;
            kind=release_merge(kind,release_value(value+at,n));
            at+=n+(sep!=NULL);
        }
    }
    if(left)return 0;
    *out=kind;
    return 1;
}

static unsigned ogg_release_field(const unsigned char *p,unsigned n){
    const unsigned char *sep=memchr(p,'=',n);
    return sep&&release_key((const char *)p,(size_t)(sep-p));
}

static int ogg_release_comments(const unsigned char *p,const ad_comment_stream *stream,
                                enum release_kind *out){
    enum release_kind kind=RELEASE_UNKNOWN;
    uint32_t at=stream->prefix+8;
    for(uint32_t i=0;i<stream->kept;i++){
        uint32_t n=ad_le32(p+at);
        at+=4;
        if(n>256)return 0;
        kind=release_merge(kind,release_tag((const char *)p+at,n));
        at+=n;
    }
    *out=kind;
    return 1;
}

int release_ogg_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    if(!fp||fseeko(fp,0,SEEK_SET))return 0;
    unsigned char *page=malloc(27+255+65025);
    if(!page)return 0;
    /* Keep only classification fields, and stop before audio packets. */
    unsigned char compact[8192];
    ad_comment_stream stream={.select_field=ogg_release_field,.out_cap=sizeof compact};
    uint32_t serial=0,sequence=0,budget=8u*1024*1024;
    int identified=0,pending=0,result=0;
    while(budget>=27){
        if(fread(page,1,27,fp)!=27||memcmp(page,"OggS",4)||page[4]||(page[5]&~7u))break;
        unsigned segments=page[26];
        if(27+segments>budget||fread(page+27,1,segments,fp)!=segments)break;
        unsigned data=27+segments,length=0;
        for(unsigned i=0;i<segments;i++)length+=page[27+i];
        if(data+length>budget||fread(page+data,1,length,fp)!=length||
           ad_ogg_crc(page,data+length)!=ad_le32(page+22))break;
        budget-=data+length;
        uint32_t page_serial=ad_le32(page+14);
        unsigned flags=page[5];
        if(!identified){
            if(flags!=2||ad_le32(page+18)||!segments||page[27+segments-1]==255)break;
            for(unsigned i=0;i+1<segments;i++)if(page[27+i]!=255)goto done;
            if(ad_opus_head(page+data,length))stream.opus=1;
            else if(length!=30||memcmp(page+data,"\001vorbis",7))break;
            serial=page_serial;sequence=1;identified=1;
            continue;
        }
        if(page_serial!=serial)continue;
        if((flags&2)||ad_le32(page+18)!=sequence++||!!(flags&1)!=pending)break;
        for(unsigned i=0;i<segments;i++){
            unsigned n=page[27+i];
            if(ad_comment_feed(&stream,compact,page+data,n)!=1)goto done;
            pending=n==255;
            if(!pending){
                if(ad_comment_finish(&stream,compact))result=ogg_release_comments(compact,&stream,out);
                goto done;
            }
            data+=n;
        }
        if(flags&4)break;
    }
done:
    free(page);
    return result;
}


/* ISO BMFF freeform iTunes/Picard tags: moov/[udta/]meta/ilst/----.
 * All atom walks share the bounded per-call budget; never read media data.
 * Also support QuickTime mdta keys indexed by numeric ilst item IDs. */
static int mp4_release_data(FILE *f,off_t p,off_t e,enum release_kind *kind){
    unsigned char h[8];char val[4096];
    if(e-p<8||!ad_read_at(f,p,h,8))return 0;
    uint32_t type=rel_be(h);
    if(type!=1)return 1; /* only UTF-8 text metadata */
    off_t n=e-p-8;
    if(n>(off_t)sizeof val||!ad_read_at(f,p+8,(unsigned char*)val,(size_t)n))return 0;
    *kind=release_merge(*kind,release_value(val,(size_t)n));return 1;
}
static int mp4_freeform(FILE *f,off_t p,off_t e,enum release_kind *kind){
    int match=0;off_t start=p;
    while(p<e){
        char t[5];off_t a,b;
        if(ad_mp4_atom(f,p,e,t,&a,&b)!=1)return 0;
        if(!memcmp(t,"name",4)){
            char key[128];off_t n=b-a-4;
            if(n<0)return 0;
            if(n<=(off_t)sizeof key){
                if(!ad_read_at(f,a+4,(unsigned char*)key,(size_t)n))return 0;
                if(release_key(key,(size_t)n))match=1;
            }
        }
        p=b;
    }
    if(!match)return 1;
    for(p=start;p<e;){
        char t[5];off_t a,b;
        if(ad_mp4_atom(f,p,e,t,&a,&b)!=1)return 0;
        if(!memcmp(t,"data",4)&&!mp4_release_data(f,a,b,kind))return 0;
        p=b;
    }
    return 1;
}
static int mp4_meta(FILE *f,off_t p,off_t e,enum release_kind *kind){
    unsigned char h[8];off_t list=0,listend=0;
    /* meta is a FullBox. Unknown versions are not silently cached. */
    if(e-p<4||!ad_read_at(f,p,h,4)||h[0])return 0;
    p+=4;
    unsigned keys[64],nk=0;int seenkeys=0;
    for(;p<e;){
        char t[5];off_t a,b;
        if(ad_mp4_atom(f,p,e,t,&a,&b)!=1)return 0;
        if(!memcmp(t,"ilst",4)){if(list)return 0;list=a;listend=b;}
        if(!memcmp(t,"keys",4)){
            if(seenkeys++||b-a<8||!ad_read_at(f,a,h,8)||h[0])return 0;
            uint32_t count=rel_be(h+4);a+=8;
            if(count>4096)return 0;
            for(uint32_t i=1;i<=count;i++){
                if(b-a<8||!ad_read_at(f,a,h,8))return 0;
                uint32_t n=rel_be(h);
                if(n<8||n>(uint64_t)(b-a))return 0;
                if(n-8<=128&&!memcmp(h+4,"mdta",4)){
                    char key[128];
                    if(!ad_read_at(f,a+8,(unsigned char*)key,n-8))return 0;
                    if(release_key(key,n-8)){
                        if(nk==sizeof keys/sizeof keys[0])return 0;
                        keys[nk++]=i;
                    }
                }
                a+=n;
            }
            if(a!=b)return 0;
        }
        p=b;
    }
    for(p=list;list&&p<listend;){
        char t[5];off_t a,b;
        if(ad_mp4_atom(f,p,listend,t,&a,&b)!=1)return 0;
        if(!memcmp(t,"----",4)){
            if(!mp4_freeform(f,a,b,kind))return 0;
        }else{
            uint32_t id=rel_be((const unsigned char*)t);int matched=0;
            for(unsigned i=0;i<nk;i++)if(keys[i]==id)matched=1;
            if(matched)while(a<b){
                char sub[5];off_t x,y;
                if(ad_mp4_atom(f,a,b,sub,&x,&y)!=1)return 0;
                if(!memcmp(sub,"data",4)&&!mp4_release_data(f,x,y,kind))return 0;
                a=y;
            }
        }
        p=b;
    }
    return 1;
}
static int mp4_release_walk(FILE *f,off_t p,off_t e,unsigned level,enum release_kind *kind){
    while(p<e){
        char t[5];off_t a,b;
        if(ad_mp4_atom(f,p,e,t,&a,&b)!=1)return 0;
        if((level==0&&!memcmp(t,"moov",4))||(level==1&&!memcmp(t,"udta",4))){
            if(!mp4_release_walk(f,a,b,level+1,kind))return 0;
        }else if(level&& !memcmp(t,"meta",4)&&!mp4_meta(f,a,b,kind))return 0;
        p=b;
    }
    return 1;
}
int release_mp4_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    if(!fp||fseeko(fp,0,SEEK_END))return 0;
    off_t size=ftello(fp);enum release_kind kind=RELEASE_UNKNOWN;
    ad_mp4_budget=4096;
    if(size<8||!mp4_release_walk(fp,0,size,0,&kind))return 0;
    *out=kind;return 1;
}

static uint64_t release_le64(const unsigned char *p){return (uint64_t)rel_le(p)|((uint64_t)rel_le(p+4)<<32);}
static uint64_t release_be64(const unsigned char *p){return ((uint64_t)rel_be(p)<<32)|rel_be(p+4);}
int release_dsf_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    unsigned char h[28];
    if(!fp||fseeko(fp,0,SEEK_END))return 0;
    off_t size=ftello(fp);
    if(size<28||!ad_read_at(fp,0,h,28)||memcmp(h,"DSD ",4)||release_le64(h+4)!=28||
       release_le64(h+12)!=(uint64_t)size)return 0;
    uint64_t at=release_le64(h+20);
    if(!at)return 1;
    if(at<28||at>(uint64_t)size||size-(off_t)at<10||fseeko(fp,(off_t)at,SEEK_SET))return 0;
    uint64_t left=(uint64_t)size-at;
    return id3_release(fp,left>UINT32_MAX?UINT32_MAX:(uint32_t)left,0,out);
}
int release_dff_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    unsigned char h[16];
    if(!fp||fseeko(fp,0,SEEK_END))return 0;
    off_t size=ftello(fp);
    if(size<16||!ad_read_at(fp,0,h,16)||memcmp(h,"FRM8",4)||memcmp(h+12,"DSD ",4))return 0;
    uint64_t extent=release_be64(h+4);
    if(extent<4||extent>(uint64_t)size-12)return 0;
    off_t p=16,end=(off_t)(extent+12);enum release_kind kind=RELEASE_UNKNOWN;
    for(unsigned count=0;p<end;count++){
        if(count>=4096||end-p<12||!ad_read_at(fp,p,h,12))return 0;
        uint64_t n=release_be64(h+4);p+=12;
        if(n>(uint64_t)(end-p)|| (n&1u)>(uint64_t)(end-p)-n)return 0;
        if(!memcmp(h,"ID3 ",4)){
            enum release_kind next;
            if(n<10||fseeko(fp,p,SEEK_SET)||!id3_release(fp,n>UINT32_MAX?UINT32_MAX:(uint32_t)n,0,&next))return 0;
            kind=release_merge(kind,next);
        }
        p+=(off_t)(n+(n&1u));
    }
    *out=kind;return 1;
}

/* ASF Extended Content Description: UTF-16LE names and string values.
 * Skip unrelated binary attributes and audio payloads. */
static unsigned release_le16(const unsigned char *p){return (unsigned)p[0]|(unsigned)p[1]<<8;}
static int asf_utf16(const unsigned char *p,size_t n,char *out,size_t cap,size_t *used){
    if(n&1u||n/2>=cap)return 0;
    size_t k=0;
    for(size_t i=0;i<n;i+=2){unsigned ch=release_le16(p+i);out[k++]=ch<128?(char)ch:'?';}
    while(k&&!out[k-1])k--;
    out[k]=0;*used=k;return 1;
}
static int asf_description(FILE *f,off_t p,off_t e,enum release_kind *kind){
    unsigned char h[4],buf[8192];char key[256],val[4097];
    if(e-p<2||!ad_read_at(f,p,h,2))return 0;
    unsigned count=release_le16(h);p+=2;
    if(count>4096)return 0;
    for(unsigned i=0;i<count;i++){
        if(e-p<2||!ad_read_at(f,p,h,2))return 0;
        unsigned n=release_le16(h);p+=2;
        if(n&1u||n>(uint64_t)(e-p))return 0;
        int matched=0;
        if(n<=510){
            size_t k;
            if(!ad_read_at(f,p,buf,n)||!asf_utf16(buf,n,key,sizeof key,&k))return 0;
            if(k>3&&!strncasecmp(key,"WM/",3))matched=release_key(key+3,k-3);
            else matched=release_key(key,k);
        }
        p+=n;
        if(e-p<4||!ad_read_at(f,p,h,4))return 0;
        unsigned type=release_le16(h),len=release_le16(h+2);p+=4;
        if(len>(uint64_t)(e-p))return 0;
        if(matched&&type==0){
            size_t k;
            if(len>sizeof buf||!ad_read_at(f,p,buf,len)||!asf_utf16(buf,len,val,sizeof val,&k))return 0;
            *kind=release_merge(*kind,release_value(val,k));
        }
        p+=len;
    }
    return p==e;
}
int release_asf_read(FILE *fp,enum release_kind *out){
    static const unsigned char header[16]={0x30,0x26,0xb2,0x75,0x8e,0x66,0xcf,0x11,0xa6,0xd9,0,0xaa,0,0x62,0xce,0x6c};
    static const unsigned char desc[16]={0x40,0xa4,0xd0,0xd2,0x07,0xe3,0xd2,0x11,0x97,0xf0,0,0xa0,0xc9,0x5e,0xa8,0x50};
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    unsigned char h[30];
    if(!fp||fseeko(fp,0,SEEK_END))return 0;
    off_t size=ftello(fp);
    if(size<30||!ad_read_at(fp,0,h,30)||memcmp(h,header,16))return 0;
    uint64_t extent=release_le64(h+16);uint32_t count=rel_le(h+24);
    if(extent<30||extent>(uint64_t)size||count>4096)return 0;
    off_t p=30,end=(off_t)extent;enum release_kind kind=RELEASE_UNKNOWN;
    for(uint32_t i=0;i<count;i++){
        if(end-p<24||!ad_read_at(fp,p,h,24))return 0;
        uint64_t n=release_le64(h+16);
        if(n<24||n>(uint64_t)(end-p))return 0;
        if(!memcmp(h,desc,16)&&!asf_description(fp,p+24,p+(off_t)n,&kind))return 0;
        p+=(off_t)n;
    }
    if(p!=end)return 0;
    *out=kind;return 1;
}

/* One dispatch table shared by indexing and the diagnostic tool. */
release_reader release_reader_for_path(const char *path){
    const char *ext=path?strrchr(path,'.'):NULL;
    if(!ext)return NULL;
    if(!strcasecmp(ext,".flac"))return release_flac_read;
    if(!strcasecmp(ext,".mp3")||!strcasecmp(ext,".aac"))return release_mp3_read;
    if(!strcasecmp(ext,".wav")||!strcasecmp(ext,".aif")||!strcasecmp(ext,".aiff")||!strcasecmp(ext,".aifc"))return release_chunked_id3_read;
    if(!strcasecmp(ext,".ape")||!strcasecmp(ext,".wv")||!strcasecmp(ext,".mpc"))return release_ape_read;
    if(!strcasecmp(ext,".ogg")||!strcasecmp(ext,".oga")||!strcasecmp(ext,".opus"))return release_ogg_read;
    if(!strcasecmp(ext,".m4a")||!strcasecmp(ext,".mp4")||!strcasecmp(ext,".alac"))return release_mp4_read;
    if(!strcasecmp(ext,".dsf"))return release_dsf_read;
    if(!strcasecmp(ext,".dff"))return release_dff_read;
    if(!strcasecmp(ext,".wma")||!strcasecmp(ext,".asf"))return release_asf_read;
    if(!strcasecmp(ext,".tta"))return release_mp3_read;
    return NULL;
}
