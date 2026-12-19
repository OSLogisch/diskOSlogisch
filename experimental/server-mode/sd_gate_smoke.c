/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../../ui/server_sd_gate.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    sv_gate s={.phase=SVG_LOCK,.gen=7,.seq=12,.media=3,.mount=42,.since=100};
    sv_evidence e={.gen=7,.seq=12,.change=5,.media=3,.mount=42,.valid=1,.mode=2,.local=1,.quiet=1,.drained=1};
    assert(!svg_fresh(&s,&e,2));e.seq++;assert(svg_fresh(&s,&e,2));
    assert(!svg_transition(&s,&e,2));s.change=4;assert(svg_transition(&s,&e,2));
    e.change++;assert(!svg_transition(&s,&e,2));e.change--;
    assert(!svg_hold(&s,1,200));assert(!svg_hold(&s,1,499));assert(svg_hold(&s,1,500));
    assert(!svg_hold(&s,0,501));assert(!svg_hold(&s,1,502));
    s.change=e.change;assert(svg_locked(&s,&e));e.change++;assert(!svg_locked(&s,&e));e.change--;
    e.mount=0;assert(!svg_locked(&s,&e));e.mount=43;assert(!svg_locked(&s,&e));e.mount=42;assert(svg_locked(&s,&e));
    e.media++;assert(!svg_locked(&s,&e));e.media--;e.gen++;assert(!svg_same(&s,&e));e.gen--;
    e.drained=0;assert(!svg_locked(&s,&e));e.drained=1;e.local=0;assert(!svg_fresh(&s,&e,2));e.local=1;
    assert(!svg_expired(&s,8099));assert(svg_expired(&s,8100));
    e.mode=8;s.seq=e.seq;assert(!svg_fresh(&s,&e,8));e.seq++;assert(svg_fresh(&s,&e,8));
    assert(!svg_transition(&s,&e,8));e.change++;assert(svg_transition(&s,&e,8));
    s.phase=SVG_RETURN;
    assert(svg_scan_allowed(&s,1,1,1,1,0,0));
    assert(!svg_scan_allowed(&s,0,1,1,1,0,0));
    assert(!svg_scan_allowed(&s,1,0,1,1,0,0));
    assert(!svg_scan_allowed(&s,1,1,0,1,0,0));
    assert(!svg_scan_allowed(&s,1,1,1,0,0,0));
    assert(!svg_scan_allowed(&s,1,1,1,1,1,0));
    assert(!svg_scan_allowed(&s,1,1,1,1,0,1));
    s.phase=SVG_FAILED;assert(!svg_scan_allowed(&s,1,1,1,1,0,0));
    s=(sv_gate){.phase=SVG_DRAIN,.gen=7,.seq=12,.change=4,.media=3,.mount=42,.since=100};
    e=(sv_evidence){.gen=7,.seq=12,.change=4,.media=3,.mount=42,.valid=1,.mode=8,.local=1,.quiet=1,.drained=0};
    assert(svg_cancel_drain(&s,&e,200)==0);
    assert(svg_cancel_drain(&s,&e,8100)==-1);
    e.drained=1;assert(svg_cancel_drain(&s,&e,300)==1);
    e.change++;assert(svg_cancel_drain(&s,&e,300)==-1);e.change--;
    s.phase=SVG_LOCK;assert(svg_cancel_lock(&s,&e,300)==0);
    e.mode=2;e.change++;e.seq++;
    assert(svg_cancel_lock(&s,&e,400)==0);
    assert(svg_cancel_lock(&s,&e,699)==0);
    assert(svg_cancel_lock(&s,&e,700)==1);
    e.change++;assert(svg_cancel_lock(&s,&e,701)==-1);
    svg_scan req={0};s.phase=SVG_RETURN;
    svg_scan_request(&req,&s,1,UINT32_MAX-500);
    assert(svg_scan_step(&req,UINT32_MAX-500,7,3,42,1,1,0,0,0)==SVG_SCAN_WAIT);
    assert(svg_scan_step(&req,498,7,3,42,1,1,1,0,0)==SVG_SCAN_WAIT);
    assert(svg_scan_step(&req,499,7,3,42,1,1,1,0,0)==SVG_SCAN_START);
    assert(svg_scan_step(&req,1499,7,3,42,1,1,1,0,0)==SVG_SCAN_START); /* transient start refused */
    assert(svg_scan_step(&req,2499,7,4,42,1,1,1,0,0)==SVG_SCAN_DROP && !req.kind);
    svg_scan_request(&req,&s,1,0);
    assert(svg_scan_step(&req,60000,7,3,42,1,1,1,0,0)==SVG_SCAN_DROP);
    svg_scan_request(&req,&s,1,0);
    assert(svg_scan_step(&req,1,7,3,42,1,1,1,0,1)==SVG_SCAN_DROP);
    s.phase=SVG_FAILED;svg_scan_request(&req,&s,1,0);assert(!req.kind);
    puts("PASS: generation, mount, fresh source evidence, quiet window, ownership loss and bounded scan retry");
    return 0;
}
