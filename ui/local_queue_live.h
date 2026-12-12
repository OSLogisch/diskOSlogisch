/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_LIVE_H
#define DISKOS_LOCAL_QUEUE_LIVE_H
#include "local_queue_bridge.h"
#include <string.h>
typedef struct {
    unsigned generation,transport,pos_seq,path_seq;
    uint64_t token,library,media;
    int mode,row_id,flags,playing;
    long position_ms,duration_ms;
    char path[LQ_PATH];
} lql_anchor;
/* Main-thread local admission, no transport send. */
int ui_queue_live_anchor(lql_anchor *out);
/* Shadow-only mode hint, never use to authorize a player command. */
int ui_queue_watch_anchor(lql_anchor *out);
/* Owner-thread boundary for the eventual qualified reserved-slot adapter.
 * Sequential mode only, no mode or preference change, no UI caller yet. */
int ui_queue_live_send(const lql_anchor *guard,unsigned slot_ticket,unsigned *after);
static inline int lql_position_fresh(unsigned pos,unsigned path){
    return pos!=0 && pos!=path && (unsigned)(pos-path)<0x80000000u;
}
static inline int lql_same(const lql_anchor *a,const lql_anchor *b){
    if(!a || !b || a->row_id<=0 || b->row_id<=0 || !a->path[0] || !b->path[0] ||
       !memchr(a->path,0,sizeof a->path) || !memchr(b->path,0,sizeof b->path))return 0;
    return a->generation==b->generation && a->transport==b->transport &&
       a->token==b->token && a->library==b->library && a->media==b->media &&
       a->mode==b->mode && a->row_id==b->row_id && a->flags==b->flags &&
       !strcmp(a->path,b->path);
}
#endif
