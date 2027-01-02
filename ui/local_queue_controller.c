/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "local_queue_controller.h"
#include "local_queue_boundary.h"
#include "local_queue_perf.h"
#include <string.h>
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
static void release(lqc *c){
    if(c->held){
        c->held=0;
        if(c->retire)c->retire(c->ctx,c->status,c->wire_state,c->wire_generation,
                              c->wire_before,c->wire_after,c->wire_token);
        c->ops.release(c->ctx);
    }
}
static int stop(lqc *c,int state,int error){c->status=state;c->error=error;release(c);return state;}
static int fail(lqc *c,int state,int error,const char *reason){
    c->failure=reason;
    return stop(c,state,error);
}
static int observe(lqc *c,lqc_sample *s){
    memset(s,0,sizeof *s);
    if(!c->ops.observe(c->ctx,s) || !memchr(s->path,0,sizeof s->path))return 0;
    s->e.path=s->path;s->e.verified_row=0;return 1;
}
static int usable(const lqc_sample *s){return s->e.local && s->e.confirmed && !s->e.provisional && s->e.row_id>0 && s->path[0] && (s->e.flags?s->e.track>0:s->e.track>=-1);}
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
int lqc_set_transport(lqc *c,int (*send)(void *,const lqc_sample *,int,unsigned *),
                      void (*retire)(void *,int,int,unsigned,unsigned,unsigned,uint64_t)){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !send || !retire)return LQ_INVALID;
    c->send_intent=send;c->retire=retire;return LQ_OK;
}
void lqc_close_owned(lqc *c){
    if(c && c->owns_queue && c->queue){lq_close(c->queue);c->queue=NULL;}
}
/* History records occurrences, not unique paths. A repeat of the same
 * song is a distinct step. The original anchor is retained as a lazy
 * boundary: Previous can prepend older captured stock rows on demand,
 * without allocating a larger ring or changing the forward queue plan. */
const lq_item *lqc_history_at(const lqc *c,size_t at){
    if(!c || !c->history || !c->history_capacity || at>=c->history_count)return NULL;
    return &c->history[(c->history_head+at)%c->history_capacity];
}
static int history_grow(lqc *c){
    if(c->history_count<c->history_capacity)return 1;
    if(c->history_capacity>=LQC_HISTORY_LIMIT)return 0;
    size_t cap=c->history_capacity*2;
    if(cap>LQC_HISTORY_LIMIT)cap=LQC_HISTORY_LIMIT;
    lq_item *next=calloc(cap,sizeof *next);
    if(!next)return 0;
    for(size_t i=0;i<c->history_count;i++)next[i]=*lqc_history_at(c,i);
    free(c->history);c->history=next;c->history_capacity=cap;c->history_head=0;
    return 1;
}
static void history_append(lqc *c,const lq_item *item){
    if(!c->history)return;
    if(!history_grow(c)){
        /* Eviction invalidates the lazy original-stock anchor. */
        c->history_origin_valid=0;
        c->history_head=(c->history_head+1)%c->history_capacity;
        c->history_count--;
    }
    c->history[(c->history_head+c->history_count++)%c->history_capacity]=*item;
    c->history_cursor=c->history_count-1;
}
static int history_item_from_stock(const lqb_row *row,lq_item *item){
    if(!row || !item || row->id<=0 || !row->path)return 0;
    size_t n=strlen(row->path);
    if(!n || n>=LQ_PATH)return 0;
    *item=(lq_item){.occurrence=row->id};
    memcpy(item->song.path,row->path,n+1);
    item->song.track=row->track;item->song.flags=row->flags;
    return 1;
}
static void history_seed(lqc *c,int include_current){
    if(!c->history || c->history_count || !c->original.order ||
       !c->original.base || c->original.current>=c->original.n)return;
    size_t pos=c->original.current;
    if(include_current){if(!pos)return;pos--;}
    if(pos>=c->original.n)return;
    lq_item item;
    if(!history_item_from_stock(&c->original.base[c->original.order[pos]],&item))return;
    history_append(c,&item);
    c->history_origin=pos;c->history_origin_valid=1;
}
static int history_prepend_original(lqc *c){
    if(!c || !c->history || !c->history_count || c->history_cursor ||
       !c->history_origin_valid || !c->history_origin ||
       c->history_count>=LQC_HISTORY_LIMIT || !c->original.order ||
       !c->original.base || c->history_origin>c->original.n)return 0;
    lq_item item;
    if(!history_item_from_stock(&c->original.base[c->original.order[c->history_origin-1]],&item)){
        c->history_origin_valid=0;return 0;
    }
    if(!history_grow(c))return 0;
    c->history_head=(c->history_head+c->history_capacity-1)%c->history_capacity;
    c->history[c->history_head]=item;c->history_count++;c->history_cursor=1;c->history_origin--;
    return 1;
}
int lqc_history_can_previous(const lqc *c){
    return c && c->history && c->history_count &&
        (c->history_cursor>0 || (c->history_origin_valid && c->history_origin>0 &&
                                 c->history_count<LQC_HISTORY_LIMIT));
}
/* Shared read-only preparation. No adapter callbacks or UI operations. */
static int prepare_plan(lqc *c,const lqc_sample *before,int include_current,const lqc_sample *previous,int64_t revision){
    int rc=lq_snapshot(c->queue,&c->view);
    if(rc!=LQ_OK || !c->view.n || c->view.revision==INT64_MAX)return rc==LQ_OK?LQ_INVALID:rc;
    if(revision>=0 && c->view.revision!=revision)return LQ_STALE;
    rc=lqb_capture_wait(c->db,before->mode==1,before->e.row_id,before->path,&c->original,
                        !c->preview && c->stage_fence?LQB_LIVE_WAIT_MS:0);
    if(rc!=LQ_OK)return rc;
    if(c->require_source_id && !c->original.sources)return LQ_STALE;
    const lqb_row *anchor=&c->original.base[c->original.order[c->original.current]];
    if(!lq_boundary_track_matches(before,anchor))return LQ_STALE;
    if(previous && !lq_boundary_forward_intent(previous,before,&c->original,c->initial_key_next))return LQ_STALE;
    if(c->initial_end && !c->isolated_end && c->original.current+1!=c->original.n)return LQ_STALE;
    rc=lqb_make_plan(&c->view,&c->original,include_current,&c->plan);
    if(rc==LQ_OK)history_seed(c,include_current);
    return rc;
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
static int expected_view(const lqc *c,lq_view *out){
    size_t consumed=c->index<c->view.n?c->index:c->view.n;
    if(c->view.revision>INT64_MAX-(int64_t)consumed)return LQ_INVALID;
    *out=(lq_view){.revision=c->view.revision+(int64_t)consumed,
                   .n=c->view.n-consumed,.items=c->view.items?c->view.items+consumed:NULL};
    return LQ_OK;
}
static int check_queue(lqc *c){
    lq_view expected;
    if(expected_view(c,&expected)!=LQ_OK)return LQ_INVALID;
    return lq_matches(c->queue,&expected);
}
/* Build an ACK target for a logical row, including original-tail rows.
 * Tail acknowledgements never delete a durable manual occurrence. */
static int target_at(const lqc *c,lq_item *target,int64_t *revision){
    if(c->replay_active){
        if(!c->history || c->replay_target>=c->history_count)return 0;
        *target=*lqc_history_at(c,c->replay_target);*revision=c->view.revision;
        return target->occurrence>0;
    }
    if(c->index>=c->plan.n)return 0;
    size_t consumed=c->index<c->view.n?c->index:c->view.n;
    if(c->view.revision>INT64_MAX-(int64_t)consumed)return 0;
    *revision=c->view.revision+(int64_t)consumed;
    const lqb_ref *r=&c->plan.rows[c->index];
    if(r->manual){
        if(r->index!=c->index || r->index>=c->view.n || *revision==INT64_MAX)return 0;
        *target=c->view.items[r->index];return target->occurrence==r->occurrence;
    }
    if(c->index<c->view.n || r->index>=c->original.n)return 0;
    const lqb_row *row=&c->original.base[r->index];
    if(row->id!=r->occurrence || !row->path || strlen(row->path)>=LQ_PATH)return 0;
    memset(target,0,sizeof *target);target->occurrence=row->id;
    strcpy(target->song.path,row->path);target->song.track=row->track;target->song.flags=row->flags;
    return 1;
}
static int dispatch(lqc *c,const lqc_sample *fresh,unsigned now,int intent){
    lq_item target;int64_t revision;
    if(!target_at(c,&target,&revision))return stop(c,LQC_REFUSED,LQ_INVALID);
    lq_view one={.items=&target,.n=1,.revision=revision};
    /* Prevalidate the ACK before sending; adapter must return a newer epoch. */
    if(lqb_ack_arm(&c->ack,&one,&fresh->e,fresh->e.transport+1u,now)!=LQ_OK)
        return stop(c,LQC_REFUSED,LQ_INVALID);
    unsigned epoch=0;
    /* A failed/ambiguous send is NOT proof that nothing reached stock. */
    c->wire_state=LQC_WIRE_ATTEMPTED;c->wire_intent=intent;
    c->wire_generation=fresh->e.generation;c->wire_before=fresh->e.transport;
    c->wire_after=0;c->wire_token=fresh->e.token;
    int accepted=c->send_intent?c->send_intent(c->ctx,fresh,intent,&epoch):
                                c->ops.send(c->ctx,fresh,LQC_PLAY_FRAME,&epoch);
    if(!accepted)return fail(c,LQC_REFUSED,LQ_ERROR,"IPC send unconfirmed");
    c->wire_state=LQC_WIRE_ACCEPTED;c->wire_after=epoch;
    int rc=lqb_ack_arm(&c->ack,&one,&fresh->e,epoch,now);
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    c->soft_epoch=fresh->soft_epoch;c->soft_valid=fresh->soft_valid;c->ack_suspended=0;
    c->ack_wait="Start report";c->poll_at=now-250u;c->status=LQC_PENDING;return c->status;
}
int lqc_enable_segments(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview)return LQ_INVALID;
    c->segmented=1;return LQ_OK;
}
int lqc_set_window_end(lqc *c,int (*fn)(void *,const lqc_sample *)){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !c->segmented || !fn)return LQ_INVALID;
    c->window_end=fn;return LQ_OK;
}
/* Shared initial window preparation. Keep ordinary full-follow semantics
 * unchanged unless the adapter explicitly opts into segmented starts.
 * If a full copy fails order/uniqueness, don't put a partial stock tail in
 * the first window: manual ACKs then identify a clean continuation cursor. */
int lqc_enable_tail_end(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !c->segmented || !c->window_end)return LQ_INVALID;
    c->track_tail=1;return LQ_OK;
}
int lqc_set_handback(lqc *c,int (*fn)(void *,const lqc_sample *,int intent)){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !c->track_tail || !fn)return LQ_INVALID;
    c->handback=fn;return LQ_OK;
}
int lqc_tail_handoff(const lqc *c){
    return c && c->held && c->track_tail && !c->editable_tail && !c->replay_active && !c->copy_back && !c->copy_dirty &&
        c->index>=c->view.n && c->plan.n>c->view.n &&
        c->window_first+c->window_count==c->plan.n &&
        (c->status==LQC_TAIL_WAIT || c->status==LQC_WINDOW_WAIT);
}
int lqc_enable_dynamic(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview ||
       !c->segmented || !c->window_end)return LQ_INVALID;
    c->dynamic=1;return LQ_OK;
}
int lqc_enable_editable_tail(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview ||
       !c->dynamic || !c->track_tail)return LQ_INVALID;
    c->editable_tail=1;return LQ_OK;
}
int lqc_require_source_id(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !c->editable_tail)return LQ_INVALID;
    c->require_source_id=1;return LQ_OK;
}
int lqc_prefer_copy(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview ||
       !c->dynamic || !c->editable_tail || !c->require_source_id ||
       !c->track_tail || !c->history || !c->window_next || !c->window_end)return LQ_INVALID;
    c->prefer_copy=1;c->dynamic=0;c->editable_tail=0;c->require_source_id=0;
    return LQ_OK;
}
int lqc_set_copy_pause(lqc *c,int (*pause)(void *,const lqc_sample *)){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !pause)return LQ_INVALID;
    c->copy_pause=pause;return LQ_OK;
}
int lqc_enable_history(lqc *c){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !c->dynamic || c->history)return LQ_INVALID;
    c->history=calloc(LQC_HISTORY_INITIAL,sizeof *c->history);
    if(c->history)c->history_capacity=LQC_HISTORY_INITIAL;
    return c->history?LQ_OK:LQ_ERROR;
}
int lqc_set_window_next(lqc *c,int (*fn)(void *,const lqc_sample *)){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !c->dynamic || !fn)return LQ_INVALID;
    c->window_next=fn;return LQ_OK;
}
int lqc_set_stage_fence(lqc *c,int (*fn)(void *,const lqc_sample *)){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !fn)return LQ_INVALID;
    c->stage_fence=fn;return LQ_OK;
}
static int stage_permitted(void *ctx){
    lqc *c=ctx;return !c->stage_fence || c->stage_fence(c->ctx,&c->before);
}
static int stage_one(lqc *c,const lq_view *q,const lqb_stock *o,const lqb_plan *p,
                     const lqb_stock *guard,int shuffle,size_t first,size_t *staged){
    *staged=0;
    if(first>=p->n)return LQ_INVALID;
    if(c->require_source_id){
        int source=0;
        int rc=lqs_stage_one_identified(c->db,q,o,p,guard,shuffle,first,1,&source,stage_permitted,c);
        if(rc==LQ_OK){c->source_id=source;*staged=1;}
        return rc;
    }
    lqb_plan prefix=*p;prefix.n=first+1;
    return lqs_stage_segment_fenced(c->db,q,o,&prefix,guard,shuffle,first,0,1,staged,stage_permitted,c);
}
static int stage_copy(lqc *c,const lq_view *q,const lqb_plan *plan,const lqb_stock *guard,int shuffle){
    int source=0;
    int rc=lqs_stage_identified(c->db,q,&c->original,plan,guard,shuffle,0,plan->n,1,
                                &source,stage_permitted,c);
    if(rc==LQ_OK){c->source_id=source;c->require_source_id=1;}
    return rc;
}
static int stage_follow(lqc *c){
    if(c->dynamic)
        return stage_one(c,&c->view,&c->original,&c->plan,&c->original,c->original_mode==1,0,&c->window_count);
    if(c->prefer_copy && c->stage_fence && !c->original.sources)return LQS_UNSUPPORTED;
    int rc=c->prefer_copy && c->original.sources ?
        stage_copy(c,&c->view,&c->plan,&c->original,c->original_mode==1) :
        lqs_stage_fenced(c->db,&c->view,&c->original,&c->plan,c->original_mode==1,0,0,1,stage_permitted,c);
    if(rc==LQ_OK)c->window_count=c->plan.n;
    else if(rc==LQS_UNSUPPORTED && c->prefer_copy){
        /* Failed batch transaction rolled back. Do not deduplicate or
         * fall back on stale identity, missing media or IO failure. */
        c->dynamic=1;c->editable_tail=1;c->require_source_id=1;
        if(!c->original.sources)return LQS_UNSUPPORTED;
        return stage_one(c,&c->view,&c->original,&c->plan,&c->original,c->original_mode==1,0,&c->window_count);
    }
    else if(rc==LQS_UNSUPPORTED && c->follow && c->segmented){
        lqb_plan prefix=c->plan;prefix.n=c->view.n;
        rc=lqs_stage_segment_fenced(c->db,&c->view,&c->original,&prefix,&c->original,c->original_mode==1,0,0,1,&c->window_count,stage_permitted,c);
    }
    return rc;
}
static int start(lqc *c,int include_current,unsigned now,int follow,const lqc_sample *previous){
    if(!c || c->status!=LQC_READY || !c->queue || c->preview || (c->segmented && !follow))return LQC_REFUSED;
    c->follow=follow;
    if(!c->ops.acquire(c->ctx))return fail(c,LQC_REFUSED,LQ_STALE,"Slot unavailable");
    c->held=1;lqc_sample before,fresh;
    if(!observe(c,&before) || !usable(&before) || before.mode<0 || before.mode>1)return stop(c,LQC_REFUSED,LQ_STALE);
    c->original_mode=before.mode;
    int rc=prepare_plan(c,&before,include_current,previous,-1);
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    if(!observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    if(previous && !lq_boundary_early(&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    c->before=before;c->before.e.path=c->before.path;
    rc=stage_follow(c);
    if(rc==LQS_UNSUPPORTED && !follow){
        if(!observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
        c->head_only=1;rc=lqs_stage_fenced(c->db,&c->view,&c->original,&c->plan,before.mode==1,1,0,1,stage_permitted,c);
        if(rc==LQ_OK)c->window_count=1;
    }
    if(rc!=LQ_OK)return stop(c,LQC_REFUSED,rc);
    rc=check_queue(c);
    if(rc!=LQ_OK || !observe(c,&fresh) || !same(&before,&fresh))return stop(c,LQC_REFUSED,rc==LQ_OK?LQ_STALE:rc);
    if(previous && !lq_boundary_early(&fresh))return stop(c,LQC_REFUSED,LQ_STALE);
    return dispatch(c,&fresh,now,previous?LQC_INTENT_BOUNDARY:LQC_INTENT_NEXT);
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
    if(rc!=LQ_OK)c->failure=next==LQC_PREPARED?"Capture plan":
        next==LQC_STAGED?"Stage list":"Continue list";
    c->error=rc;c->status=rc==LQ_OK?next:LQC_PREPARE_FAILED;return c->status;
}
int lqc_begin_after(lqc *c,const lqc_sample *previous){
    if(!c || !previous || c->status!=LQC_READY || (!c->queue && !c->queue_path))return LQC_REFUSED;
    c->follow=1;
    if(!c->ops.acquire(c->ctx))return fail(c,LQC_REFUSED,LQ_STALE,"Slot unavailable");
    c->held=1;
    if(!observe(c,&c->before) || !lq_boundary_early(&c->before) || c->before.mode<0 || c->before.mode>1)
        return stop(c,LQC_REFUSED,LQ_STALE);
    c->previous=*previous;c->previous.e.path=c->previous.path;
    c->original_mode=c->before.mode;c->status=LQC_PREPARING;return c->status;
}
int lqc_begin_after_key(lqc *c,const lqc_sample *previous){
    if(!c || c->preview)return LQC_REFUSED;
    int rc=lqc_begin_after(c,previous);
    if(rc==LQC_PREPARING)c->initial_key_next=1;
    return rc;
}
static int next_anchor(const lqc_sample *s){
    return s && usable(s) && s->e.playing && s->mode>=0 && s->mode<=1 &&
        s->duration_ms>0 && s->e.position_ms>=0 && s->e.position_ms<s->duration_ms &&
        lq_boundary_fresh(s->e.pos_seq,s->e.path_seq);
}
int lqc_begin_next(lqc *c,const lqc_sample *requested){
    if(!c || c->status!=LQC_READY || (!c->queue && !c->queue_path) ||
       !requested || !memchr(requested->path,0,sizeof requested->path) ||
       !next_anchor(requested))return LQC_REFUSED;
    c->follow=1;c->explicit_next=1;
    if(!c->ops.acquire(c->ctx))return fail(c,LQC_REFUSED,LQ_STALE,"Slot unavailable");
    c->held=1;
    if(!observe(c,&c->before) || !next_anchor(&c->before) ||
       !same(requested,&c->before) || requested->e.path_seq!=c->before.e.path_seq ||
       (requested->e.pos_seq!=c->before.e.pos_seq &&
        !lq_boundary_fresh(c->before.e.pos_seq,requested->e.pos_seq)))
        return stop(c,LQC_REFUSED,LQ_STALE);
    c->original_mode=c->before.mode;c->status=LQC_PREPARING;return c->status;
}
static int end_anchor(const lqc_sample *s){
    return s && usable(s) && !s->e.playing && s->mode>=0 && s->mode<=1 &&
        lq_boundary_fresh(s->e.pos_seq,s->e.path_seq);
}
int lqc_begin_end(lqc *c,const lqc_sample *requested){
    if(!c || c->preview || !c->window_end || c->status!=LQC_READY ||
       (!c->queue && !c->queue_path) || !requested ||
       !memchr(requested->path,0,sizeof requested->path) || !end_anchor(requested))return LQC_REFUSED;
    if(!c->ops.acquire(c->ctx))return fail(c,LQC_REFUSED,LQ_STALE,"Slot unavailable");
    c->held=1;
    if(!observe(c,&c->before) || !end_anchor(&c->before) ||
       !same(requested,&c->before) || requested->e.path_seq!=c->before.e.path_seq ||
       (requested->e.pos_seq!=c->before.e.pos_seq &&
        !lq_boundary_fresh(c->before.e.pos_seq,requested->e.pos_seq)) ||
       !c->window_end(c->ctx,&c->before))return stop(c,LQC_REFUSED,LQ_STALE);
    c->follow=1;c->initial_end=1;c->original_mode=c->before.mode;
    c->status=LQC_PREPARING;return c->status;
}
int lqc_prepare_worker(lqc *c){
    if(!c || c->status!=LQC_PREPARING || !c->held)return LQC_REFUSED;
    int rc=LQ_OK;
    if(!c->queue)rc=c->preview?lq_open_readonly(&c->queue,c->queue_path):lq_open(&c->queue,c->queue_path);
    int skip_current=c->explicit_next || c->initial_end;
    if(rc==LQ_OK)rc=prepare_plan(c,&c->before,!skip_current,skip_current?NULL:&c->previous,c->expected_revision);
    if(c->preview)lqc_close_owned(c);
    return worker_result(c,rc,LQC_PREPARED);
}
int lqc_probe_prepared(const lqc *c,lqs_probe_summary *out){
    if(!out)return LQ_INVALID;
    *out=(lqs_probe_summary){0};
    if(!c || !c->preview || !c->explicit_next || !c->held || c->status!=LQC_PREPARED)return LQ_INVALID;
    return lqs_probe_plan(c->db,&c->view,&c->original,&c->plan,c->original_mode==1,LQS_PROBE_WINDOWS,out);
}
static int owner_boundary(lqc *c,lqc_sample *fresh){
    if(!observe(c,fresh) || !same(&c->before,fresh) ||
       fresh->e.path_seq!=c->before.e.path_seq ||
       (fresh->e.pos_seq!=c->before.e.pos_seq && !lq_boundary_fresh(fresh->e.pos_seq,c->before.e.pos_seq)))return 0;
    if(c->initial_end)return end_anchor(fresh) && c->window_end && c->window_end(c->ctx,fresh);
    return c->explicit_next?next_anchor(fresh):lq_boundary_early(fresh);
}
int lqc_authorize_stage(lqc *c){
    if(!c)return LQC_REFUSED;
    if(c->status==LQC_PREPARE_FAILED)return stop(c,LQC_REFUSED,c->error);
    if(c->status!=LQC_PREPARED || !c->held)return LQC_REFUSED;
    lqc_sample fresh;
    if(!owner_boundary(c,&fresh))return fail(c,LQC_REFUSED,LQ_STALE,
        c->status==LQC_PREPARED?"Boundary lost before stage":"Boundary lost before send");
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
    if(!owner_boundary(c,&fresh))return fail(c,LQC_REFUSED,LQ_STALE,
        c->status==LQC_PREPARED?"Boundary lost before stage":"Boundary lost before send");
    return dispatch(c,&fresh,now,c->initial_end?LQC_INTENT_END:c->explicit_next?LQC_INTENT_NEXT:LQC_INTENT_BOUNDARY);
}
static int finish_persist(lqc *c,int rc){
    if(rc!=LQ_OK)return stop(c,LQC_SAVE_FAILED,rc);
    if(!c->follow || !c->held)return stop(c,LQC_PLAYING,LQ_OK);
    c->last_token=c->ack.token;c->last_seq=c->ack.last_seq;
    history_append(c,&c->ack.target);
    c->index++;
    if(c->segmented && c->index==c->window_first+c->window_count &&
       (c->index<c->plan.n || c->track_tail || (c->dynamic && c->index<=c->view.n))){
        /* The last track of this window has STARTED, not finished. Preserve
         * the original context and remaining occurrences; no automatic
         * stage/send or release until the owner decides how to continue. */
        c->status=LQC_WINDOW_WAIT;c->error=LQ_OK;return c->status;
    }
    if(c->index>=c->view.n && c->window_first+c->window_count==c->plan.n){
        if(c->track_tail){
            /* All remaining rows are stock tail, already copied. Remember
             * the final actual row ID from verified copy, not a guessed
             * logical index; intermediate tracks require no worker. */
            if(c->tail_row<=0)return stop(c,LQC_CANCELLED,LQ_STALE);
            c->status=LQC_TAIL_WAIT;c->error=LQ_OK;return c->status;
        }
        /* After a real split, prove the first original-tail row actually
         * started, not merely that it was included in the last copy.
         * Preserve the established one-copy handoff for unsplit sessions. */
        if((!c->window_first && !c->replanned) || c->index>c->view.n || c->index==c->plan.n)
            return stop(c,LQC_DRAINED,LQ_OK);
    }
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
/* Acknowledge a same-track pause/resume/seek intent, not an occurrence.
 * The full transport fence remains in force for PREPARE/STAGE/PENDING.
 * Only a durably acknowledged current row can absorb exclusively soft
 * intents, and only from an atomic transport+soft-counter snapshot.
 * A changed token/row, hard command, or provisional gap cannot rebase. */
static void rebase_soft(lqc *c,const lqc_sample *s){
    if(!c->soft_valid || !s->soft_valid || !usable(s) || s->mode!=0 ||
       (c->status!=LQC_WINDOW_WAIT && c->status!=LQC_PLAYING && c->status!=LQC_TAIL_WAIT) ||
       c->ack.result!=LQB_STARTED || s->e.generation!=c->ack.generation ||
       s->e.library!=c->ack.library || s->e.media!=c->ack.media ||
       s->e.token!=c->last_token || s->e.row_id!=c->ack.row ||
       s->e.flags!=c->ack.target.song.flags ||
       (s->e.track!=c->ack.target.song.track && !(s->e.track==-1 && !s->e.flags)) ||
       strcmp(s->path,c->ack.target.song.path))return;
    unsigned delta=s->e.transport-c->ack.transport;
    if(!delta || delta>=0x80000000u || s->soft_epoch-c->soft_epoch!=delta)return;
    c->ack.transport=s->e.transport;c->soft_epoch=s->soft_epoch;
    if(newer(s->e.pos_seq,s->e.path_seq))c->last_seq=s->e.pos_seq;
}
/* End admission is deliberately independent of a position/duration guess.
 * The retained row and epochs must match the last acknowledged occurrence;
 * a paused row without a qualified natural-end oracle cannot advance. */
static int window_identity(const lqc *c,const lqc_sample *s){
    return usable(s) && epochs(c,s) && s->mode==0 &&
        s->e.token==c->last_token && s->e.row_id==c->ack.row &&
        s->e.flags==c->ack.target.song.flags &&
        (s->e.track==c->ack.target.song.track || (s->e.track==-1 && !s->e.flags)) &&
        !strcmp(s->path,c->ack.target.song.path);
}
int lqc_soft_checkpoint(lqc *c,const lqc_sample *s){
    if(!c || !s || !c->held || c->ack.result!=LQB_STARTED ||
       (c->status!=LQC_WINDOW_WAIT && c->status!=LQC_PLAYING && c->status!=LQC_TAIL_WAIT))return 0;
    rebase_soft(c,s);
    return window_identity(c,s);
}
/* A pause/resume during the two-sample ACK is not a new playback command.
 * Rebase only an exclusively soft epoch; the exact target/source/ordinal
 * proof and fresh progress are still required, including after seek. */
static int rebase_pending_soft(lqc *c,const lqc_sample *s){
    unsigned delta=s->e.transport-c->ack.transport;
    if(!delta || delta>=0x80000000u || !c->soft_valid || !s->soft_valid ||
       s->soft_epoch-c->soft_epoch!=delta || !s->e.local || s->mode!=0 ||
       s->e.generation!=c->ack.generation || s->e.library!=c->ack.library ||
       s->e.media!=c->ack.media)return 0;
    c->ack.transport=s->e.transport;c->soft_epoch=s->soft_epoch;
    c->ack.sampled=0;
    return 1;
}
static int ack_current(const lqc *c,const lqc_sample *s){
    return c->ack.row && usable(s) && s->e.row_id==c->ack.row &&
        s->e.token==c->ack.token && s->e.flags==c->ack.target.song.flags &&
        (s->e.track==c->ack.target.song.track || (s->e.track==-1 && !s->e.flags)) &&
        !strcmp(s->path,c->ack.target.song.path);
}
static int window_proof(lqc *c,const lqc_sample *s,int next){
    if(!window_identity(c,s))return 0;
    if(next)return c->window_next && next_anchor(s) && c->window_next(c->ctx,s);
    return c->window_end && !s->e.playing && c->window_end(c->ctx,s);
}
static int window_ready(const lqc *c){
    return c && c->held && !c->preview && c->segmented && c->status==LQC_WINDOW_WAIT &&
        c->index<=c->plan.n && (c->dynamic || c->track_tail || c->index<c->plan.n) &&
        (c->replay_active || c->index==c->window_first+c->window_count);
}
/* The final one-row editable tail is also a confirmed navigation
 * checkpoint. It is not a natural-end notification and never authorizes
 * a send without the normal current-row/idle proof. */
static int dynamic_tail_ready(const lqc *c){
    return c && c->dynamic && c->editable_tail && c->track_tail && c->history &&
        c->status==LQC_TAIL_WAIT && c->window_count==1 &&
        c->index==c->plan.n && c->window_first+1==c->index &&
        c->ack.result==LQB_STARTED;
}
/* An acknowledged stock-tail row is a real navigation checkpoint, but
 * only for an explicit action. Natural advance stays with stock. */
static int navigation_ready(const lqc *c){
    return window_ready(c) || dynamic_tail_ready(c) ||
        (c && c->dynamic && c->history && c->status==LQC_TAIL_WAIT &&
         lqc_tail_handoff(c) && c->index>c->window_first &&
         c->index<c->window_first+c->window_count);
}
int lqc_window_editable(const lqc *c){
    /* Every confirmed dynamic checkpoint can replan the latest queue,
     * including the final one-row original-tail checkpoint. No pending ACK
     * is editable, and a tail STOP still needs the independent key proof. */
    return (window_ready(c) && c->dynamic) || dynamic_tail_ready(c) ||
        (c && c->prefer_copy && !c->dynamic && c->held && !c->preview &&
         (c->status==LQC_PLAYING || c->status==LQC_TAIL_WAIT || window_ready(c)));
}
int lqc_copy_edited(lqc *c,const lq_view *saved){
    if(!c || !saved || !c->prefer_copy || c->dynamic || !lqc_window_editable(c))return 0;
    lq_view expected;
    if(expected_view(c,&expected)!=LQ_OK)return 0;
    c->copy_dirty=!lqp_view_equal(saved,&expected);
    return c->copy_dirty;
}
/* Leave the old copy untouched until explicit Next or a new early row.
 * The worker verifies the exact old copy, including the actual ordinal,
 * before switching to the editable path. No stale head is consumed. */
int lqc_copy_replan_begin(lqc *c,int explicit_next){
    if(!c || !c->copy_dirty || !c->prefer_copy || c->dynamic ||
       !lqc_window_editable(c))return LQC_REFUSED;
    lqc_sample current;
    if(!observe(c,&current))return stop(c,LQC_CANCELLED,LQ_ERROR);
    rebase_soft(c,&current);
    if(!epochs(c,&current) || current.mode!=0)return stop(c,LQC_CANCELLED,LQ_STALE);
    if(!usable(&current))return c->status;
    int advanced=current.e.token!=c->last_token;
    if(advanced){
        /* A new A2 may arrive before its first fresh A103. This is
         * incomplete evidence, not a late or incorrect transition. */
        if(!lq_boundary_fresh(current.e.pos_seq,current.e.path_seq))return c->status;
        if(!lq_boundary_early(&current) || !newer(current.e.pos_seq,c->last_seq))
            return stop(c,LQC_CANCELLED,LQ_STALE);
        if(c->index>=c->window_first+c->window_count && !c->copy_nav)
            return stop(c,LQC_CANCELLED,LQ_STALE);
    }else if(!window_identity(c,&current))return c->status;
    /* A dirty native copy may be stopped deliberately before its stale
     * suffix. The owner still has to prove STOP on the acknowledged row. */
    int eof=!advanced && !explicit_next && !current.e.playing &&
        (c->isolated_end || c->index==c->window_first+c->window_count);
    if(eof){
        if(!window_proof(c,&current,0))return c->status;
    }else{
        if(!advanced && (!explicit_next || !next_anchor(&current)))return c->status;
        if(!c->window_next || !c->window_next(c->ctx,&current))return c->status;
    }
    c->before=current;c->before.e.path=c->before.path;
    c->copy_origin_status=c->status;c->copy_replan=1;c->copy_advanced=advanced;c->copy_eof=eof;
    c->continuation_next=!advanced && !eof;c->status=LQC_CONTINUING;return c->status;
}
static int next_same(const lqc_sample *a,const lqc_sample *b){
    return same(a,b) && a->e.path_seq==b->e.path_seq &&
        (a->e.pos_seq==b->e.pos_seq || newer(b->e.pos_seq,a->e.pos_seq));
}
static void history_forward(lqc *c){
    c->replay_pending=c->replay_active && c->history_cursor+1<c->history_count;
    if(c->replay_pending)c->replay_target=c->history_cursor+1;
}
int lqc_continue_previous_begin(lqc *c,const lqc_sample *requested){
    int copy=c && c->prefer_copy && !c->dynamic && lqc_window_editable(c);
    if((!copy && (!navigation_ready(c) || !c->dynamic)) || !c->window_next || !c->history ||
       !lqc_history_can_previous(c) || !requested ||
       !memchr(requested->path,0,sizeof requested->path) || !next_anchor(requested))return LQC_REFUSED;
    if(!observe(c,&c->before))return stop(c,LQC_CANCELLED,LQ_ERROR);
    rebase_soft(c,&c->before);
    if(!epochs(c,&c->before) || c->before.mode!=0)return stop(c,LQC_CANCELLED,LQ_STALE);
    if(!next_same(requested,&c->before) || !window_proof(c,&c->before,1))return c->status;
    if(!c->history_cursor && !history_prepend_original(c))return LQC_REFUSED;
    c->replay_target=c->history_cursor-1;c->replay_pending=1;
    if(copy){
        /* Verify the old native copy at its acknowledged current row,
         * then stage the history item. The original logical cursor and
         * durable edits survive until forward history is exhausted. */
        c->copy_replan=1;c->copy_advanced=0;c->copy_eof=0;
        c->copy_origin_status=c->status;
    }
    c->continuation_next=1;c->status=LQC_CONTINUING;return c->status;
}
int lqc_continue_next_begin(lqc *c,const lqc_sample *requested){
    if(!navigation_ready(c) || !c->dynamic || !c->window_next || !requested ||
       !memchr(requested->path,0,sizeof requested->path) || !next_anchor(requested))return LQC_REFUSED;
    if(!observe(c,&c->before))return stop(c,LQC_CANCELLED,LQ_ERROR);
    rebase_soft(c,&c->before);
    if(!epochs(c,&c->before) || c->before.mode!=0)return stop(c,LQC_CANCELLED,LQ_STALE);
    if(!next_same(requested,&c->before) || !window_proof(c,&c->before,1))return c->status;
    history_forward(c);
    c->continuation_next=1;c->status=LQC_CONTINUING;return c->status;
}
int lqc_set_window_key_stop(lqc *c,int (*fn)(void *,const lqc_sample *)){
    if(!c || c->status!=LQC_READY || c->held || c->preview || !c->segmented || !fn)return LQ_INVALID;
    c->window_key_stop=fn;return LQ_OK;
}
/* A replay is a one-row physical copy, even when window_count still
 * describes the saved native logical window from before replay. */
static int editable_key_window(const lqc *c){
    return c && c->dynamic && (c->replay_active || c->window_count==1) &&
        (window_ready(c) || dynamic_tail_ready(c));
}
int lqc_editable_external_navigation(lqc *c,unsigned after){
    if(!editable_key_window(c) || c->ack.result!=LQB_STARTED ||
       after!=c->ack.transport+1u)return 0;
    /* Stock receives the event first or concurrently. Observe its result;
     * a volume-only or no-op gesture must not abandon a one-row queue. */
    c->ack.transport=after;return 1;
}
static int key_stop_proof(lqc *c,const lqc_sample *s){
    return window_identity(c,s) && !s->e.playing && c->window_key_stop &&
        c->window_key_stop(c->ctx,s);
}
int lqc_continue_key_stop_begin(lqc *c,int direction,long prior_position){
    if(!c || (direction!=1 && direction!=-1) || (direction<0 && prior_position<0) || !c->window_key_stop)
        return LQC_REFUSED;
    int editable=editable_key_window(c);
    /* A stock edge STOP is followed only after its exact raw report. Use
     * the actual copied ordinal, not the logical frontier, while replaying
     * earlier history inside a native batch. */
    int first_copy=direction<0 && c->prefer_copy && !c->dynamic &&
        lqc_window_editable(c) && lqc_copy_at_edge(c,-1);
    int last_copy=direction>0 && c->prefer_copy && !c->dynamic &&
        lqc_window_editable(c) && lqc_copy_at_edge(c,1);
    if(!editable && !first_copy && !last_copy)return LQC_REFUSED;
    if(!observe(c,&c->before))return stop(c,LQC_CANCELLED,LQ_ERROR);
    if(!epochs(c,&c->before) || c->before.mode!=0)return stop(c,LQC_CANCELLED,LQ_STALE);
    if(!key_stop_proof(c,&c->before))return c->status;
    if(direction<0){
        if(!c->history || !c->history_count || c->history_cursor>=c->history_count)
            return LQC_REFUSED;
        if(prior_position<3000){
            /* If the retained window starts at the original stock anchor,
             * grow backwards lazily; at the true beginning restart current. */
            if(!c->history_cursor)history_prepend_original(c);
            c->replay_target=c->history_cursor?c->history_cursor-1:c->history_cursor;
        }else c->replay_target=c->history_cursor;
        c->replay_pending=1;
    }else history_forward(c);
    c->continuation_key_stop=1;c->continuation_next=1;
    c->status=LQC_CONTINUING;return c->status;
}
int lqc_continue_begin(lqc *c){
    if(!window_ready(c))return LQC_REFUSED;
    lqc_sample current;
    if(!observe(c,&current))return stop(c,LQC_CANCELLED,LQ_ERROR);
    rebase_soft(c,&current);
    if(!epochs(c,&current) || current.mode!=0 ||
       (usable(&current) && (current.e.token!=c->last_token || current.e.row_id!=c->ack.row ||
                             strcmp(current.path,c->ack.target.song.path))))
        return stop(c,LQC_CANCELLED,LQ_STALE);
    /* A playing or paused checkpoint cannot authorize EOF. Re-sample
     * only a possible STOP before starting the continuation worker. */
    if(current.e.playing || current.paused)return c->status;
    if(!observe(c,&c->before) || !window_proof(c,&c->before,0))return c->status;
    history_forward(c);
    c->continuation_next=0;c->status=LQC_CONTINUING;return c->status;
}
/* The old materialized window must still match before adopting a new
 * durable queue. Keep the old snapshots alive until the new stage succeeds.
 * The queue and stock DBs are independent: the adapter must fence edits
 * while this worker and its dispatch are pending. */
static int replan_window(lqc *c,const lqb_stock *guard){
    lq_view view={0};lqb_plan plan={0};size_t staged=0;
    c->continuation_no_target=0;
    /* Most transitions have no new edit. Validate the borrowed suffix
     * directly; allocate a replacement view only on a genuine mismatch. */
    int rc=LQ_STALE;
    if(c->editable_tail){
        rc=check_queue(c);
        if(rc!=LQ_OK && rc!=LQ_STALE)return rc;
    }
    /* Return a representable suffix to stock in one operation. Retain
     * history and the edit path, but avoid a DB rewrite at every EOF. */
    if(rc==LQ_OK && c->native_tail && (c->prefer_copy || c->index>=c->view.n) && c->index+1<c->plan.n){
        int source=0;
        size_t count=c->plan.n-c->index;
        rc=lqs_stage_identified(c->db,&c->view,&c->original,&c->plan,guard,0,c->index,count,1,
                                &source,stage_permitted,c);
        if(rc==LQ_OK){
            c->source_id=source;c->require_source_id=1;c->prefer_copy=1;
            c->dynamic=0;c->editable_tail=0;c->window_first=c->index;
            c->window_count=count;c->replanned=1;
            return check_queue(c);
        }
        if(rc!=LQS_UNSUPPORTED)return rc;
        rc=LQ_OK;
    }
    if(rc==LQ_OK){
        lq_view expected;
        if(expected_view(c,&expected)!=LQ_OK ||
           (expected.revision==INT64_MAX && expected.n))return LQ_INVALID;
        if(c->index==c->plan.n){
            c->continuation_no_target=c->continuation_next;
            return LQ_OK; /* preserve the actual acknowledged window */
        }
        if(c->index>c->plan.n)return LQ_INVALID;
        rc=stage_one(c,&c->view,&c->original,&c->plan,guard,0,c->index,&staged);
        if(rc==LQ_OK && staged!=1)rc=LQ_ERROR;
        if(rc==LQ_OK)rc=check_queue(c);
        if(rc==LQ_OK){
            c->window_first=c->index;c->window_count=1;c->replanned=1;
        }
        return rc;
    }
    rc=lq_snapshot(c->queue,&view);
    if(rc==LQ_OK && view.revision==INT64_MAX && view.n)rc=LQ_INVALID;
    if(rc==LQ_OK)rc=lqb_replan_suffix(&view,&c->original,&c->plan,c->index,&plan);
    if(rc==LQ_OK)rc=lq_matches(c->queue,&view);
    if(rc==LQ_OK && !plan.n && c->editable_tail && c->continuation_next){
        /* No new row was staged. Keep the old plan and cursor, since
         * they still describe the stock window (or current replay). */
        c->continuation_no_target=1;
        lq_view_free(&view);lqb_plan_free(&plan);
        return LQ_OK;
    }
    if(rc==LQ_OK && plan.n){
        if(c->copy_replan || (c->continuation_key_stop && c->prefer_copy) ||
           (c->native_tail && (c->prefer_copy || !view.n) && plan.n>1)){
            /* Like the initial copy, let stock advance natively after
             * the edit whenever the complete new suffix is representable. */
            rc=stage_copy(c,&view,&plan,guard,0);
            if(rc==LQ_OK){c->prefer_copy=1;c->dynamic=0;c->editable_tail=0;staged=plan.n;}
            else if(rc==LQS_UNSUPPORTED)rc=stage_one(c,&view,&c->original,&plan,guard,0,0,&staged);
        }else if(view.n || c->editable_tail){
            rc=stage_one(c,&view,&c->original,&plan,guard,0,0,&staged);
        }else rc=lqs_stage_segment_fenced(c->db,&view,&c->original,&plan,guard,0,0,0,1,&staged,stage_permitted,c);
        if(rc==LQ_OK)rc=lq_matches(c->queue,&view);
    }
    if(rc==LQ_OK){
        lq_view_free(&c->view);lqb_plan_free(&c->plan);
        c->view=view;c->plan=plan;c->index=0;c->window_first=0;
        c->window_count=staged;c->replanned=1;
    }else{lq_view_free(&view);lqb_plan_free(&plan);}
    return rc;
}
/* Build a borrowed one-row stock/plan view for a history entry. It has
 * no manual reference, so neither staging nor ACK touches the saved queue.
 * All pointers are local to the worker call and never escape it. */
typedef struct {lqb_row row;size_t order;lqb_stock stock;lqb_ref ref;lqb_plan plan;lq_view empty;} replay_view;
static int replay_view_at(const lqc *c,size_t at,replay_view *v){
    if(!c->history || at>=c->history_count)return 0;
    const lq_song *s=&lqc_history_at(c,at)->song;
    memset(v,0,sizeof *v);
    v->row=(lqb_row){.id=1,.track=s->track,.flags=s->flags,.path=(char*)s->path};
    v->stock=(lqb_stock){.n=1,.base=&v->row,.order=&v->order};
    v->ref=(lqb_ref){.manual=0,.index=0,.occurrence=1};
    v->empty.revision=c->view.revision;
    v->plan=(lqb_plan){.n=1,.revision=v->empty.revision,.rows=&v->ref};
    return 1;
}
static int replay_verify(const lqc *c,size_t at,const lqb_stock *actual){
    replay_view v;
    return replay_view_at(c,at,&v)?lqb_verify_segment(&v.plan,&v.empty,&v.stock,actual,0,1,0):0;
}
static int replay_stage(lqc *c,const lqb_stock *guard){
    replay_view v;size_t staged=0;
    if(!replay_view_at(c,c->replay_target,&v))return LQ_INVALID;
    int rc=stage_one(c,&v.empty,&v.stock,&v.plan,guard,0,0,&staged);
    if(rc==LQ_OK && staged!=1)return LQ_ERROR;
    if(rc==LQ_OK){c->replay_active=1;c->replanned=1;}
    return rc;
}
int lqc_continue_worker(lqc *c){
    if(!c || c->status!=LQC_CONTINUING || !c->held || c->preview)return LQC_REFUSED;
    c->continuation_no_target=0;
    int rc=(c->dynamic || c->copy_replan || c->continuation_key_stop)?LQ_OK:check_queue(c);lqb_stock guard={0};size_t staged=0;
    if(rc==LQ_OK)rc=lqb_capture_wait(c->db,0,c->before.e.row_id,c->before.path,&guard,
                                     c->stage_fence?LQB_LIVE_WAIT_MS:0);
    if(rc==LQ_OK && c->require_source_id && !lqb_copy_matches(&guard,c->source_id,c->replay_active?1:c->window_count))rc=LQ_STALE;
    /* A physical Previous (or restart) after an edit may land on an
     * already acknowledged row of the old copy. Verify that row before
     * treating a changed token as the next, now stale, queue target. */
    if(rc==LQ_OK && c->copy_replan && c->copy_advanced && c->copy_nav &&
       c->index>c->window_first && guard.current<c->window_count){
        size_t cur=c->index-c->window_first-1;
        if(guard.current<=cur && cur-guard.current<=(size_t)c->copy_nav &&
           cur-guard.current<c->history_count &&
           lqb_verify_segment(&c->plan,&c->view,&c->original,&guard,
               c->window_first,c->window_count,guard.current)==c->before.e.row_id){
            c->copy_advanced=2; /* observed replay; no staging or dispatch */
            lqb_stock_free(&guard);return worker_result(c,LQ_OK,LQC_CONTINUED);
        }
    }
    if(rc==LQ_OK && !(c->replay_active?replay_verify(c,c->history_cursor,&guard):
        lqb_verify_segment(&c->plan,&c->view,&c->original,&guard,
            c->window_first,c->window_count,c->index-c->window_first-(c->copy_replan && c->copy_advanced?0u:1u)-c->copy_back)))rc=LQ_STALE;
    if(c->copy_replan){
        if(rc==LQ_OK && !guard.sources)rc=LQS_UNSUPPORTED;
        if(rc==LQ_OK){
            int require_source_id=c->require_source_id;
            c->dynamic=1;c->editable_tail=1;c->require_source_id=1;
            rc=c->replay_pending?replay_stage(c,&guard):replan_window(c,&guard);
            if(rc==LQ_OK && !c->continuation_no_target){c->copy_back=0;c->copy_nav=0;}
            if(rc==LQ_OK && c->continuation_no_target){
                /* Explicit Next at an empty edited suffix: leave the
                 * current track and old physical copy intact. */
                c->dynamic=0;c->editable_tail=0;c->require_source_id=require_source_id;
            }
        }
        lqb_stock_free(&guard);return worker_result(c,rc,LQC_CONTINUED);
    }
    if(rc==LQ_OK && c->continuation_key_stop && !c->dynamic){
        c->dynamic=1;c->editable_tail=1;c->require_source_id=1;
        c->copy_dirty=0;c->copy_nav=0;c->copy_back=0;
    }
    if(c->dynamic){
        if(rc==LQ_OK){
            if(c->replay_pending)rc=replay_stage(c,&guard);
            else{
                rc=replan_window(c,&guard);
                if(rc==LQ_OK && !c->continuation_no_target)c->replay_active=0;
            }
        }
        lqb_stock_free(&guard);return worker_result(c,rc,LQC_CONTINUED);
    }
    if(rc==LQ_OK && c->track_tail && c->index==c->plan.n){
        /* The entire original tail has ended; verify the retained stock
         * window but do not rewrite it or send another command. */
        lqb_stock_free(&guard);return worker_result(c,LQ_OK,LQC_CONTINUED);
    }
    if(rc==LQ_OK){
        /* Prefer the whole remaining suffix. A partial window keeps the
         * absolute cursor, including any original-tail rows it contains. */
        rc=lqs_stage_segment_fenced(c->db,&c->view,&c->original,&c->plan,&guard,0,c->index,0,1,&staged,stage_permitted,c);
        if(rc==LQ_OK)rc=check_queue(c);
    }
    lqb_stock_free(&guard);
    if(rc==LQ_OK){c->window_first=c->index;c->window_count=staged;}
    return worker_result(c,rc,LQC_CONTINUED);
}
static int tail_ended(lqc *c,const lqc_sample *fresh,int intent){
    if(c->handback)c->handback_result=c->handback(c->ctx,fresh,intent)?1:-1;
    return stop(c,LQC_TAIL_ENDED,LQ_OK);
}
static int arm_next(lqc *c,unsigned now);
int lqc_continue_dispatch(lqc *c,unsigned now){
    if(!c)return LQC_REFUSED;
    if(c->status==LQC_PREPARE_FAILED)return stop(c,LQC_REFUSED,c->error);
    if(c->status!=LQC_CONTINUED || !c->held || c->preview)return LQC_REFUSED;
    lqc_sample fresh;
    if(c->copy_replan){
        if(!observe(c,&fresh) || !next_same(&c->before,&fresh) ||
           (c->copy_eof ? !window_proof(c,&fresh,0) :
            (!c->window_next || !c->window_next(c->ctx,&fresh) ||
             (c->copy_advanced?!lq_boundary_early(&fresh):!next_anchor(&fresh)))))
            return stop(c,LQC_CANCELLED,LQ_STALE);
        c->copy_replan=0;
        if(c->copy_advanced==2){
            /* The old copy still plays the confirmed history row. Use
             * the normal two-sample native ACK; never delete an item or
             * issue a redundant play frame for this physical gesture. */
            c->copy_advanced=0;
            if(!arm_next(c,now))return stop(c,LQC_CANCELLED,LQ_STALE);
            c->poll_at=now-250u;
            return c->status;
        }
        if(c->continuation_no_target){
            c->continuation_no_target=0;c->copy_advanced=0;
            return c->status=c->copy_origin_status;
        }
        c->copy_dirty=0;
        if(!c->plan.n && !c->replay_active){
            /* Clear removed every remaining occurrence. Stock has
             * already advanced to a stale row; pause only that identity. */
            if(c->copy_eof)return tail_ended(c,&fresh,LQC_INTENT_END);
            if(!c->copy_pause || !c->copy_pause(c->ctx,&fresh))
                return stop(c,LQC_REFUSED,LQ_ERROR);
            return stop(c,LQC_DRAINED,LQ_OK);
        }
        return dispatch(c,&fresh,now,c->copy_eof?LQC_INTENT_END:
                        c->copy_advanced?LQC_INTENT_BOUNDARY:LQC_INTENT_NEXT);
    }
    int key_stop=c->continuation_key_stop;
    if(!observe(c,&fresh) || !(key_stop?key_stop_proof(c,&fresh):window_proof(c,&fresh,c->continuation_next)) ||
       !(c->continuation_next?next_same(&c->before,&fresh):same(&c->before,&fresh)))
        return stop(c,LQC_CANCELLED,LQ_STALE);
    c->continuation_key_stop=0;
    if(c->continuation_no_target){
        /* Explicit Next at the logical end is a no-op, not a release or
         * a stock Next. Preserve history, mode debt and the possibility
         * of new edits until independently confirmed natural EOF. */
        c->continuation_no_target=0;c->error=LQ_OK;
        /* Stock has already stopped on physical Next. A retained
         * mid-track STOP will never become natural EOF. */
        if(key_stop)return tail_ended(c,&fresh,LQC_INTENT_KEY_STOP);
        return c->status=LQC_WINDOW_WAIT;
    }
    if(!c->replay_active && c->dynamic && !c->plan.n){
        if(!c->continuation_next && c->track_tail)return tail_ended(c,&fresh,LQC_INTENT_END);
        return stop(c,c->continuation_next?LQC_NO_TARGET:LQC_DRAINED,LQ_OK);
    }
    if(!c->replay_active && c->track_tail && c->index==c->plan.n){
        if(c->continuation_next)return stop(c,LQC_NO_TARGET,LQ_OK);
        return tail_ended(c,&fresh,LQC_INTENT_END);
    }
    return dispatch(c,&fresh,now,key_stop?LQC_INTENT_KEY_STOP:
                    c->continuation_next?LQC_INTENT_NEXT:LQC_INTENT_END);
}
static int arm_next(lqc *c,unsigned now){
    lqb_ack a={0};
    c->copy_target_back=-1;
    if(c->prefer_copy && !c->dynamic && (c->copy_back ||
       (c->copy_nav && c->index==c->plan.n))){
        if(!c->history_count || c->copy_back>=c->history_count)return 0;
        size_t at=c->history_count-1-(c->copy_back?c->copy_back-1:0);
        a.target=*lqc_history_at(c,at);a.revision=c->view.revision;
    }else if(!target_at(c,&a.target,&a.revision))return 0;
    a.generation=c->ack.generation;a.transport=c->ack.transport;
    a.library=c->ack.library;a.media=c->ack.media;
    a.pre_token=c->last_token;a.pre_seq=c->last_seq;a.at=now;a.result=LQB_WAIT;
    c->ack_wait="Next report";c->ack=a;c->ack_suspended=0;c->status=LQC_PENDING;return 1;
}
int lqc_copy_external_navigation(lqc *c,unsigned after){
    if(!c || !c->held || c->preview || c->dynamic || !c->prefer_copy ||
       (c->status!=LQC_PLAYING && c->status!=LQC_TAIL_WAIT && c->status!=LQC_WINDOW_WAIT) ||
       c->ack.result!=LQB_STARTED || !c->index || c->index>c->plan.n ||
       c->index>c->window_first+c->window_count ||
       after!=c->ack.transport+1u)return 0;
    /* A possible volume gesture may not change the track at all. Retain
     * following rather than arm a timeout or guess the direction. If
     * stock advances, the existing exact ordinal/path ACK decides it.
     * The UI separately watches only true window edges for a retained STOP. */
    if((unsigned)c->copy_nav>=LQC_KEY_BURST_LIMIT)return 0;
    c->ack.transport=after;c->copy_nav++;
    return 1;
}
int lqc_physical_navigation(lqc *c,const lqc_sample *s){
    return lqc_physical_navigation_count(c,s,1);
}
int lqc_physical_navigation_count(lqc *c,const lqc_sample *s,unsigned known_keys){
    if(!c || !s || !c->held || c->ack.result!=LQB_STARTED ||
       !s->e.local || s->mode!=0 || s->e.generation!=c->ack.generation ||
       s->e.library!=c->ack.library || s->e.media!=c->ack.media)return 0;
    unsigned delta=s->e.transport-c->ack.transport;
    if(!known_keys || known_keys>LQC_KEY_BURST_LIMIT || delta<known_keys || delta>=0x80000000u)return 0;
    /* Only classified physical keys may explain extra hard epochs. */
    if(delta!=known_keys && (!c->soft_valid || !s->soft_valid ||
                    s->soft_epoch-c->soft_epoch!=delta-known_keys))return 0;
    if(c->soft_valid && s->soft_valid && s->soft_epoch-c->soft_epoch!=delta-known_keys)return 0;
    if(known_keys>1 && (c->dynamic || !c->prefer_copy ||
       (unsigned)c->copy_nav+known_keys>LQC_KEY_BURST_LIMIT))return 0;
    unsigned previous=c->ack.transport;
    c->ack.transport=s->e.transport-1u;
    int route=lqc_copy_external_navigation(c,s->e.transport)?1:
        lqc_editable_external_navigation(c,s->e.transport)?2:0;
    if(!route){c->ack.transport=previous;return 0;}
    if(route==1)c->copy_nav+=(int)known_keys-1;
    if(s->soft_valid){c->soft_epoch=s->soft_epoch;c->soft_valid=1;}
    return route;
}
/* A read-only ACK can become obsolete while stock handles more keys.
 * Restart only the verification, not playback. We never credit an ordinal
 * past the next unconsumed manual occurrence (poll_worker checks this). */
int lqc_pending_copy_keys(lqc *c,const lqc_sample *s,unsigned known_keys,unsigned now){
    if(!c||!s||!c->held||!c->prefer_copy||c->dynamic||c->copy_dirty||!c->index||
       c->wire_state!=LQC_WIRE_STARTED||c->ack.result!=LQB_WAIT||
       (c->status!=LQC_PENDING&&c->status!=LQC_VERIFIED)||c->ack.pre_token!=c->last_token||
       !s->e.local||s->mode!=0||s->e.generation!=c->ack.generation||
       s->e.library!=c->ack.library||s->e.media!=c->ack.media||!known_keys||
       known_keys>LQC_KEY_BURST_LIMIT||(unsigned)c->copy_nav+known_keys>LQC_KEY_BURST_LIMIT)return 0;
    unsigned delta=s->e.transport-c->ack.transport;
    if(delta<known_keys||delta>=0x80000000u)return 0;
    if(delta!=known_keys&&(!c->soft_valid||!s->soft_valid))return 0;
    if(c->soft_valid&&s->soft_valid&&s->soft_epoch-c->soft_epoch!=delta-known_keys)return 0;
    c->copy_nav+=(int)known_keys;
    c->ack.transport=s->e.transport;
    if(s->soft_valid){c->soft_epoch=s->soft_epoch;c->soft_valid=1;}
    if(!arm_next(c,now)){stop(c,LQC_CANCELLED,LQ_STALE);return 0;}
    c->poll_at=now-250u;
    return 1;
}
int lqc_copy_at_edge(const lqc *c,int direction){
    if(!c || (direction!=1 && direction!=-1) || !c->prefer_copy || c->dynamic ||
       !c->index || c->index>c->plan.n || c->copy_back>c->index-1 ||
       !c->window_count || c->window_first>c->plan.n ||
       c->window_count>c->plan.n-c->window_first)return 0;
    size_t at=c->index-1-c->copy_back;
    size_t end=c->window_first+c->window_count;
    if(at<c->window_first || at>=end)return 0;
    /* A guarded Single frame makes the current row the playback edge
     * even when the obsolete native list still contains more rows. */
    if(c->isolated_end && c->copy_dirty && !c->copy_back)return 1;
    return direction<0 ? at==c->window_first : at+1==end;
}
int lqc_copy_next(lqc *c,unsigned now,int (*send_next)(void *,const lqc_sample *,unsigned *)){
    if(!c || !send_next || !c->held || c->preview || c->dynamic ||
       (c->copy_dirty && !c->copy_back) ||
       (c->status!=LQC_PLAYING && c->status!=LQC_TAIL_WAIT) ||
       (!c->copy_back && (c->index>=c->plan.n || c->index>=c->window_first+c->window_count)))return 0;
    lqc_sample current;
    if(!observe(c,&current)){stop(c,LQC_CANCELLED,LQ_ERROR);return 0;}
    rebase_soft(c,&current);
    if(!window_identity(c,&current) || !next_anchor(&current))return 0;
    unsigned after;
    if(!send_next(c->ctx,&current,&after) || after!=current.e.transport+1u){
        stop(c,LQC_CANCELLED,LQ_STALE);return 0;
    }
    c->ack.transport=after;c->copy_nav=0;
    if(!arm_next(c,now)){stop(c,LQC_CANCELLED,LQ_STALE);return 0;}
    c->poll_at=now-250u;
    return 1;
}
static int apply_ack(lqc *c,const lqc_sample *s,unsigned now){
    if(c->follow && c->index>0 && s->mode!=0)return fail(c,LQC_CANCELLED,LQ_STALE,"Mode changed");
    /* A verified row can remain paused for hours without a timeout or
     * any SQLite work. Resume starts a fresh progress window. An unknown
     * or STOP report cannot suspend an unconfirmed dispatch. */
    if(c->ack_suspended && !ack_current(c,s)){
        if(usable(s))return stop(c,LQC_CANCELLED,LQ_STALE);
        if(now-c->ack.at>=LQB_ACK_MS)return fail(c,LQC_TIMEOUT,LQ_STALE,c->ack_wait);
        return c->status;
    }
    if(ack_current(c,s) && s->paused){
        c->ack_suspended=1;c->ack.at=now;c->ack.sampled=0;
        return c->status;
    }
    if(c->ack_suspended){
        c->ack_suspended=0;c->ack.at=now;c->ack.sampled=0;
    }
    int rc=lqb_ack_poll(&c->ack,&s->e,now);
    if(rc==LQB_WAIT && ack_current(c,s) && s->paused){
        c->ack_suspended=1;c->ack.at=now;
    }
    if(rc==LQB_STARTED){
        c->wire_state=LQC_WIRE_STARTED;
        if(c->prefer_copy && !c->dynamic && (c->copy_nav || c->copy_back)){
            c->copy_nav=0;
            if(c->copy_target_back>=0){
                c->copy_back=(size_t)c->copy_target_back;
                c->history_cursor=c->history_count-1-c->copy_back;
                c->last_token=c->ack.token;c->last_seq=c->ack.last_seq;
                c->error=LQ_OK;
                return c->status=c->copy_back?LQC_PLAYING:
                    c->index==c->window_first+c->window_count?LQC_WINDOW_WAIT:
                    c->index>=c->view.n?LQC_TAIL_WAIT:LQC_PLAYING;
            }
        }
        if(c->replay_active){
            c->history_cursor=c->replay_target;c->replay_pending=0;
            c->last_token=c->ack.token;c->last_seq=c->ack.last_seq;
            c->status=LQC_WINDOW_WAIT;c->error=LQ_OK;return c->status;
        }
        if(c->index>=c->view.n)return finish_persist(c,LQ_OK); /* original tail: no DB deletion */
        c->status=LQC_SAVING;return c->status;
    }
    if(rc==LQB_TIMEOUT)return fail(c,LQC_TIMEOUT,LQ_STALE,c->ack_wait);
    if(rc==LQB_ABORT)return fail(c,LQC_CANCELLED,LQ_STALE,"ACK identity changed");
    return c->status;
}
static int restart_candidate(const lqc *c,const lqc_sample *s){
    return c->wire_state==LQC_WIRE_ACCEPTED && c->require_source_id && c->source_id>0 &&
        s->post_start && s->e.playing && s->e.transport==c->wire_after &&
        s->e.token==c->ack.pre_token && newer(s->e.pos_seq,c->ack.pre_seq) &&
        !strcmp(s->path,c->ack.target.song.path);
}
int lqc_poll_begin(lqc *c,unsigned now){
    if(!c)return LQC_REFUSED;
    int tail_wait=c->track_tail && c->status==LQC_TAIL_WAIT;
    int following=c->follow && c->held && (c->status==LQC_PLAYING || tail_wait ||
        ((c->copy_dirty || c->copy_nav) && c->status==LQC_WINDOW_WAIT));
    if((c->status!=LQC_PENDING && !following) || now-c->poll_at<250u)return c->status;
    c->poll_at=now;
    if(c->copy_dirty && following && !c->copy_back)return lqc_copy_replan_begin(c,0);
    lqc_sample a;
    if(!observe(c,&a))return fail(c,LQC_CANCELLED,LQ_ERROR,"IPC snapshot lost");
    if(following)rebase_soft(c,&a);
    else rebase_pending_soft(c,&a);
    if(!epochs(c,&a))return fail(c,LQC_CANCELLED,LQ_STALE,"Playback epoch changed");
    if(following){
        if(a.mode!=0)return fail(c,LQC_CANCELLED,LQ_STALE,"Mode changed");
        if(!usable(&a))return c->status;
        if(a.e.token==c->last_token){
            if(newer(a.e.pos_seq,c->last_seq) && newer(a.e.pos_seq,a.e.path_seq))c->last_seq=a.e.pos_seq;
            /* A volume-only gesture at the last row must not prevent EOF
             * handback. A genuinely changed token is handled below. */
            if(c->status==LQC_WINDOW_WAIT && !a.e.playing)c->copy_nav=0;
            return c->status; /* no timeout while the current track plays */
        }
        /* History must record actual acknowledged tail occurrences, not
         * infer unheard songs from the materialized order. Keep the cheap
         * final-row-only path for callers that did not enable history. */
        if(tail_wait && !c->history){
            if(a.e.row_id!=c->tail_row)return c->status;
            const lqb_ref *last=&c->plan.rows[c->plan.n-1];
            if(last->manual || last->index>=c->original.n)return stop(c,LQC_CANCELLED,LQ_STALE);
            const lqb_row *row=&c->original.base[last->index];
            if(strcmp(a.path,row->path) || a.e.flags!=row->flags ||
               (a.e.track!=row->track && !(a.e.track==-1 && !a.e.flags)))
                return stop(c,LQC_CANCELLED,LQ_STALE);
            c->index=c->plan.n-1;
        }
        if(!arm_next(c,now))return stop(c,LQC_CANCELLED,LQ_STALE);
    }
    if(c->follow && c->index>0 && a.mode!=0)return fail(c,LQC_CANCELLED,LQ_STALE,"Mode changed");
    if(c->ack_suspended && (!ack_current(c,&a) || a.paused))return apply_ack(c,&a,now);
    if(!c->ack_suspended && a.mode==0 && lqp_ack_duplicate(&c->ack,&a.e,now))return c->status;
    /* post_start is transient (another A2 or a soft epoch clears it).
     * Once the new source and reused identity were proved, re-verify
     * that exact row on the worker for subsequent progress samples. */
    int restart=c->ack.verified_restart && ack_current(c,&a);
    if(usable(&a) && a.mode==0 && (a.e.token!=c->ack.pre_token || restart || restart_candidate(c,&a)) && (a.e.playing || a.paused) &&
       a.e.position_ms>=0 && lq_boundary_fresh(a.e.pos_seq,a.e.path_seq) && (c->ack_suspended || now-c->ack.at<LQB_ACK_MS)){
        c->before=a;c->before.e.path=c->before.path;
        c->verified_row=0;c->verified_wrong=0;c->verified_last_row=0;
        c->status=LQC_VERIFYING;return c->status;
    }
    return apply_ack(c,&a,now);
}
int lqc_poll_worker(lqc *c){
    if(!c || c->status!=LQC_VERIFYING || !c->held)return LQC_REFUSED;
    const lqc_sample *a=&c->before;
    lqb_stock actual={0};
    c->ack_wait="Read stock list";
    if(lqb_capture_wait(c->db,0,a->e.row_id,a->path,&actual,
                        c->stage_fence?LQB_LIVE_WAIT_MS:0)==LQ_OK){
        c->ack_wait="Stock order or track";
        size_t relative=c->index-c->window_first;
        if(c->require_source_id && !lqb_copy_matches(&actual,c->source_id,c->replay_active?1:c->window_count)){
            size_t expected=c->replay_active?1:c->window_count;
            if(actual.n!=expected)
                snprintf(c->projection,sizeof c->projection,"Rows %zu expected %zu",actual.n,expected);
            else if(!actual.sources)
                snprintf(c->projection,sizeof c->projection,"Missing source IDs");
            else{
                for(size_t i=0;i<actual.n;i++){
                    lqb_source src=actual.sources[actual.order[i]];
                    long long id=(long long)c->source_id+i;
                    if(src.id==id && src.type==5)continue;
                    snprintf(c->projection,sizeof c->projection,"POS_ID/type %lld/%lld expected %lld/5",
                             (long long)src.id,(long long)src.type,id);
                    break;
                }
            }
            c->ack_wait=c->projection;
            /* Identical path/row from an old copy is not this dispatch. */
            lqb_stock_free(&actual);return c->status=LQC_VERIFIED;
        }
        if(c->prefer_copy && !c->dynamic && (c->copy_nav || c->copy_back)){
            /* Stock owns the gestures. Bound displacement by the known
             * burst; exact copy verification still excludes skipped
             * unacknowledged manual occurrences. */
            size_t abs=c->window_first+actual.current;
            size_t cur=c->index-1-c->copy_back;
            size_t distance=abs>cur?abs-cur:cur-abs;
            int allowed=abs==cur+1 || (c->copy_nav && distance<=(size_t)c->copy_nav);
            int row=allowed?lqb_verify_segment(&c->plan,&c->view,&c->original,&actual,
                       c->window_first,c->window_count,actual.current):0;
            if(row && abs<c->index && c->index-1-abs<c->history_count){
                size_t back=c->index-1-abs;
                if(!c->ack.row){
                    c->copy_target_back=(int)back;
                    c->ack.target=*lqc_history_at(c,c->history_count-1-back);
                }
                if(c->copy_target_back==(int)back)c->verified_row=row;
            }else if(row && abs==c->index && !c->copy_dirty && c->copy_target_back==-1)
                c->verified_row=row;
            c->verified_wrong=!c->verified_row &&
                lqb_verify_segment(&c->plan,&c->view,&c->original,&actual,
                    c->window_first,c->window_count,actual.current)==a->e.row_id;
            if(c->track_tail && c->verified_row && actual.n)
                c->verified_last_row=actual.base[actual.order[actual.n-1]].id;
            lqb_stock_free(&actual);return c->status=LQC_VERIFIED;
        }
        if(c->replay_active)c->verified_row=replay_verify(c,c->replay_target,&actual);
        else c->verified_row=lqb_verify_segment(&c->plan,&c->view,&c->original,&actual,c->window_first,c->window_count,relative);
        if(c->track_tail && c->verified_row && actual.n)
            c->verified_last_row=actual.base[actual.order[actual.n-1]].id;
        c->verified_wrong=!c->replay_active && c->follow && actual.current!=relative &&
            lqb_verify_segment(&c->plan,&c->view,&c->original,&actual,c->window_first,c->window_count,actual.current)==a->e.row_id;
    }
    lqb_stock_free(&actual);
    c->status=LQC_VERIFIED;return c->status;
}
int lqc_poll_finish(lqc *c,unsigned now){
    if(!c || c->status!=LQC_VERIFIED || !c->held)return LQC_REFUSED;
    lqc_sample fresh;
    if(!observe(c,&fresh))return fail(c,LQC_CANCELLED,LQ_ERROR,"IPC snapshot lost");
    unsigned keys=c->verification_keys;c->verification_keys=0;
    if(keys&&lqc_pending_copy_keys(c,&fresh,keys,now))return c->status;
    if(rebase_pending_soft(c,&fresh))c->before.e.transport=fresh.e.transport;
    if(!epochs(c,&fresh))return fail(c,LQC_CANCELLED,LQ_STALE,"Epoch changed during ACK");
    if(same(&c->before,&fresh) && fresh.mode==0){
        /* A worker verified the earlier identity. Never apply that proof
         * to a reset path epoch, regressed report or contradictory replay. */
        if(!next_same(&c->before,&fresh) ||
           (fresh.e.pos_seq==c->before.e.pos_seq && fresh.e.position_ms!=c->before.e.position_ms))
            return fail(c,LQC_CANCELLED,LQ_STALE,"IPC position changed");
        if(c->verified_wrong)return fail(c,LQC_CANCELLED,LQ_STALE,"Wrong list position");
        if(c->verified_row==fresh.e.row_id){
            /* The matching new source projection is essential. A recent
             * playing report by itself could still be the old occurrence. */
            if(restart_candidate(c,&c->before) && restart_candidate(c,&fresh))
                c->ack.verified_restart=1;
            c->ack_wait="Track progress";
            fresh.e.verified_row=c->verified_row;
            if(c->track_tail)c->tail_row=c->verified_last_row;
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
    if(c->status!=LQC_PENDING && c->status!=LQC_PLAYING && c->status!=LQC_TAIL_WAIT)return c->status;
    int state=lqc_poll_begin(c,now);
    if(state==LQC_VERIFYING){lqc_poll_worker(c);state=lqc_poll_finish(c,now);}
    if(state==LQC_SAVING){lqc_save_worker(c);state=lqc_save_finish(c);}
    return state;
}
int lqc_retry_save(lqc *c){
    if(!c || c->status!=LQC_SAVE_FAILED || c->ack.result!=LQB_STARTED || c->index>=c->view.n)return LQC_REFUSED;
    /* A lost lease cannot be reacquired by persistence retry. No dispatch or
     * automatic follow is resumed, even if the durable delete succeeds. */
    c->follow=0;return finish_persist(c,lq_confirm_item(c->queue,c->ack.revision,&c->ack.target));
}
void lqc_cancel(lqc *c){
    if(!c || !c->held)return;
    if(c->status==LQC_SAVED)lqc_save_finish(c);
    if(c->held)stop(c,LQC_CANCELLED,LQ_STALE);
}
void lqc_destroy(lqc *c){if(c){if(c->held)lqc_cancel(c);lqc_close_owned(c);lq_view_free(&c->view);lqb_stock_free(&c->original);lqb_plan_free(&c->plan);free(c->history);memset(c,0,sizeof *c);}}
