/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../playlist_cover.h"
#include <assert.h>
#include <string.h>
#include <limits.h>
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
    return 0;
}
