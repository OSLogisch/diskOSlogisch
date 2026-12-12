/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../immersive_vinyl.h"
#include <assert.h>
#include <stdlib.h>
int main(void){
    uint32_t *p=malloc(IMM_VINYL_SIZE*IMM_VINYL_SIZE*sizeof *p); assert(p);
    imm_vinyl_render(p);
    assert(p[0]==0xff090909u);
    assert(p[180*360+180]==0xff080808u);
    assert(p[180*360+220]==0);
    assert((p[180*360+300]>>24)==255);
    assert((p[180*360+359]>>24)==255);
    for(int y=0;y<360;y++)for(int x=0;x<360;x++){
        uint32_t v=p[y*360+x];
        assert((v&255)==((v>>8)&255));
        assert((v&255)==((v>>16)&255));
    }
    free(p);
    return 0;
}
