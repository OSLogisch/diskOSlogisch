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
#endif
