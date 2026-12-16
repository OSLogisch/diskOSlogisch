/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_SERVER_PREVIEW_CONNECTION_H
#define DISKOS_SERVER_PREVIEW_CONNECTION_H
/* Preview preference. Actual AP admission is separately gated by staging and worker ownership. */
#define SP_CONNECTION_KEY "server_connection"
enum { SP_CONNECTION_WIFI=0, SP_CONNECTION_HOTSPOT=1, SP_CONNECTION_COUNT=2 };
static inline int sp_connection_supported(int mode){
    return mode==SP_CONNECTION_WIFI||mode==SP_CONNECTION_HOTSPOT;
}
#endif
