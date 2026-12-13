/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Explicit, bounded, read-only device diagnostic. A matching snapshot is NOT
 * proof the stock player has released the reserved slot. Never use as a gate. */
#define _POSIX_C_SOURCE 200809L
#include <sqlite3.h>
#include "../local_queue_stock_order.h"
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#define LIMIT 4096
#define DEFAULT_DB "/usr/data/fiio/db/song.db"
#define DEFAULT_CONFIG "/usr/data/fiio/db/sysconfig.db"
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
/* Stock shuffle is a permutation of base row IDs, not a list of paths.
 * Hash it independently of the current mode. Invalid/missing shuffle
 * evidence does not invalidate the ordinary stock/slot comparison. */
static const char *shuffle_snapshot(sqlite3 *db,const sqlite3_int64 *ids,unsigned n,
                                    unsigned *count,uint64_t *hash){
    sqlite3_stmt *s=NULL;unsigned char seen[LIMIT]={0};
    const char *state="unavailable";int rc;
    if(sqlite3_prepare_v2(db,"SELECT POS_ID FROM LIST_SONG_3 ORDER BY ID",-1,&s,NULL)!=SQLITE_OK)goto done;
    state="valid";
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        if(*count>=LIMIT){state="limit";goto done;}
        sqlite3_int64 id=sqlite3_column_int64(s,0);
        ++*count;hash_int(hash,(uint64_t)id);
        unsigned lo=0,hi=n;
        while(lo<hi){unsigned m=lo+(hi-lo)/2;if(ids[m]<id)lo=m+1;else hi=m;}
        if(sqlite3_column_type(s,0)!=SQLITE_INTEGER || lo==n || ids[lo]!=id || seen[lo])state="invalid";
        else seen[lo]=1;
    }
    if(rc!=SQLITE_DONE)state="unavailable";
    else if(!*count)state="empty";
    else if(*count!=n)state="invalid";
done:
    sqlite3_finalize(s);return state;
}
/* Compare the full V2.57 sorted projection using BINARY collation.
 * For ordinary user/stock TEXT codes the real collation can differ;
 * for generated BLOB codes it cannot. Neither is a reader-idle proof. */
static const char *sorted_copy(sqlite3 *db,unsigned n,uint64_t stock_hash,int *equal,int *source_equal){
    sqlite3_stmt *s=NULL,*source=NULL;uint64_t h=UINT64_C(14695981039346656037);
    unsigned rows=0;const char *state="unavailable";int rc,source_match=1;
    *equal=*source_equal=-1;
    if(sqlite3_prepare_v2(db,LQSO_QUERY,-1,&s,NULL)!=SQLITE_OK ||
       sqlite3_bind_int(s,1,5)!=SQLITE_OK || sqlite3_bind_int(s,2,-1000)!=SQLITE_OK)goto done;
    /* Exact identity comparison, no hash collision. An old firmware
     * schema may lack the source columns; report unavailable, not false. */
    if(sqlite3_prepare_v2(db,"SELECT POS_ID,SONG_TYPE FROM LIST_SONG_0 ORDER BY ID",-1,&source,NULL)!=SQLITE_OK){
        sqlite3_finalize(source);source=NULL;
    }
    int sr=source?sqlite3_step(source):SQLITE_DONE;
    while((rc=sqlite3_step(s))==SQLITE_ROW){
        if(++rows>LIMIT){state="limit";goto done;}
        if(source){
            if(sr!=SQLITE_ROW || sqlite3_column_type(source,0)!=SQLITE_INTEGER ||
               sqlite3_column_type(source,1)!=SQLITE_INTEGER ||
               sqlite3_column_int64(source,0)!=sqlite3_column_int64(s,0) ||
               sqlite3_column_int64(source,1)!=5)source_match=0;
            if(sr==SQLITE_ROW)sr=sqlite3_step(source);
        }
        const unsigned char *p=sqlite3_column_text(s,1);int len=sqlite3_column_bytes(s,1);
        if(!p || len<=0 || len>4096 || memchr(p,0,(size_t)len)){state="invalid";goto done;}
        hash_int(&h,(uint64_t)len);for(int i=0;i<len;i++)hash_byte(&h,p[i]);
        hash_int(&h,(uint64_t)sqlite3_column_int64(s,8));
        hash_int(&h,(uint64_t)((!!sqlite3_column_int(s,9))|((!!sqlite3_column_int(s,10))<<1)));
    }
    if(rc==SQLITE_DONE){
        state="binary-candidate";*equal=rows>0 && rows==n && h==stock_hash;
        if(source && (sr==SQLITE_DONE || sr==SQLITE_ROW))
            *source_equal=source_match && sr==SQLITE_DONE && rows>0 && rows==n;
    }
done:
    sqlite3_finalize(s);sqlite3_finalize(source);return state;
}
/* Separate DB: saved mode/folder-jump hints are NOT atomic with song.db
 * and are not proof of actual mode application or a natural end. */
static void saved_config(const char *path,int *mode,int *folder){
    *mode=*folder=-1;
    if(!path)return;
    sqlite3 *db=NULL;sqlite3_stmt *s=NULL;
    if(sqlite3_open_v2(path,&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK)goto done;
    sqlite3_busy_timeout(db,0);
    if(sqlite3_prepare_v2(db,"SELECT PLAY_MODE,FOLDER_JUMP FROM SYSCONFIG WHERE ID=1",-1,&s,NULL)==SQLITE_OK &&
       sqlite3_step(s)==SQLITE_ROW){
        int m=sqlite3_column_int(s,0),f=sqlite3_column_int(s,1);
        if(sqlite3_column_type(s,0)==SQLITE_INTEGER && m>=0 && m<=4)*mode=m;
        if(sqlite3_column_type(s,1)==SQLITE_INTEGER && (f==0 || f==1))*folder=f;
    }
done:
    sqlite3_finalize(s);if(db)sqlite3_close(db);
}
static int sample(const char *path,const char *config,unsigned i){
    sqlite3 *db=NULL;sqlite3_stmt *stock=NULL,*slot=NULL,*identity=NULL;
    uint64_t start=now_ms(),a=UINT64_C(14695981039346656037),b=a;
    uint64_t stock_ids=a,slot_ids=a,shuffle_hash=a;
    sqlite3_int64 ids[LIMIT];unsigned shuffle_count=0;
    int id_order=1,sorted_equal=-1,source_equal=-1;const char *shuffle="unavailable",*sorted="unavailable";
    const char *owner="unknown";sqlite3_int64 first=0;
    unsigned na=0,nb=0;int match=1,ok=0,rc=SQLITE_ERROR;
    const char *reason="sqlite";
    if((rc=sqlite3_open_v2(path,&db,SQLITE_OPEN_READONLY,NULL))!=SQLITE_OK)goto done;
    sqlite3_busy_timeout(db,0);
    if((rc=sqlite3_exec(db,"BEGIN",NULL,NULL,NULL))!=SQLITE_OK)goto done;
    if((rc=registry(db,&owner,&first))!=SQLITE_OK)goto done;
    if((rc=sqlite3_prepare_v2(db,"SELECT PATH,IFNULL(TRACK,0),IS_CUE,IS_ISO,ID FROM LIST_SONG_0 ORDER BY ID",-1,&stock,NULL))!=SQLITE_OK)goto done;
    /* Keep the exact stage verifier query shape. Adding ID can change a
     * covering-index query plan; compare the separate ID projection before
     * treating its row identities as aligned with the content sequence. */
    if((rc=sqlite3_prepare_v2(db,"SELECT PATH,TRACK,IS_CUE,IS_ISO FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000",-1,&slot,NULL))!=SQLITE_OK)goto done;
    if((rc=sqlite3_prepare_v2(db,"SELECT PATH,TRACK,IS_CUE,IS_ISO,ID FROM CUSTOM_PLAYLIST WHERE PLAYLIST_ID=-1000",-1,&identity,NULL))!=SQLITE_OK)goto done;
    int ra=sqlite3_step(stock),rb=sqlite3_step(slot),ri=sqlite3_step(identity);
    for(;;){
        if(ra!=SQLITE_ROW && ra!=SQLITE_DONE){rc=ra;goto done;}
        if(rb!=SQLITE_ROW && rb!=SQLITE_DONE){rc=rb;goto done;}
        if(ri!=SQLITE_ROW && ri!=SQLITE_DONE){rc=ri;goto done;}
        if(ra==SQLITE_DONE && rb==SQLITE_DONE){if(ri!=SQLITE_DONE)id_order=0;break;}
        if((ra==SQLITE_ROW && ++na>LIMIT)||(rb==SQLITE_ROW && ++nb>LIMIT)){reason="limit";goto done;}
        if((ra==SQLITE_ROW && !row_hash(stock,&a))||(rb==SQLITE_ROW && !row_hash(slot,&b))){reason="invalid-row";goto done;}
        if(ra==SQLITE_ROW){
            ids[na-1]=sqlite3_column_int64(stock,4);
            if(ids[na-1]<=0 || (na>1 && ids[na-1]<=ids[na-2])){reason="invalid-row";goto done;}
            hash_int(&stock_ids,(uint64_t)ids[na-1]);
        }
        if(rb!=ri || (rb==SQLITE_ROW && !same_row(slot,identity)))id_order=0;
        if(ri==SQLITE_ROW)hash_int(&slot_ids,(uint64_t)sqlite3_column_int64(identity,4));
        if(ra!=rb || !same_row(stock,slot))match=0;
        if(ra==SQLITE_ROW)ra=sqlite3_step(stock);
        if(rb==SQLITE_ROW)rb=sqlite3_step(slot);
        if(ri==SQLITE_ROW)ri=sqlite3_step(identity);
    }
    shuffle=shuffle_snapshot(db,ids,na,&shuffle_count,&shuffle_hash);
    sorted=sorted_copy(db,na,a,&sorted_equal,&source_equal);
    ok=1;
done:
    sqlite3_finalize(stock);sqlite3_finalize(slot);sqlite3_finalize(identity);
    if(db){if(!sqlite3_get_autocommit(db))sqlite3_exec(db,"ROLLBACK",NULL,NULL,NULL);sqlite3_close(db);}
    int mode,folder;saved_config(config,&mode,&folder);
    if(ok){
        if(nb && (!strcmp(owner,"absent") || !strcmp(owner,"empty")))owner="orphaned";
        printf("sample=%u ms=%" PRIu64 " elapsed=%" PRIu64 " stock=%u slot=%u equal=%d stock_hash=%016" PRIx64 " slot_hash=%016" PRIx64
               " stock_ids=%016" PRIx64 " slot_ids=%016" PRIx64 " registry=%s first_id=%" PRId64
               " slot_id_order=%d shuffle=%s shuffle_count=%u shuffle_hash=%016" PRIx64 " saved_mode=%d folder_jump=%d copy_order=%s copy_equal=%d copy_source_equal=%d\n",
               i,start,now_ms()-start,na,nb,match&&na>0,a,b,stock_ids,slot_ids,owner,(int64_t)first,
               id_order,shuffle,shuffle_count,shuffle_hash,mode,folder,sorted,sorted_equal,source_equal);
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
    if(argc>5 || (argc>2 && !number(argv[2],1,240,&count)) || (argc>3 && !number(argv[3],100,5000,&interval))){
        fprintf(stderr,"usage: %s [song.db [samples 1..240 [interval_ms 100..5000 [sysconfig.db]]]]\n",argv[0]);return 2;
    }
    const char *path=argc>1?argv[1]:DEFAULT_DB;
    const char *config=argc>4?argv[4]:!strcmp(path,DEFAULT_DB)?DEFAULT_CONFIG:NULL;
    int success=0;
    puts("queue-slot-trace: read-only snapshots; equal=1 is NOT proof of slot release");
    for(long i=0;i<count;i++){
        success+=sample(path,config,(unsigned)i);
        if(i+1<count){struct timespec wait={interval/1000,(interval%1000)*1000000};while(nanosleep(&wait,&wait)&&errno==EINTR){}}
    }
    return success?0:1;
}
