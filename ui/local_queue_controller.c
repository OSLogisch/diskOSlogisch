/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_controller.h"
#include "local_queue_boundary.h"
#include "local_queue_perf.h"
#include <string.h>
static void release(lqc *c){if(c->held){c->held=0;c->ops.release(c->ctx);}}
static int stop(lqc *c,int state,int error){c->status=state;c->error=error;release(c);return state;}
static int observe(lqc *c,lqc_sample *s){
    memset(s,0,sizeof *s);
    if(!c->ops.observe(c->ctx,s) || !memchr(s->path,0,sizeof s->path))return 0;
    s->e.path=s->path;s->e.verified_row=0;return 1;
}
static int usable(const lqc_sample *s){return s->e.local && s->e.confirmed && !s->e.provisional && s->e.row_id>0 && s->path[0] && (s->e.track>=0 || (s->e.track==-1 && !s->e.flags));}
static int same(const lqc_sample *a,const lqc_sample *b){
    return usable(a) && usable(b) && a->mode==b->mode && a->e.generation==b->e.generation &&
        a->e.transport==b->e.transport && a->e.token==b->e.token && a->e.library==b->e.library && a->e.media==b->e.media &&
        a->e.row_id==b->e.row_id && a->e.track==b->e.track && a->e.flags==b->e.flags && !strcmp(a->path,b->path);
}
int lqc_init(lqc *c,lq *queue,const char *db,const lqc_ops *ops,void *ctx){
    if(!c || !queue || !db || !*db || !ops || !ops->acquire || !ops->release || !ops->observe || !ops->send)return LQ_INVALID;
    memset(c,0,sizeof *c);c->ops=*ops;c->ctx=ctx;c->queue=queue;c->db=db;c->expected_revision=-1;return LQ_OK;
}
int lqc_init_deferred(lqc *c,const char *queue_path,const char *db,const lqc_ops *ops,void *ctx,int preview,int64_t revision){
    if(!c || !queue_path || !*queue_path || !db || !*db || !ops || !ops->acquire || !ops->release ||
       !ops->observe || !ops->send || (preview!=0 && preview!=1) || revision<0)return LQ_INVALID;
    memset(c,0,sizeof *c);c->ops=*ops;c->ctx=ctx;c->db=db;c->queue_path=queue_path;
    c->preview=preview;c->expected_revision=revision;c->owns_queue=1;return LQ_OK;
}
void lqc_close_owned(lqc *c){
    if(c && c->owns_queue && c->queue){lq_close(c->queue);c->queue=NULL;}
}
/* Shared read-only preparation. No adapter callbacks or UI operations. */
static int prepare_plan(lqc *c,const lqc_sample *before,int include_current,const lqc_sample *previous,int64_t revision){
    int rc=lq_snapshot(c->queue,&c->view);
    if(rc!=LQ_OK || !c->view.n || c->view.revision==INT64_MAX)return rc==LQ_OK?LQ_INVALID:rc;
    if(revision>=0 && c->view.revision!=revision)return LQ_STALE;
    rc=lqb_capture(c->db,before->mode==1,before->e.row_id,before->path,&c->original);
    if(rc!=LQ_OK)return rc;
    const lqb_row *anchor=&c->original.base[c->original.order[c->original.current]];
    if(!lq_boundary_track_matches(before,anchor))return LQ_STALE;
    if(previous && !lq_boundary_forward(previous,before,&c->original))return LQ_STALE;
    return lqb_make_plan(&c->view,&c->original,include_current,&c->plan);
}
int lqc_preview_plan(lq *queue,const char *db,const lqc_sample *previous,
                     const lqc_sample *current,int64_t revision,lqc_preview *out){
    if(!out)return LQ_INVALID;
    memset(out,0,sizeof *out);
    if(!queue || !db || !previous || !current || revision<0 ||
       !lq_boundary_early(current) || current->mode<0 || current->mode>1)return LQ_INVALID;
    lqc c={.queue=queue,.db=db};
    int rc=prepare_plan(&c,current,1,previous,revision);
    if(rc==LQ_OK)*out=(lqc_preview){c.original.n,c.original.n-c.original.current,c.plan.n};
    lqc_destroy(&c);return rc;
}
static int check_queue(lqc *c){
    lq_view check={0};int rc=lq_snapshot(c->queue,&check);
    int match=rc==LQ_OK && lqp_view_equal(&check,&c->view);
    lq_view_free(&check);
    return match?LQ_OK:rc==LQ_OK?LQ_STALE:rc;
}
static int dispatch(lqc *c,const lqc_sample *fresh,unsigned now){
    /* Prevalidate the ACK before sending; adapter must return a newer epoch. */
    if(lqb_ack_arm(&c->ack,&c->view,&fresh->e,fresh->e.transport+1u,now)!=LQ_OK)
        return stop(c,LQC_REFUSED,LQ_INVALID);
    unsigned epoch=0;
    if(!c->ops.send(c->ctx,fresh,LQC_PLAY_FRAME,&epoch))return stop(c,LQC_REFUSED,LQ_ERROR);
    int rc=lqb_ack_arm(&c->ack,&c->view,&fresh->e,epoch,now);
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    c->poll_at=now-250u;c->status=LQC_PENDING;return c->status;
}
int lqc_enable_segments(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview)return LQ_INVALID;
    c->segmented=1;return LQ_OK;
}
/* Shared initial window preparation. Keep ordinary full-follow semantics
 * unchanged unless the adapter explicitly opts into segmented starts.
 * If a full copy fails order/uniqueness, don't put a partial stock tail in
 * the first window: manual ACKs then identify a clean continuation cursor. */
static int stage_follow(lqc *c){
    int rc=lqs_stage(c->db,&c->view,&c->original,&c->plan,c->original_mode==1,0,0,1);
    if(rc==LQ_OK)c->window_count=c->plan.n;
    else if(rc==LQS_UNSUPPORTED && c->follow && c->segmented){
        lqb_plan prefix=c->plan;prefix.n=c->view.n;
        rc=lqs_stage_segment(c->db,&c->view,&c->original,&prefix,&c->original,c->original_mode==1,0,0,1,&c->window_count);
    }
    return rc;
}
static int start(lqc *c,int include_current,unsigned now,int follow,const lqc_sample *previous){
    if(!c || c->status!=LQC_READY || !c->queue || c->preview || (c->segmented && !follow))return LQC_REFUSED;
    c->follow=follow;
    if(!c->ops.acquire(c->ctx))return stop(c,LQC_REFUSED,LQ_STALE);
    c->held=1;lqc_sample before,fresh;
    if(!observe(c,&before) || !usable(&before) || before.mode<0 || before.mode>1)return stop(c,LQC_REFUSED,LQ_STALE);
    c->original_mode=before.mode;
    int rc=prepare_plan(c,&before,include_current,previous,-1);
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    if(!observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    if(previous && !lq_boundary_early(&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    rc=stage_follow(c);
    if(rc==LQS_UNSUPPORTED && !follow){
        if(!observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
        c->head_only=1;rc=lqs_stage(c->db,&c->view,&c->original,&c->plan,before.mode==1,1,0,1);
        if(rc==LQ_OK)c->window_count=1;
    }
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    rc=check_queue(c);
    if(rc!=LQ_OK || !observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,rc==LQ_OK?LQ_STALE:rc);
    if(previous && !lq_boundary_early(&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    return dispatch(c,&fresh,now);
}
int lqc_start(lqc *c,int include_current,unsigned now){return start(c,include_current,now,0,NULL);}
int lqc_start_full(lqc *c,int include_current,unsigned now){return start(c,include_current,now,1,NULL);}
int lqc_start_after(lqc *c,const lqc_sample *previous,unsigned now){
    if(!previous)return LQC_REFUSED;
    return start(c,1,now,1,previous);
}
/* The split path keeps potentially blocking SQLite work on the worker.
 * Worker failure publishes state but NEVER releases an owner-thread lease. */
static int worker_result(lqc *c,int rc,int next){
    c->error=rc;c->status=rc==LQ_OK?next:LQC_PREPARE_FAILED;return c->status;
}
int lqc_begin_after(lqc *c,const lqc_sample *previous){
    if(!c || !previous || c->status!=LQC_READY || (!c->queue && !c->queue_path))return LQC_REFUSED;
    c->follow=1;
    if(!c->ops.acquire(c->ctx))return stop(c,LQC_REFUSED,LQ_STALE);
    c->held=1;
    if(!observe(c,&c->before) || !lq_boundary_early(&c->before) || c->before.mode<0 || c->before.mode>1)
        return stop(c,LQC_REFUSED,LQ_STALE);
    c->previous=*previous;c->previous.e.path=c->previous.path;
    c->original_mode=c->before.mode;c->status=LQC_PREPARING;return c->status;
}
int lqc_prepare_worker(lqc *c){
    if(!c || c->status!=LQC_PREPARING || !c->held)return LQC_REFUSED;
    int rc=LQ_OK;
    if(!c->queue)rc=c->preview?lq_open_readonly(&c->queue,c->queue_path):lq_open(&c->queue,c->queue_path);
    if(rc==LQ_OK)rc=prepare_plan(c,&c->before,1,&c->previous,c->expected_revision);
    if(c->preview)lqc_close_owned(c);
    return worker_result(c,rc,LQC_PREPARED);
}
static int owner_boundary(lqc *c,lqc_sample *fresh){
    return observe(c,fresh) && same(&c->before,fresh) && lq_boundary_early(fresh);
}
int lqc_authorize_stage(lqc *c){
    if(!c)return LQC_REFUSED;
    if(c->status==LQC_PREPARE_FAILED)return stop(c,LQC_REFUSED,c->error);
    if(c->status!=LQC_PREPARED || !c->held)return LQC_REFUSED;
    lqc_sample fresh;
    if(!owner_boundary(c,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    if(c->preview)return stop(c,LQC_PREVIEW_DONE,LQ_OK);
    c->status=LQC_STAGING;return c->status;
}
int lqc_stage_worker(lqc *c){
    if(!c || c->preview || c->status!=LQC_STAGING || !c->held || !c->queue)return LQC_REFUSED;
    int rc=check_queue(c);
    if(rc==LQ_OK)rc=stage_follow(c);
    if(rc==LQ_OK)rc=check_queue(c);
    return worker_result(c,rc,LQC_STAGED);
}
int lqc_dispatch_prepared(lqc *c,unsigned now){
    if(!c)return LQC_REFUSED;
    if(c->status==LQC_PREPARE_FAILED)return stop(c,LQC_REFUSED,c->error);
    if(c->preview || c->status!=LQC_STAGED || !c->held)return LQC_REFUSED;
    lqc_sample fresh;
    if(!owner_boundary(c,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    return dispatch(c,&fresh,now);
}
static int finish_persist(lqc *c,int rc){
    if(rc!=LQ_OK)return stop(c,LQC_SAVE_FAILED,rc);
    if(!c->follow || !c->held)return stop(c,LQC_PLAYING,LQ_OK);
    c->last_token=c->ack.token;c->last_seq=c->ack.last_seq;
    c->index++;
    if(c->segmented && c->window_count<c->plan.n && c->index==c->window_count){
        /* The last track of this window has STARTED, not finished. Preserve
         * the original context and remaining occurrences; no automatic
         * stage/send or release until the owner decides how to continue. */
        c->status=LQC_WINDOW_WAIT;c->error=LQ_OK;return c->status;
    }
    if(c->index>=c->view.n)return stop(c,LQC_DRAINED,LQ_OK);
    /* The next durable revision is exactly one greater (lq_confirm_head).
     * Keep the original view and plan immutable for occurrence verification. */
    c->status=LQC_PLAYING;c->error=LQ_OK;
    return c->status;
}
static int epochs(const lqc *c,const lqc_sample *s){
    return s->e.local && s->e.generation==c->ack.generation &&
        s->e.transport==c->ack.transport && s->e.library==c->ack.library && s->e.media==c->ack.media;
}
static int newer(unsigned a,unsigned b){return a!=b && (unsigned)(a-b)<0x80000000u;}
static int arm_next(lqc *c,unsigned now){
    if(c->index>=c->view.n || c->ack.revision==INT64_MAX)return 0;
    lqb_ack a={0};
    a.target=c->view.items[c->index];a.revision=c->ack.revision+1;
    a.generation=c->ack.generation;a.transport=c->ack.transport;
    a.library=c->ack.library;a.media=c->ack.media;
    a.pre_token=c->last_token;a.pre_seq=c->last_seq;a.at=now;a.result=LQB_WAIT;
    c->ack=a;c->status=LQC_PENDING;return 1;
}
static int apply_ack(lqc *c,const lqc_sample *s,unsigned now){
    if(c->follow && c->index>0 && s->mode!=0)return stop(c,LQC_CANCELLED,LQ_STALE);
    int rc=lqb_ack_poll(&c->ack,&s->e,now);
    if(rc==LQB_STARTED){c->status=LQC_SAVING;return c->status;}
    if(rc==LQB_TIMEOUT)return stop(c,LQC_TIMEOUT,LQ_STALE);
    if(rc==LQB_ABORT)return stop(c,LQC_CANCELLED,LQ_STALE);
    return c->status;
}
int lqc_poll_begin(lqc *c,unsigned now){
    if(!c)return LQC_REFUSED;
    int following=c->follow && c->held && c->status==LQC_PLAYING;
    if((c->status!=LQC_PENDING && !following) || now-c->poll_at<250u)return c->status;
    c->poll_at=now;lqc_sample a;
    if(!observe(c,&a))return stop(c,LQC_CANCELLED,LQ_ERROR);
    if(!epochs(c,&a))return stop(c,LQC_CANCELLED,LQ_STALE);
    if(following){
        if(a.mode!=0)return stop(c,LQC_CANCELLED,LQ_STALE);
        if(!usable(&a))return c->status;
        if(a.e.token==c->last_token){
            if(newer(a.e.pos_seq,c->last_seq) && newer(a.e.pos_seq,a.e.path_seq))c->last_seq=a.e.pos_seq;
            return c->status; /* no timeout while the current track plays */
        }
        if(!arm_next(c,now))return stop(c,LQC_CANCELLED,LQ_STALE);
    }
    if(c->follow && c->index>0 && a.mode!=0)return stop(c,LQC_CANCELLED,LQ_STALE);
    if(a.mode==0 && lqp_ack_duplicate(&c->ack,&a.e,now))return c->status;
    if(usable(&a) && a.mode==0 && a.e.token!=c->ack.pre_token && a.e.playing &&
       a.e.position_ms>=0 && lq_boundary_fresh(a.e.pos_seq,a.e.path_seq) && now-c->ack.at<LQB_ACK_MS){
        c->before=a;c->before.e.path=c->before.path;
        c->verified_row=0;c->verified_wrong=0;
        c->status=LQC_VERIFYING;return c->status;
    }
    return apply_ack(c,&a,now);
}
int lqc_poll_worker(lqc *c){
    if(!c || c->status!=LQC_VERIFYING || !c->held)return LQC_REFUSED;
    const lqc_sample *a=&c->before;
    lqb_stock actual={0};
    if(lqb_capture(c->db,0,a->e.row_id,a->path,&actual)==LQ_OK){
        c->verified_row=lqb_verify_segment(&c->plan,&c->view,&c->original,&actual,0,c->window_count,c->index);
        c->verified_wrong=c->follow && actual.current!=c->index &&
            lqb_verify_segment(&c->plan,&c->view,&c->original,&actual,0,c->window_count,actual.current)==a->e.row_id;
    }
    lqb_stock_free(&actual);
    c->status=LQC_VERIFIED;return c->status;
}
int lqc_poll_finish(lqc *c,unsigned now){
    if(!c || c->status!=LQC_VERIFIED || !c->held)return LQC_REFUSED;
    lqc_sample fresh;
    if(!observe(c,&fresh))return stop(c,LQC_CANCELLED,LQ_ERROR);
    if(!epochs(c,&fresh))return stop(c,LQC_CANCELLED,LQ_STALE);
    if(same(&c->before,&fresh) && fresh.mode==0){
        if(c->verified_wrong)return stop(c,LQC_CANCELLED,LQ_STALE);
        if(c->verified_row==fresh.e.row_id){
            fresh.e.verified_row=c->verified_row;
            /* Full plan and exact row/path were verified on the worker.
             * Only ordinary-file metadata may be filled from that proof. */
            if(fresh.e.track==-1 && !fresh.e.flags && !c->ack.target.song.flags)
                fresh.e.track=c->ack.target.song.track;
        }
    }
    c->status=LQC_PENDING;
    return apply_ack(c,&fresh,now);
}
int lqc_save_worker(lqc *c){
    if(!c || c->status!=LQC_SAVING || !c->held || c->ack.result!=LQB_STARTED)return LQC_REFUSED;
    c->error=lq_confirm_item(c->queue,c->ack.revision,&c->ack.target);
    c->status=LQC_SAVED;return c->status;
}
int lqc_save_finish(lqc *c){
    if(!c || c->status!=LQC_SAVED || !c->held)return LQC_REFUSED;
    return finish_persist(c,c->error);
}
int lqc_poll(lqc *c,unsigned now){
    if(!c)return LQC_REFUSED;
    /* Never steal an in-flight asynchronous job. */
    if(c->status!=LQC_PENDING && c->status!=LQC_PLAYING)return c->status;
    int state=lqc_poll_begin(c,now);
    if(state==LQC_VERIFYING){lqc_poll_worker(c);state=lqc_poll_finish(c,now);}
    if(state==LQC_SAVING){lqc_save_worker(c);state=lqc_save_finish(c);}
    return state;
}
int lqc_retry_save(lqc *c){
    if(!c || c->status!=LQC_SAVE_FAILED || c->ack.result!=LQB_STARTED)return LQC_REFUSED;
    /* A lost lease cannot be reacquired by persistence retry. No dispatch or
     * automatic follow is resumed, even if the durable delete succeeds. */
    c->follow=0;return finish_persist(c,lq_confirm_item(c->queue,c->ack.revision,&c->ack.target));
}
void lqc_cancel(lqc *c){
    if(!c || !c->held)return;
    if(c->status==LQC_SAVED)lqc_save_finish(c);
    if(c->held)stop(c,LQC_CANCELLED,LQ_STALE);
}
void lqc_destroy(lqc *c){if(c){release(c);lqc_close_owned(c);lq_view_free(&c->view);lqb_stock_free(&c->original);lqb_plan_free(&c->plan);memset(c,0,sizeof *c);}}
