/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_RUNNER_H
#define DISKOS_LOCAL_QUEUE_RUNNER_H
#include "local_queue_controller.h"
/* Main-owner coordinator for the controller. The scheduler owns worker
 * publication (join or release/acquire) and must never invoke completion
 * synchronously from submit. A refused submit means NO worker was started.
 * While pending, neither owner nor UI may access the controller/queue.
 * Caller retains storage until pending==NONE, including on shutdown. */
enum { LQR_NONE,LQR_PREPARE,LQR_STAGE,LQR_VERIFY,LQR_SAVE,LQR_CONTINUE };
typedef struct {
    lqc *controller;
    int (*submit)(void *,int,uint64_t,lqc *);
    void *ctx;
    uint64_t serial;
    int pending,cancelled;
} lqr;
static inline void lqr_init(lqr *r,lqc *c,int (*submit)(void *,int,uint64_t,lqc *),void *ctx){
    *r=(lqr){.controller=c,.submit=submit,.ctx=ctx};
}
/* Reuse a coordinator only after the old session has released its lease
 * and no worker remains. Preserve the serial across sessions so a late
 * completion cannot be mistaken for a job of the new controller. The old
 * controller must still be valid until rebind returns. */
static inline int lqr_rebind(lqr *r,lqc *c){
    if(!r || !c || r->pending || (r->controller && r->controller->held))return 0;
    r->controller=c;r->cancelled=0;return 1;
}
static inline int lqr_work(lqc *c,int job){
    switch(job){
    case LQR_PREPARE:return lqc_prepare_worker(c);
    case LQR_STAGE:return lqc_stage_worker(c);
    case LQR_VERIFY:return lqc_poll_worker(c);
    case LQR_SAVE:return lqc_save_worker(c);
    case LQR_CONTINUE:return lqc_continue_worker(c);
    default:return LQC_REFUSED;
    }
}
static inline int lqr_schedule(lqr *r,int job){
    if(r->pending || !r->controller)return 0;
    if(!r->submit || r->serial==UINT64_MAX){
        lqc_cancel(r->controller);return 0;
    }
    r->pending=job;
    if(r->submit(r->ctx,job,++r->serial,r->controller))return 1;
    r->pending=LQR_NONE;lqc_cancel(r->controller);return 0;
}
/* Return value indicates admission/scheduling, not playback success. */
static inline int lqr_begin(lqr *r,const lqc_sample *previous){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_begin_after(r->controller,previous)==LQC_PREPARING && lqr_schedule(r,LQR_PREPARE);
}
static inline int lqr_begin_key(lqr *r,const lqc_sample *previous){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_begin_after_key(r->controller,previous)==LQC_PREPARING && lqr_schedule(r,LQR_PREPARE);
}
static inline int lqr_next(lqr *r,const lqc_sample *requested){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_begin_next(r->controller,requested)==LQC_PREPARING && lqr_schedule(r,LQR_PREPARE);
}
static inline int lqr_end(lqr *r,const lqc_sample *requested){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_begin_end(r->controller,requested)==LQC_PREPARING && lqr_schedule(r,LQR_PREPARE);
}
static inline int lqr_editable(const lqr *r){
    return r && r->controller && !r->pending && !r->cancelled && lqc_window_editable(r->controller);
}
static inline int lqr_window_previous(lqr *r,const lqc_sample *requested){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_continue_previous_begin(r->controller,requested)==LQC_CONTINUING && lqr_schedule(r,LQR_CONTINUE);
}
static inline int lqr_window_next(lqr *r,const lqc_sample *requested){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_continue_next_begin(r->controller,requested)==LQC_CONTINUING && lqr_schedule(r,LQR_CONTINUE);
}
static inline int lqr_key_stop(lqr *r,int direction,long prior_position){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_continue_key_stop_begin(r->controller,direction,prior_position)==LQC_CONTINUING && lqr_schedule(r,LQR_CONTINUE);
}
static inline int lqr_continue(lqr *r){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_continue_begin(r->controller)==LQC_CONTINUING && lqr_schedule(r,LQR_CONTINUE);
}
static inline int lqr_copy_replan(lqr *r){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    return lqc_copy_replan_begin(r->controller,1)==LQC_CONTINUING && lqr_schedule(r,LQR_CONTINUE);
}
static inline void lqr_cancel(lqr *r){
    if(!r || !r->controller)return;
    r->cancelled=1;
    if(!r->pending)lqc_cancel(r->controller);
}
static inline int lqr_poll(lqr *r,unsigned now){
    if(!r || !r->controller || r->pending || r->cancelled)return 0;
    int s=lqc_poll_begin(r->controller,now);
    if(s==LQC_CONTINUING)return lqr_schedule(r,LQR_CONTINUE);
    if(s==LQC_VERIFYING)return lqr_schedule(r,LQR_VERIFY);
    if(s==LQC_SAVING)return lqr_schedule(r,LQR_SAVE);
    return 0;
}
/* Call only after the scheduled worker has returned / published completion.
 * Late or duplicate completion notices never consume a newer pending job. */
static inline int lqr_complete(lqr *r,int job,uint64_t serial,unsigned now){
    if(!r || !r->controller || !r->pending || r->pending!=job || r->serial!=serial)return 0;
    r->pending=LQR_NONE;
    lqc *c=r->controller;
    if(r->cancelled){lqc_cancel(c);return 1;}
    if((job==LQR_PREPARE && c->status!=LQC_PREPARED && c->status!=LQC_PREPARE_FAILED) ||
       (job==LQR_STAGE && c->status!=LQC_STAGED && c->status!=LQC_PREPARE_FAILED) ||
       (job==LQR_VERIFY && c->status!=LQC_VERIFIED) ||
       (job==LQR_SAVE && c->status!=LQC_SAVED) ||
       (job==LQR_CONTINUE && c->status!=LQC_CONTINUED && c->status!=LQC_PREPARE_FAILED)){lqc_cancel(c);return 1;}
    switch(job){
    case LQR_PREPARE:
        if(lqc_authorize_stage(c)==LQC_STAGING)lqr_schedule(r,LQR_STAGE);
        break;
    case LQR_STAGE:lqc_dispatch_prepared(c,now);break;
    case LQR_CONTINUE:lqc_continue_dispatch(c,now);break;
    case LQR_VERIFY:
        if(lqc_poll_finish(c,now)==LQC_SAVING)lqr_schedule(r,LQR_SAVE);
        break;
    case LQR_SAVE:lqc_save_finish(c);break;
    default:return 0;
    }
    return 1;
}
#endif
