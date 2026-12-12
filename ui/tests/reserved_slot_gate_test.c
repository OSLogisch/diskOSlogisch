/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../reserved_slot_gate.h"
#include <assert.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
static rsg_gate gate=RSG_INIT;
static unsigned writes;
static void *writer(void *unused){
    (void)unused;
    for(unsigned i=0;i<10000;i++){
        unsigned t;
        while(!(t=rsg_claim(&gate)))sched_yield();
        assert(rsg_held(&gate,t));
        assert(!rsg_claim(&gate));
        writes++;
        assert(rsg_release(&gate,t));
    }
    return NULL;
}
int main(void){
    assert(!rsg_held(&gate,0) && !rsg_release(&gate,0));
    unsigned a=rsg_claim(&gate);assert(a && rsg_held(&gate,a));
    assert(!rsg_claim(&gate) && !rsg_release(&gate,a+2u));
    assert(rsg_release(&gate,a));
    unsigned b=rsg_claim(&gate);assert(b && b!=a);
    assert(!rsg_held(&gate,a) && !rsg_release(&gate,a));
    assert(rsg_held(&gate,b) && rsg_release(&gate,b));
    atomic_store(&gate.state,UINT_MAX-1u);
    unsigned last=rsg_claim(&gate);assert(last==UINT_MAX && rsg_release(&gate,last));
    unsigned first=rsg_claim(&gate);assert(first==1u && rsg_release(&gate,first));
    pthread_t workers[4];
    for(unsigned i=0;i<4;i++)assert(!pthread_create(&workers[i],NULL,writer,NULL));
    for(unsigned i=0;i<4;i++)assert(!pthread_join(workers[i],NULL));
    assert(writes==40000u);
    unsigned t=rsg_claim(&gate);assert(t && rsg_release(&gate,t));
    puts("reserved slot gate tests passed (40000 concurrent claims)");
    return 0;
}
