/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../immersive_scrub.h"
#include <assert.h>
#include "../player_gestures.h"
int main(void){
    assert(ring_intent(0,-166,5,4)==0);
    assert(ring_intent(0,-166,10,1)==1);
    assert(ring_intent(0,-166,1,12)==-1);
    assert(ring_intent(-166,0,20,1)==-1);
    assert(ring_intent(166,0,1,12)==1);
    assert(ring_position(2,359,286)==0);
    assert(ring_position(285,315,286)==286);
    assert(ring_position(286,1,286)==286);
    assert(ring_position(0,284,286)==0);
    assert(ring_position(286,278,286)==278);
    assert(cover_period(0)==0 && cover_period(1)==18000);
    assert(cover_period(2)==9000 && cover_period(3)==4500);
    assert(cover_period(-1)==9000 && cover_period(4)==9000);
    assert(immersive_cover_next(IMM_COVER_VINYL)==IMM_COVER_SPIN);
    assert(immersive_cover_next(IMM_COVER_SPIN)==IMM_COVER_STATIC);
    assert(immersive_cover_next(IMM_COVER_STATIC)==IMM_COVER_VINYL);
    assert(immersive_cover_mode(-1)==IMM_COVER_VINYL);
    assert(immersive_cover_mode(3)==IMM_COVER_VINYL);
    assert(immersive_cover_mode(999)==IMM_COVER_VINYL);
    assert(immersive_cover_rotates(IMM_COVER_VINYL));
    assert(immersive_cover_rotates(IMM_COVER_SPIN));
    assert(!immersive_cover_rotates(IMM_COVER_STATIC));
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
    assert(immersive_back_swipe(40,180,140,180));
    assert(!immersive_back_swipe(64,180,200,180));
    assert(!immersive_back_swipe(40,180,134,180));
    assert(!immersive_back_swipe(40,180,140,225));
    assert(!immersive_back_swipe(40,180,20,180));
    assert(immersive_touch_moved(180,300,192,300));
    assert(!immersive_touch_moved(180,300,191,311));
    assert(immersive_metadata_hit(180,320));
    assert(immersive_metadata_hit(60,280));
    assert(!immersive_metadata_hit(180,279));
    assert(!immersive_metadata_hit(300,320));
    assert(!immersive_metadata_hit(180,360));
    return 0;
}
