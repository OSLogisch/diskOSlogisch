/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_WATCH_H
#define DISKOS_LOCAL_QUEUE_WATCH_H
#include "local_queue_live.h"
#include "local_queue_timing.h"
/* Main-owner observation history only. No database or transport work. */
typedef struct { lql_anchor last; unsigned at; int valid; } lqw;
static inline void lqw_reset(lqw *w){w->valid=0;}
static inline void lqw_fence(lqw *w,unsigned generation,unsigned transport){
    if(w->valid && (w->last.generation!=generation || w->last.transport!=transport))lqw_reset(w);
}
static inline int lqw_valid(const lql_anchor *a){
    return a && a->playing && a->mode>=0 && a->mode<=1 && a->row_id>0 &&
        a->path[0] && memchr(a->path,0,sizeof a->path) && a->duration_ms>0 &&
        a->position_ms>=0 && a->position_ms<=a->duration_ms &&
        lql_position_fresh(a->pos_seq,a->path_seq);
}
/* Candidate only: a stopped retained row after a near-end sample.
 * Never prove EOF from this. The controller needs its independent oracle
 * AND the exact captured last row. Explicit pause/seek changes the epoch. */
static inline int lqw_end_candidate(const lqw *w,const lql_anchor *a,unsigned now){
    return w && w->valid && a && !a->playing && !a->flags &&
        now-w->at<=LQ_BOUNDARY_AGE_MS && lqw_valid(&w->last) &&
        lql_same(&w->last,a) && a->path_seq==w->last.path_seq &&
        lql_position_fresh(a->pos_seq,w->last.pos_seq) &&
        w->last.duration_ms-w->last.position_ms<=LQ_BOUNDARY_END_MS;
}
/* Emit once per observed new token. Invalid/reset reports can bridge a
 * short metadata gap, but never extend the previous sample's lifetime. */
static inline int lqw_feed(lqw *w,const lql_anchor *a,unsigned now,lql_anchor *previous){
    if(!lqw_valid(a))return 0;
    if(w->valid && lql_same(&w->last,a)){
        if(lql_position_fresh(a->pos_seq,w->last.pos_seq)){
            w->last=*a;w->at=now;
        }
        return 0;
    }
    int hit=w->valid && now-w->at<=LQ_BOUNDARY_AGE_MS && previous && w->last.generation==a->generation &&
        w->last.transport==a->transport && w->last.library==a->library &&
        w->last.media==a->media && w->last.mode==a->mode &&
        w->last.token!=a->token && w->last.row_id!=a->row_id &&
        lql_position_fresh(a->pos_seq,w->last.pos_seq) &&
        w->last.duration_ms-w->last.position_ms<=LQ_BOUNDARY_END_MS &&
        a->position_ms<=LQ_BOUNDARY_START_MS && a->duration_ms-a->position_ms>LQ_BOUNDARY_REMAIN_MS;
    if(hit)*previous=w->last;
    w->last=*a;w->at=now;w->valid=1;
    return hit;
}
#endif
