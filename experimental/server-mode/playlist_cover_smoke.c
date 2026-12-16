/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "../../ui/server_playlist_cover.h"
#include <assert.h>
static const unsigned char png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,2,0,0,0,144,119,83,222,0,0,0,12,73,68,65,84,120,156,99,40,95,53,19,0,3,86,1,187,116,61,80,93,0,0,0,0,73,69,78,68,174,66,96,130};
static void file(int dir,const char *name,const unsigned char *bytes,size_t len){
    int fd=openat(dir,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);assert(fd>=0);
    assert(write(fd,bytes,len)==(ssize_t)len);assert(!close(fd));
}
int main(void){
    char root[]="/tmp/playlist-art-test-XXXXXX";assert(mkdtemp(root));
    int card=open(root,O_DIRECTORY|O_RDONLY);assert(card>=0);
    struct stat st;assert(!fstat(card,&st));
    unsigned char *data=NULL;size_t len=0;
    assert(spl_cover_read(card,st.st_dev,&data,&len)<0);
    assert(spl_cover_probe(card,st.st_dev,42,&data,&len)==0);
    assert(!symlinkat("missing",card,"server-test.m3u8.png"));
    assert(spl_cover_read(card,st.st_dev,&data,&len)<0);
    assert(!unlinkat(card,"server-test.m3u8.png",0));
    file(card,"server-test.m3u8.png",png,sizeof png);
    assert(!spl_cover_read(card,st.st_dev,&data,&len)&&len==sizeof png&&!memcmp(data,png,len));
    assert(spl_cover_publish(card,st.st_dev,42,data,len)==1);
    assert(spl_cover_publish(card,st.st_dev,42,data,len)==0);
    unsigned char *preview=NULL;size_t pn=0;assert(spl_cover_probe(card,st.st_dev,42,&preview,&pn)==1&&pn==len&&!memcmp(preview,data,len));free(preview);
    int art=openat(card,"PlaylistCovers",O_DIRECTORY|O_RDONLY);assert(art>=0);
    int fd=openat(art,"42.png",O_RDONLY);assert(fd>=0);unsigned char buf[sizeof png];
    assert(read(fd,buf,sizeof buf)==sizeof buf&&!memcmp(buf,png,sizeof buf));close(fd);
    file(art,"43.jpg",(const unsigned char*)"keep",4);
    assert(spl_cover_probe(card,st.st_dev,43,&preview,&pn)==-1);
    assert(spl_cover_publish(card,st.st_dev,43,data,len)==0);
    assert(faccessat(art,"43.png",F_OK,0)<0&&errno==ENOENT);
    assert(spl_cover_matches(card,st.st_dev,42,png,sizeof png));
    assert(spl_cover_matches(card,st.st_dev,44,NULL,0));
    assert(!spl_cover_matches(card,st.st_dev,43,NULL,0));
    data[20]^=1;assert(spl_cover_publish(card,st.st_dev,44,data,len)==0);
    assert(spl_cover_update(card,st.st_dev,42,data,len,png,sizeof png)==0);
    assert(spl_cover_update(card,st.st_dev,42,png,sizeof png,data,len)==0);
    assert(spl_cover_update(card,st.st_dev,42,png,sizeof png,png,sizeof png)==1);
    file(art,"42.jpg",(const unsigned char*)"keep",4);
    assert(spl_cover_update(card,st.st_dev,42,png,sizeof png,NULL,0)==0);
    assert(!unlinkat(art,"42.jpg",0));
    assert(spl_cover_update(card,st.st_dev,42,png,sizeof png,NULL,0)==1);
    assert(spl_cover_matches(card,st.st_dev,42,NULL,0));
    assert(spl_cover_update(card,st.st_dev,42,png,sizeof png,NULL,0)==0);
    assert(spl_cover_update(card,st.st_dev,42,NULL,0,png,sizeof png)==1);free(data);
    assert(!unlinkat(art,"42.png",0)&&!unlinkat(art,"43.jpg",0));close(art);
    assert(!unlinkat(card,"PlaylistCovers",AT_REMOVEDIR));
    assert(!symlinkat(".",card,"PlaylistCovers"));
    assert(spl_cover_publish(card,st.st_dev,45,png,sizeof png)==0);
    assert(spl_cover_probe(card,st.st_dev,45,&preview,&pn)==-1);
    assert(!unlinkat(card,"PlaylistCovers",0));assert(!unlinkat(card,"server-test.m3u8.png",0));close(card);assert(!rmdir(root));
    puts("PASS: valid PNG, bounded sidecar read, exact UID publication, no overwrite or symlink traversal");
}
