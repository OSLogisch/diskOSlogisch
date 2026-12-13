/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "release_catalog.h"
#include "ipc.h"
#include "sdio.h"
#include "ui_wake.h"
#include "sqlite3.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <strings.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

/* Snapshot paths quickly, release the SQLite read transaction, then read
 * FLAC metadata on a one-shot worker. Never hold a card lease between files.
 * Keep the result in RAM only for the current media/library generation. */
#ifndef RC_DB_PATH
#define RC_DB_PATH "/usr/data/fiio/db/song.db"
#endif
#define RC_PATH_BYTES (12u*1024u*1024u)
#define RC_MAX_TRACKS 100000u
typedef struct { char *path; size_t release; } rc_track;
static rc_release *cache,*result;
static int cache_n=-1,result_n=-1,known,running;
static uint64_t cache_library,cache_media,job_library,job_media;
static pthread_t worker;
static atomic_int done;

static int current(void){
    return job_library==ipc_library_epoch() && job_media==sd_io_media_generation() && sd_io_allowed();
}
static int cmp(const void *a,const void *b){
    const rc_release *x=a,*y=b;
    int c=strcasecmp(x->key.album,y->key.album);
    if(!c)c=strcmp(x->key.album,y->key.album);
    if(!c)c=strcasecmp(x->key.owner,y->key.owner);
    if(!c)c=strcmp(x->key.owner,y->key.owner);
    return c?c:x->key.owner_null-y->key.owner_null;
}
static int read_type(const char *path,enum release_kind *kind){
    *kind=RELEASE_UNKNOWN;
    size_t n=strlen(path);
    if(n<5 || strcasecmp(path+n-5,".flac"))return 1;
    if(!sd_io_begin())return 0;
    if(!current()){sd_io_end();return 0;}
    int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if(fd>=0){
        struct stat st;
        FILE *f=NULL;
        if(fstat(fd,&st)==0 && S_ISREG(st.st_mode))f=fdopen(fd,"rb");
        if(f){*kind=release_flac(f);fclose(f);}else close(fd);
    }
    sd_io_end();return current();
}
static void *build(void *unused){
    (void)unused;
    sqlite3 *d=NULL;sqlite3_stmt *s=NULL;
    rc_release *rows=NULL;rc_track *tracks=NULL;
    size_t nr=0,nt=0,rcap=0,tcap=0,bytes=0;
    int ok=current() && sqlite3_open_v2(RC_DB_PATH,&d,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,NULL)==SQLITE_OK;
    if(ok){
        sqlite3_busy_timeout(d,150);
        ok=sqlite3_prepare_v2(d,"SELECT COALESCE(ALBUM_ARTIST,ARTIST) O,ALBUM,PATH FROM SONG "
          "WHERE ALBUM IS NOT NULL AND ALBUM<>'' AND PATH IS NOT NULL AND lower(PATH) NOT LIKE '%.m4b' "
          "ORDER BY O COLLATE BINARY,ALBUM COLLATE BINARY,PATH COLLATE BINARY",-1,&s,NULL)==SQLITE_OK;
    }
    int step=SQLITE_DONE;
    while(ok && (step=sqlite3_step(s))==SQLITE_ROW){
        if(!current()){ok=0;break;}
        const char *owner=(const char*)sqlite3_column_text(s,0),*album=(const char*)sqlite3_column_text(s,1),*path=(const char*)sqlite3_column_text(s,2);
        if(!album || !path)continue;
        mdb_album_key_t k={0};k.owner_null=!owner;
        if(!owner)owner="";
        if(strlen(owner)>=sizeof k.owner || strlen(album)>=sizeof k.album)continue; /* exact key not representable; original view remains */
        snprintf(k.owner,sizeof k.owner,"%s",owner);snprintf(k.album,sizeof k.album,"%s",album);
        if(!nr || !rc_key_equal(&rows[nr-1].key,&k)){
            if(nr==rcap){size_t nc=rcap?rcap*2:64;
                if(nc>RC_MAX_TRACKS){ok=0;break;}
                rc_release *p=realloc(rows,nc*sizeof *rows);if(!p){ok=0;break;}rows=p;rcap=nc;}
            rows[nr++]=(rc_release){.key=k};
        }
        rows[nr-1].count++;
        /* CUE rows or repeated physical paths need only one tag read. */
        if(nt && tracks[nt-1].release==nr-1 && !strcmp(tracks[nt-1].path,path))continue;
        size_t n=strlen(path)+1;
        if(nt>=RC_MAX_TRACKS || n>RC_PATH_BYTES-bytes){ok=0;break;}
        if(nt==tcap){size_t nc=tcap?tcap*2:128;if(nc>RC_MAX_TRACKS)nc=RC_MAX_TRACKS;
            rc_track *p=realloc(tracks,nc*sizeof *tracks);if(!p){ok=0;break;}tracks=p;tcap=nc;}
        char *p=malloc(n);if(!p){ok=0;break;}memcpy(p,path,n);bytes+=n;
        tracks[nt++]=(rc_track){p,nr-1};
    }
    if(step!=SQLITE_DONE)ok=0;
    sqlite3_finalize(s);if(d)sqlite3_close(d);
    for(size_t i=0;ok && i<nt;i++){
        enum release_kind kind;
        ok=read_type(tracks[i].path,&kind);
        if(ok)rows[tracks[i].release].kind=release_merge(rows[tracks[i].release].kind,kind);
    }
    for(size_t i=0;i<nt;i++)free(tracks[i].path);
    free(tracks);
    if(ok && current()){
        if(nr>1)qsort(rows,nr,sizeof *rows,cmp);
        result=rows;result_n=(int)nr;
    }else{free(rows);result=NULL;result_n=-1;}
    atomic_store_explicit(&done,1,memory_order_release);ui_notify(UI_WAKE_ART);return NULL;
}
int release_catalog_poll(void){
    if(!running || !atomic_load_explicit(&done,memory_order_acquire))return 0;
    pthread_join(worker,NULL);running=0;
    free(cache);cache=NULL;cache_n=-1;known=0;
    if(job_library==ipc_library_epoch() && job_media==sd_io_media_generation()){
        cache=result;cache_n=result_n;cache_library=job_library;cache_media=job_media;known=1;
    }else free(result);
    result=NULL;return 1;
}
void release_catalog_retry(void){if(known && cache_n<0)known=0;}
int release_catalog_get(const rc_release **rows){
    *rows=NULL;release_catalog_poll();
    if(known && cache_library==ipc_library_epoch() && cache_media==sd_io_media_generation()){
        *rows=cache;return cache_n;
    }
    if(running)return -2;
    if(!sd_io_allowed())return -1;
    free(cache);cache=NULL;known=0;
    job_library=ipc_library_epoch();job_media=sd_io_media_generation();
    atomic_store_explicit(&done,0,memory_order_relaxed);
    if(pthread_create(&worker,NULL,build,NULL)!=0)return -1;
    running=1;return -2;
}
