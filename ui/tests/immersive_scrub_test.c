/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../immersive_scrub.h"
#include <assert.h>
int main(void){
    assert(immersive_angle(300,180)==0);
    assert(immersive_angle(180,300)==900);
    assert(immersive_angle(60,180)==1800);
    assert(immersive_angle(180,60)==2700);
    assert(immersive_delta(10,3590)==20);
    assert(immersive_delta(3590,10)==-20);
    assert(!immersive_radius_ok(180,180));
    assert(immersive_radius_ok(180,225));
    long duration=240000;
    int64_t start=(int64_t)120000*3600;
    assert(immersive_clamp_units(start+900LL*duration,duration)/3600==180000);
    assert(immersive_clamp_units(start-900LL*duration,duration)/3600==60000);
    assert(immersive_clamp_units(start-3600LL*duration,duration)==0);
    assert(immersive_clamp_units(start+3600LL*duration,duration)/3600==duration);
    assert(immersive_clamp_units(100,0)==0);
    return 0;
}
