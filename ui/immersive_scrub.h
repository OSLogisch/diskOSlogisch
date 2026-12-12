/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOSLOGISCH_IMMERSIVE_SCRUB_H
#define DISKOSLOGISCH_IMMERSIVE_SCRUB_H
#include <math.h>
#include <stdint.h>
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
