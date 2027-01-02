/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../release_catalog.h"
#include <sqlite3.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>

static atomic_uint_fast64_t library=1,media=1,sd_generation=1;
static atomic_int allowed=1,leases=0,parsed=0,hold_read=0,entered_read=0;
void rc_test_parsed(void){
    atomic_fetch_add(&parsed,1);
    if(atomic_load(&hold_read)){
        atomic_store(&entered_read,1);
        while(atomic_load(&hold_read))usleep(1000);
    }
}
uint64_t ipc_library_epoch(void){return atomic_load(&library);}
uint64_t sd_io_media_generation(void){return atomic_load(&media);}
uint64_t sd_io_generation(void){return atomic_load(&sd_generation);}
int sd_io_allowed(void){return atomic_load(&allowed);}
int sd_io_begin(void){if(!sd_io_allowed())return 0;atomic_fetch_add(&leases,1);return 1;}
void sd_io_end(void){assert(atomic_fetch_sub(&leases,1)==1);}
static void le(FILE *f,unsigned n){for(int i=0;i<4;i++)fputc((int)((n>>(8*i))&255),f);}
static void header(FILE *f,unsigned type,unsigned n){fputc((int)type,f);fputc((int)(n>>16),f);fputc((int)(n>>8),f);fputc((int)n,f);}
static void tags(const char *path,const char *tag){
    FILE *f=fopen(path,"wb");assert(f);
    fwrite("fLaC",1,4,f);header(f,0,34);for(int i=0;i<34;i++)fputc(0,f);
    unsigned n=(unsigned)strlen(tag);header(f,0x84,12+n);le(f,0);le(f,1);le(f,n);fwrite(tag,1,n,f);
    assert(fclose(f)==0);
}
static void row(sqlite3 *db,const char *owner,const char *album,const char *path,int disc){
    sqlite3_stmt *s=NULL;
    assert(sqlite3_prepare_v2(db,"INSERT INTO SONG(ALBUM_ARTIST,ARTIST,ALBUM,PATH,DISC) VALUES(?1,NULL,?2,?3,?4)",-1,&s,NULL)==SQLITE_OK);
    if(owner)sqlite3_bind_text(s,1,owner,-1,SQLITE_STATIC);else sqlite3_bind_null(s,1);
    sqlite3_bind_text(s,2,album,-1,SQLITE_STATIC);sqlite3_bind_text(s,3,path,-1,SQLITE_STATIC);sqlite3_bind_int(s,4,disc);
    assert(sqlite3_step(s)==SQLITE_DONE);sqlite3_finalize(s);
}
static int ready(const rc_release **r){
    for(int i=0;i<3000;i++){
        int n=release_catalog_get(r);if(n!=-2)return n;usleep(1000);
    }
    assert(!"worker did not finish");return -1;
}
static const rc_release *find(const rc_release *r,int n,const char *owner,const char *album){
    mdb_album_key_t k={0};k.owner_null=!owner;
    snprintf(k.owner,sizeof k.owner,"%s",owner?owner:"");snprintf(k.album,sizeof k.album,"%s",album);
    for(int i=0;i<n;i++){
        k.release_id=r[i].key.release_id;
        if(rc_key_equal(&r[i].key,&k))return &r[i];
    }
    assert(!"release not found");return NULL;
}
int main(void){
    char dir[]="/tmp/diskos-rc-files-XXXXXX";assert(mkdtemp(dir));
    char p[4][160];
    char mp[160];snprintf(mp,sizeof mp,"%s/extra.mp3",dir);
    FILE *mf=fopen(mp,"wb");assert(mf);
    static const unsigned char body[]="\x03" "MusicBrainz Album Type\0album";
    unsigned char h[10]={'I','D','3',4,0,0,0,0,0,10+sizeof body-1};
    unsigned char fr[10]={'T','X','X','X',0,0,0,sizeof body-1,0,0};
    assert(fwrite(h,1,10,mf)==10&&fwrite(fr,1,10,mf)==10&&fwrite(body,1,sizeof body-1,mf)==sizeof body-1);
    assert(fclose(mf)==0);
    const int extra=1;
    for(int i=0;i<4;i++)snprintf(p[i],sizeof p[i],"%s/%d.flac",dir,i);
    tags(p[0],"RELEASETYPE=album");tags(p[1],"MUSICBRAINZ_ALBUMTYPE=EP");
    tags(p[2],"RELEASETYPE=single");tags(p[3],"TITLE=No type");
    unlink(RC_CACHE_PATH ".overrides");unlink(RC_CACHE_PATH);unlink(RC_DB_PATH);sqlite3 *db=NULL;assert(sqlite3_open(RC_DB_PATH,&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"CREATE TABLE SONG(ALBUM_ARTIST TEXT,ARTIST TEXT,ALBUM TEXT,PATH TEXT,DISC INT)",NULL,NULL,NULL)==SQLITE_OK);
    row(db,"Artist A","Shared",p[0],1);row(db,"Artist A","Shared",p[0],2);
    row(db,"Artist B","Shared",p[1],1);
    row(db,"Artist A","Single",p[2],1);
    row(db,"Artist A","Conflict",p[1],1);row(db,"Artist A","Conflict",p[2],1);
    row(db,NULL,"Unknown",p[3],1);row(db,"","Unknown",p[2],1);
    row(db,"Artist A","MP3",mp,1);
    row(db,"Artist A","Book","/book.m4b",1);
    row(db,"Artist A","",p[0],1);
    sqlite3_close(db);
    const rc_release *r=NULL;
    assert(release_catalog_get(&r)==-2);
    int n=ready(&r);assert(n==8 && !atomic_load(&leases));
    const rc_release *a=find(r,n,"Artist A","Shared"),*b=find(r,n,"Artist B","Shared");
    assert(a->kind==RELEASE_ALBUM && a->count==2 && b->kind==RELEASE_EP);
    assert(find(r,n,"Artist A","Single")->kind==RELEASE_SINGLE);
    int split=0;
    for(int i=0;i<n;i++)if(!strcmp(r[i].key.album,"Conflict"))split|=1<<r[i].kind;
    assert(split==((1<<RELEASE_EP)|(1<<RELEASE_SINGLE)));
    assert(find(r,n,NULL,"Unknown")->kind==RELEASE_UNKNOWN);
    assert(find(r,n,NULL,"Unknown")->untagged==1 && !find(r,n,NULL,"Unknown")->unreadable);
    assert(find(r,n,"","Unknown")->kind==RELEASE_SINGLE);
    assert(find(r,n,"Artist A","MP3")->kind==RELEASE_ALBUM);
    assert(release_catalog_get(&r)==8); /* same generation, no extra scan */
    assert(atomic_load(&parsed)==4+extra+2); /* two reads verify the mixed release */
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);assert(ready(&r)==8);
    assert(atomic_load(&parsed)==5+extra+4); /* retry one negative and verify the conflict */
    /* Simulate a cache from the old parser, including a wrong but otherwise
     * valid cached classification. A new generation must rebuild it. */
    sqlite3 *old=NULL;assert(sqlite3_open(RC_CACHE_PATH,&old)==SQLITE_OK);
    assert(sqlite3_exec(old,"PRAGMA user_version=3; UPDATE TAGS SET KIND=0;",NULL,NULL,NULL)==SQLITE_OK);
    sqlite3_close(old);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==8 && find(r,n,"Artist B","Shared")->kind==RELEASE_EP);
    assert(atomic_load(&parsed)==9+2*extra+6);
    tags(p[1],"RELEASETYPE=album");atomic_fetch_add(&library,1);
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==8 && find(r,n,"Artist B","Shared")->kind==RELEASE_ALBUM);
    assert(atomic_load(&parsed)==11+2*extra+8); /* edited file plus negative re-read */
    tags(p[1],"RELEASETYPE=ep");atomic_fetch_add(&sd_generation,1);
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Artist B","Shared")->kind==RELEASE_EP);
    /* A temporary file read failure must be recoverable without a rescan
     * or reboot; reopening the category retries incomplete reads only. */
    assert(unlink(p[0])==0);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Artist A","Shared")->kind==RELEASE_UNKNOWN);
    assert(find(r,n,"Artist A","Shared")->unreadable==1 && !find(r,n,"Artist A","Shared")->untagged);
    tags(p[0],"RELEASETYPE=ep");
    assert(release_catalog_get(&r)==8);
    release_catalog_retry();assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Artist A","Shared")->kind==RELEASE_EP);
    release_catalog_retry();assert(release_catalog_get(&r)==8);
    atomic_fetch_add(&media,1);atomic_store(&allowed,0);
    assert(release_catalog_get(&r)==-1 && !r);
    atomic_store(&allowed,1);assert(release_catalog_get(&r)==-2);
    n=ready(&r);assert(n==8 && !atomic_load(&leases));
    for(int i=0;i<4;i++)unlink(p[i]);
    unlink(mp);
    unlink(RC_DB_PATH);
    atomic_fetch_add(&media,1);
    assert(release_catalog_get(&r)==-2);assert(ready(&r)==-1 && !r);
    assert(sqlite3_open(RC_DB_PATH,&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"CREATE TABLE SONG(ALBUM_ARTIST TEXT,ARTIST TEXT,ALBUM TEXT,PATH TEXT,DISC INT)",NULL,NULL,NULL)==SQLITE_OK);
    row(db,"Souly","Album with unindexed paths",NULL,1);
    row(db,"Souly","Album with unindexed paths","",1);
    row(db,"Souly","Album with unindexed paths",p[0],1);
    row(db,"Souly","Unknown path",NULL,1);
    row(db,"Other artist","Album with unindexed paths",p[0],1);
    sqlite3_close(db);
    tags(p[0],"RELEASETYPE=album");atomic_fetch_add(&library,1);
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==3);
    a=find(r,n,"Souly","Album with unindexed paths");
    assert(a->kind==RELEASE_ALBUM&&a->count==3&&a->unreadable==2);
    a=find(r,n,"Souly","Unknown path");
    assert(a->kind==RELEASE_UNKNOWN&&a->count==1&&a->unreadable==1);
    mdb_album_key_t key=find(r,n,"Souly","Album with unindexed paths")->key;
    assert(release_catalog_override(&key)==RC_RELEASE_AUTOMATIC);
    assert(release_catalog_set_override(&key,RELEASE_SINGLE));
    assert(release_catalog_override(&key)==RELEASE_SINGLE);
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Souly","Album with unindexed paths")->kind==RELEASE_SINGLE);
    rc_release info;
    assert(release_catalog_cached_info(&key,&info) && info.kind==RELEASE_SINGLE &&
           info.detected_kind==RELEASE_ALBUM && info.unreadable==2);
    assert(find(r,n,"Other artist","Album with unindexed paths")->kind==RELEASE_ALBUM);
    assert(find(r,n,"Souly","Unknown path")->kind==RELEASE_UNKNOWN);
    assert(unlink(RC_CACHE_PATH)==0);
    atomic_fetch_add(&media,1);
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Souly","Album with unindexed paths")->kind==RELEASE_SINGLE);
    assert(release_catalog_set_override(&key,RC_RELEASE_AUTOMATIC));
    assert(release_catalog_override(&key)==RC_RELEASE_AUTOMATIC);
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Souly","Album with unindexed paths")->kind==RELEASE_ALBUM);
    /* Unknown stays Unclassified, including after clearing an override. */
    mdb_album_key_t unknown=find(r,n,"Souly","Unknown path")->key;
    assert(release_catalog_set_override(&unknown,RELEASE_UNKNOWN));
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Souly","Unknown path")->kind==RELEASE_UNKNOWN);
    assert(release_catalog_set_override(&unknown,RC_RELEASE_AUTOMATIC));
    assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(find(r,n,"Souly","Unknown path")->kind==RELEASE_UNKNOWN);
    /* Exercise the exact catalogue path, optionally with a real reference
     * supplied locally. Never copy user music into the repository. */
    const char *reference=getenv("DISKOS_REFERENCE_FLAC");
    if(!reference)reference=p[0];
    assert(sqlite3_open(RC_DB_PATH,&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"DELETE FROM SONG",NULL,NULL,NULL)==SQLITE_OK);
    row(db,"Reference artist","Reference album",reference,1);
    sqlite3_close(db);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==1 && rc_matches(&r[0],RELEASE_ALBUM) && !r[0].untagged && !r[0].unreadable);
    /* Model a negative entry whose stat identity still matches (e.g. a tag
     * edit with preserved timestamps). Old code skips reading the file. */
    assert(sqlite3_open(RC_CACHE_PATH,&old)==SQLITE_OK);
    assert(sqlite3_exec(old,"UPDATE TAGS SET KIND=0",NULL,NULL,NULL)==SQLITE_OK);
    sqlite3_close(old);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==1 && rc_matches(&r[0],RELEASE_ALBUM) && !r[0].untagged && !r[0].unreadable);
    assert(!rc_matches(&r[0],RELEASE_UNKNOWN));
    assert(sqlite3_open(RC_CACHE_PATH,&old)==SQLITE_OK);
    assert(sqlite3_exec(old,"UPDATE TAGS SET KIND=5",NULL,NULL,NULL)==SQLITE_OK);
    sqlite3_close(old);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==1 && rc_matches(&r[0],RELEASE_ALBUM) && r[0].detected_kind==RELEASE_ALBUM);
    assert(!rc_matches(&r[0],RELEASE_UNKNOWN));
    puts("reference album: direct catalogue and stale negative/conflict cache regressions passed");

    /* Both positive tag hits (including those hidden by manual categories)
     * must be bypassed on a manual scan, but not on an automatic scan. */
    tags(p[1],"RELEASETYPE=ep");
    assert(sqlite3_open(RC_DB_PATH,&db)==SQLITE_OK);
    row(db,"Reference artist","Second release",p[1],1);
    sqlite3_close(db);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==2 && find(r,n,"Reference artist","Second release")->kind==RELEASE_EP);
    key=find(r,n,"Reference artist","Second release")->key;
    assert(release_catalog_set_override(&key,RELEASE_SINGLE));
    n=ready(&r);assert(n==2);
    assert(sqlite3_open(RC_CACHE_PATH,&old)==SQLITE_OK);
    assert(sqlite3_exec(old,"UPDATE TAGS SET KIND=3",NULL,NULL,NULL)==SQLITE_OK);
    sqlite3_close(old);
    int reads=atomic_load(&parsed);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==2 && find(r,n,"Reference artist","Reference album")->kind==RELEASE_SINGLE);
    assert(atomic_load(&parsed)==reads); /* automatic scan preserves positive hits */
    atomic_fetch_add(&library,1);release_catalog_request_refresh();
    assert(!release_catalog_cached_info(&key,&info));
    release_catalog_service_refresh(); /* background pass without opening a category */
    for(int i=0;i<3000&&!release_catalog_cached_info(&key,&info);i++){
        release_catalog_poll();usleep(1000);
    }
    assert(release_catalog_cached_info(&key,&info));
    n=release_catalog_get(&r);
    assert(n==2 && atomic_load(&parsed)==reads+2);
    assert(find(r,n,"Reference artist","Reference album")->kind==RELEASE_ALBUM);
    assert(release_catalog_cached_info(&key,&info) && info.kind==RELEASE_SINGLE &&
           info.detected_kind==RELEASE_EP); /* explicit override is preserved */
    reads=atomic_load(&parsed);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==2 && atomic_load(&parsed)==reads); /* normal cache restored */
    /* Request while a worker is in-flight: an older result cannot consume
     * the new request, even if its library epoch is still current. */
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);
    release_catalog_request_refresh();
    release_catalog_service_refresh();
    n=ready(&r);assert(n==2 && atomic_load(&parsed)==reads+2);
    release_catalog_service_refresh();
    assert(release_catalog_get(&r)==2 && atomic_load(&parsed)==reads+2);
    /* A library generation can change during the forced pass. Exercise the
     * noninteractive service only: no category getter may rescue the request. */
    atomic_store(&entered_read,0);atomic_store(&hold_read,1);
    release_catalog_request_refresh();release_catalog_service_refresh();
    for(int i=0;i<3000&&!atomic_load(&entered_read);i++)usleep(1000);
    assert(atomic_load(&entered_read));
    atomic_fetch_add(&library,1);
    atomic_store(&hold_read,0);
    for(int i=0;i<3000&&!release_catalog_cached_info(&key,&info);i++){
        release_catalog_service_refresh();usleep(1000);
    }
    assert(release_catalog_cached_info(&key,&info));
    assert(info.detected_kind==RELEASE_EP);
    assert(release_catalog_get(&r)==2);
    /* An unreadable path must not force re-reading every good file on
     * subsequent automatic updates. Its stale entry is dropped atomically. */
    assert(sqlite3_open(RC_DB_PATH,&db)==SQLITE_OK);
    row(db,"Reference artist","Missing release",p[2],1);
    sqlite3_close(db);
    atomic_fetch_add(&library,1);release_catalog_request_refresh();
    release_catalog_service_refresh();n=ready(&r);
    assert(n==3 && find(r,n,"Reference artist","Missing release")->unreadable==1);
    reads=atomic_load(&parsed);
    atomic_fetch_add(&library,1);assert(release_catalog_get(&r)==-2);n=ready(&r);
    assert(n==3 && atomic_load(&parsed)==reads);
    tags(p[2],"RELEASETYPE=album");
    release_catalog_retry();n=ready(&r);
    assert(n==3 && atomic_load(&parsed)==reads+1 &&
           find(r,n,"Reference artist","Missing release")->kind==RELEASE_ALBUM);
    puts("manual scan: all positive tags refreshed, automatic cache and overrides preserved");
    /* An album can have a stale positive cache hit even when every current
     * file explicitly says Album. Distinct primary types must remain separately addressable. */
    const char *title="Ich wünschte, es würd' mich kümmern";
    char paths[17][160],cd1[128],cd2[128];
    snprintf(cd1,sizeof cd1,"%s/CD1",dir);snprintf(cd2,sizeof cd2,"%s/Disc 2",dir);
    assert(!mkdir(cd1,0700)&&!mkdir(cd2,0700));
    assert(sqlite3_open(RC_DB_PATH,&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"DELETE FROM SONG",NULL,NULL,NULL)==SQLITE_OK);
    for(int i=0;i<17;i++){
        snprintf(paths[i],sizeof paths[i],"%s/%02d - ü's.flac",i<9?cd1:cd2,i+1);
        tags(paths[i],"RELEASETYPE=album");
        row(db,"Souly",title,paths[i],1);
    }
    sqlite3_close(db);
    atomic_fetch_add(&library,1);n=ready(&r);
    assert(n==1 && r->count==17 && rc_matches(r,RELEASE_ALBUM));
    assert(sqlite3_open(RC_CACHE_PATH,&old)==SQLITE_OK);
    assert(sqlite3_exec(old,"UPDATE TAGS SET KIND=3 WHERE PATH LIKE '%/04 - ü%'",NULL,NULL,NULL)==SQLITE_OK);
    assert(sqlite3_changes(old)==1);sqlite3_close(old);
    atomic_fetch_add(&library,1);n=ready(&r);
    assert(n==1 && r->detected_kind==RELEASE_ALBUM && !rc_matches(r,RELEASE_UNKNOWN));
    reads=atomic_load(&parsed);atomic_fetch_add(&library,1);n=ready(&r);
    assert(n==1 && r->kind==RELEASE_ALBUM && atomic_load(&parsed)==reads);
    unsigned long long album_id=r->key.release_id;
    char single[160];snprintf(single,sizeof single,"%s/IWEWMK.flac",dir);
    tags(single,"RELEASETYPE=single");
    assert(sqlite3_open(RC_DB_PATH,&db)==SQLITE_OK);
    row(db,"Souly",title,single,1);sqlite3_close(db);
    tags(paths[3],"TITLE=missing type");
    atomic_fetch_add(&library,1);n=ready(&r);
    assert(n==2);
    const rc_release *album=r[0].kind==RELEASE_ALBUM?r:r+1;
    const rc_release *one=album==r?r+1:r;
    assert(album->count==17 && album->key.release_id==album_id && album->untagged==1);
    assert(one->count==1 && one->kind==RELEASE_SINGLE && one->key.release_id!=album_id);
    assert(release_contains(album_id,paths[3])&&!release_contains(album_id,single));
    assert(release_contains(one->key.release_id,single));
    assert(release_catalog_set_override(&one->key,RELEASE_EP));
    n=ready(&r);assert(n==2);
    assert(find(r,n,"Souly",title));
    assert((r[0].kind==RELEASE_EP&&r[1].kind==RELEASE_ALBUM)||
           (r[1].kind==RELEASE_EP&&r[0].kind==RELEASE_ALBUM));
    tags(single,"RELEASETYPE=podcast");
    atomic_fetch_add(&library,1);n=ready(&r);
    assert(n==2);
    const rc_release *pod=r[0].kind==RELEASE_PODCAST?r:r+1;
    assert(rc_matches(pod,RELEASE_PODCAST) && !rc_matches(pod,RELEASE_UNKNOWN));
    assert(pod->key.release_id!=album_id && release_contains(pod->key.release_id,single));
    assert(release_catalog_set_override(&pod->key,RELEASE_PODCAST));
    unlink(single);
    for(int i=0;i<17;i++)unlink(paths[i]);
    rmdir(cd1);rmdir(cd2);
    puts("17-track release: stale positive repaired, IWEWMK single isolated");
    unlink(p[2]);unlink(p[1]);
    unlink(RC_CACHE_PATH ".overrides");
    unlink(p[0]);unlink(RC_DB_PATH);rmdir(dir);
    unlink(RC_CACHE_PATH);
    puts("release catalogue: exact owners, multi-disc, conflicts, unknown, generation and SD gating passed");
    return 0;
}
