/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PLAYLIST_SYNC_H
#define DISKOS_SERVER_PLAYLIST_SYNC_H
#include "server_playlist_import.h"
#include <stdint.h>
#define SPS_BATCH SP_NATIVE_SLOTS
#define SPS_CATALOG_MAX SP_NATIVE_CATALOG
typedef struct {unsigned count,truncated;char path[SPS_CATALOG_MAX][SPL_PATH];} sps_catalog;
typedef struct {
    long pid;long long uid;char token[33],name[SPL_NAME];
    unsigned count;sqlite3_int64 row[SPL_MAX];char path[SPL_MAX][SPL_PATH];
} sps_snapshot;
_Static_assert(SP_NATIVE_MANAGED_PAGE_EXISTING+2<=SPS_BATCH,"managed page plus create slots");
_Static_assert(sizeof(sps_snapshot)*SP_NATIVE_MANAGED_PAGE_EXISTING<=SP_NATIVE_SNAPSHOT_BUDGET,"full managed page must fit snapshot budget");
static inline int sps_text(sqlite3_stmt *s,int col,char *out,size_t cap){
    const unsigned char *p=sqlite3_column_text(s,col);int n=sqlite3_column_bytes(s,col);
    if(!p||n<=0||(size_t)n>=cap||memchr(p,0,(size_t)n))return 0;
    for(int i=0;i<n;i++)if(p[i]<32||p[i]==127)return 0;
    memcpy(out,p,(size_t)n);out[n]=0;return 1;
}
static inline int sps_name(const char *p){
    size_t n=strlen(p);
    if(!n||n>=SPL_NAME||p[0]=='.'||p[0]==' '||p[n-1]==' '||strpbrk(p,"\\/:*?\"<>|"))return 0;
    for(size_t i=0;i<n;i++)if((unsigned char)p[i]<32||(unsigned char)p[i]==127)return 0;
    return 1;
}
static inline int sps_path(const char *root,const char *path){
    size_t n=strlen(root);
    return !strncmp(path,root,n)&&path[n]=='/'&&strlen(path+n+1)<=450&&spl_relative(path+n+1);
}
static inline int sps_catalog_page(sqlite3 *d,const char *root,unsigned page,sps_catalog *out){
    memset(out,0,sizeof *out);sqlite3_stmt *s=NULL;int ok=0,rc=SQLITE_ERROR;unsigned seen=0;
    /* Bound returned candidates and use exact prefix, never LIKE wildcards. */
    const char *sql="SELECT PATH FROM SONG WHERE substr(PATH,1,length(?1)+1)=?1||'/' GROUP BY PATH COLLATE BINARY HAVING COUNT(*)=1 AND MAX(IFNULL(IS_CUE,0))=0 AND MAX(IFNULL(IS_ISO,0))=0 ORDER BY PATH COLLATE BINARY LIMIT ?2 OFFSET ?3;";
    if(sqlite3_prepare_v2(d,sql,-1,&s,NULL)!=SQLITE_OK||sqlite3_bind_text(s,1,root,-1,SQLITE_STATIC)!=SQLITE_OK||
       sqlite3_bind_int(s,2,SPS_CATALOG_MAX+1)!=SQLITE_OK||sqlite3_bind_int64(s,3,(sqlite3_int64)page*SPS_CATALOG_MAX)!=SQLITE_OK)goto done;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        if(seen++>=SPS_CATALOG_MAX){out->truncated=1;break;}
        char path[SPL_PATH];if(!sps_text(s,0,path,sizeof path)||!sps_path(root,path))continue;
        if(out->count>=SPS_CATALOG_MAX)goto done;
        strcpy(out->path[out->count++],path);
    }
    ok=rc==SQLITE_DONE||out->truncated;
    if(ok&&page)out->truncated=1;
done:if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;return ok;
}
static inline int sps_catalog_read(sqlite3 *d,const char *root,sps_catalog *out){
    return sps_catalog_page(d,root,0,out);
}
static inline int sps_managed_page(sqlite3 *d,unsigned page,long *pids,unsigned cap,unsigned *count,int *partial){
    *count=0;*partial=page>0;sqlite3_stmt *s=NULL;int ok=0,rc=SQLITE_ERROR;
    const char *sql="SELECT ID FROM PLAYLIST_INFO WHERE ID BETWEEN 1 AND 2147483647 "
                    "AND substr(NAME,1,1)<>char(1) ORDER BY ID LIMIT ?1 OFFSET ?2;";
    if(sqlite3_prepare_v2(d,sql,-1,&s,NULL)!=SQLITE_OK||
       sqlite3_bind_int64(s,1,(sqlite3_int64)cap+1)!=SQLITE_OK||
       sqlite3_bind_int64(s,2,(sqlite3_int64)page*cap)!=SQLITE_OK)goto done;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        if(*count==cap){*partial=1;break;}
        pids[(*count)++]=(long)sqlite3_column_int64(s,0);
    }
    ok=rc==SQLITE_DONE||(rc==SQLITE_ROW&&*count==cap);
done:if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;return ok;
}
/* Read one explicit existing playlist. No inference from names or recyclable
 * IDs. Ordinary files in the disposable SD folder only for this proof. */
static inline int sps_read(sqlite3 *d,long pid,const char *root,sps_snapshot *v){
    memset(v,0,sizeof *v);v->pid=pid;
    sqlite3_stmt *s=NULL;int ok=0;
    if(pid<=0||sqlite3_prepare_v2(d,"SELECT p.NAME,e.UID,e.TOKEN FROM PLAYLIST_INFO p JOIN DISKOS_PL_EXPORT e ON e.PID=p.ID WHERE p.ID=?;",-1,&s,NULL)!=SQLITE_OK)goto done;
    if(sqlite3_bind_int64(s,1,pid)!=SQLITE_OK||sqlite3_step(s)!=SQLITE_ROW||!sps_text(s,0,v->name,sizeof v->name)||!sps_text(s,2,v->token,sizeof v->token))goto done;
    if(!sps_name(v->name))goto done;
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
    ok=rc==SQLITE_DONE;
done:
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    return ok;
}
/* Auto mode only discovers nonempty, identified playlists entirely inside
 * the disposable test root. Empty/unidentified production lists are excluded.
 * Reserve creation slots and bound candidate inspection. */
/* Keep only exact test playlist lifetimes; an unrelated empty or recycled PID
 * must never be implicitly selected for editing. Write only in owner txn. */
static inline int sps_test_table(sqlite3 *d,int *present){
    sqlite3_stmt *s=NULL;int ok=0;
    if(sqlite3_prepare_v2(d,"SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='DISKOS_SERVER_TEST_PLAYLIST';",-1,&s,NULL)==SQLITE_OK&&sqlite3_step(s)==SQLITE_ROW){
        *present=sqlite3_column_int(s,0)==1;ok=sqlite3_step(s)==SQLITE_DONE;
    }
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    return ok;
}
static inline int sps_remember_test(sqlite3 *d,long long uid){
    if(uid<=0||sqlite3_get_autocommit(d))return 0;
    if(sqlite3_exec(d,"CREATE TABLE IF NOT EXISTS DISKOS_SERVER_TEST_PLAYLIST(UID INTEGER PRIMARY KEY,PID INTEGER NOT NULL,TOKEN TEXT NOT NULL);",NULL,NULL,NULL)!=SQLITE_OK)return 0;
    sqlite3_stmt *s=NULL;int ok=0;
    if(sqlite3_prepare_v2(d,"INSERT OR REPLACE INTO DISKOS_SERVER_TEST_PLAYLIST SELECT e.UID,e.PID,e.TOKEN FROM DISKOS_PL_EXPORT e JOIN PLAYLIST_INFO p ON p.ID=e.PID WHERE e.UID=? AND length(e.TOKEN)=32;",-1,&s,NULL)==SQLITE_OK&&
       sqlite3_bind_int64(s,1,uid)==SQLITE_OK&&sqlite3_step(s)==SQLITE_DONE&&sqlite3_changes(d)==1)ok=1;
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    return ok;
}
static inline int sps_forget_test(sqlite3 *d,long pid){
    int present=0;if(sqlite3_get_autocommit(d)||!sps_test_table(d,&present))return 0;
    if(!present)return 1;
    sqlite3_stmt *s=NULL;int ok=0;
    if(sqlite3_prepare_v2(d,"DELETE FROM DISKOS_SERVER_TEST_PLAYLIST WHERE PID=?;",-1,&s,NULL)==SQLITE_OK&&sqlite3_bind_int64(s,1,pid)==SQLITE_OK&&sqlite3_step(s)==SQLITE_DONE)ok=1;
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    return ok;
}
static inline int sps_discover(sqlite3 *d,const char *root,long *pids,unsigned cap,unsigned *count,int *partial){
    *count=0;*partial=0;sqlite3_stmt *s=NULL;int ok=0,rc=SQLITE_ERROR;unsigned seen=0;
    sps_snapshot *v=malloc(sizeof *v);if(!v)return 0;
    int present=0;if(!sps_test_table(d,&present))goto done;
    const char *q=present?
        "SELECT p.ID FROM PLAYLIST_INFO p JOIN DISKOS_PL_EXPORT e ON e.PID=p.ID WHERE p.ID>0 AND p.ID<=2147483647 AND e.UID>0 AND length(e.TOKEN)=32 AND (EXISTS(SELECT 1 FROM CUSTOM_PLAYLIST m WHERE m.PLAYLIST_ID=p.ID AND substr(m.PATH,1,length(?1)+1)=?1||'/') OR (NOT EXISTS(SELECT 1 FROM CUSTOM_PLAYLIST m WHERE m.PLAYLIST_ID=p.ID) AND EXISTS(SELECT 1 FROM DISKOS_SERVER_TEST_PLAYLIST t WHERE t.UID=e.UID AND t.PID=e.PID AND t.TOKEN=e.TOKEN))) ORDER BY p.ID LIMIT 129;":
        "SELECT p.ID FROM PLAYLIST_INFO p JOIN DISKOS_PL_EXPORT e ON e.PID=p.ID WHERE p.ID>0 AND p.ID<=2147483647 AND e.UID>0 AND length(e.TOKEN)=32 AND EXISTS(SELECT 1 FROM CUSTOM_PLAYLIST m WHERE m.PLAYLIST_ID=p.ID AND substr(m.PATH,1,length(?1)+1)=?1||'/') ORDER BY p.ID LIMIT 129;";
    if(sqlite3_prepare_v2(d,q,-1,&s,NULL)!=SQLITE_OK||sqlite3_bind_text(s,1,root,-1,SQLITE_STATIC)!=SQLITE_OK)goto done;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        if(seen++>=128){*partial=1;break;}
        long pid=(long)sqlite3_column_int64(s,0);
        if(!sps_read(d,pid,root,v)){*partial=1;continue;}
        if(*count>=cap){*partial=1;break;}
        pids[(*count)++]=pid;
    }
    ok=rc==SQLITE_DONE||(rc==SQLITE_ROW&&*partial);
done:if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;free(v);return ok;
}
static inline int sps_equal(const sps_snapshot *a,const sps_snapshot *b){
    if(a->pid!=b->pid||a->uid!=b->uid||strcmp(a->token,b->token)||strcmp(a->name,b->name)||a->count!=b->count)return 0;
    for(unsigned i=0;i<a->count;i++)if(a->row[i]!=b->row[i]||strcmp(a->path[i],b->path[i]))return 0;
    return 1;
}
static inline int sps_name_conflict(sqlite3 *d,long pid,const char *name,int *out){
    sqlite3_stmt *s=NULL;int ok=0;
    if(sqlite3_prepare_v2(d,"SELECT COUNT(*) FROM PLAYLIST_INFO WHERE ID<>? AND NAME=? COLLATE NOCASE;",-1,&s,NULL)==SQLITE_OK&&
       sqlite3_bind_int64(s,1,pid)==SQLITE_OK&&sqlite3_bind_text(s,2,name,-1,SQLITE_STATIC)==SQLITE_OK&&sqlite3_step(s)==SQLITE_ROW){
        *out=sqlite3_column_int(s,0);ok=sqlite3_step(s)==SQLITE_DONE;
    }
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    return ok;
}
/* Catalog is produced in SQLite BINARY order by sps_catalog_read.
 * Use binary search rather than scanning the whole catalog per track. */
static inline int sps_catalog_has(const sps_catalog *catalog,const char *path){
    if(!catalog)return 0;
    unsigned lo=0,hi=catalog->count;
    while(lo<hi){
        unsigned mid=lo+(hi-lo)/2;int cmp=strcmp(path,catalog->path[mid]);
        if(!cmp)return 1;
        if(cmp<0)hi=mid;else lo=mid+1;
    }
    return 0;
}
static inline int sps_allowed(const sps_snapshot *old,const sps_catalog *catalog,const spl_draft *next){
    if(next->count>SPL_MAX||!sps_name(next->name))return 0;
    for(unsigned i=0;i<next->count;i++){
        int found=sps_catalog_has(catalog,next->path[i]);
        for(unsigned j=0;!found&&old&&j<old->count;j++)if(!strcmp(next->path[i],old->path[j]))found=1;
        if(!found)return 0;
        for(unsigned j=0;j<i;j++)if(!strcmp(next->path[i],next->path[j]))return 0;
    }
    return 1;
}
/* Reuse a prepared statement across the whole draft. One indexed lookup
 * proves both path uniqueness and that the unique song is not CUE/ISO. */
static inline int sps_validate_tracks(sqlite3 *d,const spl_draft *next){
    if(!next->count)return 1;
    sqlite3_stmt *s=NULL;int result=-1;
    const char *q="SELECT COUNT(*),COUNT(CASE WHEN IFNULL(IS_CUE,0)=0 AND IFNULL(IS_ISO,0)=0 THEN 1 END) FROM SONG WHERE PATH=? COLLATE BINARY;";
    if(sqlite3_prepare_v2(d,q,-1,&s,NULL)!=SQLITE_OK)goto done;
    for(unsigned i=0;i<next->count;i++){
        if(sqlite3_bind_text(s,1,next->path[i],-1,SQLITE_STATIC)!=SQLITE_OK||sqlite3_step(s)!=SQLITE_ROW)goto done;
        int valid=sqlite3_column_int(s,0)==1&&sqlite3_column_int(s,1)==1;
        if(sqlite3_step(s)!=SQLITE_DONE||sqlite3_reset(s)!=SQLITE_OK||sqlite3_clear_bindings(s)!=SQLITE_OK)goto done;
        if(!valid){result=0;goto done;}
    }
    result=1;
done:
    if(sqlite3_finalize(s)!=SQLITE_OK)result=-1;
    return result;
}
/* 1 changed, 2 unchanged, 0 stale/unsupported, -1 database failure.
 * Membership replacement is transactional and preserves playlist identity,
 * UID. A rename uses the stock registry adapter. Occurrence row IDs may change; no active queue is modified. */
static inline int sps_apply(sqlite3 *d,const char *root,const sps_snapshot *old,const spl_draft *next,const sps_catalog *catalog,int (*add)(long,const char*,int*),int (*rename_pl)(long,const char*)){
    if(!d||!sps_allowed(old,catalog,next))return 0;
    if(sqlite3_exec(d,"SAVEPOINT sps_edit;",NULL,NULL,NULL)!=SQLITE_OK)return -1;
    int result=-1;sqlite3_stmt *s=NULL;sps_snapshot *now=malloc(sizeof *now);
    if(!now)goto done;
    if(!sps_read(d,old->pid,root,now)||!sps_equal(old,now)){result=0;goto done;}
    int same=next->count==old->count;
    for(unsigned i=0;same&&i<next->count;i++)if(strcmp(next->path[i],old->path[i]))same=0;
    int tracks=sps_validate_tracks(d,next);
    if(tracks!=1){result=tracks;goto done;}
    int renamed=strcmp(old->name,next->name)!=0;
    if(renamed){
        int n=0;if(!sps_name_conflict(d,old->pid,next->name,&n))goto done;
        if(n){result=0;goto done;}
        if(!rename_pl||!rename_pl(old->pid,next->name))goto done;
    }
    if(same&&!renamed){result=2;goto done;}
    if(!same){
    if(sqlite3_prepare_v2(d,"DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=?;",-1,&s,NULL)!=SQLITE_OK||sqlite3_bind_int64(s,1,old->pid)!=SQLITE_OK||sqlite3_step(s)!=SQLITE_DONE||sqlite3_changes(d)!=(int)old->count)goto done;
    if(sqlite3_finalize(s)!=SQLITE_OK){s=NULL;goto done;}s=NULL;
    for(unsigned i=0;i<next->count;i++){int hard=0;if(!add(old->pid,next->path[i],&hard)||hard||sqlite3_changes(d)!=1)goto done;}
    }
    if(!sps_read(d,old->pid,root,now)||now->uid!=old->uid||strcmp(now->token,old->token)||strcmp(now->name,next->name)||now->count!=next->count)goto done;
    for(unsigned i=0;i<next->count;i++)if(strcmp(now->path[i],next->path[i])||(same&&now->row[i]!=old->row[i]))goto done;
    if(sqlite3_exec(d,"RELEASE sps_edit;",NULL,NULL,NULL)==SQLITE_OK){free(now);return 1;}
done:
    sqlite3_finalize(s);free(now);
    if(sqlite3_exec(d,"ROLLBACK TO sps_edit; RELEASE sps_edit;",NULL,NULL,NULL)!=SQLITE_OK)return -1;
    return result;
}

/* The caller owns the outer transaction. Failure must roll the entire batch back. */
static inline int sps_create(sqlite3 *d,const char *root,const spl_draft *next,const sps_catalog *catalog,long (*create)(const char*),int (*add)(long,const char*,int*),int (*identity)(long),long long *uid){
    if(uid)*uid=0;
    if(!d||sqlite3_get_autocommit(d)||!sps_allowed(NULL,catalog,next))return 0;
    int n=0;
    if(!sps_name_conflict(d,0,next->name,&n))return -1;
    if(n)return 0;
    int tracks=sps_validate_tracks(d,next);if(tracks!=1)return tracks;
    long pid=create(next->name);if(pid<=0||!identity(pid))return -1;
    for(unsigned i=0;i<next->count;i++){int hard=0;if(!add(pid,next->path[i],&hard)||hard||sqlite3_changes(d)!=1)return -1;}
    sps_snapshot *now=malloc(sizeof *now);if(!now)return -1;
    int ok=sps_read(d,pid,root,now)&&!strcmp(now->name,next->name)&&now->count==next->count;
    for(unsigned i=0;ok&&i<next->count;i++)if(strcmp(now->path[i],next->path[i]))ok=0;
    if(ok&&uid)*uid=now->uid;
    free(now);return ok?1:-1;
}
static inline int sps_remove(sqlite3 *d,const char *root,const sps_snapshot *old,int (*remove_pl)(long)){
    if(!d||sqlite3_get_autocommit(d)||!old||!remove_pl)return 0;
    sps_snapshot *now=malloc(sizeof *now);if(!now)return -1;
    int same=sps_read(d,old->pid,root,now)&&sps_equal(old,now);free(now);
    if(!same)return 0;
    return remove_pl(old->pid)?1:-1;
}
#endif
