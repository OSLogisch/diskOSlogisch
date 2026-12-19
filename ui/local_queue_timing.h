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
#define LQ_KEY_WINDOW_MS 1500u
/* An unproved stopped report after an explicit track key must not turn
 * into an automatic EOF (which could reverse Previous into Next). */
enum { LQ_KEY_WAIT, LQ_KEY_CLEAR, LQ_KEY_REFUSE };
static inline int lq_key_pending(unsigned age,int same_epoch,int confirmed,int retained_nonstop){
    if(!same_epoch)return LQ_KEY_REFUSE;
    if(age<=LQ_KEY_WINDOW_MS)return LQ_KEY_WAIT;
    return confirmed && retained_nonstop?LQ_KEY_CLEAR:LQ_KEY_REFUSE;
}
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
/* Same-row restart alternative to stock edge STOP. An actual backward
 * position jump on a fresh A103 AFTER the key is required; a retained
 * playing report alone is not a navigation acknowledgement. */
static inline int lq_key_restarted(uint64_t key_ms,uint64_t received_ms,
                                  unsigned before_seq,unsigned seq,long before,long position){
    return key_ms && received_ms>key_ms && received_ms-key_ms<=LQ_KEY_WINDOW_MS &&
        seq && seq!=before_seq && (unsigned)(seq-before_seq)<0x80000000u &&
        before>=250 && position>=0 && position<=1000 && before-position>=200;
}
/* At a materialized edge stock may do nothing. Wait through the key
 * window and require a fresh, plausibly advancing same-row position.
 * No response, pause, rewind or a stale timestamp is not a no-op proof. */
static inline int lq_key_noop(uint64_t key_ms,uint64_t received_ms,
                             unsigned before_seq,unsigned seq,long before,long position){
    if(!key_ms || received_ms<=key_ms || received_ms-key_ms<1000u ||
       received_ms-key_ms>LQ_BOUNDARY_START_MS || !seq || seq==before_seq ||
       (unsigned)(seq-before_seq)>=0x80000000u || before<0 || position<before)return 0;
    unsigned long delta=(unsigned long)(position-before);
    return delta>=200u && delta<=received_ms-key_ms+1000u;
}
#endif
