/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../release_type.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static enum release_kind tag(const char *s){return release_tag(s,strlen(s));}
static void le(FILE *f,uint32_t n){for(int i=0;i<4;i++)fputc((int)((n>>(8*i))&255),f);}
static void header(FILE *f,unsigned type,unsigned n){fputc((int)type,f);fputc((int)(n>>16),f);fputc((int)((n>>8)&255),f);fputc((int)(n&255),f);}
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
int main(void){
    assert(tag("RELEASETYPE=Album;Compilation")==RELEASE_ALBUM);
    assert(tag("musicbrainz_albumtype=EP")==RELEASE_EP);
    assert(tag("RELEASETYPE= Single / Live")==RELEASE_SINGLE);
    assert(tag("RELEASETYPE=compilation;remix")==RELEASE_UNKNOWN);
    assert(tag("TITLE=Single")==RELEASE_UNKNOWN);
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
    puts("release types: explicit tags, secondary types, conflicting and malformed FLAC metadata passed");
    return 0;
}
