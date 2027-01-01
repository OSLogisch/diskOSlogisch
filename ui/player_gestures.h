/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdlib.h>

/* Project displacement onto the tangent and normal at touch-down.
 * Both components have the same radius factor, so no sqrt is needed. */
static inline int ring_intent(int rx,int ry,int dx,int dy){
    if(dx*dx+dy*dy < 9*9) return 0;
    int tangent=abs(rx*dy-ry*dx), radial=abs(rx*dx+ry*dy);
    return tangent > radial ? 1 : -1;
}

/* Unwrap around the last clamped position. Crossing the transport gap
 * cannot turn a drag at the end into a seek to the beginning. */
static inline double ring_position(double last,double angle,double sweep){
    if(angle-last>180) angle-=360;
    else if(last-angle>180) angle+=360;
    /* Reject discontinuous samples, including continued motion through
     * the gap past the opposite endpoint. */
    if(angle-last>90 || last-angle>90) return last;
    return angle<0 ? 0 : angle>sweep ? sweep : angle;
}
static inline int cover_period(int setting){
    static const int ms[]={0,18000,9000,4500};
    return ms[setting>=0 && setting<4 ? setting : 2];
}
