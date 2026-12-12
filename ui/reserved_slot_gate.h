/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_RESERVED_SLOT_GATE_H
#define DISKOS_RESERVED_SLOT_GATE_H
#include <stdatomic.h>
/* Even = free, odd = owned. Nonblocking; a stale ticket cannot release a
 * subsequent claim (until the unsigned generation wraps). This serializes
 * diskOS writers, not the independent stock player or transport commands. */
typedef struct { atomic_uint state; } rsg_gate;
#define RSG_INIT { ATOMIC_VAR_INIT(0) }
static inline unsigned rsg_claim(rsg_gate *g){
    unsigned before=atomic_load_explicit(&g->state,memory_order_relaxed);
    if(before&1u)return 0;
    unsigned ticket=before+1u;
    return atomic_compare_exchange_strong_explicit(&g->state,&before,ticket,
        memory_order_acquire,memory_order_relaxed)?ticket:0;
}
static inline int rsg_held(const rsg_gate *g,unsigned ticket){
    return (ticket&1u) && atomic_load_explicit(&g->state,memory_order_acquire)==ticket;
}
static inline int rsg_release(rsg_gate *g,unsigned ticket){
    if(!(ticket&1u))return 0;
    return atomic_compare_exchange_strong_explicit(&g->state,&ticket,ticket+1u,
        memory_order_release,memory_order_relaxed);
}
#endif
