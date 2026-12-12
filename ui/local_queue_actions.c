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
int lqa_resolve(const char *db,const lqa_selection *selected,lq_song *out){
    if(!out)return LQ_INVALID;
    memset(out,0,sizeof *out);
    if(!db || !selected || selected->id<=0 || selected->track<0 ||
       !memchr(selected->title,0,sizeof selected->title) || !memchr(selected->artist,0,sizeof selected->artist))return LQ_INVALID;
    sqlite3 *d=0;sqlite3_stmt *s=0;int rc,result=LQ_ERROR;lq_song song={0};
    if(sqlite3_open_v2(db,&d,SQLITE_OPEN_READONLY,0)!=SQLITE_OK)goto done;
    sqlite3_busy_timeout(d,0);
    if(sqlite3_prepare_v2(d,"SELECT PATH,IFNULL(TITLE,IFNULL(NAME,'Untitled')),IFNULL(ARTIST,''),IFNULL(TRACK,0),IFNULL(IS_CUE,0),IFNULL(IS_ISO,0),IFNULL(DURATION,0) FROM SONG WHERE ID=? AND lower(PATH) NOT LIKE '%.m4b'",-1,&s,0)!=SQLITE_OK)goto done;
    if(sqlite3_bind_int(s,1,selected->id)!=SQLITE_OK)goto done;
    rc=sqlite3_step(s);if(rc!=SQLITE_ROW){if(rc==SQLITE_DONE)result=LQ_STALE;goto done;}
    sqlite3_int64 tr=sqlite3_column_int64(s,3),du=sqlite3_column_int64(s,6);
    song.flags=(sqlite3_column_int(s,4)?1:0)|(sqlite3_column_int(s,5)?2:0);
    if(tr<0 || tr>INT_MAX || (song.flags && !tr) || du<0 || du>INT_MAX ||
       !copy_text(s,0,song.path,sizeof song.path,0) || !song.path[0] ||
       !copy_text(s,1,song.title,sizeof song.title,1) || !copy_text(s,2,song.artist,sizeof song.artist,1))goto done;
    song.track=(int)tr;song.dur_ms=(int)du;trim(song.title);trim(song.artist);
    if(song.track!=selected->track || strcmp(song.title,selected->title) || strcmp(song.artist,selected->artist)){result=LQ_STALE;goto done;}
    if(sqlite3_step(s)!=SQLITE_DONE)goto done;
    *out=song;result=LQ_OK;
done:
    sqlite3_finalize(s);if(d)sqlite3_close(d);return result;
}
