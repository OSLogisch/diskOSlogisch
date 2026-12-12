/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_actions.h"
#include "sqlite3.h"
#include <string.h>
#include <limits.h>
static void trim(char *s){
    char *p=s;while(*p==' '||*p=='\t')p++;
    if(p!=s)memmove(s,p,strlen(p)+1);
    size_t n=strlen(s);while(n && (s[n-1]==' '||s[n-1]=='\t'||s[n-1]=='\r'||s[n-1]=='\n'))s[--n]=0;
}
static int copy_text(sqlite3_stmt *s,int i,char *out,size_t cap,int truncate){
    const unsigned char *p=sqlite3_column_text(s,i);int n=sqlite3_column_bytes(s,i);
    if(!p || n<0 || memchr(p,0,(size_t)n) || (!truncate && (size_t)n>=cap))return 0;
    size_t len=(size_t)n<cap?(size_t)n:cap-1;
    memcpy(out,p,len);out[len]=0;return 1;
}
static int decode(sqlite3_stmt *s,const lqa_selection *selected,int playlist,lq_song *song){
    sqlite3_int64 tr=sqlite3_column_int64(s,3),du=sqlite3_column_int64(s,6);
    song->flags=(sqlite3_column_int(s,4)?1:0)|(sqlite3_column_int(s,5)?2:0);
    if(tr<0 || tr>INT_MAX || (song->flags && !tr) || du<0 || du>INT_MAX ||
       !copy_text(s,0,song->path,sizeof song->path,0) || !song->path[0] ||
       !copy_text(s,1,song->title,sizeof song->title,1) || !copy_text(s,2,song->artist,sizeof song->artist,1))return LQ_ERROR;
    song->track=(int)tr;song->dur_ms=(int)du;trim(song->title);trim(song->artist);
    if(sqlite3_column_int64(s,7)!=selected->id ||
       ((!playlist || selected->track>=0) && song->track!=selected->track) ||
       strcmp(song->title,selected->title) || strcmp(song->artist,selected->artist))return LQ_STALE;
    return LQ_OK;
}
static int resolve_set(const char *db,int64_t pid,const lqa_selection *selected,size_t n,lq_song *out,int single){
    if(!out || !n)return LQ_INVALID;
    if(n>LQ_LIMIT)return LQ_FULL;
    memset(out,0,n*sizeof *out);
    if(!db || !selected || pid<0 || (single && (pid<=0 || n!=1)))return LQ_INVALID;
    for(size_t i=0;i<n;i++)if(selected[i].id<=0 || selected[i].track<(pid?-1:0) ||
        !memchr(selected[i].title,0,sizeof selected[i].title) || !memchr(selected[i].artist,0,sizeof selected[i].artist))return LQ_INVALID;
    sqlite3 *d=0;sqlite3_stmt *s=0,*match=0;int rc,result=LQ_ERROR;
    if(sqlite3_open_v2(db,&d,SQLITE_OPEN_READONLY,0)!=SQLITE_OK)goto done;
    sqlite3_busy_timeout(d,0);
    if(sqlite3_exec(d,"BEGIN",0,0,0)!=SQLITE_OK)goto done;
    const char *sql=single?
        "SELECT PATH,IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0),IFNULL(DURATION,0),ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?1 AND ID=?2":
        pid?
        "SELECT PATH,IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0),IFNULL(DURATION,0),ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=? ORDER BY ID":
        "SELECT PATH,IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0),IFNULL(DURATION,0),ID FROM SONG WHERE ID=? AND lower(PATH) NOT LIKE '%.m4b'";
    if(sqlite3_prepare_v2(d,sql,-1,&s,0)!=SQLITE_OK)goto done;
    if(pid && (sqlite3_bind_int64(s,1,pid)!=SQLITE_OK ||
       sqlite3_prepare_v2(d,"SELECT count(*) FROM SONG WHERE PATH=?1 AND IFNULL(TRACK,0)=?2 AND (CASE WHEN IS_CUE THEN 1 ELSE 0 END)=?3 AND (CASE WHEN IS_ISO THEN 1 ELSE 0 END)=?4 AND lower(PATH) NOT LIKE '%.m4b'",-1,&match,0)!=SQLITE_OK))goto done;
    if(single && sqlite3_bind_int64(s,2,selected[0].id)!=SQLITE_OK)goto done;
    for(size_t i=0;i<n;i++){
        result=LQ_ERROR;
        if(!pid && (sqlite3_reset(s)!=SQLITE_OK || sqlite3_bind_int64(s,1,selected[i].id)!=SQLITE_OK))goto done;
        rc=sqlite3_step(s);if(rc!=SQLITE_ROW){if(rc==SQLITE_DONE)result=LQ_STALE;goto done;}
        result=decode(s,&selected[i],pid!=0,&out[i]);if(result!=LQ_OK)goto done;
        result=LQ_ERROR;
        if(pid){
            if(sqlite3_reset(match)!=SQLITE_OK || sqlite3_bind_text(match,1,out[i].path,-1,SQLITE_TRANSIENT)!=SQLITE_OK ||
               sqlite3_bind_int(match,2,out[i].track)!=SQLITE_OK || sqlite3_bind_int(match,3,!!(out[i].flags&1))!=SQLITE_OK ||
               sqlite3_bind_int(match,4,!!(out[i].flags&2))!=SQLITE_OK || sqlite3_step(match)!=SQLITE_ROW)goto done;
            if(sqlite3_column_int64(match,0)!=1){result=LQ_STALE;goto done;}
            if(sqlite3_step(match)!=SQLITE_DONE)goto done;
        }else if(sqlite3_step(s)!=SQLITE_DONE)goto done;
    }
    if(pid){rc=sqlite3_step(s);if(rc!=SQLITE_DONE){result=rc==SQLITE_ROW?LQ_STALE:LQ_ERROR;goto done;}}
    result=LQ_OK;
done:
    sqlite3_finalize(s);sqlite3_finalize(match);if(d)sqlite3_close(d);
    if(result!=LQ_OK)memset(out,0,n*sizeof *out);
    return result;
}
int lqa_resolve_many(const char *db,int64_t pid,const lqa_selection *selected,size_t n,lq_song *out){
    return resolve_set(db,pid,selected,n,out,0);
}
int lqa_resolve(const char *db,const lqa_selection *selected,lq_song *out){
    return resolve_set(db,0,selected,1,out,0);
}
int lqa_resolve_playlist_track(const char *db,int64_t pid,const lqa_selection *selected,lq_song *out){
    return resolve_set(db,pid,selected,1,out,1);
}
