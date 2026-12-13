/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_ARTIST_PAGE_LOGIC_H
#define DISKOS_ARTIST_PAGE_LOGIC_H
#include "musicdb.h"
#include <string.h>
static inline int ap_key_cmp(const void *a,const void *b){
    const mdb_album_key_t *x=a,*y=b;int c=x->owner_null-y->owner_null;
    if(!c)c=strcmp(x->owner,y->owner);
    return c?c:strcmp(x->album,y->album);
}
static inline int ap_step(int cur,int count,int delta){
    if(count<=0 || cur<0 || cur>=count)return 0;
    if(delta<0 && cur>0)return cur-1;
    if(delta>0 && cur<count-1)return cur+1;
    return cur;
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
