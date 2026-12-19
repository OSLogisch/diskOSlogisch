/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_WIFI_H
#define DISKOS_WIFI_H
/* UI-thread snapshot, no commands or file reads: 1 connected, 0 offline, -1 not known yet. */
int wifi_connectivity(void);
int wifi_prepare_reload(void);
int wifi_reload_result(void); /* 2 pending, 1 prepared, 0 failed, -1 superseded */
void wifi_reload_cancel(void);
/* Exclusive worker handoff: 0 waiting, 1 station granted, 2 cold granted, -1 inactive. */
#ifdef DISKOS_SERVER_PREVIEW
int wifi_hotspot_begin(void);
int wifi_hotspot_result(void);
int wifi_hotspot_wait_reason(void); /* fixed non-secret H-code while waiting */
void wifi_hotspot_end(void);
#endif
#endif
