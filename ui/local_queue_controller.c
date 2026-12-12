/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_controller.h"
#include <string.h>
static void release(lqc *c){if(c->held){c->held=0;c->ops.release(c->ctx);}}
static int stop(lqc *c,int state,int error){c->status=state;c->error=error;release(c);return state;}
static int observe(lqc *c,lqc_sample *s){
    memset(s,0,sizeof *s);
    if(!c->ops.observe(c->ctx,s) || !memchr(s->path,0,sizeof s->path))return 0;
    s->e.path=s->path;s->e.verified_row=0;return 1;
}
static int usable(const lqc_sample *s){return s->e.local && s->e.confirmed && !s->e.provisional && s->e.row_id>0 && s->path[0];}
static int same(const lqc_sample *a,const lqc_sample *b){
    return usable(a) && usable(b) && a->mode==b->mode && a->e.generation==b->e.generation &&
        a->e.transport==b->e.transport && a->e.token==b->e.token && a->e.library==b->e.library && a->e.media==b->e.media &&
        a->e.row_id==b->e.row_id && a->e.track==b->e.track && a->e.flags==b->e.flags && !strcmp(a->path,b->path);
}
int lqc_init(lqc *c,lq *queue,const char *db,const lqc_ops *ops,void *ctx){
    if(!c || !queue || !db || !*db || !ops || !ops->acquire || !ops->release || !ops->observe || !ops->send)return LQ_INVALID;
    memset(c,0,sizeof *c);c->ops=*ops;c->ctx=ctx;c->queue=queue;c->db=db;return LQ_OK;
}
int lqc_start(lqc *c,int include_current,unsigned now){
    if(!c || c->status!=LQC_READY || !c->queue)return LQC_REFUSED;
    if(!c->ops.acquire(c->ctx))return stop(c,LQC_REFUSED,LQ_STALE);
    c->held=1;lqc_sample before,fresh;
    if(!observe(c,&before) || !usable(&before) || before.mode<0 || before.mode>1)return stop(c,LQC_REFUSED,LQ_STALE);
    c->original_mode=before.mode;
    int rc=lq_snapshot(c->queue,&c->view);
    if(rc!=LQ_OK || !c->view.n)return stop(c,LQC_REFUSED,rc==LQ_OK?LQ_INVALID:rc);
    rc=lqb_capture(c->db,before.mode==1,before.e.row_id,before.path,&c->original);
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    const lqb_row *anchor=&c->original.base[c->original.order[c->original.current]];
    if(anchor->track!=before.e.track || anchor->flags!=before.e.flags)return stop(c,LQC_REFUSED,LQ_STALE);
    rc=lqb_make_plan(&c->view,&c->original,include_current,&c->plan);
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    if(!observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    rc=lqs_stage(c->db,&c->view,&c->original,&c->plan,before.mode==1,0,0,1);
    if(rc==LQS_UNSUPPORTED){
        if(!observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
        c->head_only=1;rc=lqs_stage(c->db,&c->view,&c->original,&c->plan,before.mode==1,1,0,1);
    }
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    lq_view check={0};rc=lq_snapshot(c->queue,&check);
    int match=rc==LQ_OK && check.revision==c->view.revision && check.n && check.items[0].occurrence==c->view.items[0].occurrence;
    lq_view_free(&check);
    if(!match || !observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,rc==LQ_OK?LQ_STALE:rc);
    unsigned epoch=0;
    if(!c->ops.send(c->ctx,&fresh,LQC_PLAY_FRAME,&epoch))return stop(c,LQC_REFUSED,LQ_ERROR);
    rc=lqb_ack_arm(&c->ack,&c->view,&fresh.e,epoch,now);
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    c->poll_at=now-250u;c->status=LQC_PENDING;return c->status;
}
static int persist(lqc *c){
    int rc=lq_confirm_head(c->queue,c->ack.revision,c->ack.target.occurrence);
    return stop(c,rc==LQ_OK?LQC_PLAYING:LQC_SAVE_FAILED,rc);
}
int lqc_poll(lqc *c,unsigned now){
    if(!c)return LQC_REFUSED;
    if(c->status!=LQC_PENDING || now-c->poll_at<250u)return c->status;
    c->poll_at=now;lqc_sample a,b;
    if(!observe(c,&a))return stop(c,LQC_CANCELLED,LQ_ERROR);
    if(a.e.local && a.e.generation==c->ack.generation && a.e.transport==c->ack.transport && a.e.library==c->ack.library && a.e.media==c->ack.media &&
       usable(&a) && a.mode==0 && a.e.token!=c->ack.pre_token && now-c->ack.at<LQB_ACK_MS){
        lqb_stock actual={0};lqb_plan verify=c->plan;if(c->head_only)verify.n=1;
        if(lqb_capture(c->db,0,a.e.row_id,a.path,&actual)==LQ_OK){
            int row=lqb_verify_plan(&verify,&c->view,&c->original,&actual);
            if(!observe(c,&b)){lqb_stock_free(&actual);return stop(c,LQC_CANCELLED,LQ_ERROR);}
            if(same(&a,&b) && row==b.e.row_id)b.e.verified_row=row;
            a=b;a.e.path=a.path;
        }
        lqb_stock_free(&actual);
    }
    int rc=lqb_ack_poll(&c->ack,&a.e,now);
    if(rc==LQB_STARTED)return persist(c);
    if(rc==LQB_TIMEOUT)return stop(c,LQC_TIMEOUT,LQ_STALE);
    if(rc==LQB_ABORT)return stop(c,LQC_CANCELLED,LQ_STALE);
    return c->status;
}
int lqc_retry_save(lqc *c){
    if(!c || c->status!=LQC_SAVE_FAILED || c->ack.result!=LQB_STARTED)return LQC_REFUSED;
    return persist(c);
}
void lqc_cancel(lqc *c){if(c && c->status==LQC_PENDING)stop(c,LQC_CANCELLED,LQ_STALE);}
void lqc_destroy(lqc *c){if(c){release(c);lq_view_free(&c->view);lqb_stock_free(&c->original);lqb_plan_free(&c->plan);memset(c,0,sizeof *c);}}
