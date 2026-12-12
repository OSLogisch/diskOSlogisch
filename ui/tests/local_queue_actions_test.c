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
    sql(d,"CREATE TABLE CUSTOM_PLAYLIST(ID INTEGER PRIMARY KEY,PLAYLIST_ID,PATH,NAME,TITLE,ARTIST,TRACK,IS_CUE,IS_ISO,DURATION);"
        "INSERT INTO CUSTOM_PLAYLIST VALUES(11,7,'/image.flac','image','Part','Artist',2,1,0,2000),(12,7,'/a.flac','a','A','Artist',0,0,0,1000),(13,7,'/image.flac','image','Part','Artist',2,1,0,2000);");
    lqa_selection group[]={b,a,b};lq_song batch[3];
    assert(lqa_resolve_many(path,0,group,3,batch)==LQ_OK && batch[0].track==2 && !strcmp(batch[1].path,"/a.flac"));
    group[1].id=99;assert(lqa_resolve_many(path,0,group,3,batch)==LQ_STALE && !batch[0].path[0]);group[1]=a;
    lqa_selection playlist[]={{.id=11,.track=-1,.title="Part",.artist="Artist"},{.id=12,.track=-1,.title="A",.artist="Artist"},{.id=13,.track=-1,.title="Part",.artist="Artist"}};
    assert(lqa_resolve_many(path,7,playlist,3,batch)==LQ_OK && batch[2].track==2);
    lq_song single={0};
    assert(lqa_resolve_playlist_track(path,7,&playlist[1],&single)==LQ_OK && !strcmp(single.path,"/a.flac"));
    assert(lqa_resolve_playlist_track(path,7,&playlist[2],&single)==LQ_OK && single.track==2 && single.flags==1);
    assert(lqa_resolve_playlist_track(path,8,&playlist[2],&single)==LQ_STALE && !single.path[0]);
    assert(lqa_resolve_playlist_track(path,0,&playlist[2],&single)==LQ_INVALID && !single.path[0]);
    lqa_selection changed=playlist[1];strcpy(changed.title,"Other");
    assert(lqa_resolve_playlist_track(path,7,&changed,&single)==LQ_STALE);
    sql(d,"DELETE FROM CUSTOM_PLAYLIST WHERE ID=11;");
    assert(lqa_resolve_playlist_track(path,7,&playlist[2],&single)==LQ_OK && single.track==2);
    assert(lqa_resolve_playlist_track(path,7,&playlist[0],&single)==LQ_STALE);
    sql(d,"INSERT INTO CUSTOM_PLAYLIST VALUES(11,7,'/image.flac','image','Part','Artist',2,1,0,2000);");
    assert(lqa_resolve_many(path,7,playlist,2,batch)==LQ_STALE);
    assert(lqa_resolve_many(path,8,playlist,3,batch)==LQ_STALE);
    sql(d,"UPDATE CUSTOM_PLAYLIST SET PATH='/missing' WHERE ID=13");assert(lqa_resolve_many(path,7,playlist,3,batch)==LQ_STALE && !batch[0].path[0]);
    assert(lqa_resolve_playlist_track(path,7,&playlist[2],&single)==LQ_STALE);
    assert(lqa_resolve_playlist_track(path,7,&playlist[1],&single)==LQ_OK);
    sql(d,"UPDATE CUSTOM_PLAYLIST SET PATH='/image.flac' WHERE ID=13");
    assert(lqa_resolve_many(path,7,playlist,3,batch)==LQ_OK);
    lq *q=0;assert(lq_open(&q,store)==LQ_OK);
    assert(lq_add(q,0,&x,1,0)==LQ_OK);assert(lq_add(q,1,&y,1,1)==LQ_OK);assert(lq_add(q,2,&y,1,0)==LQ_OK);
    lq_view v={0};assert(lq_snapshot(q,&v)==LQ_OK && v.n==3 && v.items[0].song.track==2 && !strcmp(v.items[1].song.path,"/a.flac"));
    assert(v.items[0].occurrence!=v.items[2].occurrence);
    assert(lq_move(q,v.revision,v.items[2].occurrence,0)==LQ_OK);
    assert(lq_remove(q,v.revision,v.items[0].occurrence)==LQ_STALE);lq_view_free(&v);
    assert(lq_clear(q,4)==LQ_OK);
    assert(lq_add(q,5,&x,1,0)==LQ_OK);
    assert(lq_add(q,6,batch,3,1)==LQ_OK);
    assert(lq_snapshot(q,&v)==LQ_OK && v.n==4 && v.items[0].song.track==2 && v.items[2].song.track==2 && !strcmp(v.items[3].song.path,"/a.flac"));lq_view_free(&v);
    assert(lqa_resolve_playlist_track(path,7,&playlist[2],&single)==LQ_OK);
    assert(lq_add(q,7,&single,1,1)==LQ_OK);
    assert(lq_snapshot(q,&v)==LQ_OK && v.n==5 && v.items[0].song.track==2 && v.items[0].occurrence!=v.items[1].occurrence);lq_view_free(&v);
    lq_close(q);sqlite3_close(d);unlink(path);unlink(store);puts("local queue actions tests passed");return 0;
}
