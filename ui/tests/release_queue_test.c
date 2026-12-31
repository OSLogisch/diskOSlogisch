/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include "../musicdb.c"

int main(void){
    assert(sqlite3_open(":memory:",&g_db)==SQLITE_OK);
    assert(register_release_folder(g_db)==SQLITE_OK);
    assert(sqlite3_exec(g_db,
        "CREATE TABLE SONG(ID INTEGER PRIMARY KEY,ALBUM_ARTIST,ARTIST,ALBUM,PATH,DISC,TRACK,TITLE,TITLE_CODE,NAME_CODE);"
        "WITH RECURSIVE seq(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM seq WHERE i<17)"
        " INSERT INTO SONG SELECT i,'A','A','Shared','/music/album/'||"
        " CASE WHEN i<10 THEN 'CD 1/' ELSE 'Disk-02/' END||i||'.flac',"
        " CASE WHEN i<10 THEN 1 ELSE 2 END,i,NULL,0,i FROM seq;"
        "INSERT INTO SONG VALUES(18,'A','A','Shared','/music/single/1.flac',1,1,NULL,0,1);",
        NULL,NULL,NULL)==SQLITE_OK);
    mdb_album_key_t keys[2],*artist=NULL;
    int counts[2],reps[2];
    assert(mdb_album_keys(keys,counts,reps,2)==2);
    g_artist_mode=1;
    assert(mdb_artist_release_keys("A",&artist)==2);
    for(int i=0;i<2;i++){
        int single=!strcmp(keys[i].folder,"/music/single");
        assert(!strcmp(keys[i].folder,single?"/music/single":"/music/album"));
        assert(!ap_key_cmp(&keys[i],&artist[single]));
        assert(counts[i]==(single?1:17) && reps[i]==(single?18:1));
        mdb_plan_t plan;
        assert(mdb_album_plan(&keys[i],&plan));
        assert(plan.list_type==5 && plan.count==counts[i]);
        char paths[18][TRACK_PATH_MAX];
        assert(mdb_album_key_cover_paths(&keys[i],paths,18)==plan.count);
        for(int j=0;j<plan.count;j++){
            assert(plan.ids[j]==reps[i]+j);
            assert(!strncmp(paths[j],keys[i].folder,strlen(keys[i].folder)));
        }
        free(plan.ids);
    }
    free(artist);
    sqlite3_close(g_db);
    puts("Folder-specific covers, artist keys and exact playback queues passed");
}
