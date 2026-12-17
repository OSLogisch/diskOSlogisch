/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PREVIEW_CONNECTION_H
#define DISKOS_SERVER_PREVIEW_CONNECTION_H
/* Preview preference. Actual AP admission is separately gated by staging and worker ownership. */
#define SP_CONNECTION_KEY "server_connection"
enum { SP_CONNECTION_WIFI=0, SP_CONNECTION_HOTSPOT=1, SP_CONNECTION_COUNT=2 };
static inline int sp_connection_supported(int mode){
    return mode==SP_CONNECTION_WIFI||mode==SP_CONNECTION_HOTSPOT;
}
#define SP_HOTSPOT_DURATION_KEY "server_hotspot_duration"
#define SP_STORAGE_KEY "server_storage"
enum { SP_STORAGE_RAM, SP_STORAGE_SD_READ, SP_STORAGE_SD_MANAGE, SP_STORAGE_NATIVE, SP_STORAGE_COUNT };
#define SP_NATIVE_PLAYLIST_PAGE "server_playlist_page"
#define SP_NATIVE_TRACK_PAGE "server_track_page"
#define SP_NATIVE_PAGES 256
enum { SP_HOTSPOT_DURATION_COUNT=4, SP_HOTSPOT_DURATION_DEFAULT=2 };
static inline const char *sp_hotspot_duration_seconds(int choice){
    static const char *const seconds[SP_HOTSPOT_DURATION_COUNT]={"120","300","600","until-exit"};
    if(choice<0||choice>=SP_HOTSPOT_DURATION_COUNT)choice=SP_HOTSPOT_DURATION_DEFAULT;
    return seconds[choice];
}
#endif
