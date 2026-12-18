/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real LVGL coverflow pose regression: stable frames do not invalidate,
 * hidden art may change and must be rebound before it becomes visible. */
#include "../albumwall_pose.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t fb[360*360], reference[360*360];
static uint32_t pixels_a[16*16], pixels_b[16*16];
static unsigned flushes;
static void flush(lv_display_t *d,const lv_area_t *a,uint8_t *p){
    (void)a;(void)p;flushes++;lv_display_flush_ready(d);
}
static void old_pose(lv_obj_t *im,const lv_image_dsc_t *src,int x,int y,int opacity){
    if(lv_image_get_src(im)!=src)lv_image_set_src(im,src);
    lv_obj_set_pos(im,x,y);
    lv_obj_set_style_image_opa(im,(lv_opa_t)opacity,0);
    if(opacity)lv_obj_clear_flag(im,LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(im,LV_OBJ_FLAG_HIDDEN);
}
static lv_image_dsc_t image(uint32_t *px){
    return (lv_image_dsc_t){.header={.magic=LV_IMAGE_HEADER_MAGIC,
        .cf=LV_COLOR_FORMAT_ARGB8888,.w=16,.h=16,.stride=64},
        .data_size=16*16*4,.data=(const uint8_t *)px};
}
int main(void){
    for(int i=0;i<256;i++){pixels_a[i]=0xffda7838u;pixels_b[i]=0xff237ecdu;}
    lv_image_dsc_t a=image(pixels_a),b=image(pixels_b);
    lv_init();
    lv_display_t *d=lv_display_create(360,360);
    lv_display_set_color_format(d,LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(d,fb,NULL,sizeof fb,LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(d,flush);
    lv_obj_t *root=lv_screen_active(), *im=lv_image_create(root);
    lv_obj_set_style_bg_color(root,lv_color_hex(0x101010),0);
    lv_obj_set_style_bg_opa(root,255,0);
    aw_render_pose(im,&a,50,60,255);lv_refr_now(d);
    unsigned before=flushes;
    for(int i=0;i<20;i++){aw_render_pose(im,&a,50,60,255);lv_refr_now(d);}
    assert(flushes==before);
    aw_render_pose(im,&a,55,60,0);lv_refr_now(d);
    before=flushes;
    for(int i=0;i<20;i++){aw_render_pose(im,&b,80+i,60,0);lv_refr_now(d);}
    assert(flushes==before);
    assert(lv_obj_has_flag(im,LV_OBJ_FLAG_HIDDEN));
    /* Compare identical visible rendering with the old implementation,
     * including reappearance with a new source/position, fades and wrap. */
    const int opacities[]={1,64,127,255,0,255,180,0,33};
    for(unsigned i=0;i<sizeof opacities/sizeof *opacities;i++){
        const lv_image_dsc_t *src=i%2?&a:&b;
        int x=80+(int)i,y=60,opa=opacities[i];
        aw_render_pose(im,src,x,y,opa);lv_refr_now(d);
        memcpy(reference,fb,sizeof fb);
        old_pose(im,src,x,y,opa);lv_refr_now(d);
        assert(!memcmp(reference,fb,sizeof fb));
    }
    lv_deinit();
    puts("albumwall pose: stable/hidden frames zero redraws, framebuffer parity OK");
    return 0;
}
