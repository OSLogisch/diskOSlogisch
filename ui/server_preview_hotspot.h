/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent AP transport. No Source, SD, HTTP or playlist ownership here.
 * The existing SSH-qualified supplicant transaction lives in hotspot-proof.sh.
 * The UI only requests an idle station-worker boundary and supervises it. */
#define SH_HELPER SP_BASE "/hotspot-proof.sh"
static lv_timer_t *hotspot_timer;
static pid_t hotspot_pid;
static int hotspot_state,hotspot_failed,hotspot_error,hotspot_recovery_warned,hotspot_stop_sent;
static uint32_t hotspot_since,hotspot_stop_began,hotspot_start_limit;
static uint32_t hotspot_idle_since,hotspot_idle_ms;
static char hotspot_password[25];

static int hotspot_read(const char *name,char *buf,size_t cap){
    char path[128];snprintf(path,sizeof path,SH_BASE "/%s",name);
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return 0;
    struct stat st;ssize_t n=-1;
    if(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&
       (st.st_mode&0777)==0600&&st.st_nlink==1&&st.st_size>0&&(uint64_t)st.st_size<cap)
        n=read(fd,buf,cap-1);
    close(fd);if(n<=0)return 0;buf[n]=0;return 1;
}
static int hotspot_fenced(void){
    struct stat st;return lstat(SH_FENCE,&st)==0||errno!=ENOENT;
}
int modes_hotspot_state(void){
    return hotspot_state==HOTSPOT_OFF&&hotspot_fenced()?HOTSPOT_RECOVERY:hotspot_state;
}
int modes_hotspot_ready(void){
    char state[32];
    if(hotspot_state!=HOTSPOT_ACTIVE||hotspot_pid<=0||!hotspot_fenced())return 0;
    /* A dead supervisor can leave AP_ACTIVE behind until the recovery
     * watchdog runs. Observe child exit without consuming waitpid ownership. */
    siginfo_t info={0};
    if(waitid(P_PID,(id_t)hotspot_pid,&info,WEXITED|WNOHANG|WNOWAIT)<0||info.si_pid)return 0;
    return hotspot_read("state",state,sizeof state)&&!strcmp(state,"AP_ACTIVE\n");
}
const char *modes_hotspot_password(void){return hotspot_password;}
int modes_hotspot_busy(void){
    if(!hotspot_timer||hotspot_recovery_warned)return 0;
    /* This helper owns no SD handles. Give radio restoration a short grace
     * period, not the SD writer's entire 8-second shutdown budget. The radio
     * remains fenced and the supervisor is still observed until it exits. */
    if(hotspot_state==HOTSPOT_STOPPING||hotspot_state==HOTSPOT_RECOVERY)
        return (uint32_t)(lv_tick_get()-hotspot_stop_began)<4000u;
    return 1;
}
static void hotspot_set_state(int state){
    if(state==hotspot_state)return;
    if(state==HOTSPOT_STOPPING&&hotspot_state!=HOTSPOT_RECOVERY)
        hotspot_stop_began=lv_tick_get();
    hotspot_state=state;
    if(hotspot_timer)lv_timer_set_period(hotspot_timer,state==HOTSPOT_ACTIVE?1000:200);
    if(state!=HOTSPOT_ACTIVE)memset(hotspot_password,0,sizeof hotspot_password);
    wifi_hotspot_refresh();
}
static int hotspot_credentials(void){
    char pw[32]={0};
    int ok=hotspot_read("password",pw,sizeof pw)&&strlen(pw)==25&&pw[24]=='\n';
    for(int i=0;ok&&i<24;i++)if(!strchr("0123456789abcdef",pw[i]))ok=0;
    if(ok){memcpy(hotspot_password,pw,24);hotspot_password[24]=0;}
    memset(pw,0,sizeof pw);return ok;
}
/* Persist only the AP PSK, never normal WLAN profiles or WebUI access codes.
 * Atomic publish in the private data directory; reject corrupt/insecure files
 * rather than silently changing the password on every startup. */
#ifndef SH_PASSWORD_DIR
#define SH_PASSWORD_DIR "/usr/data"
#endif
#define SH_PASSWORD_PATH SH_PASSWORD_DIR "/diskos-hotspot-password"
static int hotspot_password_valid(void){
    int fd=open(SH_PASSWORD_PATH,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return errno==ENOENT?0:-1;
    struct stat st;char buf[26];ssize_t n=-1;
    if(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&
       (st.st_mode&0777)==0600&&st.st_nlink==1&&st.st_size==25)
        n=read(fd,buf,sizeof buf);
    close(fd);
    int valid=n==25&&buf[24]=='\n';
    for(int i=0;valid&&i<24;i++)if(!strchr("0123456789abcdef",buf[i])||buf[i]==0)valid=0;
    memset(buf,0,sizeof buf);return valid?1:-1;
}
static int hotspot_password_prepare(void){
    int valid=hotspot_password_valid();
    if(valid!=0)return valid==1;
    unsigned char random[12];size_t used=0;
    int fd=open("/dev/urandom",O_RDONLY|O_CLOEXEC);
    if(fd<0)return 0;
    while(used<sizeof random){
        ssize_t n=read(fd,random+used,sizeof random-used);
        if(n<0&&errno==EINTR)continue;
        if(n<=0){close(fd);return 0;}
        used+=(size_t)n;
    }
    close(fd);
    char pw[26],tmp[]=SH_PASSWORD_PATH ".XXXXXX";
    for(size_t i=0;i<sizeof random;i++)snprintf(pw+2*i,3,"%02x",(unsigned)random[i]);
    pw[24]='\n';pw[25]=0;
    fd=mkstemp(tmp);
    if(fd<0){memset(pw,0,sizeof pw);return 0;}
    int ok=fchmod(fd,0600)==0&&write(fd,pw,25)==25&&fsync(fd)==0;
    if(close(fd)!=0)ok=0;
    memset(pw,0,sizeof pw);memset(random,0,sizeof random);
    /* Only the single UI controller writes this file. Publish by rename so
     * a crash cannot leave the live credential with a second hard link. */
    int published=0;
    if(ok){
        int existing=hotspot_password_valid();
        if(existing==0){published=rename(tmp,SH_PASSWORD_PATH)==0;if(!published)ok=0;}
        else if(existing<0)ok=0;
    }
    if(!published&&unlink(tmp)!=0)ok=0;
    int dir=open(SH_PASSWORD_DIR,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(dir<0)return 0;
    if(fsync(dir)!=0)ok=0;
    close(dir);
    return ok&&hotspot_password_valid()==1;
}
static int hotspot_launch(int cold){

    long maxfd=sysconf(_SC_OPEN_MAX);if(maxfd<0||maxfd>1048576)return 0;
    pid_t parent=getpid(),child=fork();if(child<0)return 0;
    if(!child){
        struct sigaction sa={.sa_handler=SIG_DFL};sigemptyset(&sa.sa_mask);
        if(sigaction(SIGTERM,&sa,NULL)<0||sigaction(SIGHUP,&sa,NULL)<0||sigaction(SIGINT,&sa,NULL)<0)_exit(126);
        sigset_t mask;sigemptyset(&mask);if(sigprocmask(SIG_SETMASK,&mask,NULL)<0)_exit(126);
        if(prctl(PR_SET_PDEATHSIG,SIGTERM)<0||getppid()!=parent)_exit(126);
        int nullfd=open("/dev/null",O_RDWR);
        if(nullfd<0||dup2(nullfd,0)<0||dup2(nullfd,1)<0||dup2(nullfd,2)<0)_exit(126);
        int closed=0;
#ifdef SYS_close_range
        closed=syscall(SYS_close_range,3u,~0u,0u)==0;
#endif
        if(!closed)for(int fd=3;fd<maxfd;fd++)close(fd);
        execl("/bin/sh","sh",SH_HELPER,cold?"ui-off":"ui","until-exit","network",(char*)NULL);_exit(127);
    }
    hotspot_pid=child;return 1;
}
/* Preserve the helper's non-secret exit phase across rollback. Never expose
 * raw supplicant output or credentials. */
static const char *hotspot_failure_reason(int code){
    switch(code){
    case 20:return "H20: Setup missing";
    case 21:return "H21: WLAN ownership refused";
    case 22:return "H22: Radio not ready";
    case 23:return "H23: Supplicant failed";
    case 24:return "H24: Network safety check";
    case 25:return "H25: AP setup failed";
    case 26:return "H26: DHCP failed";
    case 27:return "H27: Server failed";
    case 28:return "H28: Hotspot connection lost";
    case 29:return "H29: Restore uncertain";
    case 31:return "H31: AP capability unavailable";
    case 32:return "H32: WLAN config check failed";
    case 33:return "H33: SD handoff failed";
    case 34:return "H34: Startup timed out";
    case 35:return "H35: WLAN worker not ready";
    case 36:case 126:case 127:return "H36: Cannot start helper";
    case WIFI_HOTSPOT_WAIT_EDITS:return "H37: WLAN changes pending";
    case WIFI_HOTSPOT_WAIT_START:return "H38: WLAN start pending";
    case WIFI_HOTSPOT_WAIT_OFF:return "H39: WLAN still shutting down";
    case WIFI_HOTSPOT_WAIT_INTENT:return "H40: WLAN state pending";
    case 46:return "H46: AP readiness timed out";
    case 47:return "H47: DHCP port busy";
    case 48:return "H48: DHCP fallback failed";
    case 49:return "H49: DHCP check unavailable";
    case 50:return "H50: Hotspot password unavailable";
    default:return "H01: Helper failed";
    }
}
static void hotspot_fail(int code){
    hotspot_failed=1;
    if(!hotspot_error)hotspot_error=code?code:1;
}
static void hotspot_finish(void){
    /* Do not unpark a station worker under an uncertain supervisor. Its
     * boot fence remains authoritative even if the UI is restarted. */
    if(hotspot_fenced()){
        hotspot_set_state(HOTSPOT_RECOVERY);
        return;
    }
    wifi_hotspot_end();
    lv_timer_del(hotspot_timer);hotspot_timer=NULL;
    power_set_hold(POWER_HOLD_HOTSPOT,0);
    hotspot_set_state(HOTSPOT_OFF);
    if(hotspot_failed){
        char msg[96];
        snprintf(msg,sizeof msg,"%s\nWLAN restored",hotspot_failure_reason(hotspot_error));
        ui_toast(msg);
    }
}
void modes_hotspot_stop(void){
    if(!hotspot_timer||hotspot_state==HOTSPOT_STOPPING||hotspot_state==HOTSPOT_RECOVERY)return;
    /* Server owns its own SD lifecycle. No user-requested AP teardown until
     * that independent session has drained and returned Local. */
    hotspot_set_state(HOTSPOT_STOPPING);
    hotspot_since=lv_tick_get();hotspot_stop_sent=0;
    if(modes_server_active())modes_server_stop();
}
static void hotspot_update(lv_timer_t *timer){
    (void)timer;uint32_t now=lv_tick_get();
    if(power_shutdown_phase()!=PW_OFF)
        modes_hotspot_stop();
    if(hotspot_pid>0){
        int status=0;pid_t r=waitpid(hotspot_pid,&status,WNOHANG);
        if(r==hotspot_pid||(r<0&&errno==ECHILD)){
            hotspot_pid=0;
            if(r<0||!WIFEXITED(status))hotspot_fail(1);
            else if(WEXITSTATUS(status)!=0)hotspot_fail(WEXITSTATUS(status));
            else if(hotspot_state==HOTSPOT_STARTING)hotspot_fail(1);
            hotspot_set_state(HOTSPOT_STOPPING);
            hotspot_since=now;
            if(modes_server_active())modes_server_stop();
        }
    }
    if(hotspot_state==HOTSPOT_STARTING){
        if(!hotspot_pid){
            int result=wifi_hotspot_result();
            if(result<0||(result==0&&(uint32_t)(now-hotspot_since)>25000u)){
                int reason=wifi_hotspot_block_reason();
                hotspot_fail(reason?reason:WIFI_HOTSPOT_WAIT_WORKER);modes_hotspot_stop();
            }
            else if(result>0){
                if(!hotspot_launch(result==2)){hotspot_fail(36);modes_hotspot_stop();}
                else {
                    hotspot_since=now;
                    /* Include the bounded cold owner-settle steps and the
                     * verified factory DHCP handoff, not just AP/DHCP readiness. */
                    hotspot_start_limit=result==2?75000u:45000u;
                }
            }
        }else{
            char status[32];
            if(hotspot_fenced()&&hotspot_read("state",status,sizeof status)&&!strcmp(status,"AP_ACTIVE\n")&&hotspot_credentials())
                {hotspot_idle_since=now;hotspot_set_state(HOTSPOT_ACTIVE);}
            else if((uint32_t)(now-hotspot_since)>hotspot_start_limit){hotspot_fail(34);modes_hotspot_stop();}
        }
    }
    if(hotspot_state==HOTSPOT_ACTIVE){
        if(!modes_hotspot_ready())modes_hotspot_stop();
        else if(modes_server_active())hotspot_idle_since=now;
        else if(hotspot_idle_ms&&(uint32_t)(now-hotspot_idle_since)>=hotspot_idle_ms)
            modes_hotspot_stop();
    }
    if(hotspot_state==HOTSPOT_STOPPING){
        if(modes_server_active())return;
        if(hotspot_pid>0){
            /* The supervisor drains DHCP and restores station state. Never
             * SIGKILL it; its recovery watchdog handles unexpected death. */
            if(!hotspot_stop_sent){kill(hotspot_pid,SIGTERM);hotspot_stop_sent=1;hotspot_since=now;}
            else if(!hotspot_recovery_warned&&(uint32_t)(now-hotspot_since)>30000u){
                hotspot_recovery_warned=1;power_set_hold(POWER_HOLD_HOTSPOT,0);
                ui_toast("Hotspot restoration delayed; reboot if needed");
            }
            return;
        }
        hotspot_since=now;hotspot_recovery_warned=0;hotspot_finish();
    }else if(hotspot_state==HOTSPOT_RECOVERY){
        if(!hotspot_fenced())hotspot_finish();
        else if(!hotspot_recovery_warned&&(uint32_t)(now-hotspot_since)>30000u){
            /* Continue observing the fence; do not obstruct SD-safe poweroff. */
            hotspot_recovery_warned=1;
            power_set_hold(POWER_HOLD_HOTSPOT,0);ui_toast("Hotspot restoration uncertain; reboot");
        }
    }
}
void modes_hotspot_toggle(void){
    if(hotspot_state==HOTSPOT_ACTIVE||hotspot_state==HOTSPOT_STARTING){modes_hotspot_stop();return;}
    if(modes_hotspot_state()!=HOTSPOT_OFF||modes_server_active()||!ui_server_preview_can_start()){
        ui_toast("Close Server Mode or wait for WLAN");return;
    }
    if(fw_os_ver()!=257){ui_toast("Hotspot requires V2.57");return;}
#ifdef DISKOS_SERVER_BUNDLED
    if(!sp_prepare_bundled()){ui_toast("Hotspot files unavailable");return;}
#endif
    if(!sp_binary_ready()||!sp_scratch_ready()||!sp_secure_path(SH_HELPER,0)){
        ui_toast("Hotspot files unavailable");return;
    }
    if(!hotspot_password_prepare()){ui_toast(hotspot_failure_reason(50));return;}
    hotspot_timer=lv_timer_create(hotspot_update,200,NULL);
    if(!hotspot_timer){ui_toast("Hotspot timer unavailable");return;}
    if(!wifi_hotspot_begin()){
        lv_timer_del(hotspot_timer);hotspot_timer=NULL;ui_toast("WLAN busy; try again");return;
    }
    hotspot_failed=hotspot_error=hotspot_recovery_warned=hotspot_stop_sent=0;hotspot_since=lv_tick_get();
    hotspot_idle_ms=(uint32_t)strtoul(sp_hotspot_duration_seconds(cfg_get_int(SP_HOTSPOT_DURATION_KEY,SP_HOTSPOT_DURATION_DEFAULT)),NULL,10)*1000u;
    power_set_hold(POWER_HOLD_HOTSPOT,1);hotspot_set_state(HOTSPOT_STARTING);
}
