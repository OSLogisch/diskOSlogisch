/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../artstore.c"
#include <assert.h>

static uint64_t media;
int sd_io_allowed(void){return 1;}
uint64_t sd_io_generation(void){return media;}

/* Isolate the store's publication logic from the BMP decoder. */
int art_bmp_check(const char *path,int n){
    struct stat st;
    return !stat(path,&st) && st.st_size==54+n*n*3;
}

int main(void){
    assert(sqlite3_open(":memory:",&store_db)==SQLITE_OK);
    assert(sql("CREATE TABLE derivatives(id INTEGER PRIMARY KEY,pic,kind,data);"
               "INSERT INTO derivatives VALUES(1,1,2,zeroblob(388854));"));
    FILE *file=tmpfile();
    assert(file);
    int fd=fileno(file);
    static unsigned char input[388854],output[sizeof input];
    for(size_t i=0;i<sizeof input;i++)input[i]=(unsigned char)(i*17);
    assert(write(fd,input,sizeof input)==sizeof input);
    assert(blob_copy(1,"b",fd,1,NULL));
    assert(ftruncate(fd,0)==0 && lseek(fd,0,SEEK_SET)==0);
    assert(blob_copy(1,"b",fd,0,NULL));
    assert(pread(fd,output,sizeof output,0)==sizeof output && !memcmp(input,output,sizeof input));
    /* Legacy import still requires a complete hash, including the last partial block. */
    unsigned char expected[32],actual[32];
    assert(!mbedtls_sha256(input,sizeof input,expected,0));
    assert(blob_copy(1,"b",-1,0,actual) && !memcmp(expected,actual,32));
    char dir[]="/tmp/album-XXXXXX",cover[96],bg[96];
    assert(mkdtemp(dir));
    snprintf(cover,sizeof cover,"%s/c",dir);
    snprintf(bg,sizeof bg,"%s/b",dir);
    assert(sql("CREATE TABLE sources(key,pic);INSERT INTO sources VALUES('album',1);"
               "INSERT INTO derivatives VALUES(2,1,0,zeroblob(65766));"));
    assert(read_open("album",cover,NULL,bg,1)==0);
    assert(sql("DELETE FROM derivatives WHERE kind=2"));
    assert(read_open("album",cover,NULL,bg,1)==ARTCACHE_COVER_ONLY);
    assert(read_open("album",cover,NULL,NULL,1)==0);
    assert(read_open("missing",cover,NULL,bg,1)==-1);
    assert(unlink(cover)==0 && unlink(bg)==0 && rmdir(dir)==0);
    media++;
    assert(!blob_copy(1,"b",fd,0,NULL) && !blob_copy(1,"b",-1,0,actual));
    fclose(file);
    assert(sqlite3_close(store_db)==SQLITE_OK);
}
