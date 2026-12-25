/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the actual UI supervisor, without LVGL, radio, SD or real processes. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../../ui/modes.h"
#include "../../ui/wifi.h"
#include "../../ui/server_preview_connection.h"

#define SP_BASE SH_BASE
#define SH_FENCE SH_BASE "/fence"
enum { PW_OFF, POWER_HOLD_HOTSPOT=32 };
typedef struct { int period; } lv_timer_t;
static lv_timer_t timer;
static uint32_t now=100;
static int blocker,lease,ended,server,server_stops,kills,exited,exit_code,hold,shutdown,refreshes;
static char last_toast[128];
static int duration_choice=SP_HOTSPOT_DURATION_DEFAULT;
static lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *),int period,void *data){
    (void)cb;(void)data;timer.period=period;return &timer;
}
static void lv_timer_set_period(lv_timer_t *t,int period){t->period=period;}
static void lv_timer_del(lv_timer_t *t){assert(t==&timer);t->period=0;}
static uint32_t lv_tick_get(void){return now;}
void wifi_hotspot_refresh(void){refreshes++;}
static void power_set_hold(int bit,int on){assert(bit==POWER_HOLD_HOTSPOT);hold=on;}
static int power_shutdown_phase(void){return shutdown;}
static void ui_toast(const char *msg){assert(msg&&*msg);snprintf(last_toast,sizeof last_toast,"%s",msg);}
int modes_server_active(void){return server;}
void modes_server_stop(void){server_stops++;}
int wifi_hotspot_begin(void){return 1;}
int wifi_hotspot_result(void){return lease;}
int wifi_hotspot_block_reason(void){return blocker;}
void wifi_hotspot_end(void){ended++;}
int ui_server_preview_can_start(void){return 1;}
static int fw_os_ver(void){return 257;}
static int sp_binary_ready(void){return 1;}
static int sp_scratch_ready(void){return 1;}
static int sp_secure_path(const char *p,int dir){(void)p;(void)dir;return 1;}
static int cfg_get_int(const char *key,int def){return !strcmp(key,SP_HOTSPOT_DURATION_KEY)?duration_choice:def;}
static pid_t fake_fork(void){return 4242;}
static pid_t fake_waitpid(pid_t pid,int *status,int options){
    assert(pid==4242&&options==WNOHANG);*status=exit_code<<8;return exited?pid:0;
}
int fake_waitid(idtype_t type,id_t pid,siginfo_t *info,int options){
    assert(type==P_PID&&pid==4242&&options==(WEXITED|WNOHANG|WNOWAIT));
    info->si_pid=exited?4242:0;return 0;
}
static int fake_kill(pid_t pid,int sig){assert(pid==4242&&sig==SIGTERM);kills++;return 0;}
#define fork fake_fork
#define waitpid fake_waitpid
#define waitid fake_waitid
#define kill fake_kill
#define SH_PASSWORD_DIR SH_BASE
#include "../../ui/server_preview_hotspot.h"
#undef fork
#undef waitpid
#undef waitid
#undef kill

static void write_private(const char *path,const char *content){
    int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0600);assert(fd>=0);
    size_t n=strlen(content);assert(write(fd,content,n)==(ssize_t)n);assert(!close(fd));
}
static void tick(void){now+=200;hotspot_update(&timer);}
static void start_active(void){
    lease=1;exited=0;shutdown=0;
    modes_hotspot_toggle();assert(modes_hotspot_state()==HOTSPOT_STARTING&&hold);
    tick();assert(hotspot_pid==4242);
    write_private(SH_FENCE,"4242 100\n");
    write_private(SH_BASE "/state","AP_ACTIVE\n");
    write_private(SH_BASE "/password","0123456789abcdef01234567\n");
    tick();assert(modes_hotspot_ready()&&modes_hotspot_state()==HOTSPOT_ACTIVE);
    assert(strlen(modes_hotspot_password())==24);
}
static void finish(void){
    assert(!unlink(SH_FENCE));exited=1;tick();
    assert(modes_hotspot_state()==HOTSPOT_OFF&&!hold&&!modes_hotspot_busy());
    assert(!modes_hotspot_password()[0]);
}
int main(void){
    assert(hotspot_password_prepare()&&hotspot_password_valid()==1);
    char first[26],second[26];
    int fd=open(SH_PASSWORD_PATH,O_RDONLY);assert(fd>=0&&read(fd,first,25)==25);close(fd);
    assert(hotspot_password_prepare());
    fd=open(SH_PASSWORD_PATH,O_RDONLY);assert(fd>=0&&read(fd,second,25)==25);close(fd);
    assert(!memcmp(first,second,25));
    /* Cancellation before the worker grants a lease never signals a daemon. */
    modes_hotspot_toggle();assert(modes_hotspot_state()==HOTSPOT_STARTING);
    tick();assert(!hotspot_pid);
    modes_hotspot_toggle();tick();assert(ended==1&&!kills&&!hold);
    /* AP stays up while the independent server drains. */
    start_active();server=1;int stops=server_stops;
    modes_hotspot_stop();tick();assert(server_stops==stops+1&&!kills);
    server=0;tick();assert(kills==1&&modes_hotspot_busy());
    /* A hung network-only process must not defeat the 8-second SD shutdown
     * deadline. Its radio lease nonetheless remains fenced. */
    now+=6000;tick();assert(!modes_hotspot_busy());assert(ended==1&&kills==1);
    now+=30000;tick();assert(!hold&&hotspot_recovery_warned&&ended==1&&kills==1);
    finish();assert(ended==2);
    /* A dead child with a stale AP_ACTIVE file must not admit Server Mode. */
    start_active();exited=1;assert(!modes_hotspot_ready());
    tick();assert(modes_hotspot_state()==HOTSPOT_RECOVERY&&ended==2);
    assert(!unlink(SH_FENCE));tick();assert(ended==3&&!hold);
    /* Deadline before the lease is granted returns to station without mutation. */
    lease=0;exited=0;modes_hotspot_toggle();now+=26000;tick();
    assert(modes_hotspot_state()==HOTSPOT_OFF&&ended==4&&kills==1);
    assert(strstr(last_toast,"H35")&&strstr(last_toast,"WLAN restored"));
    /* Admission timeout exposes the exact guard, not another generic H35. */
    blocker=WIFI_HOTSPOT_WAIT_EDITS;
    modes_hotspot_toggle();now+=26000;tick();
    assert(modes_hotspot_state()==HOTSPOT_OFF&&strstr(last_toast,"H37")&&!hotspot_pid&&kills==1);
    blocker=0;
    /* Physical failures must survive rollback, including failures that exit
     * before any AP credentials were published. A new attempt resets them. */
    lease=1;exited=0;exit_code=0;
    modes_hotspot_toggle();tick();assert(hotspot_pid==4242);
    exit_code=46;exited=1;tick();
    assert(modes_hotspot_state()==HOTSPOT_OFF&&strstr(last_toast,"H46"));
    exited=0;exit_code=0;modes_hotspot_toggle();tick();
    now+=31000;tick();assert(hotspot_state==HOTSPOT_STARTING&&kills==1);
    now+=15000;tick();assert(hotspot_error==34&&kills==2);
    exited=1;exit_code=26;tick();
    assert(modes_hotspot_state()==HOTSPOT_OFF&&strstr(last_toast,"H34"));
    /* Cold helper can legitimately spend >30s across rfkill, interface,
     * private supplicant, AP and DHCP attempts. Warm remains bounded at 45s. */
    lease=2;exited=0;exit_code=0;modes_hotspot_toggle();tick();
    now+=31000;tick();assert(hotspot_state==HOTSPOT_STARTING&&kills==2);
    now+=45000;tick();assert(hotspot_error==34&&kills==3);
    exited=1;exit_code=26;tick();
    assert(modes_hotspot_state()==HOTSPOT_OFF&&strstr(last_toast,"H34"));
    assert(strstr(hotspot_failure_reason(47),"port busy"));
    assert(strstr(hotspot_failure_reason(48),"fallback failed"));
    assert(strstr(hotspot_failure_reason(49),"check unavailable"));
    /* Configured idle timeout does not truncate an active Server Mode.
     * Resume a full idle interval after the session returns Local. */
    duration_choice=0;exit_code=0;start_active();server=1;
    now+=600000;tick();assert(modes_hotspot_state()==HOTSPOT_ACTIVE);
    server=0;now+=119000;tick();assert(modes_hotspot_state()==HOTSPOT_ACTIVE);
    now+=1000;tick();assert(modes_hotspot_state()==HOTSPOT_STOPPING);
    finish();
    /* Invalid persistent credentials must not park the normal WLAN. */
    assert(!chmod(SH_PASSWORD_PATH,0644));assert(!hotspot_password_prepare());
    modes_hotspot_toggle();assert(modes_hotspot_state()==HOTSPOT_OFF&&strstr(last_toast,"H50"));
    puts("PASS: controller cancellation, server drain, hung helper, stale readiness and recovery; precise failure codes");
    return 0;
}
