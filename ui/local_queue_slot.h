/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_SLOT_H
#define DISKOS_LOCAL_QUEUE_SLOT_H
#include "local_queue_bridge.h"
#define LQS_UNSUPPORTED (-5)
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
#endif
