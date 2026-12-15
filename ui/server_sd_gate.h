/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_SD_GATE_H
#define DISKOS_SERVER_SD_GATE_H
#include <stdint.h>
enum sv_gate_phase { SVG_IDLE, SVG_DRAIN, SVG_LOCK, SVG_READY, SVG_RETURN, SVG_FAILED };
typedef struct { enum sv_gate_phase phase; unsigned gen; uint64_t seq,change,media; unsigned long mount; uint32_t since,quiet; int quiet_seen; } sv_gate;
typedef struct { unsigned gen; uint64_t seq,change,media; unsigned long mount; int valid,mode,local,quiet,drained; } sv_evidence;
static inline int svg_same(const sv_gate *s,const sv_evidence *e){
    return e->local&&s->mount&&e->mount==s->mount&&e->gen==s->gen&&e->media==s->media;
}
static inline int svg_expired(const sv_gate *s,uint32_t now){return (uint32_t)(now-s->since)>=8000;}
static inline int svg_fresh(const sv_gate *s,const sv_evidence *e,int mode){
    return svg_same(s,e)&&e->valid&&e->seq>s->seq&&e->mode==mode;
}
static inline int svg_transition(const sv_gate *s,const sv_evidence *e,int mode){
    return svg_fresh(s,e,mode)&&e->change==s->change+UINT64_C(1);
}
static inline int svg_hold(sv_gate *s,int quiet,uint32_t now){
    if(!quiet){s->quiet_seen=0;return 0;}
    if(!s->quiet_seen){s->quiet_seen=1;s->quiet=now;return 0;}
    return (uint32_t)(now-s->quiet)>=300;
}
/* 1 = safe to release, 0 = still draining, -1 = evidence lost.
 * No lock command has been sent in DRAIN. A changed mode is never treated
 * as equivalent even when the stock player returned to mode 8. */
static inline int svg_cancel_drain(const sv_gate *s,const sv_evidence *e,uint32_t now){
    if(!svg_same(s,e)||!e->valid||e->mode!=8||e->change!=s->change)return -1;
    if(e->drained)return 1;
    return svg_expired(s,now)?-1:0;
}
/* Lock request was sent: wait for one fresh mode-2 transition and quiet
 * drain, bounded by the original request deadline. */
static inline int svg_cancel_lock(sv_gate *s,const sv_evidence *e,uint32_t now){
    if(!svg_same(s,e)||svg_expired(s,now)||!e->valid||e->change>s->change+UINT64_C(1)||
       (e->mode!=8&&e->mode!=2))return -1;
    if(!svg_transition(s,e,2)||!e->drained){s->quiet_seen=0;return 0;}
    return svg_hold(s,e->quiet,now)?1:0;
}
/* Only a confirmed return from an explicitly requested, clean SD test
 * may exercise the real scanner. RAM tests and failed handoffs never scan. */
static inline int svg_scan_allowed(const sv_gate *s,int requested,int local,int allowed,int idle,int scan_active,int shutting_down){
    return s->phase==SVG_RETURN&&requested&&local&&allowed&&idle&&!scan_active&&!shutting_down;
}
static inline int svg_locked(const sv_gate *s,const sv_evidence *e){
    return svg_same(s,e)&&e->valid&&e->mode==2&&e->change==s->change&&e->quiet&&e->drained;
}
#endif
