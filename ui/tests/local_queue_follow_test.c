/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_controller.h"
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef struct {sqlite3 *db;lqc_sample s;int held,sends,releases;} fake;
static void sql(sqlite3 *d,const char *s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
static int acquire(void *v){fake *f=v;if(f->held)return 0;return f->held=1;}
static void release(void *v){fake *f=v;assert(f->held);f->held=0;f->releases++;}
static int observe(void *v,lqc_sample *s){fake *f=v;assert(f->held);*s=f->s;return 1;}
static int send(void *v,const lqc_sample *s,const char *frame,unsigned *epoch){
    fake *f=v;assert(f->held && s->e.token==f->s.e.token && !strcmp(frame,LQC_PLAY_FRAME));f->sends++;
    sql(f->db,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0(PATH,TRACK,IS_CUE,IS_ISO) SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;");
    f->s.mode=0;*epoch=++f->s.e.transport;return 1;
}
static void reset(fake *f,lq *q){
    lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK);
    if(v.n){assert(lq_clear(q,v.revision)==LQ_OK);v.revision++;}
    lq_song songs[3]={{.path="/x"},{.path="/x"},{.path="/y"}};
    assert(lq_add(q,v.revision,songs,3,0)==LQ_OK);lq_view_free(&v);
    sql(f->db,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0 VALUES(1,'/a',0,0,0),(2,'/b',0,0,0),(3,'/c',0,0,0);DELETE FROM LIST_SONG_3;INSERT INTO LIST_SONG_3 VALUES(1,1),(2,3),(3,2);");
    f->s=(lqc_sample){.e={.generation=1,.transport=8,.token=10,.library=5,.media=2,.local=1,.confirmed=1,.playing=1,.row_id=1,.pos_seq=100,.path_seq=90,.position_ms=500},.path="/a",.mode=1};
}
static void arrive(fake *f,int row,const char *path){
    f->s.e.row_id=row;f->s.e.token++;f->s.e.path_seq=++f->s.e.pos_seq;f->s.e.position_ms=0;
    snprintf(f->s.path,sizeof f->s.path,"%s",path);
}
static void progress(fake *f){f->s.e.pos_seq++;f->s.e.position_ms+=250;}
static size_t count(lq *q){lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK);size_t n=v.n;lq_view_free(&v);return n;}
static void confirmed(lqc *c,fake *f,unsigned now,int row,const char *path,int want){
    arrive(f,row,path);
    assert(lqc_poll(c,now)==LQC_PENDING); /* stale/reset position is not proof */
    progress(f);assert(lqc_poll(c,now+250)==LQC_PENDING);
    progress(f);assert(lqc_poll(c,now+500)==want);
}
int main(void){
    char db[]="/tmp/lq-follow-db-XXXXXX",store[]="/tmp/lq-follow-store-XXXXXX";
    int fd=mkstemp(db);assert(fd>=0);close(fd);fd=mkstemp(store);assert(fd>=0);close(fd);
    fake f={0};assert(sqlite3_open(db,&f.db)==SQLITE_OK);
    sql(f.db,"CREATE TABLE SONG(ID INTEGER PRIMARY KEY,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH);"
      "CREATE TABLE CUSTOM_PLAYLIST(ID INTEGER PRIMARY KEY,PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH);"
      "CREATE TABLE CUSTOM_PLAYLIST_INDEX(LIST_ID INTEGER PRIMARY KEY,LIST_NAME,M3U_PATH);"
      "CREATE TABLE LIST_SONG_0(ID INTEGER PRIMARY KEY,PATH,TRACK,IS_CUE,IS_ISO);CREATE TABLE LIST_SONG_3(ID INTEGER PRIMARY KEY,POS_ID);"
      "INSERT INTO SONG(ID,PATH,TRACK,IS_CUE,IS_ISO,DURATION) VALUES(1,'/a',0,0,0,5000),(2,'/b',0,0,0,5000),(3,'/c',0,0,0,5000),(4,'/x',0,0,0,5000),(5,'/y',0,0,0,5000);");
    lq *q=0;assert(lq_open(&q,store)==LQ_OK);lqc c;lqc_ops ops={acquire,release,observe,send};
    reset(&f,q);assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && f.sends==1 && f.held);
    assert(c.plan.n==5 && c.original.base[c.original.order[1]].id==3);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);assert(count(q)==2 && f.held);
    assert(lqc_poll(&c,60000)==LQC_PLAYING && count(q)==2); /* no inter-track timeout */
    confirmed(&c,&f,61000,2,"/x",LQC_PLAYING);assert(count(q)==1 && f.held);
    confirmed(&c,&f,62000,3,"/y",LQC_DRAINED);assert(count(q)==0 && !f.held && f.sends==1);
    sqlite3_stmt *s=0;assert(sqlite3_prepare_v2(f.db,"SELECT group_concat(PATH,',') FROM (SELECT PATH FROM LIST_SONG_0 ORDER BY ID)",-1,&s,0)==SQLITE_OK);
    assert(sqlite3_step(s)==SQLITE_ROW && !strcmp((const char*)sqlite3_column_text(s,0),"/x,/x,/y,/c,/b"));sqlite3_finalize(s);lqc_destroy(&c);
    reset(&f,q);assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);arrive(&f,3,"/y");progress(&f);
    assert(lqc_poll(&c,2500)==LQC_CANCELLED && count(q)==2 && !f.held);lqc_destroy(&c);
    reset(&f,q);assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);f.s.mode=1;
    assert(lqc_poll(&c,2500)==LQC_CANCELLED && count(q)==2 && !f.held);lqc_destroy(&c);
    reset(&f,q);assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK);
    assert(lq_move(q,v.revision,v.items[1].occurrence,0)==LQ_OK);lq_view_free(&v);
    confirmed(&c,&f,2500,2,"/x",LQC_SAVE_FAILED);assert(count(q)==2 && !f.held);
    assert(lqc_retry_save(&c)==LQC_SAVE_FAILED && count(q)==2);lqc_destroy(&c);
    reset(&f,q);sql(f.db,"DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;CREATE UNIQUE INDEX cp_key ON CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,TRACK);");
    int sends=f.sends;assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_REFUSED && f.sends==sends && count(q)==3 && !f.held);lqc_destroy(&c);
    /* Explicitly qualified fake adapter can now stage a manual window
     * without losing the second duplicate or the shuffled original tail. */
    reset(&f,q);sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && f.sends==sends+1 && c.window_count==1 && c.plan.n==5);
    assert(lqc_enable_segments(&c)==LQ_INVALID);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    assert(c.index==1 && c.plan.rows[1].occurrence!=c.plan.rows[0].occurrence && c.plan.rows[1].manual);
    assert(count(q)==2 && f.held && c.original.base[c.original.order[1]].id==3);
    assert(lqc_poll(&c,30000)==LQC_WINDOW_WAIT && f.sends==sends+1 && count(q)==2);
    lqc_cancel(&c);assert(c.status==LQC_CANCELLED && !f.held);lqc_destroy(&c);
    /* A full copy on an unrestricted schema is still one dispatch. */
    reset(&f,q);sql(f.db,"DROP INDEX cp_key");sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.window_count==5);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
    confirmed(&c,&f,2500,2,"/x",LQC_PLAYING);
    confirmed(&c,&f,3500,3,"/y",LQC_DRAINED);
    assert(!f.held && count(q)==0 && f.sends==sends+1);lqc_destroy(&c);
    /* A unique manual prefix may fit even though the combined stock tail
     * cannot retain order. Do not report drained when that tail is absent. */
    reset(&f,q);lq_view single={0};assert(lq_snapshot(q,&single)==LQ_OK);
    assert(lq_clear(q,single.revision)==LQ_OK);lq_song one={.path="/c"};
    assert(lq_add(q,single.revision+1,&one,1,0)==LQ_OK);lq_view_free(&single);
    sql(f.db,"DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;CREATE UNIQUE INDEX cp_key ON CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,TRACK);");
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.window_count==1 && c.plan.n==3);
    confirmed(&c,&f,1500,1,"/c",LQC_WINDOW_WAIT);
    assert(!count(q) && f.held && c.index==1 && !c.plan.rows[1].manual);
    lqc_cancel(&c);lqc_destroy(&c);
    lq_close(q);sqlite3_close(f.db);unlink(db);unlink(store);puts("full-plan and initial segment continuation tests passed");return 0;
}
