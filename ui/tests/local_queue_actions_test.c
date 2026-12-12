/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_actions.h"
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static void sql(sqlite3 *d,const char *s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
int main(void){
    char path[]="/tmp/diskos-lqa-XXXXXX",store[]="/tmp/diskos-lqa-store-XXXXXX";
    int fd=mkstemp(path);assert(fd>=0);close(fd);fd=mkstemp(store);assert(fd>=0);close(fd);
    sqlite3 *d=0;assert(sqlite3_open(path,&d)==SQLITE_OK);
    sql(d,"CREATE TABLE SONG(ID INTEGER PRIMARY KEY,PATH,NAME,TITLE,ARTIST,TRACK,IS_CUE,IS_ISO,DURATION);"
        "INSERT INTO SONG VALUES(1,'/a.flac','a',' A ',' Artist ',0,0,0,1000),(2,'/image.flac','image','Part','Artist',2,1,0,2000),(3,'/image.flac','image','Part','Artist',3,1,0,3000),(4,'/book.m4b','book','Book','',0,0,0,1000),(5,printf('/%01024d',0),'long','Long','',0,0,0,1000);");
    lqa_selection a={.id=1,.title="A",.artist="Artist"},b={.id=2,.track=2,.title="Part",.artist="Artist"};lq_song x,y;
    assert(lqa_resolve(path,&a,&x)==LQ_OK && !strcmp(x.path,"/a.flac") && x.dur_ms==1000);
    assert(lqa_resolve(path,&b,&y)==LQ_OK && y.track==2 && y.flags==1);
    b.track=3;assert(lqa_resolve(path,&b,&y)==LQ_STALE);b.track=2;
    b.id=3;assert(lqa_resolve(path,&b,&y)==LQ_STALE);b.id=2;
    lqa_selection book={.id=4,.title="Book"},longpath={.id=5,.title="Long"};
    assert(lqa_resolve(path,&book,&y)==LQ_STALE);
    assert(lqa_resolve(path,&longpath,&y)==LQ_ERROR);
    sql(d,"BEGIN EXCLUSIVE");assert(lqa_resolve(path,&a,&y)==LQ_ERROR);sql(d,"ROLLBACK");
    assert(lqa_resolve(path,&b,&y)==LQ_OK);
    lq *q=0;assert(lq_open(&q,store)==LQ_OK);
    assert(lq_add(q,0,&x,1,0)==LQ_OK);assert(lq_add(q,1,&y,1,1)==LQ_OK);assert(lq_add(q,2,&y,1,0)==LQ_OK);
    lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK && v.n==3 && v.items[0].song.track==2 && !strcmp(v.items[1].song.path,"/a.flac"));
    assert(v.items[0].occurrence!=v.items[2].occurrence);
    assert(lq_move(q,v.revision,v.items[2].occurrence,0)==LQ_OK);
    assert(lq_remove(q,v.revision,v.items[0].occurrence)==LQ_STALE);lq_view_free(&v);
    lq_close(q);sqlite3_close(d);unlink(path);unlink(store);puts("local queue actions tests passed");return 0;
}
