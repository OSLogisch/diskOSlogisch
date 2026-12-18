/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_ALBUMWALL_POSE_H
#define DISKOS_ALBUMWALL_POSE_H
#include "lvgl/lvgl.h"
/* LVGL flag/style setters invalidate even if the value is unchanged. Apply
 * only visible changes; hidden poses need no source, position or opacity until
 * they actually become visible. Geometry, easing and blending stay identical. */
static inline void aw_hide(lv_obj_t *im){
    if(!lv_obj_has_flag(im,LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(im,LV_OBJ_FLAG_HIDDEN);
}
static inline void aw_render_pose(lv_obj_t *im,const lv_image_dsc_t *src,int x,int y,int opacity){
    if(!opacity){aw_hide(im);return;}
    if(lv_image_get_src(im)!=src)lv_image_set_src(im,src);
    lv_obj_set_pos(im,x,y); /* LVGL itself skips unchanged coordinates */
    if(lv_obj_get_style_image_opa(im,LV_PART_MAIN)!=(lv_opa_t)opacity)
        lv_obj_set_style_image_opa(im,(lv_opa_t)opacity,0);
    if(lv_obj_has_flag(im,LV_OBJ_FLAG_HIDDEN))lv_obj_clear_flag(im,LV_OBJ_FLAG_HIDDEN);
}
#endif
