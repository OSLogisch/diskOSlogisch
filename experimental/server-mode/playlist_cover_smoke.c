/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "../../ui/server_playlist_cover.h"
#include <assert.h>
static const unsigned char png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,2,0,0,0,144,119,83,222,0,0,0,12,73,68,65,84,120,156,99,40,95,53,19,0,3,86,1,187,116,61,80,93,0,0,0,0,73,69,78,68,174,66,96,130};
static const unsigned char jpg[]={255,216,255,224,0,16,74,70,73,70,0,1,1,0,0,1,0,1,0,0,255,219,0,67,0,8,6,6,7,6,5,8,7,7,7,9,9,8,10,12,20,13,12,11,11,12,25,18,19,15,20,29,26,31,30,29,26,28,28,32,36,46,39,32,34,44,35,28,28,40,55,41,44,48,49,52,52,52,31,39,57,61,56,50,60,46,51,52,50,255,219,0,67,1,9,9,9,12,11,12,24,13,13,24,50,33,28,33,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,50,255,192,0,17,8,0,2,0,2,3,1,34,0,2,17,1,3,17,1,255,196,0,21,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,255,196,0,20,16,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,255,196,0,21,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,6,255,196,0,20,17,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,255,218,0,12,3,1,0,2,17,3,17,0,63,0,159,128,113,58,255,217};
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
    assert(fc_jpeg(jpg,sizeof jpg)==0&&fc_jpeg(jpg,sizeof jpg-1)<0&&fc_jpeg(png,sizeof png)<0);
    file(art,"46.jpeg",jpg,sizeof jpg);
    assert(spl_cover_probe_typed(card,st.st_dev,46,&preview,&pn)==3&&pn==sizeof jpg&&!memcmp(preview,jpg,pn));free(preview);
    assert(spl_cover_probe(card,st.st_dev,46,&preview,&pn)==-1);
    assert(spl_cover_update_typed(card,st.st_dev,46,3,jpg,sizeof jpg,png,sizeof png)==0);
    assert(spl_cover_update_typed(card,st.st_dev,46,3,jpg,sizeof jpg,jpg,sizeof jpg)==1);
    assert(spl_cover_matches_typed(card,st.st_dev,46,3,jpg,sizeof jpg));
    file(art,"46.png",png,sizeof png);
    assert(spl_cover_update_typed(card,st.st_dev,46,3,jpg,sizeof jpg,NULL,0)==0);
    assert(!unlinkat(art,"46.png",0));
    assert(spl_cover_update_typed(card,st.st_dev,46,3,jpg,sizeof jpg,NULL,0)==1);
    assert(spl_cover_probe_typed(card,st.st_dev,46,&preview,&pn)==0);
    assert(spl_cover_pick_install(card,st.st_dev,42,jpg,sizeof jpg)==1);
    assert(spl_cover_probe_typed(card,st.st_dev,42,&preview,&pn)==2&&pn==sizeof jpg);free(preview);
    assert(spl_cover_pick_install(card,st.st_dev,42,png,sizeof png)==1);
    assert(spl_cover_probe_typed(card,st.st_dev,42,&preview,&pn)==1&&pn==sizeof png);free(preview);
    assert(spl_cover_pick_install(card,st.st_dev,47,jpg,sizeof jpg)==1);
    assert(spl_cover_probe_typed(card,st.st_dev,47,&preview,&pn)==2);free(preview);
    assert(!unlinkat(art,"47.jpg",0));
    assert(!unlinkat(art,"42.png",0)&&!unlinkat(art,"43.jpg",0));close(art);
    assert(!unlinkat(card,"PlaylistCovers",AT_REMOVEDIR));
    assert(!symlinkat(".",card,"PlaylistCovers"));
    assert(spl_cover_publish(card,st.st_dev,45,png,sizeof png)==0);
    assert(spl_cover_probe(card,st.st_dev,45,&preview,&pn)==-1);
    assert(!unlinkat(card,"PlaylistCovers",0));assert(!unlinkat(card,"server-test.m3u8.png",0));close(card);assert(!rmdir(root));
    puts("PASS: valid PNG, bounded sidecar read, exact UID publication, no overwrite or symlink traversal");
}
