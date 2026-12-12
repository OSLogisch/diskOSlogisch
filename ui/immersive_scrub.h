/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOSLOGISCH_IMMERSIVE_SCRUB_H
#define DISKOSLOGISCH_IMMERSIVE_SCRUB_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
/* Match the original Now Playing navigation distance and direction.
 * Reserve the left-edge start for Back rather than circular scrubbing. */
static inline int immersive_back_edge(int x){ return x>=0 && x<64; }
static inline int immersive_back_swipe(int sx,int sy,int x,int y){
    return immersive_back_edge(sx) && x-sx>=95 && x-sx>3*abs(y-sy);
}
static inline int immersive_touch_moved(int sx,int sy,int x,int y){
    return abs(x-sx)>=12 || abs(y-sy)>=12;
}
static inline int immersive_metadata_hit(int x,int y){
    return x>=60 && x<300 && y>=280 && y<360;
}
/* 360px round display; clockwise angles increase. One full turn spans the track. */
static inline int immersive_radius_ok(int x, int y){
    int dx=x-180, dy=y-180;
    return dx*dx+dy*dy >= 45*45;
}
static inline int immersive_angle(int x, int y){
    int a=(int)lround(atan2((double)y-180, (double)x-180)*572.9577951308232);
    return (a+3600)%3600;
}
static inline int immersive_delta(int now, int before){
    int d=now-before;
    if(d>1800) d-=3600;
    if(d< -1800) d+=3600;
    return d;
}
static inline int64_t immersive_clamp_units(int64_t units, long duration){
    int64_t max=duration>0?(int64_t)duration*3600:0;
    return units<0?0:units>max?max:units;
}
#endif
