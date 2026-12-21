/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PREVIEW_CONNECTION_H
#define DISKOS_SERVER_PREVIEW_CONNECTION_H
/* Normal server preferences; actual radio/SD admission is separately gated. */
#define SP_CONNECTION_KEY "server_connection"
enum { SP_CONNECTION_WIFI=0, SP_CONNECTION_HOTSPOT=1, SP_CONNECTION_COUNT=2 };
static inline int sp_connection_supported(int mode){
    /* Pause AP mode until it can be qualified on hardware. */
    return mode==SP_CONNECTION_WIFI;
}
static inline int sp_connection_effective(int saved){
    return sp_connection_supported(saved)?saved:SP_CONNECTION_WIFI;
}
#define SP_HOTSPOT_DURATION_KEY "server_hotspot_duration"
#define SP_STORAGE_KEY "server_storage"
/* Public choices are indices; legacy config values remain stable on disk.
 * RAM stays available to internal preview builds, never as a user choice. */
enum { SP_STORAGE_RAM=-2, SP_STORAGE_SD_READ=0, SP_STORAGE_FULL=1, SP_STORAGE_COUNT=2 };
static inline int sp_storage_value(const char *saved,int firmware){
    (void)firmware;
    if(!saved)return SP_STORAGE_FULL;
    if(!saved[0]||saved[1])return -1;
    switch(saved[0]){
    case '0': /* old temporary RAM: migrate without granting write access */
    case '1': return SP_STORAGE_SD_READ;
    case '2': /* old Manage SD */
    case '3': return SP_STORAGE_FULL; /* old Native Playlists */
    default: return -1;
    }
}
static inline const char *sp_storage_config(int storage){
    return storage==SP_STORAGE_SD_READ?"1":storage==SP_STORAGE_FULL?"2":0;
}
static inline int sp_storage_supported(int storage,int firmware){
    return firmware==257&&(storage==SP_STORAGE_SD_READ||storage==SP_STORAGE_FULL);
}
#define SP_NATIVE_PAGES 256
enum { SP_HOTSPOT_DURATION_COUNT=4, SP_HOTSPOT_DURATION_DEFAULT=2 };
static inline const char *sp_hotspot_duration_seconds(int choice){
    static const char *const seconds[SP_HOTSPOT_DURATION_COUNT]={"120","300","600","until-exit"};
    if(choice<0||choice>=SP_HOTSPOT_DURATION_COUNT)choice=SP_HOTSPOT_DURATION_DEFAULT;
    return seconds[choice];
}
#endif
