/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by modes.c in normal bundled and isolated diagnostic builds.
 * Scratch is bounded tmpfs; real SD access needs the existing player lease. */
#include "server_preview_process.h"
#include "ui_dialog.h"
#include "power.h"
#include "wifi.h"
#include "fwcaps.h"
#include "server_preview_connection.h"
#include "server_preview_limits.h"
#include "server_manage_nav.h"
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/vfs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#ifdef DISKOS_SERVER_BUNDLED
#include <sys/mount.h>
#define SP_BASE "/tmp/diskos-server-bundled"
#else
#define SP_BASE "/tmp/diskos-server-preview"
#endif
#define SP_BINARY SP_BASE "/server-preview"
#define SP_ROOT SP_BASE "/music"
#define SP_SD_ROOT "/tmp/sdcard/diskos-server-test"
#define SP_SD_OPT SP_BASE "/use-sd-test"
#define SP_SD_WRITE SP_BASE "/sd-write-test"
#define SP_SD_LIBRARY SP_BASE "/sd-library-read"
#define SP_SCAN_OPT SP_BASE "/rescan-on-return"
#define SP_PLAYLIST_OPT SP_BASE "/import-on-return"
#define SP_COVER_OPT SP_BASE "/cover-on-return"
#define SP_NATIVE_OPT SP_BASE "/native-playlist-pid"
#define SP_NATIVE_ART SP_BASE "/native-cover-test"
#define SP_NATIVE_LIFE SP_BASE "/native-lifecycle-test"
#define SP_NATIVE_AUTO SP_BASE "/native-auto-test"
#define SP_SUITE SP_BASE "/suite-test"
int ui_server_native_begin(const long *pids,unsigned count,int allow_art,unsigned playlist_page,unsigned track_page);
int ui_server_native_valid(void);
int ui_server_native_end(int commit);
int ui_server_manage_scan_active(void);
int ui_server_sd_begin(void);
int ui_server_sd_poll(void);
int ui_server_sd_end(int request_scan);
#define SP_TMPFS_MAGIC 0x01021994
static sp_process sp;
static lv_timer_t *sp_timer;
static lv_obj_t *sp_dialog,*sp_status,*sp_choice;
static char sp_ip[INET_ADDRSTRLEN];
static uint32_t sp_last_probe;
static int sp_network_lost;
static int sp_ready=0,sp_sd=0,sp_exiting=0,sp_sd_error=0,sp_close_requested=0,sp_scan_test=0,sp_native=0,sp_native_ok=0,sp_sd_write=0,sp_sd_clean=0,sp_sd_return_started=0;
static int sp_sd_library;
static int sp_sd_recovering,sp_sd_recovery_attempted,sp_sd_recovery_failed;
static int sp_managed,sp_switch_pending;
static smn_view sp_next;
static char sp_managed_code[33];
/* Hotspot supervisor owns the HTTP children; the UI owns storage phases. */
#define SH_BASE "/tmp/diskos-hotspot-ui"
#define SH_FENCE "/tmp/.diskos_hotspot_active"
static int sp_hotspot_managed,sp_hotspot_network;
#include "server_preview_hotspot_worker.h"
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
#ifdef DISKOS_SERVER_BUNDLED
extern const unsigned char diskos_server_begin[],diskos_server_end[];
extern const unsigned char diskos_hotspot_begin[],diskos_hotspot_end[];
static int sp_payload(const char *path,const unsigned char *data,size_t size,int create){
    int flags=O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK;
    int fd=open(path,flags|(create?O_WRONLY|O_CREAT|O_EXCL:O_RDONLY),0700);
    if(fd<0)return 0;
    struct stat st;
    int ok=fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&
        (st.st_mode&0777)==0700&&st.st_nlink==1&&(create||st.st_size==(off_t)size);
    unsigned char buf[4096];
    while(ok&&size){
        size_t wanted=size<sizeof buf?size:sizeof buf;
        ssize_t n=create?write(fd,data,wanted):read(fd,buf,wanted);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||(!create&&memcmp(buf,data,(size_t)n))){ok=0;break;}
        data+=n;size-=(size_t)n;
    }
    if(close(fd)<0)ok=0;
    return ok;
}
static int sp_prepare_bundled(void){
    struct statfs fs;
    if(statfs("/tmp",&fs)<0||fs.f_type!=SP_TMPFS_MAGIC)return 0;
    size_t server_size=(uintptr_t)diskos_server_end-(uintptr_t)diskos_server_begin;
    size_t hotspot_size=(uintptr_t)diskos_hotspot_end-(uintptr_t)diskos_hotspot_begin;
    if(mkdir(SP_BASE,0700)<0){
        struct stat st;
        return errno==EEXIST&&lstat(SP_BASE,&st)==0&&S_ISDIR(st.st_mode)&&
            st.st_uid==geteuid()&&(st.st_mode&0777)==0700&&sp_scratch_ready()&&
            sp_payload(SP_BINARY,diskos_server_begin,server_size,0)&&
            sp_payload(SP_BASE "/hotspot-proof.sh",diskos_hotspot_begin,hotspot_size,0);
    }
    int mounted=0;
    if(sp_payload(SP_BINARY,diskos_server_begin,server_size,1)&&
       sp_payload(SP_BASE "/hotspot-proof.sh",diskos_hotspot_begin,hotspot_size,1)&&
       mkdir(SP_ROOT,0700)==0&&mount("tmpfs",SP_ROOT,"tmpfs",MS_NOSUID|MS_NODEV|MS_NOEXEC,"size=16m,mode=0700")==0){
        mounted=1;
        if(sp_scratch_ready())return 1;
    }
    if(mounted&&umount(SP_ROOT)<0)return 0;
    rmdir(SP_ROOT);unlink(SP_BINARY);unlink(SP_BASE "/hotspot-proof.sh");rmdir(SP_BASE);
    return 0;
}
#endif
static int sp_marker(const char *path){
#ifdef DISKOS_SERVER_BUNDLED
    /* A bundled UI is driven only by its saved settings. Test fixtures are
     * available in the separately linked diagnostic image, never here. */
    (void)path;return 0;
#else
    struct stat s;
    if(lstat(path,&s)<0)return errno==ENOENT?0:-1;
    return S_ISREG(s.st_mode)&&s.st_uid==geteuid()&&!(s.st_mode&022)?1:-1;
#endif
}
static int sp_binary_ready(void){
    struct statfs a;
    return sp_secure_path(SP_BASE,1)&&sp_secure_path(SP_BINARY,0)&&
        statfs(SP_BASE,&a)==0&&a.f_type==SP_TMPFS_MAGIC;
}
static int sp_sd_root_ready(const char *path){
    struct stat root,card,parent;
    return lstat(path,&root)==0&&S_ISDIR(root.st_mode)&&
        lstat("/tmp/sdcard",&card)==0&&S_ISDIR(card.st_mode)&&
        stat("/tmp",&parent)==0&&root.st_dev==card.st_dev&&card.st_dev!=parent.st_dev;
}
static int sp_album_recovery_needed(void){
    struct stat st;
    if(lstat("/tmp/sdcard/.diskos-album-pending",&st)==0||errno!=ENOENT)return 1;
    return lstat("/tmp/sdcard/.diskos-album-committed",&st)==0||errno!=ENOENT;
}
static int sp_wifi_ip(char out[INET_ADDRSTRLEN]){
    /* Observe the existing station connection. Never start, stop or configure Wi-Fi. */
    int connected=wifi_connectivity();
    if(connected!=1)return 0;
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);if(fd<0)return 0;
    struct ifreq req;memset(&req,0,sizeof req);snprintf(req.ifr_name,sizeof req.ifr_name,"wlan0");
    int ok=ioctl(fd,SIOCGIFADDR,&req)==0&&req.ifr_addr.sa_family==AF_INET;
    struct sockaddr_in *a=(struct sockaddr_in*)&req.ifr_addr;
    if(ok)ok=inet_ntop(AF_INET,&a->sin_addr,out,INET_ADDRSTRLEN)!=NULL;
    if(ok)ok=ioctl(fd,SIOCGIFFLAGS,&req)==0&&sp_lan_ready(connected,(unsigned short)req.ifr_flags,out);
    close(fd);return ok;
}
static int sp_network_valid(void){
    if(sp_hotspot_managed)return sp_hotspot_network&&cfg_get_int(SP_CONNECTION_KEY,SP_CONNECTION_WIFI)==SP_CONNECTION_HOTSPOT;
    if(cfg_get_int(SP_CONNECTION_KEY,SP_CONNECTION_WIFI)!=SP_CONNECTION_WIFI)return 0;
    char ip[INET_ADDRSTRLEN];
    return sp_wifi_ip(ip)&&!strcmp(ip,sp_ip);
}
static int sp_context_valid(void){
    return power_shutdown_phase()==PW_OFF&&sp_network_valid()&&ui_get_source_mode()==0&&ui_detect_source_mode()==0&&
        !ui_source_switch_pending()&&!ui_is_playing()&&screen_current()==SCR_WORKMODE;
}
static void sp_dialog_deleted(lv_event_t *e){
    (void)e;sp_dialog=sp_status=NULL;sp_switch_pending=0;sp_exiting=1;if(!sp_sd_recovering)sp_stop(&sp,lv_tick_get());
}
static void sp_exit_cb(lv_event_t *e){
    (void)e;
    /* Repeated Exit taps must not invalidate an already accepted clean exit. */
    if(!sp_timer){if(sp_dialog)lv_obj_delete(sp_dialog);return;}
    if(sp_switch_pending){sp_switch_pending=0;sp_exiting=1;return;}
    if(sp_close_requested)return;
    if(sp_native&&(sp_exiting||sp.state!=SP_RUNNING||!sp_context_valid()||!ui_server_native_valid()))sp_native_ok=0;
    if(sp_sd_write&&(sp_exiting||sp.state!=SP_RUNNING||!sp_context_valid()||ui_server_sd_poll()!=1))sp_sd_clean=0;
    sp_close_requested=1;sp_exiting=1;if(!sp_sd_recovering)sp_stop(&sp,lv_tick_get());
    /* Keep the dialog visible during asynchronous player restoration. */
    if(!sp_timer&&sp_dialog)lv_obj_delete(sp_dialog);
}
/* A single authenticated browser session alternates the two ownership
 * phases. Never run native DB writes while the card is handed to HTTP. */
static int sp_managed_start(uint32_t now){
    sp_sd_library=sp_sd_write=sp_sd_clean=sp_sd_return_started=sp_scan_test=0;
    sp_sd_recovering=sp_sd_recovery_attempted=sp_sd_recovery_failed=0;
    sp_exiting=sp_close_requested=sp_sd_error=0;sp_init(&sp);sp_last_probe=now;
    if(sp_next.mode==SMN_FILES){
        if(ui_server_sd_begin()<0)return 0;
        sp_sd=sp_sd_library=sp_sd_write=sp_sd_clean=1;
    }else{
        const char *drafts=SP_ROOT "/.native";
        if(!sp_scratch_ready()||(mkdir(drafts,0700)<0&&errno!=EEXIST)||!sp_secure_path(drafts,1)||
           !ui_server_native_begin(NULL,0,7|SP_NATIVE_MANAGED,sp_next.playlists-1,sp_next.tracks-1))return 0;
        sp_native=sp_native_ok=1;
        if(sp_worker_start(drafts,now,SP_MANAGED_NATIVE,sp_managed_code,sp_next.playlists,sp_next.tracks)<0){
            ui_server_native_end(0);sp_native=sp_native_ok=0;return 0;
        }
    }
    sp_switch_pending=0;return 1;
}
static int sp_phase_update(uint32_t now){
    if(sp_sd_recovering){
        sp_tick(&sp,now,sp_ip);
        if(sp.pid>0){if(sp_status)lv_label_set_text(sp_status,"Recovering SD journal...");return 0;}
        sp_sd_recovering=0;
        sp_sd_recovery_failed=sp.state!=SP_IDLE||sp_album_recovery_needed();
        sp.changed=1; /* rescan after recovering an interrupted write */
        if(sp_sd_recovery_failed)sp_sd_error=1;
    }
    if(power_shutdown_phase()!=PW_OFF){sp_switch_pending=0;sp_exiting=1;sp_native_ok=sp_sd_clean=0;}
    if((uint32_t)(now-sp_last_probe)>=1000){
        sp_last_probe=now;
        if(!sp_context_valid()){if(!sp_network_valid())sp_network_lost=1;sp_switch_pending=0;sp_exiting=1;sp_native_ok=sp_sd_clean=0;}
        if(sp_native&&!ui_server_native_valid()){sp_native_ok=0;sp_exiting=1;}
    }
    if(sp_sd&&!sp_exiting){
        int locked=ui_server_sd_poll();
        if(locked<0){sp_exiting=1;sp_sd_error=1;}
        else if(locked==1&&!sp_worker_live()&&sp.state==SP_IDLE){
            const char *root=sp_sd_library?"/tmp/sdcard":SP_SD_ROOT;
            enum sp_access access=sp_managed?SP_MANAGED_FILES:sp_sd_library?(sp_sd_write?SP_SD_LIBRARY_WRITE:SP_SD_LIBRARY_READ):
                                              sp_sd_write?SP_SD_TEST_WRITE:SP_READ_ONLY;
            if(!sp_network_valid()){sp_network_lost=1;sp_sd_clean=0;sp_exiting=1;}
            else if(!sp_sd_root_ready(root)||sp_worker_start(root,now,access,sp_managed_code,1,1)<0){sp_exiting=1;sp_sd_error=1;}
        }
    }
    if(sp_native&&sp_exiting&&!sp_close_requested)sp_native_ok=0;
    if(sp_sd_write&&sp_exiting&&!sp_close_requested)sp_sd_clean=0;
    if(sp_exiting)sp_worker_stop(now);
    if(sp_managed&&sp.state==SP_RUNNING&&smn_code_ok(sp.code))memcpy(sp_managed_code,sp.code,sizeof sp_managed_code);
    enum sp_state before=sp.state;sp_worker_tick(now);
    if(before!=SP_IDLE&&!sp_worker_live()){
        if(sp_managed){
            smn_view request;int got=smn_take(&request);
            if(got==1&&sp.state==SP_IDLE&&!sp_exiting&&!sp_close_requested&&sp_context_valid()&&smn_code_ok(sp_managed_code)){
                sp_next=request;sp_switch_pending=sp_close_requested=1;
            }else if(got<0)sp_sd_error=1;
        }
        sp_exiting=1;
        if(sp_sd&&(sp.state==SP_FAILED||(!sp_sd_write&&sp.changed)||
           (sp_sd_write&&!sp_sd_library&&sp.changed&&(!sp_sd_clean||!sp_close_requested||!sp.requested_stop))))sp_sd_error=1;
    }
    int restoring=0;
    if(sp_sd&&sp_exiting&&!sp_worker_live()){
        /* Station Wi-Fi has no AP supervisor to recover a dead writer.
         * Only run recovery before starting Local return and while the
         * exact card/player lock is still independently proven. */
        if(!sp_hotspot_managed&&sp_sd_library&&sp_sd_write&&!sp_sd_return_started&&
           !sp_sd_recovery_attempted&&sp_album_recovery_needed()){
            sp_sd_recovery_attempted=1;sp_switch_pending=0;
            if(ui_server_sd_poll()==1&&sp_sd_root_ready("/tmp/sdcard")&&
               sp_start_mode(&sp,SP_BINARY,"/tmp/sdcard",sp_ip,now,SP_SD_RECOVER_ONLY)==0){
                sp_sd_recovering=1;
                if(sp_status)lv_label_set_text(sp_status,"Recovering SD journal...");
                return 0;
            }
            sp_sd_recovery_failed=sp_sd_error=1;
        }
        if(!sp_sd_return_started){
            sp_sd_return_started=1;
            /* Recheck while still in the locked phase, before returning Local.
             * Do not poll the lock after initiating the return transition. */
            if(sp_sd_write&&sp.changed&&((!sp_sd_library&&!sp_context_valid())||ui_server_sd_poll()!=1)){
                sp_sd_clean=0;sp_sd_error=1;
            }
        }
        int request_scan=sp_sd_write?(sp.changed&&(sp_sd_library||sp_sd_clean)?1:0):sp_scan_test;
        int recovery=sp_sd_library&&sp_sd_write&&(sp_sd_recovery_failed||sp_album_recovery_needed()||
            (sp_hotspot_managed&&!sp_hotspot_network&&sp_hotspot_held()));
        /* Like the original AP writer, request a scan on uncertain radio
         * exit once the supervisor drained HTTP and the journal is clean. */
        int ap_interrupted=sp_hotspot_managed&&!sp_hotspot_network&&!sp_hotspot_held();
        int station_interrupted=!sp_hotspot_managed&&sp_sd_library&&sp_sd_write&&
            (sp.state==SP_FAILED||sp_sd_recovery_attempted);
        int done=ui_server_sd_end(recovery?-1:station_interrupted?1:ap_interrupted?(sp_sd_write&&(sp.changed||sp.state==SP_FAILED)):
            !sp_sd_error&&sp.state==SP_IDLE&&(sp_sd_library||(sp_close_requested&&sp.requested_stop))?request_scan:0);
        if(done==0)restoring=1;
        else{sp_sd=0;if(done<0)sp_sd_error=1;}
    }
    if(sp_status&&!sp_hotspot_managed){
        char msg[190];
        if(restoring)snprintf(msg,sizeof msg,"Restoring Local Playback...");
        else if(sp_sd_error)snprintf(msg,sizeof msg,sp_sd_write?"SD write interrupted\nCheck files; rescan after Local return":"SD handoff failed\nIf held, reboot the Disc");
        else if(sp_sd&&sp.pid<=0&&!sp_exiting)snprintf(msg,sizeof msg,"Waiting for player lock...");
        else if(sp.state==SP_RUNNING)snprintf(msg,sizeof msg,"Server running\n%s\nAccess code\n%.16s\n%.16s\n%s",sp.url,sp.code,sp.code+16,sp_sd_library?(sp_sd_write?"SD library / write":"SD library / read-only"):sp_sd?(sp_sd_write?"SD test / write":"SD test / read-only"):sp_native?"Native playlists":"Temporary RAM folder");
        else if(sp.state==SP_STARTING)snprintf(msg,sizeof msg,"Starting server...");
        else if(sp.state==SP_STOPPING)snprintf(msg,sizeof msg,"Stopping server...");
        else if(sp_network_lost)snprintf(msg,sizeof msg,"Wi-Fi lost or changed\nReconnect and reopen");
        else snprintf(msg,sizeof msg,"%s",sp.state==SP_FAILED?"Server failed / unavailable":"Server stopped");
        if(strcmp(lv_label_get_text(sp_status),msg))lv_label_set_text(sp_status,msg);
        if(before!=SP_RUNNING&&sp.state==SP_RUNNING)mark_selected_mode(mode_row(0x302));
    }
    if(!sp_worker_live()&&!sp_sd){
        if(sp_native){
            int apply=sp_native_ok&&sp_close_requested&&sp.changed&&sp.state==SP_IDLE&&(sp.requested_stop||sp_switch_pending)&&sp_context_valid();
            int ok=ui_server_native_end(apply);
            if(sp.changed&&((sp_switch_pending&&!apply)||(apply&&!ok))){sp_switch_pending=0;sp_sd_error=1;}
            sp_native=sp_native_ok=0;
        }
        if(sp_switch_pending&&!sp_sd_error&&sp.state==SP_IDLE&&sp_context_valid()){
            int scan=ui_server_manage_scan_active();
            if(scan>0){if(sp_status)lv_label_set_text(sp_status,"Scanning library before switching…");return 0;}
            if((!scan||!sp_sd_library)&&sp_managed_start(now))return 0;
            sp_sd_error=1;if(sp_status)lv_label_set_text(sp_status,"Management switch failed");
        }
        sp_switch_pending=sp_managed=0;memset(sp_managed_code,0,sizeof sp_managed_code);
        return 1;
    }
    return 0;
}
static void sp_update(lv_timer_t *t){
    (void)t;
    if(!sp_phase_update(lv_tick_get()))return;
    lv_timer_del(sp_timer);sp_timer=NULL;power_set_hold(POWER_HOLD_SERVER,0);mark_selected();
    if(sp_close_requested&&!sp_sd_error&&sp.state!=SP_FAILED&&sp_dialog)lv_obj_delete(sp_dialog);
}
static void sp_mode_start(int suite_choice){
    if(!sp_ready){sp_init(&sp);sp_ready=1;}
    if(sp.pid>0||sp_dialog||sp_timer){ui_toast("Close Server Mode first");return;}
    if(!ui_server_preview_can_start()){ui_toast("UI or shutdown transition pending");return;}
    if(ui_get_source_mode()!=0||ui_detect_source_mode()!=0||ui_source_switch_pending()||ui_source_switch_failed()||
       ui_is_playing()||modes_output_busy()||modes_output_route()!=OUT_INTERNAL){ui_toast("Pause and return to Local first");return;}
    int opt=sp_marker(SP_SD_OPT),sd_write=sp_marker(SP_SD_WRITE);
    int sd_library=sp_marker(SP_SD_LIBRARY);
    int scan=sp_marker(SP_SCAN_OPT);
    int playlist=sp_marker(SP_PLAYLIST_OPT),cover=sp_marker(SP_COVER_OPT),native=sp_marker(SP_NATIVE_OPT),native_art=sp_marker(SP_NATIVE_ART),native_life=sp_marker(SP_NATIVE_LIFE),native_auto=sp_marker(SP_NATIVE_AUTO);
    int suite=sp_marker(SP_SUITE);
    int managed_native=0;
    unsigned playlist_page=0,track_page=0;
    if(suite<0||(!suite&&suite_choice)||(suite&&(!suite_choice||opt||sd_write||sd_library||scan||playlist||cover||native||native_art||native_life||native_auto))){
        ui_toast("Invalid server suite staging");return;
    }
    if(suite_choice==1){opt=1;sd_write=1;}
    else if(suite_choice==2){native=native_art=native_life=native_auto=1;}
    else if(suite_choice==3)opt=1;
    if(native<0||native_art<0||native_life<0||native_auto<0||((native_art||native_life||native_auto)&&!native)||(native_auto&&(!native_art||!native_life))||(native&&(opt||scan||playlist||cover))){ui_toast("Invalid native sync marker");return;}
    if(sd_library<0||(sd_library&&(opt!=1||sd_write||scan||playlist||cover||native))){ui_toast("Invalid SD library marker");return;}
    if(sd_write<0||(sd_write&&(!opt||scan||playlist||cover))||scan<0||playlist<0||cover<0||(playlist&&(!opt||!scan))||(cover&&!playlist)){ui_toast("Invalid scan test marker");return;}
#ifdef DISKOS_SERVER_BUNDLED
    if(!suite&&!opt&&!native&&sd_library==0){
        int fw=fw_os_ver(),storage=sp_storage_value(cfg_get_str(SP_STORAGE_KEY,NULL),fw);
        if(!sp_storage_supported(storage,fw)){ui_toast("Select supported Server Storage");return;}
        if(storage==SP_STORAGE_SD_READ||storage==SP_STORAGE_SD_MANAGE){
            opt=sd_library=1;
            sd_write=storage==SP_STORAGE_SD_MANAGE;
        }else if(storage==SP_STORAGE_NATIVE){
            const char *drafts=SP_ROOT "/.native";
            if(!sp_scratch_ready()||(mkdir(drafts,0700)<0&&errno!=EEXIST)||!sp_secure_path(drafts,1)){
                ui_toast("Playlist staging unavailable");return;
            }
            managed_native=1;native=native_art=native_life=native_auto=1;
            int lp=cfg_get_int(SP_NATIVE_PLAYLIST_PAGE,1),tp=cfg_get_int(SP_NATIVE_TRACK_PAGE,1);
            if(lp>=1&&lp<=SP_NATIVE_PAGES)playlist_page=(unsigned)(lp-1);
            if(tp>=1&&tp<=SP_NATIVE_PAGES)track_page=(unsigned)(tp-1);
        }
    }
#endif
    if(opt<0||!sp_binary_ready()||(!opt&&!sp_scratch_ready())){ui_toast("Server files unavailable");return;}
    if(cfg_get_int(SP_CONNECTION_KEY,SP_CONNECTION_WIFI)!=SP_CONNECTION_WIFI){ui_toast("Select Wi-Fi in Server Connection");return;}
    if(!sp_wifi_ip(sp_ip)){ui_toast("Connect to a private Wi-Fi and wait until connected");return;}
    long pids[SP_NATIVE_SLOTS];unsigned count=0;
    if(native&&suite_choice!=2&&!managed_native){
        FILE *f=fopen(SP_NATIVE_OPT,"r");long pid;int rc=0,ok=f!=NULL;
        while(ok&&(rc=fscanf(f,"%ld",&pid))==1){
            if(count>=sizeof pids/sizeof pids[0]||pid<0||(!pid&&!native_life)||pid>2147483647L){ok=0;break;}
            for(unsigned i=0;i<count;i++)if(pid&&pids[i]==pid)ok=0;
            if(ok)pids[count++]=pid;
        }
        if(f)fclose(f);
        if(!ok||rc!=EOF||(!count&&!native_auto)||(count&&native_auto)){ui_toast("Invalid native playlist IDs");return;}
    }
    sp_managed=managed_native||(sd_library>0&&sd_write>0&&!suite&&sp_marker(SP_SD_OPT)==0);
    sp_switch_pending=0;memset(sp_managed_code,0,sizeof sp_managed_code);
    if(sp_managed){smn_view stale;if(smn_take(&stale)<0){ui_toast("Management request unavailable");return;}}
    uint32_t now=lv_tick_get();
    sp_last_probe=now;sp_timer=lv_timer_create(sp_update,100,NULL);
    if(!sp_timer){ui_toast("Server timer unavailable");return;}
    sp_sd_library=sd_library>0;sp_sd_write=sd_write>0;sp_sd_clean=sp_sd_write;sp_sd_return_started=0;
    sp_sd_recovering=sp_sd_recovery_attempted=sp_sd_recovery_failed=0;
    sp_network_lost=0;sp_exiting=sp_sd_error=sp_close_requested=0;sp_scan_test=opt>0&&scan>0?(playlist>0?(cover>0?3:2):1):0;sp_init(&sp);
    if(opt){
        if(ui_server_sd_begin()<0){lv_timer_del(sp_timer);sp_timer=NULL;ui_toast("SD handoff unavailable; reselect Local and pause");return;}
        sp_sd=1;
    }else{
        int flags=(native_art?1:0)|(native_life?2:0)|(native_auto?4:0)|(managed_native?SP_NATIVE_MANAGED:0);
        if(native&&!ui_server_native_begin(pids,count,flags,playlist_page,track_page)){lv_timer_del(sp_timer);sp_timer=NULL;ui_toast("Native playlists unavailable");return;}
        sp_native=sp_native_ok=native>0;
        if(sp_start_session(&sp,SP_BINARY,managed_native?SP_ROOT "/.native":SP_ROOT,sp_ip,now,managed_native?SP_MANAGED_NATIVE:native?SP_NATIVE_PLAYLIST:SP_RAM_WRITE,NULL,playlist_page+1,track_page+1)<0){if(sp_native)ui_server_native_end(0);sp_native=sp_native_ok=0;lv_timer_del(sp_timer);sp_timer=NULL;ui_toast("Server start failed");return;}
    }
    power_set_hold(POWER_HOLD_SERVER,1);
    const ui_dialog_cfg_t cfg={.width=248,.margin=6,.scrim=1,.actions=1,.fit_width=0};
    ui_dialog_t d=ui_dialog_create(lv_layer_top(),&cfg);sp_dialog=d.scrim;
    lv_obj_add_event_cb(sp_dialog,sp_dialog_deleted,LV_EVENT_DELETE,NULL);
    lv_obj_set_style_pad_row(d.content,6,0);
    lv_obj_t *heading=ui_dialog_label(&d,"Server Mode");
    lv_obj_set_style_text_font(heading,TF(UI_18),0);
    lv_obj_set_style_text_color(heading,TC(TEXT_PRIMARY),0);
    sp_status=ui_dialog_label(&d,"Starting server...");
    lv_obj_set_style_text_font(sp_status,TF(UI_14),0);
    lv_obj_set_style_text_color(sp_status,TC(TEXT_PRIMARY),0);
    lv_obj_set_style_text_line_space(sp_status,1,0);
    (void)ui_dialog_button(&d,"Exit",THEME_CLR_TEXT_PRIMARY,sp_exit_cb,"server.preview.exit");
    ui_dialog_finalize(&d);
    mark_pending(mode_row(0x302));
}

/* A staged suite offers separate ownership phases, never simultaneous
 * direct SD mutations and native DB commits. No marker rewriting in UI. */
static void sp_choice_deleted(lv_event_t *e){(void)e;sp_choice=NULL;}
static void sp_choice_close(lv_event_t *e){(void)e;if(sp_choice)lv_obj_delete(sp_choice);}
static void sp_choice_start(lv_event_t *e){
    int mode=(int)(intptr_t)lv_event_get_user_data(e);
    if(!sp_choice||mode<1||mode>3)return;
    lv_obj_delete(sp_choice);if(screen_current()==SCR_WORKMODE)sp_mode_start(mode);
}
#include "server_preview_hotspot.h"
static void sp_mode_open(void){
    if(sp_choice||sp_dialog||sp_timer){ui_toast("Close Server Mode first");return;}
    if(!ui_server_preview_can_start()){ui_toast("UI or shutdown transition pending");return;}
    if(!sp_connection_supported(cfg_get_int(SP_CONNECTION_KEY,SP_CONNECTION_WIFI))){ui_toast("Select Wi-Fi in Server Connection");return;}
#ifdef DISKOS_SERVER_BUNDLED
    int fw=fw_os_ver(),storage=sp_storage_value(cfg_get_str(SP_STORAGE_KEY,NULL),fw);
    if(!sp_storage_supported(storage,fw)){ui_toast("Select supported Server Storage");return;}
    if(storage!=SP_STORAGE_RAM&&!sp_sd_root_ready("/tmp/sdcard")){ui_toast("Insert the SD card or select temporary RAM");return;}
    if(!sp_prepare_bundled()){ui_toast("Server storage unavailable");return;}
#endif
    if(cfg_get_int(SP_CONNECTION_KEY,SP_CONNECTION_WIFI)==SP_CONNECTION_HOTSPOT){sp_hotspot_open();return;}
    int suite=sp_marker(SP_SUITE);
    if(suite<=0){sp_mode_start(0);return;}
    if(!sp_binary_ready()||!sp_scratch_ready()||!sp_sd_root_ready(SP_SD_ROOT)){
        ui_toast("Server suite test files unavailable");return;
    }
    ui_dialog_t d=ui_dialog_menu_create(lv_layer_top());sp_choice=d.scrim;
    lv_obj_add_event_cb(sp_choice,sp_choice_deleted,LV_EVENT_DELETE,NULL);
    lv_obj_t *heading=ui_dialog_label(&d,"Server Mode · test");
    lv_obj_set_style_text_font(heading,TF(UI_16),0);
    lv_obj_set_style_pad_row(d.content,4,0);
    (void)ui_menu_list_row(d.content,"Music files · write",NULL,NULL,THEME_CLR_TEXT_PRIMARY,sp_choice_start,(void*)(intptr_t)1,"server.suite.files");
    (void)ui_menu_list_row(d.content,"Playlists and covers",NULL,NULL,THEME_CLR_TEXT_PRIMARY,sp_choice_start,(void*)(intptr_t)2,"server.suite.playlists");
    (void)ui_menu_list_row(d.content,"SD · read only",NULL,NULL,THEME_CLR_TEXT_PRIMARY,sp_choice_start,(void*)(intptr_t)3,"server.suite.read");
    (void)ui_dialog_menu_button(&d,"Cancel",THEME_CLR_TEXT_PRIMARY,sp_choice_close,"server.suite.cancel");
    ui_dialog_finalize(&d);
}
