/* SPDX-License-Identifier: GPL-3.0-or-later */
/* AP lifecycle shares the SD handoff used by station Wi-Fi. */
#include "server_preview_hotspot_view.h"
#include "fwcaps.h"
#define SH_HELPER SP_BASE "/hotspot-proof.sh"
static pid_t sh_pid;
static unsigned sh_generation;
static uint32_t sh_since;
static int sh_session,sh_stopping,sh_active,sh_close,sh_fault,sh_error;
static int sh_storage,sh_sd,sh_returning,sh_result,sh_radio_done,sh_recovering;
static int sh_managed_started,sh_managed_done;
static uint32_t sh_recovery_since;
static lv_obj_t *sh_content,*sh_qr;
static char sh_password[25],sh_code[33];
static int sh_read(const char *path,char *buf,size_t cap){
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return 0;
    struct stat st;ssize_t n=-1;
    if(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&!(st.st_mode&077)&&st.st_size>0&&(uint64_t)st.st_size<cap)
        n=read(fd,buf,cap-1);
    close(fd);if(n<=0)return 0;buf[n]=0;return 1;
}
static int sh_hex(const char *s,size_t n){
    if(strlen(s)!=n)return 0;
    for(size_t i=0;i<n;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;
    return 1;
}
static int sh_credentials(void){
    char pw[32]={0},http[128]={0};int ok=0;
    if(sh_read(SH_BASE "/password",pw,sizeof pw)&&sh_read(SH_BASE "/http.private",http,sizeof http)){
        char *nl=strchr(pw,'\n');if(nl)*nl=0;
        const char prefix[]="URL http://192.168.4.1:8080/\nCODE ";
        if(!strncmp(http,prefix,sizeof prefix-1)){
            char *code=http+sizeof prefix-1;nl=strchr(code,'\n');if(nl)*nl=0;
            if(sh_hex(pw,24)&&sh_hex(code,32)){memcpy(sh_password,pw,25);memcpy(sh_code,code,33);ok=1;}
        }
    }
    memset(pw,0,sizeof pw);memset(http,0,sizeof http);return ok;
}
static void sh_clear(void){
    if(sh_qr){lv_obj_delete(sh_qr);sh_qr=NULL;}
    memset(sh_password,0,sizeof sh_password);memset(sh_code,0,sizeof sh_code);
}
static void sh_label(const char *text){
    if(sp_status&&strcmp(lv_label_get_text(sp_status),text))lv_label_set_text(sp_status,text);
}
/* Fixed status codes only: never display a supplicant log, SSID or key. */
static const char *sh_failure_reason(int code){
    switch(code){
    case 20:return "H20: Required tool or setup missing";
    case 21:return "H21: WLAN ownership refused";
    case 22:return "H22: Radio not safely available";
    case 23:return "H23: Supplicant start failed";
    case 24:return "H24: Network safety check failed";
    case 25:return "H25: AP setup failed";
    case 26:return "H26: DHCP failed";
    case 27:return "H27: Web server failed";
    case 28:return "H28: Hotspot connection lost";
    case 29:return "H29: Restore uncertain";
    case 31:return "H31: AP capability unavailable";
    case 32:return "H32: WLAN config check failed";
    case 33:return "H33: SD handoff failed";
    case 34:return "H34: Startup timed out";
    case 35:return "H35: WLAN not ready";
    case 36:return "H36: Cannot start helper";
    case 37:return "H37: WLAN worker busy";
    case 38:return "H38: WLAN still enabled";
    case 39:return "H39: Station still running";
    case 40:return "H40: DHCP still running";
    case 41:return "H41: Unsaved WLAN config";
    case 42:return "H42: WLAN edit pending";
    case 43:return "H43: WLAN control not ready";
    case 44:return "H44: WLAN rfkill unreadable";
    case 45:return "H45: DHCP state unreadable";
    default:return "H01: Unexpected helper failure";
    }
}
static int sh_launch(int cold){
    const char *duration=sp_hotspot_duration_seconds(
        cfg_get_int(SP_HOTSPOT_DURATION_KEY,SP_HOTSPOT_DURATION_DEFAULT));
    long maxfd=sysconf(_SC_OPEN_MAX);if(maxfd<0||maxfd>1048576)return 0;
    pid_t parent=getpid(),child=fork();if(child<0)return 0;
    if(!child){
        struct sigaction sa={.sa_handler=SIG_DFL};sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM,&sa,NULL);sigaction(SIGHUP,&sa,NULL);sigaction(SIGINT,&sa,NULL);
        sigset_t mask;sigemptyset(&mask);sigprocmask(SIG_SETMASK,&mask,NULL);
        if(prctl(PR_SET_PDEATHSIG,SIGTERM)<0||getppid()!=parent)_exit(126);
        int nullfd=open("/dev/null",O_RDWR);
        if(nullfd<0||dup2(nullfd,0)<0||dup2(nullfd,1)<0||dup2(nullfd,2)<0)_exit(126);
        int closed=0;
#ifdef SYS_close_range
        closed=syscall(SYS_close_range,3u,~0u,0u)==0;
#endif
        if(!closed)for(int fd=3;fd<maxfd;fd++)close(fd);
        const char *storage=sp_hotspot_managed?"managed":sh_storage==SP_STORAGE_FULL?"sd-write":sh_storage==SP_STORAGE_SD_READ?"sd-read":"ram";
        execl("/bin/sh","sh",SH_HELPER,cold?"ui-off":"ui",duration,storage,(char*)NULL);_exit(127);
    }
    sh_pid=child;return 1;
}
static void sh_finish(int failed){
    sh_clear();
    if(sp_hotspot_managed&&sh_managed_started&&!sh_managed_done){
        /* The supervisor and its watchdog have finished or retained the fence.
         * A lost radio must never authorize importing unconfirmed drafts. */
        sp_hotspot_network=0;sp_switch_pending=0;sp_exiting=1;sp_native_ok=sp_sd_clean=0;
        if(sp_worker_live()){sp.state=SP_FAILED;sp_clear_secrets(&sp);}
        if(!sp_phase_update(lv_tick_get())){sh_label("Restoring Local Playback...");return;}
        sh_managed_done=1;failed|=sp_sd_error||sp.state==SP_FAILED;
    }
    if(!sh_radio_done){wifi_hotspot_end();sh_radio_done=1;}
    if(sh_sd){
        /* No SD return while the AP supervisor may still own its HTTP writer. */
        struct stat st;int fenced=lstat(SH_FENCE,&st)==0||errno!=ENOENT;
        if(fenced||sp_album_recovery_needed()){sh_fault=1;sh_error=29;}
        if(!sh_returning)sh_result=failed||sh_fault;
        else sh_result|=sh_fault;
        sh_returning=1;
        int done=ui_server_sd_end(fenced||sp_album_recovery_needed()?-1:
            sh_storage==SP_STORAGE_FULL?1:0);
        if(!done){sh_label("Restoring Local Playback...");return;}
        if(done<0){sh_result=1;if(sh_error!=29)sh_error=33;}
        sh_sd=0;failed=sh_result;
    }
    lv_timer_del(sp_timer);sp_timer=NULL;sh_session=sp_hotspot_managed=sp_hotspot_network=0;power_set_hold(POWER_HOLD_SERVER,0);mark_selected();
    if(sh_close&&!failed&&sp_dialog){lv_obj_delete(sp_dialog);return;}
    if(failed){
        char msg[128];
        snprintf(msg,sizeof msg,"%s\n%s",sh_failure_reason(sh_error),
            sh_error==29?"Reboot before retry":
            sh_error==22||sh_error==23||sh_error==43?"Enable Wi-Fi and retry":
            "WLAN control released");
        sh_label(msg);
    }else sh_label("Hotspot stopped\nWi-Fi restoring");
}
static void sh_deleted(lv_event_t *e){
    (void)e;sp_dialog=sp_status=sh_content=sh_qr=NULL;sp_exiting=1;
}
static void sh_exit(lv_event_t *e){
    (void)e;sh_close=1;
    if(sp_hotspot_managed&&sh_managed_started&&!sh_managed_done){
        if(sp_switch_pending){sp_switch_pending=0;sp_exiting=1;}
        else if(!sp_close_requested){
            if(sp_native&&(sp_exiting||sp.state!=SP_RUNNING||!sp_context_valid()||!ui_server_native_valid()))sp_native_ok=0;
            if(sp_sd_write&&(sp_exiting||sp.state!=SP_RUNNING||!sp_context_valid()||ui_server_sd_poll()!=1))sp_sd_clean=0;
            sp_close_requested=1;
        }
    }
    sp_exiting=1;
    if(sp_timer)lv_timer_ready(sp_timer);
    if(!sp_timer&&sp_dialog)lv_obj_delete(sp_dialog);
}
static void sh_tick(lv_timer_t *t){
    (void)t;uint32_t now=lv_tick_get();
    if(power_shutdown_phase()!=PW_OFF||ui_get_source_mode()!=0||ui_detect_source_mode()!=0||
       ui_source_switch_pending()||screen_current()!=SCR_WORKMODE||
       ipc_generation()!=sh_generation||cfg_get_int(SP_CONNECTION_KEY,SP_CONNECTION_WIFI)!=SP_CONNECTION_HOTSPOT)sp_exiting=1;
    if(sh_returning){sh_finish(sh_result);return;}
    if(sh_recovering){
        struct stat st;int fenced=lstat(SH_FENCE,&st)==0||errno!=ENOENT;
        char state[32]={0};
        if(!fenced){sh_recovering=0;sh_result=1;sh_returning=1;sh_finish(1);return;}
        if((sh_read(SH_BASE "/state",state,sizeof state)&&!strcmp(state,"ERROR\n"))||
           (uint32_t)(now-sh_recovery_since)>180000u){sh_error=29;sh_recovering=0;sh_returning=sh_result=1;sh_finish(1);return;}
        sh_label("Recovering Hotspot...");return;
    }
    /* Admission must time out even while the asynchronous SD handoff waits. */
    if(!sh_pid&&!sp_exiting&&(uint32_t)(now-sh_since)>45000u){
        /* The radio lease may already be granted while the SD player lock
         * is pending. Release WLAN even if the storage handoff stalls. */
        int reason=wifi_hotspot_result()==0?wifi_hotspot_wait_reason():0;
        sh_error=reason?reason:34;sh_finish(1);return;
    }
    if(sh_sd&&!sp_exiting){
        int locked=ui_server_sd_poll();
        if(locked<0){sh_error=33;sh_fault=1;sp_exiting=1;}
        else if(!locked&&!sh_pid){sh_label("Waiting for player lock...");return;}
    }
    if(!sh_pid){
        if(sp_exiting){sh_finish(sh_fault);return;}
        int result=wifi_hotspot_result();
        if(result<0){sh_error=35;sh_finish(1);return;}
        if(!result){
            int reason=wifi_hotspot_wait_reason();
            char msg[96];snprintf(msg,sizeof msg,"Preparing Hotspot...\n%s",sh_failure_reason(reason?reason:37));
            sh_label(msg);return;
        }
        if(result>0){if(!sh_launch(result==2)){sh_error=36;sh_finish(1);return;}sh_since=now;sh_label("Starting Hotspot...");}
        return;
    }
    int status=0;pid_t r=waitpid(sh_pid,&status,WNOHANG);
    if(r==sh_pid||(r<0&&errno==ECHILD)){
        sh_pid=0;struct stat st;int fenced=lstat(SH_FENCE,&st)==0||errno!=ENOENT;
        if(fenced&&(r<0||!WIFEXITED(status))){
            /* A separate watchdog owns cleanup after a forced supervisor
             * death. Do not return Local or resume station operations yet. */
            sh_recovering=1;sh_recovery_since=now;sh_clear();lv_timer_set_period(sp_timer,250);
            sh_label("Recovering Hotspot...");return;
        }
        if(fenced)sh_error=29;
        else if(r>0&&WIFEXITED(status)&&WEXITSTATUS(status)!=0&&WEXITSTATUS(status)!=10)
            sh_error=WEXITSTATUS(status);
        else if(r<0||!WIFEXITED(status))sh_error=1;
        sh_result=sh_fault||fenced||r<0||!WIFEXITED(status)||(WEXITSTATUS(status)!=0&&WEXITSTATUS(status)!=10);
        sh_returning=1;sh_finish(sh_result);return;
    }
    if(sp_hotspot_managed&&!sh_stopping){
        char state[32]={0};
        int ap=sh_read(SH_BASE "/state",state,sizeof state)&&!strcmp(state,"AP_ACTIVE\n");
        if(ap){
            sp_hotspot_network=1;
            if(!sh_managed_started&&!sp_exiting){
                sh_active=sh_managed_started=1;
                if(!sp_managed_start(now)){sh_error=33;sh_fault=sp_exiting=1;sh_managed_done=1;}
            }
            if(sh_managed_started&&!sh_managed_done){
                if(sp_phase_update(now)){
                    sh_managed_done=1;sh_fault|=sp_sd_error||sp.state==SP_FAILED;sp_exiting=1;
                }else{
                    if(sp.state==SP_RUNNING&&sh_hex(sp.code,32)){
                        if(!sh_password[0]&&sh_credentials()){
                            if(sh_content)sh_qr=sp_hotspot_make_qr(sh_content,sh_password);
                            mark_selected_mode(mode_row(0x302));
                        }
                        if(sh_hex(sh_password,24)){
                            char msg[240];
                            if(sh_qr)sp_hotspot_text(msg,sizeof msg,sh_password,sp.code);
                            else snprintf(msg,sizeof msg,"Hotspot active\ndiskOS-Disc\nPassword\n%.12s\n%.12s\nhttp://192.168.4.1:8080/\nAccess code\n%.16s\n%.16s",sh_password,sh_password+12,sp.code,sp.code+16);
                            sh_label(msg);memset(msg,0,sizeof msg);
                        }
                    }else if(sp_exiting)sh_label(sp_switch_pending?"Switching management view...":"Restoring Local Playback...");
                    else sh_label("Preparing management view...");
                    lv_timer_set_period(sp_timer,sp.state==SP_RUNNING&&!sp_exiting?1000:250);
                    return;
                }
            }
        }else if(sh_managed_started&&!sh_managed_done){
            sp_hotspot_network=0;sp_native_ok=sp_sd_clean=0;sp_switch_pending=0;sp_exiting=1;
            sh_label("Restoring Wi-Fi...");return;
        }
    }
    if(!sh_active&&!sh_stopping&&(uint32_t)(now-sh_since)>45000){sh_error=34;sp_exiting=1;sh_fault=1;}
    if(sp_exiting&&!sh_stopping){
        sh_stopping=1;sh_clear();(void)kill(sh_pid,SIGTERM);
        lv_timer_set_period(sp_timer,250);
        sh_label("Stopping Hotspot...\nRestoring Wi-Fi");
    }
    if(sh_stopping)return; /* Never SIGKILL a supervisor during radio rollback. */
    char state[32]={0};
    if(!sh_read(SH_BASE "/state",state,sizeof state))return;
    if(!strcmp(state,"AP_ACTIVE\n")&&!sh_active&&sh_credentials()){
        sh_active=1;
        lv_timer_set_period(sp_timer,1000);
        if(sp_status){
            char text[240];sp_hotspot_text(text,sizeof text,sh_password,sh_code);sh_label(text);memset(text,0,sizeof text);
            sh_qr=sp_hotspot_make_qr(sh_content,sh_password);
            if(!sh_qr){
                char fallback[240];snprintf(fallback,sizeof fallback,
                    "Hotspot active\ndiskOS-Disc\nPassword\n%.12s\n%.12s\nhttp://192.168.4.1:8080/\nAccess code\n%.16s\n%.16s\nJoin Wi-Fi manually",
                    sh_password,sh_password+12,sh_code,sh_code+16);
                sh_label(fallback);memset(fallback,0,sizeof fallback);
            }
        }
        mark_selected_mode(mode_row(0x302));
    }else if(!strcmp(state,"RESTORING\n")||!strcmp(state,"STOPPING\n")||!strcmp(state,"ERROR\n")){
        sh_clear();sh_label("Restoring Wi-Fi...");
    }
}
static void sp_hotspot_open(void){
    if(fw_os_ver()!=257){ui_toast("Hotspot requires V2.57");return;}
    if(!ui_server_preview_can_start()||ui_get_source_mode()!=0||ui_detect_source_mode()!=0||
       ui_source_switch_pending()||ui_source_switch_failed()||
       modes_output_busy()||modes_output_route()!=OUT_INTERNAL){ui_toast("Return to Local first");return;}
    if(!sp_scratch_ready()||!sp_secure_path(SH_HELPER,0)||
       sp_marker(SP_SD_OPT)!=0||sp_marker(SP_SD_WRITE)!=0||sp_marker(SP_SD_LIBRARY)!=0||sp_marker(SP_SCAN_OPT)!=0||
       sp_marker(SP_PLAYLIST_OPT)!=0||sp_marker(SP_COVER_OPT)!=0||sp_marker(SP_SUITE)!=0||
       sp_marker(SP_NATIVE_OPT)!=0||sp_marker(SP_NATIVE_ART)!=0||sp_marker(SP_NATIVE_LIFE)!=0||
       sp_marker(SP_NATIVE_AUTO)!=0){
        ui_toast("Hotspot storage unavailable");return;
    }
    sh_storage=SP_STORAGE_RAM;sp_hotspot_managed=sp_hotspot_network=0;
#ifdef DISKOS_SERVER_BUNDLED
    int fw=fw_os_ver();
    sh_storage=sp_storage_value(cfg_get_str(SP_STORAGE_KEY,NULL),fw);
    if(!sp_storage_supported(sh_storage,fw)){
        ui_toast("Select supported Server Storage");return;
    }

#endif
    if(sh_storage!=SP_STORAGE_RAM&&(!sp_sd_root_ready("/tmp/sdcard")||ui_is_playing())){
        ui_toast("Pause playback and insert the SD card");return;
    }
    int managed=sh_storage==SP_STORAGE_FULL;
    if(managed){
        smn_view stale;
        if(smn_take(&stale)<0){ui_toast("Management request unavailable");return;}
        sp_next=(smn_view){SMN_FILES,1,1};
        sp_init(&sp);sp_sd=sp_native=sp_native_ok=sp_switch_pending=sp_close_requested=sp_sd_error=0;
        sp_managed=1;memset(sp_managed_code,0,sizeof sp_managed_code);
        snprintf(sp_ip,sizeof sp_ip,"192.168.4.1");
    }
    if(!wifi_hotspot_begin()){ui_toast("Wi-Fi is busy. Try again shortly");return;}
    sp_hotspot_managed=managed;sh_managed_started=sh_managed_done=0;
    sp_exiting=sh_stopping=sh_active=sh_close=sh_fault=sh_error=sh_returning=sh_result=sh_radio_done=sh_sd=sh_recovering=0;sh_pid=0;sh_generation=ipc_generation();sh_since=lv_tick_get();
    sp_timer=lv_timer_create(sh_tick,250,NULL);
    if(!sp_timer){sp_hotspot_managed=0;wifi_hotspot_end();ui_toast("Hotspot timer unavailable");return;}
    if(sh_storage!=SP_STORAGE_RAM&&!managed){
        if(ui_server_sd_begin()<0){lv_timer_del(sp_timer);sp_timer=NULL;wifi_hotspot_end();ui_toast("SD handoff unavailable");return;}
        sh_sd=1;
    }
    sh_session=1;
    power_set_hold(POWER_HOLD_SERVER,1);
    const ui_dialog_cfg_t cfg={.width=248,.margin=6,.scrim=1,.actions=1,.fit_width=0};
    ui_dialog_t d=ui_dialog_create(lv_layer_top(),&cfg);sp_dialog=d.scrim;sh_content=d.content;
    lv_obj_add_event_cb(sp_dialog,sh_deleted,LV_EVENT_DELETE,NULL);
    lv_obj_set_style_pad_row(d.content,6,0);
    lv_obj_t *heading=ui_dialog_label(&d,"Server Mode");
    lv_obj_set_style_text_font(heading,TF(UI_18),0);
    sp_status=ui_dialog_label(&d,"Preparing Hotspot...");
    lv_obj_set_style_text_font(sp_status,TF(UI_14),0);
    lv_obj_set_style_text_color(sp_status,TC(TEXT_PRIMARY),0);
    (void)ui_dialog_button(&d,"Exit",THEME_CLR_TEXT_PRIMARY,sh_exit,"server.hotspot.exit");
    ui_dialog_finalize(&d);mark_pending(mode_row(0x302));
}
