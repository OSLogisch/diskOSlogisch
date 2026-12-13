/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../menu_row_layout.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    unsigned count=0;
    for(int w=96;w<=280;w++)for(int inset=12;inset<=24;inset+=12)
    for(int t=16;t<=52;t+=4)for(int s=0;s<=36;s+=12)
    for(int v=0;v<=32;v+=16)for(int need=0;need<=96;need+=8){
        menu_row_layout m=menu_row_measure(w,inset,t,s,v,need);
        assert(m.text_w>0 && m.x>=8 && m.x+m.text_w<=w-10);
        assert(m.height>=(s?52:44) && m.title_y>=0 && m.title_y+t<=m.height);
        if(s)assert(m.sub_y>=m.title_y+t+1 && m.sub_y+s<=m.height-5);
        if(v){assert(m.value_w>0 && m.value_x>=m.x+m.text_w+8);
            assert(m.value_x+m.value_w==w-10 && m.value_y>=0 && m.value_y+v<=m.height);}
        else assert(m.value_w==0);
        count++;
    }
    assert(menu_row_measure(50,12,20,0,0,0).height==0);
    assert(menu_row_measure(200,12,0,0,0,0).height==0);
    for(int w=180;w<=280;w++)for(int inset=12;inset<=24;inset+=12){
        menu_row_layout m=menu_row_measure(w,inset,21,17,MENU_HANDLE_MIN,44);
        assert(m.value_w>=44 && m.value_y>=0 && m.value_y+44<=m.height && m.text_w>0);
        assert(m.height>=56);
    }
    printf("menu layout: %u cases + drag handle geometry passed\n",count);return 0;
}
