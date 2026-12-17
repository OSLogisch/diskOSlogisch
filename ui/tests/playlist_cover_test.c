/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../playlist_cover.h"
#include <assert.h>
#include <string.h>
#include <limits.h>
#include <stdlib.h>
static void new_file(int dir,const char *name){
    int file=openat(dir,name,O_WRONLY|O_CREAT|O_EXCL,0600);
    assert(file>=0&&write(file,"cover",5)==5&&close(file)==0);
}
static void test_remove(void){
    char root[]="/tmp/diskos-cover-test-XXXXXX";
    assert(mkdtemp(root));
    int dir=open(root,O_RDONLY|O_DIRECTORY);
    struct stat st;
    playlist_cover_entry cover;
    assert(dir>=0&&fstat(dir,&st)==0);
    new_file(dir,"42.png");
    new_file(dir,"43.jpg");
    assert(playlist_cover_find_at(dir,st.st_dev,42,&cover)==1);
    assert(!strcmp(cover.name,"42.png"));
    assert(renameat(dir,"42.png",dir,"old.png")==0);
    new_file(dir,"42.png");
    assert(playlist_cover_remove_at(dir,st.st_dev,42,&cover)==0);
    assert(playlist_cover_find_at(dir,st.st_dev,42,&cover)==1);
    assert(symlinkat("43.jpg",dir,"42.jpg")==0);
    assert(playlist_cover_remove_at(dir,st.st_dev,42,&cover)==0);
    assert(unlinkat(dir,"42.jpg",0)==0);
    assert(playlist_cover_remove_at(dir,st.st_dev,42,&cover)==1);
    assert(playlist_cover_find_at(dir,st.st_dev,42,&cover)==0);
    new_file(dir,"42.jpg");new_file(dir,"42.png");
    assert(symlinkat("43.jpg",dir,"42.jpeg")==0);
    assert(!playlist_cover_purge_at(dir,st.st_dev,42));
    assert(faccessat(dir,"42.png",F_OK,0)==0&&faccessat(dir,"42.jpg",F_OK,0)==0);
    assert(unlinkat(dir,"42.jpeg",0)==0);
    assert(playlist_cover_purge_at(dir,st.st_dev,42));
    assert(faccessat(dir,"42.png",F_OK,0)<0&&faccessat(dir,"42.jpg",F_OK,0)<0);
    assert(faccessat(dir,"43.jpg",F_OK,0)==0);
    assert(unlinkat(dir,"43.jpg",0)==0&&unlinkat(dir,"old.png",0)==0);
    assert(close(dir)==0&&rmdir(root)==0);
}
int main(void){
    char p[128];
    assert(playlist_cover_path(p,sizeof p,42,0));
    assert(!strcmp(p,"/tmp/sdcard/PlaylistCovers/42.jpg"));
    assert(playlist_cover_path(p,sizeof p,42,1));
    assert(!strcmp(p,"/tmp/sdcard/PlaylistCovers/42.png"));
    assert(playlist_cover_path(p,sizeof p,42,2));
    assert(!strcmp(p,"/tmp/sdcard/PlaylistCovers/42.jpeg"));
    assert(playlist_cover_path(p,sizeof p,LLONG_MAX,0));
    assert(!playlist_cover_path(p,sizeof p,-1,0)&&!p[0]);
    assert(!playlist_cover_path(p,sizeof p,0,0)&&!p[0]);
    assert(!playlist_cover_path(p,sizeof p,42,3)&&!p[0]);
    assert(!playlist_cover_path(p,5,42,0)&&!p[0]);
    assert(!playlist_cover_path(NULL,0,42,0));
    test_remove();
    return 0;
}
