/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_controller.h"
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static void sql(sqlite3 *d,const char *s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
typedef struct { sqlite3 *d; lqc_sample s; int leased,deny,fail,sends,releases; sqlite3 *store; int observations,replace_at; } fake;
static int acquire(void *p){fake *f=p;if(f->deny||f->leased)return 0;f->leased=1;f->observations=0;return 1;}
static void release(void *p){fake *f=p;assert(f->leased);f->leased=0;f->releases++;}
static int observe(void *p,lqc_sample *s){fake *f=p;assert(f->leased);if(++f->observations==f->replace_at)sql(f->store,"UPDATE items SET title='Restored' WHERE pos=1");*s=f->s;return 1;}
static int send(void *p,const lqc_sample *guard,const char *frame,unsigned *epoch){
    fake *f=p;assert(f->leased && !strcmp(frame,"0100001000000005") && guard->e.token==f->s.e.token);
    f->sends++;if(f->fail)return 0;
    sql(f->d,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0(PATH,TRACK,IS_CUE,IS_ISO) SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;");
    f->s.mode=0;f->s.e.transport++;*epoch=f->s.e.transport;return 1;
}
static void anchor(fake *f){
    sql(f->d,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0 VALUES(1,'/z',2,1,0),(2,'/a',0,0,0);");
    f->s=(lqc_sample){.e={.generation=1,.transport=7,.token=2,.local=1,.confirmed=1,.playing=1,.row_id=1,.track=2,.flags=1,.pos_seq=100,.position_ms=900},.path="/z",.mode=1};
}
static void started(fake *f){f->s.e.token++;f->s.e.pos_seq++;f->s.e.position_ms=100;}
static void progress(fake *f){f->s.e.pos_seq++;f->s.e.position_ms+=500;}
static size_t count(lq *q){lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK);size_t n=v.n;lq_view_free(&v);return n;}
int main(void){
    char file[]="/tmp/diskos-lqc-XXXXXX",store[]="/tmp/diskos-lqc-store-XXXXXX";
    int fd=mkstemp(file);assert(fd>=0);close(fd);fd=mkstemp(store);assert(fd>=0);close(fd);
    sqlite3 *d=0;assert(sqlite3_open(file,&d)==SQLITE_OK);
    sql(d,"CREATE TABLE SONG(ID INTEGER PRIMARY KEY,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH);"
        "CREATE TABLE CUSTOM_PLAYLIST(ID INTEGER PRIMARY KEY,PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH);"
        "CREATE TABLE CUSTOM_PLAYLIST_INDEX(LIST_ID INTEGER PRIMARY KEY,LIST_NAME,M3U_PATH);"
        "CREATE TABLE LIST_SONG_0(ID INTEGER PRIMARY KEY,PATH,TRACK,IS_CUE,IS_ISO);CREATE TABLE LIST_SONG_3(ID INTEGER PRIMARY KEY,POS_ID);"
        "INSERT INTO SONG VALUES(1,'/a','a','A','Album','Artist','',1,0,0,0,0,0,1000,'Artist',0,''),(2,'/z','z','Z','Album','Artist','',1,2,1,0,0,500,0,'Artist',1,'/m.m3u');"
        "INSERT INTO LIST_SONG_0 VALUES(1,'/z',2,1,0),(2,'/a',0,0,0);INSERT INTO LIST_SONG_3 VALUES(1,1),(2,2);"
        "INSERT INTO CUSTOM_PLAYLIST_INDEX VALUES(7,'User','');INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH) VALUES(7,'/user');");
    lq *q=0;assert(lq_open(&q,store)==LQ_OK);
    lq_song m[2]={{.path="/z",.track=2,.flags=1},{.path="/z",.track=2,.flags=1}};
    assert(lq_add(q,0,m,2,0)==LQ_OK);
    fake f={.d=d};lqc c;lqc_ops ops={acquire,release,observe,send};anchor(&f);
    assert(sqlite3_open(store,&f.store)==SQLITE_OK);
    f.replace_at=2;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_start(&c,0,0)==LQC_REFUSED && !f.sends && count(q)==2 && !f.leased);
    lqc_destroy(&c);f.replace_at=0;
    sql(f.store,"UPDATE meta SET rev=9223372036854775807");
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_start(&c,0,0)==LQC_REFUSED && !f.sends && !f.leased);
    lqc_destroy(&c);sql(f.store,"UPDATE meta SET rev=1");sqlite3_close(f.store);f.store=NULL;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);f.deny=1;
    assert(lqc_start(&c,0,0)==LQC_REFUSED && !f.sends && count(q)==2);lqc_destroy(&c);f.deny=0;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);f.fail=1;
    assert(lqc_start(&c,0,0)==LQC_REFUSED && f.sends==1 && count(q)==2 && !f.leased);lqc_destroy(&c);f.fail=0;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_start(&c,0,1000)==LQC_PENDING && !c.head_only && f.sends==2 && f.leased);
    assert(lqc_poll(&c,1250)==LQC_PENDING && count(q)==2);started(&f);
    assert(lqc_poll(&c,1500)==LQC_PENDING && count(q)==2);progress(&f);
    assert(lqc_poll(&c,2000)==LQC_PLAYING && count(q)==1 && !f.leased && c.original_mode==1 && c.original.n==2);
    assert(lqc_poll(&c,2500)==LQC_PLAYING && count(q)==1);lqc_destroy(&c);
    anchor(&f);sql(d,"DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;CREATE UNIQUE INDEX cp_key ON CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,TRACK);");
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_start(&c,0,3000)==LQC_PENDING && c.head_only && f.sends==3);started(&f);
    assert(lqc_poll(&c,3250)==LQC_PENDING);f.s.e.media++;
    assert(lqc_poll(&c,3500)==LQC_CANCELLED && count(q)==1 && !f.leased);lqc_destroy(&c);
    anchor(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_start(&c,0,4000)==LQC_PENDING);assert(lqc_poll(&c,19000)==LQC_TIMEOUT && count(q)==1);lqc_destroy(&c);
    anchor(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_start(&c,0,20000)==LQC_PENDING && c.head_only);started(&f);
    assert(lqc_poll(&c,20250)==LQC_PENDING);progress(&f);
    sqlite3 *lock=0;assert(sqlite3_open(store,&lock)==SQLITE_OK);sql(lock,"BEGIN IMMEDIATE");
    int sends=f.sends;assert(lqc_poll(&c,20750)==LQC_SAVE_FAILED && count(q)==1 && !f.leased);
    sql(lock,"ROLLBACK");sqlite3_close(lock);
    assert(lqc_retry_save(&c)==LQC_PLAYING && count(q)==0 && f.sends==sends);lqc_destroy(&c);
    lq_close(q);sqlite3_close(d);unlink(file);unlink(store);puts("local queue controller tests passed");return 0;
}
