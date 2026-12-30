/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../scanner.h"
#include "../release_catalog.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <sqlite3.h>
#define ROOT SCAN_ROOT
#define DB DB_PATH
static atomic_int leases,commits,paused,entered,mounted=1,cache_calls,cache_result=1;
static int reset_cache(void){ atomic_fetch_add(&cache_calls,1); return atomic_load(&cache_result); }
static void exec_db(const char *sql){
    sqlite3 *db=NULL;assert(sqlite3_open(DB,&db)==SQLITE_OK);
    assert(sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK);sqlite3_close(db);
}
static int scalar(const char *sql){
    sqlite3 *db=NULL;sqlite3_stmt *q=NULL;
    assert(sqlite3_open(DB,&db)==SQLITE_OK);
    assert(sqlite3_prepare_v2(db,sql,-1,&q,NULL)==SQLITE_OK);
    assert(sqlite3_step(q)==SQLITE_ROW);
    int n=sqlite3_column_int(q,0);sqlite3_finalize(q);sqlite3_close(db);return n;
}
uint64_t ipc_library_epoch(void){return atomic_load(&commits);}
uint64_t sd_io_generation(void){return 1;}
int sd_io_allowed(void){return atomic_load(&mounted);}
int sd_io_begin(void){atomic_fetch_add(&leases,1);return 1;}
void sd_io_end(void){assert(atomic_fetch_sub(&leases,1)==1);}
uint64_t sd_io_media_generation(void){return 1;}
void sd_io_check_media(void){if(atomic_load(&paused)){atomic_store(&entered,1);while(atomic_load(&paused))usleep(1000);}}
void ipc_note_library_commit(void){atomic_fetch_add(&commits,1);}
/* Host-only mount evidence wrapper; the production scanner guard is unchanged. */
int __real_stat(const char*,struct stat*);
int __wrap_stat(const char *path,struct stat *st){int rc=__real_stat(path,st);if(!rc&&atomic_load(&mounted)&&!strcmp(path,ROOT))st->st_dev^=1;return rc;}
static void wait_scan(void){
    for(int i=0;i<10000;i++){if(!scanner_active()&&!atomic_load(&leases)){assert(scanner_take_finished());return;}usleep(1000);}
    assert(!"scan timed out");
}
static void le(FILE *f,unsigned v,int n){for(int i=0;i<n;i++)fputc((int)((v>>(8*i))&255),f);}
static void write_flac(const char *path,const char **tags,unsigned count,int prefix){
    FILE *f=fopen(path,"wb");assert(f);
    if(prefix)fwrite("ID3\004\0\0\0\0\0\001\0",1,11,f);
    unsigned bytes=8;
    for(unsigned i=0;i<count;i++)bytes+=4+(unsigned)strlen(tags[i]);
    fwrite("fLaC",1,4,f);fputc(0,f);fputc(0,f);fputc(0,f);fputc(34,f);
    for(int i=0;i<34;i++)fputc(0,f);
    fputc(0x84,f);fputc((int)(bytes>>16),f);fputc((int)(bytes>>8),f);fputc((int)bytes,f);
    le(f,0,4);le(f,count,4);
    for(unsigned i=0;i<count;i++){le(f,(unsigned)strlen(tags[i]),4);fwrite(tags[i],1,strlen(tags[i]),f);}
    assert(fclose(f)==0);
}
static void flac_tags(int optional){
    const char *tags[]={"TITLE=Song","ARTIST=Artist","ALBUM=Album","RELEASETYPE=album",
                        "ALBUMARTIST=Old owner","DISCNUMBER=2","TRACKNUMBER=4"};
    write_flac(ROOT "/tagged.flac",tags,optional?7:4,0);
}
static void rebuild_album(void){
    const char *tags[]={"ARTIST=Souly","ALBUM=Ich wünschte, es würd' mich kümmern","RELEASETYPE=album"};
    char path[256];
    /* First index an untagged album, then repair stale grouping fields.
     * Finally change only the release comments while keeping SONG identical. */
    for(int pass=0;pass<3;pass++){
        if(pass==2)tags[2]="RELEASETYPE=Album Live";
        for(int i=0;i<17;i++){
            snprintf(path,sizeof path,ROOT "/%02d - ü's.FLAC",i);
            write_flac(path,tags,pass?3:2,pass && i%2);
        }
        assert(scanner_start_rebuild(reset_cache)==0);wait_scan();
        assert(scanner_take_committed()&SCAN_COMMITTED_REBUILD);
        assert(scalar("SELECT count(*) FROM SONG WHERE ARTIST='Souly'")==17);
        release_catalog_request_refresh();
        release_catalog_service_refresh();
        const rc_release *rows=NULL;
        int n=-2;
        for(int i=0;i<5000&&n==-2;i++){usleep(1000);n=release_catalog_get(&rows);}
        assert(n==1 && rows->count==17 && !rows->unreadable);
        assert(!strcmp(rows->key.album,tags[1]+6) && !strcmp(rows->key.owner,"Souly"));
        assert(rc_matches(rows,pass?RELEASE_ALBUM:RELEASE_UNKNOWN));
        assert(rows->untagged==(pass?0:17));
        if(!pass)exec_db("UPDATE SONG SET ARTIST='Stale', ALBUM='Stale'");
    }
    for(int i=0;i<17;i++){
        snprintf(path,sizeof path,ROOT "/%02d - ü's.FLAC",i);
        assert(unlink(path)==0);
    }
    unlink(RC_CACHE_PATH);
}
static int inspect_tags(int expected,int old_id){
    sqlite3 *db=NULL;sqlite3_stmt *q=NULL;
    assert(sqlite3_open(DB,&db)==SQLITE_OK);
    assert(sqlite3_prepare_v2(db,"SELECT ID,ALBUM_ARTIST,DISC,TRACK,TITLE,ARTIST,ALBUM FROM SONG WHERE PATH=?",-1,&q,NULL)==SQLITE_OK);
    sqlite3_bind_text(q,1,ROOT "/tagged.flac",-1,SQLITE_STATIC);
    assert(sqlite3_step(q)==SQLITE_ROW);
    int id=sqlite3_column_int(q,0);assert(id>0&&(!old_id||id==old_id));
    if(expected){
        assert(!strcmp((const char*)sqlite3_column_text(q,1),"Old owner"));
        assert(sqlite3_column_int(q,2)==2&&sqlite3_column_int(q,3)==4);
    }else{
        assert(sqlite3_column_type(q,1)==SQLITE_NULL);
        assert(sqlite3_column_int(q,2)==0&&sqlite3_column_int(q,3)==0);
    }
    assert(!strcmp((const char*)sqlite3_column_text(q,4),"Song"));
    assert(!strcmp((const char*)sqlite3_column_text(q,5),"Artist"));
    assert(!strcmp((const char*)sqlite3_column_text(q,6),"Album"));
    sqlite3_finalize(q);sqlite3_close(db);return id;
}
int main(void){
    assert(mkdir(ROOT,0700)==0);assert(access(DB,F_OK)!=0);
    FILE *f=fopen(ROOT "/test.wav","wb");assert(f);
    fwrite("RIFF",1,4,f);le(f,36+160,4);fwrite("WAVEfmt ",1,8,f);le(f,16,4);le(f,1,2);le(f,1,2);
    le(f,8000,4);le(f,16000,4);le(f,2,2);le(f,16,2);fwrite("data",1,4,f);le(f,160,4);for(int i=0;i<160;i++)fputc(0,f);fclose(f);
    assert(scanner_start()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_COMMITTED);assert(scanner_take_committed()==SCAN_COMMITTED);
    assert(scanner_start_manual()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_COMMITTED);
    /* Later automatic start cannot erase the earlier manual commit flag. */
    assert(scanner_start()==0);wait_scan();assert(scanner_take_committed()==(SCAN_COMMITTED|SCAN_COMMITTED_MANUAL));assert(atomic_load(&commits)==3);
    atomic_store(&mounted,0);assert(scanner_start_manual()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_NO_SD);assert(!scanner_take_committed());
    atomic_store(&mounted,1);atomic_store(&paused,1);assert(scanner_start_manual()==0);
    for(int i=0;i<3000&&!atomic_load(&entered);i++)usleep(1000);
    assert(atomic_load(&entered));assert(scanner_cancel());atomic_store(&paused,0);
    wait_scan();assert(scanner_outcome()==SCAN_OUT_CANCELLED);assert(!scanner_take_committed());assert(atomic_load(&commits)==3);
    /* A tag edit that removes optional grouping fields must not leave a
     * phantom album artist / stale track and disc on an explicit full scan. */
    flac_tags(1);assert(scanner_start()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_COMMITTED);
    int id=inspect_tags(1,0);
    flac_tags(0);assert(scanner_start()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_COMMITTED);
    inspect_tags(1,id); /* automatic scan retains optional stock metadata */
    assert(scanner_start_manual()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_COMMITTED);
    inspect_tags(0,id); /* full refresh, same song ID */
    scanner_take_committed();
    exec_db("UPDATE SONG SET ACCENT=123; CREATE TABLE USER_DATA(ID INTEGER); INSERT INTO USER_DATA VALUES(42);");
    assert(scanner_start_manual()==0);wait_scan();scanner_take_committed();
    assert(scalar("SELECT min(ACCENT) FROM SONG")==123);
    assert(scanner_start_rebuild(reset_cache)==0);wait_scan();
    assert(scanner_take_committed()==(SCAN_COMMITTED|SCAN_COMMITTED_MANUAL|SCAN_COMMITTED_REBUILD));
    assert(atomic_load(&cache_calls)==1);
    assert(scalar("SELECT max(ACCENT) FROM SONG")==0);
    assert(scalar("SELECT ID FROM USER_DATA")==42);inspect_tags(0,id);
    atomic_store(&cache_result,0);
    assert(scanner_start_rebuild(reset_cache)==0);wait_scan();
    assert(scanner_take_committed()==(SCAN_COMMITTED|SCAN_COMMITTED_MANUAL|SCAN_COMMITTED_REBUILD|SCAN_REBUILD_CACHE_FAILED));
    assert(atomic_load(&cache_calls)==2);
    exec_db("UPDATE SONG SET ACCENT=321;");
    atomic_store(&entered,0);atomic_store(&paused,1);
    assert(scanner_start_rebuild(reset_cache)==0);
    for(int i=0;i<3000&&!atomic_load(&entered);i++)usleep(1000);
    assert(scanner_rebuilding()&&atomic_load(&entered)&&scanner_cancel());atomic_store(&paused,0);
    wait_scan();assert(scanner_outcome()==SCAN_OUT_CANCELLED);assert(!scanner_take_committed());
    assert(atomic_load(&cache_calls)==2&&scalar("SELECT min(ACCENT) FROM SONG")==321);
    assert(unlink(ROOT "/tagged.flac")==0);
    assert(unlink(ROOT "/test.wav")==0);
    atomic_store(&cache_result,1);
    rebuild_album();
    assert(rmdir(ROOT)==0);assert(unlink(DB)==0);
    puts("scanner: automatic, manual, coalesced commits, no-card and cancelled outcomes passed");
}
