/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Server Mode HTTP worker. SD mutations require the player ownership handoff. */
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "playlist_drag.h"
#include "../../ui/server_manage_nav.h"
#include "manage_nav_page.h"
#include "artist_portrait_page.h"
#include "download_resume_page.h"

#define LIMIT 8192
#define LIST_PAGE 64
#define LIST_SCAN 1024
#define LIST_CURSOR 128
#define PATH_LIMIT 1024
#define DOWNLOAD_IDLE_MS 30000
#define UPLOAD_LIMIT_MS 600000
static volatile sig_atomic_t stop;
static char token[SMN_CODE_LEN+1], authority[64], download_nonce[33];
static uint64_t download_generation;
static int rootfd;
static dev_t rootdev;
static int write_test,session_dirty,native_test,native_sync_failed,sd_write_test,sd_sync_failed;
static int hotspot_until_exit,sd_library_read,sd_library_write,managed_navigation;
static smn_view managed_view;
static unsigned temp_sequence;
/* The UI owns the stock-player lock. The helper pins the selected SD root
 * and refuses any replaced mount or missing boot-scoped handoff marker. */
static int sd_root_current(void){
    struct stat root,live,card,parent,mark;char b[8];
    int fd=open("/tmp/.diskos_sd_export_intent",O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return 0;
    int ok=fstat(fd,&mark)==0&&S_ISREG(mark.st_mode)&&mark.st_uid==geteuid()&&mark.st_nlink==1&&
           !(mark.st_mode&077)&&mark.st_size==4&&read(fd,b,sizeof b)==4&&!memcmp(b,"S 0\n",4);
    close(fd);if(!ok)return 0;
    int c=open("/tmp/sdcard",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(c<0)return 0;
    fd=(sd_library_read||sd_library_write)?c:openat(c,"diskos-server-test",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    ok=fd>=0&&fstat(c,&card)==0&&stat("/tmp",&parent)==0&&card.st_dev!=parent.st_dev&&
       fstat(rootfd,&root)==0&&fstat(fd,&live)==0&&root.st_dev==card.st_dev&&
       root.st_dev==live.st_dev&&root.st_ino==live.st_ino;
    if(fd>=0&&fd!=c)close(fd);
    close(c);return ok;
}
/* Recheck admission immediately before each user-visible mutation, not
 * only at request arrival (uploads/tag rewrites can run for minutes). */
static int mutation_admitted(void){
    if(stop)return 0;
    if(sd_write_test&&(sd_sync_failed||!sd_root_current())){
        sd_sync_failed=1;stop=1;errno=ESTALE;return 0;
    }
    return 1;
}
static void stopped(int s) { (void)s; stop=1; }
static long long now_ms(void) {
    struct timespec ts;
    if(clock_gettime(CLOCK_MONOTONIC,&ts)<0) return -1;
    return (long long)ts.tv_sec*1000+ts.tv_nsec/1000000;
}
static int wait_fd(int fd, short event, long long until) {
    while(!stop) {
        long long n=now_ms(), left=until-n;
        if(n<0 || left<=0) return 0;
        struct pollfd p={fd,event,0};
        int r=poll(&p,1,left>INT_MAX?INT_MAX:(int)left);
        if(r>0) return (p.revents&event)!=0;
        if(r<0 && errno!=EINTR) return 0;
    }
    return 0;
}
/* 1 = ready, 0 = intentional stop/expiry, -1 = broken listener.
 * Unblock termination signals atomically with ppoll so an idle Wi-Fi
 * session cannot miss SIGTERM between the stop check and its long wait. */
static int wait_listener(int fd,long long until){
    sigset_t signals,previous,waiting;
    sigemptyset(&signals);sigaddset(&signals,SIGINT);sigaddset(&signals,SIGTERM);
    if(sigprocmask(SIG_BLOCK,&signals,&previous)<0)return -1;
    waiting=previous;sigdelset(&waiting,SIGINT);sigdelset(&waiting,SIGTERM);
    struct pollfd p={fd,POLLIN,0};
    int result=0;
    while(!stop){
        struct timespec timeout,*limit=NULL;
        if(!hotspot_until_exit){
            long long now=now_ms();
            if(now<0){result=-1;break;}
            long long left=until-now;
            if(left<=0)break;
            timeout=(struct timespec){left/1000,(left%1000)*1000000};
            limit=&timeout;
        }
        int rc=ppoll(&p,1,limit,&waiting);
        if(stop)break;
        if(rc<0){if(errno==EINTR)continue;result=-1;break;}
        if(!rc)break;
        if(p.revents&(POLLERR|POLLHUP|POLLNVAL)){result=-1;break;}
        if(p.revents&POLLIN){result=1;break;}
        result=-1;break;
    }
    if(sigprocmask(SIG_SETMASK,&previous,NULL)<0)return -1;
    return stop?0:result;
}
static int send_all(int fd,const char *s,size_t n,long long until) {
    while(n && wait_fd(fd,POLLOUT,until)) {
        ssize_t k=send(fd,s,n,MSG_DONTWAIT);
        if(k<0 && (errno==EAGAIN || errno==EINTR)) continue;
        if(k<=0) return -1;
        s+=k; n-=(size_t)k;
    }
    return n?-1:0;
}
static void reply(int fd,int status,const char *reason,const char *type,
                  const char *body,size_t len,long long until) {
    char h[768];
    int n=snprintf(h,sizeof h,"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
      "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
      "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
      "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src blob:; connect-src 'self' https://commons.wikimedia.org https://upload.wikimedia.org; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n",
      status,reason,type,len);
    if(n>0 && (size_t)n<sizeof h && send_all(fd,h,(size_t)n,until)==0 && body)
        (void)send_all(fd,body,len,until);
}
static void plain_method(int fd,int head,int status,const char *reason,const char *body,long long until){
    reply(fd,status,reason,"text/plain; charset=utf-8",head?NULL:body,strlen(body),until);
}
static int album_status;
static const char *album_message;
static void plain(int fd,int status,const char *reason,const char *body,long long until) {
    if(fd<0){album_status=status;album_message=body;return;}
    plain_method(fd,0,status,reason,body,until);
}
static const char page[] =
"<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1,viewport-fit=cover\"><title>diskOSlogisch Server Mode</title><style>\n"
":root{color-scheme:light dark;font:16px system-ui}body{max-width:42rem;margin:auto;padding:20px}h1{font-size:25px}small{opacity:.7}\n"
"input,button,a.download{font:inherit;padding:12px;border-radius:10px;margin:4px 0;max-width:100%;box-sizing:border-box}input{width:100%}button,a.download{cursor:pointer}\n"
"#files{list-style:none;padding:0}li{border-bottom:1px solid #8884;padding:9px 0;display:flex;align-items:center;gap:10px}li button{width:auto;text-align:left}li>button:first-child{flex:1;overflow-wrap:anywhere}li{flex-wrap:wrap}li select{font:inherit;max-width:100%;padding:10px;border-radius:8px}li span{flex:1;min-width:0;overflow-wrap:anywhere}a.download{color:inherit;text-decoration:none;border:1px solid #8887}\n"
"#path{overflow-wrap:anywhere}#status{min-height:1.5em}button:disabled{opacity:.5}\n"
"dialog{width:min(90vw,36rem);max-height:85vh;overflow:auto;border-radius:12px;padding:16px;border:1px solid #8888}dialog textarea{width:100%;box-sizing:border-box;font:inherit;min-height:42px}dialog label{display:block;margin-top:10px}input[type=checkbox]{width:auto}dialog small{display:block}dialog::backdrop{background:#0008}\n"
"/* Mobile-first layout, system light/dark, no remote resources. */\n"
":root{--panel:#f4f4f5;--ink:#18181b;--line:#d4d4d8;--accent:#255aaf;--paper:#fff}\n"
"@media(prefers-color-scheme:dark){:root{--panel:#202024;--ink:#f4f4f5;--line:#45454d;--accent:#86b6ff;--paper:#111113}}\n"
"*{box-sizing:border-box}body{background:var(--paper);color:var(--ink);padding: max(16px,env(safe-area-inset-top)) max(16px,env(safe-area-inset-right)) max(24px,env(safe-area-inset-bottom)) max(16px,env(safe-area-inset-left));line-height:1.45}\n"
"h1{margin:0;font-size:26px;letter-spacing:-.04em}h2{font-size:21px;margin:0 0 12px}h3{font-size:17px}button,input,select,textarea,a.download{color:inherit;background:var(--panel);border:1px solid var(--line);min-height:44px;font-size:16px}\n"
"button,a.download{touch-action:manipulation}button:focus-visible,a:focus-visible,input:focus-visible{outline:2px solid var(--accent);outline-offset:2px}\n"
"#open,#libraryOpen,#playlistOpen,#tagSave,#playlistSave{color:var(--paper);background:var(--accent);border-color:var(--accent);font-weight:600}\n"
"#browser>nav{display:flex;gap:8px;flex-wrap:wrap}#path{font-size:14px;color:var(--ink);padding:10px 12px;background:var(--panel);border-radius:10px}\n"
"#writes{border:1px solid var(--line);border-radius:14px;padding:12px;margin:12px 0}#writes details{padding:8px 0}summary{cursor:pointer;min-height:44px;padding:10px 0;font-weight:600}\n"
"dialog{background:var(--paper);color:var(--ink);width:min(calc(100vw - 24px),36rem);max-height:85dvh;box-shadow:0 16px 48px #0004}dialog ul{padding:0;list-style:none}dialog li small{overflow-wrap:anywhere;min-width:0}\n"
"#playlistRows li{display:grid;grid-template-columns:minmax(0,1fr);gap:6px}#playlistRows li span{overflow-wrap:anywhere}#playlistRows li div{display:flex;flex-wrap:wrap;justify-content:flex-end;gap:4px}#playlistRows li button{padding:8px;min-width:44px;text-align:center}\n"
"#playlistNotice,#playlistStatus{overflow-wrap:anywhere}#playlistName{display:block}#playlistRows{margin:8px 0}.playlistArt{display:grid;grid-template-columns:minmax(0,1fr);gap:10px;align-items:start;margin:14px 0;padding:12px;background:var(--panel);border-radius:12px}.playlistArt img{width:112px;height:112px;object-fit:contain;border-radius:9px;background:var(--paper)}.playlistArt>div{flex:1;min-width:0}.playlistArt h3{margin:0 0 4px}.playlistArt label{display:block;font-size:13px;margin-top:6px}.playlistArt input{display:block;min-width:0;max-width:100%;width:100%;font-size:13px}.playlistArt button{margin-top:4px}\n"
"[hidden]{display:none!important}\n"
"\n"
":root{color-scheme:dark;--panel:#242424;--ink:#f5f5f5;--line:#343434;--accent:#80a999;--paper:#000;--muted:#aaa}\n"
":root[data-theme=\"light\"]{color-scheme:light;--panel:#f0f0f0;--ink:#171717;--line:#d4d4d4;--accent:#376c59;--paper:#fff;--muted:#646464}\n"
"body{max-width:42rem;padding: max(18px,env(safe-area-inset-top)) max(20px,env(safe-area-inset-right)) calc(104px + env(safe-area-inset-bottom)) max(20px,env(safe-area-inset-left));font:16px/1.45 -apple-system,BlinkMacSystemFont,system-ui,sans-serif}\n"
"header.brand{margin:6px 0 24px}header.brand h1{font-size:29px;font-weight:750;letter-spacing:-.045em}header.brand small{font-size:14px;color:var(--muted);opacity:1}\n"
"header.brand .dot{display:inline-block;width:7px;height:7px;border-radius:50%;background:var(--accent);margin-right:7px}\n"
"#login{max-width:30rem;margin:44px auto}#login h2{font-size:24px}#login p{color:var(--muted)}#open{width:100%;border-radius:12px}\n"
".dashboard{display:grid;grid-template-columns:1fr 1fr;gap:10px;margin-bottom:18px}.stat{background:var(--panel);border-radius:10px;padding:16px 14px;min-width:0}.stat span{display:block;color:var(--muted);font-weight:600;font-size:14px}.stat strong{display:block;font-size:29px;letter-spacing:-.045em;font-variant-numeric:tabular-nums;margin-top:7px}\n"
".storage{margin-bottom:23px}.storage>div{display:flex;justify-content:space-between;gap:10px;align-items:baseline;font-size:14px}.storage span{color:var(--muted);font-weight:600}.storage b{font-weight:600;font-variant-numeric:tabular-nums}\n"
".storage progress{display:block;width:100%;height:6px;border:0;border-radius:20px;background:var(--panel);overflow:hidden;margin:7px 0 0;appearance:none;-webkit-appearance:none}.storage progress::-webkit-progress-bar{background:var(--panel)}.storage progress::-webkit-progress-value{background:var(--accent);border-radius:20px}.storage progress::-moz-progress-bar{background:var(--accent)}\n"
".libraryHead{border-top:1px solid var(--line);padding-top:23px;display:flex;justify-content:space-between;align-items:center;gap:8px}.libraryHead h2{font-size:21px;letter-spacing:-.035em;margin:0}.libraryHead button{display:grid;place-items:center;padding:0;width:44px;height:44px;min-height:44px;background:transparent;border:0;color:var(--muted);margin:0}.libraryHead button svg{width:22px;height:22px;pointer-events:none}.libraryHead button:active{color:var(--accent)}\n"
"#librarySearch{border-radius:28px;background:transparent;padding:13px 17px;margin:14px 0 8px;border:1px solid var(--line);font-size:17px}\n"
"#libraryGroup{width:auto;min-height:40px;padding:5px 12px;border-radius:8px;background:var(--paper);font-size:13px;color:var(--muted);margin:0}\n"
".libControls{display:flex;align-items:center;justify-content:space-between;gap:6px}.libControls button{min-height:40px;border:0;background:transparent;color:var(--accent);font-size:13px;padding:6px 9px}\n"
"#libraryStatus{font-size:12px;color:var(--muted);margin:6px 0 9px;min-height:18px}\n"
"#libraryRows{list-style:none;padding:0;margin:0}#libraryRows li{border:0;padding:0;display:grid;grid-template-columns:minmax(0,1fr) auto;gap:4px 10px;margin:0 0 13px}\n"
"#libraryRows .musicRow{display:flex;align-items:center;gap:12px;text-align:left;padding:0;background:none;border:0;min-width:0;margin:0;width:100%}\n"
".musicCover{flex:0 0 58px;width:58px;height:58px;border-radius:7px;display:grid;place-items:center;position:relative;overflow:hidden;background:#526b73;color:#fff}\n"
".musicCover svg{width:25px;height:25px}.musicCover img{position:absolute;inset:0;width:100%;height:100%;object-fit:cover}\n"
".musicText{min-width:0;display:flex;flex-direction:column;gap:2px}.musicText strong{font-size:18px;font-weight:700;letter-spacing:-.025em;overflow-wrap:anywhere;line-height:1.2}.musicText small{font-size:14px;opacity:1;color:var(--muted);overflow-wrap:anywhere;line-height:1.35}\n"
"@media(prefers-reduced-motion:no-preference){.musicCover img:not([hidden]){animation:library-cover-in 140ms ease-out}@keyframes library-cover-in{from{opacity:0}to{opacity:1}}}\n"
"#libraryRows .rowMenu{padding:0 3px;min-width:44px;border:0;background:none;color:var(--muted);font-size:22px;font-weight:700}\n"
"#libraryRows .backGroup{grid-column:1/-1;background:none;color:var(--accent);border:0;text-align:left}\n"
"#browser>#bottomNav{position:fixed;z-index:4;bottom:0;left:50%;transform:translateX(-50%);width:min(100%,42rem);background:var(--paper);border-top:1px solid var(--line);display:grid;grid-template-columns:repeat(4,1fr);padding:8px 8px calc(8px + env(safe-area-inset-bottom));gap:2px}\n"
"#bottomNav button{background:none;border:0;padding:6px 0;margin:0;display:flex;align-items:center;flex-direction:column;gap:3px;color:var(--muted);font-size:12px;font-weight:600;border-radius:8px}#bottomNav svg{width:23px;height:23px}#bottomNav button[aria-current=\"page\"]{color:var(--ink)}#bottomNav button[aria-current=\"page\"] svg{color:var(--accent)}\n"
"#bottomNav button:disabled{opacity:.45}#libraryRows .musicCover{pointer-events:none}#libraryRows .musicText{pointer-events:none}#status{font-size:13px;color:var(--muted);overflow-wrap:anywhere}\n"
"/* File names need their own full-width line on narrow touch screens. */ #files li>span,#files li>button:first-child{flex:0 0 100%;min-width:0;overflow-wrap:anywhere}#files li>select{flex:1 1 100%;width:100%;min-width:0}#files li{gap:6px}#filePane h2,#uploadPane h2,#settingsPane h2{font-size:24px;letter-spacing:-.04em}#settingsPane label{display:block;color:var(--muted);margin-top:16px}#settingsPane select{width:100%;padding:10px;border-radius:10px}\n"
"#uploadPane #writes{border:0;padding:0}#uploadPane input[type=file]{display:block;width:100%;min-width:0}#uploadPane label,#uploadPane #writes small{display:block}#uploadPane #writes details label[for=zipPick]{margin-top:18px}#uploadPane #writes details small{margin-top:10px;line-height:1.5}#uploadPane #writes details button{display:block}#fileWrites{margin:12px 0}#path{font-size:13px}\n"
"#rowActions button{display:block;width:100%;text-align:left;margin:6px 0}#rowActions h2{overflow-wrap:anywhere}\n"
"dialog{border-radius:17px}dialog input,dialog textarea{padding:10px;border-radius:9px}#tagFields label{display:grid;grid-template-columns:24px minmax(0,1fr);align-items:center;gap:5px 8px;padding:7px 0;color:var(--muted)}#tagFields input[type=checkbox]{display:inline-block;width:20px;min-height:20px;height:20px;margin:0;padding:0}#tagFields textarea{display:block;grid-column:1/-1;margin-top:0;color:var(--ink)}\n"
"/* Quiet companion UI: one neutral surface hierarchy and one restrained accent. */\n"
":root{--paper:#101211;--panel:#1b1e1c;--raised:#242824;--line:#303630;--ink:#f2f4f0;--muted:#a8b0a8;--accent:#a0c8b1;--danger:#e4a6a0}\n"
":root[data-theme=\"light\"]{--paper:#f5f6f3;--panel:#fff;--raised:#ebeee9;--line:#dde3dc;--ink:#202820;--muted:#59665c;--accent:#35674e;--danger:#a33c36}\n"
"body{padding-top:max(24px,env(safe-area-inset-top));line-height:1.5}header.brand{margin:4px 0 28px}header.brand h1{font-size:27px;font-weight:700;letter-spacing:-.04em}header.brand small{font-size:12px;letter-spacing:.025em}\n"
"button,input,select,textarea,a.download{border-radius:12px;background:var(--panel);border-color:var(--line)}button,a.download{font-weight:550;transition:background-color .12s,border-color .12s}button:active,a.download:active{background:var(--raised)}button:disabled{opacity:.48}input:focus-visible,textarea:focus-visible,select:focus-visible{outline:2px solid var(--accent);outline-offset:1px}\n"
"#open,#tagSave,#playlistSave,#playlistUpdate,#playlistArtUpdate,#upload,#folderImport,#zipImport{background:var(--accent);border-color:var(--accent);color:var(--paper);font-weight:650}#playlistOpen{background:var(--raised);color:var(--ink);border-color:var(--line)}#coverRemove,#playlistCoverRemove,#playlistClear{color:var(--danger)}\n"
"#login{background:var(--panel);padding:22px;border:1px solid var(--line);border-radius:20px;margin:32px auto}#login input{background:var(--paper)}#login p{font-size:14px;margin:0 0 16px}\n"
".dashboard{gap:10px;margin-bottom:10px}.stat{background:var(--panel);border:1px solid var(--line);border-radius:16px;padding:15px 16px}.stat span{font-size:12px;font-weight:550}.stat strong{font-size:30px;font-weight:650;margin-top:4px}\n"
".storage{background:var(--panel);padding:14px 16px;border:1px solid var(--line);border-radius:16px;margin-bottom:26px}.storage progress,.storage progress::-webkit-progress-bar{background:var(--raised)}.storage progress{height:7px}.storage>div{font-size:13px}\n"
".libraryHead{border:0;padding:0}.libraryHead h2{font-size:23px;font-weight:650}#librarySearch{background:var(--panel);border-radius:13px;font-size:16px;margin:10px 0}#libraryGroup{background:var(--panel);border-radius:10px;color:var(--ink)}\n"
"#libraryRows li{background:var(--panel);border:1px solid var(--line);border-radius:14px;padding:8px 5px 8px 8px;gap:4px 2px;margin:0 0 8px}.musicCover{width:56px;height:56px;flex-basis:56px;border-radius:9px}.musicText strong{font-size:16px;font-weight:650}.musicText small{font-size:13px}#libraryRows .rowMenu{font-size:20px}\n"
"#browser>#bottomNav{background:var(--paper);padding:8px 12px calc(8px + env(safe-area-inset-bottom));gap:6px}#bottomNav button{border-radius:12px;min-height:51px;font-weight:550}#bottomNav button[aria-current=\"page\"]{background:var(--raised);color:var(--ink)}#bottomNav svg{width:21px;height:21px}\n"
"#path{background:var(--panel);border:1px solid var(--line);border-radius:12px}#files li{background:var(--panel);border:1px solid var(--line);border-radius:14px;padding:10px;margin:8px 0;gap:6px}#files li>button:first-child,#files li>span{font-weight:600}#files li button,#files li select,#files li a.download{background:var(--paper);font-size:14px}#files li>select{margin:0}\n"
"#uploadPane #writes{background:var(--panel);border:1px solid var(--line);border-radius:16px;padding:14px}#uploadPane #writes details{border-top:1px solid var(--line);margin-top:10px}#uploadPane #writes input{background:var(--paper)}#settingsPane #themeChoice{background:var(--panel)}#sessionInfo{background:var(--panel);padding:14px;border:1px solid var(--line);border-radius:14px}\n"
"dialog{border-radius:20px;padding:18px;background:var(--paper);border-color:var(--line)}dialog h2{font-size:22px;letter-spacing:-.03em}dialog small{color:var(--muted);opacity:1}dialog textarea{resize:vertical}#tagFields label{padding:9px 0;border-bottom:1px solid var(--line)}#tagFields textarea{border-radius:10px}#coverSection,#lrcSection,.playlistArt{background:var(--panel);border:1px solid var(--line);border-radius:14px;padding:12px;margin:14px 0;min-width:0}#coverSection input,#lrcSection textarea,.playlistArt input{background:var(--paper);max-width:100%;min-width:0}#rowActions button{background:var(--panel)}\n"
"@media(prefers-reduced-motion:reduce){button,a.download{transition:none}}@media(max-width:350px){body{padding-left:12px;padding-right:12px}dialog{padding:12px}.stat{padding:12px}.musicCover{width:48px;height:48px;flex-basis:48px}#browser>#bottomNav{gap:3px;padding-left:6px;padding-right:6px}}\n"
":root:not([data-theme=\"light\"]){--paper:#000;--panel:#111;--raised:#1b1b1b;--line:#282828;--ink:#f5f5f5;--muted:#a5a5a5;--accent:#a7d8c2}\n"
"body{max-width:48rem}header.brand{margin-bottom:20px}\n"
"#libraryRows li{border:0;border-bottom:1px solid var(--line);border-radius:0;background:transparent;padding:9px 0;margin:0;gap:8px}\n"
".musicCover{width:60px;height:60px;flex-basis:60px;border-radius:9px;background:var(--raised)}\n"
".musicText strong{font-size:16px}.musicText small{font-size:13px}\n"
".libControls{flex-wrap:wrap;justify-content:flex-start;gap:8px}\n"
"#releaseFilter{font:inherit;font-size:13px;min-height:40px;padding:6px 12px;border-radius:10px;max-width:100%}\n"
"#libraryDetail{padding:12px 0 18px;border-bottom:1px solid var(--line);margin:0 0 8px}\n"
"#libraryDetail h2{font-size:25px;margin:10px 0 4px;overflow-wrap:anywhere}\n"
"#libraryDetail img{width:128px;height:128px;object-fit:cover;border-radius:12px}\n"
"#libraryDetail .artistLinks{display:flex;flex-wrap:wrap;gap:5px}\n"
"#libraryDetail .artistLinks button{color:var(--accent);background:none;border:0;padding:6px 8px;margin:0;min-height:36px}\n"
"#libraryDetail dl{display:grid;grid-template-columns:auto minmax(0,1fr);gap:6px 12px;font-size:13px;margin:14px 0}\n"
"#libraryDetail dt{color:var(--muted)}#libraryDetail dd{margin:0;overflow-wrap:anywhere}\n"
"#libraryDetail .detailActions{display:flex;gap:8px;flex-wrap:wrap}\n"
"#browser>#bottomNav{width:min(100%,48rem)}\n"
"#libraryRows li.moreSentinel{display:block;min-height:1px;border:0;padding:0}\n"
"#libraryTools{display:flex;gap:8px;flex-wrap:wrap;margin:8px 0}#libraryTools button{font-size:13px;min-height:40px}\n"
PLAYLIST_DRAG_STYLE
":root{--icon-library:#91baff;--icon-albums:#c4a7ff;--icon-artists:#79dfbc;--icon-tracks:#f4a6ce;--icon-playlist:#ffb878;--icon-folder:#f3d17b;--icon-upload:#73dce4;--icon-settings:#b9bec9;--icon-danger:#f3a2a8}\n"
":root[data-theme=\"light\"]{--icon-library:#285caa;--icon-albums:#7446b8;--icon-artists:#227a5c;--icon-tracks:#a63b77;--icon-playlist:#a55617;--icon-folder:#886105;--icon-upload:#077781;--icon-settings:#596473;--icon-danger:#ab3447}\n"
".uiIcon{width:20px;height:20px;flex:0 0 auto;vertical-align:middle;pointer-events:none}\n"
".icon-library,.icon-refresh,.icon-search,.icon-back{color:var(--icon-library)}.icon-albums,.icon-edit{color:var(--icon-albums)}.icon-artists,.icon-save{color:var(--icon-artists)}.icon-tracks{color:var(--icon-tracks)}.icon-playlist,.icon-plus{color:var(--icon-playlist)}.icon-folder,.icon-image{color:var(--icon-folder)}.icon-upload,.icon-download{color:var(--icon-upload)}.icon-settings,.icon-more,.icon-grip,.icon-up,.icon-down,.icon-lock{color:var(--icon-settings)}.icon-remove,.icon-trash{color:var(--icon-danger)}\n"
".iconLabel{display:inline-flex;align-items:center;justify-content:center;gap:8px;max-width:100%;min-width:0;text-align:left;overflow-wrap:anywhere}\n"
"button:disabled .uiIcon{opacity:.65}button:focus-visible,a:focus-visible,select:focus-visible{outline:2px solid var(--accent);outline-offset:2px}\n"
"button,input,select,textarea{max-width:100%;min-width:0}button,a.download{overflow-wrap:anywhere}input[type=file]{max-width:100%;min-width:0;width:100%}input[type=file]::file-selector-button{font:inherit;padding:7px 10px;border:1px solid var(--line);border-radius:8px;background:var(--raised);color:var(--ink);margin-right:8px}\n"
"@media(prefers-reduced-motion:reduce){*,*::before,*::after{animation:none!important;transition:none!important}}\n"
"\n"
"body{max-width:52rem;padding-bottom:calc(112px + env(safe-area-inset-bottom));overflow-wrap:anywhere}\n"
"h2,h3{line-height:1.25}button,a.download{line-height:1.35}small{line-height:1.4}\n"
"#browser>#bottomNav{width:min(100%,52rem);grid-template-columns:repeat(4,minmax(0,1fr));padding-left:max(8px,env(safe-area-inset-left));padding-right:max(8px,env(safe-area-inset-right))}\n"
"#bottomNav button{min-width:0;min-height:56px;gap:5px;font-size:12px;line-height:1.15}\n"
"#bottomNav button[aria-current=\"page\"] svg{color:var(--nav-color)}#tab-library{--nav-color:var(--icon-library)}#tab-upload{--nav-color:var(--icon-upload)}#tab-tags{--nav-color:var(--icon-folder)}#tab-settings{--nav-color:var(--icon-settings)}\n"
"#bottomNav button[aria-current=\"page\"]{box-shadow:inset 0 0 0 1px var(--line);background:var(--raised)}\n"
".stat span{display:flex;align-items:center;gap:7px}.stat .uiIcon{width:17px;height:17px}\n"
".storage>div{flex-wrap:wrap}.storage b{margin-left:auto}\n"
"#librarySearch{padding-left:16px;min-height:48px}.libControls{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:8px}\n"
"#libraryGroup,#releaseFilter{width:100%;min-width:0;min-height:44px;font-size:16px;padding:8px 10px}\n"
"#libraryGroup:only-child,#libraryGroup:has(+ #releaseFilter[hidden]){grid-column:1/-1}\n"
".libControls button,#libraryTools button{min-height:44px;font-size:14px}\n"
"#libraryRows li{min-width:0;gap:6px;padding:10px 0}\n"
"#libraryRows .musicRow{gap:12px;min-height:60px}.musicCover{background:var(--raised);border:1px solid var(--line);border-radius:12px}\n"
".musicCover[data-kind=\"artists\"]{border-radius:50%}.musicCover .uiIcon{width:26px;height:26px}\n"
"#libraryRows .rowMenu{display:grid;place-items:center;min-height:44px;width:44px;border-radius:12px}\n"
"#libraryRows .rowMenu:active{background:var(--raised)}\n"
"#libraryDetail{display:grid;grid-template-columns:minmax(0,1fr);gap:10px;padding:12px 0 20px}\n"
"#libraryDetail>button{justify-self:start;margin:0}\n"
"#libraryDetail h2{margin:0}#libraryDetail .detailCover{width:128px;height:128px;display:grid;place-items:center}\n"
"#libraryDetail .detailCover .uiIcon{width:46px;height:46px}\n"
"#libraryDetail .detailCover img{width:100%;height:100%;border-radius:inherit}\n"
"#libraryDetail .artistLinks button{min-height:44px;border:1px solid var(--line);border-radius:12px;padding:8px 12px}\n"
"#libraryDetail dl{grid-template-columns:minmax(0,1fr) minmax(0,1.8fr);margin:4px 0;gap:8px 14px}\n"
"#libraryDetail .detailActions button{flex:1 1 auto}\n"
"#rowActions button.iconLabel{display:flex;justify-content:flex-start}\n"
"dialog{box-sizing:border-box;max-width:calc(100% - 24px);width:min(calc(100% - 24px),36rem);max-height:calc(100vh - 24px);max-height:calc(100dvh - 24px);overscroll-behavior:contain;overflow-wrap:anywhere}\n"
"#tagSave .uiIcon,#playlistUpdate .uiIcon,#playlistArtUpdate .uiIcon,#upload .uiIcon,#folderImport .uiIcon,#zipImport .uiIcon{color:currentColor}dialog h2{padding-right:0}dialog select{display:block;width:100%;padding:10px;border-radius:12px;margin:6px 0}dialog img{max-width:100%}\n"
"#playlistRows li div{justify-content:flex-start;gap:6px}#playlistRows li div button{min-width:44px;min-height:44px}\n"
"#files li>button:first-child.iconLabel,#files li>span.iconLabel{justify-content:flex-start}\n"
"#files li>span.iconLabel{display:flex}#files li>select{min-height:44px}\n"
"#portraitImage{display:block;margin:8px 0}#portraitResults section{display:grid;grid-template-columns:88px minmax(0,1fr);gap:8px 12px;align-items:start;padding:12px 0;border-top:1px solid var(--line)}#portraitResults section img{max-width:88px;height:auto!important;aspect-ratio:1}#portraitResults section p{margin:0;font-size:13px}#portraitResults section button{grid-column:2;margin:0}\n"
"@media(min-width:700px){body{padding-left:max(32px,env(safe-area-inset-left));padding-right:max(32px,env(safe-area-inset-right))}.dashboard{gap:14px}.stat{padding:20px}#libraryDetail{grid-template-columns:148px minmax(0,1fr);align-items:start}#libraryDetail>button,#libraryDetail .artistLinks,#libraryDetail dl,#libraryDetail .detailActions{grid-column:1/-1}#libraryDetail h2{align-self:center}#libraryDetail .detailCover{width:148px;height:148px}}\n"
"@media(max-width:350px){body{padding-left:max(12px,env(safe-area-inset-left));padding-right:max(12px,env(safe-area-inset-right))}.musicCover{width:48px;height:48px;flex-basis:48px}.musicText strong{font-size:15px}#libraryRows .musicRow{gap:8px}#bottomNav button{font-size:11px}#login{padding:16px}.stat strong{font-size:26px}#libraryDetail dl{grid-template-columns:minmax(0,1fr);gap:3px}#libraryDetail dd{margin-bottom:7px}#portraitResults section{grid-template-columns:minmax(0,1fr)}#portraitResults section button{grid-column:1}}\n"
"#manageShortcuts{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(135px,100%),1fr));gap:10px;margin:0 0 12px}#manageShortcuts:has(>button[hidden]):has(>button:not([hidden])){grid-template-columns:1fr}#manageShortcuts:not(:has(>button:not([hidden]))){display:none}#manageShortcuts button{margin:0;padding:10px 12px;justify-content:flex-start;font-size:14px;min-height:48px;text-align:left}\n"
"header.brand{margin:0 0 18px}header.brand h1{font-size:clamp(23px,6.6vw,29px)}.dashboard{gap:10px;margin:0 0 10px}.stat{padding:12px 14px}.stat strong{font-size:27px}.storage{margin:0 0 22px;padding:14px}.libraryHead h2{font-size:22px}#librarySearch{margin:8px 0;min-height:44px}#libraryStatus{margin:6px 0;min-height:0}#libraryTools{margin:8px 0 10px}#libraryTools button{margin:0;flex:1}#browser>#bottomNav{gap:5px;padding-top:6px;padding-bottom:calc(6px + env(safe-area-inset-bottom));}#bottomNav button{margin:0;min-height:53px}#libraryRows .musicRow{min-height:54px}.musicCover{width:54px;height:54px;flex-basis:54px}\n"
"#playlistDialog{padding:16px}#playlistDialog h2{margin:0}#playlistDialog .playlistHeader{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:12px}#playlistDialog .playlistHeader button{margin:0;flex:none}#playlistDialog .playlistPanel{padding:12px;border:1px solid var(--line);border-radius:14px;margin:12px 0}#playlistDialog .playlistPanel label{margin:0}#playlistDialog .playlistPanel input,#playlistDialog .playlistPanel select{margin:6px 0}#playlistDialog .playlistPanel button{margin:0}#playlistDialog .playlistActions{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(136px,100%),1fr));gap:8px;margin-top:12px}#playlistDialog .playlistActions button{margin:0}#playlistDialog #playlistRows li{display:grid;grid-template-columns:minmax(0,1fr);gap:4px;padding:10px 0}#playlistDialog #playlistRows li div{display:flex;gap:4px;flex-wrap:wrap}#playlistDialog #playlistRows li div button{margin:0;padding:6px}#playlistPickerRows{list-style:none;padding:0;margin:0}#playlistPickerRows li{display:flex;flex-wrap:nowrap;gap:8px}#playlistPickerRows li button{flex:none;margin:0}#playlistPickerRows li span{min-width:0;overflow-wrap:anywhere}#playlistDialog .playlistArt{margin:12px 0}#playlistDialog .playlistArt summary{cursor:pointer}#playlistStatus{margin:8px 0;color:var(--muted)} \n"
"@media(min-width:600px){#playlistDialog #playlistRows li{grid-template-columns:minmax(0,1fr) auto;align-items:center}}\n"
".fileHead{display:flex;align-items:center;gap:8px;margin:0 0 12px}.fileHead h2{flex:1;margin:0}.fileHead button,#fileNav button{margin:0;min-height:44px;flex:none}.fileHead #fileOptions,#fileNav>button{width:44px;padding:10px;justify-content:center}#fileNav{display:flex;align-items:center;gap:8px;margin:0 0 10px}#path{flex:1;min-width:0;display:flex;align-items:center;gap:3px;overflow:auto;white-space:nowrap;margin:0;padding:4px;scrollbar-width:thin}#path button{white-space:nowrap;min-height:34px;padding:5px 8px;background:transparent;border:0;font-size:13px}#path button:last-child{font-weight:700;color:var(--ink)}#path span{color:var(--muted);flex:none}#fileSearch{width:100%;min-height:44px;margin:0 0 10px}.fileQuick,.selectionActions{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:8px}.fileQuick button,.selectionActions button{margin:0;min-width:0;min-height:44px;justify-content:center}#fileSelection,#fileClipboard{border:1px solid var(--line);border-radius:12px;padding:10px;margin:10px 0}.selectionHead{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:8px}.selectionHead button{margin:0;font-size:13px}#fileClipboard p{margin:0 0 8px;overflow-wrap:anywhere}#fileStatus{color:var(--muted);font-size:13px;margin:12px 0 6px;overflow-wrap:anywhere}#files{margin:0;border:1px solid var(--line);border-radius:14px;background:var(--panel);overflow:hidden}#files:empty{display:none}#files li{display:flex;flex-wrap:nowrap;align-items:center;gap:8px;background:transparent;border:0;border-bottom:1px solid var(--line);border-radius:0;padding:6px 8px;margin:0;min-height:58px}#files li:last-child{border-bottom:0}#files li .fileName{display:flex;align-items:center;gap:10px;flex:1 1 0;min-width:0;width:auto;min-height:44px;border:0;background:transparent;margin:0;padding:4px;color:var(--ink);text-align:left;text-decoration:none;font-weight:600;font-size:14px}#files .fileName .uiIcon{width:25px;height:25px;flex:none}#files .fileText{display:block;min-width:0;flex:1;overflow:hidden}#files .fileLabel{display:block;overflow-wrap:anywhere;line-height:1.25}#files .fileType{display:block;font-weight:400;color:var(--muted);font-size:12px;line-height:1.35;margin-top:3px}#files li .fileMenu{flex:0 0 44px;display:grid;place-items:center;width:44px;height:44px;padding:8px;margin:0;background:transparent;border:0}#files li .fileCheck{width:24px;height:24px;flex:none;margin:0 0 0 4px;accent-color:var(--accent)}#files li[data-selected=true]{background:color-mix(in srgb,var(--accent) 12%,var(--panel))}#files li .fileName:focus-visible,#files li .fileMenu:focus-visible{outline:2px solid var(--accent);outline-offset:-2px}#filePages{display:flex;align-items:center;justify-content:space-between;gap:6px;margin-top:12px}#filePages button{margin:0}#filePageLabel{color:var(--muted);font-size:13px}#rowActionButtons button{justify-content:flex-start;text-align:left}#rowActionTitle{overflow-wrap:anywhere}@media(max-width:359px){#fileNav{gap:4px}.fileHead button{padding:8px}#files li{gap:4px;padding:5px}#files li .fileMenu{flex-basis:44px}}\n"
"</style><header class=\"brand\"><h1>diskOSlogisch</h1><small><span class=\"dot\"></span>Server Mode</small></header>\n"
"<section id=\"login\"><h2>Connect to your Disc</h2><p>Enter the access code shown on the player. Use a trusted private network only (HTTP).</p><input id=\"code\" type=\"password\" autocomplete=\"off\" autocapitalize=\"none\" spellcheck=\"false\" aria-label=\"Access code\"><button id=\"open\">Open library</button></section>\n"
"<main id=\"browser\" hidden><div id=\"manageShortcuts\"><button id=\"libraryPlaylist\" hidden class=\"iconLabel\"><svg class=\"uiIcon icon-playlist\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 5h16M4 10h11M4 15h8m5 0v6m-3-3h6\"/></svg>Playlists</button><button id=\"portraitManage\" hidden class=\"iconLabel\"><svg class=\"uiIcon icon-artists\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><circle cx=\"12\" cy=\"8\" r=\"3.5\"/><path d=\"M4.5 20v-1a7.5 7.5 0 0 1 15 0v1z\"/></svg>Artist images</button></div><section id=\"libraryDialog\" hidden><div class=\"dashboard\"><div class=\"stat\"><span><svg class=\"uiIcon icon-tracks\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M9 17V5l11-2v12M9 9l11-2\"/><ellipse cx=\"6\" cy=\"17.5\" rx=\"3\" ry=\"2.5\"/><ellipse cx=\"17\" cy=\"15.5\" rx=\"3\" ry=\"2.5\"/></svg>Tracks</span><strong id=\"trackCount\">—</strong></div><div class=\"stat\"><span><svg class=\"uiIcon icon-albums\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><circle cx=\"12\" cy=\"12\" r=\"8.5\"/><circle cx=\"12\" cy=\"12\" r=\"2.5\"/><path d=\"M6.5 11a5.5 5.5 0 0 1 4.5-4.5m6.5 6.5a5.5 5.5 0 0 1-4.5 4.5\"/></svg>Albums</span><strong id=\"albumCountStat\">—</strong></div></div><div class=\"storage\"><div><span id=\"storageLabel\">Test storage</span><b id=\"storageValue\">—</b></div><progress id=\"storageBar\" max=\"100\" value=\"0\"></progress></div><div class=\"libraryHead\"><h2>Music Library</h2><button id=\"libraryRefresh\" aria-label=\"Refresh library\" title=\"Refresh library\"><svg class=\"uiIcon icon-refresh\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M20 10a8 8 0 1 0-1.9 7.2M20 4v6h-6\"/></svg></button></div><input id=\"librarySearch\" type=\"search\" placeholder=\"Search your music…\" aria-label=\"Search library\"><div class=\"libControls\"><select id=\"libraryGroup\" aria-label=\"Group library\"><option value=\"albums\">Albums</option><option value=\"artists\">Artists</option><option value=\"tracks\">Songs</option></select><select id=\"releaseFilter\" aria-label=\"Release type\"><option value=\"\">All releases</option><option value=\"album\">Albums</option><option value=\"ep\">EPs</option><option value=\"single\">Singles</option><option value=\"podcast\">Podcasts</option><option value=\"unclassified\">Unclassified</option></select><button id=\"libraryPause\" hidden>Pause scan</button><button id=\"libraryOpen\" hidden>Scan library</button></div><p id=\"libraryStatus\" aria-live=\"polite\"></p><div id=\"libraryTools\" hidden></div><section id=\"libraryDetail\" hidden></section><ul id=\"libraryRows\"></ul><nav id=\"libraryPages\" aria-label=\"Library pages\" hidden><button id=\"libraryPrevious\">Previous page</button> <button id=\"libraryMore\">Next page</button></nav><button id=\"libraryClose\" hidden>Close scan</button></section><section id=\"filePane\" hidden><div class=\"fileHead\"><h2>Files</h2><button id=\"fileSelect\" hidden>Select</button><button id=\"fileOptions\" aria-label=\"Folder actions\"></button></div><nav id=\"fileNav\" aria-label=\"File navigation\"><button id=\"up\" aria-label=\"Parent folder\"></button><div id=\"path\" aria-label=\"Folder path\"></div><button id=\"reload\" aria-label=\"Refresh folder\"></button></nav><input id=\"fileSearch\" type=\"search\" placeholder=\"Filter visible files…\" aria-label=\"Filter files on this page\"><div id=\"fileWrites\" hidden><div class=\"fileQuick\"><button id=\"mkdir\">New folder</button><button id=\"fileUpload\">Upload here</button></div><div id=\"fileSelection\" hidden><div class=\"selectionHead\"><strong id=\"fileSelectedCount\"></strong><button id=\"fileSelectAll\">Select all shown</button></div><div class=\"selectionActions\"><button id=\"fileCopy\">Copy</button><button id=\"fileMove\">Move</button><button id=\"fileDelete\">Move to Trash</button><button id=\"fileAdd\">Add to playlist</button></div></div><div id=\"fileClipboard\" hidden><p id=\"clipboard\" aria-live=\"polite\"></p><div class=\"fileQuick\"><button id=\"paste\">Paste here</button><button id=\"cancelPaste\">Cancel</button></div></div><div hidden><button id=\"playlistOpen\">Playlist files</button><button id=\"trashOpen\">Trash</button><button id=\"transfersOpen\">Incomplete uploads</button><button id=\"albumEdit\">Edit this album</button></div></div><p id=\"fileStatus\" role=\"status\"></p><ul id=\"files\"></ul><nav id=\"filePages\" aria-label=\"Folder pages\" hidden><button id=\"filePrevious\">Previous</button><span id=\"filePageLabel\"></span><button id=\"fileNext\">Next</button></nav></section><section id=\"uploadPane\" hidden><h2>Upload music</h2><p id=\"uploadDest\"></p><button id=\"chooseDestination\" class=\"iconLabel\"><svg class=\"uiIcon icon-folder\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M3 7a2 2 0 0 1 2-2h5l2 2h7a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z\"/></svg>Choose destination folder</button><section id=\"writes\" hidden><label for=\"pick\">Select music files</label><input id=\"pick\" type=\"file\" multiple><button id=\"upload\" class=\"iconLabel\"><svg class=\"uiIcon icon-upload\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M7 17H5a4 4 0 0 1-.8-7.9A7 7 0 0 1 17.7 8a4.5 4.5 0 0 1 1.8 8.7H17M12 21V11m-4 4 4-4 4 4\"/></svg>Upload selected files</button><details><summary>Import albums or folders</summary><label for=\"folderPick\">Choose folders (if supported by browser)</label><input id=\"folderPick\" type=\"file\" webkitdirectory multiple><button id=\"folderImport\" class=\"iconLabel\"><svg class=\"uiIcon icon-folder\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M3 7a2 2 0 0 1 2-2h5l2 2h7a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z\"/></svg>Import folders</button><label for=\"zipPick\">Choose ZIP archive</label><input id=\"zipPick\" type=\"file\" accept=\".zip,application/zip\"><button id=\"zipImport\" class=\"iconLabel\"><svg class=\"uiIcon icon-upload\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M7 17H5a4 4 0 0 1-.8-7.9A7 7 0 0 1 17.7 8a4.5 4.5 0 0 1 1.8 8.7H17M12 21V11m-4 4 4-4 4 4\"/></svg>Import ZIP</button><small>Folder structure retained. Existing files never overwritten. ZIP extracts on your phone.</small></details><button id=\"uploadCancel\" hidden>Cancel upload</button><progress id=\"progress\" value=\"0\" max=\"100\" hidden></progress><p id=\"transfer\" aria-live=\"polite\"></p></section><p id=\"uploadReadOnly\" hidden>Uploads are unavailable in this read-only session.</p></section><section id=\"settingsPane\" hidden><h2>Settings</h2><p id=\"sessionInfo\"></p><label for=\"themeChoice\">Appearance</label><select id=\"themeChoice\"><option value=\"dark\">Dark</option><option value=\"light\">Light</option><option value=\"system\">System</option></select><p>Server Mode uses a trusted private network. End the session on the Disc to return to local playback.</p><button id=\"lock\" class=\"iconLabel\"><svg class=\"uiIcon icon-lock\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"5\" y=\"10\" width=\"14\" height=\"11\" rx=\"2\"/><path d=\"M8 10V7a4 4 0 0 1 8 0v3m-4 5v2\"/></svg>Lock session</button></section><nav id=\"bottomNav\" aria-label=\"Main navigation\"><button id=\"tab-library\" aria-current=\"page\"><svg class=\"uiIcon icon-library\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"3\" y=\"4\" width=\"4\" height=\"16\" rx=\"1\"/><rect x=\"9\" y=\"4\" width=\"4\" height=\"16\" rx=\"1\"/><path d=\"m16 5 4-1 3 15-4 1z\"/></svg><span>Library</span></button><button id=\"tab-upload\" aria-current=\"false\"><svg class=\"uiIcon icon-upload\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M7 17H5a4 4 0 0 1-.8-7.9A7 7 0 0 1 17.7 8a4.5 4.5 0 0 1 1.8 8.7H17M12 21V11m-4 4 4-4 4 4\"/></svg><span>Upload</span></button><button id=\"tab-tags\" aria-current=\"false\"><svg class=\"uiIcon icon-folder\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M3 7a2 2 0 0 1 2-2h5l2 2h7a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z\"/></svg><span>Files</span></button><button id=\"tab-settings\" aria-current=\"false\"><svg class=\"uiIcon icon-settings\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 6h16M4 12h16M4 18h16\"/><circle cx=\"8\" cy=\"6\" r=\"2\" fill=\"var(--paper)\"/><circle cx=\"15\" cy=\"12\" r=\"2\" fill=\"var(--paper)\"/><circle cx=\"10\" cy=\"18\" r=\"2\" fill=\"var(--paper)\"/></svg><span>Settings</span></button></nav></main><p id=\"status\" aria-live=\"polite\">Locked</p><dialog id=\"trashDialog\"><h2>Trash</h2><ul id=\"trashRows\"></ul><p id=\"trashStatus\" aria-live=\"polite\"></p><button id=\"trashFirst\" hidden>First page</button> <button id=\"trashNext\" hidden>Next page</button> <button id=\"trashEmpty\">Empty Trash</button> <button id=\"trashClose\">Close</button></dialog><dialog id=\"transfersDialog\"><h2>Incomplete uploads</h2><small id=\"transfersFolder\"></small><p>Only recovery records in this folder. Discarding a record never removes the final music file.</p><ul id=\"transferRows\"></ul><p id=\"transfersStatus\" aria-live=\"polite\"></p><button id=\"transfersFirst\" hidden>First page</button> <button id=\"transfersNext\" hidden>Next page</button> <button id=\"transfersClose\">Close</button></dialog><dialog id=\"rowActions\"><h2 id=\"rowActionTitle\">Actions</h2><div id=\"rowActionButtons\"></div><button id=\"rowActionClose\">Close</button></dialog><dialog id=\"playlistDialog\"><div class=\"playlistHeader\"><h2>Playlists</h2><button id=\"playlistClose\">Done</button></div><div id=\"nativeShortcut\" hidden class=\"playlistPanel\"><button id=\"nativeManage\" hidden class=\"iconLabel\"><svg class=\"uiIcon icon-playlist\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 5h16M4 10h11M4 15h8m5 0v6m-3-3h6\"/></svg>On-device playlists</button><small>Edit playlists already on the Disc, or create a new one directly.</small></div><div id=\"playlistFileEditor\"><h3>Playlist files</h3><small>Create or edit portable playlists on the SD card.</small><section class=\"playlistPanel\"><label for=\"playlistExisting\">Your saved playlists</label><select id=\"playlistExisting\"><option value=\"\">Choose a playlist</option></select><div class=\"playlistActions\"><button id=\"playlistLoad\">Open playlist</button><button id=\"playlistNew\">New playlist</button></div></section><p id=\"playlistSource\"></p><label for=\"playlistName\">Name</label><input id=\"playlistName\" maxlength=\"100\" placeholder=\"New playlist\"><details class=\"playlistArt\"><summary>Playlist cover</summary><img id=\"playlistCoverImage\" alt=\"Playlist cover preview\" hidden><div><small>Choose an image or use a song’s cover.</small><label for=\"playlistCoverPick\">Choose image</label><input id=\"playlistCoverPick\" type=\"file\" accept=\"image/jpeg,image/png\"><button id=\"playlistCoverRemove\" hidden class=\"iconLabel\"><svg class=\"uiIcon icon-trash\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 6h16m-13 0 1 15h8l1-15M9 6V3h6v3m-5 4v7m4-7v7\"/></svg>Remove cover</button><button id=\"playlistArtUpdate\" hidden class=\"iconLabel\"><svg class=\"uiIcon icon-save\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"4\" y=\"3\" width=\"16\" height=\"18\" rx=\"2\"/><path d=\"M8 3v6h8V3M8 21v-7h8v7\"/></svg>Save cover change</button></div></details><section class=\"playlistPanel\"><label for=\"playlistSearch\">Add songs</label><input id=\"playlistSearch\" type=\"search\" placeholder=\"Search songs or artists\"><ul id=\"playlistPickerRows\"></ul><button id=\"playlistPickerMore\" hidden>More results</button><small id=\"playlistPickerStatus\"></small></section><h3 id=\"playlistNotice\"></h3><ul id=\"playlistRows\"></ul><div class=\"playlistActions\"><button id=\"playlistUpdate\" hidden class=\"iconLabel\"><svg class=\"uiIcon icon-save\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"4\" y=\"3\" width=\"16\" height=\"18\" rx=\"2\"/><path d=\"M8 3v6h8V3M8 21v-7h8v7\"/></svg>Save track changes</button> <button id=\"playlistSave\">Create playlist</button> <button id=\"playlistClear\">Discard draft</button></div><p id=\"playlistStatus\" aria-live=\"polite\"></p></div></dialog><dialog id=\"tagDialog\"><h2 id=\"tagTitle\">Music tags</h2><small id=\"tagHint\">Check only fields you want to replace; checked empty fields are cleared.</small><details id=\"albumScope\" hidden><summary id=\"albumCount\">Album tracks</summary><ul id=\"albumTracks\"></ul></details><div id=\"tagFields\"></div><section id=\"coverSection\"><h3>Front cover</h3><p id=\"coverInfo\"></p><img id=\"coverImage\" alt=\"Embedded front cover\" hidden style=\"max-width:160px;max-height:160px;border-radius:8px;object-fit:contain\"><p id=\"artHint\"></p><label for=\"coverPick\">Select JPEG or PNG (converted on phone)</label><input id=\"coverPick\" type=\"file\" accept=\"image/jpeg,image/png\"><button id=\"coverSave\" class=\"iconLabel\"><svg class=\"uiIcon icon-image\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"3\" y=\"3\" width=\"18\" height=\"18\" rx=\"3\"/><circle cx=\"9\" cy=\"9\" r=\"2\"/><path d=\"m4 18 5-5 4 4 4-5 4 4\"/></svg>Replace front cover</button> <button id=\"coverRemove\" class=\"iconLabel\"><svg class=\"uiIcon icon-trash\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 6h16m-13 0 1 15h8l1-15M9 6V3h6v3m-5 4v7m4-7v7\"/></svg>Remove front cover</button></section><section id=\"lrcSection\" hidden><h3>External LRC</h3><small>Sibling .lrc file; takes priority over embedded lyrics on diskOS.</small><textarea id=\"lrcText\" rows=\"7\" aria-label=\"External LRC\"></textarea><button id=\"lrcSave\">Save LRC file</button><p id=\"lrcInfo\" aria-live=\"polite\"></p></section><p id=\"tagStatus\" aria-live=\"polite\"></p><button id=\"tagSave\" class=\"iconLabel\"><svg class=\"uiIcon icon-save\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"4\" y=\"3\" width=\"16\" height=\"18\" rx=\"2\"/><path d=\"M8 3v6h8V3M8 21v-7h8v7\"/></svg>Save changes</button> <button id=\"tagClose\">Close</button></dialog>"
PORTRAIT_MARKUP
DOWNLOAD_RESUME_MARKUP
"<script>\n"
"const el=id=>document.getElementById(id), code=el('code'), status=el('status'), files=el('files');\n"
"const uiIcons={file:'<svg class=\"uiIcon icon-file\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M13 3H6a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V10zM13 3v7h7\"/></svg>',copy:'<svg class=\"uiIcon icon-copy\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"8\" y=\"8\" width=\"12\" height=\"12\" rx=\"2\"/><path d=\"M16 8V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h2\"/></svg>',move:'<svg class=\"uiIcon icon-move\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 12h16m-5-5 5 5-5 5M4 4v16\"/></svg>',paste:'<svg class=\"uiIcon icon-paste\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"5\" y=\"5\" width=\"14\" height=\"16\" rx=\"2\"/><rect x=\"9\" y=\"3\" width=\"6\" height=\"4\" rx=\"1\"/></svg>',library:'<svg class=\"uiIcon icon-library\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"3\" y=\"4\" width=\"4\" height=\"16\" rx=\"1\"/><rect x=\"9\" y=\"4\" width=\"4\" height=\"16\" rx=\"1\"/><path d=\"m16 5 4-1 3 15-4 1z\"/></svg>',albums:'<svg class=\"uiIcon icon-albums\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><circle cx=\"12\" cy=\"12\" r=\"8.5\"/><circle cx=\"12\" cy=\"12\" r=\"2.5\"/><path d=\"M6.5 11a5.5 5.5 0 0 1 4.5-4.5m6.5 6.5a5.5 5.5 0 0 1-4.5 4.5\"/></svg>',artists:'<svg class=\"uiIcon icon-artists\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><circle cx=\"12\" cy=\"8\" r=\"3.5\"/><path d=\"M4.5 20v-1a7.5 7.5 0 0 1 15 0v1z\"/></svg>',tracks:'<svg class=\"uiIcon icon-tracks\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M9 17V5l11-2v12M9 9l11-2\"/><ellipse cx=\"6\" cy=\"17.5\" rx=\"3\" ry=\"2.5\"/><ellipse cx=\"17\" cy=\"15.5\" rx=\"3\" ry=\"2.5\"/></svg>',playlist:'<svg class=\"uiIcon icon-playlist\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 5h16M4 10h11M4 15h8m5 0v6m-3-3h6\"/></svg>',folder:'<svg class=\"uiIcon icon-folder\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M3 7a2 2 0 0 1 2-2h5l2 2h7a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z\"/></svg>',upload:'<svg class=\"uiIcon icon-upload\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M7 17H5a4 4 0 0 1-.8-7.9A7 7 0 0 1 17.7 8a4.5 4.5 0 0 1 1.8 8.7H17M12 21V11m-4 4 4-4 4 4\"/></svg>',settings:'<svg class=\"uiIcon icon-settings\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 6h16M4 12h16M4 18h16\"/><circle cx=\"8\" cy=\"6\" r=\"2\" fill=\"var(--paper)\"/><circle cx=\"15\" cy=\"12\" r=\"2\" fill=\"var(--paper)\"/><circle cx=\"10\" cy=\"18\" r=\"2\" fill=\"var(--paper)\"/></svg>',more:'<svg class=\"uiIcon icon-more\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><circle cx=\"5\" cy=\"12\" r=\"1\"/><circle cx=\"12\" cy=\"12\" r=\"1\"/><circle cx=\"19\" cy=\"12\" r=\"1\"/></svg>',refresh:'<svg class=\"uiIcon icon-refresh\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M20 10a8 8 0 1 0-1.9 7.2M20 4v6h-6\"/></svg>',back:'<svg class=\"uiIcon icon-back\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"m14 5-7 7 7 7\"/></svg>',edit:'<svg class=\"uiIcon icon-edit\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"m4 20 1-5L16 4a2 2 0 0 1 3 0l1 1a2 2 0 0 1 0 3L9 19zM14 6l4 4\"/></svg>',image:'<svg class=\"uiIcon icon-image\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"3\" y=\"3\" width=\"18\" height=\"18\" rx=\"3\"/><circle cx=\"9\" cy=\"9\" r=\"2\"/><path d=\"m4 18 5-5 4 4 4-5 4 4\"/></svg>',download:'<svg class=\"uiIcon icon-download\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M12 3v12m-5-5 5 5 5-5M4 16v3a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2v-3\"/></svg>',up:'<svg class=\"uiIcon icon-up\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M12 20V4m-6 6 6-6 6 6\"/></svg>',down:'<svg class=\"uiIcon icon-down\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M12 4v16m-6-6 6 6 6-6\"/></svg>',remove:'<svg class=\"uiIcon icon-remove\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"m6 6 12 12M18 6 6 18\"/></svg>',grip:'<svg class=\"uiIcon icon-grip\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M9 5h6M9 9h6M9 15h6M9 19h6\"/></svg>',save:'<svg class=\"uiIcon icon-save\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"4\" y=\"3\" width=\"16\" height=\"18\" rx=\"2\"/><path d=\"M8 3v6h8V3M8 21v-7h8v7\"/></svg>',trash:'<svg class=\"uiIcon icon-trash\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M4 6h16m-13 0 1 15h8l1-15M9 6V3h6v3m-5 4v7m4-7v7\"/></svg>',lock:'<svg class=\"uiIcon icon-lock\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><rect x=\"5\" y=\"10\" width=\"14\" height=\"11\" rx=\"2\"/><path d=\"M8 10V7a4 4 0 0 1 8 0v3m-4 5v2\"/></svg>',plus:'<svg class=\"uiIcon icon-plus\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><path d=\"M12 5v14M5 12h14\"/></svg>',search:'<svg class=\"uiIcon icon-search\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\" focusable=\"false\"><circle cx=\"10.5\" cy=\"10.5\" r=\"6.5\"/><path d=\"m16 16 5 5\"/></svg>'};\n"
"function iconLabel(node,kind,label){node.classList.add('iconLabel');node.innerHTML=uiIcons[kind]||'';node.append(document.createTextNode(label));}\n"
"for(const [id,kind] of [['portraitLoad','image'],['portraitUpload','save'],['portraitRemove','trash'],['portraitSearch','search'],['downloadClose','remove']]){const b=el(id);if(b)iconLabel(b,kind,b.textContent)}\n"
PLAYLIST_DRAG_SCRIPT
MANAGE_NAV_SCRIPT
"let activeTab='library';let parts=[],generation=0,busy=false,mutating=false,writeEnabled=false,sdWrite=false,sdLibrary=false,listed=false,clipboard=null,tagTargets=[],tagBusy=false,tagAlbum=false;\n"
"function enc(s){return encodeURIComponent(s).replace(/[!'()*]/g,c=>'%'+c.charCodeAt(0).toString(16).toUpperCase())}\n"
"function controls(){el('libraryPlaylist').hidden=!writeEnabled&&el('nativeManage').hidden;el('playlistFileEditor').hidden=!writeEnabled;el('libraryPlaylist').disabled=mutating;el('portraitManage').hidden=!sdLibrary;el('portraitManage').disabled=mutating;for(const id of ['up','reload','lock','mkdir','upload','pick','folderPick','folderImport','zipPick','zipImport'])el(id).disabled=mutating||((['mkdir','upload','pick','folderPick','folderImport','zipPick','zipImport'].includes(id))&&!listed)||(id==='up'&&!parts.length);el('libraryOpen').disabled=mutating||!listed;el('playlistOpen').hidden=!writeEnabled;el('playlistOpen').disabled=mutating||!listed;el('trashOpen').disabled=mutating||!listed;el('transfersOpen').disabled=mutating||!listed;el('writes').hidden=!writeEnabled;el('fileWrites').hidden=!writeEnabled;el('uploadReadOnly').hidden=writeEnabled;for(const k of ['library','upload','tags','settings'])el('tab-'+k).disabled=mutating;el('sessionInfo').textContent=sdLibrary?'Writable microSD library':sdWrite?'Writable disposable SD test session':writeEnabled?'Writable RAM test session':'Read-only SD test session';el('albumEdit').disabled=mutating||!listed||!parts.length;el('paste').hidden=!clipboard;el('cancelPaste').hidden=!clipboard;el('paste').disabled=mutating||!listed;el('cancelPaste').disabled=mutating;el('clipboard').textContent=clipboard?(clipboard.op==='move'?'Move: ':'Copy: ')+(clipboard.sources.length===1?clipboard.sources[0].map(nameOf).join('/'):clipboard.sources.length+' items'):'';for(const x of files.querySelectorAll('button,select'))x.disabled=mutating||!listed;for(const x of files.querySelectorAll('a')){x.style.pointerEvents=mutating?'none':'';x.tabIndex=mutating?-1:0}pageControls();fileSelectionControls()}\n"
"let filePages=[],fileNext='';\n"
"function pageControls(){el('filePages').hidden=!filePages.length&&!fileNext;el('filePrevious').disabled=mutating||!listed||!filePages.length;el('fileNext').disabled=mutating||!listed||!fileNext}\n"
"async function folderPage(path,after='',signal){\n"
"    const r=await fetch('/api/files?path='+path.join('/')+(after?'&after='+after:''),{cache:'no-store',redirect:'error',signal});\n"
"    if(!r.ok){const e=Error(r.status===409?'Folder changed. Refresh to open the first page.':'Folder unavailable ('+r.status+')');e.status=r.status;throw e}\n"
"    const body=await r.text(),match=body.match(/(?:^|\\n)>\\t([a-f0-9.]+)\\n$/);\n"
"    return {body:match?body.slice(0,match.index+(match[0][0]==='\\n'?1:0)):body,next:match?match[1]:''};\n"
"}\n"
"function nameOf(s){try{return decodeURIComponent(s)}catch{return s}}\n"
"function reset(message){dropLibraryCache();downloadDispose(false);filePages=[];fileNext='';closeLibrary();clearPlaylistDraft();generation++;parts=[];clipboard=null;clearFileSelection();fileEntries=[];el('path').replaceChildren();listed=false;writeEnabled=false;sdWrite=false;sdLibrary=false;controls();files.replaceChildren();el('browser').hidden=true;el('login').hidden=false;code.value='';status.textContent=message;}\n"
"let fileEntries=[],fileSelecting=false,fileSelected=new Map(),fileLimited=false;\n"
"const FILE_SELECTION_MAX=64;\n"
"function fileStatus(message){el('fileStatus').textContent=message}\n"
"function clearFileSelection(){fileSelecting=false;fileSelected.clear()}\n"
"function visibleFiles(){const q=el('fileSearch').value.trim().toLocaleLowerCase();return fileEntries.filter(x=>!q||x.label.toLocaleLowerCase().includes(q))}\n"
"function fileSelectionControls(){const shown=visibleFiles(),count=fileSelected.size;\n"
" el('fileSelect').hidden=!writeEnabled;el('fileSelect').disabled=mutating||!listed;el('fileSelect').textContent=fileSelecting?'Done':'Select';el('fileSelection').hidden=!writeEnabled||!fileSelecting;\n"
" el('fileSelectedCount').textContent=count+' selected';el('fileSelectAll').textContent=shown.length&&shown.every(x=>fileSelected.has(x.encoded))?'Deselect all':'Select all shown';el('fileSelectAll').disabled=mutating||!listed||!shown.length;\n"
" for(const id of ['fileCopy','fileMove','fileDelete','fileAdd'])el(id).disabled=mutating||!listed||!count;\n"
" el('fileAdd').disabled=el('fileAdd').disabled||![...fileSelected.values()].every(x=>x.type==='F'&&/\\.(mp3|flac)$/i.test(x.label));\n"
" el('fileOptions').disabled=mutating||!listed;el('fileUpload').disabled=mutating||!listed;el('fileSearch').disabled=mutating||!listed;el('fileClipboard').hidden=!clipboard;\n"
" el('filePageLabel').textContent='Page '+(filePages.length+1);el('fileSearch').placeholder=(filePages.length||fileNext)?'Filter this page…':'Filter this folder…';for(const b of el('path').querySelectorAll('button'))b.disabled=mutating||!listed;\n"
" for(const b of files.querySelectorAll('input'))b.disabled=mutating||!listed;\n"
"}\n"
"function toggleFile(entry){if(mutating||!listed||!fileSelecting)return;if(fileSelected.has(entry.encoded))fileSelected.delete(entry.encoded);else if(fileSelected.size<FILE_SELECTION_MAX)fileSelected.set(entry.encoded,entry);renderFileList()}\n"
"function renderPath(){const path=el('path');path.replaceChildren();for(let i=0;i<=parts.length;i++){if(i){const sep=document.createElement('span');sep.textContent='›';path.append(sep)}const b=document.createElement('button');b.textContent=i?nameOf(parts[i-1]):'microSD';const dest=parts.slice(0,i);b.onclick=()=>browse(dest);if(i===parts.length)b.setAttribute('aria-current','location');path.append(b)}path.scrollLeft=path.scrollWidth}\n"
"function fileMenu(entry){if(mutating||!listed)return;const {type,label,encoded}=entry,target=[...parts,encoded],actions=[];\n"
" if(type==='D')actions.push(['Open folder',()=>browse(target)]);else actions.push(['Download',()=>openDownload(target,label)]);\n"
" if(writeEnabled){if(type==='D')actions.push(['Edit album',()=>openAlbum(target)]);else if(/\\.(mp3|flac)$/i.test(label))actions.push(['Edit song',()=>openTags([target])],['Add to playlist',()=>{addPlaylistTracks([target]);el('playlistOpen').click()}]);actions.push(['Rename',()=>entryAction('rename',target,type)],['Copy',()=>entryAction('copy',target,type)],['Move',()=>entryAction('move',target,type)],['Move to Trash',()=>entryAction('delete',target,type)])}\n"
" showActions(label,actions)\n"
"}\n"
"function renderFileList(){files.replaceChildren();const shown=visibleFiles();\n"
" for(const entry of shown){const {type,label,encoded}=entry,target=[...parts,encoded],li=document.createElement('li'),name=document.createElement(type==='D'||fileSelecting?'button':'a'),menu=document.createElement('button');\n"
" const music=/\\.(mp3|flac|wav|ogg|m4a|aac|opus|aiff|dsf)$/i.test(label),image=/\\.(jpg|jpeg|png|webp|gif)$/i.test(label),ext=label.includes('.')?label.split('.').pop().toUpperCase():'File';\n"
" const kind=type==='D'?'folder':music?'tracks':image?'image':'file';\n"
" name.className='fileName';name.innerHTML=uiIcons[kind];const group=document.createElement('span'),title=document.createElement('span'),sub=document.createElement('small');group.className='fileText';title.className='fileLabel';sub.className='fileType';title.textContent=label;sub.textContent=type==='D'?'Folder':(ext==='File'?'File':ext+' file');group.append(title,sub);name.append(group);\n"
" if(fileSelecting){const cb=document.createElement('input');cb.type='checkbox';cb.className='fileCheck';cb.checked=fileSelected.has(encoded);cb.setAttribute('aria-label','Select '+label);cb.onchange=()=>toggleFile(entry);li.dataset.selected=String(cb.checked);li.append(cb);name.onclick=()=>toggleFile(entry)}\n"
" else if(type==='D'){name.setAttribute('aria-label','Open folder '+label);name.onclick=()=>browse(target)}\n"
" else{name.href='/api/download?path='+target.join('/');name.download=label;name.setAttribute('aria-label','Download '+label);name.onclick=e=>{if(e.button!==0||e.metaKey||e.ctrlKey||e.shiftKey||e.altKey)return;e.preventDefault();openDownload(target,label)}}\n"
" menu.className='fileMenu';menu.innerHTML=uiIcons.more;menu.setAttribute('aria-label','Actions for '+label);menu.onclick=()=>fileMenu(entry);li.append(name);if(!fileSelecting)li.append(menu);files.append(li)\n"
" }\n"
" const q=el('fileSearch').value.trim();fileStatus(q?shown.length+' matching items on this page':shown.length+(shown.length===1?' item':' items')+(fileLimited?' · listing limited':'')+(!shown.length?' · folder is empty':''));\n"
" controls()\n"
"}\n"
"el('fileSelect').onclick=()=>{if(!writeEnabled||mutating||!listed)return;fileSelecting=!fileSelecting;fileSelected.clear();renderFileList()};\n"
"el('fileSelectAll').onclick=()=>{if(mutating||!listed||!fileSelecting)return;const shown=visibleFiles();if(shown.every(x=>fileSelected.has(x.encoded)))fileSelected.clear();else{fileSelected.clear();for(const x of shown.slice(0,FILE_SELECTION_MAX))fileSelected.set(x.encoded,x)}renderFileList()};\n"
"el('fileSearch').oninput=()=>{fileSelected.clear();renderFileList()};\n"
"el('fileOptions').onclick=()=>{if(mutating||!listed)return;const actions=[['Refresh folder',()=>browse(parts)]];if(writeEnabled){actions.push(['New folder',()=>el('mkdir').click()],['Upload here',()=>el('fileUpload').click()],['Trash',()=>el('trashOpen').click()],['Incomplete uploads',()=>el('transfersOpen').click()],['Playlist files',()=>el('playlistOpen').click()]);if(parts.length)actions.push(['Edit this album',()=>el('albumEdit').click()])}showActions(parts.length?nameOf(parts[parts.length-1]):'microSD',actions)};\n"
"el('fileUpload').onclick=()=>selectTab('upload');\n"
"for(const [id,kind,label] of [['up','back',''],['reload','refresh',''],['fileOptions','more',''],['mkdir','folder','New folder'],['fileUpload','upload','Upload here'],['fileCopy','copy','Copy'],['fileMove','move','Move'],['fileDelete','trash','Move to Trash'],['fileAdd','playlist','Add to playlist'],['paste','paste','Paste here']])iconLabel(el(id),kind,label);\n"
"async function browse(next,pages=[]){if(mutating)return;listed=false;fileNext='';filePages=pages;clearFileSelection();fileEntries=[];fileLimited=false;el('fileSearch').value='';controls();const g=++generation;status.textContent='Loading...';fileStatus('Loading folder…');files.replaceChildren();\n"
"try{const {body,next:cursor}=await folderPage(next,pages[pages.length-1]);if(g!==generation)return;\n"
" fileNext=cursor;parts=next;renderPath();el('uploadDest').textContent='Destination: /'+parts.map(nameOf).join('/');listed=true;\n"
" for(const line of body.split('\\n')){if(line==='!'){fileLimited=true;continue}if(!/^[DF]\\t/.test(line))continue;const encoded=line.slice(2);fileEntries.push({type:line[0],encoded,label:nameOf(encoded)})}\n"
" fileEntries.sort((a,b)=>(a.type===b.type?0:a.type==='D'?-1:1)||a.label.localeCompare(b.label,undefined,{numeric:true,sensitivity:'base'}));renderFileList();status.textContent='';\n"
"}catch(e){if(g===generation){if(e.status===401)reset('Session expired');else{fileStatus(e.message);status.textContent=e.message;controls()}}}}\n"
"async function connect(resume=false){if(busy)return;busy=true;const g=++generation;status.textContent='Connecting...';\n"
"try{const r=resume?{ok:true}:await fetch('/api/session',{method:'POST',headers:{Authorization:'Bearer '+code.value.trim().toUpperCase()},redirect:'error'});if(g!==generation)return;\n"
"if(!r.ok){status.textContent=r.status===429?'Too many attempts. Wait 30 seconds.':'Access failed ('+r.status+')';return}const cap=await fetch('/api/capabilities',{cache:'no-store',redirect:'error'});if(g!==generation)return;if(!cap.ok){reset('Cannot verify session ('+cap.status+')');return}const capability=(await cap.text()).trim();if(g!==generation)return;if(!['read-only','write-test','sd-write-test','sd-library-write'].includes(capability)){reset('Unknown server capability');return}sdLibrary=capability==='sd-library-write';sdWrite=sdLibrary||capability==='sd-write-test';writeEnabled=sdWrite||capability==='write-test';code.value='';el('login').hidden=true;el('browser').hidden=false;controls();await browse([]);if(listed&&!el('browser').hidden)selectTab('library');el('nativeManage').hidden=!(await manageInfo());el('nativeShortcut').hidden=el('nativeManage').hidden;controls()}\n"
"catch{if(g===generation)status.textContent='Connection failed'}finally{busy=false}}\n"
"el('open').onclick=()=>connect();el('nativeManage').onclick=async()=>{if(mutating||tagBusy||busy)return;if(playlistDraftDirty()&&!confirm('Open on-device playlists? Unsaved playlist file edits will be discarded.'))return;stopLibraryIO();mutating=true;el('nativeManage').disabled=true;controls();playlistDialog.close();try{await manageSwitch('native/1/1',status)}catch(err){status.textContent=err.message;mutating=false;el('nativeManage').disabled=false;controls()}};\n"
"el('up').onclick=()=>browse(parts.slice(0,-1));el('reload').onclick=()=>browse(parts);el('filePrevious').onclick=()=>browse(parts,filePages.slice(0,-1));el('fileNext').onclick=()=>browse(parts,[...filePages,fileNext]);\n"
"el('lock').onclick=async()=>{if(mutating)return;downloadTxn('readwrite',(s,done)=>{s.clear();done(true)}).catch(()=>{});reset('Locking...');const g=generation;try{const r=await fetch('/api/logout',{method:'POST',headers:{'X-Server-Preview':'1'},redirect:'error'});if(g===generation)status.textContent=r.ok?'Locked':'Lock failed; stop server'}catch{if(g===generation)status.textContent='Lock failed; stop server'}};\n"
"\n"
"function beginWrite(dirty=true){if(mutating||!writeEnabled||!listed)return false;stopLibraryIO();if(dirty){libraryDirty=true;dropLibraryCache()}mutating=true;controls();return true}\n"
"function endWrite(){mutating=false;controls()}\n"
"el('mkdir').onclick=async()=>{const name=prompt('New folder name');if(!name||!beginWrite())return;let message;\n"
"try{const r=await fetch('/api/mkdir?path='+[...parts,enc(name)].join('/'),{method:'POST',headers:{'X-Server-Preview':'1'},redirect:'error'});message=r.ok?'Folder created: '+name:'Folder failed ('+r.status+')';}\n"
"catch{message='Folder result unknown; refresh before retrying'}finally{endWrite();el('transfer').textContent=message;await browse(parts);fileStatus(message)}};\n"
"/* IMPORT_HELPERS_BEGIN */\n"
"const IMPORT_COUNT=1024,ZIP_FILE=128*1024*1024,ZIP_TOTAL=2*1024*1024*1024;\n"
"function importParts(path,dir=false){\n"
"    if(dir&&path.endsWith('/'))path=path.slice(0,-1);\n"
"    const p=path.split('/');\n"
"    if(p.length>24||p.some(x=>!x||x.startsWith('.')||/[\\x00-\\x1f\\x7f\\\\:]/.test(x)||new TextEncoder().encode(x).length>255))throw Error('Unsafe or unsupported import path: '+path);\n"
"    if(new TextEncoder().encode(p.join('/')).length>1024)throw Error('Import path too long');\n"
"    return p;\n"
"}\n"
"function importPlan(entries,destination,encode){\n"
"    if(!entries.length||entries.length>IMPORT_COUNT)throw Error('Import must contain 1–1024 entries');\n"
"    const dirs=new Map(),files=new Map(),seen=new Set();\n"
"    function addDir(p){\n"
"        const key=p.join('/');\n"
"        if(files.has(key))throw Error('File/folder collision: '+key);\n"
"        dirs.set(key,p);\n"
"    }\n"
"    for(const e of entries){\n"
"        const p=importParts(e.path,e.dir),key=p.join('/');\n"
"        if(seen.has(key))throw Error('Duplicate archive path: '+key);\n"
"        seen.add(key);\n"
"        const encoded=[...destination,...p.map(encode)];\n"
"        const prefix=destination.map(x=>decodeURIComponent(x)).join('/');\n"
"        if(encoded.join('/').length>4000||new TextEncoder().encode((prefix?prefix+'/':'')+key).length>1024)throw Error('Destination path too long');\n"
"        for(let i=1;i<p.length;i++)addDir(p.slice(0,i));\n"
"        if(e.dir)addDir(p);\n"
"        else{\n"
"            if(dirs.has(key)||!Number.isSafeInteger(e.size)||e.size<0)throw Error('Invalid file: '+key);\n"
"            files.set(key,{...e,target:encoded.join('/')});\n"
"        }\n"
"    }\n"
"    if(!files.size)throw Error('No files in import');\n"
"    if(dirs.size>IMPORT_COUNT)throw Error('Too many folders');\n"
"    return {dirs:[...dirs.values()].sort((a,b)=>a.length-b.length).map(p=>[...destination,...p.map(encode)].join('/')),files:[...files.values()]};\n"
"}\n"
"function folderEntriesForImport(files){\n"
"    return Array.from(files,f=>({path:f.webkitRelativePath||f.name,size:f.size,blob:f}));\n"
"}\n"
"function zipView(bytes){return new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength)}\n"
"function zipName(bytes){\n"
"    // Refuse legacy non-UTF8 names instead of silently corrupting a path.\n"
"    return new TextDecoder('utf-8',{fatal:true}).decode(bytes);\n"
"}\n"
"async function zipEntries(blob){\n"
"    if(blob.size<22||blob.size>ZIP_TOTAL)throw Error('ZIP size unsupported');\n"
"    const start=Math.max(0,blob.size-65557),tail=new Uint8Array(await blob.slice(start).arrayBuffer()),v=zipView(tail);\n"
"    let end=-1;\n"
"    for(let i=tail.length-22;i>=0;i--)if(v.getUint32(i,true)===0x06054b50&&i+22+v.getUint16(i+20,true)===tail.length){end=i;break}\n"
"    if(end<0)throw Error('ZIP end record missing');\n"
"    const n=v.getUint16(end+10,true),size=v.getUint32(end+12,true),offset=v.getUint32(end+16,true);\n"
"    if(v.getUint16(end+4,true)||v.getUint16(end+6,true)||v.getUint16(end+8,true)!==n||!n||n>IMPORT_COUNT||size>4*1024*1024||offset+size!==start+end)throw Error('Multi-disk, ZIP64 or oversized directory unsupported');\n"
"    const data=new Uint8Array(await blob.slice(offset,offset+size).arrayBuffer()),d=zipView(data),entries=[],ranges=[];\n"
"    let at=0,total=0;\n"
"    for(let i=0;i<n;i++){\n"
"        if(at+46>data.length||d.getUint32(at,true)!==0x02014b50)throw Error('Invalid ZIP directory');\n"
"        const flags=d.getUint16(at+8,true),method=d.getUint16(at+10,true),crc=d.getUint32(at+16,true),packed=d.getUint32(at+20,true),plain=d.getUint32(at+24,true);\n"
"        const nl=d.getUint16(at+28,true),xl=d.getUint16(at+30,true),cl=d.getUint16(at+32,true),disk=d.getUint16(at+34,true),attr=d.getUint32(at+38,true),loc=d.getUint32(at+42,true);\n"
"        if(at+46+nl+xl+cl>data.length||!nl||disk||(flags&~0x080e)||![0,8].includes(method)||plain>ZIP_FILE||packed>ZIP_FILE||loc+30>offset)throw Error('Encrypted, unsupported or oversized ZIP entry');\n"
"        const nameBytes=data.slice(at+46,at+46+nl),path=zipName(nameBytes),dir=path.endsWith('/'),kind=(attr>>>16)&0xf000;\n"
"        if(kind&&kind!==(dir?0x4000:0x8000))throw Error('Special ZIP entry refused');\n"
"        importParts(path,dir);\n"
"        if(dir&&(plain||packed)||method===0&&packed!==plain)throw Error('Invalid ZIP entry size');\n"
"        total+=plain;if(total>ZIP_TOTAL)throw Error('ZIP expands beyond 2 GiB');\n"
"        const local=new Uint8Array(await blob.slice(loc,loc+30).arrayBuffer()),lv=zipView(local);\n"
"        if(lv.getUint32(0,true)!==0x04034b50||lv.getUint16(6,true)!==flags||lv.getUint16(8,true)!==method||lv.getUint16(26,true)!==nl)throw Error('ZIP local header mismatch');\n"
"        if(!(flags&8)&&(lv.getUint32(14,true)!==crc||lv.getUint32(18,true)!==packed||lv.getUint32(22,true)!==plain))throw Error('ZIP local sizes mismatch');\n"
"        const localName=new Uint8Array(await blob.slice(loc+30,loc+30+nl).arrayBuffer());\n"
"        if(localName.length!==nl||localName.some((x,j)=>x!==nameBytes[j]))throw Error('ZIP local filename mismatch');\n"
"        const from=loc+30+nl+lv.getUint16(28,true);\n"
"        if(from+packed>offset)throw Error('ZIP entry outside data region');\n"
"        ranges.push([loc,from+packed]);entries.push({path,dir,size:plain,crc,method,packed:blob.slice(from,from+packed)});\n"
"        at+=46+nl+xl+cl;\n"
"    }\n"
"    if(at!==data.length)throw Error('Unexpected ZIP directory bytes');\n"
"    ranges.sort((a,b)=>a[0]-b[0]);for(let i=1;i<ranges.length;i++)if(ranges[i][0]<ranges[i-1][1])throw Error('Overlapping ZIP entries');\n"
"    return entries;\n"
"}\n"
"const zipCRCtable=Array.from({length:256},(_,i)=>{let c=i;for(let j=0;j<8;j++)c=c&1?0xedb88320^(c>>>1):c>>>1;return c>>>0});\n"
"function zipCRC(crc,bytes){for(const b of bytes)crc=zipCRCtable[(crc^b)&255]^(crc>>>8);return crc>>>0}\n"
"async function zipExtract(e,alive=()=>true){\n"
"    if(e.dir)throw Error('Cannot extract a directory');\n"
"    let stream=e.packed.stream();\n"
"    if(e.method===8){\n"
"        try{stream=stream.pipeThrough(new DecompressionStream('deflate-raw'))}\n"
"        catch{throw Error('This browser cannot unpack DEFLATE ZIPs; unzip in Files or use stored ZIP')}\n"
"    }\n"
"    const reader=stream.getReader(),chunks=[];let n=0,crc=0xffffffff;\n"
"    try{\n"
"        while(true){\n"
"            if(!alive())throw Error('Import cancelled');\n"
"            const {done,value}=await reader.read();if(done)break;\n"
"            n+=value.byteLength;if(n>e.size||n>ZIP_FILE)throw Error('ZIP expanded beyond declared size');\n"
"            crc=zipCRC(crc,value);chunks.push(value);\n"
"        }\n"
"        if(n!==e.size||((crc^0xffffffff)>>>0)!==e.crc)throw Error('ZIP checksum or size mismatch');\n"
"        return new Blob(chunks);\n"
"    }finally{await reader.cancel().catch(()=>{});reader.releaseLock()}\n"
"}\n"
"/* IMPORT_HELPERS_END */\n"
"\n"
"let uploadXHR=null,uploadStopped=false,wakeUpload=null;\n"
"el('uploadCancel').onclick=()=>{uploadStopped=true;if(uploadXHR)uploadXHR.abort();if(wakeUpload)wakeUpload();el('transfer').textContent='Stopping…'};\n"
"function uploadRequest(method,url,headers,blob,offset=0,total=0){return new Promise(resolve=>{\n"
"    const x=new XMLHttpRequest();uploadXHR=x;\n"
"    x.open(method,url);x.setRequestHeader('X-Server-Preview','1');x.timeout=61000;\n"
"    for(const [key,value] of Object.entries(headers))x.setRequestHeader(key,value);\n"
"    x.upload.onprogress=e=>{if(e.lengthComputable&&total)el('progress').value=100*(offset+e.loaded)/total};\n"
"    const finish=(status,detail='')=>{if(uploadXHR===x)uploadXHR=null;resolve({status,detail,etag:x.getResponseHeader('ETag'),target:x.getResponseHeader('X-Upload-Target')})};\n"
"    x.onload=()=>finish(x.status,x.responseText);x.onerror=x.ontimeout=x.onabort=()=>finish(0);\n"
"    try{x.send(blob)}catch{finish(0)}\n"
"})}\n"
"function uploadRetryable(result){return (result.status===0&&!result.detail)||[502,503,504].includes(result.status)}\n"
"async function waitForUpload(attempt){\n"
"    if(uploadStopped)return false;\n"
"    el('transfer').textContent='Transfer interrupted. Reconnecting…';\n"
"    await new Promise(resolve=>{\n"
"        const timer=setTimeout(resolve,Math.min(4000,500*2**attempt));\n"
"        wakeUpload=()=>{clearTimeout(timer);resolve()};\n"
"    });\n"
"    wakeUpload=null;return !uploadStopped;\n"
"}\n"
"async function sendFile(file,target){\n"
"    const maxChunk=4*1024*1024;\n"
"    const url='/api/upload-resume?path='+target,key='diskos-upload:'+target;\n"
"    let journal=null,id='',offset=0,retries=0;\n"
"    if(file instanceof File){try{journal=JSON.parse(localStorage.getItem(key))}catch{}}\n"
"    if(journal&&/^[a-f0-9]{32}$/.test(journal.id)){\n"
"        const same=journal.size===file.size&&journal.modified===file.lastModified;\n"
"        if(!same){\n"
"            if(!confirm('Discard the incomplete upload for '+file.name+' and start with the selected file?'))return {status:0,detail:'Previous transfer kept'};\n"
"            const old=await uploadRequest('DELETE',url,{'X-Upload-ID':journal.id,'X-Upload-Size':String(journal.size)});\n"
"            if(old.status!==204&&old.status!==404)return old;\n"
"        }else id=journal.id;\n"
"    }\n"
"    if(!id)id=Array.from(crypto.getRandomValues(new Uint8Array(16)),n=>n.toString(16).padStart(2,'0')).join('');\n"
"    const headers={'X-Upload-ID':id,'X-Upload-Size':String(file.size)};\n"
"    const completed=()=>{try{localStorage.removeItem(key)}catch{}return {status:201,detail:'Created; existing contents verified'}};\n"
"    async function recover(){\n"
"        const saved=await uploadRequest('GET',url,headers);\n"
"        if(saved.status===404)return {status:200,offset:0};\n"
"        const final=saved.status===409;\n"
"        if(!final&&saved.status!==200)return saved;\n"
"        const end=final?file.size:Number(saved.detail);\n"
"        if(!Number.isSafeInteger(end)||end<0||end>file.size||(!final&&saved.detail.trim()!==String(end)))return {status:0,detail:'Invalid saved transfer'};\n"
"        el('transfer').textContent=final?'Checking existing destination…':'Verifying saved upload contents…';\n"
"        const verification={...headers};\n"
"        for(let at=0;at<end||(final&&end===0);){\n"
"            if(uploadStopped)return {status:0,detail:'Upload checkpoint kept'};\n"
"            const next=Math.min(end,at+maxChunk);\n"
"            const checked=await uploadRequest('POST',url,{...verification,'X-Upload-Offset':String(at)},file.slice(at,next),at,file.size);\n"
"            if(checked.status!==200)return checked;\n"
"            if(!checked.etag||(verification['If-Match']&&checked.etag!==verification['If-Match'])||checked.target!==(final?'final':'partial')||checked.detail.trim()!==String(next))return {status:0,detail:'Invalid verification response'};\n"
"            verification['If-Match']=checked.etag;\n"
"            if(next===end)break;\n"
"            at=next;\n"
"        }\n"
"        return final?completed():{status:200,offset:end};\n"
"    }\n"
"    async function reconnect(saved){\n"
"        while(uploadRetryable(saved)&&retries<5){\n"
"            if(!await waitForUpload(retries++))return {status:0,detail:'Upload checkpoint kept'};\n"
"            saved=await recover();\n"
"        }\n"
"        return saved;\n"
"    }\n"
"    if(journal&&id===journal.id){\n"
"        const saved=await reconnect(await recover());if(saved.status!==200)return saved;\n"
"        offset=saved.offset;\n"
"    }\n"
"    if(file instanceof File){try{localStorage.setItem(key,JSON.stringify({id,size:file.size,modified:file.lastModified}))}catch{}}\n"
"    while(!uploadStopped){\n"
"        const next=Math.min(file.size,offset+maxChunk);\n"
"        const r=await uploadRequest('PUT',url,{...headers,'X-Upload-Offset':String(offset)},file.slice(offset,next),offset,file.size);\n"
"        if(r.status===201){try{localStorage.removeItem(key)}catch{}return r}\n"
"        if(uploadRetryable(r)&&!uploadStopped&&retries<5){\n"
"            const saved=await reconnect(r);if(saved.status!==200)return saved;\n"
"            offset=saved.offset;continue;\n"
"        }\n"
"        if(r.status!==200){if(r.status===409&&!offset&&!retries&&(!journal||id!==journal.id)){try{localStorage.removeItem(key)}catch{}}return r}\n"
"        if(Number(r.detail)!==next||next===offset)return {status:0,detail:'Invalid upload checkpoint'};\n"
"        offset=next;retries=0;el('progress').value=100*offset/file.size;\n"
"    }\n"
"    return {status:0,detail:'Upload checkpoint kept'};\n"
"}\n"
"async function runImport(source){\n"
"    if(!beginWrite())return;\n"
"    const destination=parts.slice();uploadStopped=false;let ok=0,fail=[],plan=null,created=0;\n"
"    el('uploadCancel').hidden=false;el('progress').hidden=false;el('progress').value=0;\n"
"    try{\n"
"        el('transfer').textContent='Checking import…';\n"
"        plan=importPlan(await source(),destination,enc);\n"
"        if(uploadStopped)return;\n"
"        if(!confirm('Import '+plan.files.length+' files and '+plan.dirs.length+' folders? Existing folders may be reused; existing files are never overwritten. Completed files remain if cancelled.'))return;\n"
"        for(const path of plan.dirs){\n"
"            if(uploadStopped)break;\n"
"            el('transfer').textContent='Preparing folders '+(created+1)+' / '+plan.dirs.length;\n"
"            const r=await fetch('/api/mkdir?path='+path,{method:'POST',headers:{'X-Server-Preview':'1'},redirect:'error'});\n"
"            const detail=await r.text();\n"
"            if(r.status===409){\n"
"                const check=await fetch('/api/files?path='+path,{cache:'no-store',redirect:'error'});\n"
"                if(!check.ok)throw Error('Existing path is not an accessible folder: '+path);\n"
"                await check.text();\n"
"            }else if(r.status!==201)throw Error('Cannot prepare folder ('+r.status+'): '+path);\n"
"            else if(detail.includes('not confirmed'))throw Error('Folder durability not confirmed: '+path);\n"
"            created++;\n"
"        }\n"
"        for(let i=0;i<plan.files.length&&!uploadStopped;i++){\n"
"            const entry=plan.files[i];\n"
"            el('progress').value=0;el('transfer').textContent='Preparing '+(i+1)+' / '+plan.files.length+': '+entry.path;\n"
"            const blob=entry.blob||await zipExtract(entry,()=>!uploadStopped);\n"
"            if(uploadStopped)break;\n"
"            el('transfer').textContent='Uploading '+(i+1)+' / '+plan.files.length+': '+entry.path;\n"
"            const r=await sendFile(blob,entry.target);\n"
"            if(r.status===201){ok++;if(r.detail.includes('not confirmed')){fail.push(entry.path+': durability not confirmed');break}}\n"
"            else{fail.push(entry.path+' ('+(r.detail.trim()||r.status||'result unknown')+')');if(r.status!==409)break;}\n"
"        }\n"
"    }catch(e){fail.push(String(e.message||e))}\n"
"    finally{\n"
"        el('progress').hidden=true;el('uploadCancel').hidden=true;uploadXHR=null;\n"
"        for(const id of ['pick','folderPick','zipPick'])el(id).value='';\n"
"        endWrite();\n"
"        el('transfer').textContent=(plan?ok+' / '+plan.files.length+' uploaded; '+created+' folders prepared':'No files uploaded')+(uploadStopped?' · Cancelled; verify last file':'')+(fail.length?' · '+fail.join('; '):'')+'. Refresh before retrying uncertain results.';\n"
"        await browse(destination);\n"
"    }\n"
"}\n"
"el('upload').onclick=()=>{const files=Array.from(el('pick').files);if(files.length)runImport(()=>folderEntriesForImport(files))};\n"
"el('folderImport').onclick=()=>{const files=Array.from(el('folderPick').files);if(files.length)runImport(()=>folderEntriesForImport(files))};\n"
"el('zipImport').onclick=()=>{const file=el('zipPick').files[0];if(file)runImport(()=>zipEntries(file))};\n"
"\n"
"const trashDialog=el('trashDialog');let trashEpoch=0,trashBusy=false;\n"
"const trashGuard={'X-Server-Preview':'1'};\n"
"function trashControls(){\n"
"    for(const b of trashDialog.querySelectorAll('button'))b.disabled=trashBusy;\n"
"}\n"
"trashDialog.addEventListener('cancel',e=>{if(trashBusy)e.preventDefault()});\n"
"async function trashPage(after=''){\n"
"    const r=await fetch('/api/trash'+(after?'?after='+after:''),{headers:trashGuard,cache:'no-store',redirect:'error'});\n"
"    if(r.status===409&&after)return {changed:true};\n"
"    if(!r.ok)throw Error('Trash unavailable ('+r.status+')');\n"
"    const items=[];let next='';\n"
"    for(const line of (await r.text()).split('\\n')){\n"
"        const [id,p,state]=line.split('\\t');if(!p)continue;\n"
"        if(id==='>'){next=p;continue}\n"
"        items.push({id,p,state});\n"
"    }\n"
"    return {items,next};\n"
"}\n"
"async function trashAction(action,id){\n"
"    const r=await fetch('/api/trash?'+action+'='+id,{method:'POST',headers:trashGuard,redirect:'error'});\n"
"    const detail=(await r.text()).trim();\n"
"    if(!r.ok)throw Error(detail+' ('+r.status+')');\n"
"    return detail;\n"
"}\n"
"async function trashRun(work){\n"
"    if(trashBusy||!beginWrite())return;\n"
"    trashBusy=true;trashControls();let message='';\n"
"    try{message=await work()}catch(e){message=e.message+'; refresh Trash before retrying'}\n"
"    finally{\n"
"        try{await showTrash();el('trashStatus').textContent=message}\n"
"        finally{trashBusy=false;endWrite();trashControls();await browse(parts)}\n"
"    }\n"
"}\n"
"async function showTrash(after=''){\n"
"    const epoch=++trashEpoch;\n"
"    const rows=el('trashRows'),notice=el('trashStatus'),next=el('trashNext');\n"
"    rows.replaceChildren();next.hidden=true;el('trashFirst').hidden=!after;notice.textContent='Loading…';\n"
"    try{\n"
"        const page=await trashPage(after);if(epoch!==trashEpoch)return;\n"
"        if(page.changed)return showTrash();\n"
"        if(page.next){next.hidden=false;next.onclick=()=>{if(!trashBusy)showTrash(page.next)}}\n"
"        for(const {id,p,state} of page.items){\n"
"            const row=document.createElement('li'),label=document.createElement('span'),purge=document.createElement('button');\n"
"            label.textContent='/'+nameOf(p)+(state==='purging'?' (purge interrupted)':'');\n"
"            row.append(label);\n"
"            if(state!=='purging'){\n"
"                const restore=document.createElement('button');restore.textContent='Restore';row.append(restore);\n"
"                restore.onclick=()=>trashRun(()=>trashAction('restore',id));\n"
"            }\n"
"            purge.textContent=state==='purging'?'Retry permanent deletion':'Delete permanently';row.append(purge);rows.append(row);\n"
"            purge.onclick=()=>{if(!trashBusy&&confirm('Permanently delete /'+nameOf(p)+'? This cannot be undone.'))trashRun(()=>trashAction('purge',id))};\n"
"        }\n"
"        notice.textContent=rows.children.length?'':next.hidden?'Trash page is empty':'No items on this page';\n"
"    }catch(e){if(epoch===trashEpoch)notice.textContent=e.message}\n"
"    finally{if(epoch===trashEpoch)trashControls()}\n"
"}\n"
"el('trashEmpty').onclick=()=>{\n"
"    if(trashBusy||!confirm('Permanently delete all Trash items, including interrupted purges? This cannot be undone.'))return;\n"
"    trashRun(async()=>{\n"
"        let count=0,after='';\n"
"        try{\n"
"            for(;;){\n"
"                const page=await trashPage(after);\n"
"                if(page.changed)throw Error('Trash changed during scan');\n"
"                if(page.items.length){\n"
"                    for(const {id} of page.items){\n"
"                        el('trashStatus').textContent='Permanently deleted '+count+' item(s)…';\n"
"                        await trashAction('purge',id);count++;\n"
"                    }\n"
"                    after=''; // Deleting invalidates directory cursors.\n"
"                }else if(page.next){after=page.next}\n"
"                else return 'Permanently deleted '+count+' item(s)';\n"
"            }\n"
"        }catch(e){throw Error('Deleted '+count+' item(s); '+e.message)}\n"
"    });\n"
"};\n"
"el('trashOpen').onclick=()=>{if(writeEnabled&&!mutating&&listed){trashDialog.showModal();showTrash()}};\n"
"el('trashFirst').onclick=()=>{if(!trashBusy)showTrash()};el('trashClose').onclick=()=>{if(!trashBusy)trashDialog.close()};\n"
"const transfersDialog=el('transfersDialog');let transfersBusy=false,transfersEpoch=0,transfersPath=[];\n"
"function transfersControls(){for(const b of transfersDialog.querySelectorAll('button'))b.disabled=transfersBusy}\n"
"transfersDialog.addEventListener('cancel',e=>{if(transfersBusy)e.preventDefault()});\n"
"async function showTransfers(after=''){\n"
"    const epoch=++transfersEpoch,rows=el('transferRows'),notice=el('transfersStatus'),next=el('transfersNext');\n"
"    const target=transfersPath.join('/');\n"
"    rows.replaceChildren();next.hidden=true;el('transfersFirst').hidden=!after;notice.textContent='Loading…';\n"
"    try{\n"
"        const r=await fetch('/api/transfers?path='+target+(after?'&after='+after:''),{headers:trashGuard,cache:'no-store',redirect:'error'});\n"
"        if(epoch!==transfersEpoch)return;\n"
"        if(r.status===409&&after)return showTransfers();\n"
"        if(!r.ok)throw Error('Transfers unavailable ('+r.status+')');\n"
"        const body=await r.text();if(epoch!==transfersEpoch)return;\n"
"        for(const line of body.split('\\n')){\n"
"            const [id,name,offset,total,state]=line.split('\\t');if(!name)continue;\n"
"            if(id==='>'){next.hidden=false;next.onclick=()=>{if(!transfersBusy)showTransfers(name)};continue}\n"
"            const row=document.createElement('li'),label=document.createElement('span');\n"
"            const title=name==='-'&&total==='0'?'Unidentified transfer':nameOf(name);\n"
"            const description=state==='partial'?offset+' / '+total+' bytes':state==='record-only'?'Recovery record only':state==='blocked'?'Unsafe record · discard blocked':'Incomplete recovery record';\n"
"            label.textContent=title+' · '+description+' · '+id.slice(0,8);row.append(label);\n"
"            if(state!=='blocked'){\n"
"                const discard=document.createElement('button');discard.textContent='Discard transfer';row.append(discard);\n"
"                discard.onclick=async()=>{\n"
"                    if(transfersBusy||!confirm('Discard saved upload data for '+title+'? The final file, if present, is not deleted.')||!beginWrite())return;\n"
"                    transfersBusy=true;transfersControls();let message='';\n"
"                    try{\n"
"                        const res=await fetch('/api/transfers?path='+target+'&discard='+id,{method:'POST',headers:trashGuard,redirect:'error'});\n"
"                        if(res.status!==204)throw Error('Cannot discard ('+res.status+'): '+(await res.text()).trim());\n"
"                        if(name!=='-'||total!=='0'){\n"
"                            const key='diskos-upload:'+[...transfersPath,name].join('/');\n"
"                            try{if(JSON.parse(localStorage.getItem(key))?.id===id)localStorage.removeItem(key)}catch{}\n"
"                        }\n"
"                        message='Transfer discarded';\n"
"                    }catch(e){message=e.message+'; refresh before retrying'}\n"
"                    finally{\n"
"                        try{await showTransfers();notice.textContent=message}\n"
"                        finally{transfersBusy=false;endWrite();transfersControls();await browse(parts)}\n"
"                    }\n"
"                };\n"
"            }\n"
"            rows.append(row);\n"
"        }\n"
"        notice.textContent=rows.children.length?'':next.hidden?'No incomplete uploads in this folder':'No records on this page';\n"
"    }catch(e){if(epoch===transfersEpoch)notice.textContent=e.message}\n"
"    finally{if(epoch===transfersEpoch)transfersControls()}\n"
"}\n"
"el('transfersOpen').onclick=()=>{if(writeEnabled&&listed&&!mutating){transfersPath=parts.slice();el('transfersFolder').textContent='/'+parts.map(nameOf).join('/');transfersDialog.showModal();showTransfers()}};\n"
"el('transfersFirst').onclick=()=>{if(!transfersBusy)showTransfers()};\n"
"el('transfersClose').onclick=()=>{if(!transfersBusy){transfersEpoch++;transfersDialog.close()}};\n"
"function setFileClipboard(op,sources){if(!writeEnabled||mutating||!listed||!sources.length)return;clipboard={op,sources:sources.map(p=>p.slice())};clearFileSelection();renderFileList();fileStatus((op==='move'?'Move':'Copy')+' '+sources.length+' item(s): choose a destination folder')}\n"
"async function entryAction(action,source,type){\n"
" if(mutating||!listed||!writeEnabled)return;const label=nameOf(source[source.length-1]);\n"
" if(action==='rename'){const name=prompt('Rename '+label,label);if(!name||name===label)return;await fileBatch('move',[{source,dest:[...source.slice(0,-1),enc(name)]}])}\n"
" else if(action==='move'||action==='copy')setFileClipboard(action,[source]);\n"
" else if(action==='delete'){if(!confirm('Move '+label+(type==='D'?' and its contents':'')+' to Trash?'))return;await fileBatch('trash',[{source}])}\n"
"}\n"
"async function fileBatch(op,items){\n"
" if(!items.length||items.length>FILE_SELECTION_MAX||!beginWrite())return {done:0,unknown:false};\n"
" const at=parts.slice();let done=0,error='',unknown=false;\n"
" try{for(const {source,dest} of items){fileStatus('Processing '+(done+1)+' of '+items.length+'…');\n"
"   const r=await fetch('/api/'+op+'?path='+source.join('/')+(dest?'&to='+dest.join('/'):''),{method:'POST',headers:{'X-Server-Preview':'1'},redirect:'error'});\n"
"   const detail=await r.text();if(!r.ok){error='Operation failed ('+r.status+'): '+detail.trim();break}done++;\n"
" }}catch{unknown=true;error='Result unknown. Refresh and check files before retrying.'}\n"
" finally{endWrite();await browse(at);const message=done+' of '+items.length+' completed'+(error?' · '+error:'');fileStatus(message);el('transfer').textContent=message}\n"
" return {done,unknown};\n"
"}\n"
"function selectedFilePaths(){return [...fileSelected.keys()].map(encoded=>[...parts,encoded])}\n"
"el('fileCopy').onclick=()=>setFileClipboard('copy',selectedFilePaths());\n"
"el('fileMove').onclick=()=>setFileClipboard('move',selectedFilePaths());\n"
"el('fileDelete').onclick=async()=>{const sources=selectedFilePaths();if(!sources.length||mutating||!listed||!writeEnabled)return;if(!confirm('Move '+sources.length+' selected item(s), including folder contents, to Trash?'))return;await fileBatch('trash',sources.map(source=>({source})))};\n"
"el('fileAdd').onclick=()=>{if(mutating||!listed||!writeEnabled||el('fileAdd').disabled)return;addPlaylistTracks(selectedFilePaths());clearFileSelection();renderFileList();el('playlistOpen').click()};\n"
"el('paste').onclick=async()=>{if(!clipboard||mutating||!listed||!writeEnabled)return;const clip=clipboard;\n"
" const items=clip.sources.map(source=>({source,dest:[...parts,source[source.length-1]]}));\n"
" if(items.some(({source,dest})=>source.every((p,i)=>dest[i]===p))){fileStatus('Choose a different destination (not the source or its subfolder).');return}\n"
" if(new Set(items.map(x=>x.dest.join('/'))).size!==items.length){fileStatus('Duplicate destination names. Copy or move separately.');return}\n"
" const result=await fileBatch(clip.op,items);if(clipboard!==clip)return;\n"
" if(result.unknown||result.done===items.length)clipboard=null;else clipboard={op:clip.op,sources:clip.sources.slice(result.done)};controls();\n"
"};\n"
"el('cancelPaste').onclick=()=>{if(!mutating){clipboard=null;controls();fileStatus('Clipboard cleared')}};\n"
"/* ALBUM_HELPERS_BEGIN */\n"
"const albumKeys=new Set(['ARTIST','ALBUMARTIST','ALBUM','DATE','GENRE','RELEASETYPE']);\n"
"function folderEntries(body){\n"
"    const result=[];\n"
"    for(const line of body.split('\\n')){\n"
"        if(!line)continue;\n"
"        if(line==='!')throw Error('Folder listing is incomplete; album editing refused');\n"
"        if(!/^[DF]\\t/.test(line))throw Error('Invalid folder response');\n"
"        const encoded=line.slice(2);\n"
"        let label;\n"
"        try{label=decodeURIComponent(encoded)}catch{throw Error('Invalid filename encoding in album')}\n"
"        if(!encoded||!label||label[0]==='.'||/[\\/\\\\\\u0000-\\u001f\\u007f]/.test(label))throw Error('Invalid album entry');\n"
"        result.push({type:line[0],encoded,label});\n"
"    }\n"
"    return result;\n"
"}\n"
"async function collectAlbum(folder,includeNested,list,first){\n"
"    if(!folder.length)throw Error('Choose a specific album folder');\n"
"    const targets=[],seen=new Set(),pending=[{path:folder,depth:0,entries:first}];\n"
"    let folders=0,skipped=0,subfolders=0;\n"
"    while(pending.length){\n"
"        const item=pending.pop();\n"
"        if(++folders>64||item.depth>8)throw Error('Album folder scope is too large');\n"
"        const entries=item.entries||await list(item.path);\n"
"        for(const e of entries){\n"
"            const path=[...item.path,e.encoded];\n"
"            if(path.join('/').length>4000)throw Error('Album path is too long');\n"
"            if(e.type==='D'){\n"
"                subfolders++;\n"
"                if(includeNested)pending.push({path,depth:item.depth+1});\n"
"                continue;\n"
"            }\n"
"            if(!/\\.(flac|mp3)$/i.test(e.label)){if(/\\.(m4a|aac|wav|ogg|opus|ape|wma|aiff|aif|dsf|dff|alac|mp4|mka|wv)$/i.test(e.label))skipped++;continue}\n"
"            const key=path.join('/');\n"
"            if(seen.has(key))throw Error('Duplicate album entry');\n"
"            seen.add(key);targets.push(path);\n"
"            if(targets.length>256)throw Error('Album exceeds 256 music files');\n"
"        }\n"
"    }\n"
"    targets.sort((a,b)=>a.join('/').localeCompare(b.join('/'),undefined,{numeric:true}));\n"
"    return {targets,folders,skipped,subfolders};\n"
"}\n"
"function parseTagValues(body){\n"
"    const values=new Map();\n"
"    for(const line of body.split('\\n')){\n"
"        if(!line)continue;\n"
"        const at=line.indexOf('\\t');if(at<1)throw Error('Invalid tag response');\n"
"        const key=line.slice(0,at),value=decodeURIComponent(line.slice(at+1));\n"
"        if(!values.has(key))values.set(key,[]);\n"
"        values.get(key).push(value);\n"
"    }\n"
"    return values;\n"
"}\n"
"function mergeAlbumValues(common,mixed,values){\n"
"    if(common===null)return new Map(Array.from(albumKeys,k=>[k,values.get(k)||[]]));\n"
"    for(const k of albumKeys){\n"
"        if(!mixed.has(k)&&JSON.stringify(common.get(k)||[])!==JSON.stringify(values.get(k)||[])){\n"
"            mixed.add(k);common.delete(k);\n"
"        }\n"
"    }\n"
"    return common;\n"
"}\n"
"function tagValidation(fields,album,hasMp3){\n"
"    const active=fields.filter(f=>f.cb.checked&&!f.cb.disabled&&(!album||albumKeys.has(f.key)));\n"
"    if(hasMp3&&active.some(f=>!f.key.endsWith('LYRICS')&&/[\\r\\n]/.test(f.field.value)))return 'MP3 text fields accept one value';\n"
"    if(hasMp3&&album&&active.some(f=>f.key==='DATE'&&f.field.value&&!/^\\d{4}$/.test(f.field.value)))return 'Albums containing MP3 require a four-digit year';\n"
"    if(active.some(f=>{try{encodeURIComponent(f.field.value);return false}catch{return true}}))return 'Invalid Unicode text';\n"
"    return '';\n"
"}\n"
"function tagPatch(fields,album,encode){\n"
"    const lines=[];\n"
"    for(const {key,cb,field} of fields){\n"
"        if(!cb.checked||cb.disabled||(album&&!albumKeys.has(key)))continue;\n"
"        const vals=(key.endsWith('LYRICS')?[field.value]:field.value.split('\\n')).filter(v=>v.length);\n"
"        if(!vals.length)lines.push(key);else for(const v of vals)lines.push(key+'\\t'+encode(v));\n"
"    }\n"
"    return lines.join('\\n');\n"
"}\n"
"/* ALBUM_HELPERS_END */\n"
"const tagKeys=[['TITLE','Title'],['ARTIST','Artist'],['ALBUMARTIST','Album artist'],['ALBUM','Album'],['DATE','Date / year'],['GENRE','Genre'],['TRACKNUMBER','Track number'],['TRACKTOTAL','Track total'],['TOTALTRACKS','Total tracks (alternate)'],['DISCNUMBER','Disc number'],['DISCTOTAL','Disc total'],['TOTALDISCS','Total discs (alternate)'],['RELEASETYPE','Release type'],['COMMENT','Comment'],['COMPOSER','Composer'],['LYRICS','Lyrics'],['UNSYNCEDLYRICS','Unsynced lyrics'],['SYNCEDLYRICS','Synced lyrics (LRC text)']];\n"
"const mp3Keys=new Set(['TITLE','ARTIST','ALBUMARTIST','ALBUM','DATE','GENRE','TRACKNUMBER','DISCNUMBER','COMPOSER','RELEASETYPE','LYRICS','SYNCEDLYRICS']);\n"
"const dialog=el('tagDialog');let tagFields=[],tagMp3=false;\n"
"let artUrl=null;\n"
"function clearArt(){if(artUrl)URL.revokeObjectURL(artUrl);artUrl=null;el('coverImage').removeAttribute('src');el('coverImage').hidden=true;el('artHint').textContent='';}\n"
"function closeTags(){if(tagBusy)return;clearArt();dialog.close();tagTargets=[];tagAlbum=false;endWrite();if(activeTab==='library'){if(libraryDirty)startLibrary();else renderLibrary()}}\n"
"dialog.addEventListener('cancel',e=>{e.preventDefault();closeTags()});el('tagClose').onclick=closeTags;\n"
"el('albumEdit').onclick=()=>openAlbum(parts.slice());\n"
"async function fetchTags(target,summary=false,signal){\n"
"    const r=await fetch((summary?'/api/summary?path=':'/api/tags?path=')+target.join('/'),{cache:'no-store',redirect:'error',signal});\n"
"    if(!r.ok)throw Error('Cannot read '+nameOf(target[target.length-1])+' ('+r.status+')');\n"
"    return parseTagValues(await r.text());\n"
"}\n"
"async function fetchSummaries(paths,signal){\n"
"    try{\n"
"        const r=await fetch('/api/summaries?path='+paths.map(p=>p.join('/')).join('&path='),{cache:'no-store',redirect:'error',signal});\n"
"        if(!r.ok)throw Error('Summary batch unavailable');\n"
"        const body=await r.text(),parts=body.split(/^@(\\d{3})\\n/gm);\n"
"        if(parts[0]!==''||parts.length!==paths.length*2+1)throw Error('Invalid summary batch');\n"
"        return paths.map((_,i)=>parts[1+i*2]==='200'?parseTagValues(parts[2+i*2]):null);\n"
"    }catch(e){\n"
"        if(signal?.aborted)throw e;\n"
"        const out=[];for(const path of paths){if(signal?.aborted)throw e;try{out.push(await fetchTags(path,true,signal))}catch{out.push(null)}}return out;\n"
"    }\n"
"}\n"
"async function listAlbum(path,signal){\n"
"    const entries=[];\n"
"    let after='';\n"
"    do{const page=await folderPage(path,after,signal);for(const entry of folderEntries(page.body))entries.push(entry);after=page.next}while(after);\n"
"    return entries;\n"
"}\n"
"async function openAlbum(folder){\n"
"    if(!folder.length||!beginWrite(false))return;\n"
"    try{\n"
"        status.textContent='Reading album folder...';\n"
"        const first=await listAlbum(folder);\n"
"        const includeNested=first.some(e=>e.type==='D')&&confirm('Include subfolders (for example Disc 1 / Disc 2)? OK includes all nested folders. Cancel edits direct tracks only.');\n"
"        const scope=await collectAlbum(folder,includeNested,listAlbum,first);\n"
"        if(!scope.targets.length){status.textContent='No FLAC or MP3 tracks in selected scope';endWrite();return}\n"
"        const desc=scope.targets.length+' music tracks in '+scope.folders+' folder(s)'+(scope.skipped?'; '+scope.skipped+' unsupported audio file(s) skipped':'')+(!includeNested&&scope.subfolders?'; subfolders excluded':'');\n"
"        if(!confirm('Edit album '+nameOf(folder[folder.length-1])+'?\\n'+desc+'\\nOnly shared fields and front covers are editable.')){status.textContent='Album edit cancelled';endWrite();return}\n"
"        status.textContent='Album scope ready';\n"
"        await openTags(scope.targets,{folder,desc},true);\n"
"    }catch(e){status.textContent=String(e.message||e);endWrite()}\n"
"}\n"
"async function openTags(targets,album=null,alreadyLocked=false){\n"
"    if(!targets.length||(!alreadyLocked&&!beginWrite(false)))return;\n"
"    tagAlbum=!!album;tagMp3=targets.some(t=>/\\.mp3$/i.test(nameOf(t[t.length-1])));tagTargets=targets.map(t=>t.slice());tagFields=[];\n"
"    el('tagFields').replaceChildren();el('tagStatus').textContent='Loading...';el('tagSave').disabled=true;el('tagClose').disabled=true;\n"
"    clearArt();el('lrcSection').hidden=true;el('lrcText').value='';el('coverPick').value='';el('coverSection').hidden=true;el('coverInfo').textContent='';\n"
"    el('albumScope').hidden=!album;el('albumScope').open=false;el('albumTracks').replaceChildren();\n"
"    el('tagHint').textContent=album?'Only shared album fields are editable. Different values are marked Mixed. Unchecked fields stay unchanged on every track. If MP3 is present, use one value per field and a four-digit year.':tagMp3?'MP3: one value per text field. Lyrics may have multiple lines; synced lyrics use [mm:ss.xxx]text, one timestamp per line. Track/disc can include totals. ID3v2.3 dates use four-digit years.':'One value per line except lyrics (full text). Checked empty fields are cleared.';\n"
"    if(album){el('albumCount').textContent=album.desc;for(const target of targets){const li=document.createElement('li');li.textContent=target.slice(album.folder.length).map(nameOf).join('/');el('albumTracks').append(li)}}\n"
"    el('tagTitle').textContent=album?'Album: '+(album.label||nameOf(album.folder[album.folder.length-1]||'')):nameOf(targets[0][targets[0].length-1]);\n"
"    tagBusy=true;dialog.showModal();\n"
"    try{\n"
"        let values=null;const mixed=new Set();\n"
"        for(let i=0;i<targets.length;i++){\n"
"            el('tagStatus').textContent='Reading '+(i+1)+' / '+targets.length;\n"
"            const v=await fetchTags(targets[i]);\n"
"            values=album?mergeAlbumValues(values,mixed,v):v;\n"
"        }\n"
"        for(const [key,label] of tagKeys){\n"
"            if(album&&!albumKeys.has(key))continue;\n"
"            if(tagMp3&&!mp3Keys.has(key))continue;\n"
"            const row=document.createElement('label'),cb=document.createElement('input'),field=document.createElement('textarea');\n"
"            cb.type='checkbox';row.append(cb,document.createTextNode(' '+label));\n"
"            const list=values.get(key)||[],lyrics=key.endsWith('LYRICS');field.value=list.join('\\n');if(lyrics)field.rows=6;field.setAttribute('aria-label',label);\n"
"            if(mixed.has(key)){field.placeholder='Mixed values — unchanged unless selected';row.append(document.createTextNode(' (Mixed)'))}\n"
"            if((lyrics&&list.length>1)||(!lyrics&&list.some(v=>/[\\r\\n]/.test(v)))){cb.disabled=true;field.disabled=true;row.append(document.createTextNode(' (multiline value preserved)'));}\n"
"            else field.oninput=()=>{cb.checked=true};\n"
"            row.append(field);el('tagFields').append(row);tagFields.push({key,cb,field,mixed:mixed.has(key)});\n"
"        }\n"
"        el('tagStatus').textContent=album?'Album scope verified. Song titles, track/disc numbers and lyrics are protected.':'Only checked fields are changed.';\n"
"        el('tagSave').disabled=false;\n"
"        if(!album){try{const r=await fetch('/api/cover?path='+targets[0].join('/'),{cache:'no-store',redirect:'error'});el('coverInfo').textContent=r.ok?(await r.text()).trim()+' embedded front cover(s)':'Cover unavailable';el('coverSection').hidden=!r.ok}catch{el('coverSection').hidden=true}}\n"
"        else if(album){el('coverInfo').textContent='Replace or remove front covers on all '+targets.length+' music tracks.';el('coverSection').hidden=false}\n"
"        if(!el('coverSection').hidden)await showArt(targets[0],!!album);\n"
"        if(!album)await loadLrc(targets[0]);\n"
"    }catch(e){el('tagStatus').textContent=String(e.message||e)+' — no changes made.'}\n"
"    finally{tagBusy=false;el('tagClose').disabled=false}\n"
"}\n"
"async function saveAlbum(endpoint,payload){\n"
"    const manifest=tagTargets.map(target=>target.join('/')).join('\\n')+'\\n\\n';\n"
"    el('tagStatus').textContent='Saving '+tagTargets.length+' tracks…';\n"
"    const r=await fetch('/api/album-'+endpoint,{method:'PUT',headers:{'X-Server-Preview':'1'},body:new Blob([manifest,payload]),redirect:'error'});\n"
"    const detail=(await r.text()).trim();if(!r.ok)throw Error(detail||('Album save failed: '+r.status));\n"
"    return detail;\n"
"}\n"
"el('tagSave').onclick=async()=>{\n"
"    if(tagBusy)return;\n"
"    const validation=tagValidation(tagFields,tagAlbum,tagMp3);if(validation){el('tagStatus').textContent=validation;return;}\n"
"    const clearing=tagFields.filter(f=>f.cb.checked&&!f.cb.disabled&&!f.field.value&&f.mixed);\n"
"    if(clearing.length&&!confirm('Clear these mixed fields on every track: '+clearing.map(f=>f.key).join(', ')+'?'))return;\n"
"    const body=tagPatch(tagFields,tagAlbum,enc);\n"
"    if(!body){el('tagStatus').textContent='Select at least one field';return}\n"
"    if(tagAlbum&&!confirm('Apply checked shared fields to '+tagTargets.length+' music files in one transaction?'))return;\n"
"    if(body.length>65536){el('tagStatus').textContent='Tag patch too large';return}\n"
"    libraryDirty=true;tagBusy=true;el('tagSave').disabled=true;el('tagClose').disabled=true;for(const f of tagFields){f.field.readOnly=true;f.cb.disabled=true}\n"
"    el('coverSection').hidden=true;el('lrcSection').hidden=true;let ok=0,failed=[],attempt=0;const total=tagTargets.length;\n"
"    if(tagAlbum){\n"
"        try{el('tagStatus').textContent=await saveAlbum('tags',body)}\n"
"        catch(e){el('tagStatus').textContent=e instanceof TypeError?'Connection lost. Reopen the album to verify the result.':e.message}\n"
"        finally{tagBusy=false;el('tagClose').disabled=false}\n"
"        return;\n"
"    }\n"
"    for(const target of tagTargets){attempt++;el('tagStatus').textContent='Saving '+attempt+' / '+total;\n"
"        try{const r=await fetch('/api/tags?path='+target.join('/'),{method:'PUT',headers:{'X-Server-Preview':'1'},body,redirect:'error'});const detail=(await r.text()).trim();if(r.ok){ok++;if(detail.includes('not confirmed'))failed.push(nameOf(target[target.length-1])+': durability warning')}else{failed.push(nameOf(target[target.length-1])+': '+r.status+' '+detail);if(r.status===401||r.status===503)break}}\n"
"        catch{failed.push(nameOf(target[target.length-1])+': result unknown');break}\n"
"    }\n"
"    el('tagStatus').textContent=ok+' / '+total+' saved'+(failed.length?' — '+failed.join('; '):'')+'. Close and reopen to verify.';tagBusy=false;el('tagClose').disabled=false;\n"
"};\n"
"\n"
"async function coverBlob(file){\n"
"    if(!file||!['image/jpeg','image/png'].includes(file.type)||file.size>20*1024*1024)throw Error('Choose a JPEG/PNG up to 20 MiB');\n"
"    const url=URL.createObjectURL(file);\n"
"    try{\n"
"        const im=new Image();im.src=url;await im.decode();\n"
"        if(!im.naturalWidth||!im.naturalHeight)throw Error('Invalid image');\n"
"        for(const side of [1000,800,600]){\n"
"            const scale=Math.min(1,side/Math.max(im.naturalWidth,im.naturalHeight));\n"
"            const canvas=document.createElement('canvas');canvas.width=Math.max(1,Math.round(im.naturalWidth*scale));canvas.height=Math.max(1,Math.round(im.naturalHeight*scale));\n"
"            const ctx=canvas.getContext('2d',{alpha:false});if(!ctx)throw Error('Canvas unavailable');ctx.fillStyle='white';ctx.fillRect(0,0,canvas.width,canvas.height);ctx.drawImage(im,0,0,canvas.width,canvas.height);\n"
"            const blob=await new Promise(resolve=>canvas.toBlob(resolve,'image/png'));\n"
"            if(blob&&blob.size<=2*1024*1024)return blob;\n"
"        }\n"
"        throw Error('Cannot fit cover in 2 MiB');\n"
"    }finally{URL.revokeObjectURL(url)}\n"
"}\n"
"async function applyCover(remove){\n"
"    if(tagBusy||!tagTargets.length)return;\n"
"    const file=el('coverPick').files[0];if(!remove&&!file){el('tagStatus').textContent='Select a cover first';return}\n"
"    if(!confirm((remove?'Remove':'Replace')+' embedded front cover(s) in '+tagTargets.length+' file(s)? Other picture types are preserved. Save text tags separately.'))return;\n"
"    tagBusy=true;el('tagSave').disabled=true;el('tagClose').disabled=true;el('coverSave').disabled=true;el('coverRemove').disabled=true;el('coverPick').disabled=true;\n"
"    let ok=0,issues=[],attempt=0;\n"
"    try{\n"
"        const body=remove?new Blob([]):await coverBlob(file);libraryDirty=true;for(const t of tagTargets)artForget('/api/art?path='+t.join('/'));\n"
"        if(tagAlbum){el('tagStatus').textContent=await saveAlbum('cover',body);ok=tagTargets.length;return}\n"
"        for(const target of tagTargets){attempt++;el('tagStatus').textContent='Saving cover '+attempt+' / '+tagTargets.length;\n"
"            try{const r=await fetch('/api/cover?path='+target.join('/'),{method:'PUT',headers:{'X-Server-Preview':'1'},body,redirect:'error'});const detail=(await r.text()).trim();\n"
"                if(r.ok){ok++;if(detail.includes('not confirmed'))issues.push('Durability warning: '+nameOf(target[target.length-1]))}\n"
"                else{issues.push(nameOf(target[target.length-1])+': '+r.status+' '+detail);if(r.status===401||r.status===503)break}}\n"
"            catch{issues.push(nameOf(target[target.length-1])+': result unknown');break}\n"
"        }\n"
"        el('tagStatus').textContent=ok+' / '+tagTargets.length+' covers saved'+(issues.length?' — '+issues.join('; '):'')+'. Reopen to verify.';\n"
"    }catch(e){el('tagStatus').textContent=e instanceof TypeError?'Connection lost. Reopen the album to verify the result.':String(e.message||e)}\n"
"    finally{if(ok)await showArt(tagTargets[0],tagAlbum);tagBusy=false;el('tagSave').disabled=false;el('tagClose').disabled=false;el('coverSave').disabled=false;el('coverRemove').disabled=false;el('coverPick').disabled=false;el('coverPick').value=''}\n"
"}\n"
"el('coverSave').onclick=()=>applyCover(false);el('coverRemove').onclick=()=>applyCover(true);\n"
"async function showArt(target,album){\n"
"    clearArt();\n"
"    try{\n"
"        const r=await fetch('/api/art?path='+target.join('/'),{cache:'no-store',redirect:'error'});\n"
"        if(!r.ok){el('artHint').textContent=r.status===404?'No front cover':'Preview unavailable';return}\n"
"        const blob=await r.blob();if(!['image/png','image/jpeg'].includes(blob.type)||blob.size>2097152)throw Error('Unsupported cover');\n"
"        artUrl=URL.createObjectURL(blob);const im=el('coverImage');im.src=artUrl;\n"
"        await im.decode();im.hidden=false;el('artHint').textContent=album?'First track cover (other tracks may differ)':'Current embedded cover';\n"
"    }catch{clearArt();el('artHint').textContent='Preview unavailable'}\n"
"}\n"
"async function loadLrc(target){\n"
"    const section=el('lrcSection');section.hidden=true;el('lrcText').value='';\n"
"    try{\n"
"        const r=await fetch('/api/lrc?path='+target.join('/'),{cache:'no-store',redirect:'error'});\n"
"        if(r.ok){el('lrcText').value=await r.text();el('lrcInfo').textContent='Existing UTF-8 LRC';}\n"
"        else if(r.status===404)el('lrcInfo').textContent='No sibling .lrc; saving creates one.';\n"
"        else return;\n"
"        section.hidden=false;\n"
"    }catch{}\n"
"}\n"
"el('lrcSave').onclick=async()=>{\n"
"    if(tagBusy||tagAlbum||tagTargets.length!==1)return;\n"
"    if(!confirm('Save the external .lrc for this song? Embedded lyrics will not change.'))return;\n"
"    const text=el('lrcText').value;if(new TextEncoder().encode(text).length>131072){el('lrcInfo').textContent='LRC too large';return}\n"
"    tagBusy=true;el('tagClose').disabled=true;el('lrcSave').disabled=true;\n"
"    try{\n"
"        const r=await fetch('/api/lrc?path='+tagTargets[0].join('/'),{method:'PUT',headers:{'X-Server-Preview':'1'},body:text,redirect:'error'});\n"
"        el('lrcInfo').textContent=r.ok?'Saved: '+(await r.text()).trim():'Save failed ('+r.status+')';\n"
"    }catch{el('lrcInfo').textContent='Result unknown; reopen to verify'}\n"
"    finally{tagBusy=false;el('tagClose').disabled=false;el('lrcSave').disabled=false}\n"
"};\n"
"/* LIBRARY_HELPERS_BEGIN */\n"
"const LIB_DEPTH_MAX=24;\n"
"/* DFS keeps only one directory listing per depth; no global pending queue.\n"
" * One request at a time, yielding a bounded batch to the phone. */\n"
"async function* scanMusic(root,list,read,alive,limits={}){\n"
"    const maxTracks=limits.tracks??Infinity,maxFolders=limits.folders??Infinity;\n"
"    const stack=[{path:root,depth:0,entries:null,at:0,cursor:'',summaries:new Map()}];\n"
"    let folders=0,total=0,unreadable=0,partial=false,batch=[];\n"
"    const result=done=>({tracks:batch,total,folders,unreadable,partial,done});\n"
"    while(stack.length&&alive()){\n"
"        const item=stack[stack.length-1];\n"
"        if(item.entries===null){\n"
"            if(!item.cursor&&++folders>maxFolders){partial=true;break}\n"
"            if(item.depth>LIB_DEPTH_MAX){partial=true;stack.pop();continue}\n"
"            try{const page=await list(item.path,item.cursor);item.entries=Array.isArray(page)?page:page.entries;item.cursor=Array.isArray(page)?'':page.next;item.at=0;item.summaries.clear()}\n"
"            catch{if(!alive())return;partial=true;stack.pop();continue}\n"
"            if(!alive())return;\n"
"        }\n"
"        if(item.at>=item.entries.length){if(item.cursor)item.entries=null;else stack.pop();continue}\n"
"        const e=item.entries[item.at++],path=[...item.path,e.encoded];\n"
"        if(path.join('/').length>4000){partial=true;continue}\n"
"        if(e.type==='D'){stack.push({path,depth:item.depth+1,entries:null,at:0,cursor:'',summaries:new Map()});continue}\n"
"        if(!/\\.(flac|mp3)$/i.test(e.label))continue;\n"
"        if(total>=maxTracks){partial=true;break}\n"
"        let tags,tagReadable=true;\n"
"        try{\n"
"            const key=path.join('/');\n"
"            if(limits.readBatch&&!item.summaries.has(key)){\n"
"                const paths=[path];let chars=key.length+20;\n"
"                for(let i=item.at;i<item.entries.length&&paths.length<8&&total+paths.length<maxTracks;i++){\n"
"                    const next=item.entries[i];if(next.type==='D')break;\n"
"                    if(!/\\.(flac|mp3)$/i.test(next.label))continue;\n"
"                    const p=[...item.path,next.encoded],k=p.join('/');\n"
"                    if(chars+k.length+6>3900)break;\n"
"                    chars+=k.length+6;paths.push(p);\n"
"                }\n"
"                if(paths.length>1){\n"
"                    const values=await limits.readBatch(paths);\n"
"                    for(let i=0;i<paths.length;i++)item.summaries.set(paths[i].join('/'),values[i]);\n"
"                }\n"
"            }\n"
"            if(item.summaries.has(key)){tags=item.summaries.get(key);item.summaries.delete(key);if(!tags)throw Error('Tags unavailable')}\n"
"            else tags=await read(path);\n"
"        }catch{if(!alive())return;tags=new Map();tagReadable=false;unreadable++}\n"
"        if(!alive())return;\n"
"        const first=k=>(tags.get(k)||[])[0]||'';\n"
"        // Only retain fields used by the browser. Prevent pathological tags\n"
"        // from exhausting phone memory during an extensive scan.\n"
"        const short=s=>s.slice(0,1024);\n"
"        batch.push({path,tagReadable,coverHash:first('COVERHASH'),title:short(first('TITLE')||e.label.replace(/\\.[^.]+$/,'')),artist:short((tags.get('ARTIST')||[]).join('; ')||'Unknown artist'),artists:artistNames(tags.get('ARTIST')||[]),albumArtists:artistNames(tags.get('ALBUMARTIST')||[]),release:releaseKind(tags.get('RELEASETYPE')||[]),date:short(first('DATE')),genre:short(first('GENRE')),composer:short(first('COMPOSER')),trackTotal:short(first('TRACKTOTAL')||first('TOTALTRACKS')),discTotal:short(first('DISCTOTAL')||first('TOTALDISCS')),album:short(first('ALBUM')||'Unknown album'),albumArtist:short(first('ALBUMARTIST')||first('ARTIST')||'Unknown artist'),track:first('TRACKNUMBER').slice(0,32),disc:first('DISCNUMBER').slice(0,32),format:e.label.split('.').pop().toUpperCase()});\n"
"        total++;\n"
"        if(batch.length>=64){yield result(false);batch=[];}\n"
"    }\n"
"    if(alive())yield result(true);\n"
"}\n"
"function artistNames(values){\n"
"    const out=new Map();\n"
"    for(const raw of values)for(const part of String(raw).split(/[;,\\r\\n\\u0000]+|\\s+\\/\\s+|\\s+(?:feat\\.?|ft\\.?|featuring)\\s+/i)){\n"
"        const name=part.trim().slice(0,1024);if(out.size>=64)break;if(name&&!out.has(name.toLocaleLowerCase()))out.set(name.toLocaleLowerCase(),name);\n"
"    }\n"
"    return [...out.values()];\n"
"}\n"
"function trackArtists(t){return [...new Set([...(t.artists?.length?t.artists:artistNames([t.artist])),...(t.albumArtists?.length?t.albumArtists:artistNames([t.albumArtist]))])].filter(Boolean)}\n"
"function artistKey(name){return name.trim().toLocaleLowerCase()}\n"
"function releaseKind(values){\n"
"    const primary=new Set();\n"
"    for(const raw of values)for(const part of String(raw).toLowerCase().split(/[;\\s,\\/]+/))if(['album','ep','single','podcast'].includes(part))primary.add(part);\n"
"    return primary.size===1?[...primary][0]:primary.size?'conflict':'unclassified';\n"
"}\n"
"function albumRelease(tracks){\n"
"    const kinds=new Set(tracks.map(t=>t.release).filter(k=>k&&k!=='unclassified'));\n"
"    return kinds.size===1&&!kinds.has('conflict')?[...kinds][0]:'unclassified';\n"
"}\n"
"function releaseLabel(k){return ({album:'Album',ep:'EP',single:'Single',podcast:'Podcast',unclassified:'Unclassified'})[k]||'Unclassified'}\n"
"function albumFolder(t){\n"
"    const folder=t.path.slice(0,-1);\n"
"    // Only conventional physical disc folders, below the library root.\n"
"    if(folder.length>1&&/^(?:disc|disk|cd)[ _.-]*\\d{1,3}$/i.test(decodeURIComponent(folder[folder.length-1])))return folder.slice(0,-1);\n"
"    return folder;\n"
"}\n"
"function albumBase(t){return JSON.stringify([t.albumArtist,t.album,albumFolder(t)])}\n"
"function albumKey(t){return t.releaseId||albumBase(t)}\n"
"// Same UTF-8 and little-endian fields as release_catalog.c on the player.\n"
"function releaseHash(h,bytes){\n"
"    for(const byte of bytes)h=BigInt.asUintN(64,(h^BigInt(byte))*1099511628211n);\n"
"    return h;\n"
"}\n"
"function releaseBytes(text){\n"
"    return Array.from(unescape(encodeURIComponent(text)),c=>c.charCodeAt(0));\n"
"}\n"
"function releaseNumber(n,size=4){\n"
"    return Array.from({length:size},(_,i)=>Number((BigInt(n)>>BigInt(i*8))&255n));\n"
"}\n"
"function releaseIdentity(folder,artist,album,kind,art,persist){\n"
"    const missing=artist==='Unknown artist';\n"
"    let h=releaseHash(1469598103934665603n,releaseBytes('/tmp/sdcard'+(folder.length?'/'+folder.map(decodeURIComponent).join('/') :'')));\n"
"    h=releaseHash(h,releaseBytes((missing?'':artist)+'\\0'+album+'\\0'));\n"
"    h=releaseHash(h,releaseNumber(+missing));\n"
"    const fallback='diskos.type.'+h.toString(16);\n"
"    try{const old=localStorage.getItem(fallback);if(!kind&&/^[1234]$/.test(old))kind=Number(old);else if(!old&&kind&&persist)localStorage.setItem(fallback,String(kind))}catch{}\n"
"    const anchor=releaseHash(h,releaseNumber(kind)),key='diskos.release.'+anchor.toString(16);\n"
"    const hash=releaseHash(releaseHash(anchor,releaseNumber(kind)),releaseNumber(BigInt('0x'+(art||'0')),8));\n"
"    const id=((hash&0x7ffffffffffffffen)|2n|BigInt(+missing)).toString(16);\n"
"    try{\n"
"        const saved=localStorage.getItem(key);\n"
"        if(saved&&/^[0-9a-f]{1,16}$/.test(saved))return saved;\n"
"        if(persist)localStorage.setItem(key,id);\n"
"    }catch{}\n"
"    return id;\n"
"}\n"
"function assignReleases(tracks,persist=false){\n"
"    const folders=new Map(),types=['unclassified','album','ep','single','podcast'];\n"
"    for(const t of tracks){\n"
"        const folder=JSON.stringify(albumFolder(t));\n"
"        if(!folders.has(folder))folders.set(folder,[]);\n"
"        folders.get(folder).push(t);\n"
"    }\n"
"    for(const [folder,files] of folders){\n"
"        const titles=new Set(files.map(t=>t.album).filter(a=>a!=='Unknown album'));\n"
"        const groups=new Map(),credits=new Map();\n"
"        for(const t of files){\n"
"            if(t.album==='Unknown album'&&titles.size===1)t.album=[...titles][0];\n"
"            if(!credits.has(t.album))credits.set(t.album,new Set());\n"
"            if(t.albumArtists?.length)credits.get(t.album).add(t.albumArtist);\n"
"        }\n"
"        for(const t of files){\n"
"            const owners=credits.get(t.album);\n"
"            if(!t.albumArtists?.length&&owners.size===1)t.albumArtist=[...owners][0];\n"
"            const base=albumBase(t);\n"
"            if(!groups.has(base))groups.set(base,[]);\n"
"            groups.get(base).push(t);\n"
"        }\n"
"        for(const items of groups.values()){\n"
"            const counts=types.map(()=>0),covers=[],ids=[];\n"
"            let primary=0;\n"
"            for(const t of items){\n"
"                const k=Math.max(0,types.indexOf(t.release));\n"
"                counts[k]++;\n"
"                if(/^[0-9a-f]{16}$/.test(t.coverHash)&&(!covers[k]||t.coverHash<covers[k]))covers[k]=t.coverHash;\n"
"            }\n"
"            for(let k=1;k<types.length;k++)if(counts[k]&&(!primary||counts[k]>counts[primary]))primary=k;\n"
"            for(const t of items){\n"
"                let k=types.indexOf(t.release);\n"
"                if(k<=0){\n"
"                    const matches=[1,2,3,4].filter(i=>t.coverHash&&covers[i]===t.coverHash);\n"
"                    k=matches.length===1?matches[0]:primary;\n"
"                }\n"
"                if(!ids[k])ids[k]=releaseIdentity(JSON.parse(folder),t.albumArtist,t.album,k,covers[k]||covers[0],persist);\n"
"                t.releaseId=ids[k];\n"
"            }\n"
"        }\n"
"    }\n"
"}\n"
"function libNumber(s){const m=/^\\d+/.exec(s||'');return m?Math.min(Number(m[0]),999999):999999;}\n"
"const libCollation=new Intl.Collator(undefined,{numeric:true});\n"
"function libraryResults(tracks,query,group,albumOrder=false,filter=''){\n"
"    if(group==='albums'&&tracks.some(t=>!t.releaseId))assignReleases(tracks);\n"
"    const q=query.trim().toLocaleLowerCase();\n"
"    const matches=t=>!q||[t.title,t.artist,t.album,t.albumArtist,t.path.map(x=>{try{return decodeURIComponent(x)}catch{return x}}).join('/')].join(' ').toLocaleLowerCase().includes(q);\n"
"    if(group==='tracks')return tracks.filter(matches).map(t=>({label:t.title,detail:t.artist+' · '+t.album+' · '+t.format,track:t})).sort((a,b)=>(albumOrder?(libNumber(a.track.disc)-libNumber(b.track.disc)||libNumber(a.track.track)-libNumber(b.track.track)):0)||libCollation.compare(a.label,b.label));\n"
"    const groups=new Map(),selected=new Set();\n"
"    // Group in one pass. Search still selects complete releases for editing.\n"
"    for(const t of tracks){\n"
"        const folder=albumFolder(t);\n"
"        const labels=group==='artists'?trackArtists(t):[t.album];\n"
"        for(const label of labels){\n"
"            const key=group==='artists'?artistKey(label):albumKey(t);\n"
"            if(group==='artists'&&q&&!key.includes(q))continue;\n"
"            if(!groups.has(key))groups.set(key,{key,label,detail:group==='artists'?'':t.albumArtist,folder,tracks:[]});\n"
"            groups.get(key).tracks.push(t);\n"
"            if(group==='albums'&&q&&matches(t))selected.add(key);\n"
"        }\n"
"    }\n"
"    const result=[];\n"
"    for(const g of groups.values()){\n"
"        if(group==='albums'&&q&&!selected.has(g.key))continue;\n"
"        const release=albumRelease(g.tracks);\n"
"        if(group==='albums'&&filter&&release!==filter)continue;\n"
"        result.push({...g,release,detail:(g.detail?g.detail+' · ':'')+(group==='albums'?releaseLabel(release)+' · ':'')+g.tracks.length+' tracks'});\n"
"    }\n"
"    return result.sort((a,b)=>libCollation.compare(a.label,b.label));\n"
"}\n"
"/* LIBRARY_HELPERS_END */\n"
"const libraryDialog=el('libraryDialog');let libRun=0,libTracks=[],libPage=0,libAlbums=new Set(),libGroupTracks=null,libResult=null,libView=null,libAbort=null,libPaused=false,libResume=null;\n"
"let artAbort=null,artEpoch=0,storageAbort=null,libraryDirty=true,artObserver=null,listObserver=null,artCache=new Map(),artBytes=0,artURLs=new Map(),artCacheGeneration=0;\n"
"const ART_CACHE_BYTES=48*1024*1024,ART_CACHE_ENTRIES=1024;\n"
"function artForget(route){if(artCache.has(route)){artBytes-=artCache.get(route)?.size||0;artCache.delete(route)}}\n"
"function clearArtworkCache(){artCacheGeneration++;artCache.clear();artBytes=0}\n"
"// Artwork is a read-only, same-origin request. XHR has a separate network-error\n"
"// event path in WebKit: interrupted image fetch() calls can emit page errors\n"
"// even when their rejected promises are handled. Keep the bounded serial queue.\n"
"function requestArtwork(route,signal){\n"
"    return new Promise((resolve,reject)=>{\n"
"        const url=new URL(route,location.origin);\n"
"        if(url.origin!==location.origin||!['/api/art','/api/artist-portrait'].includes(url.pathname)||url.hash){reject(Error('Invalid artwork route'));return}\n"
"        if(signal?.aborted){reject(Error('Artwork cancelled'));return}\n"
"        const xhr=new XMLHttpRequest();\n"
"        const cancel=()=>xhr.abort();\n"
"        const finish=(error,blob)=>{signal?.removeEventListener('abort',cancel);if(error)reject(error);else resolve(blob)};\n"
"        xhr.open('GET',url.href,true);xhr.responseType='blob';xhr.timeout=30000;\n"
"        xhr.onload=()=>{\n"
"            // Never accept redirected content, even if the final resource is an image.\n"
"            if(xhr.responseURL!==url.href){finish(Error('Artwork redirected'));return}\n"
"            if(xhr.status===404||xhr.status===422){finish(null,null);return}\n"
"            if(xhr.status!==200){finish(Error('Artwork unavailable ('+xhr.status+')'));return}\n"
"            finish(null,xhr.response);\n"
"        };\n"
"        xhr.onerror=()=>finish(Error('Artwork unavailable'));xhr.ontimeout=()=>finish(Error('Artwork timed out'));xhr.onabort=()=>finish(Error('Artwork cancelled'));\n"
"        signal?.addEventListener('abort',cancel,{once:true});\n"
"        try{xhr.send()}catch(e){finish(e)}\n"
"    });\n"
"}\n"
"// Serialize artwork I/O across render epochs, including explicit playlist cover reads.\n"
"let artIO=Promise.resolve();\n"
"function cachedArtwork(route,signal,retryMissing=false){\n"
"    const cacheGen=artCacheGeneration;\n"
"    const work=artIO.then(()=>{if(signal?.aborted||cacheGen!==artCacheGeneration)throw Error('Artwork cancelled');return fetchCachedArtwork(route,signal,retryMissing)});\n"
"    artIO=work.catch(()=>{});return work;\n"
"}\n"
"async function fetchCachedArtwork(route,signal,retryMissing){\n"
"    if(artCache.has(route)){const blob=artCache.get(route);if(blob||!retryMissing){artCache.delete(route);artCache.set(route,blob);return blob}artForget(route)}\n"
"    // A render change cancels consumers, not the one bounded transfer in flight.\n"
"    // WebKit reports an interrupted socket as a page-level access error.\n"
"    const cacheGen=artCacheGeneration,blob=await requestArtwork(route);\n"
"    if(signal?.aborted||cacheGen!==artCacheGeneration)throw Error('Artwork cancelled');\n"
"    if(blob&&(blob.size>2097152||!['image/png','image/jpeg'].includes(blob.type)))return null;\n"
"    if(artCache.has(route))artForget(route);\n"
"    artCache.set(route,blob);artBytes+=blob?.size||0;\n"
"    while(artBytes>ART_CACHE_BYTES||artCache.size>ART_CACHE_ENTRIES)artForget(artCache.keys().next().value);\n"
"    return blob;\n"
"}\n"
"function stopArtwork(clear=false){\n"
"    artEpoch++;if(artAbort)artAbort.abort();artAbort=null;\n"
"    if(artObserver)artObserver.disconnect();artObserver=null;\n"
"    if(listObserver)listObserver.disconnect();listObserver=null;\n"
"    for(const url of artURLs.values())URL.revokeObjectURL(url);artURLs.clear();\n"
"    if(clear)clearArtworkCache();\n"
"}\n"
"function stopLibraryIO(){\n"
"    libRun++;if(libAbort)libAbort.abort();libAbort=null;libPaused=false;if(libResume)libResume();libResume=null;el('libraryPause').hidden=true;el('libraryRefresh').removeAttribute('aria-busy');\n"
"    if(storageAbort)storageAbort.abort();storageAbort=null;stopArtwork();\n"
"}\n"
"function closeLibrary(){el('librarySearch').value='';el('libraryGroup').value='albums';el('releaseFilter').value='';\n"
"    stopLibraryIO();stopArtwork(true);libraryDirty=true;libraryDialog.hidden=true;libTracks=[];libAlbums.clear();libGroupTracks=null;libResult=null;libView=null;el('libraryRows').replaceChildren();el('libraryDetail').replaceChildren();el('libraryDetail').hidden=true;\n"
"}\n"
"function showActions(label,actions){\n"
"    el('rowActionTitle').textContent=label;const rows=el('rowActionButtons');rows.replaceChildren();\n"
"    for(const [text,fn] of actions){const btn=document.createElement('button');iconLabel(btn,text.startsWith('Edit')?'edit':text.startsWith('Add')?'playlist':text==='Download'?'download':text==='Show releases'?'albums':text.includes('Trash')?'trash':text==='Copy'?'copy':text==='Move'?'move':text==='Rename'?'edit':text.includes('Refresh')?'refresh':text.includes('Upload')?'upload':'folder',text);btn.onclick=()=>{el('rowActions').close();fn()};rows.append(btn)}\n"
"    el('rowActions').showModal();\n"
"}\n"
"el('rowActionClose').onclick=()=>el('rowActions').close();\n"
"function trackOrder(a,b){return libNumber(a.disc)-libNumber(b.disc)||libNumber(a.track)-libNumber(b.track)||a.title.localeCompare(b.title)}\n"
"function coverKey(item){const t=item.track||item.tracks[0];return t?t.path.join('/'):''}\n"
"function artworkLoader(){\n"
"    const epoch=artEpoch,controller=new AbortController(),pending=new Map(),visible=new Set();artAbort=controller;let busy=false;\n"
"    const alive=()=>epoch===artEpoch&&!controller.signal.aborted&&activeTab==='library'&&!document.hidden;\n"
"    function release(img){const u=artURLs.get(img);if(u){URL.revokeObjectURL(u);artURLs.delete(img)}img.hidden=true;img.removeAttribute('src')}\n"
"    async function pump(){\n"
"        if(busy)return;busy=true;\n"
"        try{while(pending.size&&alive()){\n"
"            const [img,route]=pending.entries().next().value;pending.delete(img);\n"
"            if(!img.isConnected||!visible.has(img)||artURLs.has(img))continue;\n"
"            try{const blob=await cachedArtwork(route,controller.signal);if(blob&&alive()&&img.isConnected&&visible.has(img)&&!artURLs.has(img)){const u=URL.createObjectURL(blob);artURLs.set(img,u);img.src=u;img.hidden=false}}catch{}\n"
"        }}finally{busy=false}\n"
"    }\n"
"    const targets=new Map(),observe=typeof IntersectionObserver==='function'?new IntersectionObserver(entries=>{\n"
"        if(!alive())return;\n"
"        for(const e of entries){\n"
"            const img=targets.get(e.target);if(!img)continue;\n"
"            if(e.isIntersecting){visible.add(img);if(!artURLs.has(img))pending.set(img,img.dataset.artRoute)}\n"
"            else{visible.delete(img);pending.delete(img);release(img)}\n"
"        }\n"
"        pump();\n"
"    },{rootMargin:'240px'}):null;\n"
"    artObserver=observe;\n"
"    return (img,route)=>{if(!route)return;img.dataset.artRoute=route;if(observe){targets.set(img.parentElement,img);observe.observe(img.parentElement)}else{visible.add(img);pending.set(img,route);pump()}};\n"
"}\n"
"function coverRoute(item,group){const key=coverKey(item);return group==='artists'?(sdLibrary?portraitRoute(item.label):''):(key?'/api/art?path='+key:'')}\n"
"function detailButton(parent,label,fn){const b=document.createElement('button');if(parent.id==='libraryDetail'&&label==='Back')iconLabel(b,'back','Back');else if(parent.className==='detailActions'&&label.startsWith('Edit '))iconLabel(b,label.includes('image')?'image':'edit',label);else if(parent.className==='detailActions'&&label.startsWith('Add to '))iconLabel(b,'playlist',label);else b.textContent=label;b.onclick=fn;parent.append(b);return b}\n"
"function chooseArtist(name){libGroupTracks={group:'artists',key:artistKey(name),label:name,parent:libGroupTracks};el('librarySearch').value='';el('releaseFilter').value='';renderLibrary();window.scrollTo(0,0)}\n"
"function openIndexedAlbum(item){\n"
"    const key=item.key||albumKey(item.tracks[0]);item={...item,tracks:libTracks.filter(t=>albumKey(t)===key)};if(!libResult?.done||libResult.partial||!item.tracks.length||item.tracks.some(t=>t.tagReadable===false)||item.tracks.length>256){el('libraryStatus').textContent='A complete album scan (max 256 tracks) is required';return}\n"
"    if(!confirm('Edit '+item.label+'? '+item.tracks.length+' indexed tracks. Only shared fields and covers will change.'))return;\n"
"    openTags(item.tracks.slice().sort(trackOrder).map(t=>t.path),{folder:item.folder,label:item.label,desc:item.tracks.length+' tracks'});\n"
"}\n"
"function showLibraryDetail(selection,tracks,observe){\n"
"    const pane=el('libraryDetail');pane.replaceChildren();pane.hidden=!selection;if(!selection)return;\n"
"    detailButton(pane,'Back',()=>{libGroupTracks=selection.parent||null;el('librarySearch').value='';renderLibrary()});\n"
"    if(!tracks.length)return;\n"
"    const art=document.createElement('span'),img=document.createElement('img');art.className='musicCover detailCover';art.dataset.kind=selection.group;art.innerHTML=uiIcons[selection.group];img.alt='';img.hidden=true;art.append(img);pane.append(art);\n"
"    observe(img,selection.group==='artists'?(sdLibrary?portraitRoute(selection.label):''):'/api/art?path='+tracks[0].path.join('/'));\n"
"    const title=document.createElement('h2');title.textContent=selection.group==='artists'?selection.label:tracks[0].album;pane.append(title);\n"
"    const actions=document.createElement('div');actions.className='detailActions';\n"
"    if(selection.group==='artists'){if(sdLibrary)detailButton(actions,'Edit artist image',()=>openPortrait(selection.label));pane.append(actions);return}\n"
"    const names=new Map();for(const t of tracks)for(const n of trackArtists(t))names.set(artistKey(n),n);\n"
"    const links=document.createElement('div');links.className='artistLinks';for(const name of names.values())detailButton(links,name,()=>chooseArtist(name));pane.append(links);\n"
"    const meta=document.createElement('dl');\n"
"    for(const [label,value] of [['Release type',releaseLabel(albumRelease(tracks))],['Album artist',tracks.map(t=>t.albumArtist)],['Artist',tracks.flatMap(t=>t.artists||[t.artist])],['Date',tracks.map(t=>t.date)],['Genre',tracks.map(t=>t.genre)],['Composer',tracks.map(t=>t.composer)],['Track total',tracks.map(t=>t.trackTotal)],['Disc total',tracks.map(t=>t.discTotal)],['Format',tracks.map(t=>t.format)],['Indexed tracks',String(tracks.length)]]){\n"
"        const text=Array.isArray(value)?[...new Set(value.filter(Boolean))].join(' · '):value;\n"
"        if(!text)continue;const dt=document.createElement('dt'),dd=document.createElement('dd');dt.textContent=label;dd.textContent=text;meta.append(dt,dd);\n"
"    }\n"
"    pane.append(meta);\n"
"    const item={label:tracks[0].album,folder:albumFolder(tracks[0]),tracks};\n"
"    if(writeEnabled){detailButton(actions,'Edit album metadata / cover',()=>openIndexedAlbum(item));detailButton(actions,'Add album to playlist',()=>addPlaylistTracks(tracks.slice().sort(trackOrder).map(t=>t.path)))}\n"
"    pane.append(actions);\n"
"}\n"
"function updateStats(){\n"
"    el('trackCount').textContent=libTracks.length.toLocaleString('en-US');\n"
"    el('albumCountStat').textContent=libAlbums.size.toLocaleString('en-US');\n"
"}\n"
"function renderLibrary(){\n"
"    stopArtwork();const rows=el('libraryRows');rows.replaceChildren();\n"
"    const selection=libGroupTracks;\n"
"    const group=selection?(selection.group==='artists'?'albums':'tracks'):el('libraryGroup').value;\n"
"    const query=el('librarySearch').value,filter=group==='albums'?el('releaseFilter').value:'';\n"
"    el('releaseFilter').hidden=group!=='albums';\n"
"    let groupTracks=selection?libTracks.filter(t=>selection.group==='artists'?trackArtists(t).some(n=>artistKey(n)===selection.key):albumKey(t)===selection.key):libTracks;\n    if(selection?.group==='artists'){const keys=new Set(groupTracks.map(t=>albumKey(t)));groupTracks=libTracks.filter(t=>keys.has(albumKey(t)))}\n"
"    if(!libView||libView.scan!==libResult||libView.selection!==selection||libView.group!==group||libView.query!==query||libView.filter!==filter){\n"
"        const result=libraryResults(groupTracks,query,group,selection?.group==='albums',filter);\n"
"        libView={scan:libResult,selection,group,query,filter,result};\n"
"    }\n"
"    const {result}=libView,observe=document.hidden?()=>{}:artworkLoader();\n"
"    showLibraryDetail(selection,groupTracks,observe);\n"
"    let cursor=0;const sentinel=document.createElement('li');sentinel.className='moreSentinel';sentinel.setAttribute('aria-hidden','true');\n"
"    function appendRows(){\n"
"        sentinel.remove();const fragment=document.createDocumentFragment(),end=Math.min(cursor+80,result.length),jobs=[];\n"
"        for(;cursor<end;cursor++){\n"
"            const item=result[cursor];\n"
"            const li=document.createElement('li'),b=document.createElement('button'),cover=document.createElement('span'),img=document.createElement('img'),copy=document.createElement('span'),title=document.createElement('strong'),d=document.createElement('small'),menu=document.createElement('button');\n"
"            b.className='musicRow';cover.className='musicCover';copy.className='musicText';\n"
"            cover.dataset.kind=group;\n"
"            cover.innerHTML=uiIcons[group];img.hidden=true;img.alt='';img.decoding='async';cover.append(img);img.onerror=()=>{img.hidden=true};\n"
"            title.textContent=item.label;d.textContent=item.detail;copy.append(title,d);b.append(cover,copy);\n"
"            const actions=[];\n"
"            if(item.track){\n"
"                const target=item.track.path;\n"
"                b.onclick=()=>{if(writeEnabled)openTags([target]);else{selectTab('tags');browse(target.slice(0,-1))}};\n"
"                actions.push(['Open folder',()=>{selectTab('tags');browse(target.slice(0,-1))}],['Download',()=>openDownload(target,nameOf(target[target.length-1]))]);\n"
"                if(writeEnabled)actions.push(['Edit song',()=>openTags([target])],['Add to playlist',()=>addPlaylistTracks([target])]);\n"
"            }else{\n"
"                b.onclick=()=>{libGroupTracks={group,key:item.key,label:item.label,parent:selection};el('librarySearch').value='';if(group==='artists')el('releaseFilter').value='';renderLibrary();window.scrollTo(0,0)};\n"
"                if(group==='albums'){\n"
"                    actions.push(['Open folder',()=>{selectTab('tags');browse(item.folder)}]);\n"
"                    if(writeEnabled){actions.push(['Edit album',()=>openIndexedAlbum(item)],['Add indexed tracks to playlist',()=>{if(confirm('Add '+item.tracks.length+' currently indexed tracks?'))addPlaylistTracks(item.tracks.slice().sort(trackOrder).map(t=>t.path))}])}\n"
"                }else{actions.push(['Show releases',b.onclick]);if(sdLibrary)actions.push(['Edit artist portrait',()=>openPortrait(item.label)])}\n"
"            }\n"
"            menu.className='rowMenu';menu.innerHTML=uiIcons.more;menu.setAttribute('aria-label','Actions for '+item.label);menu.onclick=()=>showActions(item.label,actions);\n"
"            li.append(b,menu);fragment.append(li);if(libResult?.done&&!mutating)jobs.push([img,coverRoute(item,group)]);\n"
"        }\n"
"        rows.append(fragment);for(const job of jobs)observe(...job);\n"
"        if(cursor<result.length){rows.append(sentinel);if(listObserver)listObserver.observe(sentinel)}\n"
"    }\n"
"    if(typeof IntersectionObserver==='function'){\n"
"        listObserver=new IntersectionObserver(entries=>{if(!sentinel.isConnected)return;if(entries.some(e=>e.isIntersecting)){listObserver?.unobserve(sentinel);appendRows()}},{rootMargin:'400px'});\n"
"        appendRows();\n"
"    }else while(cursor<result.length)appendRows();\n"
"    if(!result.length&&libResult?.done){const li=document.createElement('li');li.textContent='No matching music';rows.append(li)}\n"
"    el('libraryPages').hidden=true;\n"
"}\n"
"async function refreshStorage(){\n"
"    if(storageAbort)storageAbort.abort();const controller=new AbortController();storageAbort=controller;\n"
"    el('storageLabel').textContent=sdLibrary?'microSD Storage':sdWrite?'microSD test storage':writeEnabled?'RAM test storage':'microSD Storage';el('storageValue').textContent='—';el('storageBar').value=0;\n"
"    try{\n"
"        const r=await fetch('/api/storage',{cache:'no-store',redirect:'error',signal:controller.signal});\n"
"        if(!r.ok)return;\n"
"        const [used,total]=(await r.text()).trim().split('\\t').map(Number);\n"
"        if(controller.signal.aborted||activeTab!=='library'||!Number.isSafeInteger(used)||!Number.isSafeInteger(total)||used<0||total<=0||used>total)return;\n"
"        const unit=total>=1e9?'GB':'MB',scale=unit==='GB'?1e9:1e6;\n"
"        el('storageValue').textContent=(used/scale).toFixed(1)+' / '+(total/scale).toFixed(1)+' '+unit;el('storageBar').value=100*used/total;\n"
"    }catch{}finally{if(storageAbort===controller)storageAbort=null}\n"
"}\n"
"const LIB_CACHE_KEY='diskos-library-v2',LIB_CACHE_LIMIT=3*1024*1024;\n"
"function dropLibraryCache(){try{sessionStorage.removeItem(LIB_CACHE_KEY)}catch{}}\n"
"async function libraryRevision(signal){\n"
"    try{const r=await fetch('/api/library-revision',{cache:'no-store',redirect:'error',signal});if(!r.ok)return '';const v=(await r.text()).trim();return /^[a-f0-9]{32}-\\d+$/.test(v)?v:''}catch{return ''}\n"
"}\n"
"function cachedLibrary(revision){\n"
"    try{\n"
"        const raw=sessionStorage.getItem(LIB_CACHE_KEY);if(!raw||raw.length>LIB_CACHE_LIMIT||!revision){dropLibraryCache();return null}\n"
"        const value=JSON.parse(raw);if(value.revision!==revision||!Array.isArray(value.tracks)||value.tracks.length>30000){dropLibraryCache();return null}\n"
"        for(const t of value.tracks){\n"
"            if(!t||!Array.isArray(t.path)||!t.path.length||t.path.some(p=>typeof p!=='string'||!p||p.includes('/')||p.startsWith('.'))||t.tagReadable!==true||!['title','artist','album','albumArtist','release','date','genre','composer','trackTotal','discTotal','track','disc','format'].every(k=>typeof t[k]==='string')||!['artists','albumArtists'].every(k=>Array.isArray(t[k])&&t[k].every(v=>typeof v==='string'))){dropLibraryCache();return null}\n"
"        }\n"
"        return value.tracks;\n"
"    }catch{dropLibraryCache();return null}\n"
"}\n"
"function saveLibraryCache(revision){\n"
"    if(!revision||!libResult?.done||libResult.partial||libResult.unreadable||libTracks.length>30000)return;\n"
"    try{const raw=JSON.stringify({revision,tracks:libTracks});if(raw.length<=LIB_CACHE_LIMIT)sessionStorage.setItem(LIB_CACHE_KEY,raw)}catch{}\n"
"}\n"
"async function startLibrary(refreshArt=false){\n"

"    if(mutating||!listed||activeTab!=='library')return;\n"
"    stopLibraryIO();stopArtwork(refreshArt===true);if(refreshArt===true)dropLibraryCache();const run=++libRun,gen=generation,controller=new AbortController();libAbort=controller;\n"
"    libraryDirty=true;libTracks=[];libAlbums.clear();libResult=null;libView=null;libGroupTracks=null;libPage=0;libPaused=false;libResume=null;\n"
"    el('libraryPause').hidden=false;el('libraryPause').textContent='Pause scan';updateStats();renderLibrary();\n"
"    const alive=()=>run===libRun&&gen===generation&&!libraryDialog.hidden&&!controller.signal.aborted;\n"
"    el('libraryStatus').textContent='Reading library…';el('libraryRefresh').setAttribute('aria-busy','true');\n"
"    refreshStorage();if(!alive())return;\n"
"    let nextRender=0;\n"
"    try{\n"
"        const revision=await libraryRevision(controller.signal);if(!alive())return;\n"
"        const cached=refreshArt===true?null:cachedLibrary(revision);\n"
"        if(cached){\n"
"            libTracks=cached;assignReleases(cached,true);for(const track of cached)libAlbums.add(albumKey(track));\n"
"            libResult={done:true,partial:false,unreadable:0,total:cached.length};libraryDirty=false;\n"
"            updateStats();el('libraryStatus').textContent=cached.length.toLocaleString('en-US')+' tracks';renderLibrary();return;\n"
"        }\n"
"        for await(const result of scanMusic([],async(p,cursor)=>{const page=await folderPage(p,cursor,controller.signal);return {entries:folderEntries(page.body),next:page.next}},p=>fetchTags(p,true,controller.signal),alive,{readBatch:paths=>fetchSummaries(paths,controller.signal)})){\n"
"            if(!alive())return;\n"
"            libTracks.push(...result.tracks);if(result.done){assignReleases(libTracks,!result.partial);libAlbums.clear()}for(const track of result.done?libTracks:result.tracks)libAlbums.add(albumKey(track));libResult=result;if(result.done)libraryDirty=false;updateStats();\n"
"            el('libraryStatus').textContent=result.total.toLocaleString('en-US')+' tracks'+(result.done?'':' · Scanning…')+(result.partial?' · Partial index':'')+(result.unreadable?' · '+result.unreadable+' tags unavailable':'');\n"
"            const now=performance.now();\n"
"            if(result.done||libPaused||now>=nextRender){renderLibrary();if(playlistDialog.open)renderPlaylistPicker();nextRender=now+Math.min(2500,500+result.total/8)}\n"
"            if(libPaused&&!result.done){el('libraryStatus').textContent=result.total+' tracks · Paused';await new Promise(resolve=>{libResume=resolve});if(!alive())return;}\n"
"        }\n"
"        if(alive()&&libResult?.done){\n"
"            const finalRevision=await libraryRevision(controller.signal);\n"
"            if(alive()&&revision===finalRevision)saveLibraryCache(revision);\n"
"            else if(alive()){dropLibraryCache();libraryDirty=true;libResult.partial=true;el('libraryStatus').textContent+=' · library changed; refresh'}\n"
"        }\n"
"    }catch(e){if(alive())el('libraryStatus').textContent=String(e.message||e)}\n"

"    finally{if(alive()){el('libraryPause').hidden=true;el('libraryRefresh').removeAttribute('aria-busy');libAbort=null;libResume=null;}}\n"
"}\n"
"function selectTab(tab){\n"
"    if(mutating||el('browser').hidden)return;\n"
"    if(activeTab===tab&&tab==='library'&&!libraryDialog.hidden)return;\n"
"    if(activeTab==='library'&&tab!=='library'){stopLibraryIO();stopArtwork();libraryDialog.hidden=true;}\n"
"    activeTab=tab;el('manageShortcuts').hidden=tab!=='library';\n"
"    for(const [k,id] of [['library','libraryDialog'],['upload','uploadPane'],['tags','filePane'],['settings','settingsPane']]){\n"
"        el(id).hidden=k!==tab;el('tab-'+k).setAttribute('aria-current',k===tab?'page':'false');\n"
"    }\n"
"    if(tab==='library'){\n"
"        if(!libraryDirty&&libResult?.done){renderLibrary();refreshStorage()}\n"
"        else startLibrary();\n"
"    }\n"
"    window.scrollTo(0,0);\n"
"}\n"
"for(const k of ['library','upload','tags','settings'])el('tab-'+k).onclick=()=>selectTab(k);\n"
"el('chooseDestination').onclick=()=>selectTab('tags');\n"
"el('libraryRefresh').onclick=()=>startLibrary(true);el('libraryOpen').onclick=startLibrary;el('libraryClose').onclick=()=>selectTab('tags');\n"
"el('libraryPause').onclick=()=>{libPaused=!libPaused;el('libraryPause').textContent=libPaused?'Resume scan':'Pause scan';if(!libPaused&&libResume){libResume();libResume=null}};\n"
"window.addEventListener('pagehide',()=>stopArtwork());\n"
"document.addEventListener('visibilitychange',()=>{if(document.hidden)stopArtwork();else if(activeTab==='library'&&!libraryDialog.hidden&&!mutating&&libResult?.done)renderLibrary()});\n"
"el('librarySearch').oninput=()=>{libPage=0;renderLibrary()};\n"
"el('libraryGroup').onchange=()=>{libGroupTracks=null;libPage=0;renderLibrary()};el('releaseFilter').onchange=renderLibrary;\n"
"el('themeChoice').onchange=()=>{const v=el('themeChoice').value;document.documentElement.dataset.theme=v==='system'?(matchMedia('(prefers-color-scheme: light)').matches?'light':'dark'):v};\n"
"\n"
"/* PLAYLIST_HELPERS_BEGIN */\n"
"const PL_MAX=1024,PL_BYTES=1024*1024;\n"
"function playlistPath(encoded){\n"
"    if(!Array.isArray(encoded)||!encoded.length||encoded.length>24)throw Error('Invalid song path');\n"
"    const p=encoded.map(x=>decodeURIComponent(x));\n"
"    if(p.some(x=>!x||x.startsWith('.')||/[\\x00-\\x1f\\x7f\\\\/]/.test(x)||new TextEncoder().encode(x).length>255))throw Error('Unsupported song path');\n"
"    const path=p.join('/');\n"
"    if(!/\\.(flac|mp3)$/i.test(path)||new TextEncoder().encode('/tmp/sdcard/diskos-server-test/'+path).length>480)throw Error('Unsupported or long playlist track');\n"
"    // Prefer an exact joined path in diskOS's importer. Only escape leading\n"
"    // whitespace, # or drive-like names that M3U readers may misinterpret.\n"
"    return /^[\\s#]|^[a-z]:/i.test(path)?'./'+path:path;\n"
"}\n"
"function playlistAdd(existing,paths){\n"
"    const result=existing.slice(),seen=new Set(result.map(x=>playlistPath(x)));\n"
"    let added=0,duplicates=0;\n"
"    for(const path of paths){\n"
"        const key=playlistPath(path);\n"
"        if(seen.has(key)){duplicates++;continue}\n"
"        if(result.length>=PL_MAX)throw Error('Playlist limit: 1024 tracks');\n"
"        seen.add(key);result.push(path.slice());added++;\n"
"    }\n"
"    return {tracks:result,added,duplicates};\n"
"}\n"
"async function playlistCheck(tracks,list){\n"
"    const folders=new Map();\n"
"    for(const path of tracks){\n"
"        playlistPath(path);\n"
"        const folder=path.slice(0,-1),key=folder.join('/');\n"
"        if(!folders.has(key))folders.set(key,{folder,names:new Set()});\n"
"        folders.get(key).names.add(path[path.length-1]);\n"
"    }\n"
"    for(const {folder,names} of folders.values()){\n"
"        const entries=await list(folder),files=new Set(entries.filter(e=>e.type==='F').map(e=>e.encoded));\n"
"        for(const name of names)if(!files.has(name))throw Error('Track no longer present: '+decodeURIComponent(name));\n"
"    }\n"
"}\n"
"function playlistMove(tracks,from,to){\n"
"    if(!Number.isInteger(from)||!Number.isInteger(to)||from<0||to<0||from>=tracks.length||to>=tracks.length)throw Error('Invalid playlist position');\n"
"    const next=tracks.slice();next.splice(to,0,next.splice(from,1)[0]);return next;\n"
"}\n"
"function playlistFile(name,tracks){\n"
"    name=name.trim();\n"
"    if(!name||name.startsWith('.')||/[\\x00-\\x1f\\x7f\\\\/:*?\"<>|]/.test(name)||new TextEncoder().encode(name).length>100)throw Error('Enter a valid playlist name (up to 100 UTF-8 bytes)');\n"
"    if(!tracks.length||tracks.length>PL_MAX)throw Error('Playlist must have 1–1024 tracks');\n"
"    const lines=tracks.map(playlistPath);\n"
"    if(new Set(lines).size!==lines.length)throw Error('Duplicate tracks are not supported by native import');\n"
"    const body='#EXTM3U\\n#PLAYLIST:'+name+'\\n'+lines.join('\\n')+'\\n';\n"
"    if(new TextEncoder().encode(body).length>PL_BYTES)throw Error('Playlist file too large');\n"
"    return {name:name+'.m3u8',coverName:name+'.m3u8.png',body};\n"
"}\n"
"function playlistParse(body,file,encode){\n"
"    if(new TextEncoder().encode(body).length>PL_BYTES||!body.endsWith('\\n'))throw Error('Unsupported playlist');\n"
"    const lines=body.slice(0,-1).split('\\n');\n"
"    if(lines[0]!=='#EXTM3U'||!lines[1]?.startsWith('#PLAYLIST:')||lines.length<3)throw Error('Only canonical diskOS browser drafts are editable');\n"
"    const name=lines[1].slice(10);\n"
"    const tracks=lines.slice(2).map(line=>{\n"
"        if(!line||line.startsWith('#'))throw Error('Unsupported playlist entry');\n"
"        const raw=line.startsWith('./')?line.slice(2):line;\n"
"        const path=raw.split('/').map(encode);playlistPath(path);return path;\n"
"    });\n"
"    const canonical=playlistFile(name,tracks);\n"
"    if(canonical.name!==file||canonical.body!==body)throw Error('Noncanonical playlist; original left unchanged');\n"
"    return {name,tracks,body};\n"
"}\n"
"function playlistUpdateBody(old,next){\n"
"    const before=new TextEncoder().encode(old),after=new TextEncoder().encode(next);\n"
"    if(!before.length||before.length>PL_BYTES||!after.length||after.length>PL_BYTES)throw Error('Playlist too large');\n"
"    return new Blob([String(before.length)+'\\n',before,after],{type:'application/octet-stream'});\n"
"}\n"
"/* PLAYLIST_HELPERS_END */\n"
"const playlistDialog=el('playlistDialog');let playlistTracks=[],playlistSaving=false,playlistCover=null,playlistCoverURL=null,playlistCoverRun=0,playlistCoverBusy=false,playlistOriginal=null,playlistLoading=false,playlistArtworkChanged=false;\n"
"function clearPlaylistCover(){playlistCoverRun++;playlistCoverBusy=false;playlistCover=null;if(playlistCoverURL)URL.revokeObjectURL(playlistCoverURL);playlistCoverURL=null;el('playlistCoverImage').hidden=true;el('playlistCoverImage').removeAttribute('src');el('playlistCoverPick').value='';el('playlistCoverRemove').hidden=true;}\n"
"function playlistDraftDirty(){if(playlistArtworkChanged)return true;if(!playlistOriginal)return !!(playlistTracks.length||el('playlistName').value.trim());try{return playlistFile(el('playlistName').value,playlistTracks).body!==playlistOriginal.body}catch{return true}}\n"
"function clearPlaylistDraft(){\n"
"    clearPlaylistCover();playlistOriginal=null;playlistArtworkChanged=false;playlistTracks=[];el('playlistName').value='';el('playlistStatus').textContent='';renderPlaylist();\n"
"}\n"
"function renderPlaylist(){\n"
"    iconLabel(el('playlistOpen'),'playlist','Playlist files'+(playlistTracks.length?' ('+playlistTracks.length+')':''));\n"
"    el('playlistNotice').textContent=playlistTracks.length+' tracks · duplicates skipped';\n"
"    el('playlistSource').textContent=playlistOriginal?'Editing '+playlistOriginal.name+' · Save songs and cover separately. To rename, save a copy.':'';\n"
"    el('playlistUpdate').hidden=!playlistOriginal;el('playlistUpdate').disabled=playlistSaving||playlistLoading||playlistCoverBusy||!playlistTracks.length||!playlistOriginal||el('playlistName').value!==playlistOriginal.name;\n"
"    el('playlistArtUpdate').hidden=!playlistOriginal;el('playlistArtUpdate').disabled=playlistSaving||playlistLoading||playlistCoverBusy||!playlistArtworkChanged||!playlistOriginal||el('playlistName').value!==playlistOriginal.name;\n"
"    el('playlistSave').textContent=playlistOriginal?'Save as copy':'Create playlist';el('playlistNew').disabled=playlistSaving||playlistLoading||playlistCoverBusy;renderPlaylistPicker();\n"
"    const rows=el('playlistRows');rows.replaceChildren();\n"
"    // Render only a bounded window, keeping all tracks in the draft.\n"
"    for(let i=0;i<Math.min(playlistTracks.length,playlistVisible);i++){\n"
"        const li=document.createElement('li'),label=document.createElement('span'),actions=document.createElement('div');\n"
"        li.dataset.track=i;actions.append(reorderGrip(rows,i,playlistSaving||playlistLoading,to=>{playlistTracks=playlistMove(playlistTracks,i,to);renderPlaylist()}));\n"
"        const parts=playlistTracks[i].map(nameOf);label.textContent=(i+1)+'. '+parts[parts.length-1].replace(/\\.(mp3|flac)$/i,'');label.title=parts.join('/');\n"
"        for(const [symbol,desc,target] of [['↑','Move up',i-1],['↓','Move down',i+1],['×','Remove',-1]]){\n"
"            const btn=document.createElement('button');btn.innerHTML=uiIcons[symbol==='×'?'remove':symbol==='↑'?'up':'down'];btn.setAttribute('aria-label',desc+' track '+(i+1));btn.disabled=playlistSaving||playlistLoading||(symbol!=='×'&&(target<0||target>=playlistTracks.length));\n"
"            btn.onclick=()=>{if(playlistSaving||playlistLoading)return;if(symbol==='×')playlistTracks.splice(i,1);else playlistTracks=playlistMove(playlistTracks,i,target);renderPlaylist()};actions.append(btn);\n"
"        }\n"
"        const cover=document.createElement('button');iconLabel(cover,'image','Use cover');cover.setAttribute('aria-label','Use cover from track '+(i+1));cover.disabled=playlistSaving||playlistLoading||playlistCoverBusy;\n"
"        const target=playlistTracks[i].join('/');cover.onclick=()=>preparePlaylistCover(async()=>{\n"
"            const blob=await cachedArtwork('/api/art?path='+target,undefined,true);\n"
"            if(!blob)throw Error('This track has no front cover');\n"
"            return blob;\n"
"        });actions.append(cover);\n"
"        li.append(label,actions);rows.append(li);\n"
"    }\n"
"    if(playlistTracks.length>playlistVisible){const more=document.createElement('button');more.textContent='Show more tracks';more.disabled=playlistSaving;more.onclick=()=>{playlistVisible+=100;renderPlaylist()};rows.append(more)}\n"
"    for(const id of ['playlistName','playlistClose','playlistClear','playlistSave','playlistCoverPick','playlistCoverRemove','playlistExisting','playlistLoad'])el(id).disabled=playlistSaving||playlistLoading||(id==='playlistSave'&&(!playlistTracks.length||playlistCoverBusy));\n"
"}\n"
"let playlistVisible=100;\n"
"function addPlaylistTracks(paths){\n"
"    if(!writeEnabled||mutating)return;\n"
"    try{const result=playlistAdd(playlistTracks,paths);playlistTracks=result.tracks;renderPlaylist();\n"
"        const msg=result.added+' added to playlist draft'+(result.duplicates?' · '+result.duplicates+' duplicate(s) skipped':'');\n"
"        el('playlistStatus').textContent=msg;status.textContent=msg;if(!libraryDialog.hidden)el('libraryStatus').textContent=msg;\n"
"    }catch(e){const msg=String(e.message||e);status.textContent=msg;if(!libraryDialog.hidden)el('libraryStatus').textContent=msg;}\n"
"}\n"
"async function refreshSavedPlaylists(){\n"
"    const s=el('playlistExisting');s.replaceChildren(new Option('Choose a playlist',''));\n"
"    try{const entries=await listAlbum([]);for(const e of entries)if(e.type==='F'&&e.label.endsWith('.m3u8'))s.append(new Option(e.label,e.encoded))}\n"
"    catch(e){el('playlistStatus').textContent='Saved playlists unavailable: '+String(e.message||e)}\n"
"}\n"
"el('libraryPlaylist').onclick=el('playlistOpen').onclick=()=>{if(mutating||(!writeEnabled&&el('nativeManage').hidden))return;playlistVisible=100;renderPlaylist();playlistDialog.showModal();el('playlistSearch').value='';playlistPickerLimit=0;renderPlaylistPicker();if(writeEnabled)refreshSavedPlaylists()};\n"
"let playlistPickerLimit=0;\n"
"function renderPlaylistPicker(){\n"
"    const rows=el('playlistPickerRows');rows.replaceChildren();\n"
"    if(playlistDialog.hidden||!playlistDialog.open)return;\n"
"    const q=el('playlistSearch').value.trim().toLocaleLowerCase(),used=new Set(playlistTracks.map(p=>p.join('/')));\n"
"    const matches=libTracks.filter(t=>!used.has(t.path.join('/'))&&(!q||[t.title,t.artist,t.album].some(v=>v.toLocaleLowerCase().includes(q))));\n"
"    el('playlistPickerStatus').textContent=matches.length+' available'+(!libResult?.done?(libAbort?' · library still loading':' · finish scanning in Library for more songs'):'');\n"
"    el('playlistPickerMore').hidden=matches.length<=playlistPickerLimit;el('playlistPickerMore').textContent=playlistPickerLimit?'More results':'Browse songs';\n"
"    for(const t of matches.slice(0,playlistPickerLimit)){\n"
"        const li=document.createElement('li'),label=document.createElement('span'),b=document.createElement('button');\n"
"        label.textContent=t.title+' · '+t.artist;iconLabel(b,'plus','Add');b.disabled=playlistSaving||playlistLoading||playlistCoverBusy;\n"
"        b.setAttribute('aria-label','Add '+t.title+' to playlist');b.onclick=()=>addPlaylistTracks([t.path]);li.append(label,b);rows.append(li);\n"
"    }\n"
"}\n"
"el('playlistSearch').oninput=()=>{playlistPickerLimit=el('playlistSearch').value.trim()?20:0;renderPlaylistPicker()};\n"
"el('playlistPickerMore').onclick=()=>{playlistPickerLimit+=20;renderPlaylistPicker()};\n"
"el('playlistNew').onclick=()=>{if(playlistDraftDirty()&&!confirm('Discard the current edits and start a new playlist?'))return;clearPlaylistDraft();el('playlistName').focus()};\n"
"el('playlistName').oninput=renderPlaylist;\n"
"el('playlistLoad').onclick=async()=>{\n"
"    if(playlistSaving||playlistLoading||playlistCoverBusy)return;\n"
"    const target=el('playlistExisting').value;if(!target)return;\n"
"    if(playlistDraftDirty()&&!confirm('Replace the current draft with this saved playlist?'))return;\n"
"    if(!beginWrite(false))return;\n"
"    playlistLoading=true;renderPlaylist();el('playlistStatus').textContent='Opening saved playlist…';\n"
"    try{\n"
"        const r=await fetch('/api/playlist?path='+target,{cache:'no-store',redirect:'error'});\n"
"        if(!r.ok)throw Error('Playlist unavailable ('+r.status+')');\n"
"        const parsed=playlistParse(await r.text(),nameOf(target),enc);\n"
"        const art=await fetch('/api/playlist-art?path='+target,{cache:'no-store',redirect:'error'});\n"
"        let blob=null;\n"
"        if(art.ok){blob=await art.blob();if(blob.type!=='image/png'||blob.size>2097152)throw Error('Unsupported cover');}\n"
"        else if(art.status!==404)throw Error('Saved cover cannot be opened ('+art.status+')');\n"
"        clearPlaylistCover();playlistTracks=parsed.tracks;el('playlistName').value=parsed.name;playlistOriginal={name:parsed.name,target,body:parsed.body,cover:blob};\n"
"        if(blob){playlistCover=blob;playlistCoverURL=URL.createObjectURL(blob);el('playlistCoverImage').src=playlistCoverURL;el('playlistCoverImage').hidden=false;el('playlistCoverRemove').hidden=false;el('playlistCoverImage').closest('details').open=true}\n"
"        playlistArtworkChanged=false;playlistVisible=100;el('playlistStatus').textContent='Opened '+parsed.name;\n"
"    }catch(e){el('playlistStatus').textContent=String(e.message||e)+' · Existing draft kept'}\n"
"    finally{playlistLoading=false;endWrite();renderPlaylist()}\n"
"};\n"
"el('playlistUpdate').onclick=async()=>{\n"
"    if(!playlistOriginal||playlistCoverBusy||playlistSaving||playlistLoading)return;\n"
"    let file;try{file=playlistFile(el('playlistName').value,playlistTracks)}catch(e){el('playlistStatus').textContent=String(e.message||e);return}\n"
"    if(el('playlistName').value!==playlistOriginal.name)return;\n"
"    if(!confirm('Update tracks in this saved playlist? Its cover stays unchanged.'))return;\n"
"    if(!beginWrite(false))return;\n"
"    playlistSaving=true;renderPlaylist();\n"
"    try{\n"
"        await playlistCheck(playlistTracks,listAlbum);\n"
"        const r=await fetch('/api/playlist?path='+playlistOriginal.target,{method:'PUT',headers:{'X-Server-Preview':'1'},body:playlistUpdateBody(playlistOriginal.body,file.body),redirect:'error'});\n"
"        const detail=await r.text();\n"
"        if(!r.ok){el('playlistStatus').textContent=r.status===409?'Playlist or tracks changed. Reopen before retrying.':'Update failed ('+r.status+')';return}\n"
"        playlistOriginal.body=file.body;\n"
"        el('playlistStatus').textContent='Playlist updated'+(detail.includes('not confirmed')?' · durability not confirmed':' · cover unchanged');\n"
"    }catch(e){el('playlistStatus').textContent=String(e.message||e)+' · Reopen before retrying'}\n"
"    finally{playlistSaving=false;endWrite();renderPlaylist()}\n"
"};\n"
"el('playlistArtUpdate').onclick=async()=>{\n"
"    if(!playlistOriginal||!playlistArtworkChanged||playlistCoverBusy||playlistSaving||playlistLoading||el('playlistName').value!==playlistOriginal.name)return;\n"
"    if(!confirm(playlistCover?'Replace the saved cover? Tracks stay unchanged.':'Remove the saved cover? Tracks stay unchanged.'))return;\n"
"    if(!beginWrite(false))return;\n"
"    playlistSaving=true;renderPlaylist();\n"
"    try{\n"
"        const p=new TextEncoder().encode(playlistOriginal.body),old=playlistOriginal.cover||new Blob([]),next=playlistCover||new Blob([]);\n"
"        const body=new Blob([p.length+'\\n'+old.size+'\\n',p,old,next],{type:'application/octet-stream'});\n"
"        const r=await fetch('/api/playlist-art?path='+playlistOriginal.target,{method:'PUT',headers:{'X-Server-Preview':'1'},body,redirect:'error'});\n"
"        const detail=await r.text();\n"
"        if(!r.ok){el('playlistStatus').textContent=r.status===409?'Playlist or cover changed. Reopen before retrying.':'Cover update failed ('+r.status+')';return}\n"
"        playlistOriginal.cover=playlistCover;playlistArtworkChanged=false;\n"
"        el('playlistStatus').textContent=(playlistCover?'Cover saved':'Cover removed')+(detail.includes('not confirmed')?' · durability not confirmed':' · tracks unchanged');\n"
"    }catch(e){el('playlistStatus').textContent=String(e.message||e)+' · Reopen before retrying'}\n"
"    finally{playlistSaving=false;endWrite();renderPlaylist()}\n"
"};\n"
"el('playlistClose').onclick=()=>{if(!playlistSaving&&!playlistLoading)playlistDialog.close()};\n"
"playlistDialog.addEventListener('cancel',e=>{if(playlistSaving||playlistLoading)e.preventDefault()});\n"
"el('playlistClear').onclick=()=>{if(!playlistSaving&&confirm('Clear this unsaved playlist draft?'))clearPlaylistDraft()};\n"
"el('playlistCoverRemove').onclick=()=>{if(!playlistSaving){clearPlaylistCover();playlistArtworkChanged=true;renderPlaylist();}};\n"
"async function preparePlaylistCover(read){\n"
"    if(playlistSaving||playlistLoading||playlistCoverBusy)return;\n"
"    const run=++playlistCoverRun;el('playlistCoverImage').closest('details').open=true;playlistCoverBusy=true;renderPlaylist();el('playlistStatus').textContent='Preparing image…';\n"
"    try{\n"
"        const blob=await coverBlob(await read());\n"
"        if(run!==playlistCoverRun)return;\n"
"        if(playlistCoverURL)URL.revokeObjectURL(playlistCoverURL);\n"
"        playlistCover=blob;playlistArtworkChanged=true;playlistCoverURL=URL.createObjectURL(blob);el('playlistCoverImage').src=playlistCoverURL;el('playlistCoverImage').hidden=false;el('playlistCoverRemove').hidden=false;el('playlistStatus').textContent='Cover ready';\n"
"    }catch(e){if(run===playlistCoverRun)el('playlistStatus').textContent=String(e.message||e)+' · Previous selection kept';}\n"
"    finally{if(run===playlistCoverRun){playlistCoverBusy=false;el('playlistCoverPick').value='';renderPlaylist();}}\n"
"}\n"
"el('playlistCoverPick').onchange=()=>{const file=el('playlistCoverPick').files[0];if(file)preparePlaylistCover(()=>file)};\n"
"el('playlistSave').onclick=async()=>{\n"
"    if(playlistSaving||playlistCoverBusy||!writeEnabled)return;\n"
"    let file;\n"
"    try{file=playlistFile(el('playlistName').value,playlistTracks)}catch(e){el('playlistStatus').textContent=String(e.message||e);return}\n"
"    if(!confirm('Save a new playlist'+(playlistCover?' and cover image':'')+' at the library root? Existing files and native playlists stay unchanged.'))return;\n"
"    if(!beginWrite(false))return;\n"
"    playlistSaving=true;renderPlaylist();el('playlistStatus').textContent='Saving…';\n"
"    try{\n"
"        el('playlistStatus').textContent='Checking track paths…';\n"
"        await playlistCheck(playlistTracks,listAlbum);\n"
"        const root=await listAlbum([]),occupied=new Set(root.map(e=>e.label.toLocaleLowerCase()));\n"
"        if(occupied.has(file.name.toLocaleLowerCase())||occupied.has(file.coverName.toLocaleLowerCase()))throw Error('Playlist or cover filename already exists. Choose a new name.');\n"
"        el('playlistStatus').textContent='Saving…';\n"
"        const r=await sendFile(new Blob([file.body],{type:'audio/x-mpegurl'}),enc(file.name));\n"
"        if(r.status!==201){el('playlistStatus').textContent=r.status===409?'Name already exists. Choose a new name.':'Save failed or uncertain ('+(r.status||'unknown')+'). Check the root before retrying.';return}\n"
"        if(r.detail.includes('not confirmed')){el('playlistStatus').textContent='Playlist saved; durability not confirmed. Cover not uploaded.';return}\n"
"        if(playlistCover){\n"
"            el('playlistStatus').textContent='Playlist saved; uploading cover…';\n"
"            const art=await sendFile(playlistCover,enc(file.coverName));\n"
"            if(art.status!==201||art.detail.includes('not confirmed')){el('playlistStatus').textContent='Playlist saved; cover upload failed or uncertain. Check the files before retrying.';return}\n"
"        }\n"
"        el('playlistStatus').textContent='Saved '+file.name+(playlistCover?' + cover':'')+' · import after Local return';\n"
"        playlistOriginal={name:el('playlistName').value.trim(),target:enc(file.name),body:file.body,cover:playlistCover};playlistArtworkChanged=false;await refreshSavedPlaylists();\n"
"    }catch(e){el('playlistStatus').textContent=String(e.message||e)+' · Check the draft and root before retrying.'}\n"
"    finally{playlistSaving=false;endWrite();renderPlaylist();}\n"
"};\n"
"\n"
PORTRAIT_SCRIPT
DOWNLOAD_RESUME_SCRIPT
"manageInfo().then(v=>{if(v&&v.view.startsWith('files/'))connect(true)});\n"
"</script></html>\n";
static int equal_token(const char *v) {
    if(strlen(v)!=7+SMN_CODE_LEN || strncmp(v,"Bearer ",7)) return 0;
    unsigned diff=0;
    for(size_t i=0;i<SMN_CODE_LEN;i++) diff|=(unsigned char)v[i+7]^(unsigned char)token[i];
    return diff==0;
}
static int hexval(unsigned char c) {
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
static int safe_byte(unsigned char c) {
    return c>=32 && c!=127 && c!='\\';
}
static int unreserved(unsigned char c) {
    return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~';
}
static size_t encode_name(char *out,const char *name) {
    static const char hex[]="0123456789ABCDEF";
    size_t n=0;
    for(const unsigned char *p=(const unsigned char*)name;*p;p++){
        if(unreserved(*p))out[n++]=(char)*p;
        else{out[n++]='%';out[n++]=hex[*p>>4];out[n++]=hex[*p&15];}
    }
    out[n]=0;return n;
}
static int decode_path(const char *in,char out[PATH_LIMIT+1]) {
    size_t n=0;
    for(;*in;in++){
        unsigned char ch=(unsigned char)*in;
        if(ch=='%'){
            if(!in[1]||!in[2])return -1;
            int a=hexval((unsigned char)in[1]),b=hexval((unsigned char)in[2]);
            if(a<0||b<0)return -1;
            ch=(unsigned char)(a*16+b);in+=2;
            /* Separators must be explicit; encoded slash cannot create a component. */
            if(ch=='/')return -1;
        }else if(ch!='/'&&!unreserved(ch))return -1;
        if(!safe_byte(ch)||n==PATH_LIMIT)return -1;
        out[n++]=(char)ch;
    }
    out[n]=0;
    if(!n)return 0;
    for(const char *p=out;;){
        const char *slash=strchr(p,'/');
        size_t len=slash?(size_t)(slash-p):strlen(p);
        if(!len||len>255||p[0]=='.')return -1;
        if(!slash)break;
        p=slash+1;
    }
    return 0;
}
/* Every component is opened relative to a held directory descriptor, never
 * via a concatenated absolute path. Refuse symlinks, other mounts and special files. */
static int open_path(char *path,int directory) {
    int parent=openat(rootfd,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(parent<0)return -1;
    if(!*path){if(directory)return parent;close(parent);return -1;}
    for(char *p=path;;){
        char *slash=strchr(p,'/');
        if(slash)*slash=0;
        int wantdir=slash!=NULL||directory;
        int flags=O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|(wantdir?O_DIRECTORY:0);
        /* Avoid opening known special files; fstat the opened fd again against races. */
        struct stat st;
        int ok=fstatat(parent,p,&st,AT_SYMLINK_NOFOLLOW)==0&&st.st_dev==rootdev&&
          (wantdir?S_ISDIR(st.st_mode):(S_ISREG(st.st_mode)&&st.st_nlink==1));
        int next=ok?openat(parent,p,flags):-1;
        if(slash)*slash='/';
        close(parent);
        if(next<0)return -1;
        if(fstat(next,&st)<0||st.st_dev!=rootdev||
           (wantdir?!S_ISDIR(st.st_mode):(!S_ISREG(st.st_mode)||st.st_nlink!=1))){close(next);return -1;}
        if(!slash)return next;
        parent=next;p=slash+1;
    }
}
static int visible(const char *name) {
    if(name[0]=='.'||strlen(name)>255)return 0;
    for(const unsigned char *p=(const unsigned char*)name;*p;p++)if(!safe_byte(*p))return 0;
    return 1;
}
static int page_position(char out[LIST_CURSOR],const struct stat *st,off_t pos){
    return snprintf(out,LIST_CURSOR,"%jx.%jx.%jx.%lx.%jx.%lx.%jx",
        (uintmax_t)st->st_dev,(uintmax_t)st->st_ino,(uintmax_t)st->st_mtim.tv_sec,
        st->st_mtim.tv_nsec,(uintmax_t)st->st_ctim.tv_sec,st->st_ctim.tv_nsec,(uintmax_t)pos);
}
/* telldir() returns long, which truncates Linux directory cookies on MIPS32.
 * readdir() provides the full cookie when built with 64-bit file offsets. */
static off_t parse_page_offset(const char *cursor){
    const char *offset=strrchr(cursor,'.');
    if(!offset||!offset[1]||strlen(cursor)>=LIST_CURSOR)return -1;
    char *end;
    errno=0;
    long long pos=strtoll(offset+1,&end,16);
    return pos<0||errno||*end?-1:(off_t)pos;
}
#define RESUME_LIST_BYTES 896
static int resume_list_entry(int parent,const char *entry,char out[RESUME_LIST_BYTES]);
static void list_dir(int fd,char *path,const char *after,int transfers,long long until) {
    int d=open_path(path,1);
    if(d<0){plain(fd,404,"Not Found","Folder unavailable\n",until);return;}
    DIR *dir=fdopendir(d);
    if(!dir){close(d);plain(fd,503,"Unavailable","Library unavailable\n",until);return;}
    char start[LIST_CURSOR],cursor[LIST_CURSOR];struct stat before,latest;
    char *out=NULL;off_t pos=0,next=0;size_t used=0;
    int status=503;const char *reason="Unavailable",*body="Cannot read folder\n";
    if(fstat(d,&before)<0)goto done;
    if(after){
        pos=parse_page_offset(after);
        if(pos<0){status=400;reason="Bad Request";body="Invalid folder cursor\n";goto done;}
        if(page_position(cursor,&before,pos)>=(int)sizeof cursor||strcmp(after,cursor))goto changed;
        if(lseek(d,pos,SEEK_SET)!=pos)goto done;
    }
    if(page_position(start,&before,0)>=(int)sizeof start)goto done;
    out=malloc(LIST_PAGE*(transfers?RESUME_LIST_BYTES:769)+LIST_CURSOR+4);
    if(!out)goto done;
    unsigned count=0,scanned=0;int eof=0;
    while(count<LIST_PAGE&&scanned<LIST_SCAN){
        if(stop||now_ms()>=until)goto done;
        errno=0;
        struct dirent *e=readdir(dir);
        if(!e){if(errno)goto done;eof=1;break;}
        scanned++;next=e->d_off;
        if(transfers){
            int n=resume_list_entry(d,e->d_name,out+used);
            if(n<0)goto done;
            if(n){used+=(size_t)n;count++;}
            continue;
        }
        if(!visible(e->d_name))continue;
        struct stat st;
        if(fstatat(d,e->d_name,&st,AT_SYMLINK_NOFOLLOW)<0){if(errno==ENOENT)goto changed;goto done;}
        if(st.st_dev!=rootdev)continue;
        if(!S_ISDIR(st.st_mode)&&(!S_ISREG(st.st_mode)||st.st_nlink!=1))continue;
        char encoded[766];size_t n=encode_name(encoded,e->d_name);
        out[used++]=S_ISDIR(st.st_mode)?'D':'F';out[used++]='\t';
        memcpy(out+used,encoded,n);used+=n;out[used++]='\n';
        count++;
    }
    if(!eof){
        if(next<0||next==pos||page_position(cursor,&before,next)>=(int)sizeof cursor)goto done;
        out[used++]='>';out[used++]='\t';
        size_t n=strlen(cursor);memcpy(out+used,cursor,n);used+=n;out[used++]='\n';
    }
    if(fstat(d,&latest)<0||page_position(cursor,&latest,0)>=(int)sizeof cursor)goto done;
    if(strcmp(start,cursor))goto changed;
    closedir(dir);
    reply(fd,200,"OK","text/plain; charset=utf-8",out,used,until);free(out);
    return;
changed:
    status=409;reason="Conflict";body="Folder changed; reload the first page\n";
done:
    closedir(dir);free(out);plain(fd,status,reason,body,until);
}
static unsigned long long range_number(const char **p) {
    unsigned long long value=0;
    for(;**p>='0'&&**p<='9';(*p)++){
        unsigned digit=(unsigned)(**p-'0');
        value=value>(UINT64_MAX-digit)/10?UINT64_MAX:value*10+digit;
    }
    return value;
}
/* Only single byte ranges. Ignore unsupported or malformed range fields. */
static int download_range(const char *p,long long size,long long *first,long long *last) {
    if(!p||strncasecmp(p,"bytes=",6))return 0;
    p+=6;
    int suffix=*p=='-';
    const char *start=p;
    unsigned long long lo=range_number(&p);
    if((!suffix&&p==start)||*p++!='-')return 0;
    start=p;
    unsigned long long hi=range_number(&p);
    int has_end=p!=start;
    while(*p==' '||*p=='\t')p++;
    if(*p||(suffix&&!has_end)||(!suffix&&has_end&&hi<lo))return 0;
    if(!size||(suffix&&!hi)||(!suffix&&lo>=(unsigned long long)size))return -1;
    if(suffix){
        *first=hi>=(unsigned long long)size?0:size-(long long)hi;
    }else{
        *first=(long long)lo;
        if(has_end&&hi<(unsigned long long)size)*last=(long long)hi;
    }
    return 1;
}
/* Strong within this exclusively owned server session. Never reuse a
 * validator across a restart or an admitted write (even on coarse FAT
 * timestamps). No extra full-file pass or secret token in HTTP headers. */
static int download_tag(char tag[256],const struct stat *st){
    int n=snprintf(tag,256,"\"%s-%jx-%jx-%jx-%jx-%jx-%lx-%jx-%lx\"",
        download_nonce,(uintmax_t)download_generation,(uintmax_t)st->st_dev,
        (uintmax_t)st->st_ino,(uintmax_t)st->st_size,
        (uintmax_t)st->st_mtim.tv_sec,st->st_mtim.tv_nsec,
        (uintmax_t)st->st_ctim.tv_sec,st->st_ctim.tv_nsec);
    return n>0&&n<256;
}
static long long download_deadline(long long end){
    long long until=now_ms()+DOWNLOAD_IDLE_MS;
    return until<end?until:end;
}
/* Two read-only streams share the single HTTP process. No fork/thread,
 * extra SD owner, or large file allocation. Writes cancel in-flight streams
 * before changing their representation; clients can retry validated ranges. */
#define DL_SLOTS 2
typedef struct {
    int used,fd,file,fast;
    long long left,until;
    size_t at,n;
    char tag[256],block[16384];
} download_stream;
static download_stream downloads[DL_SLOTS];
static int downloading(int fd){
    for(unsigned i=0;i<DL_SLOTS;i++)if(downloads[i].used&&downloads[i].fd==fd)return 1;
    return 0;
}
static void download_close(download_stream *d){
    if(!d->used)return;
    close(d->file);close(d->fd);d->used=0;
}
static void download_cancel_all(void){
    for(unsigned i=0;i<DL_SLOTS;i++)download_close(&downloads[i]);
}
static void download_step(download_stream *d,long long end){
    if(!d->used)return;
    if(stop||now_ms()>=d->until){download_close(d);return;}
    if(d->fast&&d->left>(long long)sizeof d->block){
        long long prefix=d->left-sizeof d->block;
        size_t want=prefix<65536?(size_t)prefix:65536;
        ssize_t n=sendfile(d->fd,d->file,NULL,want);
        if(n>0){d->left-=n;d->until=download_deadline(end);return;}
        if(n<0&&(errno==EAGAIN||errno==EINTR))return;
        if(n<0&&(errno==ENOSYS||errno==EINVAL||errno==EOPNOTSUPP))d->fast=0;
        else{download_close(d);return;}
    }
    if(d->at==d->n){
        size_t want=d->left<(long long)sizeof d->block?(size_t)d->left:sizeof d->block;
        ssize_t n=read(d->file,d->block,want);
        if(n<0&&errno==EINTR)return;
        if(n<=0){download_close(d);return;}
        d->at=0;d->n=(size_t)n;
        if(n==d->left){
            struct stat st;char tag[256];
            if(fstat(d->file,&st)<0||!download_tag(tag,&st)||strcmp(tag,d->tag)){download_close(d);return;}
        }
    }
    ssize_t n=send(d->fd,d->block+d->at,d->n-d->at,MSG_DONTWAIT);
    if(n<0&&(errno==EAGAIN||errno==EINTR))return;
    if(n<=0){download_close(d);return;}
    d->at+=(size_t)n;d->left-=n;d->until=download_deadline(end);
    if(!d->left)download_close(d);
}
static void download_file(int fd,char *path,const char *range,const char *if_range,int head,long long end) {
    long long until=head?end:download_deadline(end);
    int f=open_path(path,0);struct stat st;
    if(f<0||fstat(f,&st)<0||st.st_size<0){if(f>=0)close(f);plain_method(fd,head,404,"Not Found","File unavailable\n",until);return;}
    char tag[256];
    if(!download_tag(tag,&st)){close(f);plain_method(fd,head,503,"Unavailable","Cannot identify file\n",until);return;}
    long long size=(long long)st.st_size,first=0,last=size-1;
    int partial=download_range(head||(if_range&&strcmp(if_range,tag))?NULL:range,size,&first,&last);
    download_stream *slot=NULL;
    if(!head&&partial>=0&&size){
        for(unsigned i=0;i<DL_SLOTS;i++)if(!downloads[i].used){slot=&downloads[i];break;}
        if(!slot){close(f);plain(fd,503,"Unavailable","Two downloads active; retry shortly\n",until);return;}
        int flags=fcntl(fd,F_GETFL);
        if(flags<0||fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0){close(f);plain(fd,503,"Unavailable","Cannot configure download\n",until);return;}
    }
    char header[1700];
    if(partial<0){
        int n=snprintf(header,sizeof header,"HTTP/1.1 416 Range Not Satisfiable\r\n"
           "Content-Range: bytes */%lld\r\nContent-Length: 0\r\nETag: %s\r\n"
           "Connection: close\r\nCache-Control: no-store\r\n\r\n",size,tag);
        if(n>0&&(size_t)n<sizeof header)(void)send_all(fd,header,(size_t)n,until);
        close(f);return;
    }
    if(first&&lseek(f,(off_t)first,SEEK_SET)!=(off_t)first){
        close(f);plain_method(fd,head,500,"Internal Server Error","Cannot seek file\n",until);return;
    }
    const char *name=strrchr(path,'/');name=name?name+1:path;
    char encoded[766],content_range[112];encode_name(encoded,name);
    content_range[0]=0;
    if(partial)snprintf(content_range,sizeof content_range,"Content-Range: bytes %lld-%lld/%lld\r\n",first,last,size);
    long long left=last-first+1;
    int n=snprintf(header,sizeof header,"HTTP/1.1 %s\r\nContent-Type: application/octet-stream\r\n"
       "Content-Length: %lld\r\nAccept-Ranges: bytes\r\nETag: %s\r\n%s"
       "Content-Disposition: attachment; filename=\"download\"; filename*=UTF-8''%s\r\n"
       "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n\r\n",
       partial?"206 Partial Content":"200 OK",left,tag,content_range,encoded);
    if(n<=0||(size_t)n>=sizeof header||send_all(fd,header,(size_t)n,until)<0||head){close(f);return;}
    if(!slot){close(f);return;}
    slot->used=1;slot->fd=fd;slot->file=f;slot->fast=1;slot->left=left;
    slot->until=until;slot->at=slot->n=0;strcpy(slot->tag,tag);

}
static int cookie_ok(const char *v,int *present) {
    static const char name[]="diskos_preview=";
    int found=0,ok=0;
    while(*v){
        while(*v==' '||*v=='\t'||*v==';')v++;
        const char *end=strchr(v,';');size_t n=end?(size_t)(end-v):strlen(v);
        if(n>=sizeof name-1&&!memcmp(v,name,sizeof name-1)){
            found++;
            if(n==sizeof name-1+SMN_CODE_LEN){char b[8+SMN_CODE_LEN]="Bearer ";memcpy(b+7,v+sizeof name-1,SMN_CODE_LEN);b[7+SMN_CODE_LEN]=0;ok=equal_token(b);}
        }
        if(!end)break;
        v=end+1;
    }
    *present=found!=0;
    return found==1&&ok;
}
/* The six-character code is also accepted by direct API and cookie clients.
 * Gate all credential paths together; never let a correct guess bypass a
 * cooldown, and never let unrelated successful requests reset the counter. */
#define AUTH_WINDOW_MS 30000LL
#define AUTH_FAILURE_LIMIT 5
static long long auth_window_end,auth_blocked_until;
static unsigned auth_failures;
static int auth_attempt_allowed(int valid,long long now){
    if(now<0||now<auth_blocked_until)return 0;
    if(now>=auth_window_end){auth_window_end=now+AUTH_WINDOW_MS;auth_failures=0;}
    if(!valid&&++auth_failures>=AUTH_FAILURE_LIMIT)auth_blocked_until=now+AUTH_WINDOW_MS;
    return 1;
}
static void session_reply(int fd,int login,long long until){
    char h[512];int n=snprintf(h,sizeof h,"HTTP/1.1 204 No Content\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Set-Cookie: diskos_preview=%s; Path=/api; HttpOnly; SameSite=Strict%s\r\n\r\n",
        login?token:"",!login?"; Max-Age=0":(hotspot_until_exit||managed_navigation)?"":"; Max-Age=900");
    if(n>0&&(size_t)n<sizeof h)(void)send_all(fd,h,(size_t)n,until);
}
/* Only for a disposable, exclusively owned test directory. Never replace a destination.
 * Linux renameat2 is required; unsupported filesystems fail closed. */
static int rename_between(int from,const char *temp,int to,const char *name){
#ifdef SYS_renameat2
    return (int)syscall(SYS_renameat2,from,temp,to,name,1u);
#else
    (void)from;(void)temp;(void)to;(void)name;errno=ENOSYS;return -1;
#endif
}
static int parent_for(char *path,const char **name){
    char *slash=strrchr(path,'/');
    if(!slash){*name=path;return open_path("",1);}
    *slash=0;
    int dir=open_path(path,1);
    *slash='/';*name=slash+1;
    return dir;
}
static int write_all_file(int fd,const char *data,size_t len){
    while(len&&!stop){
        ssize_t n=write(fd,data,len);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)return -1;
        data+=n;len-=(size_t)n;
    }
    return len?-1:0;
}
static void created(int client,int dir,long long until){
    session_dirty=1;
    /* The name is already committed. A directory sync failure cannot be
     * reported as a clean rollback; report created, log the durability warning. */
    if(fsync(dir)<0){
        if(sd_write_test)sd_sync_failed=1;
        fprintf(stderr,"warning: directory fsync failed after commit: %s\n",strerror(errno));
        plain(client,201,"Created","Created; directory sync not confirmed\n",until);
    }else plain(client,201,"Created","Created\n",until);
}
static void mkdir_test(int client,char *path,long long until){
    const char *name;int dir=parent_for(path,&name);
    if(dir<0){plain(client,404,"Not Found","Parent unavailable\n",until);return;}
    if(!mutation_admitted()||now_ms()>=until){close(dir);return;}
    if(mkdirat(dir,name,0700)<0){
        if(errno==EEXIST)plain(client,409,"Conflict","Already exists\n",until);
        else plain(client,503,"Unavailable","Cannot create folder\n",until);
    }else created(client,dir,until);
    close(dir);
}
static void upload_test(int client,char *path,unsigned long long len,
                        const char *initial,size_t have,long long until){
    const char *name;int dir=parent_for(path,&name);struct stat st;
    if(dir<0){plain(client,404,"Not Found","Parent unavailable\n",until);return;}
    if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0){close(dir);plain(client,409,"Conflict","Already exists\n",until);return;}
    if(errno!=ENOENT){close(dir);plain(client,503,"Unavailable","Cannot check destination\n",until);return;}
    char temp[96];int f=-1;
    for(unsigned i=0;i<32;i++){
        snprintf(temp,sizeof temp,".diskos-upload-%ld-%u",(long)getpid(),++temp_sequence);
        f=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(f>=0||errno!=EEXIST)break;
    }
    if(f<0){close(dir);plain(client,503,"Unavailable","Cannot create temporary file\n",until);return;}
    int ok=write_all_file(f,initial,have)==0;
    unsigned long long left=len-have;
    char block[16384];
    while(ok&&left){
        if(!wait_fd(client,POLLIN,until)){ok=0;break;}
        size_t want=left<sizeof block?(size_t)left:sizeof block;
        ssize_t k=recv(client,block,want,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0||write_all_file(f,block,(size_t)k)<0){ok=0;break;}
        left-=(unsigned long long)k;
    }
    if(ok&&fsync(f)<0)ok=0;
    if(close(f)<0)ok=0;
    if(!mutation_admitted()||now_ms()>=until)ok=0;
    if(!ok){
        if(unlinkat(dir,temp,0)<0)perror("remove incomplete upload");
        close(dir);plain(client,503,"Unavailable","Upload not committed\n",until);return;
    }
    if(rename_between(dir,temp,dir,name)<0){
        int err=errno;
        if(unlinkat(dir,temp,0)<0)perror("remove uncommitted upload");
        close(dir);
        if(err==EEXIST)plain(client,409,"Conflict","Already exists\n",until);
        else if(err==ENOSYS||err==EINVAL||err==EOPNOTSUPP)
            plain(client,501,"Not Implemented","Safe no-replace rename unavailable\n",until);
        else plain(client,503,"Unavailable","Cannot commit upload\n",until);
        return;
    }
    created(client,dir,until);close(dir);
}
/* The proof assumes exclusive ownership of a disposable tree. Directory
 * descriptors constrain operations to the selected tree; no recursive deletes. */
static int safe_entry(int dir,const char *name,struct stat *st){
    return fstatat(dir,name,st,AT_SYMLINK_NOFOLLOW)==0&&st->st_dev==rootdev&&
        (S_ISDIR(st->st_mode)||(S_ISREG(st->st_mode)&&st->st_nlink==1));
}
static void mutation_error(int client,int e,long long until){
    if(e==EEXIST||e==ENOTEMPTY)plain(client,409,"Conflict","Destination exists or directory not empty\n",until);
    else if(e==ENOENT||e==ENOTDIR||e==ELOOP)plain(client,404,"Not Found","Entry unavailable\n",until);
    else if(e==ENOSYS||e==EOPNOTSUPP)plain(client,501,"Not Implemented","Safe operation unavailable\n",until);
    else if(e==EINVAL||e==EXDEV)plain(client,409,"Conflict","Invalid destination or unsupported filesystem operation\n",until);
    else plain(client,503,"Unavailable","File operation failed\n",until);
}
static int synced_result(int client,int a,int b,long long until){
    session_dirty=1;
    int ok=fsync(a)==0;
    if(b>=0&&fsync(b)<0)ok=0;
    if(!ok){if(sd_write_test)sd_sync_failed=1;fprintf(stderr,"warning: directory sync failed after mutation\n");}
    plain(client,200,"OK",ok?"Done\n":"Done; directory sync not confirmed\n",until);
    return ok;
}
static void move_test(int client,char *src,char *dst,long long until){
    const char *from,*to;int a=parent_for(src,&from),b=parent_for(dst,&to);struct stat st;
    if(a<0||b<0||!safe_entry(a,from,&st)){
        plain(client,404,"Not Found","Source or destination parent unavailable\n",until);goto done;
    }
    if(!mutation_admitted()||now_ms()>=until)goto done;
    if(!strcmp(src,dst)){plain(client,409,"Conflict","Same path\n",until);goto done;}
    if(rename_between(a,from,b,to)<0)mutation_error(client,errno,until);
    else synced_result(client,a,b,until);
done:
    if(a>=0)close(a);
    if(b>=0)close(b);
}
static void delete_test(int client,char *path,long long until){
    const char *name;int dir=parent_for(path,&name);struct stat st;
    if(dir<0||!safe_entry(dir,name,&st)){
        if(dir>=0)close(dir);
        plain(client,404,"Not Found","Entry unavailable\n",until);return;
    }
    if(mutation_admitted()&&now_ms()<until){
        if(unlinkat(dir,name,S_ISDIR(st.st_mode)?AT_REMOVEDIR:0)<0)mutation_error(client,errno,until);
        else synced_result(client,dir,-1,until);
    }
    close(dir);
}
#include "copy_tree.h"
static void copy_test(int client,char *src,char *dst,long long until){
    int f=open_path(src,0),folder=f<0;
    if(folder)f=open_path(src,1);
    const char *name;int dir=parent_for(dst,&name);
    int out=-1,committed=0,owns_temp=0,err=ENOENT;
    char temp[96];struct stat st;
    if(f<0||dir<0)goto done;
    size_t n=strlen(src);
    if(!strcmp(src,dst)||(folder&&!strncmp(src,dst,n)&&dst[n]=='/')){err=EINVAL;goto done;}
    if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)==0){err=EEXIST;goto done;}
    err=errno;if(err!=ENOENT)goto done;
    err=EIO;
    if(!mutation_admitted())goto done;
    for(unsigned i=0;i<32;i++){
        snprintf(temp,sizeof temp,".diskos-copy-%ld-%u",(long)getpid(),++temp_sequence);
        if(folder){
            if(mkdirat(dir,temp,0700)==0){
                owns_temp=1;
                out=openat(dir,temp,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);break;
            }
        }else{
            out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
            if(out>=0){owns_temp=1;break;}
        }
        if(errno!=EEXIST)break;
    }
    if(out<0){err=errno;goto done;}
    char block[16384];
    int ok=copy_tree(f,out,block,0,strlen(dst),until);
    if(!ok&&errno==EINVAL)err=EINVAL;
    if(close(out)<0)ok=0;
    out=-1;
    if(!ok||!mutation_admitted()||now_ms()>=until)goto done;
    if(rename_between(dir,temp,dir,name)<0){err=errno;goto done;}
    committed=1;created(client,dir,until);
done:
    if(out>=0)close(out);
    if(owns_temp&&!committed)copy_tree_remove(dir,temp,0);
    if(f>=0)close(f);
    if(dir>=0)close(dir);
    if(!committed)mutation_error(client,err,until);
}
static int parse_length(const char *v,unsigned long long *out){
    if(!*v)return -1;
    unsigned long long n=0;
    for(;*v;v++){
        if(*v<'0'||*v>'9')return -1;
        unsigned digit=(unsigned)(*v-'0');
        if(n>((unsigned long long)INT64_MAX-digit)/10)return -1;
        n=n*10+digit;
    }
    *out=n;return 0;
}
typedef struct {
    int dir;
    char path[PATH_LIMIT+1],name[256],temp[96];
    struct stat original;
} album_edit;
static album_edit *album_stage;

static int publish_metadata(int client,int dir,const char *temp,const char *name,
                            const struct stat *original,long long until){
    if(album_stage){
        int held=fcntl(dir,F_DUPFD_CLOEXEC,0);
        if(held<0){mutation_error(client,errno,until);return -1;}
        album_stage->dir=held;
        album_stage->original=*original;
        strcpy(album_stage->temp,temp);
        strcpy(album_stage->name,name);
        plain(client,200,"OK","Track staged\n",until);
        return 0;
    }
    if(renameat(dir,temp,dir,name)<0){mutation_error(client,errno,until);return -1;}
    synced_result(client,dir,-1,until);
    return 0;
}
/* Bounded summary batches reuse the exact individual tag parser and path guards.
 * The sink contains only successful, percent-encoded tag lines; errors carry status. */
#define SUMMARY_BATCH_MAX 8
#define SUMMARY_ITEM_MAX 65536u
typedef struct {char *body;size_t cap,used;int status;} tag_sink;
static void tag_reply(tag_sink *sink,int client,int status,const char *reason,const char *type,const char *body,size_t len,long long until){
    if(!sink){reply(client,status,reason,type,body,len,until);return;}
    sink->status=status;
    if(status==200){
        if(len>sink->cap){sink->status=503;return;}
        memcpy(sink->body,body,len);sink->used=len;
    }
}
static void tag_error(tag_sink *sink,int client,int status,const char *reason,const char *body,long long until){
    if(!sink){plain(client,status,reason,body,until);return;}
    sink->status=status;sink->used=0;
}
#include "../../ui/release_identity.h"
#include "flac_tags.h"
#include "flac_cover.h"
#include "mp3_tags.h"
#include "album_transaction.h"
#include "lrc_editor.h"
#include "playlist_editor.h"
#include "native_playlist_page.h"
#include "artist_portrait.h"
#include "resumable_upload.h"
static int random_hex(char out[33]);
#include "trash.h"
/* Exact fixed slot names only; no percent-decoding or arbitrary RAM paths. */
static int native_slot_route(const char *path){
    const char *prefixes[]={"/api/playlist?path=Native","/api/playlist-art?path=Native","/api/native-art-status?path=Native"};
    const char *suffix=NULL;for(unsigned i=0;i<3;i++){size_t n=strlen(prefixes[i]);if(!strncmp(path,prefixes[i],n)){suffix=path+n;break;}}
    if(!suffix)return 0;
    if(!strcmp(suffix,".m3u8"))return 1;
    for(unsigned i=2;i<=SP_NATIVE_SLOTS;i++){char expected[16];snprintf(expected,sizeof expected,"%u.m3u8",i);if(!strcmp(suffix,expected))return 1;}
    return 0;
}
/* GET /api/summaries?path=...&path=... (maximum eight paths).
 * Each response item starts with @<HTTP status> and a newline. Tag values
 * are already escaped, so an item cannot forge a delimiter. */
static void summary_batch(int client,char *args,long long until){
    char paths[SUMMARY_BATCH_MAX][PATH_LIMIT+1];unsigned count=0;
    for(char *p=args;;){
        char *next=strchr(p,'&');
        if(next){if(strncmp(next,"&path=",6)){plain(client,400,"Bad Request","Invalid summary batch\n",until);return;}*next=0;}
        if(count==SUMMARY_BATCH_MAX||decode_path(p,paths[count])<0||!*paths[count]){
            plain(client,400,"Bad Request","Invalid summary batch\n",until);return;
        }
        count++;if(!next)break;p=next+6;
    }
    size_t cap=SUMMARY_BATCH_MAX*(SUMMARY_ITEM_MAX+5u),used=0;
    char *out=malloc(cap);
    if(!out){plain(client,503,"Unavailable","Memory unavailable\n",until);return;}
    for(unsigned i=0;i<count;i++){
        if(stop||now_ms()>=until||(sd_library_read&&!sd_root_current())){
            free(out);plain(client,503,"Unavailable","Summary interrupted\n",until);return;
        }
        tag_sink sink={out+used+5,SUMMARY_ITEM_MAX,0,503};
        if(mp_ext(paths[i]))mp_get_to(client,paths[i],until,1,&sink);
        else ft_get_to(client,paths[i],until,1,&sink);
        unsigned code=(unsigned)sink.status;if(code<100||code>599)code=503;
        char marker[5]={'@',(char)('0'+code/100),(char)('0'+code/10%10),(char)('0'+code%10),'\n'};
        memcpy(out+used,marker,5);used+=5+sink.used;
    }
    reply(client,200,"OK","text/plain; charset=utf-8",out,used,until);free(out);
}
static void handle(int fd,long long end) {
    if(sd_write_test&&(!sd_root_current()||sd_sync_failed)){sd_sync_failed=1;stop=1;return;}
    char buf[LIMIT+1];size_t n=0;char *endhdr=NULL;
    long long until=now_ms()+5000;if(until>end)until=end;
    while(n<LIMIT && wait_fd(fd,POLLIN,until)){
        ssize_t k=recv(fd,buf+n,LIMIT-n,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0)return;
        n+=(size_t)k;buf[n]=0;
        if((endhdr=memmem(buf,n,"\r\n\r\n",4)))break;
    }
    if(!endhdr){plain(fd,400,"Bad Request","Invalid request\n",until);return;}
    if(memchr(buf,0,(size_t)(endhdr+4-buf))){plain(fd,400,"Bad Request","Invalid header\n",until);return;}
    const char *initial=endhdr+4;size_t have=(size_t)(buf+n-initial);
    char *line=strstr(buf,"\r\n");
    if(!line)return;
    *line=0;
    char method[12],path[4096],version[16],extra;
    if(sscanf(buf,"%11s %4095s %15s %c",method,path,version,&extra)!=3 || strcmp(version,"HTTP/1.1")){
        plain(fd,400,"Bad Request","Invalid request\n",until);return;}
    int head=!strcmp(method,"HEAD");
    int hosts=0,auths=0,hostok=0,authok=0,cookies=0,session=0,cookie_attempt=0,preview=0,previews=0,lengths=0;
    unsigned long long length=0;
    const char *range=NULL,*if_range_value=NULL;
    int ranges=0,if_range=0;
    const char *upload_id=NULL,*upload_size=NULL,*upload_at=NULL,*upload_match=NULL;
    for(char *p=line+2;p<endhdr;){
        char *next=strstr(p,"\r\n");if(!next)return;*next=0;
        char *colon=strchr(p,':');if(!colon){plain_method(fd,head,400,"Bad Request","Invalid header\n",until);return;}
        *colon=0;char *v=colon+1;while(*v==' '||*v=='\t')v++;
        if(!strcasecmp(p,"Host")){hosts++;hostok=!strcmp(v,authority);}
        if(!strcasecmp(p,"Authorization")){auths++;authok=equal_token(v);}
        if(!strcasecmp(p,"Cookie")){cookies++;session=cookie_ok(v,&cookie_attempt);}
        if(!strcasecmp(p,"X-Server-Preview")){previews++;preview=!strcmp(v,"1");}
        if(!strcasecmp(p,"Range")){ranges++;range=v;}
        if(!strcasecmp(p,"If-Range")){if_range++;if_range_value=v;}
        if(!strcasecmp(p,"X-Upload-ID")){if(upload_id)goto invalid_headers;upload_id=v;}
        if(!strcasecmp(p,"X-Upload-Size")){if(upload_size)goto invalid_headers;upload_size=v;}
        if(!strcasecmp(p,"X-Upload-Offset")){if(upload_at)goto invalid_headers;upload_at=v;}
        if(!strcasecmp(p,"If-Match")){if(upload_match)goto invalid_headers;upload_match=v;}
        if(!strcasecmp(p,"Content-Length")){lengths++;if(parse_length(v,&length)<0){plain_method(fd,head,400,"Bad Request","Invalid or oversized length\n",until);return;}}
        if(!strcasecmp(p,"Transfer-Encoding")||!strcasecmp(p,"Expect")){plain_method(fd,head,400,"Bad Request","Unsupported framing\n",until);return;}
        p=next+2;
    }
    if(hosts!=1||!hostok||auths>1||cookies>1||lengths>1||previews>1||ranges>1||if_range>1)goto invalid_headers;
    if((auths||cookie_attempt)&&!auth_attempt_allowed(auths?authok:session,now_ms())){
        plain_method(fd,head,429,"Too Many Requests","Too many incorrect access codes. Wait 30 seconds.\n",until);return;
    }
    if(sd_library_read&&!sd_root_current()){
        plain_method(fd,head,503,"Unavailable","SD ownership lost\n",until);
        sd_sync_failed=1;stop=1;return;
    }
    if(head){
        char decoded[PATH_LIMIT+1];
        if(native_test||strncmp(path,"/api/download?path=",19))
            plain_method(fd,1,native_test?404:405,native_test?"Not Found":"Method Not Allowed",
                         native_test?"Native playlist test only\n":"Read-only\n",until);
        else if(!(auths?authok:session))
            plain_method(fd,1,401,"Unauthorized","Access code required\n",until);
        else if(have||length||decode_path(path+19,decoded)<0||!*decoded)
            plain_method(fd,1,400,"Bad Request","Invalid path or request body\n",until);
        else download_file(fd,decoded,NULL,NULL,1,until);
        return;
    }
    if((auths?authok:session)&&strcmp(method,"GET")&&strcmp(path,"/api/session"))
        download_cancel_all();
    /* All admitted modifying requests invalidate previous download
     * validators, not just successful responses: mutations can be partial. */
    if(write_test&&preview&&(auths?authok:session)&&strcmp(method,"GET")&&
       strcmp(path,"/api/session")&&strcmp(path,"/api/logout")&&
       (strcmp(method,"POST")||strncmp(path,"/api/upload-resume?path=",24)))download_generation++;
    /* An authenticated navigation request ends this child. The UI owns all
     * player/SD transitions and commits native drafts after the child is reaped. */
    static const char switch_prefix[]="/api/manage-switch?view=";
    if(managed_navigation&&(!strcmp(path,"/api/manage-view")||!strncmp(path,switch_prefix,sizeof switch_prefix-1))){
        if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
        if(have||length){plain(fd,400,"Bad Request","Unexpected body\n",until);return;}
        if(!strcmp(path,"/api/manage-view")&&!strcmp(method,"GET")){
            char view[64],msg[110];smn_format(view,sizeof view,&managed_view);
            snprintf(msg,sizeof msg,"%s %s\n",view,download_nonce);plain(fd,200,"OK",msg,until);return;
        }
        smn_view next;
        if(strcmp(method,"POST")||!preview||strncmp(path,switch_prefix,sizeof switch_prefix-1)||
           !smn_parse(path+sizeof switch_prefix-1,&next)){
            plain(fd,400,"Bad Request","Invalid navigation request\n",until);return;
        }
        if(next.mode==SMN_FILES&&managed_view.mode==SMN_FILES){
            plain(fd,409,"Conflict","Already in this view\n",until);return;
        }
        if(!mutation_admitted()||!smn_send(&next)){plain(fd,503,"Unavailable","Navigation unavailable\n",until);return;}
        plain(fd,202,"Accepted","Switch requested\n",until);stop=1;return;
    }
    /* Dedicated native proof serves fixed RAM drafts, never generic files. */
    if(native_test&&strcmp(path,"/")&&strcmp(path,"/api/session")&&strcmp(path,"/api/logout")&&
       !native_slot_route(path)&&
       strcmp(path,"/api/native-index")&&strcmp(path,"/api/native-catalog")){
        plain(fd,404,"Not Found","Native playlist test only\n",until);return;
    }
    static const char portrait_prefix[]="/api/artist-portrait?artist=";
    if(!strncmp(path,portrait_prefix,sizeof portrait_prefix-1)){
        char artist[256];
        if(!sd_library_write){plain(fd,403,"Forbidden","SD management required\n",until);return;}
        if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
        if(!portrait_key(path+sizeof portrait_prefix-1,artist)||have>length){
            plain(fd,400,"Bad Request","Invalid artist\n",until);return;
        }
        if(!strcmp(method,"GET")&&!length&&!have){portrait_get(fd,artist,until);return;}
        if(strcmp(method,"PUT")||!preview||lengths!=1||length>PORTRAIT_MAX+PORTRAIT_NOTE+2){
            plain(fd,400,"Bad Request","Invalid portrait request\n",until);return;
        }
        until=now_ms()+30000;if(until>end)until=end;
        fc_receive(fd,artist,length,initial,have,until,portrait_save);return;
    }
    if(!strncmp(path,"/api/upload-resume?path=",24)){
        if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
        if(!write_test||!preview){plain(fd,403,"Forbidden","Write guard required\n",until);return;}
        unsigned long long total=0,offset=0;
        int append=!strcmp(method,"PUT"),verify=!strcmp(method,"POST");
        char decoded[PATH_LIMIT+1];
        if((!append&&!verify&&strcmp(method,"GET")&&strcmp(method,"DELETE"))||!upload_id_ok(upload_id)||
           !upload_number(upload_size,&total)||have>length||(!verify&&upload_match)||
           (append||verify?lengths!=1||!upload_number(upload_at,&offset)||offset>total||length>total-offset||
                   length>RESUME_CHUNK||(!length&&total&&(verify||offset!=total)):length||upload_at)||
           decode_path(path+24,decoded)<0||!*decoded){
            plain(fd,400,"Bad Request","Invalid upload request\n",until);return;
        }
        until=now_ms()+60000;if(until>end)until=end;
        if(verify)upload_verify(fd,decoded,upload_id,upload_match,total,offset,length,initial,have,until);
        else upload_resume(fd,decoded,method,upload_id,total,offset,length,initial,have,until);
        return;
    }
    if(!strncmp(path,"/api/transfers?path=",20)){
        if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
        if(!write_test||!preview){plain(fd,403,"Forbidden","Write guard required\n",until);return;}
        char decoded[PATH_LIMIT+1],*arg=path+20,*extra=strchr(arg,'&');
        const char *after=NULL,*discard=NULL;
        if(extra){
            *extra++=0;
            if(!strncmp(extra,"after=",6))after=extra+6;
            else if(!strncmp(extra,"discard=",8))discard=extra+8;
            else goto invalid_transfer;
        }
        if(have||length||decode_path(arg,decoded)<0)goto invalid_transfer;
        if(!strcmp(method,"GET")&&!discard){
            list_dir(fd,decoded,after,1,until);return;
        }
        if(!strcmp(method,"POST")&&!after&&upload_id_ok(discard)){
            resume_discard(fd,decoded,discard,until);return;
        }
invalid_transfer:
        plain(fd,400,"Bad Request","Invalid transfer inventory request\n",until);return;
    }
    if(!strncmp(path,"/api/trash",10)){
        if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
        if(!write_test||!preview){plain(fd,403,"Forbidden","Write guard required\n",until);return;}
        if(have||length)goto invalid_trash;
        if(!strcmp(method,"GET")&&(!strcmp(path,"/api/trash")||!strncmp(path,"/api/trash?after=",17))){
            trash_list(fd,path[10]?path+17:NULL,until);return;
        }
        if(!strcmp(method,"POST")&&!strncmp(path,"/api/trash?path=",16)){
            char decoded[PATH_LIMIT+1];
            if(decode_path(path+16,decoded)<0||!*decoded)goto invalid_trash;
            trash_move(fd,decoded,path+16,until);return;
        }
        if(!strcmp(method,"POST")&&!strncmp(path,"/api/trash?restore=",19)&&upload_id_ok(path+19)){
            trash_restore(fd,path+19,until);return;
        }
        if(!strcmp(method,"POST")&&!strncmp(path,"/api/trash?purge=",17)&&upload_id_ok(path+17)){
            until=now_ms()+60000;if(until>end)until=end;
            trash_purge(fd,path+17,until);return;
        }
invalid_trash:
        plain(fd,400,"Bad Request","Invalid trash request\n",until);return;
    }
    int album_cover=!strcmp(path,"/api/album-cover");
    if(album_cover||!strcmp(path,"/api/album-tags")){
        if(strcmp(method,"PUT")||lengths!=1||have>length){
            plain(fd,400,"Bad Request","Invalid album request\n",until);return;
        }
        if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
        if(!write_test||!preview){plain(fd,403,"Forbidden","Write guard required\n",until);return;}
        until=now_ms()+UPLOAD_LIMIT_MS;if(until>end)until=end;
        album_receive(fd,album_cover,length,initial,have,until);return;
    }
    int is_upload=!strcmp(method,"PUT")&&!strncmp(path,"/api/upload?path=",17);
    int is_mkdir=!strcmp(method,"POST")&&!strncmp(path,"/api/mkdir?path=",16);
    int is_move=!strcmp(method,"POST")&&!strncmp(path,"/api/move?path=",15);
    int is_copy=!strcmp(method,"POST")&&!strncmp(path,"/api/copy?path=",15);
    int is_delete=!strcmp(method,"POST")&&!strncmp(path,"/api/delete?path=",17);
    int is_tags=!strcmp(method,"PUT")&&!strncmp(path,"/api/tags?path=",15);
    int is_cover=!strcmp(method,"PUT")&&!strncmp(path,"/api/cover?path=",16);
    int is_lrc=!strcmp(method,"PUT")&&!strncmp(path,"/api/lrc?path=",14);
    int is_pl=!strcmp(method,"PUT")&&!strncmp(path,"/api/playlist?path=",19);
    int is_plart=!strcmp(method,"PUT")&&!strncmp(path,"/api/playlist-art?path=",23);
    if(have>length||(!(is_upload||is_tags||is_cover||is_lrc||is_pl||is_plart)&&length!=0)||((is_upload||is_tags||is_cover||is_lrc||is_pl||is_plart)&&lengths!=1)){
        plain(fd,400,"Bad Request","Unexpected body\n",until);return;
    }
    if(is_upload||is_mkdir||is_move||is_copy||is_delete||is_tags||is_cover||is_lrc||is_pl||is_plart){
        if(!write_test){plain(fd,403,"Forbidden","Write test disabled\n",until);return;}
        if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
        if(!preview){plain(fd,403,"Forbidden","Write guard required\n",until);return;}
        char decoded[PATH_LIMIT+1],dest[PATH_LIMIT+1];
        char *arg=path+(is_plart?23:is_pl?19:is_lrc?14:is_upload||is_delete?17:is_mkdir||is_cover?16:15);
        if(is_move||is_copy){
            char *sep=strstr(arg,"&to=");
            if(!sep||decode_path(sep+4,dest)<0||!*dest){
                plain(fd,400,"Bad Request","Invalid destination\n",until);return;
            }
            *sep=0;
        }
        if(decode_path(arg,decoded)<0||!*decoded){
            plain(fd,400,"Bad Request","Invalid path\n",until);return;
        }
        if(is_upload){until=now_ms()+UPLOAD_LIMIT_MS;if(until>end)until=end;upload_test(fd,decoded,length,initial,have,until);}
        else if(is_tags){until=now_ms()+UPLOAD_LIMIT_MS;if(until>end)until=end;ft_receive(fd,decoded,length,initial,have,until,mp_ext(decoded)?mp_save:ft_save);}
        else if(is_cover){until=now_ms()+UPLOAD_LIMIT_MS;if(until>end)until=end;fc_receive(fd,decoded,length,initial,have,until,mp_ext(decoded)?mp_art_save:fc_save);}
        else if(is_lrc){until=now_ms()+30000;if(until>end)until=end;lr_save(fd,decoded,length,initial,have,until);}
        else if(is_pl){until=now_ms()+30000;if(until>end)until=end;pl_save(fd,decoded,length,initial,have,until);}
        else if(is_plart){if(native_test&&!pl_native_art_allowed(decoded)){plain(fd,403,"Forbidden","Native cover locked\n",until);return;}until=now_ms()+30000;if(until>end)until=end;pl_art_save(fd,decoded,length,initial,have,until);}
        else if(is_move)move_test(fd,decoded,dest,until);
        else if(is_copy){until=now_ms()+UPLOAD_LIMIT_MS;if(until>end)until=end;copy_test(fd,decoded,dest,until);}
        else if(is_delete)delete_test(fd,decoded,until);
        else mkdir_test(fd,decoded,until);
        return;
    }
    if(!strcmp(method,"POST")&&!strcmp(path,"/api/session")){
        if(auths==1&&authok)session_reply(fd,1,until);
        else plain(fd,401,"Unauthorized","Access code required\n",until);
        return;
    }
    if(!strcmp(method,"POST")&&!strcmp(path,"/api/logout")&&preview){session_reply(fd,0,until);return;}
    if(strcmp(method,"GET")){plain(fd,405,"Method Not Allowed","Read-only\n",until);return;}
    if(!strcmp(path,"/")){reply(fd,200,"OK","text/html; charset=utf-8",native_test?native_page:page,native_test?sizeof native_page-1:sizeof page-1,until);return;}
    if(!(auths?authok:session)){plain(fd,401,"Unauthorized","Access code required\n",until);return;}
    if(native_test&&!strncmp(path,"/api/native-art-status?path=",28)){
        char *slot=path+28;int f=open_path(slot,0);
        if(f<0){plain(fd,404,"Not Found","No staged playlist\n",until);return;}close(f);
        plain(fd,200,"OK",pl_native_art_allowed(slot)?(pl_native_marker(slot,".jpeg-art")?"editable-jpeg\n":"editable\n"):"locked\n",until);return;
    }
    if(native_test&&(!strcmp(path,"/api/native-index")||!strcmp(path,"/api/native-catalog"))){
        char name[32];strcpy(name,!strcmp(path,"/api/native-index")?"NativeIndex.txt":"NativeCatalog.txt");
        int f=open_path(name,0);struct stat st;unsigned char *data=NULL;
        if(f<0||fstat(f,&st)<0||st.st_size<0||st.st_size>SP_NATIVE_CATALOG_BYTES)goto native_invalid;
        size_t sz=(size_t)st.st_size;data=malloc(sz?sz:1);
        if(!data||ft_read(f,data,sz,0)<0||!ft_utf8(data,sz))goto native_invalid;
        reply(fd,200,"OK","text/plain; charset=utf-8",(const char*)data,sz,until);
        free(data);close(f);return;
native_invalid:
        free(data);if(f>=0)close(f);
        plain(fd,422,"Unprocessable Content","Native snapshot unavailable\n",until);return;
    }
    if(!strcmp(path,"/api/capabilities")){plain(fd,200,"OK",sd_library_write?"sd-library-write\n":sd_write_test?"sd-write-test\n":write_test?"write-test\n":"read-only\n",until);return;}
    if(!strcmp(path,"/api/library-revision")){
        char value[80];snprintf(value,sizeof value,"%s-%llu\n",download_nonce,(unsigned long long)download_generation);
        plain(fd,200,"OK",value,until);return;
    }
    if(!strcmp(path,"/api/storage")){
        struct statvfs v;char msg[128];
        if(fstatvfs(rootfd,&v)<0||!v.f_frsize||!v.f_blocks||v.f_bfree>v.f_blocks||v.f_blocks>UINT64_MAX/v.f_frsize){plain(fd,503,"Unavailable","Storage unavailable\n",until);return;}
        unsigned long long total=(unsigned long long)v.f_blocks*v.f_frsize,used=(unsigned long long)(v.f_blocks-v.f_bfree)*v.f_frsize;
        snprintf(msg,sizeof msg,"%llu\t%llu\n",used,total);plain(fd,200,"OK",msg,until);return;
    }
    if(!strncmp(path,"/api/summaries?path=",20)){summary_batch(fd,path+20,until);return;}
    char decoded[PATH_LIMIT+1];const char *arg=NULL,*after=NULL;int download=0,tags=0,cover=0,art=0,lrc=0,summary=0,pl=0,plart=0;
    if(!strcmp(path,"/api/files"))arg="";
    else if(!strncmp(path,"/api/files?path=",16)){
        char *cursor=strstr(path+16,"&after=");
        if(cursor){*cursor=0;after=cursor+7;}
        arg=path+16;
    }
    else if(!strncmp(path,"/api/download?path=",19)){arg=path+19;download=1;}
    else if(!strncmp(path,"/api/tags?path=",15)){arg=path+15;tags=1;}
    else if(!strncmp(path,"/api/summary?path=",18)){arg=path+18;tags=1;summary=1;}
    else if(!strncmp(path,"/api/cover?path=",16)){arg=path+16;cover=1;}
    else if(!strncmp(path,"/api/art?path=",14)){arg=path+14;art=1;}
    else if(!strncmp(path,"/api/lrc?path=",14)){arg=path+14;lrc=1;}
    else if(!strncmp(path,"/api/playlist?path=",19)){arg=path+19;pl=1;}
    else if(!strncmp(path,"/api/playlist-art?path=",23)){arg=path+23;plart=1;}
    if(!arg){plain(fd,404,"Not Found","Not found\n",until);return;}
    if(decode_path(arg,decoded)<0||((download||tags||cover||art||lrc||pl||plart)&&!*decoded)){plain(fd,400,"Bad Request","Invalid path\n",until);return;}
    if(download)download_file(fd,decoded,range,if_range_value,0,end);
    else if(tags){if(mp_ext(decoded))mp_get(fd,decoded,until,summary);else ft_get(fd,decoded,until,summary);}
    else if(cover){if(mp_ext(decoded))mp_art_get(fd,decoded,until,0);else fc_get(fd,decoded,until);}
    else if(art){if(mp_ext(decoded))mp_art_get(fd,decoded,until,1);else fc_preview(fd,decoded,until);}
    else if(lrc)lr_get(fd,decoded,until);
    else if(pl||plart)pl_get(fd,decoded,until,plart);
    else list_dir(fd,decoded,after,0,until);
    return;
invalid_headers:
    plain_method(fd,head,400,"Bad Request","Invalid host or headers\n",until);
}
/* Send FIN after the response, then briefly drain pending request data.
 * Closing with unread TCP data can reset a valid rejection response. Bounds
 * prevent an unauthorized sender from keeping the single worker occupied. */
static void finish_connection(int fd,long long end){
    (void)shutdown(fd,SHUT_WR);
    long long until=now_ms()+150;if(until>end)until=end;
    char b[2048];size_t drained=0;
    while(drained<32768&&wait_fd(fd,POLLIN,until)){
        ssize_t n=recv(fd,b,sizeof b,MSG_DONTWAIT);
        if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(n<=0)break;
        drained+=(size_t)n;
    }
}
static int random_bytes(unsigned char *bytes,size_t size) {
    int fd=open("/dev/urandom",O_RDONLY|O_CLOEXEC);
    if(fd<0)return -1;
    size_t n=0;while(n<size){ssize_t k=read(fd,bytes+n,size-n);if(k<0&&errno==EINTR)continue;if(k<=0){close(fd);return -1;}n+=(size_t)k;}
    close(fd);return 0;
}
static int random_hex(char out[33]) {
    unsigned char bytes[16];if(random_bytes(bytes,sizeof bytes)<0)return -1;
    for(size_t i=0;i<sizeof bytes;i++)snprintf(out+i*2,3,"%02x",(unsigned)bytes[i]);
    return 0;
}
static int random_access_code(char out[SMN_CODE_LEN+1]) {
    unsigned char bytes[SMN_CODE_LEN];
    if(random_bytes(bytes,sizeof bytes)<0)return -1;
    for(size_t i=0;i<sizeof bytes;i++)out[i]=SMN_CODE_ALPHABET[bytes[i]&31u];
    out[SMN_CODE_LEN]=0;return 0;
}
int main(int argc,char **argv) {
    hotspot_until_exit=argc==6&&!strcmp(argv[5],"--hotspot-until-exit")&&
        (!strcmp(argv[4],"--write-test")||!strcmp(argv[4],"--sd-library-read")||!strcmp(argv[4],"--sd-library-write")||!strcmp(argv[4],"--managed-files")||!strcmp(argv[4],"--managed-native"));
    int recovery_only=argc==5&&!strcmp(argv[4],"--sd-recover-only");
    sd_library_read=(argc==5||hotspot_until_exit)&&!strcmp(argv[4],"--sd-library-read");
    int managed_native=(argc==5||hotspot_until_exit)&&!strcmp(argv[4],"--managed-native");
    int managed_files=(argc==5||hotspot_until_exit)&&!strcmp(argv[4],"--managed-files");
    managed_navigation=managed_native||managed_files;
    sd_library_write=managed_files||recovery_only||((argc==5||hotspot_until_exit)&&!strcmp(argv[4],"--sd-library-write"));
    if(!managed_navigation&&!hotspot_until_exit&&!sd_library_read&&!sd_library_write&&argc!=4&&(argc!=5||(strcmp(argv[4],"--write-test")&&strcmp(argv[4],"--native-playlist-test")&&strcmp(argv[4],"--sd-write-test")))){
        fprintf(stderr,"usage: %s PRIVATE_IPV4 PORT TEST_MUSIC_DIRECTORY [--write-test [--hotspot-until-exit]]\n",argv[0]);return 2;
    }
    write_test=argc>=5&&!sd_library_read;native_test=managed_native||(argc==5&&!strcmp(argv[4],"--native-playlist-test"));
    sd_write_test=sd_library_write||(argc==5&&!strcmp(argv[4],"--sd-write-test"));
    if(sd_write_test&&!sd_library_write&&strcmp(argv[3],"/tmp/sdcard/diskos-server-test"))return 2;
    if((sd_library_read||sd_library_write)&&strcmp(argv[3],"/tmp/sdcard"))return 2;
    const char *reconnect=NULL;
    if(managed_navigation){
        int dir=smn_dir();if(dir<0)return 2;close(dir);
        const char *view=getenv("DISKOS_MANAGE_VIEW");
        if(!smn_parse(view,&managed_view)||managed_view.mode!=(managed_native?SMN_NATIVE:SMN_FILES))return 2;
        if(managed_native&&strcmp(argv[3],SMN_BASE "/music/.native"))return 2;
        reconnect=getenv("DISKOS_MANAGE_CODE");
        if(reconnect&&!smn_code_ok(reconnect))return 2;
    }
    struct sockaddr_in addr={0};addr.sin_family=AF_INET;
    char *tail;errno=0;long port=strtol(argv[2],&tail,10);
    if(errno||*tail||port<1024||port>65535||inet_pton(AF_INET,argv[1],&addr.sin_addr)!=1)return 2;
    unsigned a=ntohl(addr.sin_addr.s_addr);
    if(!((a>>24)==10||(a>>24)==127||(a>>20)==0xac1||(a>>16)==0xc0a8)){fprintf(stderr,"Private IPv4 or loopback required\n");return 2;}
    addr.sin_port=htons((unsigned short)port);
    snprintf(authority,sizeof authority,"%s:%ld",argv[1],port);
    rootfd=open(argv[3],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    struct stat rootst;
    if(rootfd<0||fstat(rootfd,&rootst)<0||(!reconnect&&random_access_code(token)<0)||random_hex(download_nonce)<0){perror("initialization");if(rootfd>=0)close(rootfd);return 1;}
    if(reconnect)memcpy(token,reconnect,sizeof token);
    rootdev=rootst.st_dev;
    if((sd_write_test||sd_library_read)&&!sd_root_current()){fprintf(stderr,"SD access refused: root/ownership marker mismatch\n");close(rootfd);return 1;}
    signal(SIGPIPE,SIG_IGN);signal(SIGINT,stopped);signal(SIGTERM,stopped);
    if(write_test)fprintf(stderr,"%s\n",sd_library_write?"SD library management active; player locked":"Write test active; disposable directory only");
    if(write_test&&!native_test&&album_recover_startup()<0){
        fprintf(stderr,"Album journal recovery failed; server refused\n");close(rootfd);return 1;
    }
    if(recovery_only){close(rootfd);return 0;}
    int server=socket(AF_INET,SOCK_STREAM,0);
    if(server<0){perror("socket");close(rootfd);return 1;}
    int yes=1;(void)setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
    if(bind(server,(struct sockaddr*)&addr,sizeof addr)<0||listen(server,4)<0){perror("listen");close(server);close(rootfd);return 1;}
    long long start=now_ms();if(start<0){close(server);close(rootfd);return 1;}
    long long end=hotspot_until_exit?LLONG_MAX:start+15*60*1000LL;
    printf("URL http://%s/\nCODE %s\n",authority,token);fflush(stdout);
    int loop_failed=0;
    while(!stop){
        struct pollfd pf[1+DL_SLOTS]={{server,POLLIN,0}};
        int active=0;long long now=now_ms(),deadline=end;
        if(now<0){loop_failed=1;break;}
        if(now>=end)break;
        for(unsigned i=0;i<DL_SLOTS;i++){
            download_stream *d=&downloads[i];
            if(d->used&&now>=d->until)download_close(d);
            pf[i+1]=(struct pollfd){d->used?d->fd:-1,POLLOUT,0};
            if(d->used){active=1;if(d->until<deadline)deadline=d->until;}
        }
        int listen_ready=0;
        if(!active){int rc=wait_listener(server,end);if(rc<=0){loop_failed=rc<0;break;}listen_ready=1;}
        else{
            long long ms=deadline-now;
            int rc=poll(pf,1+DL_SLOTS,ms>1000?1000:ms>0?(int)ms:0);
            if(rc<0){if(errno==EINTR)continue;loop_failed=1;break;}
            if(pf[0].revents&(POLLERR|POLLHUP|POLLNVAL)){loop_failed=1;break;}
            if((sd_write_test||sd_library_read)&&!sd_root_current()){sd_sync_failed=1;break;}
            for(unsigned i=0;i<DL_SLOTS;i++)if(downloads[i].used&&pf[i+1].revents){
                if(pf[i+1].revents&POLLOUT)download_step(&downloads[i],end);
                else download_close(&downloads[i]);
            }
            listen_ready=!!(pf[0].revents&POLLIN);
        }
        if(!listen_ready||stop)continue;
        int fd=accept(server,NULL,NULL);
        if(fd<0){if(errno==EINTR)continue;download_cancel_all();close(server);close(rootfd);return 1;}
        handle(fd,end);
        if(!downloading(fd)){finish_connection(fd,end);close(fd);}
    }
    download_cancel_all();
    if((sd_write_test||sd_library_read)&&!sd_root_current())sd_sync_failed=1;
    close(server);close(rootfd);return loop_failed||native_sync_failed||sd_sync_failed?1:session_dirty?10:0;
}

