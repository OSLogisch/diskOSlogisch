/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../listening_stats_logic.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
int main(void){
    ls_clock c={0};
    assert(!ls_advance(&c,1000,1,3,0,1));
    assert(!ls_advance(&c,1100,1,3,0,1));
    assert(ls_advance(&c,1250,2,3,250,1)==250);
    assert(!ls_advance(&c,1300,1,3,0,1)); /* stale report must not rewind baseline */
    assert(c.seq==2 && c.pos==250);
    ls_clock wrap={UINT32_MAX,3,1250,250,1,1};
    assert(ls_advance(&wrap,1500,0,3,500,1)==250);
    assert(!ls_advance(&c,1500,3,4,50000,1)); /* explicit seek */
    assert(ls_advance(&c,1750,4,4,50250,1)==250);
    assert(!ls_advance(&c,2000,5,4,70000,1)); /* physical seek */
    assert(!ls_advance(&c,2250,6,4,70250,0));
    assert(!ls_advance(&c,5000,7,5,1000,0));
    assert(!ls_advance(&c,6000,8,5,1000,1));
    assert(ls_advance(&c,6250,9,5,1250,1)==250);
    assert(!ls_advance(&c,60000,10,5,55000,1)); /* unknown long gap */
    assert(!ls_advance(&c,60250,11,5,0,1)); /* repeat / rewind */
    assert(ls_advance(&c,60500,12,5,250,1)==250);
    c=(ls_clock){1,1,UINT32_MAX-99,1000,1,1};
    assert(ls_advance(&c,150,2,1,1250,1)==250);
    assert(!ls_counts(29999,100000));assert(ls_counts(30000,100000));
    assert(!ls_counts(4999,5000));assert(ls_counts(9000,10000));assert(!ls_counts(8999,10000));
    assert(setenv("TZ","EST5EDT,M3.2.0,M11.1.0",1)==0);
    tzset();
    struct tm local={.tm_year=124,.tm_mon=2,.tm_mday=11,.tm_hour=0,.tm_isdst=-1};
    time_t after_spring=mktime(&local);
    assert(ls_period_start(after_spring,1)==after_spring);
    assert(after_spring-ls_period_start(after_spring,2)==23*3600);
    local=(struct tm){.tm_year=124,.tm_mon=10,.tm_mday=4,.tm_isdst=-1};
    time_t after_fall=mktime(&local);
    assert(after_fall-ls_period_start(after_fall,2)==25*3600);
    assert(ls_period_start(after_fall,0)==0);
    assert(ls_next_day(ls_period_start(after_fall,2))==after_fall);
    assert(ls_next_day(ls_period_start(after_spring,2))==after_spring);
    assert(ls_before_day(1500,(struct timespec){after_spring,500000000},after_spring)==1000);
    assert(ls_before_day(500,(struct timespec){after_spring-1,999000000},after_spring)==500);
    assert(ls_before_day(500,(struct timespec){after_spring+1,0},after_spring)==0);
    puts("listening clock: fresh reports, pause, seek, gap, wrap, qualified play passed");return 0;
}
