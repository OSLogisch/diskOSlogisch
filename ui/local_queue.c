/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue.h"
#include "sqlite3.h"
#include <stdlib.h>
#include <string.h>
struct lq { sqlite3 *db; };
static int sql(lq *q,const char *s){return sqlite3_exec(q->db,s,0,0,0)==SQLITE_OK;}
static int prepare(lq *q,sqlite3_stmt **s,const char *text){
    return sqlite3_prepare_v2(q->db,text,-1,s,0)==SQLITE_OK;
}
static int end(lq *q,int result){
    if(result==LQ_OK && sql(q,"COMMIT"))return LQ_OK;
    sql(q,"ROLLBACK");
    return result==LQ_OK?LQ_ERROR:result;
}
static int valid_song(const lq_song *s){
    return s && s->path[0] && memchr(s->path,0,sizeof s->path) &&
        memchr(s->title,0,sizeof s->title) && memchr(s->artist,0,sizeof s->artist) &&
        s->track>=0 && s->flags>=0 && s->flags<=3 && (!s->flags || s->track>0) &&
        s->dur_ms>=0;
}
static int stats(lq *q,int64_t *rev,int *n){
    sqlite3_stmt *s=0;
    if(!prepare(q,&s,"SELECT rev,n,unique_n,min_pos,max_pos,bad_pos FROM meta CROSS JOIN (SELECT count(*) AS n,count(DISTINCT pos) AS unique_n,coalesce(min(pos),0) AS min_pos,coalesce(max(pos),-1) AS max_pos,count(CASE WHEN typeof(pos)<>'integer' THEN 1 END) AS bad_pos FROM items) WHERE id=1"))return LQ_ERROR;
    int rc=LQ_ERROR;
    if(sqlite3_step(s)==SQLITE_ROW && sqlite3_column_type(s,0)==SQLITE_INTEGER){
        int64_t count=sqlite3_column_int64(s,1),r=sqlite3_column_int64(s,0);
        if(r>=0 && count>=0 && count<=LQ_LIMIT && sqlite3_column_int64(s,2)==count &&
           sqlite3_column_int64(s,3)==0 && sqlite3_column_int64(s,4)==count-1 && sqlite3_column_int64(s,5)==0){
            *rev=r; *n=(int)count; rc=LQ_OK;
        }
    }
    sqlite3_finalize(s);return rc;
}
int lq_open(lq **out,const char *path){
    if(!out)return LQ_INVALID;
    *out=0;
    if(!path || !path[0])return LQ_INVALID;
    lq *q=calloc(1,sizeof *q);if(!q)return LQ_ERROR;
    if(sqlite3_open_v2(path,&q->db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,0)!=SQLITE_OK)goto fail;
    sqlite3_busy_timeout(q->db,0);
    if(!sql(q,"PRAGMA synchronous=FULL; BEGIN IMMEDIATE"))goto fail;
    if(!sql(q,"CREATE TABLE IF NOT EXISTS meta(id INTEGER PRIMARY KEY CHECK(id=1),rev INTEGER NOT NULL CHECK(rev>=0),version INTEGER NOT NULL CHECK(version=1));"
        "INSERT OR IGNORE INTO meta VALUES(1,0,1);"
        "CREATE TABLE IF NOT EXISTS items(occ INTEGER PRIMARY KEY AUTOINCREMENT,pos INTEGER NOT NULL,path TEXT NOT NULL,title TEXT NOT NULL,artist TEXT NOT NULL,track INTEGER NOT NULL,flags INTEGER NOT NULL,dur INTEGER NOT NULL);"))goto fail;
    sqlite3_stmt *s=0;
    if(!prepare(q,&s,"SELECT version FROM meta WHERE id=1"))goto fail;
    int ok=sqlite3_step(s)==SQLITE_ROW && sqlite3_column_type(s,0)==SQLITE_INTEGER && sqlite3_column_int64(s,0)==1;
    sqlite3_finalize(s);
    int64_t rev;int n;
    if(!ok || stats(q,&rev,&n)!=LQ_OK || !sql(q,"COMMIT"))goto fail;
    *out=q;return LQ_OK;
fail:
    if(q->db){sql(q,"ROLLBACK");sqlite3_close(q->db);}
    free(q);return LQ_ERROR;
}
int lq_open_readonly(lq **out,const char *path){
    if(!out)return LQ_INVALID;
    *out=0;
    if(!path || !*path)return LQ_INVALID;
    lq *q=calloc(1,sizeof *q);if(!q)return LQ_ERROR;
    sqlite3_stmt *s=0;
    if(sqlite3_open_v2(path,&q->db,SQLITE_OPEN_READONLY|SQLITE_OPEN_FULLMUTEX,0)!=SQLITE_OK)goto fail;
    sqlite3_busy_timeout(q->db,0);
    if(!prepare(q,&s,"SELECT version FROM meta WHERE id=1") ||
       sqlite3_step(s)!=SQLITE_ROW || sqlite3_column_type(s,0)!=SQLITE_INTEGER || sqlite3_column_int64(s,0)!=1)goto fail;
    sqlite3_finalize(s);*out=q;return LQ_OK;
fail:
    sqlite3_finalize(s);if(q->db)sqlite3_close(q->db);free(q);return LQ_ERROR;
}
void lq_close(lq *q){if(q){sqlite3_close(q->db);free(q);}}
void lq_view_free(lq_view *v){if(v){free(v->items);memset(v,0,sizeof *v);}}
static int get_text(sqlite3_stmt *s,int col,char *out,size_t cap){
    if(sqlite3_column_type(s,col)!=SQLITE_TEXT)return 0;
    const unsigned char *p=sqlite3_column_text(s,col);int n=sqlite3_column_bytes(s,col);
    if(!p || n<0 || (size_t)n>=cap || memchr(p,0,(size_t)n))return 0;
    memcpy(out,p,(size_t)n);out[n]=0;return 1;
}
/* Caller owns the transaction; the same validator also fences mutations. */
static int snapshot_read(lq *q,lq_view *out,int materialize,const lq_view *expected){
    if(!q || !out)return LQ_INVALID;
    memset(out,0,sizeof *out);
    lq_view v={0};int n=0,rc=stats(q,&v.revision,&n);
    if(rc!=LQ_OK)return rc;
    if(expected && (expected->revision!=v.revision || expected->n!=(size_t)n))
        return LQ_STALE;
    int mismatch=0;
    if(n && materialize){v.items=calloc((size_t)n,sizeof *v.items);if(!v.items)return LQ_ERROR;}
    sqlite3_stmt *s=0;
    if(!prepare(q,&s,"SELECT occ,pos,path,title,artist,track,flags,dur FROM items ORDER BY pos")){lq_view_free(&v);return LQ_ERROR;}
    int step;lq_item scratch={0};
    while((step=sqlite3_step(s))==SQLITE_ROW){
        if(v.n>=(size_t)n){rc=LQ_ERROR;break;}
        lq_item *it=materialize?&v.items[v.n]:&scratch;lq_song *m=&it->song;
        /* SQLite affinity does not enforce storage types in legacy tables. */
        if(sqlite3_column_type(s,0)!=SQLITE_INTEGER || sqlite3_column_type(s,1)!=SQLITE_INTEGER ||
           sqlite3_column_type(s,5)!=SQLITE_INTEGER || sqlite3_column_type(s,6)!=SQLITE_INTEGER ||
           sqlite3_column_type(s,7)!=SQLITE_INTEGER){rc=LQ_ERROR;break;}
        it->occurrence=sqlite3_column_int64(s,0);
        int64_t tr=sqlite3_column_int64(s,5),fl=sqlite3_column_int64(s,6),du=sqlite3_column_int64(s,7);
        if(it->occurrence<=0 || sqlite3_column_int64(s,1)!=(int64_t)v.n ||
           tr<0 || tr>INT32_MAX || fl<0 || fl>3 || du<0 || du>INT32_MAX ||
           !get_text(s,2,m->path,sizeof m->path) || !get_text(s,3,m->title,sizeof m->title) ||
           !get_text(s,4,m->artist,sizeof m->artist)){rc=LQ_ERROR;break;}
        m->track=(int)tr;m->flags=(int)fl;m->dur_ms=(int)du;
        if(!valid_song(m)){rc=LQ_ERROR;break;}
        if(expected){
            const lq_item *e=&expected->items[v.n];
            if(e->occurrence!=it->occurrence || e->song.track!=m->track ||
               e->song.flags!=m->flags || e->song.dur_ms!=m->dur_ms ||
               strcmp(e->song.path,m->path) || strcmp(e->song.title,m->title) ||
               strcmp(e->song.artist,m->artist))mismatch=1;
        }
        v.n++;
    }
    sqlite3_finalize(s);
    if(step!=SQLITE_DONE || v.n!=(size_t)n)rc=LQ_ERROR;
    if(rc==LQ_OK && mismatch)rc=LQ_STALE;
    if(rc==LQ_OK)*out=v;else lq_view_free(&v);
    return rc;
}
static int snapshot(lq *q,lq_view *out,int materialize,const lq_view *expected){
    if(!q || !out)return LQ_INVALID;
    memset(out,0,sizeof *out);
    if(!sql(q,"BEGIN"))return LQ_ERROR;
    int rc=end(q,snapshot_read(q,out,materialize,expected));
    if(rc!=LQ_OK)lq_view_free(out);
    return rc;
}
int lq_snapshot(lq *q,lq_view *out){return snapshot(q,out,1,NULL);}
int lq_matches(lq *q,const lq_view *expected){
    if(!expected || expected->revision<0 || expected->n>LQ_LIMIT ||
       (expected->n && !expected->items))return LQ_INVALID;
    for(size_t i=0;i<expected->n;i++)
        if(expected->items[i].occurrence<=0 || !valid_song(&expected->items[i].song))return LQ_INVALID;
    lq_view scratch;
    return snapshot(q,&scratch,0,expected);
}
int lq_validate_revision(lq *q,int64_t *revision){
    if(!revision)return LQ_INVALID;
    lq_view v={0};int rc=snapshot(q,&v,0,NULL);
    if(rc==LQ_OK)*revision=v.revision;
    return rc;
}
static int begin_checked(lq *q,int64_t expected,int *n,const lq_view *guard){
    if(!q || expected<0)return LQ_INVALID;
    if(!sql(q,"BEGIN IMMEDIATE"))return LQ_ERROR;
    int64_t rev;int rc;
    if(guard){
        /* The full guarded read already validates positions and revision. */
        lq_view scratch;
        rc=snapshot_read(q,&scratch,0,guard);
        if(rc!=LQ_OK)return end(q,rc);
        rev=scratch.revision;*n=(int)scratch.n;
    }else{
        rc=stats(q,&rev,n);
        if(rc!=LQ_OK)return end(q,rc);
    }
    if(rev!=expected)return end(q,LQ_STALE);
    if(rev==INT64_MAX)return end(q,LQ_ERROR);
    return LQ_OK;
}
/* Validate the existing rows under the very same write lock as insertion.
 * A separate read can be invalidated by an external writer/restore. */
static int begin(lq *q,int64_t expected,int *n){
    if(!q || expected<0)return LQ_INVALID;
    if(!sql(q,"BEGIN IMMEDIATE"))return LQ_ERROR;
    lq_view scratch;
    int rc=snapshot_read(q,&scratch,0,NULL);
    if(rc!=LQ_OK)return end(q,rc);
    if(scratch.revision!=expected)return end(q,LQ_STALE);
    if(scratch.revision==INT64_MAX)return end(q,LQ_ERROR);
    *n=(int)scratch.n;return LQ_OK;
}
static int finish(lq *q,int rc){
    if(rc==LQ_OK){
        int64_t rev;int n;
        if(stats(q,&rev,&n)!=LQ_OK || !sql(q,"UPDATE meta SET rev=rev+1 WHERE id=1"))rc=LQ_ERROR;
    }
    return end(q,rc);
}
static int exec2(lq *q,const char *text,int64_t a,int64_t b){
    sqlite3_stmt *s=0;if(!prepare(q,&s,text))return LQ_ERROR;
    int ok=sqlite3_bind_int64(s,1,a)==SQLITE_OK && sqlite3_bind_int64(s,2,b)==SQLITE_OK && sqlite3_step(s)==SQLITE_DONE;
    sqlite3_finalize(s);return ok?LQ_OK:LQ_ERROR;
}
int lq_add(lq *q,int64_t rev,const lq_song *songs,size_t count,int next){
    if(!songs || !count || (next!=0 && next!=1))return LQ_INVALID;
    if(count>LQ_LIMIT)return LQ_FULL;
    for(size_t i=0;i<count;i++)if(!valid_song(&songs[i]))return LQ_INVALID;
    int n,rc=begin(q,rev,&n);if(rc!=LQ_OK)return rc;
    if(count>(size_t)(LQ_LIMIT-n))return end(q,LQ_FULL);
    if(next && exec2(q,"UPDATE items SET pos=pos+?1 WHERE pos>=?2",(int64_t)count,0)!=LQ_OK)return end(q,LQ_ERROR);
    sqlite3_stmt *s=0;
    if(!prepare(q,&s,"INSERT INTO items(pos,path,title,artist,track,flags,dur) VALUES(?,?,?,?,?,?,?)"))return end(q,LQ_ERROR);
    for(size_t i=0;i<count;i++){
        const lq_song *m=&songs[i];
        if(sqlite3_reset(s)!=SQLITE_OK || sqlite3_bind_int64(s,1,(next?0:n)+(int64_t)i)!=SQLITE_OK ||
           sqlite3_bind_text(s,2,m->path,-1,SQLITE_TRANSIENT)!=SQLITE_OK ||
           sqlite3_bind_text(s,3,m->title,-1,SQLITE_TRANSIENT)!=SQLITE_OK ||
           sqlite3_bind_text(s,4,m->artist,-1,SQLITE_TRANSIENT)!=SQLITE_OK ||
           sqlite3_bind_int(s,5,m->track)!=SQLITE_OK || sqlite3_bind_int(s,6,m->flags)!=SQLITE_OK ||
           sqlite3_bind_int(s,7,m->dur_ms)!=SQLITE_OK || sqlite3_step(s)!=SQLITE_DONE){rc=LQ_ERROR;break;}
    }
    sqlite3_finalize(s);return finish(q,rc);
}
static int position(lq *q,int64_t occ,int *pos){
    sqlite3_stmt *s=0;if(!prepare(q,&s,"SELECT pos FROM items WHERE occ=?"))return LQ_ERROR;
    sqlite3_bind_int64(s,1,occ);int step=sqlite3_step(s),rc=LQ_ERROR;
    if(step==SQLITE_ROW){*pos=sqlite3_column_int(s,0);rc=LQ_OK;}
    else if(step==SQLITE_DONE)rc=LQ_STALE;
    sqlite3_finalize(s);return rc;
}
/* Recheck the exact acknowledged head inside the deletion transaction.
 * A restored or externally modified DB can reuse revision and occurrence. */
static int head_matches(lq *q,const lq_item *item){
    sqlite3_stmt *s=0;
    if(!prepare(q,&s,"SELECT path,title,artist,track,flags,dur FROM items WHERE occ=? AND pos=0"))return LQ_ERROR;
    int rc=LQ_ERROR;
    if(sqlite3_bind_int64(s,1,item->occurrence)==SQLITE_OK){
        int step=sqlite3_step(s);
        if(step==SQLITE_DONE)rc=LQ_STALE;
        else if(step==SQLITE_ROW){
            lq_song actual={0};const lq_song *m=&item->song;
            if(sqlite3_column_type(s,3)==SQLITE_INTEGER && sqlite3_column_type(s,4)==SQLITE_INTEGER &&
               sqlite3_column_type(s,5)==SQLITE_INTEGER &&
               get_text(s,0,actual.path,sizeof actual.path) && get_text(s,1,actual.title,sizeof actual.title) &&
               get_text(s,2,actual.artist,sizeof actual.artist) &&
               !strcmp(actual.path,m->path) && !strcmp(actual.title,m->title) && !strcmp(actual.artist,m->artist) &&
               sqlite3_column_int64(s,3)==m->track && sqlite3_column_int64(s,4)==m->flags &&
               sqlite3_column_int64(s,5)==m->dur_ms)rc=LQ_OK;
            else rc=LQ_STALE;
        }
    }
    sqlite3_finalize(s);return rc;
}
static int remove_at(lq *q,int64_t rev,int64_t occ,int head,const lq_item *expected,const lq_view *guard){
    if(occ<=0)return LQ_INVALID;
    int n,from,rc=begin_checked(q,rev,&n,guard);if(rc!=LQ_OK)return rc;
    rc=position(q,occ,&from);
    if(rc!=LQ_OK || (head && from!=0))return end(q,rc==LQ_OK?LQ_STALE:rc);
    if(expected && (rc=head_matches(q,expected))!=LQ_OK)return end(q,rc);
    rc=exec2(q,"DELETE FROM items WHERE occ=?1 AND pos=?2",occ,from);
    if(rc==LQ_OK)rc=exec2(q,"UPDATE items SET pos=pos-1 WHERE pos>?1 AND pos<?2",from,n);
    return finish(q,rc);
}
int lq_remove(lq *q,int64_t rev,int64_t occ){return remove_at(q,rev,occ,0,NULL,NULL);}
int lq_confirm_head(lq *q,int64_t rev,int64_t occ){return remove_at(q,rev,occ,1,NULL,NULL);}
int lq_confirm_item(lq *q,int64_t rev,const lq_item *item){
    if(!item || !valid_song(&item->song))return LQ_INVALID;
    return remove_at(q,rev,item->occurrence,1,item,NULL);
}
static int move_at(lq *q,int64_t rev,int64_t occ,size_t to,const lq_view *guard){
    if(occ<=0)return LQ_INVALID;
    int n,from,rc=begin_checked(q,rev,&n,guard);if(rc!=LQ_OK)return rc;
    if(to>=(size_t)n)return end(q,LQ_INVALID);
    rc=position(q,occ,&from);if(rc!=LQ_OK)return end(q,rc);
    if((size_t)from==to)return end(q,LQ_OK);
    rc=exec2(q,"UPDATE items SET pos=-1 WHERE occ=?1 AND pos=?2",occ,from);
    if(rc==LQ_OK)rc=from<(int)to?
        exec2(q,"UPDATE items SET pos=pos-1 WHERE pos>?1 AND pos<=?2",from,(int64_t)to):
        exec2(q,"UPDATE items SET pos=pos+1 WHERE pos>=?1 AND pos<?2",(int64_t)to,from);
    if(rc==LQ_OK)rc=exec2(q,"UPDATE items SET pos=?1 WHERE occ=?2",(int64_t)to,occ);
    return finish(q,rc);
}
int lq_move(lq *q,int64_t rev,int64_t occ,size_t to){return move_at(q,rev,occ,to,NULL);}
static int clear_at(lq *q,int64_t rev,const lq_view *guard){
    int n,rc=begin_checked(q,rev,&n,guard);if(rc!=LQ_OK)return rc;
    if(!n)return end(q,LQ_OK);
    return finish(q,sql(q,"DELETE FROM items")?LQ_OK:LQ_ERROR);
}

int lq_clear(lq *q,int64_t rev){return clear_at(q,rev,NULL);}
int lq_edit(lq *q,const lq_view *expected,int op,int64_t occurrence,size_t to){
    if(!q || !expected || expected->revision<0 || expected->n>LQ_LIMIT ||
       (expected->n && !expected->items))return LQ_INVALID;
    for(size_t i=0;i<expected->n;i++)
        if(expected->items[i].occurrence<=0 || !valid_song(&expected->items[i].song))return LQ_INVALID;
    switch(op){
    case LQ_EDIT_MOVE:return move_at(q,expected->revision,occurrence,to,expected);
    case LQ_EDIT_REMOVE:return remove_at(q,expected->revision,occurrence,0,NULL,expected);
    case LQ_EDIT_CLEAR:return clear_at(q,expected->revision,expected);
    default:return LQ_INVALID;
    }
}
