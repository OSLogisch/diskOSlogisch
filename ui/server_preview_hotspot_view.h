/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SERVER_PREVIEW_HOTSPOT_VIEW_H
#define SERVER_PREVIEW_HOTSPOT_VIEW_H
static inline void sp_hotspot_text(char *out,size_t cap,const char *password,const char *code){
    snprintf(out,cap,"Hotspot active\ndiskOS-Disc\nPassword\n%.12s\n%.12s\nhttp://192.168.4.1:8080/\nAccess code\n%.16s\n%.16s\nScroll for Wi-Fi QR",password,password+12,code,code+16);
}
static inline lv_obj_t *sp_hotspot_make_qr(lv_obj_t *parent,const char *password){
#if LV_USE_QRCODE
    char data[96];
    int n=snprintf(data,sizeof data,"WIFI:T:WPA;S:diskOS-Disc;P:%s;;",password);
    if(n<0||(size_t)n>=sizeof data)return NULL;
    /* White 4-module quiet zone outside the LVGL canvas, independent of theme. */
    lv_obj_t *frame=lv_obj_create(parent);
    lv_obj_remove_style_all(frame);lv_obj_set_size(frame,148,148);
    lv_obj_set_style_bg_color(frame,theme_qr_color(0),0);
    lv_obj_set_style_bg_opa(frame,LV_OPA_COVER,0);
    lv_obj_clear_flag(frame,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *qr=lv_qrcode_create(frame);
    lv_qrcode_set_size(qr,112);
    lv_qrcode_set_dark_color(qr,theme_qr_color(1));
    lv_qrcode_set_light_color(qr,theme_qr_color(0));
    lv_obj_center(qr);
    lv_result_t r=lv_qrcode_update(qr,data,(uint32_t)n);
    memset(data,0,sizeof data);
    if(r!=LV_RESULT_OK){lv_obj_delete(frame);return NULL;}
    return frame;
#else
    (void)parent;(void)password;return NULL;
#endif
}
#endif
