/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ALBUMWALL_LABELS_H
#define ALBUMWALL_LABELS_H
#include "theme.h"
#include "indic.h"
#include "musicdb.h"
#include <stdio.h>
/* Preserve the fixed round-screen band and reserve exactly one complete
 * line. Newlines in metadata are word breaks in a Cover Flow caption. */
static inline void aw_fit_caption(lv_obj_t *label,const char *text,int height,theme_font_role_t normal,theme_font_role_t small){
    char caption[MDB_STR];snprintf(caption,sizeof caption,"%s",text);
    for(char *p=caption;*p;p++)if(*p=='\n'||*p=='\r'||*p=='\t')*p=' ';
    const lv_font_t *font=theme_font(normal);
    int line=indic_line_height(caption,font);
    if(line>height){font=theme_font_fixed(small);line=indic_line_height(caption,font);}
    if(line>height){font=theme_font_fixed(THEME_FONT_UI_12);line=indic_line_height(caption,font);}
    if(lv_obj_get_style_text_font(label,0)!=font)lv_obj_set_style_text_font(label,font,0);
    int spare=height>line?height-line:0;
    lv_obj_set_style_pad_all(label,0,0);
    lv_obj_set_style_pad_top(label,spare/2,0);
    lv_obj_set_style_pad_bottom(label,spare-spare/2,0);
    lv_obj_set_height(label,height);
    lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);
    lv_label_set_text(label,caption);
}
#endif
