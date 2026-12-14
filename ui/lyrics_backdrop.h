/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LYRICS_BACKDROP_H
#define DISKOS_LYRICS_BACKDROP_H
#include "theme.h"
#include "theme_kit.h"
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
#endif
