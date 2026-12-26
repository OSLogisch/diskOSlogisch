/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../scanner.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define ROOT SCAN_ROOT
#define DB DB_PATH
static atomic_int leases,commits,paused,entered,mounted=1;
int sd_io_begin(void){atomic_fetch_add(&leases,1);return 1;}
void sd_io_end(void){assert(atomic_fetch_sub(&leases,1)==1);}
uint64_t sd_io_media_generation(void){return 1;}
void sd_io_check_media(void){if(atomic_load(&paused)){atomic_store(&entered,1);while(atomic_load(&paused))usleep(1000);}}
void ipc_note_library_commit(void){atomic_fetch_add(&commits,1);}
/* Host-only mount evidence wrapper; the production scanner guard is unchanged. */
int __real_stat(const char*,struct stat*);
int __wrap_stat(const char *path,struct stat *st){int rc=__real_stat(path,st);if(!rc&&atomic_load(&mounted)&&!strcmp(path,ROOT))st->st_dev^=1;return rc;}
static void wait_scan(void){
    for(int i=0;i<10000;i++){if(!scanner_active()&&!atomic_load(&leases)){assert(scanner_take_finished());return;}usleep(1000);}
    assert(!"scan timed out");
}
static void le(FILE *f,unsigned v,int n){for(int i=0;i<n;i++)fputc((int)((v>>(8*i))&255),f);}
int main(void){
    assert(mkdir(ROOT,0700)==0);assert(access(DB,F_OK)!=0);
    FILE *f=fopen(ROOT "/test.wav","wb");assert(f);
    fwrite("RIFF",1,4,f);le(f,36+160,4);fwrite("WAVEfmt ",1,8,f);le(f,16,4);le(f,1,2);le(f,1,2);
    le(f,8000,4);le(f,16000,4);le(f,2,2);le(f,16,2);fwrite("data",1,4,f);le(f,160,4);for(int i=0;i<160;i++)fputc(0,f);fclose(f);
    assert(scanner_start()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_COMMITTED);assert(scanner_take_committed()==SCAN_COMMITTED);
    assert(scanner_start_manual()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_COMMITTED);
    /* Later automatic start cannot erase the earlier manual commit flag. */
    assert(scanner_start()==0);wait_scan();assert(scanner_take_committed()==(SCAN_COMMITTED|SCAN_COMMITTED_MANUAL));assert(atomic_load(&commits)==3);
    atomic_store(&mounted,0);assert(scanner_start_manual()==0);wait_scan();assert(scanner_outcome()==SCAN_OUT_NO_SD);assert(!scanner_take_committed());
    atomic_store(&mounted,1);atomic_store(&paused,1);assert(scanner_start_manual()==0);
    for(int i=0;i<3000&&!atomic_load(&entered);i++)usleep(1000);
    assert(atomic_load(&entered));assert(scanner_cancel());atomic_store(&paused,0);
    wait_scan();assert(scanner_outcome()==SCAN_OUT_CANCELLED);assert(!scanner_take_committed());assert(atomic_load(&commits)==3);
    assert(unlink(ROOT "/test.wav")==0);assert(rmdir(ROOT)==0);assert(unlink(DB)==0);
    puts("scanner: automatic, manual, coalesced commits, no-card and cancelled outcomes passed");
}
