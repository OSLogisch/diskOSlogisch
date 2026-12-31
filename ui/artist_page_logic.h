/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_ARTIST_PAGE_LOGIC_H
#define DISKOS_ARTIST_PAGE_LOGIC_H
#include "musicdb.h"
#include <string.h>
#include <stdlib.h>
/* Sort a temporary album-sized ID index, not the library. Preserve the
 * stock plan's exact order while finding each cached song in one pass. */
typedef struct {int id,pos;} ap_song_slot;
static inline int ap_song_slot_cmp(const void *a,const void *b){
    int x=((const ap_song_slot*)a)->id,y=((const ap_song_slot*)b)->id;
    return (x>y)-(x<y);
}
static inline int ap_song_slot_find(const ap_song_slot *slots,int n,int id){
    ap_song_slot key={.id=id};
    const ap_song_slot *found=bsearch(&key,slots,(size_t)n,sizeof *slots,ap_song_slot_cmp);
    return found?found->pos:-1;
}
static inline int ap_key_cmp(const void *a,const void *b){
    const mdb_album_key_t *x=a,*y=b;int c=x->owner_null-y->owner_null;
    if(!c)c=strcmp(x->owner,y->owner);
    if(!c)c=strcmp(x->album,y->album);
    return c?c:strcmp(x->folder,y->folder);
}
static inline int ap_step(int cur,int count,int delta){
    if(count<=0 || cur<0 || cur>=count)return 0;
    if(delta>count-1-cur)return count-1;
    if(delta<-cur)return 0;
    return cur+delta;
}
/* Project a short glide from the latest drag velocity in pixels per 100 ms.
 * Touch input can skip at most three releases in one gesture. */
static inline int ap_fling_steps(int dx,int velocity){
    int direction=dx<0?-1:1;
    int distance=dx*direction;
    int glide=velocity*direction;
    if(glide>0)distance+=glide*2;
    int steps=1+distance/110;
    return direction*(steps>3?3:steps);
}
enum { AP_NO_ACTION, AP_BACK, AP_FORWARD, AP_OPEN };
static inline int ap_release_action(int dx,int dy,int x){
    int ax=dx<0?-dx:dx,ay=dy<0?-dy:dy;
    if(ax>30 && ax>ay*2)return dx<0?AP_FORWARD:AP_BACK;
    if(ax>14 || ay>14 || x<0 || x>=286)return AP_NO_ACTION;
    if(x<91)return AP_BACK;
    if(x>195)return AP_FORWARD;
    return AP_OPEN;
}
#endif
