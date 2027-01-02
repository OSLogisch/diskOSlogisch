/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_runner.h"
#include "../local_queue_lease.h"
#include "../local_queue_stock_order.h"
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef struct {sqlite3 *db;lqc_sample s;int held,sends,releases,ended;
    rsg_gate gate;lql_lease lease;
    int intent,retire_count,retire_status,wire,fail_wire,idle;
    int modern,handbacks,fail_handback,source_ids,handback_intent;
    unsigned fence_calls,fence_deny,observations;
    unsigned wire_gen,wire_before,wire_after;uint64_t wire_token;
} fake;
static void sql(sqlite3 *d,const char *s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
static int acquire(void *v){fake *f=v;if(f->held)return 0;return f->held=1;}
static void release(void *v){fake *f=v;assert(f->held);f->held=0;f->releases++;}
static int observe(void *v,lqc_sample *s){fake *f=v;assert(f->held);f->observations++;*s=f->s;return 1;}
static int send(void *v,const lqc_sample *s,const char *frame,unsigned *epoch){
    fake *f=v;assert(f->held && s->e.token==f->s.e.token && !strcmp(frame,LQC_PLAY_FRAME));f->sends++;
    if(f->modern){
        /* Execute the full stock projection and CASE sort, not a simplified
         * four-column query. Capture it in a temporary table exactly once. */
        sqlite3_stmt *copy=NULL;
        sql(f->db,"DELETE FROM LIST_SONG_0;DROP TABLE IF EXISTS temp.copied;");
        assert(sqlite3_prepare_v2(f->db,"CREATE TEMP TABLE copied AS " LQSO_QUERY,-1,&copy,NULL)==SQLITE_OK);
        assert(sqlite3_bind_int(copy,1,5)==SQLITE_OK && sqlite3_bind_int(copy,2,-1000)==SQLITE_OK);
        assert(sqlite3_step(copy)==SQLITE_DONE);sqlite3_finalize(copy);
        if(f->source_ids)sql(f->db,"INSERT INTO LIST_SONG_0(PATH,TRACK,IS_CUE,IS_ISO,POS_ID,SONG_TYPE) SELECT PATH,TRACK,IS_CUE,IS_ISO,ID,5 FROM copied ORDER BY rowid;DROP TABLE temp.copied;");
        else sql(f->db,"INSERT INTO LIST_SONG_0(PATH,TRACK,IS_CUE,IS_ISO) SELECT PATH,TRACK,IS_CUE,IS_ISO FROM copied ORDER BY rowid;DROP TABLE temp.copied;");
    }else sql(f->db,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0(PATH,TRACK,IS_CUE,IS_ISO) SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;");
    f->s.mode=0;f->ended=0;*epoch=++f->s.e.transport;return 1;
}
static int copy_next(void *v,const lqc_sample *s,unsigned *epoch){
    fake *f=v;assert(f->held && s->e.token==f->s.e.token);
    f->sends++;*epoch=++f->s.e.transport;return 1;
}
static int copy_pause(void *v,const lqc_sample *s){
    fake *f=v;assert(f->held && s->e.token==f->s.e.token);
    f->s.e.playing=0;f->s.e.transport++;return 1;
}
static int lease_acquire(void *v){
    fake *f=v;if(!lql_lease_claim(&f->lease,&f->gate,1))return 0;
    assert(acquire(v));return 1;
}
static int lease_send(void *v,const lqc_sample *s,int intent,unsigned *epoch){
    fake *f=v;f->intent=intent;
    assert(lql_lease_attempt(&f->lease,1));
    if(f->fail_wire){f->sends++;return 0;}
    return send(v,s,LQC_PLAY_FRAME,epoch);
}
static void lease_retire(void *v,int status,int wire,unsigned gen,unsigned before,unsigned after,uint64_t token){
    fake *f=v;assert(f->held);f->retire_count++;f->retire_status=status;f->wire=wire;
    f->wire_gen=gen;f->wire_before=before;f->wire_after=after;f->wire_token=token;
    assert(lql_lease_retire(&f->lease));
}
static int ended(void *v,const lqc_sample *s){fake *f=v;return f->held && f->ended && !s->e.playing;}
static int idle_next(void *v,const lqc_sample *s){fake *f=v;return f->held && f->idle && s->e.playing;}
static int handback(void *v,const lqc_sample *s,int intent){
    fake *f=v;assert(f->held && f->ended && !s->e.playing);f->handbacks++;f->handback_intent=intent;
    return !f->fail_handback;
}
static int worker_fence(void *v,const lqc_sample *s){
    fake *f=v;return f->held && s->e.transport==f->s.e.transport &&
        ++f->fence_calls<f->fence_deny;
}
static void reset(fake *f,lq *q){
    f->ended=0;f->idle=0;
    lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK);
    if(v.n){assert(lq_clear(q,v.revision)==LQ_OK);v.revision++;}
    lq_song songs[3]={{.path="/x"},{.path="/x"},{.path="/y"}};
    assert(lq_add(q,v.revision,songs,3,0)==LQ_OK);lq_view_free(&v);
    sql(f->db,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0(ID,PATH,TRACK,IS_CUE,IS_ISO) VALUES(1,'/a',0,0,0),(2,'/b',0,0,0),(3,'/c',0,0,0);DELETE FROM LIST_SONG_3;INSERT INTO LIST_SONG_3 VALUES(1,1),(2,3),(3,2);");
    f->s=(lqc_sample){.e={.generation=1,.transport=8,.token=10,.library=5,.media=2,.local=1,.confirmed=1,.playing=1,.row_id=1,.pos_seq=100,.path_seq=90,.position_ms=500},.path="/a",.mode=1};
}
static void arrive(fake *f,int row,const char *path){
    f->s.e.playing=1;f->s.e.row_id=row;f->s.e.token++;f->s.e.path_seq=++f->s.e.pos_seq;f->s.e.position_ms=0;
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
typedef struct {int phase;uint64_t serial;lqc *c;} scheduled;
static int schedule(void *v,int phase,uint64_t serial,lqc *c){
    scheduled *s=v;assert(!s->phase);*s=(scheduled){phase,serial,c};return 1;
}
static void complete(lqr *r,scheduled *s,unsigned now){
    int phase=s->phase;uint64_t serial=s->serial;assert(phase);
    lqr_work(s->c,phase);s->phase=0;assert(lqr_complete(r,phase,serial,now));
    assert(!lqr_complete(r,phase,serial,now));
}
static void next_window(lqr *r,scheduled *s,fake *f,unsigned now){
    f->s.e.playing=0;f->ended=1;
    assert(lqr_continue(r) && r->pending==LQR_CONTINUE);
    complete(r,s,now);assert(r->controller->status==LQC_PENDING);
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
    /* Exact positive image track numbers survive duplicate paths and native
     * format flags; same path alone cannot confirm another subtrack. */
    lq_view img_edit={0};reset(&f,q);
    sql(f.db,"INSERT INTO SONG(ID,PATH,TRACK,IS_CUE,IS_ISO,OFFSET,DURATION) VALUES(2001,'/image.flac',1,1,0,0,5000),(2002,'/image.flac',2,1,0,5000,5000),(2003,'/disc.iso',3,0,1,10000,5000)");
    assert(lq_snapshot(q,&img_edit)==LQ_OK);assert(lq_clear(q,img_edit.revision)==LQ_OK);lq_view_free(&img_edit);
    lq_song images[3]={{.path="/image.flac",.track=1,.flags=1},{.path="/image.flac",.track=2,.flags=1},{.path="/disc.iso",.track=3,.flags=2}};
    assert(lq_snapshot(q,&img_edit)==LQ_OK);assert(lq_add(q,img_edit.revision,images,3,0)==LQ_OK);lq_view_free(&img_edit);
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_start_full(&c,0,1000)==LQC_PENDING);
    f.s.e.track=0;f.s.e.flags=1;arrive(&f,1,"/image.flac");progress(&f);
    f.s.e.confirmed=0;assert(lqc_poll(&c,1500)==LQC_PENDING && count(q)==3);
    f.s.e.confirmed=1;f.s.e.track=1;progress(&f);assert(lqc_poll(&c,1750)==LQC_PENDING);
    progress(&f);assert(lqc_poll(&c,2000)==LQC_PLAYING && count(q)==2);
    f.s.e.track=2;confirmed(&c,&f,2500,2,"/image.flac",LQC_PLAYING);
    f.s.e.track=3;f.s.e.flags=2;confirmed(&c,&f,3500,3,"/disc.iso",LQC_DRAINED);
    assert(!count(q));lqc_destroy(&c);
    /* Native Next inside the already copied list does not rebuild it
     * or consume the next entry until fresh stock playback is verified. */
    reset(&f,q);int copy_sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);f.s.duration_ms=5000;
    assert(lqc_copy_next(&c,2250,copy_next) && c.status==LQC_PENDING && count(q)==2);
    assert(!lqc_copy_next(&c,2251,copy_next) && f.sends==copy_sends+2);
    confirmed(&c,&f,2500,2,"/x",LQC_PLAYING);assert(count(q)==1);
    assert(lqc_copy_next(&c,3250,copy_next));
    confirmed(&c,&f,3500,3,"/y",LQC_DRAINED);assert(!count(q) && f.sends==copy_sends+3);
    lqc_destroy(&c);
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
    /* Optional mode handback: the copied shuffled tail remains sequential
     * until its final row is confirmed and a separate end is proved. */
    reset(&f,q);sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);
    assert(lqc_enable_tail_end(&c)==LQ_INVALID);
    assert(lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK &&
           lqc_enable_tail_end(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.window_count==5);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
    confirmed(&c,&f,2500,2,"/x",LQC_PLAYING);
    confirmed(&c,&f,3500,3,"/y",LQC_TAIL_WAIT);
    assert(!count(q) && f.held && c.tail_row==5);
    arrive(&f,4,"/c");progress(&f);
    assert(lqc_poll_begin(&c,5000)==LQC_TAIL_WAIT); /* no worker on intermediate tail */
    progress(&f);assert(lqc_poll(&c,5500)==LQC_TAIL_WAIT);
    confirmed(&c,&f,6000,5,"/b",LQC_WINDOW_WAIT);
    f.s.e.playing=0;assert(lqc_continue_begin(&c)==LQC_WINDOW_WAIT);
    f.ended=1;assert(lqc_continue_begin(&c)==LQC_CONTINUING);
    assert(lqc_continue_worker(&c)==LQC_CONTINUED);
    assert(lqc_continue_dispatch(&c,7500)==LQC_TAIL_ENDED);
    assert(!f.held && !count(q) && f.sends==sends+1);lqc_destroy(&c);
    /* The same path cannot masquerade as the final copied row. An
     * intervening user transport cancels without mode-handback signal. */
    reset(&f,q);sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_tail_end(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
    confirmed(&c,&f,2500,2,"/x",LQC_PLAYING);
    confirmed(&c,&f,3500,3,"/y",LQC_TAIL_WAIT);
    arrive(&f,4,"/b");progress(&f);
    assert(lqc_poll(&c,5000)==LQC_TAIL_WAIT);
    f.s.e.transport++;
    assert(lqc_poll(&c,5500)==LQC_CANCELLED && !f.held && f.sends==sends+1);lqc_destroy(&c);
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
    /* Simulated independent natural-end oracle. All five occurrences,
     * including the two equal paths and shuffled original tail, stay ordered. */
    reset(&f,q);sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK);
    assert(lqc_set_window_end(&c,ended)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    lqr r;scheduled sched={0};lqr_init(&r,&c,schedule,&sched);
    assert(!lqr_continue(&r));f.s.e.playing=0;assert(!lqr_continue(&r)); /* pause is not end */
    assert(count(q)==2 && f.sends==sends+1);
    next_window(&r,&sched,&f,3000);
    assert(c.window_first==1 && c.window_count>=1);
    int row=1;size_t offset=c.window_first;
    confirmed(&c,&f,3500,row,"/x",c.window_count==1?LQC_WINDOW_WAIT:LQC_PLAYING);
    assert(count(q)==1);
    if(c.status==LQC_WINDOW_WAIT){next_window(&r,&sched,&f,4500);row=1;offset=c.window_first;}else row++;
    assert(offset+(size_t)row-1==2);
    confirmed(&c,&f,5000,row,"/y",
        c.index+1==c.window_first+c.window_count?LQC_WINDOW_WAIT:LQC_PLAYING);
    assert(!count(q));
    if(c.status!=LQC_DRAINED){
        if(c.status==LQC_WINDOW_WAIT){next_window(&r,&sched,&f,6000);row=1;}else row++;
        confirmed(&c,&f,6500,row,"/c",c.window_first+c.window_count==c.plan.n?LQC_DRAINED:LQC_WINDOW_WAIT);
    }
    if(c.status==LQC_WINDOW_WAIT){
        next_window(&r,&sched,&f,7500);
        confirmed(&c,&f,8000,1,"/b",LQC_DRAINED);
    }
    assert(c.status==LQC_DRAINED && !f.held && !count(q));lqc_destroy(&c);
    /* A changed durable suffix cannot be staged; proof disappearing after
     * staging cannot cause a send. Neither case consumes another item. */
    for(int changed=0;changed<3;changed++){
        reset(&f,q);sends=f.sends;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
        f.s.e.playing=0;f.ended=1;
        if(changed==2){
            f.s.e.transport++;
            assert(lqc_continue_begin(&c)==LQC_CANCELLED && !f.held && count(q)==2 && f.sends==sends+1);
            lqc_destroy(&c);continue;
        }
        assert(lqc_continue_begin(&c)==LQC_CONTINUING);
        if(changed){lq_view edit={0};assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_move(q,edit.revision,edit.items[1].occurrence,0)==LQ_OK);lq_view_free(&edit);}
        assert(lqc_continue_worker(&c)==(changed?LQC_PREPARE_FAILED:LQC_CONTINUED));
        f.ended=0;
        assert(lqc_continue_dispatch(&c,3000)==(changed?LQC_REFUSED:LQC_CANCELLED));
        assert(count(q)==2 && f.sends==sends+1 && !f.held);lqc_destroy(&c);
    }
    /* Final copied window contains the last manual and original tail.
     * A verified manual start alone cannot claim that the tail resumed. */
    reset(&f,q);lq_view sorted={0};assert(lq_snapshot(q,&sorted)==LQ_OK);
    assert(lq_clear(q,sorted.revision)==LQ_OK);
    lq_song pair[2]={{.path="/x"},{.path="/a"}};
    assert(lq_add(q,sorted.revision+1,pair,2,0)==LQ_OK);lq_view_free(&sorted);
    sql(f.db,"DELETE FROM LIST_SONG_3;INSERT INTO LIST_SONG_3 VALUES(1,1),(2,2),(3,3);");
    sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.window_count==1);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);next_window(&r,&sched,&f,3000);
    assert(c.window_first==1 && c.window_count==3);
    confirmed(&c,&f,3500,1,"/a",LQC_PLAYING);
    assert(!count(q) && f.held);
    confirmed(&c,&f,4500,2,"/b",LQC_DRAINED);
    assert(!count(q) && !f.held && f.sends==sends+2);lqc_destroy(&c);
    /* Opt-in dynamic windows: change the saved queue after a confirmed
     * start, without rewriting the still-playing stock list. Keep the
     * captured shuffled tail, even after clearing all pending entries. */
    reset(&f,q);sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);
    assert(lqc_enable_dynamic(&c)==LQ_INVALID);
    assert(lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.window_count==1);
    assert(!lqc_window_editable(&c));
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    assert(lqc_window_editable(&c));
    lq_view edit={0};assert(lq_snapshot(q,&edit)==LQ_OK);
    int64_t remaining_x=edit.items[0].occurrence;
    assert(lq_move(q,edit.revision,edit.items[1].occurrence,0)==LQ_OK);
    lq_song added={.path="/a"};
    assert(lq_add(q,edit.revision+1,&added,1,0)==LQ_OK);lq_view_free(&edit);
    assert(f.sends==sends+1 && count(q)==3);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    f.s.e.playing=0;assert(!lqr_continue(&r)); /* pause alone */
    assert(lqr_editable(&r));
    f.ended=1;assert(lqr_continue(&r) && !lqr_editable(&r));
    complete(&r,&sched,3000);assert(c.status==LQC_PENDING && !lqr_editable(&r));
    assert(c.window_count==1 && c.plan.n==5 && c.view.items[1].occurrence==remaining_x);
    confirmed(&c,&f,3500,1,"/y",LQC_WINDOW_WAIT);
    assert(count(q)==2);
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
    next_window(&r,&sched,&f,4500);
    assert(!c.view.n && c.plan.n==2 && !c.plan.rows[0].manual);
    assert(c.original.base[c.plan.rows[0].index].id==3);
    confirmed(&c,&f,5000,1,"/c",c.window_count==c.plan.n?LQC_DRAINED:LQC_WINDOW_WAIT);
    if(c.status==LQC_WINDOW_WAIT){next_window(&r,&sched,&f,6000);confirmed(&c,&f,6500,1,"/b",LQC_DRAINED);}
    assert(!count(q) && !f.held);lqc_destroy(&c);
    /* Last original row: no remaining stock tail. After the final manual
     * start the adapter can accept a newly added entry at the next end,
     * then drain without another command when nothing remains. */
    reset(&f,q);sends=f.sends;
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);
    assert(lq_add(q,edit.revision+1,&added,1,0)==LQ_OK);lq_view_free(&edit);
    f.s.mode=0;f.s.e.row_id=3;strcpy(f.s.path,"/c");
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.plan.n==1);
    confirmed(&c,&f,1500,1,"/a",LQC_WINDOW_WAIT);
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_add(q,edit.revision,&added,1,0)==LQ_OK);lq_view_free(&edit);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);next_window(&r,&sched,&f,3000);
    confirmed(&c,&f,3500,1,"/a",LQC_WINDOW_WAIT);
    f.s.e.playing=0;f.ended=1;
    assert(lqr_continue(&r));complete(&r,&sched,4500);
    assert(c.status==LQC_DRAINED && !f.held && !count(q) && f.sends==sends+2);lqc_destroy(&c);
    /* Spotify-style pause/resume and seek retain the acknowledged dynamic
     * checkpoint. A hard transport action cannot impersonate soft intent. */
    for(int hard=0;hard<2;hard++){
        reset(&f,q);sends=f.sends;
        f.s.soft_valid=1;f.s.soft_epoch=20;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
        f.s.e.playing=0;f.s.e.transport++;f.s.soft_epoch++;
        assert(lqc_continue_begin(&c)==LQC_WINDOW_WAIT && c.held && count(q)==2);
        f.s.e.playing=1;f.s.e.transport+=2;f.s.soft_epoch+=hard?1:2;
        f.s.duration_ms=10000;f.s.e.position_ms=5000;f.s.e.pos_seq++;f.idle=1;
        lqc_sample resumed=f.s;
        if(hard){
            assert(lqc_continue_next_begin(&c,&resumed)==LQC_CANCELLED && !f.held);
        }else{
            assert(lqc_continue_next_begin(&c,&resumed)==LQC_CONTINUING);
            assert(lqc_continue_worker(&c)==LQC_CONTINUED);
            assert(lqc_continue_dispatch(&c,3000)==LQC_PENDING && f.sends==sends+2);
        }
        assert(count(q)==2);lqc_destroy(&c);
    }
    /* Active dynamic Next: skip the acknowledged currently playing song,
     * respect edits, and do not wait for or fake an end-of-list event. */
    reset(&f,q);sends=f.sends;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);
    assert(lqc_set_window_next(&c,idle_next)==LQ_INVALID);
    assert(lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK &&
        lqc_enable_dynamic(&c)==LQ_OK && lqc_set_window_next(&c,idle_next)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    f.s.duration_ms=10000;lqc_sample request=f.s;
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    assert(!lqr_window_next(&r,&request) && c.status==LQC_WINDOW_WAIT && f.sends==sends+1);
    f.idle=1;
    assert(lq_snapshot(q,&edit)==LQ_OK);
    assert(lq_move(q,edit.revision,edit.items[1].occurrence,0)==LQ_OK);lq_view_free(&edit);
    assert(lqr_window_next(&r,&request) && r.pending==LQR_CONTINUE);
    assert(!lqr_window_next(&r,&request));
    complete(&r,&sched,3000);
    assert(c.status==LQC_PENDING && c.wire_intent==LQC_INTENT_NEXT && f.sends==sends+2);
    confirmed(&c,&f,3500,1,"/y",LQC_WINDOW_WAIT);
    assert(count(q)==1 && c.original.base[c.plan.rows[c.view.n].index].id==3);
    request=f.s;
    assert(lqr_window_next(&r,&request));f.idle=0; /* proof lost after admission */
    complete(&r,&sched,4500);
    assert(c.status==LQC_CANCELLED && count(q)==1 && f.sends==sends+2 && !f.held);
    lqc_destroy(&c);
    /* Active Next from final manual track with no remaining rows retires
     * without a second command; the owner may decide its own fallback. */
    reset(&f,q);sends=f.sends;
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);
    assert(lq_add(q,edit.revision+1,&added,1,0)==LQ_OK);lq_view_free(&edit);
    f.s.mode=0;f.s.e.row_id=3;strcpy(f.s.path,"/c");
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
        lqc_set_window_next(&c,idle_next)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/a",LQC_WINDOW_WAIT);
    f.s.duration_ms=10000;f.idle=1;request=f.s;
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    assert(lqr_window_next(&r,&request));complete(&r,&sched,3000);
    assert(c.status==LQC_NO_TARGET && f.sends==sends+1 && !f.held && !count(q));lqc_destroy(&c);
    /* Qualified adapter contract: retire must preserve a possibly consumed
     * slot across controller destruction, including an ambiguous send.
     * This fake proof is independent of the controller ACK by construction. */
    reset(&f,q);lqc_ops qualified={lease_acquire,release,observe,send};
    assert(lqc_init(&c,q,db,&qualified,&f)==LQ_OK);
    assert(lqc_set_transport(&c,lease_send,lease_retire)==LQ_OK);
    f.fail_wire=1;
    assert(lqc_start(&c,0,1000)==LQC_REFUSED && f.intent==LQC_INTENT_NEXT);
    assert(f.retire_count==1 && f.retire_status==LQC_REFUSED && f.wire==LQC_WIRE_ATTEMPTED);
    assert(f.wire_gen==1 && f.wire_before==8 && f.wire_token==10 && !f.wire_after);
    unsigned ticket=f.lease.ticket;uint64_t serial=f.lease.serial;
    lqc_destroy(&c);assert(f.retire_count==1 && rsg_held(&f.gate,ticket));
    assert(!lql_lease_claim(&f.lease,&f.gate,1));
    assert(lql_lease_prove_released(&f.lease,ticket,serial,1));
    f.fail_wire=0;
    reset(&f,q);
    assert(lqc_init(&c,q,db,&qualified,&f)==LQ_OK && lqc_set_transport(&c,lease_send,lease_retire)==LQ_OK);
    assert(lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && f.intent==LQC_INTENT_NEXT);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    serial=f.lease.serial;
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);next_window(&r,&sched,&f,3000);
    assert(f.intent==LQC_INTENT_END && f.lease.serial>serial);
    lqc_cancel(&c);assert(f.retire_count==2 && f.wire==LQC_WIRE_ACCEPTED &&
        f.retire_status==LQC_CANCELLED && f.wire_after!=f.wire_before);
    ticket=f.lease.ticket;lqc_destroy(&c);
    assert(!lql_lease_prove_released(&f.lease,ticket,serial,1));
    assert(lql_lease_prove_released(&f.lease,ticket,f.lease.serial,1));
    reset(&f,q);
    assert(lqc_init(&c,q,db,&qualified,&f)==LQ_OK && lqc_set_transport(&c,lease_send,lease_retire)==LQ_OK);
    assert(lqc_start(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
    assert(f.retire_count==3 && f.wire==LQC_WIRE_STARTED && f.lease.retired);
    lqc_destroy(&c);
    assert(lql_lease_prove_released(&f.lease,f.lease.ticket,f.lease.serial,1));
    /* Queue at the end of an original album/playlist: no successor token
     * exists. An independently qualified end starts the manual head and
     * never puts the finished original row back into the tail. */
    for(int scenario=0;scenario<5;scenario++){
        reset(&f,q);sends=f.sends;
        f.s.mode=scenario==4?1:0;f.s.e.row_id=scenario==1?1:scenario==4?2:3;
        strcpy(f.s.path,scenario==1?"/a":scenario==4?"/b":"/c");
        f.s.e.playing=0;f.s.duration_ms=10000;f.s.e.position_ms=10000;
        f.ended=scenario!=0;lqc_sample terminal=f.s;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK);
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        if(scenario==0){
            assert(!lqr_end(&r,&terminal) && !f.held);
        }else{
            assert(lqr_end(&r,&terminal) && !lqr_end(&r,&terminal));
            complete(&r,&sched,1000);
            if(scenario==1)assert(c.status==LQC_REFUSED && !f.held);
            else{
                assert(c.plan.n==3 && c.initial_end && c.original.current+1==c.original.n);
                assert(r.pending==LQR_STAGE);
                if(scenario==2)f.ended=0;
                complete(&r,&sched,1250);
                if(scenario==2)assert(c.status==LQC_REFUSED && !f.held);
                else{
                    assert(c.status==LQC_PENDING && c.wire_intent==LQC_INTENT_END);
                    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
                    assert(count(q)==2 && f.sends==sends+1);
                }
            }
        }
        if(scenario<3)assert(count(q)==3 && f.sends==sends);
        lqc_destroy(&c);
    }
    /* Backward/forward history across one-song windows. Replaying an
     * acknowledged manual occurrence never removes the current saved head,
     * even when both have identical paths. Edits made during replay survive. */
    reset(&f,q);
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
        lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    assert(c.history_count==2 && count(q)==2);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    f.s.duration_ms=10000;f.idle=1;request=f.s;
    assert(lqr_window_previous(&r,&request) && !lqr_window_previous(&r,&request));
    complete(&r,&sched,3000);
    assert(c.replay_active && c.status==LQC_PENDING);
    confirmed(&c,&f,3250,1,"/a",LQC_WINDOW_WAIT);
    assert(c.history_cursor==0 && c.history_count==2 && count(q)==2 && lqr_editable(&r));
    assert(lq_snapshot(q,&edit)==LQ_OK);
    assert(lq_add(q,edit.revision,&added,1,1)==LQ_OK);lq_view_free(&edit);
    assert(count(q)==3);
    f.s.duration_ms=10000;f.idle=1;request=f.s;
    assert(lqr_window_next(&r,&request));complete(&r,&sched,5000);
    confirmed(&c,&f,5250,1,"/x",LQC_WINDOW_WAIT);
    assert(c.history_cursor==1 && count(q)==3 && c.history_count==2);
    f.s.e.playing=0;f.ended=1;
    assert(lqr_continue(&r));complete(&r,&sched,7000);
    assert(!c.replay_active && c.status==LQC_PENDING);
    confirmed(&c,&f,7250,1,added.path,LQC_WINDOW_WAIT);
    assert(count(q)==2 && c.history_count==3 && c.history_cursor==2);
    lqc_destroy(&c);
    /* A classified hardware gesture has already reached stock. Only a
     * proved retained STOP allows replacement; volume/pause do not. */
    for(int action=0;action<3;action++){
        reset(&f,q);sends=f.sends;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
            lqc_set_window_key_stop(&c,ended)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
        assert(lqc_editable_external_navigation(&c,++f.s.e.transport));
        assert(lqc_continue_begin(&c)==LQC_WINDOW_WAIT && count(q)==2);
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        f.s.e.playing=0;
        int direction=action==0?1:-1;
        long prior=action==2?3500:500;
        assert(!lqr_key_stop(&r,direction,prior) && count(q)==2 && f.sends==sends+1);
        f.ended=1;
        assert(lqr_key_stop(&r,direction,prior) && !lqr_key_stop(&r,direction,prior));
        complete(&r,&sched,3000);
        assert(c.status==LQC_PENDING && c.wire_intent==LQC_INTENT_KEY_STOP && count(q)==2);
        confirmed(&c,&f,3500,1,action==1?"/a":"/x",LQC_WINDOW_WAIT);
        assert(count(q)==(size_t)(action==0?1:2) && f.sends==sends+2);
        if(action)assert(c.history_cursor==(size_t)(action==1?0:1));
        lqc_destroy(&c);
    }
    /* End-to-end controller against stock-shaped sort codes and UNIQUE
     * constraint, including duplicate manual paths and original shuffle. */
    sql(f.db,"ALTER TABLE CUSTOM_PLAYLIST ADD COLUMN NAME_CODE TEXT;"
        "ALTER TABLE CUSTOM_PLAYLIST ADD COLUMN TITLE_CODE TEXT;"
        "ALTER TABLE CUSTOM_PLAYLIST ADD COLUMN ADD_TIME INTEGER;");
    f.modern=1;
    for(int failure=0;failure<4;failure++){
        reset(&f,q);sends=f.sends;int handbacks=f.handbacks;
        f.fail_handback=failure==1;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_tail_end(&c)==LQ_OK &&
            lqc_set_handback(&c,handback)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
        assert(count(q)==2 && !lqc_tail_handoff(&c));
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        next_window(&r,&sched,&f,3000);
        confirmed(&c,&f,3250,1,"/x",LQC_WINDOW_WAIT);
        next_window(&r,&sched,&f,4500);
        confirmed(&c,&f,4750,1,"/y",LQC_WINDOW_WAIT);
        assert(!count(q) && !lqc_tail_handoff(&c));
        next_window(&r,&sched,&f,6000);
        assert(c.window_count==2); /* exact reversed path order, one copy */
        confirmed(&c,&f,6250,1,"/c",LQC_TAIL_WAIT);
        assert(lqc_tail_handoff(&c));
        confirmed(&c,&f,7500,2,"/b",LQC_WINDOW_WAIT);
        assert(lqc_tail_handoff(&c) && lqr_editable(&r));
        if(failure==3){
            /* A new manual song added while the last original track
             * plays must take priority at Next, not vanish at handback. */
            assert(lq_snapshot(q,&edit)==LQ_OK);
            assert(lq_add(q,edit.revision,&added,1,0)==LQ_OK);lq_view_free(&edit);
            f.s.duration_ms=10000;f.idle=1;request=f.s;
            assert(lqr_window_next(&r,&request));complete(&r,&sched,9000);
            assert(c.status==LQC_PENDING && count(q)==1);
            confirmed(&c,&f,9250,1,added.path,LQC_WINDOW_WAIT);
            assert(!count(q) && f.handbacks==handbacks && f.sends==sends+5);
            f.s.e.playing=0;f.ended=1;
            assert(lqr_continue(&r));complete(&r,&sched,11000);
            assert(c.status==LQC_TAIL_ENDED && f.handbacks==handbacks+1 && !f.held);
            lqc_destroy(&c);continue;
        }
        f.s.e.playing=0;assert(!lqr_continue(&r)); /* pause isn't EOF */
        f.ended=1;assert(lqr_continue(&r));
        if(failure==2)f.ended=0; /* independent proof lost during worker */
        complete(&r,&sched,9000);
        assert(c.status==(failure==2?LQC_CANCELLED:LQC_TAIL_ENDED));
        assert(!f.held && !count(q) && f.sends==sends+4);
        assert(f.handbacks==handbacks+(failure!=2));
        assert(c.handback_result==(failure==2?0:failure==1?-1:1));
        lqc_destroy(&c);
    }
    /* Every actually played original-tail occurrence remains navigable.
     * No extra stock copy for natural tail transitions; replay must not
     * consume newly added manual occurrences, even for duplicate paths. */
    for(int skip=0;skip<4;skip++){
        reset(&f,q);sends=f.sends;int handbacks=f.handbacks;f.fail_handback=0;
        sql(f.db,"INSERT INTO LIST_SONG_0 VALUES(4,'/x',0,0,0);"
                 "DELETE FROM LIST_SONG_3;INSERT INTO LIST_SONG_3 VALUES(1,1),(2,3),(3,4),(4,2);");
        f.s.soft_valid=1;f.s.soft_epoch=20;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
            lqc_enable_tail_end(&c)==LQ_OK && lqc_set_handback(&c,handback)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        next_window(&r,&sched,&f,3000);
        confirmed(&c,&f,3250,1,"/x",LQC_WINDOW_WAIT);
        next_window(&r,&sched,&f,4500);
        confirmed(&c,&f,4750,1,"/y",LQC_WINDOW_WAIT);
        next_window(&r,&sched,&f,6000);
        assert(c.window_count==3);
        confirmed(&c,&f,6250,1,"/c",LQC_TAIL_WAIT);
        assert(c.history_count==5 && !count(q) && f.sends==sends+4);
        if(skip==1){
            /* A later row is not proof that the skipped row played. */
            arrive(&f,3,"/b");progress(&f);
            assert(lqc_poll(&c,7500)==LQC_CANCELLED);
            assert(c.history_count==5 && !f.held && !count(q) && f.sends==sends+4);
            lqc_destroy(&c);continue;
        }
        f.s.e.playing=0;f.s.e.transport++;f.s.soft_epoch++;
        assert(lqc_poll(&c,7000)==LQC_TAIL_WAIT);
        f.s.e.playing=1;f.s.e.transport+=2;f.s.soft_epoch+=2;progress(&f);
        assert(lqc_poll(&c,7250)==LQC_TAIL_WAIT);
        if(skip==3){
            /* Explicit Next on an intermediate tail row must keep the
             * unplayed suffix and history, not retire to stock navigation. */
            f.s.duration_ms=10000;f.idle=1;request=f.s;
            assert(lqr_window_next(&r,&request));complete(&r,&sched,7500);
            assert(c.window_count==2 && c.plan.n==2);
            confirmed(&c,&f,7750,1,"/x",LQC_TAIL_WAIT);
            confirmed(&c,&f,8750,2,"/b",LQC_WINDOW_WAIT);
            assert(c.history_count==7 && c.history_cursor==6 && f.sends==sends+5);
            f.s.e.playing=0;f.ended=1;
            assert(lqr_continue(&r));complete(&r,&sched,10000);
            assert(c.status==LQC_TAIL_ENDED && f.handbacks==handbacks+1 && !f.held);
            lqc_destroy(&c);continue;
        }
        confirmed(&c,&f,7500,2,"/x",LQC_TAIL_WAIT);
        if(skip==2){
            /* Previous midway through the original tail: the replay
             * window is separate, and /b is still unplayed. */
            f.s.duration_ms=10000;f.idle=1;request=f.s;
            assert(lqr_window_previous(&r,&request));complete(&r,&sched,8500);
            confirmed(&c,&f,8750,1,"/c",LQC_WINDOW_WAIT);
            assert(c.history_cursor==4 && c.history_count==6 && lqr_editable(&r));
            assert(lqb_tail_remaining(&c.plan,c.index)==1);
            assert(lq_snapshot(q,&edit)==LQ_OK);
            assert(lq_add(q,edit.revision,&added,1,1)==LQ_OK);lq_view_free(&edit);
            f.s.duration_ms=10000;f.idle=1;request=f.s;
            assert(lqr_window_next(&r,&request));complete(&r,&sched,10000);
            confirmed(&c,&f,10250,1,"/x",LQC_WINDOW_WAIT);
            assert(c.history_cursor==5 && count(q)==1);
            f.s.duration_ms=10000;f.idle=1;request=f.s;
            assert(lqr_window_next(&r,&request));complete(&r,&sched,12000);
            confirmed(&c,&f,12250,1,added.path,LQC_WINDOW_WAIT);
            assert(c.history_count==7 && !count(q));
            next_window(&r,&sched,&f,14000);
            confirmed(&c,&f,14250,1,"/b",LQC_WINDOW_WAIT);
            assert(c.history_count==8 && !strcmp((*lqc_history_at(&c,7)).song.path,"/b") &&
                   f.sends==sends+8);
            f.s.e.playing=0;f.ended=1;
            assert(lqr_continue(&r));complete(&r,&sched,16000);
            assert(c.status==LQC_TAIL_ENDED && f.handbacks==handbacks+1 && !f.held);
            lqc_destroy(&c);continue;
        }
        confirmed(&c,&f,8500,3,"/b",LQC_WINDOW_WAIT);
        assert(c.history_count==7 && c.history_cursor==6 && lqc_tail_handoff(&c));
        assert(!strcmp((*lqc_history_at(&c,5)).song.path,"/x") &&
               !strcmp((*lqc_history_at(&c,6)).song.path,"/b") && f.sends==sends+4);
        f.s.duration_ms=10000;f.idle=1;request=f.s;
        assert(lqr_window_previous(&r,&request));complete(&r,&sched,10000);
        confirmed(&c,&f,10250,1,"/x",LQC_WINDOW_WAIT);
        assert(c.history_cursor==5 && c.history_count==7 && !lqc_tail_handoff(&c));
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,&added,1,1)==LQ_OK);lq_view_free(&edit);
        f.s.duration_ms=10000;f.idle=1;request=f.s;
        assert(lqr_window_next(&r,&request));complete(&r,&sched,12000);
        confirmed(&c,&f,12250,1,"/b",LQC_WINDOW_WAIT);
        assert(c.history_cursor==6 && c.history_count==7 && count(q)==1);
        next_window(&r,&sched,&f,14000);
        confirmed(&c,&f,14250,1,added.path,LQC_WINDOW_WAIT);
        assert(c.history_count==8 && !count(q) && f.sends==sends+7);
        f.s.e.playing=0;f.ended=1;
        assert(lqr_continue(&r));complete(&r,&sched,16000);
        assert(c.status==LQC_TAIL_ENDED && f.handbacks==handbacks+1 && !f.held);
        lqc_destroy(&c);
    }
    /* Production's strict editable-tail policy: the original shuffled
     * suffix is still live context, not a pre-copied immutable playlist.
     * Edits made during original playback take priority at the next end,
     * including duplicates, clearing, and replay without extra removal. */
    for(int explicit_next=0;explicit_next<2;explicit_next++){
        reset(&f,q);sends=f.sends;int handbacks=f.handbacks;f.fail_handback=0;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK);
        assert(lqc_enable_editable_tail(&c)==LQ_INVALID);
        assert(lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK &&
            lqc_enable_dynamic(&c)==LQ_OK && lqc_set_window_next(&c,idle_next)==LQ_OK &&
            lqc_enable_history(&c)==LQ_OK);
        assert(lqc_enable_editable_tail(&c)==LQ_INVALID);
        assert(lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
            lqc_set_handback(&c,handback)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        assert(lqc_enable_editable_tail(&c)==LQ_INVALID);
        confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
        /* Clear pending manual entries, leaving the original /c,/b. */
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        next_window(&r,&sched,&f,3000);
        assert(c.window_count==1 && c.plan.n==2 && !c.view.n);
        confirmed(&c,&f,3250,1,"/c",LQC_WINDOW_WAIT);
        assert(lqr_editable(&r) && !lqc_tail_handoff(&c) && f.sends==sends+2);
        assert(lqb_tail_remaining(&c.plan,c.index)==1 && c.history_count==3);
        /* Add /c itself twice; those occurrences are independent of
         * the current original row. Add /a at the front, then remove it. */
        lq_song duplicates[2]={{.path="/c"},{.path="/c"}};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,duplicates,2,0)==LQ_OK);lq_view_free(&edit);
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,&added,1,1)==LQ_OK);lq_view_free(&edit);
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_remove(q,edit.revision,edit.items[0].occurrence)==LQ_OK);lq_view_free(&edit);
        assert(count(q)==2 && f.sends==sends+2);
        if(explicit_next){
            f.s.duration_ms=10000;f.idle=1;request=f.s;
            assert(lqr_window_next(&r,&request));complete(&r,&sched,4500);
        }else next_window(&r,&sched,&f,4500);
        assert(c.plan.n==3 && c.window_count==1 && c.view.n==2 && count(q)==2);
        confirmed(&c,&f,4750,1,"/c",LQC_WINDOW_WAIT);
        assert(count(q)==1 && c.history_count==4);
        /* Replay the original occurrence, then forward to the same
         * path's consumed manual occurrence. Neither consumes the head. */
        f.s.duration_ms=10000;f.idle=1;request=f.s;
        assert(lqr_window_previous(&r,&request));complete(&r,&sched,6000);
        confirmed(&c,&f,6250,1,"/c",LQC_WINDOW_WAIT);
        assert(c.history_cursor==2 && c.history_count==4 && count(q)==1);
        f.s.duration_ms=10000;f.idle=1;request=f.s;
        assert(lqr_window_next(&r,&request));complete(&r,&sched,7500);
        confirmed(&c,&f,7750,1,"/c",LQC_WINDOW_WAIT);
        assert(c.history_cursor==3 && count(q)==1);
        next_window(&r,&sched,&f,9000);
        confirmed(&c,&f,9250,1,"/c",LQC_WINDOW_WAIT);
        assert(!count(q) && c.history_count==5);
        /* With no edits, the immutable plan is reused rather than
         * reallocating the entire suffix. Consumed entries are still
         * excluded by the exact revision and logical cursor. */
        lqb_ref *unchanged_plan=c.plan.rows;
        next_window(&r,&sched,&f,10500);
        assert(c.window_count==1 && c.plan.rows==unchanged_plan &&
               c.index==2 && c.plan.n==3 && lqb_tail_remaining(&c.plan,c.index)==1);
        confirmed(&c,&f,10750,1,"/b",LQC_WINDOW_WAIT);
        assert(lqr_editable(&r) && c.history_count==6 && f.sends==sends+7 && !lqc_tail_handoff(&c));
        f.s.e.playing=0;f.ended=0;assert(!lqr_continue(&r));
        f.ended=1;assert(lqr_continue(&r));complete(&r,&sched,12000);
        assert(c.status==LQC_TAIL_ENDED && !f.held && !count(q) &&
               f.handbacks==handbacks+1 && f.sends==sends+7);
        lqc_destroy(&c);
    }
    /* Strict live adapter: pressing Next with no target must not lose
     * the checkpoint, even if the queue was just edited or the current
     * stock window is a replay. Previous and further edits still work,
     * and natural end restores the mode exactly once. */
    for(int edited=0;edited<2;edited++){
        reset(&f,q);sends=f.sends;int handbacks=f.handbacks;f.fail_handback=0;
        assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);
        assert(lq_add(q,edit.revision+1,&added,1,0)==LQ_OK);lq_view_free(&edit);
        f.s.mode=1;f.s.e.row_id=2;strcpy(f.s.path,"/b");
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
            lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
            lqc_set_handback(&c,handback)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        confirmed(&c,&f,1500,1,"/a",LQC_WINDOW_WAIT);
        assert(c.index==c.plan.n && !count(q) && c.history_count==2);
        if(edited){
            assert(lq_snapshot(q,&edit)==LQ_OK);
            assert(lq_add(q,edit.revision,&added,1,0)==LQ_OK);lq_view_free(&edit);
            assert(lq_snapshot(q,&edit)==LQ_OK);
            assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        }
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        f.s.duration_ms=10000;f.idle=1;request=f.s;
        lqb_ref *old_plan=c.plan.rows;
        for(int i=0;i<2;i++){
            assert(lqr_window_next(&r,&request));complete(&r,&sched,3000+i*250);
            assert(c.status==LQC_WINDOW_WAIT && lqr_editable(&r) && c.plan.rows==old_plan &&
                   c.index==c.plan.n && c.history_count==2 && f.sends==sends+1 &&
                   f.handbacks==handbacks && f.held && !count(q));
        }
        assert(lqr_window_previous(&r,&request));complete(&r,&sched,4500);
        confirmed(&c,&f,4750,1,"/b",LQC_WINDOW_WAIT);
        f.s.duration_ms=10000;request=f.s;
        assert(lqr_window_next(&r,&request));complete(&r,&sched,6000);
        confirmed(&c,&f,6250,1,"/a",LQC_WINDOW_WAIT);
        assert(c.replay_active && c.history_cursor==1);
        f.s.duration_ms=10000;request=f.s;
        assert(lqr_window_next(&r,&request));complete(&r,&sched,7500);
        assert(c.replay_active && c.status==LQC_WINDOW_WAIT && f.sends==sends+3);
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,&added,1,1)==LQ_OK);lq_view_free(&edit);
        next_window(&r,&sched,&f,9000);
        confirmed(&c,&f,9250,1,"/a",LQC_WINDOW_WAIT);
        assert(!c.replay_active && !count(q) && c.history_count==3);
        f.s.e.playing=0;f.ended=1;
        assert(lqr_continue(&r));complete(&r,&sched,11000);
        assert(c.status==LQC_TAIL_ENDED && f.handbacks==handbacks+1 &&
               f.sends==sends+4 && !f.held);
        lqc_destroy(&c);
    }
    /* Revoke a real continuation worker at its last check. The original
     * copied row and saved queue survive; no follow-up command is sent. */
    reset(&f,q);sends=f.sends;f.fence_calls=0;f.fence_deny=100;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
        lqc_set_stage_fence(&c,worker_fence)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    assert(count(q)==2);
    f.fence_calls=0;f.fence_deny=5;f.s.e.playing=0;f.ended=1;
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    assert(lqr_continue(&r));complete(&r,&sched,3000);
    assert(c.status==LQC_REFUSED && c.error==LQ_STALE && !f.held &&
        count(q)==2 && f.sends==sends+1 && f.fence_calls==5);
    lqc_destroy(&c);
    /* Exercise the exact V2.57 source projection in the strict live
     * controller. Identical /x, row 1 and fresh IPC progress alone are
     * insufficient if stock still exposes the previous copy. */
    reset(&f,q);sends=f.sends;
    sql(f.db,"ALTER TABLE LIST_SONG_0 ADD COLUMN POS_ID INTEGER;ALTER TABLE LIST_SONG_0 ADD COLUMN SONG_TYPE INTEGER;"
             "UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1;");
    f.source_ids=1;assert(f.modern);
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_require_source_id(&c)==LQ_INVALID);
    assert(lqc_enable_segments(&c)==LQ_OK && lqc_set_window_end(&c,ended)==LQ_OK &&
           lqc_enable_dynamic(&c)==LQ_OK && lqc_set_window_next(&c,idle_next)==LQ_OK &&
           lqc_enable_history(&c)==LQ_OK && lqc_enable_tail_end(&c)==LQ_OK &&
           lqc_enable_editable_tail(&c)==LQ_OK && lqc_require_source_id(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    int source1=c.source_id;assert(source1>0);
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);assert(count(q)==2);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    next_window(&r,&sched,&f,3000);
    int source2=c.source_id;assert(source2>source1);
    char change[128];snprintf(change,sizeof change,"UPDATE LIST_SONG_0 SET POS_ID=%d",source1);sql(f.db,change);
    arrive(&f,1,"/x");progress(&f);
    assert(lqc_poll(&c,3250)==LQC_PENDING);progress(&f);
    assert(lqc_poll(&c,3500)==LQC_PENDING && count(q)==2);
    snprintf(change,sizeof change,"UPDATE LIST_SONG_0 SET POS_ID=%d,SONG_TYPE=1",source2);sql(f.db,change);
    progress(&f);assert(lqc_poll(&c,3750)==LQC_PENDING && count(q)==2);
    sql(f.db,"UPDATE LIST_SONG_0 SET SONG_TYPE=5");
    progress(&f);assert(lqc_poll(&c,4000)==LQC_PENDING);
    progress(&f);assert(lqc_poll(&c,4250)==LQC_WINDOW_WAIT && count(q)==1);
    assert(c.history_count==3 && f.sends==sends+2);
    /* A changed source after acknowledgement revokes continuation even
     * though the path and active row ordinal still match. */
    snprintf(change,sizeof change,"UPDATE LIST_SONG_0 SET POS_ID=%d",source1);sql(f.db,change);
    f.s.e.playing=0;f.ended=1;assert(lqr_continue(&r));complete(&r,&sched,5000);
    assert(c.status==LQC_REFUSED && c.error==LQ_STALE && !f.held && count(q)==1 && f.sends==sends+2);
    lqc_destroy(&c);
    /* A subtrack missing from SONG never reaches IPC. */
    for(int flags=1;flags<=2;flags++){
        for(int later=0;later<=1;later++){
            reset(&f,q);sends=f.sends;
            sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
            assert(lq_snapshot(q,&edit)==LQ_OK);
            assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
            lq_song mixed[2]={{.path="/x"},{.path="/y",.track=2,.flags=flags}};
            assert(lq_snapshot(q,&edit)==LQ_OK);
            assert(lq_add(q,edit.revision,mixed+(later?0:1),later?2:1,0)==LQ_OK);lq_view_free(&edit);
            assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
                   lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
                   lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
                   lqc_require_source_id(&c)==LQ_OK);
            if(later){
                assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
                confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
                sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
                f.s.e.playing=0;f.ended=1;
                assert(lqr_continue(&r));complete(&r,&sched,3000);
            }else assert(lqc_start_full(&c,0,1000)==LQC_REFUSED);
            assert(c.status==LQC_REFUSED && c.error==LQ_STALE &&
                   !f.held && count(q)==1 && f.sends==sends+later);
            assert(lq_snapshot(q,&edit)==LQ_OK && edit.items[0].song.flags==flags);
            lq_view_free(&edit);lqc_destroy(&c);
        }
    }
    /* Several tracks can share the same path. The stock row, type and
     * exact reported subtrack must all agree before consuming the head. */
    sql(f.db,"INSERT INTO SONG(ID,PATH,TRACK,IS_CUE,IS_ISO,DURATION) VALUES"
        "(6,'/image',1,1,0,5000),(7,'/image',2,1,0,5000),(8,'/image',2,0,1,5000)");
    for(int flags=1;flags<=2;flags++){
        reset(&f,q);
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song image={.path="/image",.track=2,.flags=flags};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,&image,1,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
               lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
               lqc_require_source_id(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        f.s.e.flags=flags;f.s.e.track=2;
        confirmed(&c,&f,1500,1,"/image",LQC_WINDOW_WAIT);
        assert(!count(q));
        lqc_destroy(&c);
    }
    /* Copy-first chooses one dispatch for distinct tracks and automatically
     * switches to editable identified windows for the UNIQUE constraint. */
    for(int duplicate=0;duplicate<=1;duplicate++){
        reset(&f,q);sends=f.sends;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song songs[2]={{.path="/x"},{.path="/y"}};
        if(duplicate)strcpy(songs[1].path,"/x");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,songs,2,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
               lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
               lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
               lqc_require_source_id(&c)==LQ_OK && lqc_set_handback(&c,handback)==LQ_OK &&
               lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        assert(c.dynamic==duplicate && c.window_count==(duplicate?1u:4u));
        confirmed(&c,&f,1500,1,"/x",duplicate?LQC_WINDOW_WAIT:LQC_PLAYING);
        if(duplicate){
            assert(c.require_source_id && lqc_window_editable(&c));
            sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
            next_window(&r,&sched,&f,3000);
            confirmed(&c,&f,3500,1,"/x",LQC_WINDOW_WAIT);
            assert(f.sends==sends+2 && !count(q));
        }else{
            confirmed(&c,&f,2500,2,"/y",LQC_TAIL_WAIT);
            assert(f.sends==sends+1 && !count(q) && lqc_tail_handoff(&c));
        }
        lqc_destroy(&c);
    }
    for(int persistent=0;persistent<=1;persistent++){
        /* The first row of a valid native copy has no stock predecessor.
         * Physical Previous on a retained STOP can replay the original anchor.
         * Matching paths with different source IDs never acknowledge the copy. */
        reset(&f,q);sends=f.sends;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song head={.path="/x"};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,&head,1,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_set_window_key_stop(&c,ended)==LQ_OK &&
               lqc_enable_dynamic(&c)==LQ_OK && lqc_set_window_next(&c,idle_next)==LQ_OK &&
               lqc_enable_history(&c)==LQ_OK && lqc_enable_tail_end(&c)==LQ_OK &&
               lqc_enable_editable_tail(&c)==LQ_OK && lqc_require_source_id(&c)==LQ_OK &&
               lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.window_count==3);
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=POS_ID+100 WHERE ID=2");
        arrive(&f,1,"/x");progress(&f);
        assert(lqc_poll(&c,1500)==LQC_PENDING);progress(&f);
        assert(lqc_poll(&c,1750)==LQC_PENDING && count(q)==1);
        if(persistent){
            /* Stock supplies correct paths but never projects slot IDs. */
            progress(&f);
            assert(lqc_poll(&c,1000+LQB_ACK_MS)==LQC_TIMEOUT);
            assert(c.failure && strstr(c.failure,"POS_ID") && !f.held);
            assert(count(q)==1 && f.sends==sends+1);
            lqc_destroy(&c);continue;
        }
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=POS_ID-100 WHERE ID=2");
        progress(&f);assert(lqc_poll(&c,2000)==LQC_PENDING);
        progress(&f);assert(lqc_poll(&c,2250)==LQC_TAIL_WAIT && !count(q));
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        assert(lqc_copy_external_navigation(&c,++f.s.e.transport));
        f.s.e.playing=0;f.ended=1;
        assert(lqr_key_stop(&r,-1,900));complete(&r,&sched,2500);
        assert(c.status==LQC_PENDING && c.dynamic && f.sends==sends+2);
        confirmed(&c,&f,3000,1,"/a",LQC_WINDOW_WAIT);
        assert(c.history_cursor==0 && !count(q));
        lqc_destroy(&c);
    }
    /* Edit a live native batch: current row is never restarted; explicit
     * Next or the next early stock row changes to the new durable order. */
    for(int advanced=0;advanced<=2;advanced++){
        reset(&f,q);sends=f.sends;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song pair[2]={{.path="/x"},{.path="/y"}};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,pair,2,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
               lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
               lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
               lqc_require_source_id(&c)==LQ_OK && lqc_set_copy_pause(&c,copy_pause)==LQ_OK &&
               lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING && !c.dynamic);
        confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
        f.s.duration_ms=5000;f.idle=1;
        assert(lq_snapshot(q,&edit)==LQ_OK && edit.n==1);
        lq_song z={.path="/a"};
        assert(lq_add(q,edit.revision,&z,1,1)==LQ_OK);lq_view_free(&edit);
        assert(lq_snapshot(q,&edit)==LQ_OK && lqc_copy_edited(&c,&edit));lq_view_free(&edit);
        assert(f.sends==sends+1 && count(q)==2 && lqc_window_editable(&c));
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        if(advanced){
            if(advanced==2){
                /* A possible volume gesture must not cancel an edited
                 * copy. A later physical Next should replan exactly
                 * once, without consuming the stale copied song. */
                assert(lqc_copy_external_navigation(&c,++f.s.e.transport));
                progress(&f);
                assert(!lqr_poll(&r,2250) && c.status==LQC_PLAYING && c.copy_dirty);
                assert(f.sends==sends+1 && count(q)==2);
                assert(lqc_copy_external_navigation(&c,++f.s.e.transport));
            }
            arrive(&f,2,"/y");
            assert(!lqr_poll(&r,2750) && c.status==LQC_PLAYING && c.copy_dirty);
            progress(&f);
            assert(lqr_poll(&r,3000));
        }else assert(lqr_copy_replan(&r));
        assert(r.pending==LQR_CONTINUE);
        complete(&r,&sched,3100);
        assert(c.status==LQC_PENDING && !c.dynamic && !c.copy_dirty && f.sends==sends+2);
        assert(count(q)==2); /* stale copied /y has not consumed the queue */
        confirmed(&c,&f,3500,1,"/a",LQC_PLAYING);
        assert(count(q)==1 && c.plan.n==4 && c.window_count==4);
        confirmed(&c,&f,4500,2,"/y",LQC_TAIL_WAIT);
        confirmed(&c,&f,5500,3,"/c",LQC_TAIL_WAIT);
        confirmed(&c,&f,6500,4,"/b",LQC_WINDOW_WAIT);
        assert(!count(q) && f.sends==sends+2);
        lqc_destroy(&c);
    }
    /* A new head added at final retained EOF, and clear of a copied
     * remainder with no original suffix, both preserve the saved order. */
    for(int clear=0;clear<=1;clear++){
        reset(&f,q);sends=f.sends;f.s.e.row_id=2;strcpy(f.s.path,"/b");
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song pair[2]={{.path="/x"},{.path="/y"}};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,pair,clear?2:1,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
               lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
               lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
               lqc_require_source_id(&c)==LQ_OK && lqc_set_copy_pause(&c,copy_pause)==LQ_OK &&
               lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING && !c.dynamic);
        confirmed(&c,&f,1500,1,"/x",clear?LQC_PLAYING:LQC_WINDOW_WAIT);
        f.s.duration_ms=5000;f.idle=1;
        assert(lq_snapshot(q,&edit)==LQ_OK);
        if(clear)assert(lq_clear(q,edit.revision)==LQ_OK);
        else assert(lq_add(q,edit.revision,pair+1,1,0)==LQ_OK);
        lq_view_free(&edit);
        assert(lq_snapshot(q,&edit)==LQ_OK && lqc_copy_edited(&c,&edit));lq_view_free(&edit);
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        if(clear){
            assert(lqr_copy_replan(&r));complete(&r,&sched,2500);
            assert(c.status==LQC_PLAYING && c.copy_dirty && f.sends==sends+1);
            arrive(&f,2,"/y");progress(&f);
        }else {f.s.e.playing=0;f.ended=1;}
        assert(lqr_poll(&r,3000));complete(&r,&sched,3100);
        if(clear)assert(c.status==LQC_DRAINED && !count(q) && !f.s.e.playing && f.sends==sends+1);
        else{
            assert(c.status==LQC_PENDING && !c.dynamic && f.sends==sends+2);
            confirmed(&c,&f,3500,1,"/y",LQC_WINDOW_WAIT);assert(!count(q));
        }
        lqc_destroy(&c);
    }
    /* Previous in the native copy, even after an edit. Replay the
     * original anchor, then the acknowledged manual row, then adopt
     * the latest manual head without deleting a replayed occurrence. */
    for(int dirty=0;dirty<=1;dirty++){
        reset(&f,q);sends=f.sends;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song pair[2]={{.path="/x"},{.path="/y"}};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,pair,2,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
               lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
               lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
               lqc_require_source_id(&c)==LQ_OK && lqc_set_copy_pause(&c,copy_pause)==LQ_OK &&
               lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING && !c.dynamic);
        confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
        f.s.duration_ms=5000;f.idle=1;
        if(dirty){
            assert(lq_snapshot(q,&edit)==LQ_OK);
            lq_song z={.path="/a"};
            assert(lq_add(q,edit.revision,&z,1,1)==LQ_OK);lq_view_free(&edit);
            assert(lq_snapshot(q,&edit)==LQ_OK && lqc_copy_edited(&c,&edit));lq_view_free(&edit);
        }
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        assert(lqr_window_previous(&r,&f.s));complete(&r,&sched,2500);
        assert(c.status==LQC_PENDING && c.dynamic && c.replay_active);
        confirmed(&c,&f,3000,1,"/a",LQC_WINDOW_WAIT);
        assert(c.history_cursor==0 && count(q)==(size_t)(1+dirty));
        assert(lqr_window_next(&r,&f.s));complete(&r,&sched,4000);
        confirmed(&c,&f,4500,1,"/x",LQC_WINDOW_WAIT);
        assert(c.history_cursor==1 && count(q)==(size_t)(1+dirty));
        assert(lqr_window_next(&r,&f.s));complete(&r,&sched,5500);
        confirmed(&c,&f,6000,1,dirty?"/a":"/y",LQC_WINDOW_WAIT);
        assert(count(q)==(size_t)dirty && f.sends==sends+4);
        lqc_destroy(&c);
    }
    /* Physical gestures never generate a second command. No change
     * leaves the current ACK alive; exact next consumes only after
     * confirmation. A skipped ordinal or unrelated hard epoch cancels. */
    for(int action=0;action<3;action++){
        reset(&f,q);sends=f.sends;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song pair[2]={{.path="/x"},{.path="/y"}};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,pair,2,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
               lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
               lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
               lqc_require_source_id(&c)==LQ_OK && lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING && !c.dynamic);
        confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
        if(action==2)f.s.e.transport++; /* unobserved hard action */
        unsigned after=++f.s.e.transport;
        assert(lqc_copy_external_navigation(&c,after)==(action!=2));
        if(action==0){
            progress(&f);assert(lqc_poll(&c,3000)==LQC_PLAYING && count(q)==1);
            confirmed(&c,&f,3500,2,"/y",LQC_TAIL_WAIT);
            assert(!count(q));
        }else if(action==1){
            arrive(&f,3,"/c");progress(&f);
            assert(lqc_poll(&c,3000)==LQC_CANCELLED && count(q)==1);
        }else assert(lqc_poll(&c,3000)==LQC_CANCELLED && count(q)==1);
        assert(f.sends==sends+1);lqc_destroy(&c);
    }
    /* Physical Previous inside a native copy is a replay, including
     * when the queue was edited before the hardware gesture. */
    for(int dirty=0;dirty<=2;dirty++){
        reset(&f,q);sends=f.sends;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        lq_song pair[2]={{.path="/x"},{.path="/y"}};
        assert(lq_snapshot(q,&edit)==LQ_OK);
        assert(lq_add(q,edit.revision,pair,2,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
               lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
               lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
               lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
               lqc_require_source_id(&c)==LQ_OK && lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING && !c.dynamic);
        confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
        confirmed(&c,&f,2500,2,"/y",LQC_TAIL_WAIT);
        if(dirty==2){
            assert(lq_snapshot(q,&edit)==LQ_OK);
            lq_song z={.path="/a"};
            assert(lq_add(q,edit.revision,&z,1,1)==LQ_OK);lq_view_free(&edit);
            assert(lq_snapshot(q,&edit)==LQ_OK && lqc_copy_edited(&c,&edit));lq_view_free(&edit);
            f.s.duration_ms=5000;f.idle=1;
        }
        assert(count(q)==(size_t)(dirty==2) && lqc_copy_external_navigation(&c,++f.s.e.transport));
        if(dirty==2){
            sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
            arrive(&f,1,"/x");progress(&f);
            assert(lqr_poll(&r,3500));complete(&r,&sched,3500);
            assert(c.status==LQC_PENDING && c.copy_dirty && f.sends==sends+1);
            assert(lqc_poll(&c,3500)==LQC_PENDING);
            progress(&f);assert(lqc_poll(&c,3750)==LQC_PLAYING);
        }else confirmed(&c,&f,3500,1,"/x",LQC_PLAYING);
        assert(c.copy_back==1 && c.index==2 && c.history_cursor==1 && count(q)==(size_t)(dirty==2));
        assert(lqc_copy_at_edge(&c,-1) && !lqc_copy_at_edge(&c,1));
        if(dirty==1){
            assert(lq_snapshot(q,&edit)==LQ_OK);
            lq_song z={.path="/a"};
            assert(lq_add(q,edit.revision,&z,1,1)==LQ_OK);lq_view_free(&edit);
            assert(lq_snapshot(q,&edit)==LQ_OK && lqc_copy_edited(&c,&edit));lq_view_free(&edit);
        }
        f.s.duration_ms=5000;f.idle=1;
        assert(lqc_copy_next(&c,4250,copy_next));
        confirmed(&c,&f,4500,2,"/y",LQC_TAIL_WAIT);
        assert(!c.copy_back && c.history_cursor==2 && c.index==2 && count(q)==(size_t)(dirty!=0));
        if(dirty){
            sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
            assert(lqr_copy_replan(&r));complete(&r,&sched,5500);
            confirmed(&c,&f,6000,1,"/a",LQC_TAIL_WAIT);
            assert(!count(q) && !c.dynamic && f.sends==sends+3);
        }else{
            confirmed(&c,&f,5500,3,"/c",LQC_TAIL_WAIT);
            assert(c.index==3 && f.sends==sends+2);
        }
        lqc_destroy(&c);
    }
    /* Physical Previous at the last copied row, during an edit. The
     * gesture can be observed before the updated queue is published. */
    reset(&f,q);sends=f.sends;
    sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
    assert(lq_snapshot(q,&edit)==LQ_OK);
    assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
    lq_song final_pair[2]={{.path="/x"},{.path="/y"}};
    assert(lq_snapshot(q,&edit)==LQ_OK);
    assert(lq_add(q,edit.revision,final_pair,2,0)==LQ_OK);lq_view_free(&edit);
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
           lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
           lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
           lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
           lqc_require_source_id(&c)==LQ_OK && lqc_prefer_copy(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && !c.dynamic);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
    confirmed(&c,&f,2500,2,"/y",LQC_TAIL_WAIT);
    confirmed(&c,&f,3500,3,"/c",LQC_TAIL_WAIT);
    confirmed(&c,&f,4500,4,"/b",LQC_WINDOW_WAIT);
    assert(c.index==c.plan.n && !count(q));
    f.s.duration_ms=5000;f.idle=1;
    assert(lqc_copy_external_navigation(&c,++f.s.e.transport));
    arrive(&f,3,"/c");progress(&f);
    assert(lq_snapshot(q,&edit)==LQ_OK);
    lq_song final_z={.path="/a"};
    assert(lq_add(q,edit.revision,&final_z,1,1)==LQ_OK);lq_view_free(&edit);
    assert(lq_snapshot(q,&edit)==LQ_OK && lqc_copy_edited(&c,&edit));lq_view_free(&edit);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    assert(lqr_poll(&r,5250));complete(&r,&sched,5250);
    assert(c.status==LQC_PENDING && c.copy_dirty && f.sends==sends+1);
    assert(lqc_poll(&c,5250)==LQC_PENDING);
    progress(&f);assert(lqc_poll(&c,5500)==LQC_PLAYING);
    assert(c.copy_back==1 && count(q)==1);
    assert(lqc_copy_next(&c,6000,copy_next));
    confirmed(&c,&f,6250,4,"/b",LQC_WINDOW_WAIT);
    assert(!c.copy_back && count(q)==1 && c.index==c.plan.n);
    assert(lqr_copy_replan(&r));complete(&r,&sched,7250);
    confirmed(&c,&f,7500,1,"/a",LQC_WINDOW_WAIT);
    assert(!count(q) && !c.dynamic && f.sends==sends+3);
    lqc_destroy(&c);
    /* Last-row physical Next: late edit or confirmed stopped handback. */
    for(int copy=0;copy<2;copy++)for(int late=0;late<2;late++){
        reset(&f,q);sends=f.sends;int handbacks=f.handbacks;f.fail_handback=0;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
        f.s.mode=0;f.s.e.row_id=3;strcpy(f.s.path,"/c");
        assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
        assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_add(q,edit.revision,final_pair,1,0)==LQ_OK);lq_view_free(&edit);
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_set_window_key_stop(&c,ended)==LQ_OK &&
            lqc_enable_history(&c)==LQ_OK && lqc_enable_tail_end(&c)==LQ_OK &&
            lqc_enable_editable_tail(&c)==LQ_OK && lqc_require_source_id(&c)==LQ_OK &&
            lqc_set_handback(&c,handback)==LQ_OK);
        if(copy)assert(lqc_prefer_copy(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
        assert(!count(q) && c.index==c.plan.n);
        if(late){
            assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_add(q,edit.revision,&final_pair[1],1,0)==LQ_OK);lq_view_free(&edit);
            if(copy){assert(lq_snapshot(q,&edit)==LQ_OK && lqc_copy_edited(&c,&edit));lq_view_free(&edit);}
        }
        f.s.duration_ms=10000;f.s.e.position_ms=500;
        ++f.s.e.transport;
        assert(copy?lqc_copy_external_navigation(&c,f.s.e.transport):lqc_editable_external_navigation(&c,f.s.e.transport));
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        f.s.e.playing=0;assert(!lqr_key_stop(&r,1,500));
        f.ended=1;assert(lqr_key_stop(&r,1,500));complete(&r,&sched,3000);
        if(late){
            assert(c.status==LQC_PENDING && count(q)==1 && f.sends==sends+2);
            assert(c.wire_intent==LQC_INTENT_KEY_STOP && f.handbacks==handbacks);
            confirmed(&c,&f,3500,1,"/y",LQC_WINDOW_WAIT);assert(!count(q));
        }else assert(c.status==LQC_TAIL_ENDED && !f.held && !count(q) &&
            f.sends==sends+1 && f.handbacks==handbacks+1 && f.handback_intent==LQC_INTENT_KEY_STOP);
        lqc_destroy(&c);
    }
    /* Previous at the oldest queue-history entry lazily walks back through
     * the captured original stock order. The fixed 16-entry buffer remains
     * bounded, and replay never consumes the persistent manual queue. */
    reset(&f,q);
    f.s.e.row_id=3;snprintf(f.s.path,sizeof f.s.path,"/c");
    f.s.e.token++;f.s.e.pos_seq++;f.s.e.path_seq=f.s.e.pos_seq;
    f.s.e.position_ms=500;f.s.duration_ms=5000;f.idle=1;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
        lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
    assert(c.history_count==1 && c.history_origin_valid && c.history_origin==1 &&
           !strcmp((*lqc_history_at(&c,0)).song.path,"/c"));
    confirmed(&c,&f,1500,1,"/x",LQC_WINDOW_WAIT);
    assert(c.history_count==2 && c.history_cursor==1 && count(q)==2);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    f.s.duration_ms=5000;f.idle=1;request=f.s;
    assert(lqr_window_previous(&r,&request));complete(&r,&sched,3000);
    confirmed(&c,&f,3250,1,"/c",LQC_WINDOW_WAIT);
    assert(c.history_cursor==0 && c.history_count==2 && count(q)==2 &&
           lqc_history_can_previous(&c));
    f.s.duration_ms=5000;f.idle=1;request=f.s;
    assert(lqr_window_previous(&r,&request));complete(&r,&sched,4500);
    confirmed(&c,&f,4750,1,"/a",LQC_WINDOW_WAIT);
    assert(c.history_cursor==0 && c.history_count==3 &&
           !strcmp((*lqc_history_at(&c,0)).song.path,"/a") &&
           !lqc_history_can_previous(&c) && count(q)==2);
    lqc_destroy(&c);
    /* Pausing before either ACK sample must not consume the target or
     * abandon the session. Verify a paused row once, then wait without
     * another stock copy or DB verification until real progress resumes. */
    for(int verified=0;verified<2;verified++){
        reset(&f,q);sends=f.sends;
        f.s.soft_valid=1;f.s.soft_epoch=10;
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK);
        assert(lqc_start_full(&c,0,1000)==LQC_PENDING);
        arrive(&f,1,"/x");progress(&f);
        if(verified)assert(lqc_poll(&c,1500)==LQC_PENDING && c.ack.row==1);
        f.s.e.transport++;f.s.soft_epoch++;f.s.e.playing=0;f.s.paused=1;
        assert(lqc_poll(&c,2000)==LQC_PENDING && c.ack_suspended && c.ack.row==1);
        assert(lqc_poll_begin(&c,120000)==LQC_PENDING && c.ack_suspended && count(q)==3);
        f.s.e.transport++;f.s.soft_epoch++;f.s.e.playing=1;f.s.paused=0;progress(&f);
        assert(lqc_poll(&c,120250)==LQC_PENDING && !c.ack_suspended);
        progress(&f);assert(lqc_poll(&c,120500)==LQC_WINDOW_WAIT && count(q)==2);
        assert(f.sends==sends+1 && c.history_count==2);
        /* Two soft gestures then one hard physical Next drained together. */
        f.s.e.transport+=3;f.s.soft_epoch+=2;
        lqc_sample gap=f.s;gap.e.confirmed=0;
        assert(lqc_physical_navigation(&c,&gap)==2 && c.ack.transport==f.s.e.transport &&
               c.soft_epoch==f.s.soft_epoch);
        f.s.e.transport+=2;f.s.soft_epoch++; /* another hard key missing from observer */
        assert(lqc_physical_navigation(&c,&f.s)==2); /* one more known hard + soft */
        f.s.e.transport+=2; /* two hard actions cannot be collapsed */
        assert(!lqc_physical_navigation(&c,&f.s));
        assert(lqc_continue_begin(&c)==LQC_CANCELLED && count(q)==2);
        lqc_destroy(&c);
    }
    /* Stock Previous walks backward through a multi-row Copy-first
     * window and then beyond its FIRST physical row via a stopped replay.
     * Each subsequent physical Next/Previous targets the one-row copy,
     * not the original native window, and never consumes replayed items. */
    reset(&f,q);sends=f.sends;
    sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
    assert(lq_snapshot(q,&edit)==LQ_OK);
    lq_song physical_pair[2]={{.path="/x"},{.path="/y"}};
    assert(lq_add(q,edit.revision,physical_pair,2,0)==LQ_OK);lq_view_free(&edit);
    f.s.soft_valid=1;f.s.soft_epoch=20;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
           lqc_set_window_end(&c,ended)==LQ_OK && lqc_set_window_key_stop(&c,ended)==LQ_OK &&
           lqc_enable_dynamic(&c)==LQ_OK && lqc_set_window_next(&c,idle_next)==LQ_OK &&
           lqc_enable_history(&c)==LQ_OK && lqc_enable_tail_end(&c)==LQ_OK &&
           lqc_enable_editable_tail(&c)==LQ_OK && lqc_require_source_id(&c)==LQ_OK &&
           lqc_prefer_copy(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.window_count==4 && !c.dynamic);
    confirmed(&c,&f,1500,1,"/x",LQC_PLAYING);
    confirmed(&c,&f,2500,2,"/y",LQC_TAIL_WAIT);
    f.s.e.transport+=3;f.s.soft_epoch+=2;
    assert(lqc_physical_navigation(&c,&f.s)==1);
    confirmed(&c,&f,3500,1,"/x",LQC_PLAYING);
    assert(c.copy_back==1 && lqc_copy_at_edge(&c,-1));
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    f.s.e.transport++;assert(lqc_physical_navigation(&c,&f.s)==1);
    f.s.e.playing=0;f.ended=1;
    assert(lqr_key_stop(&r,-1,500));complete(&r,&sched,4500);
    assert(c.dynamic && !c.copy_back && c.replay_active && c.window_count==4);
    confirmed(&c,&f,5000,1,"/a",LQC_WINDOW_WAIT);
    assert(c.history_cursor==0 && !count(q));
    for(int step=0;step<3;step++){
        f.s.e.transport++;
        assert(lqc_physical_navigation(&c,&f.s)==2);
        f.s.e.playing=0;f.ended=1;
        int direction=step==1?-1:1;
        assert(lqr_key_stop(&r,direction,500));
        complete(&r,&sched,6000+step*1000);
        confirmed(&c,&f,6250+step*1000,1,step==1?"/a":"/x",LQC_WINDOW_WAIT);
        assert(c.history_cursor==(size_t)(step!=1) && !count(q));
    }
    assert(f.sends==sends+5); /* native previous did not send a second command */
    lqc_destroy(&c);
    /* Grow and wrap the real history, then replay across two native keys
     * without consuming a queued occurrence or sending another command. */
    reset(&f,q);sends=f.sends;
    sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
    lq_song *many=calloc(132,sizeof *many);assert(many);
    sql(f.db,"WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i+1 FROM n WHERE i<131) INSERT INTO SONG(ID,PATH,TRACK,IS_CUE,IS_ISO,DURATION) SELECT 1000+i,printf('/history-%03d',i),0,0,0,5000 FROM n");
    for(unsigned i=0;i<132;i++)snprintf(many[i].path,sizeof many[i].path,"/history-%03u",i);
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_add(q,edit.revision,many,132,0)==LQ_OK);lq_view_free(&edit);free(many);
    f.s.soft_valid=1;f.s.soft_epoch=20;
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
        lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
        lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
        lqc_require_source_id(&c)==LQ_OK && lqc_prefer_copy(&c)==LQ_OK);
    assert(c.history_capacity==LQC_HISTORY_INITIAL);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && !c.dynamic);
    for(unsigned i=0;i<132;i++){
        char path[32];snprintf(path,sizeof path,"/history-%03u",i);
        confirmed(&c,&f,2000+i*1000,(int)i+1,path,i==131?LQC_TAIL_WAIT:LQC_PLAYING);
    }
    assert(c.history_count==LQC_HISTORY_LIMIT && c.history_capacity==LQC_HISTORY_LIMIT &&
        !c.history_origin_valid && lqc_history_at(&c,0)->occurrence<lqc_history_at(&c,127)->occurrence);
    assert(!count(q));
    f.s.e.transport+=2;
    assert(lqc_physical_navigation_count(&c,&f.s,2)==1);
    confirmed(&c,&f,135000,130,"/history-129",LQC_PLAYING);
    assert(c.copy_back==2 && c.history_cursor==125 && !count(q) && f.sends==sends+1);
    f.s.e.transport++;assert(lqc_physical_navigation(&c,&f.s)==1);
    arrive(&f,129,"/history-128");progress(&f);
    assert(lqc_poll_begin(&c,136000)==LQC_VERIFYING);
    assert(lqc_poll_worker(&c)==LQC_VERIFIED);
    /* Two real keys while verification was in flight. The old proof
     * cannot be used to confirm the now different row. */
    f.s.e.transport+=2;arrive(&f,127,"/history-126");progress(&f);
    c.verification_keys=2;
    assert(lqc_poll_finish(&c,136250)==LQC_PENDING);
    assert(lqc_poll(&c,136500)==LQC_PENDING);progress(&f);
    assert(lqc_poll(&c,136750)==LQC_PLAYING);
    assert(c.copy_back==5 && c.history_cursor==122 && !count(q) && f.sends==sends+1);
    lqc_destroy(&c);
    /* Stock Single stops on /a, before /b (or shuffled /c) can start.
     * Exercise both wire layouts with actual type-5 projections. */
    for(int copy=0;copy<=1;copy++)for(int shuffle=0;shuffle<=1;shuffle++)
    for(int variant=0;variant<4;variant++){
        int scenario=variant==3?0:variant;
        reset(&f,q);sends=f.sends;
        sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=5");
        if(scenario==2){
            sql(f.db,"INSERT OR IGNORE INTO SONG(ID,PATH,TRACK,IS_CUE,IS_ISO,DURATION) VALUES(9999,'/edit',0,0,0,5000)");
            assert(lq_snapshot(q,&edit)==LQ_OK && lq_remove(q,edit.revision,edit.items[1].occurrence)==LQ_OK);
            lq_song extra={.path="/edit"};
            assert(lq_add(q,edit.revision+1,&extra,1,0)==LQ_OK);lq_view_free(&edit);
        }
        if(scenario==0){
            assert(lq_snapshot(q,&edit)==LQ_OK && lq_clear(q,edit.revision)==LQ_OK);
            lq_song one={.path="/x"};
            assert(lq_add(q,edit.revision+1,&one,1,0)==LQ_OK);lq_view_free(&edit);
        }
        assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
            lqc_set_window_end(&c,ended)==LQ_OK && lqc_set_window_key_stop(&c,ended)==LQ_OK &&
            lqc_enable_dynamic(&c)==LQ_OK &&
            lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
            lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
            lqc_require_source_id(&c)==LQ_OK && (!copy || lqc_prefer_copy(&c)==LQ_OK));
        c.native_tail=1;c.isolated_end=1;f.s.soft_valid=1;
        f.s.mode=shuffle;f.s.e.playing=0;f.ended=1;f.s.e.position_ms=f.s.duration_ms=5000;
        sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
        assert(lqr_end(&r,&f.s));complete(&r,&sched,750);complete(&r,&sched,1000);
        assert(c.status==LQC_PENDING && f.sends==sends+1 && c.original.current==0);
        assert(lqc_poll(&c,1250)==LQC_PENDING); /* retained old STOP */
        confirmed(&c,&f,1500,1,"/x",copy && scenario!=1?(scenario?LQC_PLAYING:LQC_TAIL_WAIT):LQC_WINDOW_WAIT);
        assert(c.ack.position==f.s.e.position_ms && c.ack.last_seq==f.s.e.pos_seq);
        if(c.status==LQC_WINDOW_WAIT){
            unsigned reads=f.observations;
            assert(!lqr_continue(&r) && f.observations==reads+1);
            f.s.e.playing=0;f.s.paused=1;
            assert(!lqr_continue(&r) && f.observations==reads+2);
            f.s.e.playing=1;f.s.paused=0;
        }
        if(scenario==2){
            assert(lq_snapshot(q,&edit)==LQ_OK && edit.n==2);
            assert(lq_move(q,edit.revision,edit.items[1].occurrence,0)==LQ_OK);
            assert(lq_remove(q,edit.revision+1,edit.items[1].occurrence)==LQ_OK);
            lq_song next={.path="/a"};
            assert(lq_add(q,edit.revision+2,&next,1,1)==LQ_OK);lq_view_free(&edit);
            assert(lq_snapshot(q,&edit)==LQ_OK && (!copy || lqc_copy_edited(&c,&edit)));
            lq_view_free(&edit);
        }
        unsigned now=2500;int row=1;
        if(variant==3){
            /* At the first physical row, Previous and Next replay /a
             * and /x exactly once before automatic stock continuation. */
            for(int step=0;step<2;step++,now+=1500){
                f.s.e.transport++;
                assert(lqc_physical_navigation(&c,&f.s)==(!step && copy?1:2));
                f.s.e.playing=0;f.ended=1;
                assert(lqr_key_stop(&r,step?1:-1,500));
                complete(&r,&sched,now);
                confirmed(&c,&f,now+250,1,step?"/x":"/a",LQC_WINDOW_WAIT);
                assert(!count(q) && c.history_cursor==(size_t)step && f.sends==sends+step+2);
            }
        }
        for(int i=0;i<(scenario?4:2);i++,now+=1500){
            int tail=i-(scenario?2:0);
            const char *path=tail<0?(i?"/y":scenario==2?"/a":"/x"):
                (tail==shuffle?"/b":"/c");
            if(c.copy_dirty){
                assert(lqc_copy_at_edge(&c,1));
                c.isolated_end=0;
                assert(!lqc_copy_at_edge(&c,1));
                c.isolated_end=1;
                f.s.e.playing=0;f.ended=1;
                assert(lqr_poll(&r,now) && r.pending==LQR_CONTINUE);
                complete(&r,&sched,now);row=1;
            }else if(c.dynamic){next_window(&r,&sched,&f,now);row=1;}
            else row++;
            if(scenario==1 && !i){
                if(copy)assert(!c.dynamic && c.window_count==4);
                /* Both A2 IDs and the path can be identical. Position
                 * alone must not credit the second /x. */
                f.s.e.playing=1;f.s.e.position_ms=0;progress(&f);
                assert(lqc_poll(&c,now+250)==LQC_PENDING && !c.ack.row);
                f.s.post_start=1;progress(&f);
                assert(lqc_poll(&c,now+500)==LQC_PENDING && c.ack.verified_restart);
                f.s.post_start=0;
                if(shuffle){
                    /* A physical pause/resume changes the IPC epoch after
                     * source verification, before the second A103. */
                    f.s.e.transport++;f.s.soft_epoch++;f.s.paused=1;f.s.e.playing=0;
                    assert(lqc_poll(&c,now+750)==LQC_PENDING && c.ack_suspended && count(q)==2);
                    f.s.e.transport++;f.s.soft_epoch++;f.s.paused=0;f.s.e.playing=1;
                    progress(&f);assert(lqc_poll(&c,now+1000)==LQC_PENDING && count(q)==2);
                    progress(&f);assert(lqc_poll(&c,now+1250)==(copy?LQC_PLAYING:LQC_WINDOW_WAIT) && count(q)==1);
                }else{
                    progress(&f);assert(lqc_poll(&c,now+750)==(copy?LQC_PLAYING:LQC_WINDOW_WAIT) && count(q)==1);
                }
            }else confirmed(&c,&f,now+250,row,path,tail==1 || c.dynamic?LQC_WINDOW_WAIT:
                            tail>=-1?LQC_TAIL_WAIT:LQC_PLAYING);
        }
        if(copy && scenario==1)assert(f.sends==sends+2);
        assert(!count(q) && !c.dynamic && c.history_count==(scenario?6u:4u));
        f.s.e.playing=0;f.ended=1;assert(lqr_continue(&r));complete(&r,&sched,now);
        assert(c.status==LQC_TAIL_ENDED && !f.held);
        lqc_destroy(&c);
    }
    /* Modern stock CASE sorting groups ordinary tracks before image rows.
     * Copy-first must fall back without losing the exact positive subtrack. */
    reset(&f,q);sql(f.db,"UPDATE LIST_SONG_0 SET POS_ID=ID,SONG_TYPE=1");
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_clear(q,edit.revision)==LQ_OK);lq_view_free(&edit);
    assert(lq_snapshot(q,&edit)==LQ_OK);assert(lq_add(q,edit.revision,images,3,0)==LQ_OK);lq_view_free(&edit);
    assert(lqc_init(&c,q,db,&ops,&f)==LQ_OK && lqc_enable_segments(&c)==LQ_OK &&
        lqc_set_window_end(&c,ended)==LQ_OK && lqc_enable_dynamic(&c)==LQ_OK &&
        lqc_set_window_next(&c,idle_next)==LQ_OK && lqc_enable_history(&c)==LQ_OK &&
        lqc_enable_tail_end(&c)==LQ_OK && lqc_enable_editable_tail(&c)==LQ_OK &&
        lqc_require_source_id(&c)==LQ_OK && lqc_prefer_copy(&c)==LQ_OK);
    assert(lqc_start_full(&c,0,1000)==LQC_PENDING && c.dynamic);
    sched=(scheduled){0};lqr_init(&r,&c,schedule,&sched);
    for(unsigned i=0;i<3;i++){
        f.s.e.flags=images[i].flags;f.s.e.track=images[i].track;
        confirmed(&c,&f,1500+i*1500,1,images[i].path,LQC_WINDOW_WAIT);
        assert(count(q)==2-i);
        if(i<2)next_window(&r,&sched,&f,2500+i*1500);
    }
    assert(c.history_count==4);lqc_destroy(&c);
    lq_close(q);sqlite3_close(f.db);unlink(db);unlink(store);puts("full-plan and multi-window continuation tests passed");return 0;
}
