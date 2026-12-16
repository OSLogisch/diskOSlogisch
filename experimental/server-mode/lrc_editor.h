/* SPDX-License-Identifier: GPL-3.0-or-later */
#define LR_MAX (128u*1024u)
static int lr_path(char *song,char out[PATH_LIMIT+1]){
    size_t ext=ft_extension(song)?5:mp_ext(song)?4:0;if(!ext)return -1;
    int fd=open_path(song,0);
    if(fd<0)return -1;
    close(fd);size_t n=strlen(song);if(n-ext+4>PATH_LIMIT)return -1;
    memcpy(out,song,n-ext);memcpy(out+n-ext,".lrc",5);return 0;
}
static void lr_get(int client,char *song,long long until){
    char path[PATH_LIMIT+1];if(lr_path(song,path)<0){plain(client,404,"Not Found","Song unavailable\n",until);return;}
    int fd=open_path(path,0);struct stat st;
    if(fd<0){
        const char *name;int dir=parent_for(path,&name);
        int absent=dir>=0&&fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)<0&&errno==ENOENT;
        if(dir>=0)close(dir);
        plain(client,absent?404:422,absent?"Not Found":"Unprocessable Content",absent?"No sibling LRC\n":"LRC not editable\n",until);return;
    }
    if(fstat(fd,&st)<0||st.st_size<0||st.st_size>LR_MAX){close(fd);plain(client,422,"Unprocessable Content","LRC exceeds limit\n",until);return;}
    size_t n=(size_t)st.st_size;unsigned char *body=malloc(n?n:1);
    if(!body){close(fd);plain(client,503,"Unavailable","Memory unavailable\n",until);return;}
    if(ft_read(fd,body,n,0)<0||!ft_utf8(body,n))plain(client,422,"Unprocessable Content","LRC must be UTF-8 text\n",until);
    else reply(client,200,"OK","text/plain; charset=utf-8",(const char*)body,n,until);
    free(body);close(fd);
}
static void lr_save(int client,char *song,unsigned long long len,const char *initial,size_t have,long long until){
    if(len>LR_MAX){plain(client,400,"Bad Request","LRC exceeds 128 KiB\n",until);return;}
    char path[PATH_LIMIT+1];if(lr_path(song,path)<0){plain(client,404,"Not Found","Song unavailable\n",until);return;}
    unsigned char *body=malloc(len?(size_t)len:1);if(!body){plain(client,503,"Unavailable","Memory unavailable\n",until);return;}
    memcpy(body,initial,have);size_t n=have;
    while(n<(size_t)len){
        if(!wait_fd(client,POLLIN,until))goto done;
        ssize_t k=recv(client,body+n,(size_t)len-n,MSG_DONTWAIT);
        if(k<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(k<=0)goto done;
        n+=(size_t)k;
    }
    if(!ft_utf8(body,n)){plain(client,400,"Bad Request","LRC must be UTF-8 text\n",until);goto done;}
    const char *name;int dir=parent_for(path,&name),out=-1,owns=0,committed=0;char temp[96];struct stat old,check;
    if(dir<0){plain(client,404,"Not Found","Parent unavailable\n",until);goto done;}
    int exists=fstatat(dir,name,&old,AT_SYMLINK_NOFOLLOW)==0;
    if((exists&&(!S_ISREG(old.st_mode)||old.st_dev!=rootdev||old.st_nlink!=1||old.st_size<0||old.st_size>LR_MAX))||(!exists&&errno!=ENOENT)){
        plain(client,422,"Unprocessable Content","Existing LRC not editable\n",until);goto close_dir;
    }
    if(exists){
        int in=open_path(path,0);unsigned char *prior=malloc(old.st_size?(size_t)old.st_size:1);
        int valid=in>=0&&prior&&fstat(in,&check)==0&&ft_same(&old,&check)&&ft_read(in,prior,(size_t)old.st_size,0)==0&&ft_utf8(prior,(size_t)old.st_size);
        if(in>=0)close(in);
        free(prior);
        if(!valid){plain(client,422,"Unprocessable Content","Existing LRC is not supported UTF-8\n",until);goto close_dir;}
    }
    for(unsigned i=0;i<32;i++){
        snprintf(temp,sizeof temp,".diskos-tag-%ld-%u",(long)getpid(),++temp_sequence);
        out=openat(dir,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(out>=0||errno!=EEXIST)break;
    }
    if(out<0){mutation_error(client,errno,until);goto close_dir;}
    owns=1;
    int ok=write_all_file(out,(char*)body,n)==0;
    if(ok&&exists&&fchmod(out,old.st_mode&0777)<0)ok=0;
    if(ok&&fsync(out)<0)ok=0;
    if(close(out)<0)ok=0;
    out=-1;
    if(!ok||!mutation_admitted()||now_ms()>=until){plain(client,503,"Unavailable","LRC not committed\n",until);goto close_dir;}
    if(exists&&(fstatat(dir,name,&check,AT_SYMLINK_NOFOLLOW)<0||!ft_same(&old,&check))){
        plain(client,409,"Conflict","LRC changed\n",until);goto close_dir;
    }
    if((exists?renameat(dir,temp,dir,name):rename_between(dir,temp,dir,name))<0){mutation_error(client,errno,until);goto close_dir;}
    committed=1;
    if(exists)synced_result(client,dir,-1,until);else created(client,dir,until);
close_dir:
    if(out>=0)close(out);
    if(owns&&!committed&&unlinkat(dir,temp,0)<0)perror("remove incomplete LRC");
    close(dir);
done:
    free(body);
}
