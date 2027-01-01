/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_WATCH_H
#define DISKOS_LOCAL_QUEUE_WATCH_H
#include "local_queue_live.h"
#include "local_queue_timing.h"
/* Main-owner observation history only. No database or transport work. */
typedef struct {
    lql_anchor last; unsigned at; int valid;
    /* A queue edit can own the worker when the boundary report arrives.
     * Retain the actual observed pair briefly, never invent a transition. */
    lql_anchor pending_previous,pending_current;
    unsigned pending_at;
    int pending;
} lqw;
static inline void lqw_reset(lqw *w){w->valid=0;w->pending=0;}
static inline void lqw_fence(lqw *w,unsigned generation,unsigned transport){
    if(w->valid && (w->last.generation!=generation || w->last.transport!=transport))lqw_reset(w);
    if(w->pending && (w->pending_current.generation!=generation ||
                      w->pending_current.transport!=transport))w->pending=0;
}
static inline int lqw_key_anchor_valid(const lql_anchor *a){
    return a && lql_track_known(a) && (a->playing || a->paused) && a->mode>=0 && a->mode<=1 && a->row_id>0 &&
        a->path[0] && memchr(a->path,0,sizeof a->path) && a->duration_ms>0 &&
        a->position_ms>=0 && a->position_ms<=a->duration_ms &&
        lql_position_fresh(a->pos_seq,a->path_seq);
}
static inline int lqw_valid(const lql_anchor *a){
    return a && a->playing && lqw_key_anchor_valid(a);
}
/* The caller captured a confirmed playing or paused anchor at a classified Next
 * key. Require the same epoch and a new early identity. The controller
 * must still independently verify exact adjacency in stock order. */
static inline int lqw_key_next_candidate(const lql_anchor *a,const lql_anchor *b){
    return lqw_key_anchor_valid(a) && lqw_valid(b) &&
        a->generation==b->generation && a->transport==b->transport &&
        a->library==b->library && a->media==b->media && a->mode==b->mode &&
        a->token!=b->token && a->row_id!=b->row_id &&
        lql_position_fresh(b->pos_seq,a->pos_seq) &&
        lq_dispatch_position(0,b->playing,b->position_ms,b->duration_ms);
}
/* Candidate only: a stopped retained row after a near-end sample.
 * Never prove EOF from this. The controller needs its independent oracle
 * AND the exact captured last row. Explicit pause/seek changes the epoch. */
static inline int lqw_end_candidate(const lqw *w,const lql_anchor *a,unsigned now){
    return w && w->valid && a && !a->playing && !a->paused && lql_track_known(a) &&
        now-w->at<=LQ_BOUNDARY_AGE_MS && lqw_valid(&w->last) &&
        lql_same(&w->last,a) && a->path_seq==w->last.path_seq &&
        (lql_position_fresh(a->pos_seq,w->last.pos_seq) ||
         (a->pos_seq==w->last.pos_seq && a->position_ms==w->last.position_ms)) &&
        a->position_ms>=w->last.position_ms && a->position_ms<=a->duration_ms &&
        a->duration_ms==w->last.duration_ms &&
        w->last.duration_ms-w->last.position_ms<=LQ_BOUNDARY_END_MS;
}
/* Emit once per observed new token. Invalid/reset reports can bridge a
 * short metadata gap, but never extend the previous sample's lifetime. */
static inline int lqw_feed(lqw *w,const lql_anchor *a,unsigned now,lql_anchor *previous){
    if(!lqw_valid(a))return 0;
    if(w->valid && lql_same(&w->last,a)){
        if(a->path_seq!=w->last.path_seq){
            /* Same token with a replaced path report is a new baseline,
             * not evidence that the old retained row ended. */
            w->last=*a;w->at=now;w->pending=0;return 0;
        }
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
/* Only used by the live adapter when an edit worker blocks admission.
 * Return 1 for forward boundary, 2 for end candidate; consume once.
 * The controller still verifies the original DB order and stock oracle. */
static inline void lqw_defer(lqw *w,const lql_anchor *previous,
                             const lql_anchor *current,unsigned now,int end){
    w->pending_previous=*previous;w->pending_current=*current;
    w->pending_at=now;w->pending=end?2:1;
}
static inline int lqw_take(lqw *w,const lql_anchor *current,unsigned now,lql_anchor *previous){
    int kind=w->pending;w->pending=0;
    if(!kind || !current || !previous || now-w->pending_at>LQ_BOUNDARY_AGE_MS ||
       !lql_same(&w->pending_current,current) ||
       current->path_seq!=w->pending_current.path_seq ||
       (current->pos_seq!=w->pending_current.pos_seq &&
        !lql_position_fresh(current->pos_seq,w->pending_current.pos_seq)))return 0;
    if(kind==2){
        if(!lqw_end_candidate(w,current,now))return 0;
    }else if(!lqw_valid(current) ||
             !lq_dispatch_position(0,current->playing,current->position_ms,current->duration_ms))return 0;
    *previous=w->pending_previous;return kind;
}
#endif
