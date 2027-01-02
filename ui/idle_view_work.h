/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_IDLE_VIEW_WORK_H
#define DISKOS_IDLE_VIEW_WORK_H
#include <stdint.h>
static inline int view_work_on(int lit,int current,int wanted){
    return lit && current==wanted;
}
static inline int qs_repaint_needed(int valid,int prior,int on,uint32_t prior_accent,uint32_t accent){
    return !valid || prior!=on || prior_accent!=accent;
}
static inline int weather_work_needed(int on,int inflight,int ready,int skipped,int asked){
    return on || inflight || ready || skipped || asked;
}
/* Keep the existing request/backoff deadline. Wifi and worker completion
 * explicitly wake the owner; a bounded 30/60s fallback keeps a missed
 * notification from trapping an async status or a reconnect indefinitely. */
static inline uint32_t weather_idle_delay(uint32_t interval,uint32_t elapsed,int net,int held,int inflight,int pending){
    if(held || inflight)return 30000;
    if(net<0)return 1000;
    if(pending || elapsed>=interval)return 100;
    uint32_t rest=interval-elapsed;
    return rest>60000?60000:rest<100?100:rest;
}
#endif
