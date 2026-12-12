/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_WATCH_H
#define DISKOS_LOCAL_QUEUE_WATCH_H
#include "local_queue_live.h"
#define LQW_MAX_AGE 3000u
/* Main-owner observation history only. No database or transport work. */
typedef struct { lql_anchor last; unsigned at; int valid; } lqw;
static inline void lqw_reset(lqw *w){w->valid=0;}
static inline int lqw_valid(const lql_anchor *a){
    return a && a->playing && a->mode>=0 && a->mode<=1 && a->row_id>0 &&
        a->path[0] && memchr(a->path,0,sizeof a->path) && a->duration_ms>0 &&
        a->position_ms>=0 && a->position_ms<=a->duration_ms &&
        lql_position_fresh(a->pos_seq,a->path_seq);
}
/* Emit once per observed new token. Invalid/reset reports can bridge a
 * short metadata gap, but never extend the previous sample's lifetime. */
static inline int lqw_feed(lqw *w,const lql_anchor *a,unsigned now,lql_anchor *previous){
    if(w->valid && now-w->at>LQW_MAX_AGE)lqw_reset(w);
    if(!lqw_valid(a))return 0;
    if(w->valid && lql_same(&w->last,a)){
        if(lql_position_fresh(a->pos_seq,w->last.pos_seq)){
            w->last=*a;w->at=now;
        }
        return 0;
    }
    int hit=w->valid && previous && w->last.generation==a->generation &&
        w->last.transport==a->transport && w->last.library==a->library &&
        w->last.media==a->media && w->last.mode==a->mode &&
        w->last.token!=a->token && w->last.row_id!=a->row_id &&
        lql_position_fresh(a->pos_seq,w->last.pos_seq) &&
        w->last.duration_ms-w->last.position_ms<=2000 &&
        a->position_ms<=1500 && a->duration_ms-a->position_ms>2000;
    if(hit)*previous=w->last;
    w->last=*a;w->at=now;w->valid=1;
    return hit;
}
#endif
