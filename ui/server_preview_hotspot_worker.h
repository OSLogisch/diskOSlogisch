/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Private mailbox to the AP supervisor. No extra process or SD handles in UI. */
static int sp_hotspot_held(void){
    struct stat st;return lstat(SH_FENCE,&st)==0||errno!=ENOENT;
}
static int sp_hotspot_read(const char *name,char *buf,size_t cap){
    char path[128];snprintf(path,sizeof path,SH_BASE "/%s",name);
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return 0;
    struct stat st;ssize_t n=-1;
    if(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&(st.st_mode&0777)==0600&&st.st_nlink==1&&st.st_size>0&&(uint64_t)st.st_size<cap)
        n=read(fd,buf,cap-1);
    close(fd);if(n<=0)return 0;buf[n]=0;return 1;
}
static int sp_hotspot_send(const char *name,const char *value){
    char path[128],tmp[128];
    snprintf(path,sizeof path,SH_BASE "/%s",name);
    snprintf(tmp,sizeof tmp,SH_BASE "/%s.ui",name);
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0)return 0;
    size_t len=strlen(value);ssize_t n;do{n=write(fd,value,len);}while(n<0&&errno==EINTR);
    int ok=n==(ssize_t)len;if(close(fd)<0)ok=0;
    if(ok&&rename(tmp,path)==0)return 1;
    unlink(tmp);return 0;
}
static int sp_worker_live(void){
    return sp_hotspot_managed?(sp.state==SP_STARTING||sp.state==SP_RUNNING||sp.state==SP_STOPPING):sp.pid>0;
}
static int sp_worker_start(const char *root,uint32_t now,enum sp_access access,const char *code,unsigned lp,unsigned tp){
    if(!sp_hotspot_managed)return sp_start_session(&sp,SP_BINARY,root,sp_ip,now,access,code,lp,tp);
    if(!sp_hotspot_network||sp_worker_live()||(access!=SP_MANAGED_FILES&&access!=SP_MANAGED_NATIVE))return -1;
    smn_view view={access==SP_MANAGED_NATIVE?SMN_NATIVE:SMN_FILES,lp,tp};char request[64];
    sp_init(&sp);
    if(!smn_format(request,sizeof request,&view)||!sp_hotspot_send("worker.request",request)){sp.state=SP_FAILED;return -1;}
    sp.state=SP_STARTING;sp.since=now;sp.drain_writes=access==SP_MANAGED_FILES;
    return 0;
}
static void sp_worker_stop(uint32_t now){
    if(!sp_hotspot_managed){sp_stop(&sp,now);return;}
    if(!sp_worker_live()||sp.state==SP_STOPPING)return;
    if(sp_hotspot_send("worker.stop","stop\n")){
        sp.requested_stop=1;sp.state=SP_STOPPING;sp.since=now;sp_clear_secrets(&sp);
    }
}
static void sp_worker_tick(uint32_t now){
    if(!sp_hotspot_managed){sp_tick(&sp,now,sp_ip);return;}
    if(!sp_worker_live())return;
    char result[16]={0};
    if(sp_hotspot_read("worker.result",result,sizeof result)){
        int clean=(!strcmp(result,"0\n")||!strcmp(result,"10\n"))&&(sp.state!=SP_STARTING||smn_code_ok(sp_managed_code))&&!sp.start_failed;
        if(unlink(SH_BASE "/worker.result")<0)clean=0;
        sp.changed=clean&&!strcmp(result,"10\n");sp.state=clean?SP_IDLE:SP_FAILED;sp_clear_secrets(&sp);
        return;
    }
    if(sp.state!=SP_STARTING)return;
    char ready[128]={0};
    const char prefix[]="URL http://192.168.4.1:8080/\nCODE ";
    if(sp_hotspot_read("http.private",ready,sizeof ready)&&!strncmp(ready,prefix,sizeof prefix-1)){
        char *code=ready+sizeof prefix-1;char *nl=strchr(code,'\n');
        if(nl&&nl[1]==0){
            *nl=0;
            if(smn_code_ok(code)&&(!sp_managed_code[0]||!strcmp(code,sp_managed_code))){
                memcpy(sp.code,code,33);snprintf(sp.url,sizeof sp.url,"http://192.168.4.1:8080/");
                sp.state=SP_RUNNING;
            }
        }
    }
    memset(ready,0,sizeof ready);
    if(sp.state==SP_STARTING&&(uint32_t)(now-sp.since)>(sp.drain_writes?125000u:15000u)){
        sp.start_failed=1;sp_worker_stop(now);
    }
}
