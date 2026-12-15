/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "../../ui/server_preview_process.h"
#include <assert.h>
#include <time.h>
#include <stdlib.h>
static uint32_t tick(void){struct timespec t;assert(!clock_gettime(CLOCK_MONOTONIC,&t));return (uint32_t)((uint64_t)t.tv_sec*1000+t.tv_nsec/1000000);}
static void nap(void){usleep(10000);}
static void until(sp_process *p,enum sp_state want,const char *ip){
    uint32_t start=tick();
    while(p->state!=want&&(uint32_t)(tick()-start)<8000){sp_tick(p,tick(),ip);nap();}
    assert(p->state==want);
}
int main(int argc,char **argv){
    assert(argc==3);sp_process p;sp_init(&p);
    assert(sp_start(&p,argv[1],argv[2],"8.8.8.8",tick())<0);
    assert(!sp_start(&p,argv[1],argv[2],"127.0.0.1",tick()));
    until(&p,SP_RUNNING,"127.0.0.1");
    assert(strlen(p.code)==32&&strcmp(p.url,"http://127.0.0.1:8080/")==0);
    assert(sp_start(&p,argv[1],argv[2],"127.0.0.1",tick())<0);
    sp_stop(&p,tick());assert(!p.code[0]);
    until(&p,SP_IDLE,"127.0.0.1");assert(!p.pid);
    assert(!sp_start(&p,argv[1],argv[2],"127.0.0.1",tick()));
    until(&p,SP_RUNNING,"127.0.0.1");
    sp_tick(&p,tick(),"127.0.0.2");
    assert(p.state==SP_STOPPING);until(&p,SP_IDLE,"127.0.0.2");
    assert(!sp_start_mode(&p,argv[1],argv[2],"127.0.0.1",tick(),0));
    until(&p,SP_RUNNING,"127.0.0.1");sp_stop(&p,tick());until(&p,SP_IDLE,"127.0.0.1");
    assert(!sp_start(&p,"/not/a/server",argv[2],"127.0.0.1",tick()));
    until(&p,SP_FAILED,"127.0.0.1");assert(!p.pid);
    puts("PASS: process startup/readback, single instance, graceful stop, address loss, exec failure");
    return 0;
}
