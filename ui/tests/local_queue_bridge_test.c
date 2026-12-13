/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_bridge.h"
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static void sql(sqlite3 *d,const char *s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
int main(void){
    char file[]="/tmp/diskos-lqb-XXXXXX";int fd=mkstemp(file);assert(fd>=0);close(fd);
    sqlite3 *db=0;assert(sqlite3_open(file,&db)==SQLITE_OK);
    sql(db,"CREATE TABLE LIST_SONG_0(ID INTEGER PRIMARY KEY,PATH,TRACK,IS_CUE,IS_ISO);"
        "CREATE TABLE LIST_SONG_3(ID INTEGER PRIMARY KEY,POS_ID);"
        "INSERT INTO LIST_SONG_0 VALUES(10,'/a',0,0,0),(20,'/image',2,1,0),(30,'/a',0,0,0),(40,'/b',0,0,0);"
        "INSERT INTO LIST_SONG_3 VALUES(1,40),(2,20),(3,30),(4,10);");
    lqb_stock original={0},tmp={0};assert(lqb_capture(file,1,20,"/image",&original)==LQ_OK);
    assert(original.n==4 && original.current==1 && original.base[original.order[0]].id==40);
    assert(lqb_capture(file,0,30,"/a",&tmp)==LQ_OK && tmp.current==2);lqb_stock_free(&tmp);
    assert(lqb_capture(file,0,0,"/a",&tmp)==LQ_INVALID);
    assert(lqb_capture(file,0,30,"/wrong",&tmp)==LQ_STALE);
    sql(db,"UPDATE LIST_SONG_3 SET POS_ID=30 WHERE ID=4;");
    assert(lqb_capture(file,1,20,"/image",&tmp)==LQ_STALE);
    sql(db,"UPDATE LIST_SONG_3 SET POS_ID=10 WHERE ID=4;BEGIN EXCLUSIVE;");
    assert(lqb_capture(file,1,20,"/image",&tmp)==LQ_ERROR);sql(db,"ROLLBACK;");
    lq_item items[2]={{.occurrence=101,.song={.path="/image",.track=2,.flags=1}},
                      {.occurrence=102,.song={.path="/image",.track=2,.flags=1}}};
    lq_view q={.revision=9,.n=2,.items=items};lqb_plan p={0};
    assert(lqb_make_plan(&q,&original,0,&p)==LQ_OK && p.n==4);
    assert(p.rows[0].occurrence==101 && p.rows[1].occurrence==102 && p.rows[2].occurrence==30 && p.rows[3].occurrence==10);
    assert(lqb_tail_remaining(&p,0)==2 && lqb_tail_remaining(&p,2)==2 &&
           lqb_tail_remaining(&p,3)==1 && !lqb_tail_remaining(&p,4));
    lqb_tail_row tail[2];
    assert(lqb_tail_preview(file,&original,&p,tail,2)==2 && tail[0].id==30 && tail[1].id==10 &&
           !strcmp(tail[0].title,"a")); /* legacy schema: filename fallback */
    sql(db,"ALTER TABLE LIST_SONG_0 ADD COLUMN TITLE;"
        "ALTER TABLE LIST_SONG_0 ADD COLUMN NAME;ALTER TABLE LIST_SONG_0 ADD COLUMN ARTIST;"
        "ALTER TABLE LIST_SONG_0 ADD COLUMN DURATION;"
        "UPDATE LIST_SONG_0 SET TITLE='Second A',ARTIST='Artist',DURATION=60000 WHERE ID=30;"
        "UPDATE LIST_SONG_0 SET TITLE='First A' WHERE ID=10;");
    assert(lqb_tail_preview(file,&original,&p,tail,2)==2 && !strcmp(tail[0].title,"Second A") &&
           !strcmp(tail[1].title,"First A") && !strcmp(tail[0].artist,"Artist") && tail[0].dur_ms==60000);
    sql(db,"UPDATE LIST_SONG_0 SET PATH='/other' WHERE ID=30;");
    assert(lqb_tail_preview(file,&original,&p,tail,1)==1 && !strcmp(tail[0].title,"a") && !tail[0].artist[0]);
    sql(db,"UPDATE LIST_SONG_0 SET PATH='/a' WHERE ID=30;"
        "ALTER TABLE LIST_SONG_0 DROP COLUMN TITLE;ALTER TABLE LIST_SONG_0 DROP COLUMN NAME;"
        "ALTER TABLE LIST_SONG_0 DROP COLUMN ARTIST;ALTER TABLE LIST_SONG_0 DROP COLUMN DURATION;");
    sql(db,"DELETE FROM LIST_SONG_0;INSERT INTO LIST_SONG_0 VALUES(1,'/image',2,1,0),(2,'/image',2,1,0),(3,'/a',0,0,0),(4,'/a',0,0,0);");
    assert(lqb_capture(file,0,1,"/image",&tmp)==LQ_OK);
    assert(lqb_verify_plan(&p,&q,&original,&tmp)==1);
    tmp.current=1;assert(lqb_verify_at(&p,&q,&original,&tmp,1)==2 && !lqb_verify_plan(&p,&q,&original,&tmp));
    tmp.current=2;assert(lqb_verify_at(&p,&q,&original,&tmp,2)==3 && !lqb_verify_at(&p,&q,&original,&tmp,3));
    tmp.current=0;assert(!lqb_verify_at(&p,&q,&original,&tmp,4));
    tmp.base[1].track=3;assert(!lqb_verify_plan(&p,&q,&original,&tmp));tmp.base[1].track=2;
    q.revision++;assert(!lqb_verify_plan(&p,&q,&original,&tmp));q.revision--;
    lqb_stock_free(&tmp);sql(db,"DELETE FROM LIST_SONG_0 WHERE ID=2;");
    assert(lqb_capture(file,0,1,"/image",&tmp)==LQ_OK && !lqb_verify_plan(&p,&q,&original,&tmp));lqb_stock_free(&tmp);
    lqb_plan_free(&p);assert(lqb_make_plan(&q,&original,1,&p)==LQ_OK && p.n==5 && p.rows[2].occurrence==20);lqb_plan_free(&p);
    lqb_stock large=original;large.n=LQB_STOCK_LIMIT;large.current=0;
    assert(lqb_make_plan(&q,&large,0,&p)==LQ_FULL && !p.rows);
    lqb_observation before={.local=1,.confirmed=1,.generation=2,.transport=7,.token=4,.pos_seq=100,.library=3,.media=5};
    lqb_ack ack;lqb_observation o=before;o.transport=8;o.path="/image";o.track=2;o.flags=1;o.row_id=1;o.verified_row=1;o.playing=1;
    assert(lqb_ack_arm(&ack,&q,&before,8,1000)==LQ_OK);
    assert(lqb_ack_poll(&ack,&o,1100)==LQB_WAIT); /* same old token */
    o.token=5;assert(lqb_ack_poll(&ack,&o,1200)==LQB_WAIT); /* stale position */
    o.pos_seq=101;o.position_ms=100;o.verified_row=0;assert(lqb_ack_poll(&ack,&o,1300)==LQB_WAIT);
    o.verified_row=1;o.provisional=1;assert(lqb_ack_poll(&ack,&o,1400)==LQB_WAIT);o.provisional=0;
    o.path_seq=101;assert(lqb_ack_poll(&ack,&o,1450)==LQB_WAIT && !ack.sampled);
    o.path_seq=100;assert(lqb_ack_poll(&ack,&o,1500)==LQB_WAIT && ack.sampled);
    o.position_ms=300;assert(lqb_ack_poll(&ack,&o,1700)==LQB_WAIT && !ack.sampled); /* contradictory same sequence */
    o.pos_seq=102;assert(lqb_ack_poll(&ack,&o,1700)==LQB_WAIT && ack.sampled);
    o.pos_seq=103;o.position_ms=500;assert(lqb_ack_poll(&ack,&o,1900)==LQB_STARTED);
    assert(lqb_ack_arm(&ack,&q,&before,8,1800)==LQ_OK);o.pos_seq=0;assert(lqb_ack_poll(&ack,&o,1850)==LQB_WAIT && !ack.sampled);o.pos_seq=102;
    assert(lqb_ack_arm(&ack,&q,&before,8,2000)==LQ_OK);o.transport=9;assert(lqb_ack_poll(&ack,&o,2100)==LQB_ABORT);o.transport=8;
    assert(lqb_ack_arm(&ack,&q,&before,8,2000)==LQ_OK);o.media=6;assert(lqb_ack_poll(&ack,&o,2100)==LQB_ABORT);o.media=5;
    assert(lqb_ack_arm(&ack,&q,&before,8,2000)==LQ_OK);o.local=0;assert(lqb_ack_poll(&ack,&o,2100)==LQB_ABORT);o.local=1;
    assert(lqb_ack_arm(&ack,&q,&before,8,2000)==LQ_OK);o.track=3;assert(lqb_ack_poll(&ack,&o,17000)==LQB_TIMEOUT);o.track=2;
    assert(lqb_ack_arm(&ack,&q,&before,8,2000)==LQ_OK);assert(lqb_ack_poll(&ack,&o,2100)==LQB_WAIT);o.pos_seq++;o.position_ms=9000;assert(lqb_ack_poll(&ack,&o,2200)==LQB_ABORT);
    assert(lqb_ack_arm(&ack,&q,&before,8,UINT32_MAX-100)==LQ_OK);o.position_ms=200;assert(lqb_ack_poll(&ack,&o,10)==LQB_WAIT);o.pos_seq++;o.position_ms=400;assert(lqb_ack_poll(&ack,&o,210)==LQB_STARTED);
    assert(lqb_ack_arm(&ack,&q,&before,8,2000)==LQ_OK);assert(lqb_ack_poll(&ack,&o,2100)==LQB_WAIT);
    o.verified_row=0;assert(lqb_ack_poll(&ack,&o,2200)==LQB_WAIT);o.verified_row=1;o.token++;
    assert(lqb_ack_poll(&ack,&o,2300)==LQB_ABORT);
    lqb_stock_free(&original);sqlite3_close(db);unlink(file);puts("local queue bridge tests passed");return 0;
}
