/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LYRICS_BACKDROP_H
#define DISKOS_LYRICS_BACKDROP_H
#include "theme.h"
#include "theme_kit.h"
#include "feature_contrast.h"
#include <stdio.h>
#include <string.h>
/* Borrow the existing 360px blurred cover. No decoder, timer or extra pixel
 * allocation here. One recolored image is cheaper than a separate scrim. */
static inline lv_obj_t *ly_bg_create(lv_obj_t *root){
    lv_obj_t *img=lv_image_create(root);
    lv_obj_remove_style_all(img);
    lv_obj_set_size(img,360,360);
    lv_obj_center(img);
    lv_obj_set_style_image_recolor(img,TC(IMAGE_TINT),0);
    /* Match the Home screen's 50% theme-dependent tint. */
    lv_obj_set_style_image_recolor_opa(img,LV_OPA_50,0);
    lv_obj_clear_flag(img,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(img,LV_OBJ_FLAG_HIDDEN);
    kit_isolate(img);
    return img;
}
/* On a new publication, bind even the same file name: the art worker uses
 * two rotating BMP buffers. On invalidation, detach instead of retaining
 * a stale image source. The root's original theme is the fallback. */
static inline void ly_bg_set(lv_obj_t *img,const void *src){
    if(!img)return;
    if(!src){
        if(!lv_obj_has_flag(img,LV_OBJ_FLAG_HIDDEN)){
            lv_obj_add_flag(img,LV_OBJ_FLAG_HIDDEN);
            lv_image_set_src(img,NULL);
        }
        return;
    }
    lv_image_set_src(img,src);
    lv_obj_clear_flag(img,LV_OBJ_FLAG_HIDDEN);
}
/* The producer publishes exact 360x360, 24-bit BMPs in tmpfs. Read only
 * the current borrowed buffer, never music files or a second decoder. */
static inline fc_range ly_bg_bounds(const char *src){
    fc_range full={0,0xffffffu};
    if(!src || (strcmp(src,"A:/tmp/backdrop0.bmp") && strcmp(src,"A:/tmp/backdrop1.bmp")))return full;
    FILE *f=fopen(src+2,"rb");
    if(!f)return full;
    unsigned char header[54],row[360*3];
    unsigned lo[3]={255,255,255},hi[3]={0,0,0};
    int ok=fread(header,1,sizeof header,f)==sizeof header &&
        header[0]=='B' && header[1]=='M' && header[10]==54 &&
        !header[11] && !header[12] && !header[13] &&
        header[18]==104 && header[19]==1 && !header[20] && !header[21] &&
        header[22]==104 && header[23]==1 && !header[24] && !header[25] &&
        header[26]==1 && !header[27] && header[28]==24 && !header[29] &&
        !header[30] && !header[31] && !header[32] && !header[33];
    for(int y=0;ok && y<360;y++){
        if(fread(row,1,sizeof row,f)!=sizeof row){ok=0;break;}
        for(int x=0;x<360;x++)for(int c=0;c<3;c++){
            unsigned v=row[3*x+c];
            if(v<lo[c])lo[c]=v;
            if(v>hi[c])hi[c]=v;
        }
    }
    fclose(f);
    if(!ok)return full;
    fc_range r={lo[0]|lo[1]<<8|lo[2]<<16,hi[0]|hi[1]<<8|hi[2]<<16};
    return r;
}
static inline fc_lyrics_ink ly_bg_ink(fc_range raw,int has_cover){
    uint32_t active=lv_color_to_u32(TC(TEXT_LYRICS))&0xffffffu;
    uint32_t muted=lv_color_to_u32(TC(TEXT_MUTED))&0xffffffu;
    uint32_t canvas=lv_color_to_u32(TC(CANVAS))&0xffffffu;
    fc_range bg=has_cover?fc_tint(raw,lv_color_to_u32(TC(IMAGE_TINT))&0xffffffu,LV_OPA_50):(fc_range){canvas,canvas};
    return fc_lyrics_colors(active,muted,bg);
}
static inline void ly_ink_apply(lv_obj_t *label,fc_lyrics_ink ink,int active,int timed){
    lv_obj_set_style_text_color(label,theme_color_from_rgb(active?ink.active:ink.muted),0);
    lv_obj_set_style_bg_color(label,theme_color_from_rgb(ink.plate),0);
    lv_obj_set_style_bg_opa(label,ink.opacity,0);
    lv_obj_set_style_radius(label,6,0);
    lv_obj_set_style_text_decor(label,active && timed && ink.underline?LV_TEXT_DECOR_UNDERLINE:LV_TEXT_DECOR_NONE,0);
}
#endif
