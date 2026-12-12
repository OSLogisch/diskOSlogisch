/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOSLOGISCH_IMMERSIVE_VINYL_H
#define DISKOSLOGISCH_IMMERSIVE_VINYL_H
#include <math.h>
#include <stdint.h>

#define IMM_VINYL_SIZE 360
#define IMM_VINYL_LABEL_DIAMETER 184
static inline double imm_vinyl_clamp(double x, double hi){
    return x<0?0:x>hi?hi:x;
}
static inline uint32_t imm_vinyl_pixel(int shade, int alpha){
    return ((uint32_t)alpha<<24)|((uint32_t)shade<<16)|((uint32_t)shade<<8)|(uint32_t)shade;
}
/* Generate once per open, never in the spin callback. Straight-alpha ARGB8888.
 * A clear circular window exposes the rotating album label; the pressed black
 * record, fine grooves, opposing light reflections and spindle are stationary. */
static inline void imm_vinyl_render(uint32_t *out){
    enum { Q=4, N=180*Q+4 };
    uint8_t groove[N];
    for(int i=0;i<N;i++){
        double r=(double)i/Q;
        double pitch=0.5+0.5*cos(r*2.0*3.141592653589793/2.8);
        double bands=0.5+0.5*cos(r*2.0*3.141592653589793/24.0);
        groove[i]=(uint8_t)(5.0+12.0*pitch+3.0*bands+0.5);
    }
    for(int y=0;y<IMM_VINYL_SIZE;y++)for(int x=0;x<IMM_VINYL_SIZE;x++){
        double dx=x+0.5-180,dy=y+0.5-180,r=sqrt(dx*dx+dy*dy);
        uint32_t p;
        if(r>178.0) p=0xff090909u;
        else if(r<6.0){ /* spindle opening with a tiny bevel */
            int v=r<3.7?8:r<4.8?94:30;
            p=imm_vinyl_pixel(v,255);
        }else if(r<90.0) p=0; /* full cover, not a centre crop */
        else if(r<92.0) p=imm_vinyl_pixel(16,(int)(255*imm_vinyl_clamp((r-90)/2,1)+0.5));
        else{
            int ri=(int)(r*Q+0.5);
            double dot=(0.82*dx+0.5723635*dy)/r;
            double l=dot*dot; l*=l; l*=l; /* two opposing, restrained reflections */
            double radial=(r-92)/86;
            int v=(int)(15+groove[ri]+l*(25+0.65*groove[ri])*(0.65+0.35*radial));
            if(r<94.0) v=r<93.0?46:22; /* pressed label boundary */
            if(r>172.0) v=(int)(18+30*l+(r>175.0&&r<176.8?27:0));
            if(r>177.0) v=(int)(v*(178.0-r)+9*(r-177.0));
            p=imm_vinyl_pixel((int)imm_vinyl_clamp(v,255),255);
        }
        out[y*IMM_VINYL_SIZE+x]=p;
    }
}
#endif
