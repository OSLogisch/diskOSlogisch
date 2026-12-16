/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../albumwall_round.h"
#include "../albumwall_layout.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static unsigned alpha(const uint8_t *p,int w,int x,int y){return p[(y*w+x)*4+3];}
static void check(int w,int r){
    enum { H=148, GAP=2, REFL=32 };
    const size_t size=(size_t)w*(H+GAP+REFL)*4;
    uint8_t *p=malloc(size); assert(p);
    memset(p,173,size);
    for(int y=0;y<H+GAP+REFL;y++)for(int x=0;x<w;x++)
        p[(y*w+x)*4+3]=y<H?255:y<H+GAP?0:(uint8_t)(64-64*(y-H-GAP)/(REFL-1));
    aw_round_sprite(p,w,H,GAP,REFL,r);
    assert(alpha(p,w,0,0)==(r?0:255));
    assert(alpha(p,w,w-1,H-1)==(r?0:255));
    assert(alpha(p,w,w/2,0)==255);
    assert(alpha(p,w,0,H/2)==255);
    assert(alpha(p,w,w/2,H+GAP)==64);
    assert(alpha(p,w,0,H+GAP)==(r?0:64));
    assert(alpha(p,w,w/2,H+GAP+REFL-1)==0);
    int partial=0;
    for(int y=0;y<H;y++)for(int x=0;x<w;x++){
        unsigned a=alpha(p,w,x,y);
        assert(a==alpha(p,w,w-1-x,y));
        assert(a==alpha(p,w,x,H-1-y));
        if(a>0&&a<255)partial++;
    }
    assert(r?partial>0:partial==0);
    for(int y=0;y<GAP;y++)for(int x=0;x<w;x++)assert(alpha(p,w,x,H+y)==0);
    for(int y=0;y<REFL;y++)for(int x=0;x<w;x++)
        assert(alpha(p,w,x,H+GAP+y)==(unsigned)((64-64*y/(REFL-1))*alpha(p,w,x,H-1-y)+127)/255);
    for(size_t i=0;i<size;i+=4)assert(p[i]==173&&p[i+1]==173&&p[i+2]==173);
    free(p);
}
static void band(int y,int w,int h){
    for(int dy=y;dy<y+h;dy++){
        int x=w/2+8,d=dy-180;
        assert(x*x+d*d<=180*180);
    }
}
int main(void){band(AW_TITLE_Y,AW_TITLE_W,AW_TITLE_H);band(AW_NAME_Y,AW_NAME_W,AW_NAME_H);band(AW_ARTIST_Y,AW_ARTIST_W,AW_ARTIST_H);band(AW_COUNT_Y,AW_COUNT_W,AW_COUNT_H);assert(AW_TITLE_Y+AW_TITLE_H<=AW_COVER_Y);assert(AW_COVER_Y+148+2+AW_REFLECTION<=AW_NAME_Y);const int radii[]={0,6,12,26};for(unsigned i=0;i<sizeof radii/sizeof *radii;i++){check(148,radii[i]);check(64,radii[i]);}return 0;}
