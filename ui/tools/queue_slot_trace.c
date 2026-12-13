/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Explicit, bounded, read-only device diagnostic. A matching snapshot is NOT
 * proof the stock player has released the reserved slot. Never use as a gate. */
#define _POSIX_C_SOURCE 200809L
#include <sqlite3.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#define LIMIT 4096
#define DEFAULT_DB "/usr/data/fiio/db/song.db"
static uint64_t now_ms(void){
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;
    return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u;
}
static void hash_byte(uint64_t *h,unsigned char b){*h=(*h^b)*UINT64_C(1099511628211);}
static void hash_int(uint64_t *h,uint64_t v){for(int i=0;i<8;i++){hash_byte(h,(unsigned char)v);v>>=8;}}
static int flags(sqlite3_stmt *s){return (!!sqlite3_column_int(s,2))|((!!sqlite3_column_int(s,3))<<1);}
static int row_hash(sqlite3_stmt *s,uint64_t *h){
    const unsigned char *p=sqlite3_column_text(s,0);int n=sqlite3_column_bytes(s,0);
    if(!p || n<=0 || n>4096 || memchr(p,0,(size_t)n))return 0;
    hash_int(h,(uint64_t)n);for(int i=0;i<n;i++)hash_byte(h,p[i]);
    hash_int(h,(uint64_t)sqlite3_column_int64(s,1));hash_int(h,(uint64_t)flags(s));return 1;
}
static int same_row(sqlite3_stmt *a,sqlite3_stmt *b){
    int n=sqlite3_column_bytes(a,0);
    return n==sqlite3_column_bytes(b,0) && !memcmp(sqlite3_column_text(a,0),sqlite3_column_text(b,0),(size_t)n) &&
        sqlite3_column_int64(a,1)==sqlite3_column_int64(b,1) && flags(a)==flags(b);
}
/* Registry sequence zero matters: a different negative LIST_ID can make
 * type-5/seq-0 select a different playlist. Report the state without
 * publishing user playlist names or treating this as lifetime evidence. */
static int registry(sqlite3 *db,const char **state,sqlite3_int64 *first){
    sqlite3_stmt *s=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT LIST_ID,LIST_NAME FROM CUSTOM_PLAYLIST_INDEX ORDER BY LIST_ID LIMIT 1",-1,&s,NULL);
    if(rc==SQLITE_OK){
        rc=sqlite3_step(s);
        if(rc==SQLITE_DONE){*state="empty";rc=SQLITE_OK;}
        else if(rc==SQLITE_ROW){
            *first=sqlite3_column_int64(s,0);
            const unsigned char *name=sqlite3_column_text(s,1);
            int len=sqlite3_column_bytes(s,1);
            if(*first==-1000)
                *state=name && len==11 && !memcmp(name,"diskos-book",11)?"owned":"foreign";
            else *state=*first< -1000?"preceded":"absent";
            rc=SQLITE_OK;
        }
    }
    sqlite3_finalize(s);return rc;
}
static int sample(const char *path,unsigned i){
    sqlite3 *db=NULL;sqlite3_stmt *stock=NULL,*slot=NULL;
    uint64_t start=now_ms(),a=UINT64_C(14695981039346656037),b=a;
    uint64_t stock_ids=a,slot_ids=a;
    const char *owner="unknown";sqlite3_int64 first=0;
    unsigned na=0,nb=0;int match=1,ok=0,rc=SQLITE_ERROR;
    const char *reason="sqlite";
    if((rc=sqlite3_open_v2(path,&db,SQLITE_OPEN_READONLY,NULL))!=SQLITE_OK)goto done;
    sqlite3_busy_timeout(db,0);
    if((rc=sqlite3_exec(db,"BEGIN",NULL,NULL,NULL))!=SQLITE_OK)goto done;
    if((rc=registry(db,&owner,&first))!=SQLITE_OK)goto done;
    if((rc=sqlite3_prepare_v2(db,"SELECT PATH,IFNULL(TRACK,0),IS_CUE,IS_ISO,ID FROM LIST_SONG_0 ORDER BY ID",-1,&stock,NULL))!=SQLITE_OK)goto done;
    /* Match the existing type-5 query shape; do not impose an extra sort. */
    if((rc=sqlite3_prepare_v2(db,"SELECT PATH,TRACK,IS_CUE,IS_ISO,ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000",-1,&slot,NULL))!=SQLITE_OK)goto done;
    int ra=sqlite3_step(stock),rb=sqlite3_step(slot);
    for(;;){
        if(ra!=SQLITE_ROW && ra!=SQLITE_DONE){rc=ra;goto done;}
        if(rb!=SQLITE_ROW && rb!=SQLITE_DONE){rc=rb;goto done;}
        if(ra==SQLITE_DONE && rb==SQLITE_DONE)break;
        if((ra==SQLITE_ROW && ++na>LIMIT)||(rb==SQLITE_ROW && ++nb>LIMIT)){reason="limit";goto done;}
        if((ra==SQLITE_ROW && !row_hash(stock,&a))||(rb==SQLITE_ROW && !row_hash(slot,&b))){reason="invalid-row";goto done;}
        if(ra==SQLITE_ROW)hash_int(&stock_ids,(uint64_t)sqlite3_column_int64(stock,4));
        if(rb==SQLITE_ROW)hash_int(&slot_ids,(uint64_t)sqlite3_column_int64(slot,4));
        if(ra!=rb || !same_row(stock,slot))match=0;
        if(ra==SQLITE_ROW)ra=sqlite3_step(stock);
        if(rb==SQLITE_ROW)rb=sqlite3_step(slot);
    }
    ok=1;
done:
    sqlite3_finalize(stock);sqlite3_finalize(slot);
    if(db){if(!sqlite3_get_autocommit(db))sqlite3_exec(db,"ROLLBACK",NULL,NULL,NULL);sqlite3_close(db);}
    if(ok){
        if(nb && (!strcmp(owner,"absent") || !strcmp(owner,"empty")))owner="orphaned";
        printf("sample=%u ms=%" PRIu64 " elapsed=%" PRIu64 " stock=%u slot=%u equal=%d stock_hash=%016" PRIx64 " slot_hash=%016" PRIx64
               " stock_ids=%016" PRIx64 " slot_ids=%016" PRIx64 " registry=%s first_id=%" PRId64 "\n",
               i,start,now_ms()-start,na,nb,match&&na>0,a,b,stock_ids,slot_ids,owner,(int64_t)first);
    }
    else printf("sample=%u ms=%" PRIu64 " elapsed=%" PRIu64 " unavailable=%s rc=%d\n",i,start,now_ms()-start,reason,rc);
    fflush(stdout);return ok;
}
static int number(const char *s,long lo,long hi,long *out){
    char *end;errno=0;long n=strtol(s,&end,10);
    if(errno || end==s || *end || n<lo || n>hi)return 0;
    *out=n;return 1;
}
int main(int argc,char **argv){
    long count=60,interval=500;
    if(argc>4 || (argc>2 && !number(argv[2],1,240,&count)) || (argc>3 && !number(argv[3],100,5000,&interval))){
        fprintf(stderr,"usage: %s [song.db [samples 1..240 [interval_ms 100..5000]]]\n",argv[0]);return 2;
    }
    const char *path=argc>1?argv[1]:DEFAULT_DB;int success=0;
    puts("queue-slot-trace: read-only snapshots; equal=1 is NOT proof of slot release");
    for(long i=0;i<count;i++){
        success+=sample(path,(unsigned)i);
        if(i+1<count){struct timespec wait={interval/1000,(interval%1000)*1000000};while(nanosleep(&wait,&wait)&&errno==EINTR){}}
    }
    return success?0:1;
}
