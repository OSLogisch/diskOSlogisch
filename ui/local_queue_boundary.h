/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_BOUNDARY_H
#define DISKOS_LOCAL_QUEUE_BOUNDARY_H
#include "local_queue_controller.h"
#include <string.h>
#include "local_queue_timing.h"
static inline int lq_boundary_fresh(unsigned a,unsigned b){
    return a && a!=b && (unsigned)(a-b)<0x80000000u;
}
static inline int lq_boundary_early(const lqc_sample *s){
    return s && s->e.local && s->e.confirmed && !s->e.provisional && s->e.playing &&
        s->e.row_id>0 && s->path[0] && memchr(s->path,0,sizeof s->path) &&
        s->e.position_ms>=0 && s->e.position_ms<=LQ_BOUNDARY_START_MS &&
        s->duration_ms>s->e.position_ms && s->duration_ms-s->e.position_ms>LQ_BOUNDARY_REMAIN_MS &&
        lq_boundary_fresh(s->e.pos_seq,s->e.path_seq);
}
/* Ordinary files are identified by the confirmed row/path/flags. IPC does
 * not carry the metadata track number. -1 represents that absence, never
 * a wildcard for CUE or ISO subtracks. The DB still proves the exact row. */
static inline int lq_boundary_track_matches(const lqc_sample *s,const lqb_row *r){
    return s->e.flags==r->flags && (s->e.track==r->track || (s->e.track==-1 && !s->e.flags));
}
/* Only a natural forward transition in the exact captured stock order.
 * Identical paths are allowed at different rows (duplicate/CUE occurrences).
 * No skip, wrap, seek, source/mode change, or unconfirmed sample authorizes it. */
static inline int lq_boundary_forward_intent(const lqc_sample *a,const lqc_sample *b,const lqb_stock *s,int physical_next){
    if(!a || !lq_boundary_early(b) || !s || !s->base || !s->order ||
       !s->current || s->current>=s->n || a->mode<0 || a->mode>1 || a->mode!=b->mode ||
       !a->e.local || !a->e.confirmed || a->e.provisional || !a->e.playing ||
       !a->path[0] || !memchr(a->path,0,sizeof a->path) || a->e.row_id<=0 || a->e.row_id==b->e.row_id ||
       a->e.generation!=b->e.generation || a->e.transport!=b->e.transport ||
       a->e.library!=b->e.library || a->e.media!=b->e.media || a->e.token==b->e.token ||
       a->e.position_ms<0 || a->duration_ms<=0 || a->e.position_ms>a->duration_ms ||
       (!physical_next && a->duration_ms-a->e.position_ms>LQ_BOUNDARY_END_MS) ||
       !lq_boundary_fresh(a->e.pos_seq,a->e.path_seq) || !lq_boundary_fresh(b->e.pos_seq,a->e.pos_seq))return 0;
    size_t i=s->order[s->current-1],j=s->order[s->current];
    if(i>=s->n || j>=s->n || i==j)return 0;
    const lqb_row *p=&s->base[i],*q=&s->base[j];
    return p->path && q->path && p->id==a->e.row_id && q->id==b->e.row_id &&
        lq_boundary_track_matches(a,p) && lq_boundary_track_matches(b,q) &&
        !strcmp(p->path,a->path) && !strcmp(q->path,b->path);
}
/* Natural callers retain the original near-end requirement. */
static inline int lq_boundary_forward(const lqc_sample *a,const lqc_sample *b,const lqb_stock *s){
    return lq_boundary_forward_intent(a,b,s,0);
}
#endif
