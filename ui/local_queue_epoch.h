/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_EPOCH_H
#define DISKOS_LOCAL_QUEUE_EPOCH_H
#include <stdatomic.h>
#include <string.h>
/* Independent from the historical recovery epoch: mode changes, output
 * departures, automatic transport, and observed physical presses also
 * invalidate queue intent. Writers serialize under the existing TX lock.
 * Readers may use a relaxed hint for shadow observation; admission must
 * compare under the TX lock, then send under that same lock. */
typedef struct { atomic_uint value; } lqe_epoch;
#define LQE_INIT { ATOMIC_VAR_INIT(0) }
static inline unsigned lqe_read(const lqe_epoch *e){
    return atomic_load_explicit(&e->value,memory_order_relaxed);
}
static inline void lqe_bump(lqe_epoch *e){
    (void)atomic_fetch_add_explicit(&e->value,1u,memory_order_relaxed);
}
static inline int lqe_frame(const char *f){
    if(!f)return 0;
    return !strncmp(f,"0100",4) || !strncmp(f,"0102",4) ||
           !strncmp(f,"0103",4) || !strncmp(f,"0201",4) ||
           !strncmp(f,"0666",4) || !strncmp(f,"0657",4) ||
           !strncmp(f,"0642",4) || !strncmp(f,"06b3",4) ||
           !strncmp(f,"0806",4) || !strncmp(f,"0687",4) ||
           !strncmp(f,"0820",4) || !strncmp(f,"0821",4) || !strncmp(f,"0822",4);
}
/* Only same-track intent may be rebased AFTER durable acknowledgement.
 * Exact play/pause or seek frame, never list/mode/source/Next/Previous. */
static inline int lqe_soft_frame(const char *f){
    return f && (!strcmp(f,"0201000C0000") ||
        (!strncmp(f,"01030010",8) && strlen(f)==16 && strspn(f+8,"0123456789abcdefABCDEF")==8));
}
/* Existing V2.57 kernel gesture codes used by the volume relay. With
 * mixed or unknown stock assignments, a gesture might switch tracks.
 * Do not guess which gesture class is mapped to which setting, or send
 * a second command: the stock player also receives the original event. */
static inline int lqe_key_may_navigate(unsigned type,unsigned code,int value,
                                       int single,int double_press,int long_press){
    if(type!=1 || (value!=1 && value!=2))return 0;
    if(single==1 && double_press==1 && long_press==1)return 0;
    return code==251 || code==252 || code==263 || code==262 || code==266 || code==267;
}
static inline void lqe_note_external(lqe_epoch *hard,lqe_epoch *soft,int same_track){
    lqe_bump(hard);
    if(same_track)lqe_bump(soft);
}
static inline void lqe_note_frame(lqe_epoch *e,const char *f){
    if(lqe_frame(f))lqe_bump(e);
}
#endif
