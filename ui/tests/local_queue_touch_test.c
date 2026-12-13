/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real LVGL object and pointer event regression. No app, IPC or device. */
#include "../local_queue_drag.h"
#include <assert.h>
#include <stdio.h>
static uint32_t framebuffer[360*360];
static lv_indev_t *pointer;
static lv_obj_t *view,*list,*rows[3],*handles[3];
static lqd gesture;
static lv_obj_t *prev_page,*next_page;
static size_t first,queue_n=3;
static lv_point_t point;
static lv_indev_state_t state;
static int commits,target,clicks,valid=1;
static void flush(lv_display_t *disp,const lv_area_t *a,uint8_t *pixels){
    (void)a;(void)pixels;lv_display_flush_ready(disp);
}
static void read_pointer(lv_indev_t *in,lv_indev_data_t *data){
    (void)in;data->point=point;data->state=state;
}
static void row_click(lv_event_t *e){(void)e;clicks++;}
static void drag_event(lv_event_t *e){
    lv_obj_t *h=lv_event_get_target(e);lv_event_code_t code=lv_event_get_code(e);
    if(code==LV_EVENT_DELETE){if(gesture.handle==h)lqd_reset(&gesture,0);return;}
    if(code==LV_EVENT_PRESSED){
        lv_point_t p;assert(lqd_point(&p));
        if(valid)assert(lqd_start(&gesture,h,view,(size_t)lv_obj_get_index(lv_obj_get_parent(h)),&p));
        return;
    }
    if(gesture.handle!=h)return;
    if(code==LV_EVENT_PRESS_LOST || !valid){lqd_reset(&gesture,1);return;}
    lv_point_t p;assert(lqd_point(&p));
    if(code==LV_EVENT_PRESSING){if(!lqd_update(&gesture,&p))lqd_reset(&gesture,1);}
    if(code==LV_EVENT_RELEASED){int to=lqd_release_global(&gesture,&p,first,queue_n,prev_page,next_page);if(to>=0){commits++;target=to;}}
}
static void touch(int x,int y,lv_indev_state_t s){
    point=(lv_point_t){x,y};state=s;lv_tick_inc(20);lv_indev_read(pointer);
}
static void press(int i,int offset){
    lv_area_t a;lv_obj_get_coords(handles[i],&a);
    touch((a.x1+a.x2)/2,(a.y1+a.y2)/2+offset,LV_INDEV_STATE_PRESSED);
    assert(gesture.row==rows[i] && !lv_obj_has_flag(view,LV_OBJ_FLAG_SCROLLABLE));
}
static void original(void){
    assert(!gesture.row && lv_obj_has_flag(view,LV_OBJ_FLAG_SCROLLABLE));
    for(int i=0;i<3;i++)assert(lv_obj_get_child(list,i)==rows[i] && !lv_obj_has_state(rows[i],LV_STATE_PRESSED));
}
int main(void){
    lv_init();lv_display_t *disp=lv_display_create(360,360);
    lv_display_set_color_format(disp,LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(disp,framebuffer,NULL,sizeof framebuffer,LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp,flush);
    pointer=lv_indev_create();lv_indev_set_type(pointer,LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(pointer,disp);lv_indev_set_read_cb(pointer,read_pointer);
    lv_indev_set_mode(pointer,LV_INDEV_MODE_EVENT);
    lv_obj_t *root=lv_screen_active();lv_obj_remove_style_all(root);
    lv_obj_clear_flag(root,LV_OBJ_FLAG_SCROLLABLE);
    view=lv_obj_create(root);lv_obj_remove_style_all(view);
    lv_obj_set_pos(view,54,104);lv_obj_set_size(view,252,172);
    lv_obj_set_scroll_dir(view,LV_DIR_VER);lv_obj_add_flag(view,LV_OBJ_FLAG_SCROLLABLE);
    list=lv_obj_create(view);lv_obj_remove_style_all(list);
    lv_obj_set_size(list,LV_PCT(100),LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(list,LV_FLEX_FLOW_COLUMN);lv_obj_set_style_pad_row(list,2,0);
    lv_obj_clear_flag(list,LV_OBJ_FLAG_SCROLLABLE);
    for(int i=0;i<3;i++){
        rows[i]=lv_button_create(list);lv_obj_remove_style_all(rows[i]);
        lv_obj_set_size(rows[i],252,56);lv_obj_clear_flag(rows[i],LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(rows[i],row_click,LV_EVENT_CLICKED,NULL);
        handles[i]=lv_label_create(rows[i]);lv_label_set_text(handles[i],":::");
        lv_obj_set_pos(handles[i],198,6);lv_obj_set_size(handles[i],44,44);
        lqd_handle_flags(handles[i]);
        const lv_event_code_t codes[]={LV_EVENT_PRESSED,LV_EVENT_PRESSING,LV_EVENT_RELEASED,LV_EVENT_PRESS_LOST,LV_EVENT_DELETE};
        for(size_t k=0;k<sizeof codes/sizeof *codes;k++)lv_obj_add_event_cb(handles[i],drag_event,codes[k],NULL);
    }
    prev_page=lv_button_create(root);lv_obj_set_pos(prev_page,78,280);lv_obj_set_size(prev_page,44,44);
    next_page=lv_button_create(root);lv_obj_set_pos(next_page,238,280);lv_obj_set_size(next_page,44,44);
    lv_obj_add_event_cb(prev_page,row_click,LV_EVENT_CLICKED,NULL);
    lv_obj_add_event_cb(next_page,row_click,LV_EVENT_CLICKED,NULL);
    lv_obj_add_state(prev_page,LV_STATE_DISABLED);lv_obj_add_state(next_page,LV_STATE_DISABLED);
    lv_obj_update_layout(root);
    int y0=lqd_centre(rows[0]),y1=lqd_centre(rows[1]),y2=lqd_centre(rows[2]);
    assert(y0<y1 && y1<y2);
    /* Real hit tests and press lock: move from first to last; no writes
     * while moving, one commit at release, no accidental row click. */
    press(0,16);int x=point.x;
    touch(x,y1+8,LV_INDEV_STATE_PRESSED);assert(lv_obj_get_index(rows[0])==0);
    touch(x,y1+18,LV_INDEV_STATE_PRESSED);assert(lv_obj_get_index(rows[0])==1);
    touch(x,y2+18,LV_INDEV_STATE_PRESSED);assert(lv_obj_get_index(rows[0])==2 && !commits);
    touch(x,y2+18,LV_INDEV_STATE_RELEASED);assert(commits==1 && target==2 && !clicks);original();
    press(2,-16);touch(x,y0-18,LV_INDEV_STATE_PRESSED);assert(lv_obj_get_index(rows[2])==0);
    touch(x,y0-18,LV_INDEV_STATE_RELEASED);assert(commits==2 && target==0);original();
    /* A tap on the handle is not a click on the row or a database move. */
    press(1,0);touch(point.x,point.y,LV_INDEV_STATE_RELEASED);assert(commits==2 && !clicks);original();
    /* Real wait-release emits PRESS_LOST, never a second commit. */
    press(0,0);touch(x,y2+1,LV_INDEV_STATE_PRESSED);assert(lv_obj_get_index(rows[0])==2);
    lv_indev_wait_release(pointer);touch(x,y2+1,LV_INDEV_STATE_RELEASED);assert(commits==2);original();
    /* External source/revision invalidation and lateral cancellation. */
    press(0,0);touch(x,y2+1,LV_INDEV_STATE_PRESSED);valid=0;
    touch(x,y2+1,LV_INDEV_STATE_RELEASED);valid=1;assert(commits==2);original();
    press(0,0);touch(x,y2+1,LV_INDEV_STATE_PRESSED);
    touch(350,y2,LV_INDEV_STATE_RELEASED);assert(commits==2);original();
    /* Native row click still works away from the drag handle. */
    touch(90,y1,LV_INDEV_STATE_PRESSED);touch(90,y1,LV_INDEV_STATE_RELEASED);
    assert(clicks==1 && commits==2);
    /* Real pointer travel and release onto a page arrow. A partial next
     * page is valid; no writes or page navigation before release. */
    queue_n=4;lv_obj_clear_state(next_page,LV_STATE_DISABLED);
    press(0,0);touch(260,302,LV_INDEV_STATE_PRESSED);assert(commits==2);
    touch(260,302,LV_INDEV_STATE_RELEASED);assert(commits==3 && target==3 && clicks==1);original();
    /* Previous page boundary and the absolute destination, not a row index. */
    first=3;queue_n=6;lv_obj_clear_state(prev_page,LV_STATE_DISABLED);lv_obj_add_state(next_page,LV_STATE_DISABLED);
    press(2,0);touch(100,302,LV_INDEV_STATE_PRESSED);assert(commits==3);
    touch(100,302,LV_INDEV_STATE_RELEASED);assert(commits==4 && target==2 && clicks==1);original();
    /* Local move on a later page keeps its global offset. */
    press(0,0);touch(x,y2+1,LV_INDEV_STATE_RELEASED);
    assert(commits==5 && target==5);original();
    /* Disabled arrows, Options/gap and top outside are not reorders. */
    press(0,0);touch(260,302,LV_INDEV_STATE_RELEASED);assert(commits==5);original();
    press(0,0);touch(180,302,LV_INDEV_STATE_RELEASED);assert(commits==5);original();
    press(2,0);touch(x,90,LV_INDEV_STATE_RELEASED);assert(commits==5);original();
    /* Destroy the entire active page during a drag. No dereference of
     * deleted children, and later release is harmless. */
    press(1,0);lv_obj_delete(view);assert(!gesture.row);
    touch(x,y1,LV_INDEV_STATE_RELEASED);assert(commits==5);
    lv_indev_delete(pointer);lv_display_delete(disp);lv_deinit();
    puts("LVGL pointer regression: reorder, grab offset, tap, lost press, stale guard, lateral cancel, adjacent-page drops, deletion passed");return 0;
}
