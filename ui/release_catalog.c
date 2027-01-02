/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#include "release_catalog.h"
#include "ipc.h"
#include "release_identity.h"
#include "sdio.h"
#include "ui_wake.h"
#include "sqlite3.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <strings.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

/* Snapshot paths quickly, release the SQLite read transaction, then read
 * release metadata on a one-shot worker. Never hold a card lease between files.
 * Keep the result in RAM for the current media/library generation and
 * persist only stable per-file tag reads in a separate, disposable index. */
#ifndef RC_DB_PATH
#define RC_DB_PATH "/usr/data/fiio/db/song.db"
#endif
#ifndef RC_CACHE_PATH
#ifdef DISKOS_SERVER_PREVIEW
#define RC_CACHE_PATH "/usr/data/diskos_server_preview_release_tags.db"
#else
#define RC_CACHE_PATH "/usr/data/diskos_release_tags_v1.db"
#endif
#endif
#define RC_OVERRIDE_PATH RC_CACHE_PATH ".overrides"
#define RC_PATH_BYTES (12u*1024u*1024u)
#define RC_MAX_TRACKS 100000u
typedef struct { char *path; size_t release; unsigned count,failed; enum release_kind kind; uint64_t cover,folder; } rc_track;
static rc_release *cache,*result;
static int cache_n=-1,result_n=-1,known,running,cache_incomplete,result_incomplete;
static uint64_t cache_library,cache_media,job_library,job_media;
static unsigned override_revision,job_override_revision,force_revision,job_force_revision,completed_force_revision;
static int refresh_pending,result_force_cache_reset;
static uint64_t cache_sd_generation,job_sd_generation;
static pthread_t worker;
static atomic_int done;

static int current(void){
    return job_library==ipc_library_epoch() && job_media==sd_io_media_generation() && job_sd_generation==sd_io_generation() && sd_io_allowed();
}
static int cmp(const void *a,const void *b){
    const rc_release *x=a,*y=b;
    int c=strcasecmp(x->key.album,y->key.album);
    if(!c)c=strcmp(x->key.album,y->key.album);
    if(!c)c=strcasecmp(x->key.owner,y->key.owner);
    if(!c)c=strcmp(x->key.owner,y->key.owner);
    if(!c)c=x->key.owner_null-y->key.owner_null;
    if(c)return c;
    return (x->key.release_id>y->key.release_id)-(x->key.release_id<y->key.release_id);
}
/* Legacy overrides used OWNER_NULL=0/1. New keys reserve those values
 * and carry the null flag in bit zero of the positive release id. */
static int override_bind(sqlite3_stmt *stmt,const mdb_album_key_t *key){
    return sqlite3_bind_text(stmt,1,key->owner,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_text(stmt,2,key->album,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_int64(stmt,3,key->release_id?(sqlite3_int64)key->release_id:key->owner_null)==SQLITE_OK;
}

int release_catalog_override(const mdb_album_key_t *key){
    if(!key)return RC_RELEASE_AUTOMATIC;
    sqlite3 *db=NULL;
    sqlite3_stmt *stmt=NULL;
    int kind=RC_RELEASE_AUTOMATIC;
    if(sqlite3_open_v2(RC_OVERRIDE_PATH,&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,NULL)==SQLITE_OK &&
       sqlite3_prepare_v2(db,"SELECT KIND FROM RELEASE_OVERRIDES WHERE OWNER=? AND ALBUM=? AND OWNER_NULL=?",
                          -1,&stmt,NULL)==SQLITE_OK && override_bind(stmt,key) && sqlite3_step(stmt)==SQLITE_ROW){
        int saved=sqlite3_column_int(stmt,0);
        if(saved>=RELEASE_UNKNOWN&&saved<=RELEASE_PODCAST)kind=saved;
    }
    sqlite3_finalize(stmt);
    if(db)sqlite3_close(db);
    return kind;
}

int release_catalog_set_override(const mdb_album_key_t *key,int kind){
    if(!key||!key->album[0]||!sd_io_allowed()||kind<RC_RELEASE_AUTOMATIC||kind>RELEASE_PODCAST)return 0;
    sqlite3 *db=NULL;
    sqlite3_stmt *stmt=NULL;
    int ok=sqlite3_open_v2(RC_OVERRIDE_PATH,&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_NOMUTEX,NULL)==SQLITE_OK;
    if(ok)ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS RELEASE_OVERRIDES("
        "OWNER TEXT NOT NULL, ALBUM TEXT NOT NULL, OWNER_NULL INTEGER NOT NULL, KIND INTEGER NOT NULL,"
        "PRIMARY KEY(OWNER,ALBUM,OWNER_NULL)) WITHOUT ROWID",NULL,NULL,NULL)==SQLITE_OK;
    const char *sql=kind==RC_RELEASE_AUTOMATIC?
        "DELETE FROM RELEASE_OVERRIDES WHERE OWNER=? AND ALBUM=? AND OWNER_NULL=?":
        "INSERT OR REPLACE INTO RELEASE_OVERRIDES VALUES(?,?,?,?)";
    if(ok)ok=sqlite3_prepare_v2(db,sql,-1,&stmt,NULL)==SQLITE_OK&&override_bind(stmt,key);
    if(ok&&kind!=RC_RELEASE_AUTOMATIC)ok=sqlite3_bind_int(stmt,4,kind)==SQLITE_OK;
    if(ok)ok=sqlite3_step(stmt)==SQLITE_DONE;
    sqlite3_finalize(stmt);
    if(db)sqlite3_close(db);
    if(ok){override_revision++;if(kind==RC_RELEASE_AUTOMATIC)force_revision++;known=0;}
    return ok;
}

static void apply_overrides(rc_release *rows,size_t count){
    sqlite3 *db=NULL;
    sqlite3_stmt *stmt=NULL;
    if(count&&sqlite3_open_v2(RC_OVERRIDE_PATH,&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,NULL)==SQLITE_OK &&
       sqlite3_prepare_v2(db,"SELECT OWNER,ALBUM,OWNER_NULL,KIND FROM RELEASE_OVERRIDES",-1,&stmt,NULL)==SQLITE_OK){
        while(sqlite3_step(stmt)==SQLITE_ROW){
            rc_release key={0};
            const char *owner=(const char*)sqlite3_column_text(stmt,0);
            const char *album=(const char*)sqlite3_column_text(stmt,1);
            uint64_t id=sqlite3_column_int64(stmt,2);
            key.key.release_id=id>1?id:0;
            key.key.owner_null=id&1;
            int kind=sqlite3_column_int(stmt,3);
            if(!owner||!album||strlen(owner)>=sizeof key.key.owner||strlen(album)>=sizeof key.key.album||
               kind<RELEASE_UNKNOWN||kind>RELEASE_PODCAST)continue;
            snprintf(key.key.owner,sizeof key.key.owner,"%s",owner);
            snprintf(key.key.album,sizeof key.key.album,"%s",album);
            rc_release *row=bsearch(&key,rows,count,sizeof *rows,cmp);
            if(!row&&!key.key.release_id){
                /* Preserve an old override only when it is unambiguous. */
                for(size_t i=0;i<count;i++){
                    key.key.release_id=rows[i].key.release_id;
                    if(!rc_key_equal(&key.key,&rows[i].key))continue;
                    if(row){row=NULL;break;}
                    row=rows+i;
                }
            }
            if(row)row->kind=(enum release_kind)kind;
        }
    }
    sqlite3_finalize(stmt);
    if(db)sqlite3_close(db);
}
typedef struct {
    sqlite3 *db;sqlite3_stmt *get,*put;int writing;
} rc_store;
static int store_close(rc_store *s,int commit){
    int committed=0;
    sqlite3_finalize(s->get);sqlite3_finalize(s->put);
    if(s->db){
        if(s->writing){
            int rc=sqlite3_exec(s->db,commit?"COMMIT":"ROLLBACK",NULL,NULL,NULL);
            committed=commit&&rc==SQLITE_OK;
        }
        sqlite3_close(s->db);
    }
    memset(s,0,sizeof *s);
    return committed;
}
static void store_reset(rc_store *s){
    if(!s->db)return;
    if(sqlite3_exec(s->db,"BEGIN IMMEDIATE",NULL,NULL,NULL)!=SQLITE_OK){store_close(s,0);return;}
    s->writing=1;
    if(sqlite3_exec(s->db,"DELETE FROM TAGS",NULL,NULL,NULL)!=SQLITE_OK)store_close(s,0);
}
static void store_open(rc_store *s){
    if(sqlite3_open_v2(RC_CACHE_PATH,&s->db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_NOMUTEX,NULL)!=SQLITE_OK){store_close(s,0);return;}
    sqlite3_busy_timeout(s->db,0);
    /* Bound the disposable cache's SQLite page cache on the small player. */
    sqlite3_exec(s->db,"PRAGMA cache_size=-256",NULL,NULL,NULL);
    /* Full-refresh semantics changed: invalidate old cached classifications once,
     * not the music files. Keep the existing cache path and migrate atomically. */
    sqlite3_stmt *version=NULL;
    int v=-1;
    if(sqlite3_prepare_v2(s->db,"PRAGMA user_version",-1,&version,NULL)==SQLITE_OK &&
       sqlite3_step(version)==SQLITE_ROW)v=sqlite3_column_int(version,0);
    sqlite3_finalize(version);
    if(v<0 || v>9){store_close(s,0);return;}
    if(v!=9 && sqlite3_exec(s->db,"BEGIN IMMEDIATE; DROP TABLE IF EXISTS TAGS; "
        "PRAGMA user_version=9; COMMIT;",NULL,NULL,NULL)!=SQLITE_OK){
        sqlite3_exec(s->db,"ROLLBACK",NULL,NULL,NULL);store_close(s,0);return;
    }
    if(sqlite3_exec(s->db,"CREATE TABLE IF NOT EXISTS TAGS(PATH TEXT PRIMARY KEY,DEV INTEGER,INO INTEGER,SIZE INTEGER,"
        "MT INTEGER,MN INTEGER,CT INTEGER,CN INTEGER,KIND INTEGER NOT NULL,COVER INTEGER);",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_prepare_v2(s->db,"SELECT KIND,COVER FROM TAGS WHERE PATH=? AND DEV=? AND INO=? AND SIZE=? AND MT=? AND MN=? AND CT=? AND CN=?",-1,&s->get,NULL)!=SQLITE_OK ||
        sqlite3_prepare_v2(s->db,"INSERT OR REPLACE INTO TAGS VALUES(?,?,?,?,?,?,?,?,?,?)",-1,&s->put,NULL)!=SQLITE_OK)
        store_close(s,0);
}
static int bind_file(sqlite3_stmt *s,const char *path,const struct stat *st){
    return sqlite3_bind_text(s,1,path,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_int64(s,2,(sqlite3_int64)st->st_dev)==SQLITE_OK &&
        sqlite3_bind_int64(s,3,(sqlite3_int64)st->st_ino)==SQLITE_OK &&
        sqlite3_bind_int64(s,4,(sqlite3_int64)st->st_size)==SQLITE_OK &&
        sqlite3_bind_int64(s,5,(sqlite3_int64)st->st_mtim.tv_sec)==SQLITE_OK &&
        sqlite3_bind_int64(s,6,(sqlite3_int64)st->st_mtim.tv_nsec)==SQLITE_OK &&
        sqlite3_bind_int64(s,7,(sqlite3_int64)st->st_ctim.tv_sec)==SQLITE_OK &&
        sqlite3_bind_int64(s,8,(sqlite3_int64)st->st_ctim.tv_nsec)==SQLITE_OK;
}
static int same_file(const struct stat *a,const struct stat *b){
    return a->st_dev==b->st_dev && a->st_ino==b->st_ino && a->st_size==b->st_size &&
        a->st_mtim.tv_sec==b->st_mtim.tv_sec && a->st_mtim.tv_nsec==b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec && a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static int store_get(rc_store *s,const char *path,const struct stat *st,enum release_kind *kind,uint64_t *cover){
    if(!s->get)return 0;
    int ok=bind_file(s->get,path,st) && sqlite3_step(s->get)==SQLITE_ROW;
    int k=ok?sqlite3_column_int(s->get,0):-1;
    if(ok)*cover=sqlite3_column_int64(s->get,1);
    sqlite3_reset(s->get);sqlite3_clear_bindings(s->get);
    /* Negative and conflicting results must not mask a real release tag
     * forever: file identity alone is not proof that metadata is unchanged.
     * Re-read these on a new catalogue pass; navigation reuses RAM. */
    if(k<=RELEASE_UNKNOWN || k>=RELEASE_CONFLICT)return 0;
    *kind=(enum release_kind)k;return 1;
}
static void store_put(rc_store *s,const char *path,const struct stat *st,enum release_kind kind,uint64_t cover){
    if(!s->put)return;
    if(!s->writing){
        if(sqlite3_exec(s->db,"BEGIN IMMEDIATE",NULL,NULL,NULL)!=SQLITE_OK){store_close(s,0);return;}
        s->writing=1;
    }
    int ok=bind_file(s->put,path,st) && sqlite3_bind_int(s->put,9,kind)==SQLITE_OK && sqlite3_bind_int64(s->put,10,cover)==SQLITE_OK &&
        sqlite3_step(s->put)==SQLITE_DONE;
    sqlite3_reset(s->put);sqlite3_clear_bindings(s->put);
    if(!ok)store_close(s,0);
}
#ifdef RC_TEST
extern void rc_test_parsed(void);
#endif
static int read_type(rc_store *store,const char *path,enum release_kind *kind,int *incomplete,int *cached,uint64_t *cover){
    *kind=RELEASE_UNKNOWN;
    release_reader read_release=release_reader_for_path(path);
    if(!read_release)return 1;
    if(!sd_io_begin())return 0;
    if(!current()){sd_io_end();return 0;}
    struct stat before,opened,after;int save=0,valid=0;
    if(stat(path,&before)==0 && S_ISREG(before.st_mode)){
        if(cached && job_force_revision==completed_force_revision && store_get(store,path,&before,kind,cover))
            *cached=valid=1;
        else{
            int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
            if(fd>=0){
                FILE *f=NULL;
                if(fstat(fd,&opened)==0 && S_ISREG(opened.st_mode) && same_file(&before,&opened))
                    f=fdopen(fd,"rb");
                if(f){
#ifdef RC_TEST
                    rc_test_parsed();
#endif
                    *cover=ri_cover(fd);
                    int parsed=read_release(f,kind);
                    int stable=parsed && fstat(fd,&after)==0 && same_file(&opened,&after);
                    fclose(f);
                    if(stable && current())save=valid=1;
                    else *kind=RELEASE_UNKNOWN;
                }else close(fd);
            }
        }
    }
    if(!valid)*incomplete=1;
    sd_io_end();
    /* SQLite writes are internal flash work, not SD I/O. Release the lease
     * before updating the cache so USB/card ownership is not delayed. */
    if(save && current())store_put(store,path,&after,*kind,*cover);
    return current();
}
static uint64_t folder_hash(const char *path){
    const char *end=strrchr(path,'/');
    if(!end)return 0;
    const char *p=end;
    while(p>path&&p[-1]!='/')p--;
    if(p>path && (!strncasecmp(p,"cd",2)||!strncasecmp(p,"disc",4)||!strncasecmp(p,"disk",4))){
        const char *n=p+(*p=='c'||*p=='C'?2:4);
        while(n<end&&strchr(" _.-",*n))n++;
        if(end-n>=1&&end-n<=3&&strspn(n,"0123456789")== (size_t)(end-n))end=p-1;
    }
    return ri_hash(1469598103934665603ULL,path,end-path);
}
typedef struct { uint64_t path,id; } member;
static member *members,*pending;
static size_t member_n,pending_n;
static int member_cmp(const void *a,const void *b){
    const member *x=a,*y=b;
    if(x->id!=y->id)return x->id<y->id?-1:1;
    return (x->path>y->path)-(x->path<y->path);
}
int release_contains(unsigned long long id,const char *path){
    member key={ri_hash(id,path,strlen(path)),id};
    return member_n && cache_library==ipc_library_epoch() && cache_media==sd_io_media_generation() &&
        bsearch(&key,members,member_n,sizeof key,member_cmp)!=NULL;
}
static int track_cmp(const void *a,const void *b){
    const rc_track *x=a,*y=b;
    if(x->release!=y->release)return x->release<y->release?-1:1;
    if(x->folder!=y->folder)return x->folder<y->folder?-1:1;
    return strcmp(x->path,y->path);
}
/* A type owns its anchor even when a sibling later becomes more numerous.
 * Retain the first known type for scans with no usable type evidence. */
static uint64_t identity(sqlite3 *db,const mdb_album_key_t *k,uint64_t folder,int kind,uint64_t art){
    uint64_t h=ri_hash(folder,k->owner,strlen(k->owner)+1);
    h=ri_hash(h,k->album,strlen(k->album)+1);
    h=ri_hash(h,&k->owner_null,sizeof k->owner_null);
    sqlite3_stmt *q=NULL;
    if(db&&sqlite3_prepare_v2(db,"SELECT kind FROM defaults_by_folder WHERE base=?",-1,&q,NULL)==SQLITE_OK){
        sqlite3_bind_int64(q,1,h);
        if(sqlite3_step(q)==SQLITE_ROW){
            if(!kind)kind=sqlite3_column_int(q,0);
        }else if(kind){
            sqlite3_finalize(q);q=NULL;
            if(sqlite3_prepare_v2(db,"INSERT INTO defaults_by_folder VALUES(?,?)",-1,&q,NULL)==SQLITE_OK){
                sqlite3_bind_int64(q,1,h);sqlite3_bind_int(q,2,kind);sqlite3_step(q);
            }
        }
    }
    sqlite3_finalize(q);q=NULL;
    uint64_t anchor=ri_hash(h,&kind,sizeof kind);
    uint64_t id=ri_hash(ri_hash(anchor,&kind,sizeof kind),&art,sizeof art);
    id=(id&INT64_MAX&~1ULL)|2|k->owner_null;
    if(db&&sqlite3_prepare_v2(db,"SELECT id FROM identities WHERE anchor=?",-1,&q,NULL)==SQLITE_OK){
        sqlite3_bind_int64(q,1,anchor);
        if(sqlite3_step(q)==SQLITE_ROW)id=sqlite3_column_int64(q,0);
        else{
            sqlite3_finalize(q);q=NULL;
            if(sqlite3_prepare_v2(db,"INSERT INTO identities VALUES(?,?)",-1,&q,NULL)==SQLITE_OK){
                sqlite3_bind_int64(q,1,anchor);sqlite3_bind_int64(q,2,id);sqlite3_step(q);
            }
        }
    }
    sqlite3_finalize(q);
    return id;
}
static int partition(rc_release **rows,size_t *nr,size_t *cap,rc_track *t,size_t nt){
    pending=malloc(nt*sizeof *pending);
    if(!pending)return 0;
    qsort(t,nt,sizeof *t,track_cmp);
    sqlite3 *db=NULL;
    if(sqlite3_open(RC_OVERRIDE_PATH,&db)!=SQLITE_OK ||
       sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS identities(anchor INTEGER PRIMARY KEY,id INTEGER);CREATE TABLE IF NOT EXISTS defaults_by_folder(base INTEGER PRIMARY KEY,kind INTEGER);BEGIN",NULL,NULL,NULL)!=SQLITE_OK){
        sqlite3_close(db);db=NULL;
    }
    int ok=1;
    for(size_t first=0;ok&&first<nt;){
        if(!current()){ok=0;break;}
        size_t end=first+1,base=t[first].release;
        while(end<nt&&t[end].release==base&&t[end].folder==t[first].folder)end++;
        unsigned counts[RELEASE_CONFLICT+1]={0};
        uint64_t covers[RELEASE_CONFLICT+1]={0};
        int primary=0;
        for(size_t i=first;i<end;i++){
            int k=t[i].kind;
            counts[k]+=t[i].count;
            if(t[i].cover&&(!covers[k]||t[i].cover<covers[k]))covers[k]=t[i].cover;
        }
        for(int k=1;k<=RELEASE_PODCAST;k++)
            if(counts[k]&&(!primary||counts[k]>counts[primary]))primary=k;
        int first_folder=!first||t[first-1].release!=base;
        for(int k=0;k<=RELEASE_PODCAST;k++){
            if(k!=primary&&(!k||!counts[k]))continue;
            size_t index=base;
            if(!first_folder||k!=primary){
                if(*nr==*cap){
                    size_t nc=*cap*2;
                    rc_release *p=realloc(*rows,nc*sizeof *p);
                    if(!p){ok=0;break;}
                    *rows=p;*cap=nc;
                }
                index=(*nr)++;
            }
            rc_release r={.key=(*rows)[base].key};
            if(index==base){
                r.unreadable=(*rows)[base].unreadable;
                for(size_t i=first;i<nt&&t[i].release==base;i++)r.unreadable-=t[i].failed;
                r.count=r.unreadable;
            }
            r.key.release_id=identity(db,&r.key,t[first].folder,k,covers[k]?covers[k]:covers[0]);
            for(size_t i=first;i<end;i++){
                int type=t[i].kind;
                if(type==RELEASE_UNKNOWN||type==RELEASE_CONFLICT){
                    type=primary;
                    if(t[i].cover){
                        int match=0;
                        for(int j=1;j<=RELEASE_PODCAST;j++)if(covers[j]==t[i].cover)
                            match=match?-1:j;
                        if(match>0)type=match;
                    }
                }
                if(type!=k)continue;
                r.kind=release_merge(r.kind,t[i].kind);
                r.count+=t[i].count;r.unreadable+=t[i].failed;
                r.untagged+=!t[i].failed&&t[i].kind==RELEASE_UNKNOWN;
                pending[pending_n++]=(member){ri_hash(r.key.release_id,t[i].path,strlen(t[i].path)),r.key.release_id};
            }
            (*rows)[index]=r;
        }
        first=end;
    }

    if(db){sqlite3_exec(db,ok&&current()?"COMMIT":"ROLLBACK",NULL,NULL,NULL);sqlite3_close(db);}
    qsort(pending,pending_n,sizeof *pending,member_cmp);
    return ok;
}

static void sql_folder(sqlite3_context *ctx,int argc,sqlite3_value **argv){
    (void)argc;
    const char *path=(const char*)sqlite3_value_text(argv[0]);
    if(path&&*path)sqlite3_result_int64(ctx,folder_hash(path));
}
static void *build(void *unused){
    (void)unused;
    sqlite3 *d=NULL;sqlite3_stmt *s=NULL;
    rc_release *rows=NULL;rc_track *tracks=NULL;
    size_t nr=0,nt=0,rcap=0,tcap=0,bytes=0;
    int incomplete=0;
    int ok=current() && sqlite3_open_v2(RC_DB_PATH,&d,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,NULL)==SQLITE_OK;
    if(ok){
        sqlite3_busy_timeout(d,150);
        /* Fill gaps only from unambiguous siblings. Never infer an
         * album from a directory containing multiple titles. */
        ok=sqlite3_create_function(d,"rc_folder",1,SQLITE_UTF8|SQLITE_DETERMINISTIC,NULL,sql_folder,NULL,NULL)==SQLITE_OK &&
          sqlite3_prepare_v2(d,"WITH files AS (SELECT ALBUM_ARTIST,ARTIST,ALBUM,PATH,rc_folder(PATH) AS F FROM SONG "
          "WHERE PATH IS NULL OR lower(PATH) NOT LIKE '%.m4b'),"
          "titles AS (SELECT *,COALESCE(NULLIF(ALBUM,''),CASE WHEN F IS NOT NULL AND min(NULLIF(ALBUM,'')) OVER w=max(NULLIF(ALBUM,'')) OVER w "
          "THEN min(NULLIF(ALBUM,'')) OVER w WHEN F IS NOT NULL AND max(NULLIF(ALBUM,'')) OVER w IS NULL THEN 'Unknown album' END) AS A FROM files WINDOW w AS (PARTITION BY F)),"
          "credits AS (SELECT *,CASE WHEN F IS NOT NULL AND min(NULLIF(ALBUM_ARTIST,'')) OVER w=max(NULLIF(ALBUM_ARTIST,'')) OVER w "
          "THEN min(NULLIF(ALBUM_ARTIST,'')) OVER w END AS AA FROM titles WINDOW w AS (PARTITION BY F,A)) "
          "SELECT COALESCE(NULLIF(ALBUM_ARTIST,''),AA,ARTIST,ALBUM_ARTIST) O,A AS ALBUM,PATH FROM credits WHERE A IS NOT NULL "
          "ORDER BY O COLLATE BINARY,ALBUM COLLATE BINARY,PATH COLLATE BINARY",-1,&s,NULL)==SQLITE_OK;
    }
    int step=SQLITE_DONE;
    while(ok && (step=sqlite3_step(s))==SQLITE_ROW){
        if(!current()){ok=0;break;}
        const char *owner=(const char*)sqlite3_column_text(s,0),*album=(const char*)sqlite3_column_text(s,1),*path=(const char*)sqlite3_column_text(s,2);
        if(!album)continue;
        mdb_album_key_t k={0};k.owner_null=!owner;
        if(!owner)owner="";
        if(strlen(owner)>=sizeof k.owner || strlen(album)>=sizeof k.album)continue; /* exact key not representable; original view remains */
        snprintf(k.owner,sizeof k.owner,"%s",owner);snprintf(k.album,sizeof k.album,"%s",album);
        if(!nr || !rc_key_equal(&rows[nr-1].key,&k)){
            if(nr==rcap){size_t nc=rcap?rcap*2:64;
                if(nr>=RC_MAX_TRACKS){ok=0;break;}
                if(nc>RC_MAX_TRACKS)nc=RC_MAX_TRACKS;
                rc_release *p=realloc(rows,nc*sizeof *rows);if(!p){ok=0;break;}rows=p;rcap=nc;}
            rows[nr++]=(rc_release){.key=k};
        }
        rows[nr-1].count++;
        if(!path||!*path||strlen(path)!=(size_t)sqlite3_column_bytes(s,2)){
            rows[nr-1].unreadable++;incomplete=1;continue;
        }
        /* CUE rows or repeated physical paths need only one tag read. */
        if(nt && tracks[nt-1].release==nr-1 && !strcmp(tracks[nt-1].path,path)){tracks[nt-1].count++;continue;}
        size_t n=strlen(path)+1;
        if(nt>=RC_MAX_TRACKS || n>RC_PATH_BYTES-bytes){ok=0;break;}
        if(nt==tcap){size_t nc=tcap?tcap*2:128;if(nc>RC_MAX_TRACKS)nc=RC_MAX_TRACKS;
            rc_track *p=realloc(tracks,nc*sizeof *tracks);if(!p){ok=0;break;}tracks=p;tcap=nc;}
        char *p=malloc(n);if(!p){ok=0;break;}memcpy(p,path,n);bytes+=n;
        tracks[nt++]=(rc_track){.path=p,.release=nr-1,.count=1,.folder=folder_hash(p)};
    }
    if(step!=SQLITE_DONE)ok=0;
    sqlite3_finalize(s);if(d)sqlite3_close(d);
    rc_store store={0};
    int force=job_force_revision!=completed_force_revision;
    if(ok && (nt||force))store_open(&store);
    /* Replace the disposable cache in a single transaction on a forced pass.
     * Unreadable files must not retain stale positive hits; successfully read
     * files should still be cached if a different path is temporarily missing. */
    if(ok&&force)store_reset(&store);
    /* Tracks are contiguous by exact release key. A positive cached kind
     * can outlive an in-place edit with unchanged stat fields. Verify only
     * groups where cached evidence would turn a release into a conflict.
     * Keep the original result on I/O failure; never erase a real conflict
     * just because a file disappeared during verification. */
    for(size_t first=0;ok && first<nt;){
        size_t end=first+1;
        while(end<nt && tracks[end].release==tracks[first].release)end++;
        rc_release *r=&rows[tracks[first].release];
        int cached=0;
        for(size_t i=first;ok && i<end;i++){
            enum release_kind kind;
            int failed=0;
            ok=read_type(&store,tracks[i].path,&kind,&failed,&cached,&tracks[i].cover);
            tracks[i].kind=kind;tracks[i].failed=failed;
            if(!ok)break;
            r->kind=release_merge(r->kind,kind);
            if(failed){r->unreadable++;incomplete=1;}
            else if(kind==RELEASE_UNKNOWN)r->untagged++;
        }
        if(ok && cached && r->kind==RELEASE_CONFLICT && !r->unreadable){
            enum release_kind verified=RELEASE_UNKNOWN;
            unsigned untagged=0;
            int failed=0;
            for(size_t i=first;ok && !failed && i<end;i++){
                enum release_kind kind;
                ok=read_type(&store,tracks[i].path,&kind,&failed,NULL,&tracks[i].cover);
                if(!failed)tracks[i].kind=kind;
                if(!ok)break;
                verified=release_merge(verified,kind);
                if(kind==RELEASE_UNKNOWN)untagged++;
            }
            if(failed){r->unreadable++;incomplete=1;}
            else if(ok){r->kind=verified;r->untagged=untagged;}
        }
        first=end;
    }
    if(ok&&nt)ok=partition(&rows,&nr,&rcap,tracks,nt);
    result_force_cache_reset=store_close(&store,ok && current())&&force;
    for(size_t i=0;i<nt;i++)free(tracks[i].path);
    free(tracks);
    if(ok && current()){
        if(nr>1)qsort(rows,nr,sizeof *rows,cmp);
        for(size_t i=0;i<nr;i++)rows[i].detected_kind=rows[i].kind;
        apply_overrides(rows,nr);
        if(nr && nr<rcap){rc_release *p=realloc(rows,nr*sizeof *rows);if(p)rows=p;}
        result=rows;result_n=(int)nr;result_incomplete=incomplete;
    }else{free(rows);result=NULL;result_n=-1;}
    atomic_store_explicit(&done,1,memory_order_release);ui_notify(UI_WAKE_ART);return NULL;
}
int release_catalog_poll(void){
    if(!running || !atomic_load_explicit(&done,memory_order_acquire))return 0;
    pthread_join(worker,NULL);running=0;
    free(cache);cache=NULL;cache_n=-1;known=0;
    if(job_library==ipc_library_epoch() && job_media==sd_io_media_generation() && job_sd_generation==sd_io_generation() && job_override_revision==override_revision && job_force_revision==force_revision){
        if(result_n>=0){free(members);members=pending;member_n=pending_n;pending=NULL;}
        cache=result;cache_n=result_n;cache_library=job_library;cache_media=job_media;cache_sd_generation=job_sd_generation;cache_incomplete=result_incomplete;known=1;
        if(result_n>=0&&result_force_cache_reset)completed_force_revision=job_force_revision;
        /* Only an accepted result from the requested generation completes
         * the outstanding refresh. An invalidated worker cannot consume it. */
        refresh_pending=0;
    }else free(result);
    free(pending);pending=NULL;pending_n=0;
    result=NULL;return 1;
}
/* Explicit re-entry retries failed reads. Genuine untagged files remain
 * in the current RAM snapshot; a new generation reads negative tags again. */
void release_catalog_retry(void){if(known && (cache_n<0 || cache_incomplete))known=0;}
int release_catalog_get(const rc_release **rows){
    *rows=NULL;release_catalog_poll();
    if(known && cache_library==ipc_library_epoch() && cache_media==sd_io_media_generation() && cache_sd_generation==sd_io_generation() && sd_io_allowed()){
        *rows=cache;return cache_n;
    }
    if(running)return -2;
    if(!sd_io_allowed())return -1;
    free(cache);cache=NULL;known=0;
    job_library=ipc_library_epoch();job_media=sd_io_media_generation();job_override_revision=override_revision;job_sd_generation=sd_io_generation();job_force_revision=force_revision;
    atomic_store_explicit(&done,0,memory_order_relaxed);
    if(pthread_create(&worker,NULL,build,NULL)!=0)return -1;
    running=1;return -2;
}

/* Only an explicitly committed manual scan requests this. Supersede any
 * earlier worker result; ordinary library generations still use the cache. */
void release_catalog_request_refresh(void){
    force_revision++;known=0;refresh_pending=1;ui_notify(UI_WAKE_ART);
}
void release_catalog_service_refresh(void){
    if(!refresh_pending)return;
    release_catalog_poll();
    if(!refresh_pending||running||!sd_io_allowed())return;
    const rc_release *rows=NULL;
    int n=release_catalog_get(&rows);
    /* Keep the request while its worker runs. If the library or SD epoch
     * changes, the next service wake starts a fresh pass. An accepted result
     * (including a failed read) consumes the request; do not spin on bad files.
     * A synchronous start failure is likewise terminal until explicit retry. */
    if(n!=-2)refresh_pending=0;
}

/* Main-thread, nonblocking diagnostic; never trigger a new scan from a dialog. */
int release_catalog_cached_info(const mdb_album_key_t *key,rc_release *out){
    if(!key||!out||!known||cache_n<=0||cache_library!=ipc_library_epoch()||
       cache_media!=sd_io_media_generation()||cache_sd_generation!=sd_io_generation()||
       !sd_io_allowed())return 0;
    rc_release needle={.key=*key};
    const rc_release *match=bsearch(&needle,cache,(size_t)cache_n,sizeof *cache,cmp);
    if(!match)return 0;
    *out=*match;return 1;
}
