/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_controller.h"
#include "../local_queue_runner.h"
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
static void sql(sqlite3 *d,const char *s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
typedef struct { sqlite3 *d; lqc_sample s; int leased,deny,fail,sends,releases; sqlite3 *store; int observations,replace_at; pthread_t owner; } fake;
static int acquire(void *p){fake *f=p;assert(pthread_equal(pthread_self(),f->owner));if(f->deny||f->leased)return 0;f->leased=1;f->observations=0;return 1;}
static void release(void *p){fake *f=p;assert(pthread_equal(pthread_self(),f->owner));assert(f->leased);f->leased=0;f->releases++;}
static int observe(void *p,lqc_sample *s){fake *f=p;assert(pthread_equal(pthread_self(),f->owner));assert(f->leased);if(++f->observations==f->replace_at)sql(f->store,"UPDATE items SET title='Restored' WHERE pos=1");*s=f->s;return 1;}
static int send(void *p,const lqc_sample *guard,const char *frame,unsigned *epoch){
    fake *f=p;assert(pthread_equal(pthread_self(),f->owner));assert(f->leased && !strcmp(frame,"0100001000000005") && guard->e.token==f->s.e.token);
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
typedef struct { lqc *c; int stage,result; } worker_job;
static void *run_worker(void *arg){
    worker_job *j=arg;
    switch(j->stage){
    case 0:j->result=lqc_prepare_worker(j->c);break;
    case 1:j->result=lqc_stage_worker(j->c);break;
    case 2:j->result=lqc_poll_worker(j->c);break;
    case 3:j->result=lqc_save_worker(j->c);break;
    default:assert(0);
    }
    return NULL;
}
static int work(lqc *c,int stage){
    pthread_t t;worker_job j={.c=c,.stage=stage};
    assert(!pthread_create(&t,NULL,run_worker,&j));assert(!pthread_join(t,NULL));return j.result;
}
typedef struct { pthread_t th; lqc *c; int job,fail,started,result; uint64_t serial; } scheduler;
static void *run_scheduled(void *arg){
    scheduler *s=arg;s->result=lqr_work(s->c,s->job);return NULL;
}
static int schedule(void *arg,int job,uint64_t serial,lqc *c){
    scheduler *s=arg;assert(!s->started);
    if(s->fail==job)return 0;
    s->job=job;s->serial=serial;s->c=c;
    if(pthread_create(&s->th,NULL,run_scheduled,s))return 0;
    s->started=1;return 1;
}
static void complete(scheduler *s,lqr *r,unsigned now){
    assert(s->started);assert(!pthread_join(s->th,NULL));s->started=0;
    assert(!lqr_complete(r,s->job,s->serial-1,now));
    assert(lqr_complete(r,s->job,s->serial,now));
}
static lqc_sample natural(fake *f){
    anchor(f);f->s.mode=0;f->s.duration_ms=10000;f->s.e.position_ms=9500;
    lqc_sample prev=f->s;
    f->s.e.token++;f->s.e.pos_seq++;f->s.e.row_id=2;f->s.e.track=0;f->s.e.flags=0;
    f->s.e.position_ms=300;strcpy(f->s.path,"/a");return prev;
}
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
    fake f={.d=d,.owner=pthread_self()};lqc c;lqc_ops ops={acquire,release,observe,send};anchor(&f);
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
    /* Split API: owner callbacks cannot run on worker threads. */
    lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_add(q,v.revision,m,1,0)==LQ_OK);lq_view_free(&v);
    sql(d,"DROP INDEX cp_key");
    lqc_sample prev=natural(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    sends=f.sends;
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && f.leased);
    assert(lqc_dispatch_prepared(&c,30000)==LQC_REFUSED && f.sends==sends);
    assert(work(&c,0)==LQC_PREPARED && c.plan.n==2 && f.leased);
    f.s.e.position_ms=3000;
    assert(lqc_authorize_stage(&c)==LQC_REFUSED && !f.leased && f.sends==sends);lqc_destroy(&c);
    prev=natural(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
    assert(lqc_authorize_stage(&c)==LQC_STAGING);
    assert(sqlite3_open(store,&f.store)==SQLITE_OK);sql(f.store,"UPDATE items SET title='Changed' WHERE pos=0");
    assert(work(&c,1)==LQC_PREPARE_FAILED && f.leased);
    assert(lqc_dispatch_prepared(&c,31000)==LQC_REFUSED && !f.leased && f.sends==sends);lqc_destroy(&c);sqlite3_close(f.store);f.store=NULL;
    prev=natural(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
    assert(lqc_authorize_stage(&c)==LQC_STAGING && work(&c,1)==LQC_STAGED);
    f.s.e.transport++;
    assert(lqc_dispatch_prepared(&c,32000)==LQC_REFUSED && !f.leased && f.sends==sends);lqc_destroy(&c);
    prev=natural(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
    assert(lqc_authorize_stage(&c)==LQC_STAGING && work(&c,1)==LQC_STAGED);
    assert(lqc_dispatch_prepared(&c,33000)==LQC_PENDING && f.sends==sends+1 && f.leased);
    assert(lqc_dispatch_prepared(&c,33001)==LQC_REFUSED && f.sends==sends+1);
    strcpy(f.s.path,"/z");f.s.e.row_id=1;f.s.e.track=2;f.s.e.flags=1;started(&f);
    assert(lqc_poll_begin(&c,33250)==LQC_VERIFYING);
    assert(lqc_poll(&c,33251)==LQC_VERIFYING); /* no duplicate worker */
    assert(work(&c,2)==LQC_VERIFIED && f.leased);
    assert(lqc_poll_finish(&c,33250)==LQC_PENDING && count(q)==1);
    assert(lqc_poll_finish(&c,33251)==LQC_REFUSED);
    progress(&f);
    assert(lqc_poll_begin(&c,33750)==LQC_VERIFYING && work(&c,2)==LQC_VERIFIED);
    assert(lqc_poll_finish(&c,33750)==LQC_SAVING && count(q)==1 && f.leased);
    assert(work(&c,3)==LQC_SAVED && count(q)==0 && f.leased);
    assert(work(&c,3)==LQC_REFUSED && f.leased);
    assert(lqc_save_finish(&c)==LQC_DRAINED && !f.leased && f.sends==sends+1);
    assert(lqc_save_finish(&c)==LQC_REFUSED);lqc_destroy(&c);
    prev=natural(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARE_FAILED && f.leased);
    lqc_cancel(&c);assert(!f.leased && c.status==LQC_CANCELLED);lqc_destroy(&c);
    /* Player changed while read-only verification was on the worker. */
    assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_add(q,v.revision,m,1,0)==LQ_OK);lq_view_free(&v);
    prev=natural(&f);assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
    assert(lqc_authorize_stage(&c)==LQC_STAGING && work(&c,1)==LQC_STAGED);
    assert(lqc_dispatch_prepared(&c,40000)==LQC_PENDING);
    strcpy(f.s.path,"/z");f.s.e.row_id=1;f.s.e.track=2;f.s.e.flags=1;started(&f);
    assert(lqc_poll_begin(&c,40250)==LQC_VERIFYING && work(&c,2)==LQC_VERIFIED);
    f.s.e.media++;
    assert(lqc_poll_finish(&c,40260)==LQC_CANCELLED && count(q)==1 && !f.leased);
    lqc_destroy(&c);
    /* Actual owner/worker orchestration: plain tracks with real nonzero
     * metadata TRACK values, absent in IPC, still require exact row proof. */
    assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_clear(q,v.revision)==LQ_OK);lq_view_free(&v);
    assert(lq_snapshot(q,&v)==LQ_OK);
    lq_song plain={.path="/a",.track=9};assert(lq_add(q,v.revision,&plain,1,0)==LQ_OK);lq_view_free(&v);
    sql(d,"UPDATE SONG SET TRACK=9 WHERE PATH='/a';UPDATE SONG SET TRACK=7,IS_CUE=0 WHERE PATH='/z';");
    prev=natural(&f);
    sql(d,"UPDATE LIST_SONG_0 SET TRACK=9 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=7,IS_CUE=0 WHERE ID=1;");
    prev.e.track=-1;prev.e.flags=0;f.s.e.track=-1;
    assert(lq_snapshot(q,&v)==LQ_OK);
    lqc_preview summary={0};
    assert(lqc_preview_plan(q,file,&prev,&f.s,v.revision,&summary)==LQ_OK && summary.planned==2 && summary.remaining==1);
    assert(lqc_preview_plan(q,file,&prev,&f.s,v.revision+1,&summary)==LQ_STALE);
    lq_view_free(&v);
    lqr r;scheduler sched={0};sends=f.sends;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);lqr_init(&r,&c,schedule,&sched);
    assert(lqr_begin(&r,&prev) && r.pending==LQR_PREPARE);
    assert(!lqr_poll(&r,41000));complete(&sched,&r,41000);assert(r.pending==LQR_STAGE);
    complete(&sched,&r,41010);assert(!r.pending && c.status==LQC_PENDING && f.sends==sends+1);
    f.s.e.row_id=1;started(&f); /* duplicate path, distinct row/token */
    assert(lqr_poll(&r,41250) && r.pending==LQR_VERIFY);
    complete(&sched,&r,41250);assert(!r.pending && c.status==LQC_PENDING && count(q)==1);
    progress(&f);assert(lqr_poll(&r,41750));complete(&sched,&r,41750);assert(r.pending==LQR_SAVE);
    lqr_cancel(&r);assert(r.pending==LQR_SAVE && f.leased);
    complete(&sched,&r,41760);assert(c.status==LQC_DRAINED && !f.leased && count(q)==0 && f.sends==sends+1);lqc_destroy(&c);
    /* A physical Next may occur in the middle of a track. The same
     * captured successor stays in the original suffix, after the queue. */
    assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_add(q,v.revision,&plain,1,0)==LQ_OK);lq_view_free(&v);
    prev=natural(&f);prev.e.position_ms=1000;
    sql(d,"UPDATE LIST_SONG_0 SET TRACK=9 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=7,IS_CUE=0 WHERE ID=1;");
    prev.e.track=-1;prev.e.flags=0;f.s.e.track=-1;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARE_FAILED);
    lqc_cancel(&c);lqc_destroy(&c);
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after_key(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARED && c.plan.n==2);
    assert(c.original.current==1 && c.plan.rows[1].occurrence==2);
    lqc_cancel(&c);lqc_destroy(&c);
    assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_clear(q,v.revision)==LQ_OK);lq_view_free(&v);
    /* A failed stage submission releases the lease, never starts playback. */
    assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_add(q,v.revision,&plain,1,0)==LQ_OK);lq_view_free(&v);
    prev=natural(&f);
    sql(d,"UPDATE LIST_SONG_0 SET TRACK=9 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=7,IS_CUE=0 WHERE ID=1;");
    prev.e.track=-1;prev.e.flags=0;f.s.e.track=-1;
    sched=(scheduler){.fail=LQR_STAGE};sends=f.sends;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);lqr_init(&r,&c,schedule,&sched);
    assert(lqr_begin(&r,&prev));complete(&sched,&r,42000);
    assert(!r.pending && c.status==LQC_CANCELLED && !f.leased && f.sends==sends && count(q)==1);lqc_destroy(&c);
    /* Cancellation before a worker finishes cannot destroy its controller. */
    sched=(scheduler){0};assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);lqr_init(&r,&c,schedule,&sched);
    assert(lqr_begin(&r,&prev));lqr_cancel(&r);assert(r.pending==LQR_PREPARE && f.leased);
    complete(&sched,&r,43000);assert(!r.pending && c.status==LQC_CANCELLED && !f.leased && f.sends==sends);lqc_destroy(&c);
    /* Rebinding preserves the completion cookie across sessions. */
    uint64_t old_serial=r.serial;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);assert(lqr_rebind(&r,&c));
    assert(lqr_begin(&r,&prev) && r.serial>old_serial);
    assert(!lqr_complete(&r,LQR_PREPARE,old_serial,44000));
    lqr_cancel(&r);complete(&sched,&r,44000);lqc_destroy(&c);
    /* Same revision + occurrence, but replaced metadata after ACK: keep
     * the new head and never resend playback. Retry only the original item. */
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_after(&c,&prev)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
    assert(lqc_authorize_stage(&c)==LQC_STAGING && work(&c,1)==LQC_STAGED);
    assert(lqc_dispatch_prepared(&c,45000)==LQC_PENDING);sends=f.sends;
    f.s.e.row_id=1;started(&f);
    assert(lqc_poll_begin(&c,45250)==LQC_VERIFYING && work(&c,2)==LQC_VERIFIED);
    assert(lqc_poll_finish(&c,45250)==LQC_PENDING);progress(&f);
    assert(lqc_poll_begin(&c,45750)==LQC_VERIFYING && work(&c,2)==LQC_VERIFIED);
    assert(lqc_poll_finish(&c,45750)==LQC_SAVING);
    assert(sqlite3_open(store,&f.store)==SQLITE_OK);
    sql(f.store,"UPDATE items SET path='/replacement' WHERE pos=0");
    assert(work(&c,3)==LQC_SAVED && lqc_save_finish(&c)==LQC_SAVE_FAILED);
    assert(count(q)==1 && !f.leased && f.sends==sends && lqc_retry_save(&c)==LQC_SAVE_FAILED);
    sql(f.store,"UPDATE items SET path='/a' WHERE pos=0");sqlite3_close(f.store);f.store=NULL;
    assert(lqc_retry_save(&c)==LQC_PLAYING && count(q)==0 && f.sends==sends);lqc_destroy(&c);
    /* Production-style deferred preview: open/close SQLite on worker,
     * complete the owner/worker coordinator, never stage or send. */
    assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_add(q,v.revision,&plain,1,0)==LQ_OK);lq_view_free(&v);
    prev=natural(&f);
    sql(d,"UPDATE LIST_SONG_0 SET TRACK=9 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=7,IS_CUE=0 WHERE ID=1;");
    prev.e.track=-1;prev.e.flags=0;f.s.e.track=-1;
    assert(lq_snapshot(q,&v)==LQ_OK);
    int64_t rev=v.revision;lq_view_free(&v);sends=f.sends;
    sqlite3_int64 changes=sqlite3_total_changes64(d);
    sched=(scheduler){0};
    assert(lqc_init_deferred(&c,store,file,&ops,&f,1,rev)==LQ_OK && !c.queue);
    assert(lqr_rebind(&r,&c));
    assert(lqr_begin(&r,&prev) && r.pending==LQR_PREPARE);
    complete(&sched,&r,46000);
    assert(c.status==LQC_PREVIEW_DONE && !r.pending && !c.queue && !f.leased && f.sends==sends);
    assert(c.plan.n==2 && count(q)==1 && sqlite3_total_changes64(d)==changes);
    assert(lqc_stage_worker(&c)==LQC_REFUSED && lqc_dispatch_prepared(&c,46001)==LQC_REFUSED);
    lqc_destroy(&c);
    assert(lqc_init_deferred(&c,store,file,&ops,&f,1,rev+1)==LQ_OK);
    assert(lqr_rebind(&r,&c) && lqr_begin(&r,&prev));complete(&sched,&r,47000);
    assert(c.status==LQC_REFUSED && c.error==LQ_STALE && !c.queue && !f.leased && f.sends==sends);
    lqc_destroy(&c);
    /* Explicit Next uses the same asynchronous staging path without
     * waiting for a natural boundary or skipping the following stock row. */
    anchor(&f);
    sql(d,"UPDATE LIST_SONG_0 SET TRACK=9 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=7,IS_CUE=0 WHERE ID=1;");
    f.s.e.track=-1;f.s.e.flags=0;f.s.e.path_seq=90;f.s.duration_ms=10000;f.s.e.position_ms=5000;
    lqc_sample requested=f.s;
    sched=(scheduler){0};sends=f.sends;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK && lqr_rebind(&r,&c));
    assert(lqr_next(&r,&requested) && r.pending==LQR_PREPARE);
    complete(&sched,&r,48000);
    assert(r.pending==LQR_STAGE && c.plan.n==2 && c.plan.rows[0].manual &&
           !c.plan.rows[1].manual && c.plan.rows[1].occurrence==2);
    complete(&sched,&r,48010);assert(c.status==LQC_PENDING && f.sends==sends+1);
    strcpy(f.s.path,"/a");f.s.e.row_id=1;started(&f);
    assert(lqr_poll(&r,48250));complete(&sched,&r,48250);
    progress(&f);assert(lqr_poll(&r,48750));complete(&sched,&r,48750);
    assert(r.pending==LQR_SAVE);complete(&sched,&r,48760);
    assert(c.status==LQC_DRAINED && count(q)==0 && !f.leased && f.sends==sends+1);lqc_destroy(&c);
    /* The original intent must still refer to the same playing track
     * after the lease is acquired and after each worker returns. */
    assert(lq_snapshot(q,&v)==LQ_OK);assert(lq_add(q,v.revision,&plain,1,0)==LQ_OK);lq_view_free(&v);
    anchor(&f);
    sql(d,"UPDATE LIST_SONG_0 SET TRACK=9 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=7,IS_CUE=0 WHERE ID=1;");
    f.s.e.track=-1;f.s.e.flags=0;f.s.e.path_seq=90;f.s.duration_ms=10000;f.s.e.position_ms=5000;
    requested=f.s;sends=f.sends;
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    f.s.e.transport++;assert(lqc_begin_next(&c,&requested)==LQC_REFUSED && !f.leased);lqc_destroy(&c);
    f.s=requested;
    for(int change=0;change<4;change++){
        assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
        assert(lqc_begin_next(&c,&requested)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
        if(change==0)f.s.e.playing=0;
        else if(change==1)f.s.e.token++;
        else if(change==2)f.s.e.pos_seq--;
        else f.s.e.path_seq++;
        assert(lqc_authorize_stage(&c)==LQC_REFUSED && !f.leased && f.sends==sends && count(q)==1);
        lqc_destroy(&c);f.s=requested;
    }
    assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
    assert(lqc_begin_next(&c,&requested)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
    assert(lqc_authorize_stage(&c)==LQC_STAGING && work(&c,1)==LQC_STAGED);
    f.s.e.playing=0;
    assert(lqc_dispatch_prepared(&c,49000)==LQC_REFUSED && count(q)==1 && !f.leased && f.sends==sends);
    lqc_destroy(&c);
    /* The real Check Player path: the ordinary-file Next planner, with
     * a rollback-only stock probe, before owner publication. */
    f.s=requested;
    assert(lq_snapshot(q,&v)==LQ_OK);rev=v.revision;lq_view_free(&v);
    assert(lqc_init_deferred(&c,store,file,&ops,&f,1,rev)==LQ_OK);
    lqs_probe_summary probe={0};
    assert(lqc_probe_prepared(&c,&probe)==LQ_INVALID);
    assert(lqc_begin_next(&c,&requested)==LQC_PREPARING && work(&c,0)==LQC_PREPARED && !c.queue);
    assert(lqc_probe_prepared(&c,&probe)==LQ_OK && probe.checked==c.plan.n && c.plan.n==2);
    assert(lqc_authorize_stage(&c)==LQC_PREVIEW_DONE && !f.leased && f.sends==sends && count(q)==1);
    assert(lqc_dispatch_prepared(&c,49100)==LQC_REFUSED);
    lqc_destroy(&c);
    /* An in-flight verification must not certify a regressed/replaced
     * position report after its worker returns, even for the same token. */
    for(int change=0;change<3;change++){
        anchor(&f);
        sql(d,"UPDATE LIST_SONG_0 SET TRACK=9 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=7,IS_CUE=0 WHERE ID=1;");
        f.s.e.track=-1;f.s.e.flags=0;f.s.e.path_seq=90;f.s.duration_ms=10000;f.s.e.position_ms=5000;
        requested=f.s;sends=f.sends;
        assert(lqc_init(&c,q,file,&ops,&f)==LQ_OK);
        assert(lqc_begin_next(&c,&requested)==LQC_PREPARING && work(&c,0)==LQC_PREPARED);
        assert(lqc_authorize_stage(&c)==LQC_STAGING && work(&c,1)==LQC_STAGED);
        assert(lqc_dispatch_prepared(&c,50000)==LQC_PENDING);
        strcpy(f.s.path,"/a");f.s.e.row_id=1;started(&f);
        assert(lqc_poll_begin(&c,50250)==LQC_VERIFYING && work(&c,2)==LQC_VERIFIED);
        assert(lqc_poll_finish(&c,50250)==LQC_PENDING);
        progress(&f);
        assert(lqc_poll_begin(&c,50750)==LQC_VERIFYING && work(&c,2)==LQC_VERIFIED);
        if(change==0)f.s.e.path_seq++;
        else if(change==1)f.s.e.pos_seq--;
        else f.s.e.position_ms++;
        assert(lqc_poll_finish(&c,50750)==LQC_CANCELLED);
        assert(!f.leased && count(q)==1 && f.sends==sends+1);
        lqc_destroy(&c);
    }
    lq_close(q);sqlite3_close(d);unlink(file);unlink(store);puts("local queue controller tests passed");return 0;
}
