/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../../ui/server_playlist_import.h"
#include <assert.h>
static sqlite3 *db;
static int fail_add;
static int sync_registry(void){return 1;}
static long create(const char *name){
    sqlite3_stmt *s;assert(sqlite3_prepare_v2(db,"INSERT INTO PLAYLIST_INFO(NAME) VALUES(?);",-1,&s,0)==SQLITE_OK);
    sqlite3_bind_text(s,1,name,-1,SQLITE_STATIC);assert(sqlite3_step(s)==SQLITE_DONE);sqlite3_finalize(s);return (long)sqlite3_last_insert_rowid(db);
}
static int add(long pid,const char *path,int *hard){
    if(fail_add&&strstr(path,"01.flac")){*hard=1;return 0;}
    sqlite3_stmt *s;assert(sqlite3_prepare_v2(db,"INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH) VALUES(?,?);",-1,&s,0)==SQLITE_OK);
    sqlite3_bind_int64(s,1,pid);sqlite3_bind_text(s,2,path,-1,SQLITE_STATIC);assert(sqlite3_step(s)==SQLITE_DONE);sqlite3_finalize(s);return 1;
}
static int parse(const char *text,spl_draft *p){FILE *f=tmpfile();assert(f);fputs(text,f);rewind(f);int r=spl_parse(f,"/test",p);fclose(f);return r;}
int main(void){
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"CREATE TABLE PLAYLIST_INFO(ID INTEGER PRIMARY KEY,NAME TEXT);CREATE TABLE SONG(PATH TEXT,IS_CUE INT,IS_ISO INT);CREATE TABLE CUSTOM_PLAYLIST(ID INTEGER PRIMARY KEY,PLAYLIST_ID INT,PATH TEXT);INSERT INTO SONG VALUES('/test/A/01.flac',0,0),('/test/A/02.mp3',0,0),('/test/else/absent.mp3',0,0),('/test/cue.flac',1,0);",0,0,0)==SQLITE_OK);
    spl_draft p;assert(parse("#EXTM3U\n#PLAYLIST:Test\nA/02.mp3\nA/01.flac\n",&p));
    fail_add=1;assert(spl_apply(db,&p,sync_registry,create,add,NULL)==-1);
    int n;assert(spl_count(db,"SELECT COUNT(*) FROM PLAYLIST_INFO WHERE NAME=?;","Test",&n)&&!n);
    long pid=0;fail_add=0;assert(spl_apply(db,&p,sync_registry,create,add,&pid)==2&&pid>0);
    assert(spl_apply(db,&p,sync_registry,create,add,NULL)==0);
    assert(parse("#EXTM3U\n#PLAYLIST:Missing\nA/01.flac\nabsent.mp3\n",&p));
    assert(spl_apply(db,&p,sync_registry,create,add,NULL)==0);
    assert(spl_count(db,"SELECT COUNT(*) FROM PLAYLIST_INFO WHERE NAME=?;","Missing",&n)&&!n);
    assert(parse("#EXTM3U\n#PLAYLIST:Cue\ncue.flac\n",&p));assert(spl_apply(db,&p,sync_registry,create,add,NULL)==0);
    assert(!parse("#EXTM3U\n#PLAYLIST:Bad\n../escape.mp3\n",&p));
    assert(!parse("#EXTM3U\n#PLAYLIST:Bad\nA/01.flac\n./A/01.flac\n",&p));
    assert(!parse("#EXTM3U\n#PLAYLIST:Bad\nA/01.flac",&p));
    sqlite3_close(db);puts("PASS: strict playlist parsing, exact paths, order, duplicate name refusal and transaction rollback");
}
