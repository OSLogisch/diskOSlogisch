/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PLAYLIST_SYNC_H
#define DISKOS_SERVER_PLAYLIST_SYNC_H
#include "server_playlist_import.h"
#include <stdint.h>
typedef struct {
    long pid;long long uid;char token[33],name[SPL_NAME];
    unsigned count;sqlite3_int64 row[SPL_MAX];char path[SPL_MAX][SPL_PATH];
} sps_snapshot;
static inline int sps_text(sqlite3_stmt *s,int col,char *out,size_t cap){
    const unsigned char *p=sqlite3_column_text(s,col);int n=sqlite3_column_bytes(s,col);
    if(!p||n<=0||(size_t)n>=cap||memchr(p,0,(size_t)n))return 0;
    for(int i=0;i<n;i++)if(p[i]<32||p[i]==127)return 0;
    memcpy(out,p,(size_t)n);out[n]=0;return 1;
}
/* Read one explicit existing playlist. No inference from names or recyclable
 * IDs. Ordinary files in the disposable SD folder only for this proof. */
static inline int sps_read(sqlite3 *d,long pid,const char *root,sps_snapshot *v){
    memset(v,0,sizeof *v);v->pid=pid;
    sqlite3_stmt *s=NULL;int ok=0;
    if(pid<=0||sqlite3_prepare_v2(d,"SELECT p.NAME,e.UID,e.TOKEN FROM PLAYLIST_INFO p JOIN DISKOS_PL_EXPORT e ON e.PID=p.ID WHERE p.ID=?;",-1,&s,NULL)!=SQLITE_OK)goto done;
    if(sqlite3_bind_int64(s,1,pid)!=SQLITE_OK||sqlite3_step(s)!=SQLITE_ROW||!sps_text(s,0,v->name,sizeof v->name)||!sps_text(s,2,v->token,sizeof v->token))goto done;
    v->uid=sqlite3_column_int64(s,1);
    if(v->uid<=0||strlen(v->token)!=32||strspn(v->token,"0123456789abcdef")!=32||sqlite3_step(s)!=SQLITE_DONE)goto done;
    if(sqlite3_finalize(s)!=SQLITE_OK){s=NULL;goto done;}s=NULL;
    if(sqlite3_prepare_v2(d,"SELECT ID,PATH,IFNULL(IS_CUE,0),IFNULL(IS_ISO,0) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=? ORDER BY ID;",-1,&s,NULL)!=SQLITE_OK||sqlite3_bind_int64(s,1,pid)!=SQLITE_OK)goto done;
    int rc;size_t prefix=strlen(root);
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        unsigned i=v->count;if(i>=SPL_MAX||sqlite3_column_int(s,2)||sqlite3_column_int(s,3)||!sps_text(s,1,v->path[i],SPL_PATH))goto done;
        if(strncmp(v->path[i],root,prefix)||v->path[i][prefix]!='/'||!spl_relative(v->path[i]+prefix+1)||strlen(v->path[i]+prefix+1)>450)goto done;
        v->row[i]=sqlite3_column_int64(s,0);if(v->row[i]<=0)goto done;
        for(unsigned j=0;j<i;j++)if(!strcmp(v->path[i],v->path[j]))goto done;
        v->count++;
    }
    ok=rc==SQLITE_DONE&&v->count>0;
done:
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    return ok;
}
static inline int sps_equal(const sps_snapshot *a,const sps_snapshot *b){
    if(a->pid!=b->pid||a->uid!=b->uid||strcmp(a->token,b->token)||strcmp(a->name,b->name)||a->count!=b->count)return 0;
    for(unsigned i=0;i<a->count;i++)if(a->row[i]!=b->row[i]||strcmp(a->path[i],b->path[i]))return 0;
    return 1;
}
static inline int sps_subset(const sps_snapshot *old,const spl_draft *next){
    if(!next->count||next->count>old->count||strcmp(next->name,"Native"))return 0;
    for(unsigned i=0;i<next->count;i++){
        int found=0;
        for(unsigned j=0;j<old->count;j++)if(!strcmp(next->path[i],old->path[j]))found++;
        if(found!=1)return 0;
        for(unsigned j=0;j<i;j++)if(!strcmp(next->path[i],next->path[j]))return 0;
    }
    return 1;
}
/* 1 changed, 2 unchanged, 0 stale/unsupported, -1 database failure.
 * Membership replacement is transactional and preserves playlist identity,
 * name and UID. Occurrence row IDs may change; no active queue is modified. */
static inline int sps_apply(sqlite3 *d,const char *root,const sps_snapshot *old,const spl_draft *next,int (*add)(long,const char*,int*)){
    if(!d||!sps_subset(old,next)||!sqlite3_get_autocommit(d))return 0;
    if(sqlite3_exec(d,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK)return -1;
    int result=-1;sqlite3_stmt *s=NULL;sps_snapshot *now=malloc(sizeof *now);
    if(!now)goto done;
    if(!sps_read(d,old->pid,root,now)||!sps_equal(old,now)){result=0;goto done;}
    int same=next->count==old->count;
    for(unsigned i=0;i<next->count;i++){
        if(strcmp(next->path[i],old->path[i]))same=0;
        int n=0;
        if(!spl_count(d,"SELECT COUNT(*) FROM SONG WHERE PATH=? COLLATE BINARY;",next->path[i],&n))goto done;
        if(n!=1){result=0;goto done;}
        if(!spl_count(d,"SELECT COUNT(*) FROM SONG WHERE PATH=? COLLATE BINARY AND IFNULL(IS_CUE,0)=0 AND IFNULL(IS_ISO,0)=0;",next->path[i],&n))goto done;
        if(n!=1){result=0;goto done;}
    }
    if(same){result=2;goto done;}
    if(sqlite3_prepare_v2(d,"DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?;",-1,&s,NULL)!=SQLITE_OK||sqlite3_bind_int64(s,1,old->pid)!=SQLITE_OK||sqlite3_step(s)!=SQLITE_DONE||sqlite3_changes(d)!=(int)old->count)goto done;
    if(sqlite3_finalize(s)!=SQLITE_OK){s=NULL;goto done;}s=NULL;
    for(unsigned i=0;i<next->count;i++){int hard=0;if(!add(old->pid,next->path[i],&hard)||hard||sqlite3_changes(d)!=1)goto done;}
    if(!sps_read(d,old->pid,root,now)||now->uid!=old->uid||strcmp(now->token,old->token)||strcmp(now->name,old->name)||now->count!=next->count)goto done;
    for(unsigned i=0;i<next->count;i++)if(strcmp(now->path[i],next->path[i]))goto done;
    if(sqlite3_exec(d,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK){free(now);return 1;}
done:
    sqlite3_finalize(s);free(now);
    if(sqlite3_exec(d,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK)return -1;
    return result;
}
#endif
