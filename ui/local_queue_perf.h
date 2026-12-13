/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_PERF_H
#define DISKOS_LOCAL_QUEUE_PERF_H
#include "local_queue_bridge.h"
#include "local_queue_timing.h"
#include <string.h>
/* The UI already wakes for IPC and its legacy brightness deadline. Never
 * request another periodic wake just to read the same player report. */
typedef struct { unsigned generation,seq,transport; int playing,valid; } lqp_report;
static inline int lqp_report_changed(lqp_report *r,unsigned generation,unsigned seq,unsigned transport,int playing){
    if(r->valid && r->generation==generation && r->seq==seq && r->transport==transport && r->playing==playing)return 0;
    *r=(lqp_report){generation,seq,transport,playing,1};return 1;
}
/* A failed saved-queue load must not keep waking the player. Preview is
 * retried on explicit open, live admission retains a bounded slow retry.
 * Visible editor failures can recover sooner. Unsigned subtraction also
 * handles the 32-bit LVGL tick wrap. */
static inline int lqp_load_due(int attempted,unsigned now,unsigned at,int visible,int live_enabled){
    return !attempted || (visible?now-at>=5000u:live_enabled && now-at>=30000u);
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
/* The revision alone cannot detect a database replaced by a restored copy.
 * Compare complete validated views, excluding padding and unused string bytes. */
static inline int lqp_view_equal(const lq_view *a,const lq_view *b){
    if(a->revision!=b->revision || a->n!=b->n || (a->n && (!a->items || !b->items)))return 0;
    for(size_t i=0;i<a->n;i++){
        const lq_item *x=&a->items[i],*y=&b->items[i];
        if(x->occurrence!=y->occurrence || x->song.track!=y->song.track || x->song.flags!=y->song.flags ||
           x->song.dur_ms!=y->song.dur_ms || strcmp(x->song.path,y->song.path) ||
           strcmp(x->song.title,y->song.title) || strcmp(x->song.artist,y->song.artist))return 0;
    }
    return 1;
}
/* Bind displayed rows to an owner-published view, not a bare index or
 * database revision (which can be reused by a restored database). */
typedef struct { uint64_t publication; size_t index; int64_t occurrence; } lqp_row_key;
static inline int lqp_row_current(const lqp_row_key *key,uint64_t publication,const lq_view *v){
    return key && key->publication==publication && v && v->items &&
        key->index<v->n && v->items[key->index].occurrence==key->occurrence;
}
/* Keep the saved-only and unsupported-mode UI honest about playback. */
static inline int lqp_queue_mode_supported(int mode){return mode==0 || mode==1;}
static inline const char *lqp_queue_caption(int ready,size_t n,int enabled,int live,int history,int mode){
    if(!ready)return "Queue unavailable - retry";
    if(!enabled)return "Saved only - playback off";
    if(!n)return "No manual songs queued";
    if(live)return history?"After playback history":"Manual songs play first";
    if(!lqp_queue_mode_supported(mode))return "Waiting for Order or Shuffle";
    return "Manual songs play next";
}
/* Small screen pages: clamp after removal, focus a moved occurrence, and
 * never create an empty trailing page. */
#define LQP_EDITOR_PAGE 3u
static inline size_t lqp_page_clamp(size_t page,size_t n){
    size_t last=n?(n-1)/LQP_EDITOR_PAGE:0;
    return page>last?last:page;
}
static inline size_t lqp_page_for(size_t index,size_t n){
    return lqp_page_clamp(index/LQP_EDITOR_PAGE,n);
}
/* Page-local drag reorder: cross a neighbouring row's centre, not a
 * fixed height (themes and text may change it). Only the moving row changes
 * position; no wrapping, no out-of-page destination, no scroll timer. */
static inline size_t lqp_drag_target(const int *centres,size_t n,size_t current,int y){
    if(!centres || !n || current>=n)return current;
    size_t to=current;
    while(to>0 && y<centres[to-1])to--;
    while(to+1<n && y>centres[to+1])to++;
    return to;
}
/* A display total uses 64-bit arithmetic on the 32-bit target. Unknown
 * durations are reported separately instead of pretending they are zero. */
static inline uint64_t lqp_duration(const lq_view *v,size_t *unknown){
    uint64_t total=0;size_t missing=0;
    if(v && v->items)for(size_t i=0;i<v->n;i++){
        int ms=v->items[i].song.dur_ms;
        if(ms>0)total+=(uint64_t)ms;else missing++;
    }
    if(unknown)*unknown=missing;
    return total;
}
/* Skip only positively identified middle-of-track reports. Unknown duration,
 * metadata gaps and the entire boundary windows still reach the watcher. */
static inline int lqp_midtrack(int have,int confirmed,int provisional,unsigned pos_seq,unsigned path_seq,long pos,long dur){
    return have && confirmed && !provisional && pos_seq && pos_seq!=path_seq &&
        (unsigned)(pos_seq-path_seq)<0x80000000u && pos>LQ_BOUNDARY_START_MS &&
        dur>pos && dur-pos>LQ_BOUNDARY_END_MS;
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
        o->path && !strcmp(o->path,a->target.song.path) && (o->track==a->target.song.track || (o->track==-1 && !o->flags)) && o->flags==a->target.song.flags;
}
#endif
