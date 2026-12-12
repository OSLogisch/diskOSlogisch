/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_PERF_H
#define DISKOS_LOCAL_QUEUE_PERF_H
#include "local_queue_bridge.h"
#include <string.h>
/* The UI already wakes for IPC and its legacy brightness deadline. Never
 * request another periodic wake just to read the same player report. */
typedef struct { unsigned generation,seq,transport; int playing,valid; } lqp_report;
static inline int lqp_report_changed(lqp_report *r,unsigned generation,unsigned seq,unsigned transport,int playing){
    if(r->valid && r->generation==generation && r->seq==seq && r->transport==transport && r->playing==playing)return 0;
    *r=(lqp_report){generation,seq,transport,playing,1};return 1;
}
/* Fallback stock mode is a short-lived hint for passive diagnostics ONLY.
 * A failed read is cached briefly too. Explicit checks and sends re-read. */
typedef struct { unsigned generation,transport,at; int mode,valid; } lqp_mode;
static inline int lqp_mode_due(const lqp_mode *m,unsigned generation,unsigned transport,unsigned now){
    return !m->valid || m->generation!=generation || m->transport!=transport ||
        now-m->at>=(m->mode<0?1000u:5000u);
}
static inline void lqp_mode_store(lqp_mode *m,unsigned generation,unsigned transport,unsigned now,int mode){
    *m=(lqp_mode){generation,transport,now,mode,1};
}
/* An exact replay of the position that was already verified cannot advance
 * an ACK. Do not scan the whole stock list again; a NEW position still needs
 * the original full-list proof. Caller checks source/mode and epochs first. */
static inline int lqp_ack_duplicate(const lqb_ack *a,const lqb_observation *o,unsigned now){
    return a->result==LQB_WAIT && a->sampled && now-a->at<LQB_ACK_MS &&
        o->local && o->confirmed && !o->provisional && o->playing &&
        a->generation==o->generation && a->transport==o->transport &&
        a->library==o->library && a->media==o->media && a->token==o->token && a->row==o->row_id &&
        o->pos_seq==a->last_seq && o->position_ms==a->position && o->pos_seq &&
        o->pos_seq!=o->path_seq && (unsigned)(o->pos_seq-o->path_seq)<0x80000000u &&
        o->path && !strcmp(o->path,a->target.song.path) && o->track==a->target.song.track && o->flags==a->target.song.flags;
}
#endif
