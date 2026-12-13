/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue.h"
#include "sqlite3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static lq_view view(lq *q){lq_view v;assert(lq_snapshot(q,&v)==LQ_OK);return v;}
int main(void){
    char path[]="/tmp/diskos-lq-XXXXXX";int fd=mkstemp(path);assert(fd>=0);close(fd);
    lq *q=0;assert(lq_open(&q,path)==LQ_OK);
    lq_song a={.path="/music/a.flac",.title="A\t\n",.artist="Artist",.dur_ms=120000};
    lq_song b={.path="/music/image.flac",.title="B",.track=2,.flags=1};
    lq_song initial[]={a,a,b};
    lq_view v=view(q);assert(v.n==0 && v.revision==0);lq_view_free(&v);
    assert(lq_add(q,0,initial,3,0)==LQ_OK);
    v=view(q);assert(v.n==3 && v.revision==1);
    int64_t a1=v.items[0].occurrence,a2=v.items[1].occurrence,b1=v.items[2].occurrence;
    assert(a1!=a2 && a2!=b1 && !strcmp(v.items[0].song.title,a.title));lq_view_free(&v);
    assert(lq_add(q,0,&b,1,1)==LQ_STALE);
    assert(lq_add(q,1,&b,1,1)==LQ_OK);
    v=view(q);assert(v.n==4 && v.items[1].occurrence==a1);
    int64_t head=v.items[0].occurrence;assert(head!=b1);lq_view_free(&v);
    assert(lq_move(q,2,a2,0)==LQ_OK);
    v=view(q);assert(v.items[0].occurrence==a2 && v.items[1].occurrence==head);lq_view_free(&v);
    assert(lq_move(q,3,a2,3)==LQ_OK);
    v=view(q);assert(v.items[3].occurrence==a2 && v.items[0].occurrence==head);lq_view_free(&v);
    assert(lq_confirm_head(q,4,a1)==LQ_STALE);
    assert(lq_confirm_head(q,3,head)==LQ_STALE);
    assert(lq_confirm_head(q,4,head)==LQ_OK);
    assert(lq_remove(q,5,b1)==LQ_OK);
    lq_close(q);assert(lq_open(&q,path)==LQ_OK);
    v=view(q);assert(v.n==2 && v.revision==6 && v.items[0].occurrence==a1 && v.items[1].occurrence==a2);lq_view_free(&v);
    sqlite3 *other=0;assert(sqlite3_open(path,&other)==SQLITE_OK);
    assert(sqlite3_exec(other,"BEGIN IMMEDIATE",0,0,0)==SQLITE_OK);
    assert(lq_add(q,6,&b,1,0)==LQ_ERROR);
    assert(sqlite3_exec(other,"ROLLBACK",0,0,0)==SQLITE_OK);
    assert(sqlite3_exec(other,"CREATE TRIGGER fail_insert BEFORE INSERT ON items BEGIN SELECT RAISE(ABORT,'test'); END;",0,0,0)==SQLITE_OK);
    assert(lq_add(q,6,&b,1,1)==LQ_ERROR);
    v=view(q);assert(v.n==2 && v.revision==6 && v.items[0].occurrence==a1);lq_view_free(&v);
    assert(sqlite3_exec(other,"DROP TRIGGER fail_insert",0,0,0)==SQLITE_OK);
    sqlite3_close(other);
    lq_song invalid=b;invalid.track=0;assert(lq_add(q,6,&invalid,1,0)==LQ_INVALID);
    memset(invalid.path,'x',sizeof invalid.path);assert(lq_add(q,6,&invalid,1,0)==LQ_INVALID);
    lq_song *many=calloc(LQ_LIMIT,sizeof *many);assert(many);
    for(size_t i=0;i<LQ_LIMIT;i++)many[i]=a;
    assert(lq_add(q,6,many,LQ_LIMIT,0)==LQ_FULL);
    assert(lq_clear(q,6)==LQ_OK);
    assert(lq_add(q,7,many,LQ_LIMIT,0)==LQ_OK);free(many);
    v=view(q);assert(v.n==LQ_LIMIT && v.revision==8 && v.items[0].occurrence>head);
    assert(lq_matches(q,&v)==LQ_OK);
    v.revision--;assert(lq_matches(q,&v)==LQ_STALE);v.revision++;
    v.n--;assert(lq_matches(q,&v)==LQ_STALE);v.n++;
    v.items[0].song.dur_ms++;assert(lq_matches(q,&v)==LQ_STALE);v.items[0].song.dur_ms--;
    v.items[0].occurrence++;assert(lq_matches(q,&v)==LQ_STALE);v.items[0].occurrence--;
    assert(lq_matches(q,&v)==LQ_OK);
    assert(lq_matches(q,NULL)==LQ_INVALID);
    assert(lq_add(q,8,&a,1,0)==LQ_FULL);
    int64_t rev=-1;assert(lq_validate_revision(q,&rev)==LQ_OK && rev==8);
    assert(lq_validate_revision(q,NULL)==LQ_INVALID);
    assert(sqlite3_open(path,&other)==SQLITE_OK);
    assert(sqlite3_exec(other,"UPDATE items SET path=char(0) WHERE pos=0",0,0,0)==SQLITE_OK);
    assert(lq_validate_revision(q,&rev)==LQ_ERROR && rev==8);
    assert(lq_matches(q,&v)==LQ_ERROR);
    assert(sqlite3_exec(other,"UPDATE items SET path='/music/a.flac',title='changed' WHERE pos=0",0,0,0)==SQLITE_OK);
    assert(lq_matches(q,&v)==LQ_STALE); /* same revision, different content */
    assert(lq_edit(q,&v,LQ_EDIT_MOVE,v.items[0].occurrence,1)==LQ_STALE);
    assert(lq_edit(q,&v,LQ_EDIT_REMOVE,v.items[0].occurrence,0)==LQ_STALE);
    assert(lq_edit(q,&v,LQ_EDIT_CLEAR,0,0)==LQ_STALE);
    lq_view untouched=view(q);assert(untouched.n==v.n && untouched.revision==v.revision);
    assert(!strcmp(untouched.items[0].song.title,"changed"));lq_view_free(&untouched);
    assert(sqlite3_exec(other,"UPDATE items SET title='A'||char(9)||char(10) WHERE pos=0",0,0,0)==SQLITE_OK);
    assert(lq_matches(q,&v)==LQ_OK);
    assert(sqlite3_exec(other,"BEGIN EXCLUSIVE",0,0,0)==SQLITE_OK);
    assert(lq_validate_revision(q,&rev)==LQ_ERROR);
    assert(lq_matches(q,&v)==LQ_ERROR);
    lq_view_free(&v);
    assert(sqlite3_exec(other,"ROLLBACK",0,0,0)==SQLITE_OK);sqlite3_close(other);
    assert(lq_validate_revision(q,&rev)==LQ_OK && rev==8);
    lq *ro=0;assert(lq_open_readonly(&ro,path)==LQ_OK);
    v=view(ro);assert(v.n==LQ_LIMIT && v.revision==8);lq_view_free(&v);
    assert(lq_clear(ro,8)==LQ_ERROR);lq_close(ro);
    char missing[]="/tmp/diskos-lq-missing-XXXXXX";
    fd=mkstemp(missing);assert(fd>=0);close(fd);assert(unlink(missing)==0);
    assert(lq_open_readonly(&ro,missing)==LQ_ERROR && !ro && access(missing,F_OK)!=0);
    v=view(q);assert(lq_edit(q,&v,LQ_EDIT_MOVE,v.items[0].occurrence,0)==LQ_OK);
    assert(lq_edit(q,&v,LQ_EDIT_CLEAR,0,0)==LQ_OK);lq_view_free(&v);lq_close(q);
    assert(lq_open(&q,path)==LQ_OK);v=view(q);assert(v.n==0 && v.revision==9);lq_view_free(&v);lq_close(q);
    unlink(path);puts("local queue tests passed");return 0;
}
