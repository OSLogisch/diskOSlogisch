/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_MODE_H
#define DISKOS_LOCAL_QUEUE_MODE_H
#include "local_queue_timing.h"
static inline int lqm_near_end(long position,long duration){
    return position>0 && duration>=position && duration-position<=LQ_BOUNDARY_END_MS;
}
/* Mode frame for a type-5 start. 0 leaves the wire mode alone,
 * 1 forces sequential and 4 isolates one occurrence (stock Single). */
static inline int lqm_start_command(int wire,int single){
    return single ? (wire==4?0:4) : (wire==0?0:1);
}
/* Called under the same IPC TX lock for both sends. Wire acceptance is not
 * a player ACK. No retries/fallback here: a partial send is reported even
 * when the play frame fails. Keep the saved user preference untouched. */
enum { LQM_UNTOUCHED=-2,LQM_UNKNOWN=-1,LQM_SEQUENTIAL=0 };
static inline int lqm_send_start(int original_mode,int (*send)(void *,const char *),
                                 void *ctx,int *mode_result){
    if(!mode_result)return -1;
    *mode_result=LQM_UNTOUCHED;
    if(!send || (original_mode!=0 && original_mode!=1))return -1;
    if(original_mode==1){
        *mode_result=LQM_UNKNOWN;
        if(send(ctx,"0102000C0000")!=0)return -1;
        *mode_result=LQM_SEQUENTIAL;
    }
    return send(ctx,"0100001000000005");
}
/* Restore a pending preference immediately before a deliberately new
 * list, under the same sender lock. Mode and play are separate stock
 * frames, so a partial success must be visible and retain recovery debt. */
static inline int lqm_send_replacement(int mode,const char *play,
                                       int (*send)(void *,const char *),void *ctx,int *mode_result){
    static const char *const modes[]={"0102000C0000","0102000C0001",
        "0102000C0002","0102000C0003","0102000C0004"};
    if(!mode_result)return -1;
    *mode_result=LQM_UNTOUCHED;
    if(mode<0 || mode>4 || !play || !send)return -1;
    *mode_result=LQM_UNKNOWN;
    if(send(ctx,modes[mode])!=0)return -1;
    *mode_result=mode;
    return send(ctx,play);
}
/* Restoring shuffle on the copied tail would reshuffle it. Restore only
 * at a deliberately new list, or on an explicit user mode selection.
 * Debt is independent of the controller/slot lifetime and survives a
 * partial send; no periodic work. A known new user preference wins.
 * The owner persists a conservative recovery marker BEFORE sending a
 * temporary override. A marker is not proof of what stock applied. */
typedef struct { int pending,original; } lqm_debt;
static inline void lqm_note(lqm_debt *d,int original,int result){
    if(!d->pending && original==1 && (result==LQM_UNKNOWN || result==LQM_SEQUENTIAL)){
        d->pending=1;d->original=original;
    }
}
static inline int lqm_restore_target(const lqm_debt *d,int preference){
    if(!d->pending)return -1;
    return preference>=0 && preference<=4?preference:d->original;
}
static inline void lqm_mode_accepted(lqm_debt *d){d->pending=0;}
/* A conservative write-ahead marker: an interrupted send or UI restart
 * never loses the original preference. A failed write prohibits override.
 * A failed clear retains debt, even if the accepted restore was successful.
 * The callback must return 0 only for a durable write. */
static inline void lqm_recover(lqm_debt *d,int marker){
    /* 1 is the existing shuffle-override journal. 2..6 encode a
     * deliberately deferred user mode, including Sequential. */
    *d=(lqm_debt){.pending=marker>=1 && marker<=6,
                  .original=marker>=2 && marker<=6?marker-2:1};
}
/* A requested mode during a live sequential copy applies after its
 * logical suffix, not by reshuffling the already copied rows. Persist
 * preference and recovery marker in one transaction. -2 means rename
 * succeeded but durability is uncertain: keep in-memory debt. */
static inline int lqm_defer_preference(lqm_debt *d,int mode,
                                      int (*persist_pair)(void *,int,int),void *ctx){
    if(!d || mode<0 || mode>4 || !persist_pair)return -1;
    int rc=persist_pair(ctx,mode,mode+2);
    if(rc==0 || rc==-2){d->pending=1;d->original=mode;}
    return rc;
}
static inline int lqm_before_single(lqm_debt *d,int original,int (*persist)(void *,int),void *ctx){
    if(!d || !persist || (original!=0 && original!=1))return 0;
    if(d->pending)return 1;
    int rc=persist(ctx,original+2);
    if(rc==0 || rc==-2){d->pending=1;d->original=original;}
    return rc==0;
}
static inline int lqm_before_override(lqm_debt *d,int original,int (*persist)(void *,int),void *ctx){
    if(original==0)return 1;
    if(original!=1 || !persist)return 0;
    int marker=d->pending && d->original!=1?d->original+2:1;
    int rc=persist(ctx,marker);
    if((rc==0 || rc==-2) && !d->pending){d->pending=1;d->original=original;}
    return rc==0;
}
static inline int lqm_restore_accepted(lqm_debt *d,int (*persist)(void *,int),void *ctx){
    if(!d->pending)return 1;
    if(!persist || persist(ctx,0)!=0)return 0;
    lqm_mode_accepted(d);return 1;
}
#endif
