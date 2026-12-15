/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included only by modes.c in isolated server preview builds. Scratch root
 * is on tmpfs, never the microSD. No claim of exclusive stock player access. */
#include "server_preview_process.h"
#include "ui_dialog.h"
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/vfs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#define SP_BASE "/tmp/diskos-server-preview"
#define SP_BINARY SP_BASE "/server-preview"
#define SP_ROOT SP_BASE "/music"
#define SP_TMPFS_MAGIC 0x01021994
static sp_process sp;
static lv_timer_t *sp_timer;
static lv_obj_t *sp_dialog,*sp_status;
static char sp_ip[INET_ADDRSTRLEN];
static uint32_t sp_last_probe;
static int sp_ready=0;
static int sp_secure_path(const char *path,int dir){
    struct stat s;return lstat(path,&s)==0&&s.st_uid==geteuid()&&!(s.st_mode&022)&&
        (dir?S_ISDIR(s.st_mode):S_ISREG(s.st_mode)&&(s.st_mode&0100));
}
static int sp_scratch_ready(void){
    struct statfs a,b;struct stat root,base;
    return sp_secure_path(SP_BASE,1)&&sp_secure_path(SP_BINARY,0)&&sp_secure_path(SP_ROOT,1)&&
        stat(SP_BASE,&base)==0&&stat(SP_ROOT,&root)==0&&base.st_dev!=root.st_dev&&
        statfs(SP_BASE,&a)==0&&statfs(SP_ROOT,&b)==0&&a.f_type==SP_TMPFS_MAGIC&&b.f_type==SP_TMPFS_MAGIC&&
        b.f_bsize>0&&(uint64_t)b.f_blocks<= (32u*1024u*1024u)/(uint64_t)b.f_bsize;
}
static int sp_wifi_ip(char out[INET_ADDRSTRLEN]){
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);if(fd<0)return 0;
    struct ifreq req;memset(&req,0,sizeof req);snprintf(req.ifr_name,sizeof req.ifr_name,"wlan0");
    int ok=ioctl(fd,SIOCGIFADDR,&req)==0;close(fd);
    if(!ok)return 0;
    struct sockaddr_in *a=(struct sockaddr_in*)&req.ifr_addr;
    return inet_ntop(AF_INET,&a->sin_addr,out,INET_ADDRSTRLEN)!=NULL&&sp_private_ip(out)&&strncmp(out,"127.",4)!=0;
}
static void sp_dialog_deleted(lv_event_t *e){
    (void)e;sp_dialog=sp_status=NULL;sp_stop(&sp,lv_tick_get());
}
static void sp_exit_cb(lv_event_t *e){
    (void)e;
    sp_stop(&sp,lv_tick_get());
    if(sp_dialog)lv_obj_delete(sp_dialog);
}
static void sp_update(lv_timer_t *t){
    (void)t;uint32_t now=lv_tick_get();
    if((uint32_t)(now-sp_last_probe)>=1000){
        sp_last_probe=now;char ip[INET_ADDRSTRLEN];
        if(!sp_wifi_ip(ip)||strcmp(ip,sp_ip)||ui_get_source_mode()!=0||ui_detect_source_mode()!=0||
           ui_source_switch_pending()||ui_is_playing()||screen_current()!=SCR_WORKMODE)sp_stop(&sp,now);
    }
    enum sp_state before=sp.state;
    sp_tick(&sp,now,sp_ip);
    if(sp_status){
        char msg[180];
        if(sp.state==SP_RUNNING)snprintf(msg,sizeof msg,"Server running\n%s\nCode:\n%.16s\n%.16s\nTest folder only",sp.url,sp.code,sp.code+16);
        else if(sp.state==SP_STARTING)snprintf(msg,sizeof msg,"Starting server...");
        else if(sp.state==SP_STOPPING)snprintf(msg,sizeof msg,"Stopping server...");
        else snprintf(msg,sizeof msg,"%s",sp.state==SP_FAILED?"Server failed / unavailable":"Server stopped");
        if(strcmp(lv_label_get_text(sp_status),msg))lv_label_set_text(sp_status,msg);
        if(before!=SP_RUNNING&&sp.state==SP_RUNNING)mark_selected_mode(mode_row(0x302));
    }
    if(sp.pid<=0){lv_timer_del(sp_timer);sp_timer=NULL;mark_selected();}
}
static void sp_mode_open(void){
    if(!sp_ready){sp_init(&sp);sp_ready=1;}
    if(sp.pid>0||sp_dialog){ui_toast("Close the server preview first");return;}
    if(ui_get_source_mode()!=0||ui_detect_source_mode()!=0||ui_source_switch_pending()||ui_source_switch_failed()||
       ui_is_playing()||modes_output_busy()||modes_output_route()!=OUT_INTERNAL){ui_toast("Pause and return to Local first");return;}
    if(!sp_scratch_ready()){ui_toast("Server test files not installed");return;}
    if(!sp_wifi_ip(sp_ip)){ui_toast("Connect to a private Wi-Fi first");return;}
    uint32_t now=lv_tick_get();
    sp_last_probe=now;sp_timer=lv_timer_create(sp_update,100,NULL);
    if(!sp_timer){ui_toast("Server timer unavailable");return;}
    if(sp_start(&sp,SP_BINARY,SP_ROOT,sp_ip,now)<0){lv_timer_del(sp_timer);sp_timer=NULL;ui_toast("Server start failed");return;}
    const ui_dialog_cfg_t cfg={.width=248,.margin=6,.scrim=1,.actions=1,.fit_width=0};
    ui_dialog_t d=ui_dialog_create(lv_layer_top(),&cfg);sp_dialog=d.scrim;
    lv_obj_add_event_cb(sp_dialog,sp_dialog_deleted,LV_EVENT_DELETE,NULL);
    lv_obj_t *heading=ui_dialog_label(&d,"Server Mode (test)");
    lv_obj_set_style_text_font(heading,TF(UI_16),0);
    sp_status=ui_dialog_label(&d,"Starting server...");
    lv_obj_set_style_text_font(sp_status,TF(UI_14),0);
    (void)ui_dialog_button(&d,"Exit",THEME_CLR_TEXT_PRIMARY,sp_exit_cb,"server.preview.exit");
    ui_dialog_finalize(&d);
    mark_pending(mode_row(0x302));
}
