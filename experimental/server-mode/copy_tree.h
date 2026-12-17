/* SPDX-License-Identifier: GPL-3.0-or-later */
#define COPY_DEPTH 24
static int copy_unchanged(const struct stat *a,const struct stat *b){
    return a->st_ino==b->st_ino&&a->st_dev==b->st_dev&&a->st_size==b->st_size&&
        a->st_mtim.tv_sec==b->st_mtim.tv_sec&&a->st_mtim.tv_nsec==b->st_mtim.tv_nsec&&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec&&a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static int copy_stream(int in,int out,off_t left,char block[16384],long long until){
    while(left>0){
        if(stop||now_ms()>=until)return 0;
        size_t want=left<16384?(size_t)left:16384;
        ssize_t n=read(in,block,want);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||write_all_file(out,block,(size_t)n)<0)return 0;
        left-=n;
    }
    return 1;
}
static int copy_tree(int in,int out,char block[16384],unsigned depth,size_t pathlen,long long until){
    if(pathlen>PATH_LIMIT){errno=EINVAL;return 0;}
    if(depth>COPY_DEPTH||stop||now_ms()>=until){errno=EOVERFLOW;return 0;}
    struct stat before,after;
    if(fstat(in,&before)<0)return 0;
    int ok=1;
    if(S_ISDIR(before.st_mode)){
        int scan=openat(in,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        DIR *entries=scan>=0?fdopendir(scan):NULL;
        if(!entries){if(scan>=0)close(scan);return 0;}
        for(;;){
            errno=0;struct dirent *e=readdir(entries);
            if(!e){ok=!errno;break;}
            if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
            struct stat st,opened;
            if(!visible(e->d_name)||pathlen+1+strlen(e->d_name)>PATH_LIMIT||!safe_entry(in,e->d_name,&st)){errno=EINVAL;ok=0;break;}
            int folder=S_ISDIR(st.st_mode);
            int f=openat(in,e->d_name,O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC|O_RDONLY|(folder?O_DIRECTORY:0));
            int of=-1;
            if(f>=0&&fstat(f,&opened)==0&&copy_unchanged(&st,&opened)&&
               (folder?S_ISDIR(opened.st_mode):S_ISREG(opened.st_mode)&&opened.st_nlink==1)){
                if(folder){if(mkdirat(out,e->d_name,0700)==0)of=openat(out,e->d_name,O_NOFOLLOW|O_CLOEXEC|O_DIRECTORY|O_RDONLY);}
                else of=openat(out,e->d_name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
            }
            ok=of>=0&&copy_tree(f,of,block,depth+1,pathlen+1+strlen(e->d_name),until);
            if(f>=0)close(f);
            if(of>=0&&close(of)<0)ok=0;
            if(!ok)break;
        }
        int err=errno;closedir(entries);errno=err;
    }else ok=before.st_size>=0&&copy_stream(in,out,before.st_size,block,until);
    return ok&&fstat(in,&after)==0&&copy_unchanged(&before,&after)&&fsync(out)==0;
}
static void copy_tree_remove(int dir,const char *name,unsigned depth){
    struct stat st;
    if(!safe_entry(dir,name,&st)||depth>COPY_DEPTH+1)return;
    if(!S_ISDIR(st.st_mode)){unlinkat(dir,name,0);return;}
    int d=openat(dir,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(d<0)return;
    DIR *entries=fdopendir(d);
    if(!entries){close(d);return;}
    struct dirent *e;
    while((e=readdir(entries)))if(strcmp(e->d_name,".")&&strcmp(e->d_name,".."))copy_tree_remove(d,e->d_name,depth+1);
    closedir(entries);unlinkat(dir,name,AT_REMOVEDIR);
}
