/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_LIVE_H
#define DISKOS_LOCAL_QUEUE_LIVE_H
#include "local_queue_controller.h"
#include "local_queue_timing.h"
#include <string.h>
typedef struct {
    unsigned generation,transport,pos_seq,path_seq,soft_epoch;
    int soft_valid;
    uint64_t token,library,media;
    int mode,row_id,flags,playing,track,paused;
    long position_ms,duration_ms;
    char path[LQ_PATH];
} lql_anchor;
/* Main-thread local admission, no transport send. */
int ui_queue_live_anchor(lql_anchor *out);
/* Shadow-only mode hint, never use to authorize a player command. */
int ui_queue_watch_anchor(lql_anchor *out);
/* A missing track after a send is a bounded ACK wait, not an identity. */
int ui_queue_follow_sample(lqc_sample *out);
/* Owner-thread boundary for the eventual qualified reserved-slot adapter.
 * Sequential mode only, no mode or preference change, no UI caller yet. */
/* Explicit user opt-in, not a device qualification. Default off.
 * Copy follows Disco's device-tested copy assumption; editable is the
 * separate single-row experiment. Neither is a proven reader lease. */
enum { LQL_EXPERIMENT_OFF=0,LQL_EXPERIMENT_COPY=1,LQL_EXPERIMENT_EDITABLE=2 };
static inline int lql_experiment_parse(const char *s,size_t n){
    if(s && n==5 && !memcmp(s,"copy\n",5))return LQL_EXPERIMENT_COPY;
    if(s && n==9 && !memcmp(s,"editable\n",9))return LQL_EXPERIMENT_EDITABLE;
    return LQL_EXPERIMENT_OFF;
}
/* An explicit setting always takes precedence over a developer startup
 * marker, including Off. A malformed saved value fails closed. */
static inline int lql_saved_mode(const char *saved){
    if(!saved)return -1;
    if(saved[0]>='0'&&saved[0]<='2'&&!saved[1])return saved[0]-'0';
    return -2;
}
static inline int lql_start_mode(int firmware,int saved,int marker){
    if(firmware!=257)return LQL_EXPERIMENT_OFF;
    if(saved>=LQL_EXPERIMENT_OFF&&saved<=LQL_EXPERIMENT_EDITABLE)return saved;
    if(saved==-1&&marker>=LQL_EXPERIMENT_OFF&&marker<=LQL_EXPERIMENT_EDITABLE)return marker;
    return LQL_EXPERIMENT_OFF;
}
int ui_queue_experiment_mode(void);
/* Owner-only; the UI must reject changes while a slot/session is owned. */
int ui_queue_set_experiment_mode(int mode);
int ui_queue_slot_qualified(void);
/* Experiment only: an acknowledged copy can be retired under the same
 * assumption as Disco. The owner separately quarantines ambiguous sends. */
int ui_queue_slot_released(unsigned ticket,uint64_t attempt);
/* Editable experiment requires an exact retained raw stopped report
 * at EOF or playing report for explicit navigation, not just a timer. */
int ui_queue_dynamic_qualified(void);
int ui_queue_window_qualified(unsigned ticket,uint64_t attempt,const lqc_sample *sample,int intent);
int ui_queue_boundary_mode(const lql_anchor *guard,int single,unsigned *after);
int ui_queue_single_active(void);
int ui_queue_live_send_end(const lqc_sample *sample,unsigned ticket,uint64_t attempt,unsigned *after,int intent,int single);
int ui_queue_restore_mode_end(const lqc_sample *sample,unsigned ticket,uint64_t attempt,int intent);
int ui_queue_live_send(const lql_anchor *guard,unsigned slot_ticket,unsigned *after);
int ui_queue_live_send_next(const lql_anchor *guard,unsigned slot_ticket,unsigned *after);
/* Explicitly separate mode-changing entry, still behind the closed gate. */
int ui_queue_live_send_mode(const lql_anchor *guard,unsigned slot_ticket,unsigned *after,int explicit_next,int single);
static inline int lql_position_fresh(unsigned pos,unsigned path){
    return pos!=0 && pos!=path && (unsigned)(pos-path)<0x80000000u;
}
/* Ordinary files use row/path identity. Image subtracks additionally
 * require a positive stock track field, verified against the copied row. */
static inline int lql_track_known(const lql_anchor *a){
    return !a->flags||a->track>0;
}
static inline int lql_sample(const lql_anchor *a,lqc_sample *out){
    if(!out)return 0;
    memset(out,0,sizeof *out);
    if(!a || !lql_track_known(a) || a->mode<0 || a->mode>1 || a->row_id<=0 ||
       !a->path[0] || !memchr(a->path,0,sizeof a->path) ||
       !lql_position_fresh(a->pos_seq,a->path_seq))return 0;
    out->e=(lqb_observation){.generation=a->generation,.transport=a->transport,
        .pos_seq=a->pos_seq,.path_seq=a->path_seq,.token=a->token,.library=a->library,.media=a->media,
        .local=1,.confirmed=1,.playing=a->playing,.row_id=a->row_id,.track=a->flags?a->track:-1,.flags=a->flags,.position_ms=a->position_ms};
    memcpy(out->path,a->path,strlen(a->path)+1);out->e.path=out->path;
    out->mode=a->mode;out->duration_ms=a->duration_ms;
    out->soft_epoch=a->soft_epoch;out->soft_valid=a->soft_valid;out->paused=a->paused;return 1;
}
/* Incomplete reports retain only epochs. No path or row can be verified
 * and no queue occurrence can be consumed on the basis of this sample. */
static inline void lql_gap(const lql_anchor *a,lqc_sample *out){
    memset(out,0,sizeof *out);
    out->e=(lqb_observation){.generation=a->generation,.transport=a->transport,
        .library=a->library,.media=a->media,.token=a->token,.local=1};
    out->mode=a->mode;out->e.path=out->path;
    out->soft_epoch=a->soft_epoch;out->soft_valid=a->soft_valid;
}
static inline int lql_same(const lql_anchor *a,const lql_anchor *b){
    if(!a || !b || a->row_id<=0 || b->row_id<=0 || !a->path[0] || !b->path[0] ||
       !memchr(a->path,0,sizeof a->path) || !memchr(b->path,0,sizeof b->path))return 0;
    return a->generation==b->generation && a->transport==b->transport &&
       a->token==b->token && a->library==b->library && a->media==b->media &&
       a->mode==b->mode && a->row_id==b->row_id && a->flags==b->flags && (!a->flags||a->track==b->track) &&
       !strcmp(a->path,b->path);
}
/* Owner-side revalidation of an explicit Next anchor before entering the
 * atomic IPC boundary. Image subtrack identity must still match. */
static inline int lql_dispatch_current(const lql_anchor *requested,const lql_anchor *fresh,int explicit_next){
    return lql_same(requested,fresh) && requested->playing && fresh->playing &&
        lql_track_known(requested) && (requested->mode==0 || requested->mode==1) &&
        lql_position_fresh(requested->pos_seq,requested->path_seq) &&
        lql_position_fresh(fresh->pos_seq,fresh->path_seq) &&
        requested->path_seq==fresh->path_seq &&
        (fresh->pos_seq==requested->pos_seq || lql_position_fresh(fresh->pos_seq,requested->pos_seq)) &&
        lq_dispatch_position(explicit_next,1,fresh->position_ms,fresh->duration_ms);
}
static inline int lql_next_current(const lql_anchor *requested,const lql_anchor *fresh){
    return requested && requested->mode==0 && lql_dispatch_current(requested,fresh,1);
}
#endif
