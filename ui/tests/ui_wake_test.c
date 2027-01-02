/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "../ui_wake.c"
#include "../idle_view_work.h"
#include <assert.h>
#include <pthread.h>
#include <sys/ioctl.h>

static void *producer(void *arg){
    unsigned topic=(unsigned)(uintptr_t)arg;
    for(int i=0;i<10000;i++) ui_wake_signal(topic);
    return NULL;
}
int main(void){
    assert(view_work_on(1,7,7));
    assert(!view_work_on(0,7,7) && !view_work_on(1,0,7));
    assert(qs_repaint_needed(0,0,0,0,0));
    assert(!qs_repaint_needed(1,1,1,123,123));
    assert(qs_repaint_needed(1,1,0,123,123));
    assert(qs_repaint_needed(1,1,1,123,124));
    assert(weather_work_needed(0,0,0,0,0)==0);
    assert(weather_work_needed(0,1,0,0,0)==1);
    assert(weather_work_needed(0,0,1,0,0)==1);
    assert(weather_work_needed(0,0,0,1,0)==1);
    assert(weather_work_needed(0,0,0,0,1)==1);
    assert(weather_work_needed(1,0,0,0,0)==1);
    assert(weather_idle_delay(600000,0,1,0,0,0)==60000);
    assert(weather_idle_delay(600000,599000,1,0,0,0)==1000);
    assert(weather_idle_delay(20000,5000,0,0,0,0)==15000);
    assert(weather_idle_delay(600000,0,-1,0,0,0)==1000);
    assert(weather_idle_delay(600000,0,1,1,0,0)==30000);
    assert(weather_idle_delay(600000,0,1,0,1,0)==30000);
    assert(weather_idle_delay(600000,0,1,0,0,1)==100);

    assert(ui_brightness_poll_needed(0,0));
    assert(ui_brightness_poll_needed(0,1));
    assert(ui_brightness_poll_needed(1,0));
    assert(!ui_brightness_poll_needed(1,1));
    ui_wake_signal(UI_WAKE_SCAN);
    assert(ui_wake_init()==0);
    assert(ui_wake_take()==UI_WAKE_SCAN);
    ui_wake_signal(UI_WAKE_SONGINFO);ui_wake_signal(UI_WAKE_WEATHER);
    assert(ui_wake_take()==(UI_WAKE_SONGINFO|UI_WAKE_WEATHER));
    assert(ui_wake_topics(UI_WAKE_WEATHER|UI_WAKE_SONGINFO)==(UI_WAKE_WEATHER|UI_WAKE_SONGINFO));
    pthread_t a,b;
    assert(!pthread_create(&a,NULL,producer,(void *)(uintptr_t)UI_WAKE_IPC));
    assert(!pthread_create(&b,NULL,producer,(void *)(uintptr_t)UI_WAKE_ART));
    assert(!pthread_join(a,NULL) && !pthread_join(b,NULL));
    int bytes=0;
    assert(!ioctl(wake_pipe[0],FIONREAD,&bytes) && bytes==1);
    assert(ui_wake_take()==(UI_WAKE_IPC|UI_WAKE_ART));
    for(int i=0;i<100;i++){
        assert(!pthread_create(&a,NULL,producer,(void *)(uintptr_t)UI_WAKE_QUEUE));
        unsigned seen=ui_wake_take();
        ui_wake_wait(ui_wake_now()+100,NULL,0);
        seen|=ui_wake_take();
        assert(!pthread_join(a,NULL));
        seen|=ui_wake_take();
        assert(seen==UI_WAKE_QUEUE);
    }
    assert(ui_wake_take()==0);
    close(wake_pipe[0]);close(wake_pipe[1]);
    return 0;
}
