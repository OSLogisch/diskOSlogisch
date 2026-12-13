/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_slot.h"
#include "local_queue_stock_order.h"
#include "sqlite3.h"
#include <string.h>
#include <limits.h>

#define SLOT -1000
#define SLOT_TEXT "-1000"
static int exec(sqlite3 *d,const char *s){return sqlite3_exec(d,s,0,0,0)==SQLITE_OK;}
static int prep(sqlite3 *d,sqlite3_stmt **s,const char *sql){return sqlite3_prepare_v2(d,sql,-1,s,0)==SQLITE_OK;}
static int key_at(sqlite3_stmt *s,int col,int tr,int cue,int iso,const char *path,int track,int flags){
    const unsigned char *v=sqlite3_column_text(s,col);
    int len=sqlite3_column_bytes(s,col);
    return path && v && len>=0 && (size_t)len==strlen(path) && !memcmp(v,path,(size_t)len) &&
        sqlite3_column_int64(s,tr)==track &&
        ((sqlite3_column_int(s,cue)?1:0)|(sqlite3_column_int(s,iso)?2:0))==flags;
}
static int key(sqlite3_stmt *s,int col,const char *path,int track,int flags){
    return key_at(s,col,col+1,col+2,col+3,path,track,flags);
}
/* Validate the entire original stock list within the SAME write transaction,
 * including shuffled order. Never stage against a stale/rebuilt context. */
static int stock_matches(sqlite3 *d,const lqb_stock *o,int shuffle){
    sqlite3_stmt *s=0;size_t i=0;int rc,result=LQ_ERROR;
    if(!prep(d,&s,o->sources?
        "SELECT ID,PATH,IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0),POS_ID,SONG_TYPE FROM LIST_SONG_0 ORDER BY ID":
        "SELECT ID,PATH,IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0) FROM LIST_SONG_0 ORDER BY ID"))goto done;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        if(i>=o->n || sqlite3_column_int64(s,0)!=o->base[i].id || !key(s,1,o->base[i].path,o->base[i].track,o->base[i].flags)){result=LQ_STALE;goto done;}
        if(o->sources &&
           (o->sources[i].id!=(sqlite3_column_type(s,5)==SQLITE_INTEGER?sqlite3_column_int64(s,5):-1) ||
            o->sources[i].type!=(sqlite3_column_type(s,6)==SQLITE_INTEGER?sqlite3_column_int64(s,6):-1))){
            result=LQ_STALE;goto done;
        }
        i++;
    }
    if(rc!=SQLITE_DONE)goto done;
    if(i!=o->n){result=LQ_STALE;goto done;}
    sqlite3_finalize(s);s=0;
    if(shuffle){
        if(!prep(d,&s,"SELECT POS_ID FROM LIST_SONG_3 ORDER BY ID"))goto done;
        i=0;
        while((rc=sqlite3_step(s))==SQLITE_ROW){
            if(i>=o->n || o->order[i]>=o->n || sqlite3_column_int64(s,0)!=o->base[o->order[i]].id){result=LQ_STALE;goto done;}
            i++;
        }
        if(rc!=SQLITE_DONE)goto done;
        if(i!=o->n){result=LQ_STALE;goto done;}
    }else for(i=0;i<o->n;i++)if(o->order[i]!=i){result=LQ_STALE;goto done;}
    result=LQ_OK;
done: sqlite3_finalize(s);return result;
}
static int ref_key(const lq_view *q,const lqb_stock *o,const lqb_ref *r,const char **path,int *track,int *flags){
    if(r->manual){
        if(r->index>=q->n || q->items[r->index].occurrence!=r->occurrence)return 0;
        const lq_song *m=&q->items[r->index].song;*path=m->path;*track=m->track;*flags=m->flags;
    }else{
        if(r->index>=o->n || o->base[r->index].id!=r->occurrence)return 0;
        const lqb_row *m=&o->base[r->index];*path=m->path;*track=m->track;*flags=m->flags;
    }
    return *path && **path && *track>=0 && *flags>=0 && *flags<=3 && (!*flags || *track>0);
}
enum { COL_M3U=1,COL_M3U_PATH=2,COL_NAME_CODE=4,COL_TITLE_CODE=8,COL_ADD_TIME=16 };
static int slot_columns(sqlite3 *d){
    sqlite3_stmt *s=0;int found=0,rc;
    const char *names[]={"IS_M3U","M3U_PATH","NAME_CODE","TITLE_CODE","ADD_TIME"};
    if(!prep(d,&s,"PRAGMA table_info(CUSTOM_PLAYLIST)"))return -1;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        const unsigned char *n=sqlite3_column_text(s,1);
        if(n)for(unsigned i=0;i<sizeof names/sizeof names[0];i++)
            if(!sqlite3_stricmp((const char*)n,names[i])){found|=1u<<i;break;}
    }
    sqlite3_finalize(s);return rc==SQLITE_DONE?found:-1;
}
/* A short lock held by stock during a transition is not a permanent
 * stage failure. Let SQLite retry only SQLITE_BUSY, never re-send IPC or
 * repeat a committed transaction. One budget covers every smaller-window
 * attempt, and a revoked live fence stops the wait immediately. */
typedef struct {lqs_fence fence;void *ctx;int remaining,revoked;} stage_busy;
static int wait_busy(void *v,int attempts){
    (void)attempts;stage_busy *b=v;
    if(!b->fence(b->ctx)){b->revoked=1;return 0;}
    if(b->remaining<=0)return 0;
    int ms=b->remaining<15?b->remaining:15;
    b->remaining-=ms;
    sqlite3_sleep(ms);
    if(!b->fence(b->ctx)){b->revoked=1;return 0;}
    return 1;
}
static int stage_range(const char *db,const lq_view *q,const lqb_stock *o,const lqb_plan *p,
                       const lqb_stock *guard,int shuffle,size_t first,size_t count,int probe,int slot_idle,
                       lqs_fence fence,void *ctx,stage_busy *busy,int *source_id){
    if(source_id)*source_id=0;
    if(!db || !q || (q->n && !q->items) || q->n>LQ_LIMIT || !o || !o->base || !o->order || !o->n || o->n>LQB_STOCK_LIMIT || o->current>=o->n ||
       !p || !p->rows || !p->n || p->n>LQB_STOCK_LIMIT || p->revision!=q->revision || (q->n ? (!p->rows[0].manual || p->rows[0].index!=0) : p->rows[0].manual) ||
       !guard || !guard->base || !guard->order || !guard->n || guard->n>LQB_STOCK_LIMIT || guard->current>=guard->n ||
       !count || first>=p->n || count>p->n-first ||
       (shuffle!=0 && shuffle!=1) || (probe!=0 && probe!=1) || (!probe && !slot_idle))return LQ_INVALID;
    if(fence && !fence(ctx))return LQ_STALE;
    sqlite3 *d=0;sqlite3_stmt *s=0,*ins=0;int result=LQ_ERROR,rc;
    if(sqlite3_open_v2(db,&d,SQLITE_OPEN_READWRITE,0)!=SQLITE_OK)goto done;
    if(!probe && busy && busy->fence)sqlite3_busy_handler(d,wait_busy,busy);
    else sqlite3_busy_timeout(d,0);
    sqlite3_extended_result_codes(d,1);
    if(!exec(d,"BEGIN IMMEDIATE"))goto done;
    result=stock_matches(d,guard,shuffle);if(result!=LQ_OK)goto done;
    if(fence && !fence(ctx)){result=LQ_STALE;goto done;}
    result=LQ_ERROR;
    /* Only the existing diskOS-owned slot may be replaced. Do not adopt a
     * conflicting registry entry, an orphaned membership or another seq-0 slot. */
    if(!prep(d,&s,"SELECT LIST_ID,LIST_NAME FROM CUSTOM_PLAYLIST_INDEX ORDER BY LIST_ID LIMIT 1"))goto done;
    rc=sqlite3_step(s);
    if(rc==SQLITE_ROW && sqlite3_column_int64(s,0)==SLOT){
        const unsigned char *name=sqlite3_column_text(s,1);
        if(!name || sqlite3_column_bytes(s,1)!=11 || memcmp(name,"diskos-book",11)){result=LQ_STALE;goto done;}
    }else if(rc==SQLITE_DONE || (rc==SQLITE_ROW && sqlite3_column_int64(s,0)>SLOT)){
        sqlite3_finalize(s);s=0;
        if(!prep(d,&s,"SELECT 1 FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=" SLOT_TEXT " LIMIT 1"))goto done;
        rc=sqlite3_step(s);if(rc!=SQLITE_DONE){if(rc==SQLITE_ROW)result=LQ_STALE;goto done;}
        sqlite3_finalize(s);s=0;
        if(!exec(d,"INSERT INTO CUSTOM_PLAYLIST_INDEX(LIST_ID,LIST_NAME,M3U_PATH) VALUES(" SLOT_TEXT ",'diskos-book','')"))goto done;
    }else{if(rc==SQLITE_ROW)result=LQ_STALE;goto done;}
    sqlite3_finalize(s);s=0;
    int cols=slot_columns(d);if(cols<0)goto done;
    int m3u=!!(cols&COL_M3U),m3up=!!(cols&COL_M3U_PATH);
    int nc=!!(cols&COL_NAME_CODE),tc=!!(cols&COL_TITLE_CODE),at=!!(cols&COL_ADD_TIME);
    if(m3u!=m3up || nc!=tc)goto done;
    /* Modern V2.57-shaped schema. Legacy fixtures/older tables retain
     * their previous conservative probe. No ALTER/trigger/schema writes. */
    int ranked=m3u && nc && tc;
    if(ranked && !at)goto done;
    if(source_id && (!ranked || !guard->sources || probe)){result=LQS_UNSUPPORTED;goto done;}
    /* Stock copies CUSTOM_PLAYLIST.ID into LIST_SONG_0.POS_ID.
     * Deleting the highest SQLite INTEGER PRIMARY KEY can reuse its ID
     * on the next insert. Two consecutive copies of the very same song
     * would then have indistinguishable source IDs and active ordinals.
     * Allocate above the old slot and library IDs BEFORE deleting it.
     * Keep IDs within stock's signed 32-bit range. */
    sqlite3_int64 first_id=0;
    if(!prep(d,&s,"SELECT max(coalesce((SELECT max(ID) FROM CUSTOM_PLAYLIST),0),"
                  "coalesce((SELECT max(ID) FROM SONG),0),0)") ||
       sqlite3_step(s)!=SQLITE_ROW)goto done;
    first_id=sqlite3_column_int64(s,0);
    sqlite3_finalize(s);s=0;
    /* A retired slot may already have been removed by another stock
     * action. Do not recycle a source ID still in the active list. */
    if(guard->sources)for(size_t i=0;i<guard->n;i++)
        if(guard->sources[i].id>first_id)first_id=guard->sources[i].id;
    if(first_id<0 || first_id>INT_MAX-(sqlite3_int64)count){result=LQ_FULL;goto done;}
    ++first_id;
    if(fence && !fence(ctx)){result=LQ_STALE;goto done;}
    if(!exec(d,"DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=" SLOT_TEXT))goto done;
    /* Exact identity and real metadata, including cue offset and M3U fields.
     * A track absent from SONG (e.g. a playlist-only entry) is refused for now. */
    const char *where="SELECT ID FROM SONG WHERE PATH=?1 AND IFNULL(TRACK,0)=?2 AND (CASE WHEN IS_CUE THEN 1 ELSE 0 END)=?3 AND (CASE WHEN IS_ISO THEN 1 ELSE 0 END)=?4 LIMIT 2";
    if(!prep(d,&s,where) || !prep(d,&ins,ranked?
        "INSERT INTO CUSTOM_PLAYLIST(ID,PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH,NAME_CODE,TITLE_CODE) SELECT ?3," SLOT_TEXT ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IFNULL(IS_CUE,0),IFNULL(IS_ISO,0),IS_DSD,OFFSET,CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END,ALBUM_ARTIST,IFNULL(IS_M3U,0),IFNULL(M3U_PATH,''),?2,?2 FROM SONG WHERE ID=?1":
        m3u?
        "INSERT INTO CUSTOM_PLAYLIST(ID,PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST,IS_M3U,M3U_PATH) SELECT ?2," SLOT_TEXT ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END,ALBUM_ARTIST,IFNULL(IS_M3U,0),IFNULL(M3U_PATH,'') FROM SONG WHERE ID=?1":
        "INSERT INTO CUSTOM_PLAYLIST(ID,PLAYLIST_ID,PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,DURATION,ALBUM_ARTIST) SELECT ?2," SLOT_TEXT ",PATH,NAME,TITLE,ALBUM,ARTIST,GENRE,DISC,TRACK,IS_CUE,IS_ISO,IS_DSD,OFFSET,CASE WHEN DURATION>0 THEN DURATION ELSE 86400000 END,ALBUM_ARTIST FROM SONG WHERE ID=?1"))goto done;
    for(size_t i=0;i<count;i++){
        /* Bounded check cost for large lists, independent of SQL schema. */
        if(fence && !(i%32u) && !fence(ctx)){result=LQ_STALE;goto done;}
        const char *path;int tr,flags;
        if(!ref_key(q,o,&p->rows[first+i],&path,&tr,&flags)){result=LQ_INVALID;goto done;}
        if(sqlite3_reset(s)!=SQLITE_OK || sqlite3_bind_text(s,1,path,-1,SQLITE_TRANSIENT)!=SQLITE_OK || sqlite3_bind_int(s,2,tr)!=SQLITE_OK ||
           sqlite3_bind_int(s,3,!!(flags&1))!=SQLITE_OK || sqlite3_bind_int(s,4,!!(flags&2))!=SQLITE_OK)goto done;
        rc=sqlite3_step(s);if(rc!=SQLITE_ROW){if(rc==SQLITE_DONE)result=LQ_STALE;goto done;}
        sqlite3_int64 id=sqlite3_column_int64(s,0);rc=sqlite3_step(s);
        if(rc!=SQLITE_DONE || id<=0){if(rc==SQLITE_ROW || rc==SQLITE_DONE)result=LQ_STALE;goto done;}
        if(sqlite3_reset(ins)!=SQLITE_OK || sqlite3_bind_int64(ins,1,id)!=SQLITE_OK ||
           sqlite3_bind_int64(ins,ranked?3:2,first_id+(sqlite3_int64)i)!=SQLITE_OK)goto done;
        if(ranked){
            unsigned char code[4];lqso_rank(i,code);
            if(sqlite3_bind_blob(ins,2,code,sizeof code,SQLITE_TRANSIENT)!=SQLITE_OK)goto done;
        }
        rc=sqlite3_step(ins);
        if(rc!=SQLITE_DONE || sqlite3_changes(d)!=1){if(rc==SQLITE_CONSTRAINT_UNIQUE || rc==SQLITE_CONSTRAINT_PRIMARYKEY || rc==SQLITE_DONE)result=LQS_UNSUPPORTED;goto done;}
    }
    sqlite3_finalize(s);s=0;sqlite3_finalize(ins);ins=0;
    /* Recheck fresh source IDs on every schema; on V2.57 also verify
     * exact BLOB ranks. A trigger must not silently recycle an identity. */
    if(!prep(d,&s,ranked?
        "SELECT ID,NAME_CODE,TITLE_CODE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1 ORDER BY ID":
        "SELECT ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1 ORDER BY ID") ||
       sqlite3_bind_int(s,1,SLOT)!=SQLITE_OK)goto done;
    size_t verified=0;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        unsigned char code[4];lqso_rank(verified,code);
        if(verified>=count || sqlite3_column_int64(s,0)!=first_id+(sqlite3_int64)verified ||
           (ranked && (sqlite3_column_type(s,1)!=SQLITE_BLOB || sqlite3_column_type(s,2)!=SQLITE_BLOB ||
            sqlite3_column_bytes(s,1)!=4 || sqlite3_column_bytes(s,2)!=4 ||
            memcmp(sqlite3_column_blob(s,1),code,4) || memcmp(sqlite3_column_blob(s,2),code,4)))){
            result=LQS_UNSUPPORTED;goto done;
        }
        verified++;
    }
    if(rc!=SQLITE_DONE)goto done;
    if(verified!=count){result=LQS_UNSUPPORTED;goto done;}
    sqlite3_finalize(s);s=0;
    if(ranked){
        if(!prep(d,&s,LQSO_QUERY) || sqlite3_bind_int(s,1,5)!=SQLITE_OK || sqlite3_bind_int(s,2,SLOT)!=SQLITE_OK)goto done;
    }else{
        /* Legacy query shape: a PATH index can reorder rows. */
        if(!prep(d,&s,"SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=" SLOT_TEXT))goto done;
    }
    size_t i=0;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        const char *path;int tr,flags;
        if(i>=count || !ref_key(q,o,&p->rows[first+i],&path,&tr,&flags) ||
           !(ranked?key_at(s,1,8,9,10,path,tr,flags):key(s,0,path,tr,flags))){result=LQS_UNSUPPORTED;goto done;}
        i++;
    }
    if(rc!=SQLITE_DONE)goto done;
    if(i!=count){result=LQS_UNSUPPORTED;goto done;}
    sqlite3_finalize(s);s=0;
    if(fence && !fence(ctx)){result=LQ_STALE;goto done;}
    if(exec(d,probe?"ROLLBACK":"COMMIT")){
        result=LQ_OK;
        if(source_id)*source_id=(int)first_id;
    }
done:
    sqlite3_finalize(s);sqlite3_finalize(ins);
    if(d){if(!sqlite3_get_autocommit(d))exec(d,"ROLLBACK");sqlite3_close(d);}
    return result!=LQ_OK && busy && busy->revoked?LQ_STALE:result;
}

int lqs_stage_fenced(const char *db,const lq_view *q,const lqb_stock *o,const lqb_plan *p,int shuffle,int head_only,int probe,int slot_idle,lqs_fence fence,void *ctx){
    if(!q || !q->n || !p || (head_only!=0 && head_only!=1))return LQ_INVALID;
    stage_busy busy={fence,ctx,LQB_LIVE_WAIT_MS,0};
    return stage_range(db,q,o,p,o,shuffle,0,head_only?1:p->n,probe,slot_idle,fence,ctx,&busy,NULL);
}
int lqs_stage_identified(const char *db,const lq_view *q,const lqb_stock *o,const lqb_plan *p,
                        const lqb_stock *guard,int shuffle,size_t first,size_t count,int slot_idle,
                        int *source_id,lqs_fence fence,void *ctx){
    if(!source_id)return LQ_INVALID;
    stage_busy busy={fence,ctx,LQB_LIVE_WAIT_MS,0};
    return stage_range(db,q,o,p,guard,shuffle,first,count,0,slot_idle,fence,ctx,&busy,source_id);
}
int lqs_stage_one_identified(const char *db,const lq_view *q,const lqb_stock *o,const lqb_plan *p,
                            const lqb_stock *guard,int shuffle,size_t first,int slot_idle,
                            int *source_id,lqs_fence fence,void *ctx){
    return lqs_stage_identified(db,q,o,p,guard,shuffle,first,1,slot_idle,source_id,fence,ctx);
}
int lqs_stage(const char *db,const lq_view *q,const lqb_stock *o,const lqb_plan *p,int shuffle,int head_only,int probe,int slot_idle){
    return lqs_stage_fenced(db,q,o,p,shuffle,head_only,probe,slot_idle,NULL,NULL);
}
/* Attempt the complete remaining window first. A constraint/order mismatch
 * alone permits smaller windows; lock, missing song, stale guard or IO error
 * must stop immediately. Each attempt is atomic and rechecks the live list.
 * Bound the extra work after a failed large copy (64,32,...,1). No dedup. */
int lqs_stage_segment_fenced(const char *db,const lq_view *q,const lqb_stock *o,const lqb_plan *p,
                      const lqb_stock *guard,int shuffle,size_t first,int probe,int slot_idle,size_t *staged,
                      lqs_fence fence,void *ctx){
    if(!staged)return LQ_INVALID;
    *staged=0;
    if(!p || first>=p->n)return LQ_INVALID;
    size_t count=p->n-first;
    stage_busy busy={fence,ctx,LQB_LIVE_WAIT_MS,0};
    for(;;){
        int rc=stage_range(db,q,o,p,guard,shuffle,first,count,probe,slot_idle,fence,ctx,&busy,NULL);
        if(rc==LQ_OK){*staged=count;return rc;}
        if(rc!=LQS_UNSUPPORTED || count==1)return rc;
        count=count>128?64:count/2;
    }
}

int lqs_stage_segment(const char *db,const lq_view *q,const lqb_stock *o,const lqb_plan *p,
                      const lqb_stock *guard,int shuffle,size_t first,int probe,int slot_idle,size_t *staged){
    return lqs_stage_segment_fenced(db,q,o,p,guard,shuffle,first,probe,slot_idle,staged,NULL,NULL);
}
int lqs_probe_plan(const char *db,const lq_view *q,const lqb_stock *o,
                   const lqb_plan *p,int shuffle,size_t max_windows,lqs_probe_summary *out){
    if(!out)return LQ_INVALID;
    *out=(lqs_probe_summary){0};
    if(!p || !q || !q->n || !p->n || q->n>p->n || !max_windows || max_windows>LQS_PROBE_WINDOWS)return LQ_INVALID;
    int rc=lqs_stage(db,q,o,p,shuffle,0,1,0);
    size_t staged=0;
    if(rc==LQ_OK)staged=p->n;
    else if(rc==LQS_UNSUPPORTED){
        lqb_plan prefix=*p;prefix.n=q->n;
        rc=lqs_stage_segment(db,q,o,&prefix,o,shuffle,0,1,0,&staged);
    }
    if(rc!=LQ_OK)return rc;
    out->checked=out->first=staged;out->windows=1;
    while(out->checked<p->n && out->windows<max_windows){
        rc=lqs_stage_segment(db,q,o,p,o,shuffle,out->checked,1,0,&staged);
        if(rc!=LQ_OK)return rc;
        if(!staged || staged>p->n-out->checked)return LQ_ERROR;
        out->checked+=staged;out->windows++;
    }
    return LQ_OK;
}
