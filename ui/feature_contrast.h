/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_FEATURE_CONTRAST_H
#define DISKOS_FEATURE_CONTRAST_H
#include <stdint.h>
#include <math.h>
typedef struct { uint32_t lo,hi; } fc_range; /* component-wise bounds */
typedef struct { uint32_t active,muted,plate; unsigned opacity; int underline; } fc_lyrics_ink;
static inline float fc_linear(unsigned c){
    float v=c/255.0f;
    return v<=0.04045f?v/12.92f:powf((v+0.055f)/1.055f,2.4f);
}
static inline float fc_lum(uint32_t c){
    return 0.2126f*fc_linear(c>>16&255)+0.7152f*fc_linear(c>>8&255)+0.0722f*fc_linear(c&255);
}
static inline uint32_t fc_mix(uint32_t a,uint32_t b,unsigned opacity){
    uint32_t out=0;
    for(unsigned s=0;s<=16;s+=8)
        out|=((((a>>s&255)*(255-opacity)+(b>>s&255)*opacity+127)/255)&255)<<s;
    return out;
}
/* LVGL integer mixing can differ from rounded RGB by one or two units. */
static inline uint32_t fc_pad(uint32_t c,int d){
    uint32_t out=0;
    for(unsigned s=0;s<=16;s+=8){
        int v=(int)(c>>s&255)+d;
        out|=(uint32_t)(v<0?0:v>255?255:v)<<s;
    }
    return out;
}
static inline fc_range fc_tint(fc_range r,uint32_t shade,unsigned opacity){
    fc_range o={fc_mix(r.lo,shade,opacity),fc_mix(r.hi,shade,opacity)};
    if(opacity && opacity<255){o.lo=fc_pad(o.lo,-2);o.hi=fc_pad(o.hi,2);}
    return o;
}
static inline float fc_ratio_lum(float x,float lo,float hi){
    if(x>=hi)return (x+0.05f)/(hi+0.05f);
    if(x<=lo)return (lo+0.05f)/(x+0.05f);
    return 1.0f;
}
static inline float fc_ratio(uint32_t ink,fc_range bg){
    return fc_ratio_lum(fc_lum(ink),fc_lum(bg.lo),fc_lum(bg.hi));
}
static inline int fc_ink_equal(fc_lyrics_ink a,fc_lyrics_ink b){
    return a.active==b.active && a.muted==b.muted && a.plate==b.plate &&
        a.opacity==b.opacity && a.underline==b.underline;
}
/* Minimum blend toward black or white; unchanged if already readable.
 * The component bounds are conservative for all pixels of the image. */
static inline int fc_fit(uint32_t ink,fc_range bg,float target,uint32_t *out){
    const float low=fc_lum(bg.lo),high=fc_lum(bg.hi);
    if(fc_ratio_lum(fc_lum(ink),low,high)>=target){*out=ink;return 1;}
    unsigned best=256;
    for(unsigned side=0;side<2;side++){
        uint32_t end=side?0xffffffu:0;
        if(fc_ratio_lum(fc_lum(end),low,high)<target)continue;
        unsigned lo=1,hi=255;
        while(lo<hi){
            unsigned mid=(lo+hi)/2;
            if(fc_ratio_lum(fc_lum(fc_mix(ink,end,mid)),low,high)>=target)hi=mid;
            else lo=mid+1;
        }
        if(lo<best){best=lo;*out=fc_mix(ink,end,lo);}
    }
    return best<=255;
}
static inline uint32_t fc_text_on_canvas(uint32_t ink,uint32_t canvas){
    uint32_t out=ink;
    fc_range bg={canvas,canvas};
    if(!fc_fit(ink,bg,4.5f,&out))
        out=fc_lum(canvas)>0.179f?0:0xffffffu;
    return out;
}
/* Fit the two lyric colors. If no single ink can meet 4.5:1 over the
 * full image range, add only the smallest necessary local label backing.
 * Prefer the theme's original light/dark ink direction on a tie. */
static inline fc_lyrics_ink fc_lyrics_colors(uint32_t active,uint32_t muted,fc_range bg){
    fc_lyrics_ink out={active,muted,0,0,0};
    if(!fc_fit(active,bg,4.5f,&out.active) || !fc_fit(muted,bg,4.5f,&out.muted)){
        unsigned best=256;
        uint32_t preferred=fc_lum(active)>=0.5f?0:0xffffffu;
        for(unsigned side=0;side<2;side++){
            uint32_t shade=side?0xffffffu:0,ink=shade^0xffffffu;
            unsigned lo=1,hi=255;
            while(lo<hi){
                unsigned mid=(lo+hi)/2;
                if(fc_ratio(ink,fc_tint(bg,shade,mid))>=4.5f)hi=mid;
                else lo=mid+1;
            }
            if(lo<best || (lo==best && shade==preferred)){best=lo;out.plate=shade;}
        }
        out.opacity=best;
        bg=fc_tint(bg,out.plate,best);
        fc_fit(active,bg,4.5f,&out.active);
        fc_fit(muted,bg,4.5f,&out.muted);
    }
    out.underline=fc_ratio(out.active,bg)<=fc_ratio(out.muted,bg)+0.5f ||
        fabsf(fc_lum(out.active)-fc_lum(out.muted))<0.12f;
    return out;
}
#endif
