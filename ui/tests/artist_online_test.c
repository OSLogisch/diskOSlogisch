/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../artist_online.h"
#include "../procrun.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static const char sample[]="{\"batchcomplete\":true,\"query\":{\"pages\":["
"{\"title\":\"File:Souly at a concert.jpg\",\"imageinfo\":[{\"mime\":\"image/jpeg\","
"\"thumburl\":\"https://upload.wikimedia.org/wikipedia/commons/thumb/a/ab/example.jpg/320px-example.jpg\","
"\"descriptionurl\":\"https://commons.wikimedia.org/wiki/File:Example.jpg\","
"\"extmetadata\":{\"Artist\":{\"value\":\"<b>Example \\u00e9</b>\"},\"LicenseShortName\":{\"value\":\"CC BY 4.0\"},"
"\"LicenseUrl\":{\"value\":\"https://creativecommons.org/licenses/by/4.0/\"}}}]}]}}";
static void put_jpeg(unsigned char data[128]){
    memset(data,0,128);
    const unsigned char h[]={255,216,255,192,0,11,8,0,80,0,80,1,1,17,0};
    memcpy(data,h,sizeof h);data[126]=255;data[127]=217;
}
int main(void){
    ao_candidate out[AO_RESULTS]={0};
    assert(ao_parse(sample,strlen(sample),out)==1);
    assert(!strcmp(out[0].author,"Example \xc3\xa9"));
    assert(!strcmp(out[0].license,"CC BY 4.0"));
    char cmd[512];assert(ao_search_cmd("A' B",cmd,sizeof cmd)&&strstr(cmd,"A%27%20B"));
    assert(ao_search_cmd("AC/DC",cmd,sizeof cmd)&&strstr(cmd,"AC%2FDC"));
    assert(!ao_search_cmd("bad\nname",cmd,sizeof cmd));
    char long_name[256],long_cmd[1200];memset(long_name,'&',255);long_name[255]=0;
    assert(ao_search_cmd(long_name,long_cmd,sizeof long_cmd)&&strstr(long_cmd,"%26%26"));
    assert(!ao_name_valid("COM1.txt")&&!ao_name_valid("A\\B"));
    assert(ao_image_cmd(&out[0],cmd,sizeof cmd)&&strstr(cmd,"--max-redirect=0"));
    ao_candidate bad=out[0];strcpy(bad.url,"https://upload.wikimedia.org.evil.test/a");
    assert(!ao_image_cmd(&bad,cmd,sizeof cmd));
    bad=out[0];strcpy(bad.url,"https://upload.wikimedia.org/a' ;id");
    assert(!ao_image_cmd(&bad,cmd,sizeof cmd));
    assert(ao_parse("{\"error\":{}}",12,out)==-1);
    assert(ao_parse(sample,strlen(sample)-1,out)==-1);
    unsigned char data[128];put_jpeg(data);
    char dir[]="/tmp/diskos-ao-XXXXXX";assert(mkdtemp(dir));
    char file[256],credit[256],artists[256],dot[256];
    snprintf(dot,sizeof dot,"%s/.diskos",dir);snprintf(artists,sizeof artists,"%s/.diskos/artists",dir);
    snprintf(file,sizeof file,"%s/.diskos/artists/Souly.jpg",dir);
    snprintf(credit,sizeof credit,"%s/.diskos/artists/Souly.credit.txt",dir);
    assert(ao_store(dir,"Souly",&out[0],data,sizeof data));
    assert(!ao_store(dir,"Souly",&out[0],data,sizeof data));
    FILE *f=fopen(file,"rb");assert(f);unsigned char got[128];
    assert(fread(got,1,128,f)==128&&!memcmp(got,data,128));fclose(f);
    assert(access(credit,F_OK)==0);
    unsigned char *managed=NULL;size_t size=0;
    assert(ao_managed_read(dir,long_name,&managed,&size)==0);
    assert(ao_managed_store(dir,long_name,&out[0],data,sizeof data)==1);
    assert(ao_managed_read(dir,long_name,&managed,&size)==1&&size==sizeof data&&!memcmp(managed,data,size));
    free(managed);data[90]=1;
    assert(ao_managed_store(dir,long_name,&out[0],data,sizeof data)==1);
    assert(ao_managed_read(dir,long_name,&managed,&size)==1&&managed[90]==1);free(managed);
    assert(ao_managed_store(dir,long_name,NULL,NULL,0)==1);
    assert(ao_managed_read(dir,long_name,&managed,&size)==-1&&!managed&&!size);
    DIR *d=opendir(artists);assert(d);struct dirent *entry;
    while((entry=readdir(d)))if(!strncmp(entry->d_name,".portrait-",10))assert(unlinkat(dirfd(d),entry->d_name,0)==0);
    closedir(d);
    data[9]=255;assert(!ao_store(dir,"Oversize",&out[0],data,sizeof data));
    unlink(file);unlink(credit);rmdir(artists);rmdir(dot);
    assert(symlink("/tmp",dot)==0);put_jpeg(data);
    assert(!ao_managed_store(dir,long_name,&out[0],data,sizeof data));
    assert(!ao_store(dir,"Souly",&out[0],data,sizeof data));unlink(dot);rmdir(dir);
    unsigned h=proc_start("printf 'A\\000B'",15000,8);assert(h);
    int bytes=-1;char buf[8];
    assert(proc_wait_data(h,buf,sizeof buf,&bytes)==PROC_COMPLETE);
    assert(bytes==3&&buf[0]=='A'&&buf[1]==0&&buf[2]=='B'&&buf[3]==0);
    puts("artist online: bounded JSON, attribution, URL encoding, image bounds, no-overwrite, symlink refusal and binary process result passed");
    return 0;
}
