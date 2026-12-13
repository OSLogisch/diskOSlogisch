/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_MENU_ROW_LAYOUT_H
#define DISKOS_MENU_ROW_LAYOUT_H
/* Geometry only: input widths/heights are measured in the active theme. */
typedef struct { int x, text_w, title_y, sub_y, value_x, value_w, value_y, height; } menu_row_layout;
/* At least a 44x44 actual handle, not an invisible extension into adjacent rows.
 * A 44px line box is fitted independently from its glyph's measured height. */
#define MENU_HANDLE_MIN 44
static inline int mr_max(int a,int b){return a>b?a:b;}
static inline int mr_min(int a,int b){return a<b?a:b;}
static inline menu_row_layout menu_row_measure(int width,int inset,int title_h,int sub_h,int value_h,int value_need){
    menu_row_layout m={0};
    if(width<96 || title_h<1 || sub_h<0 || value_h<0 || value_need<0)return m;
    m.x=mr_min(mr_max(inset,8),width/4);
    const int right=10,gap=8;
    m.value_w=value_h?mr_min(mr_max(value_need,44),width/3):0;
    m.value_x=width-right-m.value_w;
    m.text_w=m.value_x-m.x-(value_h?gap:0);
    m.height=mr_max(sub_h?52:44,title_h+(sub_h?sub_h+13:16));
    m.height=mr_max(m.height,value_h+12);
    m.title_y=sub_h?6:(m.height-title_h)/2;
    m.sub_y=sub_h?m.title_y+title_h+1:0;
    m.value_y=(m.height-value_h)/2;
    return m;
}
#endif
