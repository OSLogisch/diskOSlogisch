/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_slot.h"
#include "../local_queue_stock_order.h"
#include <string.h>
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static void sql(sqlite3 *d,const char *s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
static int scalar(sqlite3 *d,const char *s){sqlite3_stmt *q=0;assert(sqlite3_prepare_v2(d,s,-1,&q,0)==SQLITE_OK);assert(sqlite3_step(q)==SQLITE_ROW);int n=sqlite3_column_int(q,0);sqlite3_finalize(q);return n;}
typedef struct {unsigned calls,deny;} test_fence;
static int allow_stage(void *v){
    test_fence *f=v;return ++f->calls<f->deny;
}
typedef struct {sqlite3 *lock;unsigned calls;int release_on,deny_on;} lock_fence;
static int lock_check(void *v){
    lock_fence *f=v;f->calls++;
    if(f->release_on && f->calls==(unsigned)f->release_on)sql(f->lock,"ROLLBACK");
    return !f->deny_on || f->calls<(unsigned)f->deny_on;
}
int main(void){
    char file[]="/tmp/diskos-lqs-XXXXXX";int fd=mkstemp(file);assert(fd>=0);close(fd);
    sqlite3 *d=0;assert(sqlite3_open(file,&d)==SQLITE_OK);
    sql(d,"CREATE TABLE SONG(ID INTEGER PRIMARY KEY,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH);"
        "CREATE TABLE CUSTOM_PLAYLIST(ID INTEGER PRIMARY KEY,PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH);"
        "CREATE TABLE CUSTOM_PLAYLIST_INDEX(LIST_ID INTEGER PRIMARY KEY,LIST_NAME,M3U_PATH);"
        "CREATE TABLE LIST_SONG_0(ID INTEGER PRIMARY KEY,PATH,TRACK,IS_CUE,IS_ISO);CREATE TABLE LIST_SONG_3(ID INTEGER PRIMARY KEY,POS_ID);"
        "INSERT INTO SONG VALUES(1,'/a','a','A','Album','Artist','',1,0,0,0,0,0,1000,'Artist',0,''),(2,'/z','z','Z','Album','Artist','',1,2,1,0,0,500,0,'Artist',1,'/m.m3u');"
        "INSERT INTO LIST_SONG_0 VALUES(1,'/z',2,1,0),(2,'/a',0,0,0);INSERT INTO LIST_SONG_3 VALUES(1,1),(2,2);"
        "INSERT INTO CUSTOM_PLAYLIST_INDEX VALUES(7,'User','');INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH) VALUES(7,'/user');");
    lqb_stock o={0};assert(lqb_capture(file,1,1,"/z",&o)==LQ_OK);
    lq_item it[2]={{.occurrence=5,.song={.path="/z",.track=2,.flags=1}},{.occurrence=6,.song={.path="/z",.track=2,.flags=1}}};
    lq_view q={.n=2,.revision=3,.items=it};lqb_plan p={0};assert(lqb_make_plan(&q,&o,0,&p)==LQ_OK && p.n==3);
    assert(lqs_stage(file,&q,&o,&p,1,0,0,0)==LQ_INVALID);
    assert(lqs_stage(file,&q,&o,&p,1,0,1,0)==LQ_OK);
    lqs_probe_summary probe={0};
    assert(lqs_probe_plan(file,&q,&o,&p,1,8,&probe)==LQ_OK && probe.checked==3 && probe.first==3 && probe.windows==1);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST_INDEX")==1 && scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST")==1);
    assert(lqs_stage(file,&q,&o,&p,1,0,0,1)==LQ_OK);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==3);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND PATH='/z' AND TRACK=2 AND OFFSET=500 AND DURATION=86400000 AND IS_M3U=1 AND M3U_PATH='/m.m3u'")==2);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=7 AND PATH='/user'")==1);
    sql(d,"UPDATE LIST_SONG_3 SET POS_ID=2 WHERE ID=1");assert(lqs_stage(file,&q,&o,&p,1,0,1,0)==LQ_STALE);
    sql(d,"UPDATE LIST_SONG_3 SET POS_ID=1 WHERE ID=1;UPDATE CUSTOM_PLAYLIST_INDEX SET LIST_NAME='foreign' WHERE LIST_ID=-1000;");
    assert(lqs_stage(file,&q,&o,&p,1,0,0,1)==LQ_STALE);
    sql(d,"UPDATE CUSTOM_PLAYLIST_INDEX SET LIST_NAME='diskos-book'||char(0)||'foreign' WHERE LIST_ID=-1000;");
    assert(lqs_stage(file,&q,&o,&p,1,0,0,1)==LQ_STALE);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==3);
    sql(d,"UPDATE CUSTOM_PLAYLIST_INDEX SET LIST_NAME='diskos-book' WHERE LIST_ID=-1000;DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,TRACK) VALUES(-1000,'/old',0);CREATE UNIQUE INDEX cp_key ON CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,TRACK);");
    assert(lqs_stage(file,&q,&o,&p,1,0,0,1)==LQS_UNSUPPORTED);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND PATH='/old'")==1);
    assert(lqs_stage(file,&q,&o,&p,1,1,1,0)==LQ_OK);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND PATH='/old'")==1);
    /* With stock UNIQUE and index-driven ordering, retain the whole logical
     * sequence and copy smaller windows. Probe must not touch the old slot. */
    size_t staged=99;
    assert(lqs_stage_segment(file,&q,&o,&p,&o,1,0,1,0,&staged)==LQ_OK && staged==1);
    assert(lqs_probe_plan(file,&q,&o,&p,1,1,&probe)==LQ_OK && probe.checked==1 && probe.windows==1);
    assert(lqs_probe_plan(file,&q,&o,&p,1,8,&probe)==LQ_OK && probe.checked==3 && probe.windows==3 && probe.first==1);
    assert(lqs_probe_plan(file,&q,&o,&p,1,9,&probe)==LQ_INVALID && !probe.checked);
    sql(d,"DELETE FROM SONG WHERE ID=1");
    assert(lqs_probe_plan(file,&q,&o,&p,1,8,&probe)==LQ_STALE);
    sql(d,"INSERT INTO SONG VALUES(1,'/a','a','A','Album','Artist','',1,0,0,0,0,0,1000,'Artist',0,'');");
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND PATH='/old'")==1);
    assert(lqs_stage_segment(file,&q,&o,&p,&o,1,0,0,0,&staged)==LQ_INVALID && !staged);
    assert(lqs_stage_segment(file,&q,&o,&p,&o,1,0,0,1,&staged)==LQ_OK && staged==1);
    /* Test adapter emulates stock copying the staged list. No device claim. */
    sql(d,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0(PATH,TRACK,IS_CUE,IS_ISO) SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;");
    lqb_stock live={0};assert(lqb_capture(file,0,1,"/z",&live)==LQ_OK);
    assert(lqb_verify_segment(&p,&q,&o,&live,0,1,0)==1);
    assert(!lqb_verify_segment(&p,&q,&o,&live,2,1,0));
    assert(!lqb_verify_segment(&p,&q,&o,&live,0,2,0));
    assert(!lqb_verify_segment(&p,&q,&o,&live,3,1,0));
    assert(lqs_stage_segment(file,&q,&o,&p,&o,1,1,0,1,&staged)==LQ_STALE && !staged);
    assert(lqs_stage_segment(file,&q,&o,&p,&live,0,1,0,1,&staged)==LQ_OK && staged==1);
    assert(p.rows[0].occurrence==5 && p.rows[1].occurrence==6 && p.rows[2].occurrence==2);
    assert(lqb_verify_segment(&p,&q,&o,&live,1,1,0)==1); /* identical song, different logical occurrence */
    assert(lqs_stage_segment(file,&q,&o,&p,&live,0,2,0,1,&staged)==LQ_OK && staged==1);
    sql(d,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0(PATH,TRACK,IS_CUE,IS_ISO) SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;");
    lqb_stock_free(&live);assert(lqb_capture(file,0,1,"/a",&live)==LQ_OK);
    assert(lqb_verify_segment(&p,&q,&o,&live,2,1,0)==1);
    assert(lqs_stage_segment(file,&q,&o,&p,&live,0,3,1,0,&staged)==LQ_INVALID && !staged);
    lqb_stock_free(&live);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=7 AND PATH='/user'")==1);
    sql(d,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0 VALUES(1,'/z',2,1,0),(2,'/a',0,0,0);DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000;INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,TRACK) VALUES(-1000,'/old',0);");
    q.n=1;lqb_plan_free(&p);assert(lqb_make_plan(&q,&o,0,&p)==LQ_OK);
    assert(lqs_stage(file,&q,&o,&p,1,0,1,0)==LQS_UNSUPPORTED); /* index sorts /a before /z */
    assert(lqs_stage_segment(file,&q,&o,&p,&o,1,0,1,0,&staged)==LQ_OK && staged==1);
    sql(d,"BEGIN EXCLUSIVE");
    assert(lqs_stage_segment(file,&q,&o,&p,&o,1,0,1,0,&staged)==LQ_ERROR && !staged);
    sql(d,"ROLLBACK");
    sql(d,"DROP INDEX cp_key;INSERT INTO SONG SELECT 3,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH FROM SONG WHERE ID=2;");
    assert(lqs_stage(file,&q,&o,&p,1,1,0,1)==LQ_STALE);
    sql(d,"DELETE FROM SONG WHERE ID=3;BEGIN EXCLUSIVE;");assert(lqs_stage(file,&q,&o,&p,1,1,0,1)==LQ_ERROR);sql(d,"ROLLBACK;");
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND PATH='/old'")==1);
    assert(lqs_stage(file,&q,&o,&p,1,1,0,1)==LQ_OK);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND PATH='/z'")==1);
    /* Real V2.57 copy sorts by generated title/name codes, NOT the
     * narrow unordered projection. Arbitrary ordinary-song order works
     * even with the stock UNIQUE path index and opposing title order. */
    lqb_plan_free(&p);lqb_stock_free(&o);
    sql(d,"ALTER TABLE CUSTOM_PLAYLIST ADD COLUMN NAME_CODE TEXT;"
          "ALTER TABLE CUSTOM_PLAYLIST ADD COLUMN TITLE_CODE TEXT;"
          "ALTER TABLE CUSTOM_PLAYLIST ADD COLUMN ADD_TIME INTEGER;"
          "UPDATE SONG SET TRACK=0,IS_CUE=0 WHERE ID=2;"
          "UPDATE LIST_SONG_0 SET TRACK=0,IS_CUE=0 WHERE ID=1;"
          "CREATE UNIQUE INDEX cp_key ON CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,TRACK);");
    assert(lqb_capture(file,0,1,"/z",&o)==LQ_OK);
    it[0].song.track=it[0].song.flags=0;q.n=1;
    assert(lqb_make_plan(&q,&o,0,&p)==LQ_OK);
    assert(lqs_stage(file,&q,&o,&p,0,0,1,0)==LQ_OK);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==1); /* rollback */
    /* Real SQLite contention: stock's connection owns the database
     * until the live worker encounters BUSY. Read-only probes still fail
     * immediately; a fenced live write can wait, but revocation cannot. */
    int original_id=scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000");
    sql(d,"BEGIN EXCLUSIVE");
    lock_fence locked={.lock=d,.release_on=2};
    assert(lqs_stage_fenced(file,&q,&o,&p,0,1,0,1,lock_check,&locked)==LQ_OK);
    assert(locked.calls>2 && scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")>original_id);
    original_id=scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000");
    sql(d,"BEGIN EXCLUSIVE");
    locked=(lock_fence){.lock=d,.deny_on=2};
    assert(lqs_stage_fenced(file,&q,&o,&p,0,1,0,1,lock_check,&locked)==LQ_STALE && locked.calls==2);
    sql(d,"ROLLBACK");
    assert(scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==original_id);
    sql(d,"BEGIN EXCLUSIVE");
    locked=(lock_fence){.lock=d};
    assert(lqs_stage_fenced(file,&q,&o,&p,0,1,0,1,lock_check,&locked)==LQ_ERROR);
    assert(locked.calls>2 && locked.calls<=44);
    sql(d,"ROLLBACK");
    assert(scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==original_id);
    /* Revoke before open, after capture, before deletion, mid-transaction
     * and immediately before commit. Every cancellation rolls back. */
    for(unsigned deny=1;deny<=5;deny++){
        test_fence f={.deny=deny};size_t n=99;
        assert(lqs_stage_segment_fenced(file,&q,&o,&p,&o,0,0,0,1,&n,allow_stage,&f)==LQ_STALE);
        assert(!n && f.calls==deny);
        assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==1);
        assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND PATH='/z'")==1);
        assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=7 AND PATH='/user'")==1);
    }
    assert(lqs_stage(file,&q,&o,&p,0,0,0,1)==LQ_OK);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND typeof(TITLE_CODE)='blob' AND typeof(NAME_CODE)='blob'")==2);
    sqlite3_stmt *ranked=0;
    assert(sqlite3_prepare_v2(d,LQSO_QUERY,-1,&ranked,0)==SQLITE_OK);
    sqlite3_bind_int(ranked,1,5);sqlite3_bind_int(ranked,2,-1000);
    assert(sqlite3_step(ranked)==SQLITE_ROW && !strcmp((const char*)sqlite3_column_text(ranked,1),"/z"));
    assert(sqlite3_step(ranked)==SQLITE_ROW && !strcmp((const char*)sqlite3_column_text(ranked,1),"/a"));
    assert(sqlite3_step(ranked)==SQLITE_DONE);sqlite3_finalize(ranked);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=7 AND PATH='/user'")==1);
    /* A trigger changing ranks must cause rollback, not false success. */
    sql(d,"CREATE TRIGGER bad_rank AFTER INSERT ON CUSTOM_PLAYLIST WHEN NEW.PLAYLIST_ID=-1000 BEGIN UPDATE CUSTOM_PLAYLIST SET TITLE_CODE='text' WHERE ID=NEW.ID;END;");
    assert(lqs_stage(file,&q,&o,&p,0,0,0,1)==LQS_UNSUPPORTED);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000 AND typeof(TITLE_CODE)='blob'")==2);
    sql(d,"DROP TRIGGER bad_rank");
    /* Same path twice still hits the stock uniqueness constraint. Keep
     * both logical occurrences; a smaller exact window is the fallback. */
    lqb_plan_free(&p);q.n=2;it[1].song.track=it[1].song.flags=0;
    assert(lqb_make_plan(&q,&o,0,&p)==LQ_OK);
    assert(lqs_stage(file,&q,&o,&p,0,0,1,0)==LQS_UNSUPPORTED);
    assert(lqs_stage_segment(file,&q,&o,&p,&o,0,0,1,0,&staged)==LQ_OK && staged==1);
    /* Consecutive identical one-row windows must not recycle the stock
     * source ID, even when the deleted row is the highest rowid. The
     * pinned stock projection carries it into LIST_SONG_0.POS_ID. */
    assert(lqs_stage_segment(file,&q,&o,&p,&o,0,0,0,1,&staged)==LQ_OK && staged==1);
    int source1=scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000");
    assert(source1>scalar(d,"SELECT max(ID) FROM SONG"));
    /* Explicit one-row window: the remaining full suffix /z,/a also
     * fits the modern sorted projection, so do not test a full copy here. */
    lqb_plan duplicate_window=p;duplicate_window.n=2;
    assert(lqs_stage_segment(file,&q,&o,&duplicate_window,&o,0,1,1,0,&staged)==LQ_OK && staged==1);
    assert(scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==source1);
    assert(lqs_stage_segment(file,&q,&o,&duplicate_window,&o,0,1,0,1,&staged)==LQ_OK && staged==1);
    int source2=scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000");
    assert(source2>source1);
    assert(sqlite3_prepare_v2(d,LQSO_QUERY,-1,&ranked,0)==SQLITE_OK);
    sqlite3_bind_int(ranked,1,5);sqlite3_bind_int(ranked,2,-1000);
    assert(sqlite3_step(ranked)==SQLITE_ROW && sqlite3_column_int(ranked,0)==source2 &&
           !strcmp((const char*)sqlite3_column_text(ranked,1),"/z"));
    assert(sqlite3_step(ranked)==SQLITE_DONE);sqlite3_finalize(ranked);
    /* Refuse overflow without touching user rows or the staged copy. */
    sql(d,"INSERT INTO CUSTOM_PLAYLIST(ID,PLAYLIST_ID,PATH,TRACK) VALUES(2147483647,7,'/limit',0)");
    assert(lqs_stage_segment(file,&q,&o,&p,&o,0,0,0,1,&staged)==LQ_FULL && !staged);
    assert(scalar(d,"SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000")==source2);
    assert(scalar(d,"SELECT count(*) FROM CUSTOM_PLAYLIST WHERE ID=2147483647 AND PLAYLIST_ID=7")==1);
    sql(d,"DELETE FROM CUSTOM_PLAYLIST WHERE ID=2147483647");
    /* Mixed CUE ordering has a fixed outer group sort and is not
     * advertised as arbitrary. Reject rather than play a wrong order. */
    lqb_plan_free(&p);lqb_stock_free(&o);q.n=1;
    sql(d,"UPDATE SONG SET TRACK=2,IS_CUE=1 WHERE ID=2;UPDATE LIST_SONG_0 SET TRACK=2,IS_CUE=1 WHERE ID=1;");
    it[0].song.track=2;it[0].song.flags=1;
    assert(lqb_capture(file,0,1,"/z",&o)==LQ_OK && lqb_make_plan(&q,&o,0,&p)==LQ_OK);
    assert(lqs_stage(file,&q,&o,&p,0,0,1,0)==LQS_UNSUPPORTED);
    assert(lqs_stage_segment(file,&q,&o,&p,&o,0,0,1,0,&staged)==LQ_OK && staged==1);
    lqb_plan_free(&p);lqb_stock_free(&o);sqlite3_close(d);unlink(file);puts("local queue slot tests passed");return 0;
}
