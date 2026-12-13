/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_SLOT_H
#define DISKOS_LOCAL_QUEUE_SLOT_H
#include "local_queue_bridge.h"
#define LQS_UNSUPPORTED (-5)
/* Worker-safe, non-mutating cancellation check. False revokes permission
 * to continue the transaction; it does NOT independently prove idle.
 * The caller must already own the qualified stock-reader lease. */
typedef int (*lqs_fence)(void *);
int lqs_stage_fenced(const char *db,const lq_view *q,const lqb_stock *original,
                     const lqb_plan *p,int shuffle,int head_only,int probe,int slot_idle,
                     lqs_fence fence,void *ctx);
int lqs_stage_segment_fenced(const char *db,const lq_view *q,const lqb_stock *original,
                     const lqb_plan *p,const lqb_stock *guard,int shuffle,size_t first,
                     int probe,int slot_idle,size_t *staged,lqs_fence fence,void *ctx);
/* The exact committed first source ID, with consecutive IDs in plan order.
 * Requires the modern stock identity columns and qualified reader lease. */
int lqs_stage_identified(const char *db,const lq_view *q,const lqb_stock *original,
                         const lqb_plan *p,const lqb_stock *guard,int shuffle,size_t first,size_t count,
                         int slot_idle,int *source_id,lqs_fence fence,void *ctx);
int lqs_stage_one_identified(const char *db,const lq_view *q,const lqb_stock *original,
                            const lqb_plan *p,const lqb_stock *guard,int shuffle,size_t first,
                            int slot_idle,int *source_id,lqs_fence fence,void *ctx);
/* Stage the known type-5, seq-0 reserved slot, never the live player tables.
 * probe=1 always rolls back. A real write requires the caller to hold exclusive
 * ownership of local transport and prove the reserved slot is idle; no UI hook
 * may call this until the device handoff is qualified. head_only is a capability
 * probe for one-occurrence dispatch if the full plan cannot retain its order. */
int lqs_stage(const char *db,const lq_view *q,const lqb_stock *original,
              const lqb_plan *p,int shuffle,int head_only,int probe,int slot_idle);
/* Stage a contiguous suffix window of the original plan. guard is the
 * CURRENT stock snapshot, which differs from original after the first copy.
 * The caller must establish slot-idle proof anew for every non-probe call,
 * verify the previous window and advance its own cursor only after playback.
 * Success reports only the staged prefix length, not the entire suffix.
 * Probe always rolls back; failures never alter the slot. No retry on stale,
 * busy, missing song or IO failure. Never call from an unqualified UI path. */
int lqs_stage_segment(const char *db,const lq_view *q,const lqb_stock *original,const lqb_plan *p,
                      const lqb_stock *guard,int shuffle,size_t first,int probe,int slot_idle,size_t *staged);
/* Explicit user qualification only. Simulate the controller's initial
 * full/manual-prefix strategy and later suffixes using rollback-only
 * transactions against the SAME stock snapshot. Bounded to at most eight
 * successful sections; checked < total is an incomplete check, not an
 * error or a promise that the rest fits. A real end/idle proof remains
 * necessary for every live transition. Caller owns the local writer gate. */
#define LQS_PROBE_WINDOWS 8u
typedef struct { size_t checked,windows,first; } lqs_probe_summary;
int lqs_probe_plan(const char *db,const lq_view *q,const lqb_stock *original,
                   const lqb_plan *p,int shuffle,size_t max_windows,lqs_probe_summary *out);
#endif
