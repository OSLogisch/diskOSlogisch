/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LISTENING_STATS_LOGIC_H
#define DISKOS_LISTENING_STATS_LOGIC_H
#include <stdint.h>
#include <time.h>
typedef struct { unsigned seq,epoch,at; long pos; int valid,playing; } ls_clock;
/* Only fresh position reports, continuous transport and monotonic time
 * can contribute. Conservative across missed reports, seeks or pauses. */
static inline unsigned ls_advance(ls_clock *c,unsigned now,unsigned seq,unsigned epoch,long pos,int playing){
    if(pos<0){c->valid=0;return 0;}
    if(!c->valid || epoch!=c->epoch || !playing || !c->playing){
        *c=(ls_clock){seq,epoch,now,pos,1,playing};return 0;
    }
    if(seq==c->seq || (unsigned)(seq-c->seq)>=0x80000000u)return 0; /* duplicates and out-of-order reports */
    unsigned elapsed=now-c->at;
    uint64_t delta=pos>c->pos?(uint64_t)pos-(uint64_t)c->pos:0;
    *c=(ls_clock){seq,epoch,now,pos,1,playing};
    if(elapsed>15000u || delta>(uint64_t)elapsed+1000u)return 0;
    return delta>elapsed?elapsed:(unsigned)delta;
}
/* Include today and the previous days-1 local calendar dates. Let mktime
 * resolve DST at the target midnight instead of subtracting 24-hour days. */
static inline time_t ls_period_start(time_t now,int days){
    struct tm local;
    if(days<=0 || !localtime_r(&now,&local))return 0;
    local.tm_mday-=days-1;
    local.tm_hour=local.tm_min=local.tm_sec=0;
    local.tm_isdst=-1;
    time_t start=mktime(&local);
    return start<0?0:start;
}
static inline time_t ls_next_day(time_t now){
    struct tm local;
    if(!localtime_r(&now,&local))return 0;
    local.tm_mday++;
    local.tm_hour=local.tm_min=local.tm_sec=0;
    local.tm_isdst=-1;
    time_t end=mktime(&local);
    return end>now?end:0;
}
static inline unsigned ls_before_day(unsigned ms,struct timespec now,time_t boundary){
    if(now.tv_sec<boundary)return ms;
    int64_t seconds=(int64_t)now.tv_sec-boundary;
    if(seconds>(int64_t)(ms/1000))return 0;
    unsigned after=(unsigned)seconds*1000u+(unsigned)(now.tv_nsec/1000000L);
    return ms>after?ms-after:0;
}
static inline int ls_counts(uint64_t ms,long duration){
    return ms>=30000u || (duration>0 && ms>=5000u && ms>=(uint64_t)duration-(uint64_t)duration/10u);
}
#endif
