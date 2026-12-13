/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_MODE_H
#define DISKOS_LOCAL_QUEUE_MODE_H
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
/* Restoring shuffle on the copied tail would reshuffle it. Restore only
 * at a deliberately new list, or on an explicit user mode selection.
 * Debt is independent of the controller/slot lifetime and survives a
 * partial send; no periodic work. A known new user preference wins.
 * On a UI restart this process-local debt is lost; a persistent recovery
 * contract is required before enabling mode override on hardware. */
typedef struct { int pending,original; } lqm_debt;
static inline void lqm_note(lqm_debt *d,int original,int result){
    if(original==1 && (result==LQM_UNKNOWN || result==LQM_SEQUENTIAL)){
        d->pending=1;d->original=original;
    }
}
static inline int lqm_restore_target(const lqm_debt *d,int preference){
    if(!d->pending)return -1;
    return preference>=0 && preference<=4?preference:d->original;
}
static inline void lqm_mode_accepted(lqm_debt *d){d->pending=0;}
#endif
