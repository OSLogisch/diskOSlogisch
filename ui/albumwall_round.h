/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOSLOGISCH_ALBUMWALL_ROUND_H
#define DISKOSLOGISCH_ALBUMWALL_ROUND_H
#include <stdint.h>

/* Apply a supersampled corner mask to an already baked straight-alpha
 * BGRA cover + transparent gap + reflection. Horizontal radius follows
 * the existing affine squash for side cards. No extra buffers or work
 * during the cover-flow animation. */
static inline void aw_round_sprite(uint8_t *buf, int w, int h, int gap, int refl, int radius){
    if(!buf || w<=0 || h<=0 || gap<0 || refl<0 || refl>h ||
       radius<=0 || radius>h/2) return;
    const double rx=(double)radius*w/h;
    const int nx=(radius*w+h-1)/h;
    for(int y=0;y<radius;y++)for(int x=0;x<nx;x++){
        int inside=0;
        for(int sy=0;sy<4;sy++)for(int sx=0;sx<4;sx++){
            const double dx=(x+(sx+0.5)/4-rx)/rx;
            const double dy=(y+(sy+0.5)/4-radius)/radius;
            if(dx*dx+dy*dy<=1.0) inside++;
        }
        const int a=(inside*255+8)/16;
        for(int cy=0;cy<2;cy++)for(int cx=0;cx<2;cx++){
            int yy=cy?h-1-y:y, xx=cx?w-1-x:x;
            uint8_t *alpha=buf+((yy*w+xx)*4+3);
            *alpha=(uint8_t)((*alpha*a+127)/255);
        }
    }
    /* The reflected silhouette must match the rounded bottom edge, not
     * the old square cover. Preserve the original reflection's fade. */
    for(int y=0;y<refl;y++)for(int x=0;x<w;x++){
        uint8_t *alpha=buf+(((h+gap+y)*w+x)*4+3);
        uint8_t cover=buf[((h-1-y)*w+x)*4+3];
        *alpha=(uint8_t)((*alpha*cover+127)/255);
    }
}
#endif
