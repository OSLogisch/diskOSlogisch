/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_TIMING_H
#define DISKOS_LOCAL_QUEUE_TIMING_H
#include <stdint.h>
/* Disco uses 4s for near-end evidence. Allow more metadata latency, but
 * keep actual dispatch early and require enough time left in the new item. */
#define LQ_BOUNDARY_START_MS 2500L
#define LQ_BOUNDARY_END_MS 4000L
#define LQ_BOUNDARY_REMAIN_MS 2000L
#define LQ_BOUNDARY_AGE_MS 5000u
/* Different intents must not share the natural-transition time window:
 * manual Next is valid mid-track, but never on paused or stale evidence.
 * This does not authorize a slot write or certify a natural end. */
static inline int lq_dispatch_position(int explicit_next,int playing,long pos,long dur){
    if(!playing || pos<0 || dur<=pos)return 0;
    return explicit_next?1:pos<=LQ_BOUNDARY_START_MS && dur-pos>LQ_BOUNDARY_REMAIN_MS;
}
/* With evdev monotonic timestamps, a STOP that won the reader race
 * can still be attributed to a recent key. Without that clock require a
 * newer serial than the report seen when the key reached the UI. */
static inline int lq_key_report_after(uint64_t key_ms,uint64_t report_ms,unsigned before,unsigned serial){
    return key_ms ? report_ms>key_ms && report_ms-key_ms<=1500u :
        serial!=before && (unsigned)(serial-before)<0x80000000u;
}
#endif
