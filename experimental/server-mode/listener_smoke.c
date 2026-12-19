/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main server_main
#include "server.c"
#undef main
#include <assert.h>

int main(void){
    alarm(5);
    int fd[2];
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,fd)==0);
    assert(wait_listener(fd[0],now_ms()+20)==0);
    assert(write(fd[1],"x",1)==1);
    assert(wait_listener(fd[0],now_ms()+100)==1);
    close(fd[1]);
    assert(wait_listener(fd[0],now_ms()+100)==-1);
    close(fd[0]);
    assert(wait_listener(fd[0],now_ms()+100)==-1);
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,fd)==0);
    assert(signal(SIGTERM,stopped)!=SIG_ERR);
    sigset_t signals,previous;
    sigemptyset(&signals);sigaddset(&signals,SIGTERM);
    /* Queue SIGTERM before either kind of idle wait. ppoll must atomically
     * deliver it, rather than sleeping until a client or the session limit. */
    for(int hotspot=0;hotspot<=1;hotspot++){
        hotspot_until_exit=hotspot;stop=0;
        assert(sigprocmask(SIG_BLOCK,&signals,&previous)==0);
        assert(raise(SIGTERM)==0);
        assert(wait_listener(fd[0],now_ms()+1000)==0&&stop);
        assert(sigprocmask(SIG_SETMASK,&previous,NULL)==0);
    }
    close(fd[0]);close(fd[1]);
    puts("PASS: idle session expiry, listener faults, atomic Wi-Fi/hotspot termination");
    return 0;
}
