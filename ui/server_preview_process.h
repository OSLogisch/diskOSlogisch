/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Isolated preview child supervision; no SD handles, no shell, no stock IPC. */
#ifndef DISKOS_SERVER_PREVIEW_PROCESS_H
#define DISKOS_SERVER_PREVIEW_PROCESS_H
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <net/if.h>
#include <arpa/inet.h>
#include "server_manage_nav.h"

enum sp_state { SP_IDLE, SP_STARTING, SP_RUNNING, SP_STOPPING, SP_FAILED };
enum sp_access { SP_READ_ONLY, SP_RAM_WRITE, SP_NATIVE_PLAYLIST, SP_SD_TEST_WRITE, SP_SD_LIBRARY_READ, SP_SD_LIBRARY_WRITE, SP_MANAGED_FILES, SP_MANAGED_NATIVE, SP_SD_RECOVER_ONLY };
typedef struct {
    pid_t pid;int fd;enum sp_state state;uint32_t since;
    int changed,requested_stop,start_failed,drain_writes,recovery_only;
    size_t used;char output[160],url[64],code[33];
} sp_process;
static int sp_private_ip(const char *ip){
    struct in_addr addr;
    if(!ip||inet_pton(AF_INET,ip,&addr)!=1)return 0;
    uint32_t host=ntohl(addr.s_addr);
    unsigned a=host>>24,b=(host>>16)&255u;
    return a==10||(a==172&&b>=16&&b<=31)||(a==192&&b==168)||a==127;
}
/* Device LAN admission: a cached address alone is not proof of a live link.
 * Keep loopback accepted only by the isolated host process tests. */
static inline int sp_lan_ready(int connected,unsigned flags,const char *ip){
    return connected==1&&(flags&(IFF_UP|IFF_RUNNING))==(IFF_UP|IFF_RUNNING)&&
        !(flags&IFF_LOOPBACK)&&ip&&sp_private_ip(ip)&&strncmp(ip,"127.",4)!=0;
}
static void sp_init(sp_process *p){memset(p,0,sizeof *p);p->fd=-1;}
static void sp_close_pipe(sp_process *p){if(p->fd>=0){close(p->fd);p->fd=-1;}}
static void sp_clear_secrets(sp_process *p){memset(p->output,0,sizeof p->output);memset(p->code,0,sizeof p->code);memset(p->url,0,sizeof p->url);p->used=0;}
static void sp_stop(sp_process *p,uint32_t now){
    if(p->pid<=0)return;
    if(p->state!=SP_STOPPING){p->requested_stop=1;(void)kill(p->pid,SIGTERM);p->state=SP_STOPPING;p->since=now;sp_clear_secrets(p);}
}
static void sp_start_abort(sp_process *p,uint32_t now){p->start_failed=1;sp_stop(p,now);}
static int sp_start_session_lifetime(sp_process *p,const char *binary,const char *root,const char *ip,uint32_t now,enum sp_access access,const char *code,unsigned lp,unsigned tp,int until_exit){
    static const char *const flags[]={
        [SP_READ_ONLY]=NULL, [SP_RAM_WRITE]="--write-test", [SP_NATIVE_PLAYLIST]="--native-playlist-test",
        [SP_SD_TEST_WRITE]="--sd-write-test", [SP_SD_LIBRARY_READ]="--sd-library-read",
        [SP_SD_LIBRARY_WRITE]="--sd-library-write",
        [SP_MANAGED_FILES]="--managed-files",[SP_MANAGED_NATIVE]="--managed-native",
        [SP_SD_RECOVER_ONLY]="--sd-recover-only",
    };
    if((unsigned)access>=sizeof flags/sizeof flags[0]||p->pid>0||!sp_private_ip(ip))return -1;
    sp_init(p);
    int pipefd[2];
    if(pipe2(pipefd,O_CLOEXEC)<0)goto fail;
    if(fcntl(pipefd[0],F_SETFL,O_NONBLOCK)<0){close(pipefd[0]);close(pipefd[1]);goto fail;}
    long maxfd=sysconf(_SC_OPEN_MAX);
    if(maxfd<0||maxfd>1048576){close(pipefd[0]);close(pipefd[1]);goto fail;}
    /* Prepare environment before fork: the UI has worker threads. */
    char view_env[96],code_env[64];char *envp[]={view_env,NULL,NULL};
    int managed=access==SP_MANAGED_FILES||access==SP_MANAGED_NATIVE;
    if(managed){
        snprintf(view_env,sizeof view_env,"DISKOS_MANAGE_VIEW=%s/%u/%u",access==SP_MANAGED_NATIVE?"native":"files",lp,tp);
        if(code&&*code){snprintf(code_env,sizeof code_env,"DISKOS_MANAGE_CODE=%s",code);envp[1]=code_env;}
    }
    pid_t parent=getpid(),child=fork();
    if(child<0){close(pipefd[0]);close(pipefd[1]);goto fail;}
    if(!child){
        /* The UI may block or ignore signals. The helper must be stoppable
         * before exec and must not inherit a blocked shutdown signal. */
        struct sigaction sa={.sa_handler=SIG_DFL};sigemptyset(&sa.sa_mask);
        if(sigaction(SIGTERM,&sa,NULL)<0||sigaction(SIGINT,&sa,NULL)<0||
           sigaction(SIGHUP,&sa,NULL)<0)_exit(126);
        sigset_t mask;sigemptyset(&mask);
        if(sigprocmask(SIG_SETMASK,&mask,NULL)<0)_exit(126);
        int parent_signal=access==SP_SD_TEST_WRITE||access==SP_SD_LIBRARY_WRITE||access==SP_MANAGED_FILES||access==SP_SD_RECOVER_ONLY?SIGTERM:SIGKILL;
        if(prctl(PR_SET_PDEATHSIG,parent_signal)<0||getppid()!=parent)_exit(126);
        close(pipefd[0]);
        if(dup2(pipefd[1],STDOUT_FILENO)<0)_exit(126);
        if(pipefd[1]!=STDOUT_FILENO)close(pipefd[1]);
        /* Do not inherit player sockets, SD fds, etc. Older kernels lack close_range. */
        int closed=0;
#ifdef SYS_close_range
        closed=syscall(SYS_close_range,3u,~0u,0u)==0;
#endif
        if(!closed)for(int fd=3;fd<maxfd;fd++)close(fd);
        char *const argv[]={(char*)binary,(char*)ip,(char*)"8080",(char*)root,(char*)flags[access],until_exit&&(access==SP_SD_LIBRARY_READ||access==SP_SD_LIBRARY_WRITE||managed)?(char*)"--hotspot-until-exit":NULL,NULL};
        if(managed)execve(binary,argv,envp);else execv(binary,argv);
        _exit(127);
    }
    close(pipefd[1]);p->pid=child;p->fd=pipefd[0];p->since=now;p->state=SP_STARTING;
    p->recovery_only=access==SP_SD_RECOVER_ONLY;
    p->drain_writes=access==SP_SD_TEST_WRITE||access==SP_SD_LIBRARY_WRITE||access==SP_MANAGED_FILES||p->recovery_only;
    return 0;
fail:p->state=SP_FAILED;return -1;
}
static inline int sp_start_session(sp_process *p,const char *binary,const char *root,const char *ip,uint32_t now,enum sp_access access,const char *code,unsigned lp,unsigned tp){
    return sp_start_session_lifetime(p,binary,root,ip,now,access,code,lp,tp,0);
}
static inline int sp_start_mode(sp_process *p,const char *binary,const char *root,const char *ip,uint32_t now,enum sp_access access){return sp_start_session(p,binary,root,ip,now,access,NULL,1,1);}
static inline int sp_start(sp_process *p,const char *binary,const char *root,const char *ip,uint32_t now){return sp_start_mode(p,binary,root,ip,now,SP_RAM_WRITE);}
static void sp_tick(sp_process *p,uint32_t now,const char *expected_ip){
    if(p->pid<=0)return;
    int status=0;pid_t r=waitpid(p->pid,&status,WNOHANG);
    if(r==p->pid||(r<0&&errno==ECHILD)){
        int code=r>0&&WIFEXITED(status)?WEXITSTATUS(status):-1;
        int clean=p->recovery_only?code==0&&!p->start_failed:(code==0||code==10)&&p->state!=SP_STARTING&&!p->start_failed;
        p->changed=clean&&code==10;
        p->pid=0;sp_close_pipe(p);sp_clear_secrets(p);p->state=clean?SP_IDLE:SP_FAILED;return;
    }
    /* The recovery-only child has no listener or readiness output. It
     * owns a bounded journal transaction, not a network session. */
    if(p->recovery_only)return;
    if(p->state==SP_STOPPING){
        if(!p->drain_writes&&(uint32_t)(now-p->since)>=2500)(void)kill(p->pid,SIGKILL);
        return;
    }
    if(!expected_ip||!sp_private_ip(expected_ip)){sp_stop(p,now);return;}
    char expected[64];snprintf(expected,sizeof expected,"http://%s:8080/",expected_ip);
    if(p->state==SP_RUNNING){if(strcmp(p->url,expected))sp_stop(p,now);return;}
    if((uint32_t)(now-p->since)>=(p->drain_writes?120000u:5000u)){sp_start_abort(p,now);return;}
    if(p->fd<0){sp_start_abort(p,now);return;}
    ssize_t n=read(p->fd,p->output+p->used,sizeof p->output-1-p->used);
    if(n<0&&(errno==EAGAIN||errno==EINTR))return;
    if(n<=0){sp_start_abort(p,now);return;}
    p->used+=(size_t)n;p->output[p->used]=0;
    char *first=strchr(p->output,'\n'),*second=first?strchr(first+1,'\n'):NULL;
    if(!second){if(p->used==sizeof p->output-1)sp_start_abort(p,now);return;}
    *first=0;*second=0;
    const char *line=first+1;
    if(strncmp(p->output,"URL ",4)||strcmp(p->output+4,expected)||strncmp(line,"CODE ",5)||!smn_code_ok(line+5)){sp_start_abort(p,now);return;}
    snprintf(p->url,sizeof p->url,"%s",expected);memcpy(p->code,line+5,SMN_CODE_LEN+1);
    memset(p->output,0,sizeof p->output);p->used=0;
    sp_close_pipe(p);p->state=SP_RUNNING;
}
#endif
