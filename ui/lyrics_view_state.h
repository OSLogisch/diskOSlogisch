/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LYRICS_VIEW_STATE_H
#define DISKOS_LYRICS_VIEW_STATE_H
#include <stdint.h>
#include <limits.h>
/* Local provisional metadata gaps are not a stop. Remote display state
 * owns its own have_track flag rather than the local IPC confirmation. */
/* IPC clears player_confirmed on stop, but its nonzero playback token
 * survives and changes at the boundary. Before the first identity the
 * existing database fallback remains available. */
static inline int ly_view_idle(int local,int have,int known_identity,int provisional,int unavailable){
    return !have && (!local || unavailable || (known_identity && !provisional));
}
/* A worker from a previous request must never change the idle screen or
 * advertise its online stage as the new track's fetch. */
static inline int ly_view_worker_current(int idle,unsigned request,unsigned worker){
    return !idle && request==worker;
}
/* Extrapolate for at most 1500ms of PLAYING time after a real position
 * report. Pause freezes the estimate; the paused interval never accrues.
 * Identity changes reset even if raw position and sequence are reused. */
typedef struct {
    uint64_t token;
    unsigned generation,seq;
    int source,valid,playing;
    long base;
    uint32_t tick,extra;
} ly_clock;
static inline long ly_clock_step(ly_clock *c,int source,uint64_t token,
    unsigned generation,unsigned seq,long pos,uint32_t now,int playing){
    if(pos<0)pos=0;
    if(!c->valid || source!=c->source || token!=c->token ||
       generation!=c->generation || seq!=c->seq || pos!=c->base){
        *c=(ly_clock){.token=token,.generation=generation,.seq=seq,
            .source=source,.valid=1,.playing=!!playing,.base=pos,.tick=now};
    }else{
        uint32_t elapsed=now-c->tick;
        if(c->playing){
            uint32_t room=1500u-c->extra;
            c->extra+=elapsed<room?elapsed:room;
        }
        c->tick=now;c->playing=!!playing;
    }
    return c->base>LONG_MAX-(long)c->extra?LONG_MAX:c->base+(long)c->extra;
}
#endif
