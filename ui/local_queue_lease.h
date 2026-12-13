/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_LEASE_H
#define DISKOS_LOCAL_QUEUE_LEASE_H
#include "reserved_slot_gate.h"
#include "local_queue_controller.h"
/* Owner-only adapter helper. A logical session and the process-local
 * writer claim have DIFFERENT lifetimes. No proof provider is implemented
 * here: an adapter must independently certify stock-idle/consumed state.
 * Keep this object alive across controller destruction. Never reset it
 * to escape quarantine. No polling, time-based release or DB-equality test. */
typedef struct {
    rsg_gate *gate;
    unsigned ticket;
    uint64_t serial;
    int active,attempted,retired;
} lql_lease;
static inline int lql_lease_claim(lql_lease *l,rsg_gate *gate,int qualified_idle){
    if(!l || !gate || !qualified_idle || l->ticket || l->active || l->serial==UINT64_MAX)return 0;
    unsigned ticket=rsg_claim(gate);if(!ticket)return 0;
    l->gate=gate;l->ticket=ticket;l->active=1;l->retired=0;l->attempted=0;return 1;
}
/* Call immediately BEFORE each possible send, even if wire send fails.
 * A new command invalidates every proof for an earlier command. */
static inline int lql_lease_attempt(lql_lease *l,int qualified_idle){
    if(!l || !l->active || !qualified_idle || !l->ticket ||
       !rsg_held(l->gate,l->ticket) || l->serial==UINT64_MAX)return 0;
    l->serial++;l->attempted=1;return 1;
}
static inline int lql_lease_drop(lql_lease *l){
    if(!rsg_release(l->gate,l->ticket))return 0;
    l->ticket=0;l->gate=NULL;l->active=0;l->retired=0;l->attempted=0;return 1;
}
/* No dispatch attempt: no new stock consumer was introduced. Otherwise
 * quarantine the claim, including accepted/ACKed/failed/timeout states. */
static inline int lql_lease_retire(lql_lease *l){
    if(!l || !l->active || !l->ticket || !rsg_held(l->gate,l->ticket))return 0;
    l->active=0;l->retired=1;
    return l->attempted?1:lql_lease_drop(l);
}
/* The caller supplies an INDEPENDENT proof, bound to the exact ticket
 * and last attempt serial. Neither a track ACK nor a boolean inferred
 * from elapsed time is such a proof. Delayed/stale proof cannot release
 * a new session or a later attempt. Only after logical retirement. */
static inline int lql_lease_prove_released(lql_lease *l,unsigned ticket,uint64_t serial,int independently_proven){
    if(!l || !independently_proven || !l->retired || l->active || !l->attempted ||
       !ticket || ticket!=l->ticket || serial!=l->serial)return 0;
    return lql_lease_drop(l);
}
#endif
