/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "../../ui/server_preview_process.h"
#include "../../ui/server_preview_connection.h"
#include <assert.h>
#include <time.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
static uint32_t tick(void){struct timespec t;assert(!clock_gettime(CLOCK_MONOTONIC,&t));return (uint32_t)((uint64_t)t.tv_sec*1000+t.tv_nsec/1000000);}
static void nap(void){usleep(10000);}
static void until(sp_process *p,enum sp_state want,const char *ip){
    uint32_t start=tick();
    while(p->state!=want&&(uint32_t)(tick()-start)<8000){sp_tick(p,tick(),ip);nap();}
    assert(p->state==want);
}
static void request_check(const sp_process *p,const char *method,const char *path,const char *expected){
    int fd=socket(AF_INET,SOCK_STREAM,0);assert(fd>=0);
    struct sockaddr_in a={.sin_family=AF_INET,.sin_port=htons(8080)};
    assert(inet_pton(AF_INET,"127.0.0.1",&a.sin_addr)==1);
    assert(connect(fd,(struct sockaddr*)&a,sizeof a)==0);
    char req[256];int n=snprintf(req,sizeof req,"%s %s HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nAuthorization: Bearer %s\r\nX-Server-Preview: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",method,path,p->code);
    assert(n>0&&(size_t)n<sizeof req&&write(fd,req,(size_t)n)==n);
    char body[2048];size_t used=0;
    while(used<sizeof body-1){ssize_t k=read(fd,body+used,sizeof body-1-used);if(k<0&&errno==EINTR)continue;assert(k>=0);if(!k)break;used+=(size_t)k;}
    body[used]=0;close(fd);assert(strstr(body,expected));
}
int main(int argc,char **argv){
    assert(argc==3);sp_process p;sp_init(&p);
    assert(sp_connection_supported(SP_CONNECTION_WIFI));
    assert(sp_connection_supported(SP_CONNECTION_HOTSPOT));
    assert(sp_connection_effective(SP_CONNECTION_WIFI)==SP_CONNECTION_WIFI);
    assert(sp_connection_effective(SP_CONNECTION_HOTSPOT)==SP_CONNECTION_HOTSPOT);
    assert(sp_connection_effective(-1)==SP_CONNECTION_WIFI);
    assert(!sp_connection_supported(-1));
    assert(!sp_connection_supported(SP_CONNECTION_COUNT));
    assert(sp_storage_value(NULL,257)==SP_STORAGE_FULL);
    assert(sp_storage_value("0",257)==SP_STORAGE_SD_READ);
    assert(sp_storage_value("1",257)==SP_STORAGE_SD_READ);
    assert(sp_storage_value("2",257)==SP_STORAGE_FULL);
    assert(sp_storage_value("3",257)==SP_STORAGE_FULL);
    assert(sp_storage_value("",257)==-1&&sp_storage_value("4",257)==-1);
    assert(sp_storage_value("2garbage",257)==-1&&sp_storage_value("-1",257)==-1);
    for(int storage=0;storage<SP_STORAGE_COUNT;storage++){
        assert(sp_storage_supported(storage,257));
        assert(!sp_storage_supported(storage,240)&&!sp_storage_supported(storage,0));
        assert(sp_storage_value(sp_storage_config(storage),257)==storage);
    }
    assert(!strcmp(sp_storage_config(SP_STORAGE_SD_READ),"1"));
    assert(!strcmp(sp_storage_config(SP_STORAGE_FULL),"2"));
    assert(!sp_storage_supported(SP_STORAGE_RAM,257)&&!sp_storage_config(SP_STORAGE_RAM));
    assert(!sp_storage_supported(-1,257)&&!sp_storage_supported(SP_STORAGE_COUNT,257));
    const unsigned up=IFF_UP|IFF_RUNNING;
    assert(sp_lan_ready(1,up,"192.168.1.24"));
    assert(sp_lan_ready(1,up,"172.20.10.2"));
    assert(sp_lan_ready(1,up,"10.0.0.4"));
    assert(!sp_lan_ready(0,up,"192.168.1.24"));
    assert(!sp_lan_ready(-1,up,"192.168.1.24"));
    assert(!sp_lan_ready(1,IFF_UP,"192.168.1.24"));
    assert(!sp_lan_ready(1,IFF_RUNNING,"192.168.1.24"));
    assert(!sp_lan_ready(1,up|IFF_LOOPBACK,"192.168.1.24"));
    assert(!sp_lan_ready(1,up,"127.0.0.1"));
    assert(!sp_lan_ready(1,up,"169.254.1.1"));
    assert(!sp_lan_ready(1,up,"8.8.8.8"));
    assert(!sp_lan_ready(1,up,NULL));
    assert(!sp_private_ip(NULL));
    assert(!sp_private_ip(" 192.168.1.24"));
    assert(!sp_private_ip("192.168.001.24"));
    assert(!sp_private_ip("192.168.4294967296.1"));
    assert(!sp_private_ip("192.168.+1.24"));
    assert(!sp_private_ip("192.168.1.24x"));
    assert(sp_start(&p,argv[1],argv[2],"8.8.8.8",tick())<0);
    assert(!sp_start(&p,argv[1],argv[2],"127.0.0.1",tick()));
    until(&p,SP_RUNNING,"127.0.0.1");
    assert(smn_code_ok(p.code)&&strcmp(p.url,"http://127.0.0.1:8080/")==0);
    assert(sp_start(&p,argv[1],argv[2],"127.0.0.1",tick())<0);
    request_check(&p,"POST","/api/mkdir?path=change","201 Created");
    sp_stop(&p,tick());assert(!p.code[0]);
    until(&p,SP_IDLE,"127.0.0.1");assert(!p.pid&&p.changed&&p.requested_stop);
    char made[4096];assert(snprintf(made,sizeof made,"%s/change",argv[2])<(int)sizeof made);assert(!rmdir(made));
    assert(!sp_start(&p,argv[1],argv[2],"127.0.0.1",tick()));
    until(&p,SP_RUNNING,"127.0.0.1");
    sp_tick(&p,tick(),"127.0.0.2");
    assert(p.state==SP_STOPPING);until(&p,SP_IDLE,"127.0.0.2");
    /* SD-specific children cannot use an arbitrary host test directory. */
    for(enum sp_access access=SP_SD_TEST_WRITE;access<=SP_SD_LIBRARY_WRITE;access++){
        assert(!sp_start_mode(&p,argv[1],argv[2],"127.0.0.1",tick(),access));
        until(&p,SP_FAILED,"127.0.0.1");assert(!p.pid&&!p.changed);
    }
    /* A UI with a blocked TERM signal must still get a graceful child stop. */
    sigset_t blocked,prior;sigemptyset(&blocked);sigaddset(&blocked,SIGTERM);
    assert(!sigprocmask(SIG_BLOCK,&blocked,&prior));
    assert(!sp_start_mode(&p,argv[1],argv[2],"127.0.0.1",tick(),SP_READ_ONLY));
    assert(!sigprocmask(SIG_SETMASK,&prior,NULL));
    until(&p,SP_RUNNING,"127.0.0.1");request_check(&p,"GET","/api/capabilities","\r\n\r\nread-only\n");sp_stop(&p,tick());until(&p,SP_IDLE,"127.0.0.1");assert(!p.changed);
    assert(!sp_start(&p,"/not/a/server",argv[2],"127.0.0.1",tick()));
    until(&p,SP_FAILED,"127.0.0.1");assert(!p.pid);
    /* A syntactically invalid readiness report must not become a clean
     * stop when the child handles TERM and exits successfully. */
    char fake[]="/tmp/diskos-server-fake-XXXXXX";int fd=mkstemp(fake);assert(fd>=0);
    const char script[]="#!/bin/sh\ntrap 'exit 0' TERM\nprintf 'URL wrong\\nCODE invalid\\n'\nwhile :; do :; done\n";
    assert(write(fd,script,sizeof script-1)==(ssize_t)(sizeof script-1));assert(!fchmod(fd,0700));assert(!close(fd));
    assert(!sp_start(&p,fake,argv[2],"127.0.0.1",tick()));
    until(&p,SP_FAILED,"127.0.0.1");assert(!p.pid&&p.start_failed);assert(!unlink(fake));
    /* The AP transport explicitly forwards the unlimited HTTP lifetime to
     * both production access paths, without changing station invocation. */
    char lifetime[]="/tmp/diskos-server-lifetime-XXXXXX";fd=mkstemp(lifetime);assert(fd>=0);
    const char lifetime_script[]="#!/bin/sh\n"
        "case \"$3\" in ap) [ \"$5\" = --hotspot-until-exit ] || exit 2;; station) [ \"$#\" = 4 ] || exit 2;; *) exit 2;; esac\n"
        "case \"$4\" in --sd-library-read|--managed-files|--managed-native) ;; *) exit 2;; esac\n"
        "trap 'exit 0' TERM\nprintf 'URL http://127.0.0.1:8080/\\nCODE ABCDEFGH2345\\n'\nwhile :; do sleep 1; done\n";
    assert(write(fd,lifetime_script,sizeof lifetime_script-1)==(ssize_t)(sizeof lifetime_script-1));
    assert(!fchmod(fd,0700)&&!close(fd));
    const enum sp_access modes[]={SP_SD_LIBRARY_READ,SP_MANAGED_FILES,SP_MANAGED_NATIVE};
    for(unsigned i=0;i<sizeof modes/sizeof modes[0];i++)for(int ap=0;ap<=1;ap++){
        assert(!sp_start_session_lifetime(&p,lifetime,ap?"ap":"station","127.0.0.1",tick(),modes[i],NULL,1,1,ap));
        until(&p,SP_RUNNING,"127.0.0.1");sp_stop(&p,tick());until(&p,SP_IDLE,"127.0.0.1");
    }
    assert(!unlink(lifetime));
    /* Recovery is an exit-status-only child: no URL, no listener and
     * independent of the now possibly disconnected station address. */
    assert(!sp_start_mode(&p,"/bin/true",argv[2],"127.0.0.1",tick(),SP_SD_RECOVER_ONLY));
    until(&p,SP_IDLE,NULL);assert(!p.pid&&!p.changed&&p.recovery_only);
    assert(!sp_start_mode(&p,"/bin/false",argv[2],"127.0.0.1",tick(),SP_SD_RECOVER_ONLY));
    until(&p,SP_FAILED,NULL);assert(!p.pid&&!p.changed);
    puts("PASS: process startup/readback, single instance, graceful stop, address loss, exec failure and recovery child");
    return 0;
}
