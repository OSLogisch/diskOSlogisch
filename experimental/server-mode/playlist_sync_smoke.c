/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../../ui/server_playlist_sync.h"
#include <assert.h>
static sqlite3 *db;
static int fail;
static int add(long pid,const char *path,int *hard){
    if(fail&&strstr(path,"one.mp3")){*hard=1;return 0;}
    sqlite3_stmt *s;assert(sqlite3_prepare_v2(db,"INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,IS_CUE,IS_ISO) VALUES(?,?,0,0);",-1,&s,0)==SQLITE_OK);
    sqlite3_bind_int64(s,1,pid);sqlite3_bind_text(s,2,path,-1,SQLITE_STATIC);assert(sqlite3_step(s)==SQLITE_DONE);sqlite3_finalize(s);return 1;
}
static int rename_pl(long pid,const char *name){
    sqlite3_stmt *s;assert(sqlite3_prepare_v2(db,"UPDATE PLAYLIST_INFO SET NAME=? WHERE ID=?;",-1,&s,0)==SQLITE_OK);
    sqlite3_bind_text(s,1,name,-1,SQLITE_STATIC);sqlite3_bind_int64(s,2,pid);int ok=sqlite3_step(s)==SQLITE_DONE&&sqlite3_changes(db)==1;sqlite3_finalize(s);return ok;
}
static long create_pl(const char *name){
    sqlite3_stmt *s;assert(sqlite3_prepare_v2(db,"INSERT INTO PLAYLIST_INFO(ID,NAME) VALUES(10,?);",-1,&s,0)==SQLITE_OK);sqlite3_bind_text(s,1,name,-1,SQLITE_STATIC);int ok=sqlite3_step(s)==SQLITE_DONE;sqlite3_finalize(s);return ok?10:0;
}
static int identity(long pid){return pid==10&&sqlite3_exec(db,"INSERT INTO DISKOS_PL_EXPORT VALUES(10,45,'0123456789abcdef0123456789abcdef');",0,0,0)==SQLITE_OK;}
static int remove_pl(long pid){return pid==10&&sqlite3_exec(db,"DELETE FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=10;DELETE FROM PLAYLIST_INFO WHERE ID=10;",0,0,0)==SQLITE_OK;}
int main(void){
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"CREATE TABLE PLAYLIST_INFO(ID INTEGER PRIMARY KEY,NAME TEXT);CREATE TABLE DISKOS_PL_EXPORT(PID INT,UID INT,TOKEN TEXT);CREATE TABLE SONG(PATH TEXT,IS_CUE INT,IS_ISO INT);CREATE TABLE CUSTOM_PLAYLIST(ID INTEGER PRIMARY KEY AUTOINCREMENT,PLAYLIST_ID INT,PATH TEXT,IS_CUE INT,IS_ISO INT);INSERT INTO PLAYLIST_INFO VALUES(7,'Example');INSERT INTO DISKOS_PL_EXPORT VALUES(7,42,'0123456789abcdef0123456789abcdef');INSERT INTO SONG VALUES('/test/one.mp3',0,0),('/test/two.flac',0,0),('/test/three.mp3',0,0);INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,IS_CUE,IS_ISO) VALUES(7,'/test/one.mp3',0,0),(7,'/test/two.flac',0,0),(7,'/test/three.mp3',0,0),(8,'/test/one.mp3',0,0);",0,0,0)==SQLITE_OK);
    sps_snapshot old,now;assert(sps_read(db,7,"/test",&old));
    spl_draft next={.name="Example",.count=2,.path={"/test/two.flac","/test/one.mp3"}};
    fail=1;assert(sps_apply(db,"/test",&old,&next,NULL,add,rename_pl)==-1);
    assert(sps_read(db,7,"/test",&now)&&sps_equal(&old,&now));
    fail=0;assert(sps_apply(db,"/test",&old,&next,NULL,add,rename_pl)==1);
    assert(sps_read(db,7,"/test",&now)&&now.uid==42&&now.count==2&&!strcmp(now.path[0],next.path[0])&&!strcmp(now.path[1],next.path[1]));
    assert(sps_apply(db,"/test",&old,&next,NULL,add,rename_pl)==0);
    assert(sps_apply(db,"/test",&now,&next,NULL,add,rename_pl)==2);
    strcpy(next.path[1],"/test/three.mp3");assert(sps_apply(db,"/test",&now,&next,NULL,add,rename_pl)==0);
    sps_catalog cat;assert(sps_catalog_read(db,"/test",&cat)&&cat.count==3);
    strcpy(next.name,"Renamed");assert(sps_apply(db,"/test",&now,&next,&cat,add,rename_pl)==1);
    assert(sps_read(db,7,"/test",&now)&&!strcmp(now.name,"Renamed")&&now.uid==42&&!strcmp(now.path[1],"/test/three.mp3"));
    /* Batch rollback must undo a successful edit when a later one conflicts. */
    assert(sqlite3_exec(db,"BEGIN IMMEDIATE;",0,0,0)==SQLITE_OK);
    strcpy(next.name,"Temporary");assert(sps_apply(db,"/test",&now,&next,&cat,add,rename_pl)==1);
    assert(sps_apply(db,"/test",&now,&next,&cat,add,rename_pl)==0);
    assert(sqlite3_exec(db,"ROLLBACK;",0,0,0)==SQLITE_OK);
    assert(sps_read(db,7,"/test",&old)&&sps_equal(&old,&now));
    int n;assert(spl_count(db,"SELECT COUNT(*) FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=8 AND PATH=?;","/test/one.mp3",&n)&&n==1);
    assert(sqlite3_exec(db,"UPDATE DISKOS_PL_EXPORT SET TOKEN='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa' WHERE PID=7;",0,0,0)==SQLITE_OK);
    strcpy(next.path[1],"/test/three.mp3");strcpy(next.name,"Renamed");assert(sps_apply(db,"/test",&now,&next,&cat,add,rename_pl)==0);
    /* Keep the original import proof small but allow larger native drafts. */
    FILE *f=tmpfile();assert(f);fputs("#EXTM3U\n#PLAYLIST:Large\n",f);
    for(unsigned i=0;i<SPL_MAX;i++)fprintf(f,"track-%04u.mp3\n",i);
    rewind(f);assert(!spl_parse(f,"/test",&next));rewind(f);
    assert(spl_parse_limit(f,"/test",&next,SPL_MAX)&&next.count==SPL_MAX);
    fseek(f,0,SEEK_END);fputs("overflow.mp3\n",f);rewind(f);
    assert(!spl_parse_limit(f,"/test",&next,SPL_MAX));fclose(f);
    assert(sqlite3_exec(db,"WITH RECURSIVE seq(i) AS (VALUES(0) UNION ALL SELECT i+1 FROM seq WHERE i<4096) INSERT INTO SONG SELECT printf('/test/track-%04d.mp3',i),0,0 FROM seq;",0,0,0)==SQLITE_OK);
    assert(sps_catalog_read(db,"/test",&cat)&&cat.count==SPS_CATALOG_MAX&&cat.truncated);
    assert(sps_catalog_has(&cat,cat.path[0])&&sps_catalog_has(&cat,cat.path[cat.count-1]));
    assert(!sps_catalog_has(&cat,"/test/missing.mp3"));
    assert(sqlite3_exec(db,"INSERT INTO PLAYLIST_INFO VALUES(9,'Empty');INSERT INTO DISKOS_PL_EXPORT VALUES(9,44,'0123456789abcdef0123456789abcdef');",0,0,0)==SQLITE_OK);
    assert(sps_read(db,9,"/test",&old)&&old.count==0);
    memset(&next,0,sizeof next);strcpy(next.name,"Empty");next.count=1;strcpy(next.path[0],"/test/one.mp3");
    assert(sps_apply(db,"/test",&old,&next,&cat,add,rename_pl)==1);
    assert(sps_read(db,9,"/test",&now)&&now.count==1&&now.uid==44);
    next.count=0;assert(sps_apply(db,"/test",&now,&next,&cat,add,rename_pl)==1);
    assert(sps_read(db,9,"/test",&old)&&old.count==0&&old.uid==44);
    FILE *empty=tmpfile();assert(empty);fputs("#EXTM3U\n#PLAYLIST:Empty\n",empty);rewind(empty);
    assert(!spl_parse(empty,"/test",&next));rewind(empty);assert(spl_parse_mode(empty,"/test",&next,SPL_MAX,1)&&next.count==0);fclose(empty);
    memset(&next,0,sizeof next);strcpy(next.name,"Created");next.count=1;strcpy(next.path[0],"/test/one.mp3");
    assert(sqlite3_exec(db,"BEGIN IMMEDIATE;",0,0,0)==SQLITE_OK);
    long long created_uid=0;
    assert(sps_create(db,"/test",&next,&cat,create_pl,add,identity,&created_uid)==1&&created_uid==45);
    assert(sps_read(db,10,"/test",&old)&&old.count==1&&old.uid==45);
    assert(sps_create(db,"/test",&next,&cat,create_pl,add,identity,&created_uid)==0);
    assert(sps_remove(db,"/test",&old,remove_pl)==1);
    assert(!sps_read(db,10,"/test",&now));
    assert(sqlite3_exec(db,"ROLLBACK;",0,0,0)==SQLITE_OK);
    assert(!sps_read(db,10,"/test",&now));
    FILE *life=tmpfile();assert(life);fputs("#EXTM3U\n#NEW:New playlist\n",life);rewind(life);int kind=0;
    assert(spl_parse_kind(life,"/test",&next,SPL_MAX,1,&kind)&&kind==1);rewind(life);assert(!spl_parse_mode(life,"/test",&next,SPL_MAX,1));fclose(life);
    life=tmpfile();assert(life);fputs("#EXTM3U\n#DELETE:Example\none.mp3\n",life);rewind(life);assert(spl_parse_kind(life,"/test",&next,SPL_MAX,1,&kind)&&kind==2&&next.count==1);fclose(life);
    long ids[SPS_BATCH];unsigned found=0;int partial=0;
    assert(sps_discover(db,"/test",ids,16,&found,&partial)&&found==1&&ids[0]==7);
    assert(sps_discover(db,"/test",ids,0,&found,&partial)&&found==0&&partial);
    assert(sps_discover(db,"/other",ids,16,&found,&partial)&&found==0&&!partial);
    assert(sqlite3_exec(db,"INSERT INTO PLAYLIST_INFO VALUES(11,'Mixed');INSERT INTO DISKOS_PL_EXPORT VALUES(11,46,'0123456789abcdef0123456789abcdef');INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,IS_CUE,IS_ISO) VALUES(11,'/test/one.mp3',0,0),(11,'/real/song.mp3',0,0);",0,0,0)==SQLITE_OK);
    assert(sps_discover(db,"/test",ids,16,&found,&partial)&&found==1&&ids[0]==7&&partial);
    assert(sqlite3_exec(db,"BEGIN IMMEDIATE;",0,0,0)==SQLITE_OK);
    assert(sps_remember_test(db,44));assert(sqlite3_exec(db,"COMMIT;",0,0,0)==SQLITE_OK);
    assert(sps_discover(db,"/test",ids,16,&found,&partial)&&found==2&&ids[0]==7&&ids[1]==9&&partial);
    assert(sqlite3_exec(db,"UPDATE DISKOS_PL_EXPORT SET TOKEN='bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb' WHERE PID=9;",0,0,0)==SQLITE_OK);
    assert(sps_discover(db,"/test",ids,16,&found,&partial)&&found==1&&ids[0]==7);
    assert(sqlite3_exec(db,"BEGIN IMMEDIATE;",0,0,0)==SQLITE_OK);
    assert(sps_remember_test(db,44)&&sps_forget_test(db,9));
    assert(sqlite3_exec(db,"COMMIT;",0,0,0)==SQLITE_OK);
    assert(sps_discover(db,"/test",ids,16,&found,&partial)&&found==1&&ids[0]==7);
    assert(sqlite3_exec(db,"INSERT INTO PLAYLIST_INFO VALUES(20,char(1)||'hidden'),(21,'Empty');",0,0,0)==SQLITE_OK);
    assert(sps_managed_page(db,0,ids,2,&found,&partial)&&found==2&&ids[0]==7&&ids[1]==9&&partial);
    assert(sps_managed_page(db,1,ids,2,&found,&partial)&&found==2&&ids[0]==11&&ids[1]==21&&partial);
    assert(sps_catalog_page(db,"/test",1,&cat)&&cat.count==4&&cat.truncated);
    /* Native synchronization beyond the previous 512-track ceiling,
     * including exact reverse order and immutable UID. */
    assert(sqlite3_exec(db,"INSERT INTO PLAYLIST_INFO VALUES(30,'Large');INSERT INTO DISKOS_PL_EXPORT VALUES(30,99,'0123456789abcdef0123456789abcdef');WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i+1 FROM n WHERE i<699) INSERT INTO SONG SELECT printf('/test/large-%04d.mp3',i),0,0 FROM n;INSERT INTO CUSTOM_PLAYLIST(PLAYLIST_ID,PATH,IS_CUE,IS_ISO) SELECT 30,PATH,0,0 FROM SONG WHERE PATH LIKE '/test/large-%' ORDER BY PATH;",0,0,0)==SQLITE_OK);
    assert(sps_read(db,30,"/test",&old)&&old.count==700&&old.uid==99);
    memset(&next,0,sizeof next);strcpy(next.name,"Large");next.count=old.count;
    for(unsigned i=0;i<next.count;i++)strcpy(next.path[i],old.path[next.count-1-i]);
    assert(sps_apply(db,"/test",&old,&next,NULL,add,rename_pl)==1);
    assert(sps_read(db,30,"/test",&now)&&now.uid==99&&now.count==700&&!strcmp(now.path[0],"/test/large-0699.mp3")&&!strcmp(now.path[699],"/test/large-0000.mp3"));
    /* All managed pages are navigable even at worst-case snapshot sizes. */
    assert(sqlite3_exec(db,"WITH RECURSIVE seq(i) AS (VALUES(100) UNION ALL SELECT i+1 FROM seq WHERE i<129) INSERT INTO PLAYLIST_INFO SELECT i,'Page fixture' FROM seq;",0,0,0)==SQLITE_OK);
    long last=0;unsigned total=0;
    for(unsigned page=0;page<4;page++){
        assert(sps_managed_page(db,page,ids,SP_NATIVE_MANAGED_PAGE_EXISTING,&found,&partial));
        assert(found==(page<2?SP_NATIVE_MANAGED_PAGE_EXISTING:page==2?35-2*SP_NATIVE_MANAGED_PAGE_EXISTING:0));
        for(unsigned i=0;i<found;i++){assert(ids[i]>last);last=ids[i];total++;}
    }
    assert(total==35&&last==129);
    sqlite3_close(db);puts("PASS: native lifetime identity, exact order, subset, stale snapshot, rollback, other playlist preservation");
}
