/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_LOCAL_QUEUE_DRAG_H
#define DISKOS_LOCAL_QUEUE_DRAG_H
#include "lvgl/lvgl.h"
#include "local_queue_perf.h"
/* Owner-thread LVGL interaction; no database, timers, or transport calls.
 * Caller fences source, publication, occurrence and page before commit. */
typedef struct {
    lv_obj_t *row,*list,*viewport,*handle;
    size_t original;
    int start_y,grab_offset,scrollable,moved;
} lqd;
static inline void lqd_reset(lqd *g,int restore){
    if(g->row && restore){
        if(g->moved){
            lv_obj_move_to_index(g->row,(int32_t)g->original);
            lv_obj_update_layout(g->list);
        }
        if(g->scrollable)lv_obj_add_flag(g->viewport,LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_clear_state(g->row,LV_STATE_PRESSED);
    }
    memset(g,0,sizeof *g);
}
static inline int lqd_centre(lv_obj_t *o){
    lv_area_t a;lv_obj_get_coords(o,&a);return a.y1+(a.y2-a.y1)/2;
}
static inline void lqd_handle_flags(lv_obj_t *handle){
    lv_obj_add_flag(handle,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_clear_flag(handle,LV_OBJ_FLAG_EVENT_BUBBLE|LV_OBJ_FLAG_GESTURE_BUBBLE|LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_ext_click_area(handle,0);
}
static inline int lqd_point(lv_point_t *p){
    lv_indev_t *in=lv_indev_active();
    if(!in || lv_indev_get_type(in)!=LV_INDEV_TYPE_POINTER)return 0;
    lv_indev_get_point(in,p);return 1;
}
static inline int lqd_start(lqd *g,lv_obj_t *handle,lv_obj_t *viewport,size_t expected,const lv_point_t *p){
    if(g->row || !handle || !viewport || !p)return 0;
    lv_obj_t *row=lv_obj_get_parent(handle),*list=row?lv_obj_get_parent(row):NULL;
    if(!list || lv_obj_get_parent(list)!=viewport || expected>=LQP_EDITOR_PAGE ||
       lv_obj_get_child_count(list)>LQP_EDITOR_PAGE || lv_obj_get_index(row)!=(int32_t)expected)return 0;
    g->row=row;g->list=list;g->viewport=viewport;g->handle=handle;
    g->original=expected;g->start_y=p->y;g->grab_offset=p->y-lqd_centre(row);
    g->scrollable=lv_obj_has_flag(viewport,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(viewport,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_state(row,LV_STATE_PRESSED);return 1;
}
static inline int lqd_update(lqd *g,const lv_point_t *p){
    if(!g->row || !p)return 0;
    /* A move crossing the screen sideways is not a vertical drop. Keep
     * the whole original row's hit zone, but reject an outside release. */
    lv_area_t area;lv_obj_get_coords(g->viewport,&area);
    if(p->x<area.x1 || p->x>area.x2)return 0;
    /* Allow travel to the page controls, without reordering in the footer. */
    if(p->y<area.y1 || p->y>area.y2)return 1;
    int delta=p->y-g->start_y;
    if(!g->moved && delta<=8 && delta>=-8)return 1;
    size_t n=lv_obj_get_child_count(g->list);
    int32_t current=lv_obj_get_index(g->row);
    if(!n || n>LQP_EDITOR_PAGE || current<0 || (size_t)current>=n)return 0;
    int centres[LQP_EDITOR_PAGE];
    for(size_t i=0;i<n;i++)centres[i]=lqd_centre(lv_obj_get_child(g->list,(int32_t)i));
    /* Compare the dragged row's centre rather than the finger's initial
     * offset in the handle. No jump when grabbing near a row edge. */
    size_t to=lqp_drag_target(centres,n,(size_t)current,p->y-g->grab_offset);
    if(to!=(size_t)current){
        lv_obj_move_to_index(g->row,(int32_t)to);g->moved=1;
        lv_obj_update_layout(g->list);
    }
    return 1;
}
static inline int lqd_hit(lv_obj_t *obj,const lv_point_t *p){
    if(!obj || !p || lv_obj_has_flag(obj,LV_OBJ_FLAG_HIDDEN))return 0;
    lv_area_t a;lv_obj_get_coords(obj,&a);
    return p->x>=a.x1 && p->x<=a.x2 && p->y>=a.y1 && p->y<=a.y2;
}
/* The preview is never published as a durable queue. Return exactly one
 * local destination on clean release and restore the original geometry. */
static inline int lqd_release(lqd *g,const lv_point_t *p){
    if(!g->row)return -1;
    int to=lqd_hit(g->viewport,p) && lqd_update(g,p)?lv_obj_get_index(g->row):-1;
    if(to==(int)g->original)to=-1;
    lqd_reset(g,1);return to;
}
/* Drop onto an enabled adjacent-page arrow to move one occurrence across
 * the page boundary. The caller uses the same revision-fenced J_MOVE as
 * an ordinary reorder; no page swap while the pressed object is alive. */
static inline int lqd_release_global(lqd *g,const lv_point_t *p,size_t first,size_t n,
                                     lv_obj_t *prev,lv_obj_t *next){
    if(!g->row)return -1;
    if(!p || n>LQ_LIMIT || first>=n || first%LQP_EDITOR_PAGE ||
       g->original>=n-first){lqd_reset(g,1);return -1;}
    int dest=-1;
    if(first && lqd_hit(prev,p) && !lv_obj_has_state(prev,LV_STATE_DISABLED))
        dest=(int)(first-1);
    else if(n-first>LQP_EDITOR_PAGE && lqd_hit(next,p) && !lv_obj_has_state(next,LV_STATE_DISABLED))
        dest=(int)(first+LQP_EDITOR_PAGE);
    if(dest>=0){lqd_reset(g,1);return dest;}
    int local=lqd_release(g,p);
    return local>=0 && (size_t)local<n-first?(int)(first+(size_t)local):-1;
}
#endif
