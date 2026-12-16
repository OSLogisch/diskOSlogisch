/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PLAYLIST_IMPORT_H
#define DISKOS_SERVER_PLAYLIST_IMPORT_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sqlite3.h>
/* First hardware proof: one explicitly selected small playlist, never a
 * recursive import. Parse before opening the transaction. */
#define SPL_IMPORT_MAX 64
#include "server_preview_limits.h"
#define SPL_MAX SP_NATIVE_TRACKS
#define SPL_PATH 512
#define SPL_NAME 101
typedef struct {char name[SPL_NAME];char path[SPL_MAX][SPL_PATH];unsigned count;} spl_draft;
static inline int spl_line(FILE *f,char *out,size_t cap){
    size_t n=0;int c;
    while((c=fgetc(f))!=EOF){
        if(c=='\n'){out[n]=0;return 1;}
        if(c<32||c==127||n+1>=cap)return -1;
        out[n++]=(char)c;
    }
    if(ferror(f)||n)return -1; /* Require complete newline-terminated file. */
    return 0;
}
static inline int spl_relative(const char *p){
    if(!strncmp(p,"./",2))p+=2;
    if(!*p||*p=='/')return 0;
    for(const char *q=p;*q;){
        const char *end=strchr(q,'/');size_t n=end?(size_t)(end-q):strlen(q);
        if(!n||n>255||q[0]=='.'||memchr(q,'\\',n))return 0;
        if(!end)break;
        q=end+1;if(!*q)return 0;
    }
    size_t n=strlen(p);
    return (n>5&&!strcasecmp(p+n-5,".flac"))||(n>4&&!strcasecmp(p+n-4,".mp3"));
}
/* Native lifecycle kind: 0 ordinary, 1 unused create slot, 2 staged deletion. */
static inline int spl_parse_kind(FILE *f,const char *root,spl_draft *d,unsigned limit,int allow_empty,int *kind){
    if(kind)*kind=0;
    if(!limit||limit>SPL_MAX)return 0;
    char line[SPL_PATH];memset(d,0,sizeof *d);
    if(spl_line(f,line,sizeof line)!=1||strcmp(line,"#EXTM3U"))return 0;
    if(spl_line(f,line,sizeof line)!=1)return 0;
    const char *name=NULL;
    if(!strncmp(line,"#PLAYLIST:",10))name=line+10;
    else if(kind&&!strcmp(line,"#NEW:New playlist")){*kind=1;return spl_line(f,line,sizeof line)==0;}
    else if(kind&&!strncmp(line,"#DELETE:",8)){*kind=2;name=line+8;}
    else return 0;
    size_t n=strlen(name);
    if(!n||n>=SPL_NAME||name[0]=='.'||name[0]==' '||name[n-1]==' '||strpbrk(name,"\\/:*?\"<>|"))return 0;
    memcpy(d->name,name,n+1);
    int r;
    while((r=spl_line(f,line,sizeof line))==1){
        if(d->count>=limit||!spl_relative(line)||line[0]=='#')return 0;
        const char *p=!strncmp(line,"./",2)?line+2:line;
        int z=snprintf(d->path[d->count],SPL_PATH,"%s/%s",root,p);
        if(z<=0||z>=SPL_PATH)return 0;
        for(unsigned i=0;i<d->count;i++)if(!strcmp(d->path[i],d->path[d->count]))return 0;
        d->count++;
    }
    return r==0&&(allow_empty||d->count>0);
}
static inline int spl_parse_mode(FILE *f,const char *root,spl_draft *d,unsigned limit,int allow_empty){return spl_parse_kind(f,root,d,limit,allow_empty,NULL);}
static inline int spl_parse_limit(FILE *f,const char *root,spl_draft *d,unsigned limit){return spl_parse_mode(f,root,d,limit,0);}
static inline int spl_parse(FILE *f,const char *root,spl_draft *d){return spl_parse_limit(f,root,d,SPL_IMPORT_MAX);}
static inline int spl_count(sqlite3 *d,const char *sql,const char *value,int *out){
    sqlite3_stmt *s=NULL;int ok=0;
    if(sqlite3_prepare_v2(d,sql,-1,&s,NULL)==SQLITE_OK&&sqlite3_bind_text(s,1,value,-1,SQLITE_STATIC)==SQLITE_OK&&sqlite3_step(s)==SQLITE_ROW){
        *out=sqlite3_column_int(s,0);ok=sqlite3_step(s)==SQLITE_DONE;
    }
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    return ok;
}
/* Existing player adapters run on the same UI-owned connection. Result:
 * >0 committed tracks, 0 refused (missing/ambiguous track, duplicate name),
 * -1 DB error. All paths must resolve to one ordinary song row. */
static inline int spl_apply(sqlite3 *d,const spl_draft *p,int (*sync_registry)(void),long (*create)(const char*),int (*add)(long,const char*,int*),long *created_pid){
    if(created_pid)*created_pid=0;
    if(!d||!p->count||p->count>SPL_IMPORT_MAX||!sqlite3_get_autocommit(d))return -1;
    if(sqlite3_exec(d,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK)return -1;
    int result=-1,n=0;
    if(!sync_registry())goto done;
    if(!spl_count(d,"SELECT COUNT(*) FROM PLAYLIST_INFO WHERE NAME=? COLLATE NOCASE;",p->name,&n))goto done;
    if(n){result=0;goto done;}
    for(unsigned i=0;i<p->count;i++){
        if(!spl_count(d,"SELECT COUNT(*) FROM SONG WHERE PATH=? COLLATE BINARY;",p->path[i],&n))goto done;
        if(n!=1){result=0;goto done;}
        if(!spl_count(d,"SELECT COUNT(*) FROM SONG WHERE PATH=? COLLATE BINARY AND IFNULL(IS_CUE,0)=0 AND IFNULL(IS_ISO,0)=0;",p->path[i],&n))goto done;
        if(n!=1){result=0;goto done;}
    }
    long pid=create(p->name);if(pid<=0)goto done;
    for(unsigned i=0;i<p->count;i++){
        int hard=0;
        if(!add(pid,p->path[i],&hard)||hard||sqlite3_changes(d)!=1)goto done;
    }
    /* Verify order and exact membership before commit. */
    sqlite3_stmt *s=NULL;
    if(sqlite3_prepare_v2(d,"SELECT PATH FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=? ORDER BY ID;",-1,&s,NULL)!=SQLITE_OK)goto done;
    int ok=sqlite3_bind_int64(s,1,pid)==SQLITE_OK;
    for(unsigned i=0;ok&&i<p->count;i++){
        ok=sqlite3_step(s)==SQLITE_ROW;
        const unsigned char *v=ok?sqlite3_column_text(s,0):NULL;
        ok=v&&!strcmp((const char*)v,p->path[i]);
    }
    if(ok)ok=sqlite3_step(s)==SQLITE_DONE;
    if(sqlite3_finalize(s)!=SQLITE_OK)ok=0;
    if(ok&&sqlite3_exec(d,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK){if(created_pid)*created_pid=pid;return (int)p->count;}
done:
    if(sqlite3_exec(d,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK)return -1;
    return result;
}
#endif
