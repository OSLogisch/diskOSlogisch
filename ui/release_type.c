/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "release_type.h"
#include <stdint.h>
#include <string.h>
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
enum release_kind release_merge(enum release_kind a,enum release_kind b){
    if(a==RELEASE_CONFLICT || b==RELEASE_CONFLICT)return RELEASE_CONFLICT;
    if(a==RELEASE_UNKNOWN)return b;
    if(b==RELEASE_UNKNOWN || a==b)return a;
    return RELEASE_CONFLICT;
}
static int space(char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';}
enum release_kind release_tag(const char *tag,size_t n){
    if(!tag)return RELEASE_UNKNOWN;
    const char *sep=memchr(tag,'=',n);
    if(!sep)return RELEASE_UNKNOWN;
    size_t key=(size_t)(sep-tag);
    if(!eq(tag,key,"RELEASETYPE") && !eq(tag,key,"MUSICBRAINZ_ALBUMTYPE"))return RELEASE_UNKNOWN;
    const char *p=sep+1,*end=tag+n;
    enum release_kind kind=RELEASE_UNKNOWN;
    while(p<end){
        const char *q=p;
        while(q<end && *q!=';' && *q!='/' && *q!=',')q++;
        const char *a=p,*b=q;
        while(a<b && space(*a))a++;
        while(b>a && space(b[-1]))b--;
        enum release_kind k=eq(a,(size_t)(b-a),"album")?RELEASE_ALBUM:
            eq(a,(size_t)(b-a),"ep")?RELEASE_EP:eq(a,(size_t)(b-a),"single")?RELEASE_SINGLE:RELEASE_UNKNOWN;
        kind=release_merge(kind,k);
        p=q<end?q+1:q;
    }
    return kind;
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
            if(sep && (eq(prefix,(size_t)(sep-prefix),"RELEASETYPE") ||
                       eq(prefix,(size_t)(sep-prefix),"MUSICBRAINZ_ALBUMTYPE")))return 0;
            if(!skip(f,&left,len-sizeof prefix))return 0;
        }
    }
    if(left)return 0; /* malformed Vorbis-comment block */
    *out=kind;return 1;
}
int release_flac_read(FILE *fp,enum release_kind *out){
    if(!out)return 0;
    *out=RELEASE_UNKNOWN;
    unsigned char b[4];enum release_kind kind=RELEASE_UNKNOWN;
    if(!fp || fread(b,1,4,fp)!=4 || memcmp(b,"fLaC",4))return 0;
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
