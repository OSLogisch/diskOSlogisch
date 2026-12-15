/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_SD_GATE_H
#define DISKOS_SERVER_SD_GATE_H
#include <stdint.h>
enum sv_gate_phase { SVG_IDLE, SVG_DRAIN, SVG_LOCK, SVG_READY, SVG_RETURN, SVG_FAILED };
typedef struct { enum sv_gate_phase phase; unsigned gen; uint64_t seq,change,media; uint32_t since,quiet; int quiet_seen; } sv_gate;
typedef struct { unsigned gen; uint64_t seq,change,media; int valid,mode,local,quiet,drained; } sv_evidence;
static inline int svg_same(const sv_gate *s,const sv_evidence *e){
    return e->local&&e->gen==s->gen&&e->media==s->media;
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
/* Only a confirmed return from an explicitly requested, clean SD test
 * may exercise the real scanner. RAM tests and failed handoffs never scan. */
static inline int svg_scan_allowed(const sv_gate *s,int requested,int local,int allowed,int idle,int scan_active,int shutting_down){
    return s->phase==SVG_RETURN&&requested&&local&&allowed&&idle&&!scan_active&&!shutting_down;
}
static inline int svg_locked(const sv_gate *s,const sv_evidence *e){
    return svg_same(s,e)&&e->valid&&e->mode==2&&e->change==s->change&&e->quiet&&e->drained;
}
#endif
