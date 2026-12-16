/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Explicit, read-only, one-shot diagnostic for incorrectly classified files.
 * Run only with the card in local mode and no active USB/server session. */
#define _FILE_OFFSET_BITS 64
#include "../../ui/release_type.h"
#include "../../ui/sqlite3.h"
#include <errno.h>
#include <inttypes.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static void cache(const char *db,const char *path,const struct stat *st){
    sqlite3 *d=NULL;sqlite3_stmt *q=NULL;
    if(sqlite3_open_v2(db,&d,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK){
        printf("cache %s: unavailable\n",db);goto out;
    }
    sqlite3_busy_timeout(d,150);
    if(sqlite3_prepare_v2(d,"PRAGMA user_version",-1,&q,NULL)==SQLITE_OK&&sqlite3_step(q)==SQLITE_ROW)
        printf("cache %s schema=%d\n",db,sqlite3_column_int(q,0));
    sqlite3_finalize(q);q=NULL;
    if(sqlite3_prepare_v2(d,"SELECT KIND,DEV,INO,SIZE,MT,MN,CT,CN FROM TAGS WHERE PATH=?",-1,&q,NULL)!=SQLITE_OK){
        printf("cache query: %s\n",sqlite3_errmsg(d));goto out;
    }
    sqlite3_bind_text(q,1,path,-1,SQLITE_TRANSIENT);
    int rc=sqlite3_step(q);
    if(rc==SQLITE_ROW){
        int match=st&&sqlite3_column_int64(q,1)==(sqlite3_int64)st->st_dev&&
            sqlite3_column_int64(q,2)==(sqlite3_int64)st->st_ino&&sqlite3_column_int64(q,3)==st->st_size&&
            sqlite3_column_int64(q,4)==st->st_mtim.tv_sec&&sqlite3_column_int64(q,5)==st->st_mtim.tv_nsec&&
            sqlite3_column_int64(q,6)==st->st_ctim.tv_sec&&sqlite3_column_int64(q,7)==st->st_ctim.tv_nsec;
        printf("cached kind=%d identity_matches=%d\n",sqlite3_column_int(q,0),match);
    }else printf("cache row: %s\n",rc==SQLITE_DONE?"absent":sqlite3_errmsg(d));
out:
    sqlite3_finalize(q);if(d)sqlite3_close(d);
}
int main(int argc,char **argv){
    if(argc!=2||!argv[1][0]){fprintf(stderr,"usage: release-probe 'filename or album substring'\n");return 2;}
    sqlite3 *d=NULL;sqlite3_stmt *q=NULL;int result=1;
    if(sqlite3_open_v2("/usr/data/fiio/db/song.db",&d,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK){
        fprintf(stderr,"song.db: %s\n",d?sqlite3_errmsg(d):"open failed");goto done;
    }
    sqlite3_busy_timeout(d,150);
    if(sqlite3_prepare_v2(d,"WITH MATCHED AS (SELECT DISTINCT ALBUM,COALESCE(ALBUM_ARTIST,ARTIST) OWNER FROM SONG WHERE instr(PATH,?1)>0 OR instr(ALBUM,?1)>0) SELECT DISTINCT S.PATH,S.ALBUM,COALESCE(S.ALBUM_ARTIST,S.ARTIST) FROM SONG S JOIN MATCHED M ON S.ALBUM IS M.ALBUM AND COALESCE(S.ALBUM_ARTIST,S.ARTIST) IS M.OWNER WHERE S.PATH IS NOT NULL AND lower(S.PATH) NOT LIKE '%.m4b' ORDER BY 2,3,1 LIMIT 100",-1,&q,NULL)!=SQLITE_OK){
        fprintf(stderr,"query: %s\n",sqlite3_errmsg(d));goto done;
    }
    sqlite3_bind_text(q,1,argv[1],-1,SQLITE_TRANSIENT);
    int step,count=0;
    while((step=sqlite3_step(q))==SQLITE_ROW){
        count++;
        const char *p=(const char*)sqlite3_column_text(q,0),*album=(const char*)sqlite3_column_text(q,1),*artist=(const char*)sqlite3_column_text(q,2);
        printf("\nPATH=%s\nALBUM=%s\nOWNER=%s\n",p?p:"(null)",album?album:"(null)",artist?artist:"(null)");
        if(!p)continue;
        struct stat st;int stat_ok=stat(p,&st)==0;
        if(!stat_ok)printf("stat: %s\n",strerror(errno));
        else printf("stat: size=%" PRIdMAX " inode=%" PRIuMAX "\n",(intmax_t)st.st_size,(uintmax_t)st.st_ino);
        size_t n=strlen(p);
        if(stat_ok&&S_ISREG(st.st_mode)){
            FILE *f=fopen(p,"rb");enum release_kind kind=RELEASE_UNKNOWN;
            if(!f)printf("open: %s\n",strerror(errno));
            else{
                int ok=n>=5&&!strcasecmp(p+n-5,".flac")?release_flac_read(f,&kind):n>=4&&!strcasecmp(p+n-4,".mp3")?release_mp3_read(f,&kind):0;
                printf("parser_ok=%d kind=%d (0=unknown,1=album,2=ep,3=single,4=conflict)\n",ok,(int)kind);fclose(f);
            }
        }
        cache("/usr/data/diskos_release_tags_v1.db",p,stat_ok?&st:NULL);
        cache("/tmp/diskos_server_preview_release_tags.db",p,stat_ok?&st:NULL);
    }
    printf("matching database rows=%d%s\n",count,count==100?" (limit reached)":"");
    result=step==SQLITE_DONE&&count?0:1;
done:
    sqlite3_finalize(q);if(d)sqlite3_close(d);return result;
}
