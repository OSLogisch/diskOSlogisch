/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LISTENING_STATS_STORE_H
#define DISKOS_LISTENING_STATS_STORE_H
#include <stddef.h>
#include "sqlite3.h"

/* Keep two local calendar years of daily per-track aggregates. Old
 * per-session rows remain readable without a destructive schema migration. */
#define LS_RETAIN_DAYS 730
#define LS_PRUNE_BATCH 256
#define LS_CHECKPOINT_MS 30000u
static inline int ls_store_schema(sqlite3 *d){
    return sqlite3_exec(d,"CREATE TABLE IF NOT EXISTS LISTEN_LOG("
        "ID INTEGER PRIMARY KEY, AT INTEGER NOT NULL, PATH TEXT NOT NULL,"
        "TITLE TEXT, ARTIST TEXT, ALBUM TEXT, MS INTEGER NOT NULL, PLAYS INTEGER NOT NULL);"
        "CREATE INDEX IF NOT EXISTS LISTEN_AT ON LISTEN_LOG(AT);",NULL,NULL,NULL)==SQLITE_OK;
}
static inline int ls_store_prepare(sqlite3 *d,sqlite3_stmt **update,sqlite3_stmt **insert){
    /* The existing index bounds the lookup to the current day. LIMIT 1
     * avoids double addition to duplicate pre-upgrade rows. */
    return sqlite3_prepare_v2(d,"UPDATE LISTEN_LOG SET MS=MS+?6,PLAYS=PLAYS+?7 "
        "WHERE ID=(SELECT ID FROM LISTEN_LOG WHERE AT=?1 AND PATH=?2 AND TITLE IS ?3 "
        "AND ARTIST IS ?4 AND ALBUM IS ?5 ORDER BY ID LIMIT 1)",-1,update,NULL)==SQLITE_OK &&
        sqlite3_prepare_v2(d,"INSERT INTO LISTEN_LOG(AT,PATH,TITLE,ARTIST,ALBUM,MS,PLAYS) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7)",-1,insert,NULL)==SQLITE_OK;
}
static inline int ls_store_step(sqlite3_stmt *s,sqlite3_int64 day,const char *path,
        const char *title,const char *artist,const char *album,sqlite3_int64 ms,int plays){
    int ok=sqlite3_bind_int64(s,1,day)==SQLITE_OK &&
        sqlite3_bind_text(s,2,path,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_text(s,3,title,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_text(s,4,artist,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_text(s,5,album,-1,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_int64(s,6,ms)==SQLITE_OK &&
        sqlite3_bind_int(s,7,plays)==SQLITE_OK && sqlite3_step(s)==SQLITE_DONE;
    return sqlite3_reset(s)==SQLITE_OK&&ok;
}
static inline int ls_store_add(sqlite3 *d,sqlite3_stmt *update,sqlite3_stmt *insert,sqlite3_int64 day,
        const char *path,const char *title,const char *artist,const char *album,sqlite3_int64 ms,int plays){
    if(!ls_store_step(update,day,path,title,artist,album,ms,plays))return 0;
    return sqlite3_changes(d)==1||ls_store_step(insert,day,path,title,artist,album,ms,plays);
}
/* Bound cleanup work, reuse free SQLite pages and never VACUUM on playback. */
static inline int ls_store_prune(sqlite3 *d,sqlite3_int64 cutoff,int *removed){
    sqlite3_stmt *s=NULL;
    int ok=sqlite3_prepare_v2(d,"DELETE FROM LISTEN_LOG WHERE ID IN "
        "(SELECT ID FROM LISTEN_LOG WHERE AT<?1 ORDER BY AT LIMIT ?2)",-1,&s,NULL)==SQLITE_OK &&
        sqlite3_bind_int64(s,1,cutoff)==SQLITE_OK &&
        sqlite3_bind_int(s,2,LS_PRUNE_BATCH)==SQLITE_OK && sqlite3_step(s)==SQLITE_DONE;
    if(ok)*removed=sqlite3_changes(d);
    sqlite3_finalize(s);
    return ok;
}
#endif
