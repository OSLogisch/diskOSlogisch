/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_BRIDGE_H
#define DISKOS_LOCAL_QUEUE_BRIDGE_H
#include "local_queue.h"
#define LQB_STOCK_LIMIT 4096
#define LQB_ACK_MS 15000u
/* Read-only copy of the stock queue in one SQLite transaction. order contains
 * indices into base, in the actual play order (including shuffle). */
typedef struct { int id, track, flags; char *path; } lqb_row;
/* V2.57 copies CUSTOM_PLAYLIST.ID to POS_ID, separately from the
 * active row's ID. Older schemas may not publish these columns. */
typedef struct { int64_t id,type; } lqb_source;
typedef struct { size_t n, current; lqb_row *base; size_t *order; lqb_source *sources; } lqb_stock;
static inline int lqb_copy_matches(const lqb_stock *s,int source_id,size_t count){
    if(!s || !s->sources || !s->order || source_id<=0 || !count || s->n!=count)return 0;
    for(size_t i=0;i<count;i++){
        size_t row=s->order[i];
        if(row>=s->n || s->sources[row].id!=(int64_t)source_id+(int64_t)i || s->sources[row].type!=5)return 0;
    }
    return 1;
}
static inline int lqb_copy_is(const lqb_stock *s,int source_id){
    return lqb_copy_matches(s,source_id,1);
}
int lqb_capture(const char *db,int shuffle,int current_id,const char *path,lqb_stock *out);
/* Only on the background live worker: bounded wait for a stock DB write.
 * The owner must still revalidate playback after returning. */
#define LQB_LIVE_WAIT_MS 300
int lqb_capture_wait(const char *db,int shuffle,int current_id,const char *path,lqb_stock *out,int wait_ms);
void lqb_stock_free(lqb_stock *s);
/* References, not deduplicated song IDs. Keep both input snapshots alive. */
typedef struct { int manual; size_t index; int64_t occurrence; } lqb_ref;
typedef struct { size_t n; int64_t revision; lqb_ref *rows; } lqb_plan;
int lqb_make_plan(const lq_view *q,const lqb_stock *s,int include_current,lqb_plan *out);
void lqb_plan_free(lqb_plan *p);
#define LQB_TAIL_PREVIEW 100u
typedef struct { int id,dur_ms; char title[LQ_TEXT],artist[LQ_TEXT]; } lqb_tail_row;
/* Bounded, display-only original suffix. Never use these rows as stock
 * jump targets after a copy. Metadata is optional and identity-checked. */
size_t lqb_tail_remaining(const lqb_plan *plan,size_t next);
size_t lqb_tail_preview(const char *db,const lqb_stock *original,const lqb_plan *plan,
                       lqb_tail_row *out,size_t cap);
/* Replace the unplayed manual suffix with the latest durable queue, keeping
 * only original rows that have not been acknowledged. An empty result is
 * valid (nothing left to play). Old and new plans have separate ownership. */
int lqb_replan_suffix(const lq_view *q,const lqb_stock *original,
                      const lqb_plan *old,size_t next,lqb_plan *out);
/* Verify the entire sequential materialized list, not just its first path.
 * Returns the verified first row ID or 0 if the player reordered/deduplicated. */
int lqb_verify_plan(const lqb_plan *p,const lq_view *q,const lqb_stock *original,const lqb_stock *actual);
/* Verify one contiguous window of the immutable logical plan. first is the
 * absolute plan offset; index is the relative player row within that window.
 * The original snapshot stays alive even after LIST_SONG_0 is replaced. */
int lqb_verify_segment(const lqb_plan *p,const lq_view *q,const lqb_stock *original,const lqb_stock *actual,
                       size_t first,size_t count,size_t index);
/* Full materialized-list verification at any exact occurrence. */
int lqb_verify_at(const lqb_plan *p,const lq_view *q,const lqb_stock *original,const lqb_stock *actual,size_t index);
enum { LQB_WAIT=0,LQB_STARTED=1,LQB_ABORT=-1,LQB_TIMEOUT=-2 };
typedef struct {
    unsigned generation, transport, pos_seq, path_seq;
    uint64_t token, library, media;
    int local, confirmed, provisional, playing, row_id, verified_row;
    const char *path;
    int track, flags;
    long position_ms;
} lqb_observation;
typedef struct {
    lq_item target;
    int64_t revision;
    unsigned generation, transport, pre_seq, last_seq, at, sample_at;
    uint64_t pre_token, token, library, media;
    int row, sampled, result;
    int verified_restart; /* same token, newly identified type-5 copy */
    long position;
} lqb_ack;
/* Transport epoch must be the epoch AFTER the accepted send, while token and
 * pre_seq are the pre-send evidence. verified_row is supplied only after a
 * fresh full-plan comparison tied to the observation's epochs. */
int lqb_ack_arm(lqb_ack *a,const lq_view *q,const lqb_observation *before,unsigned transport_after,unsigned now);
int lqb_ack_poll(lqb_ack *a,const lqb_observation *o,unsigned now);
#endif
