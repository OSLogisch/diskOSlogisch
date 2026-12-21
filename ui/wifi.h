/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_WIFI_H
#define DISKOS_WIFI_H
/* UI-thread snapshot, no commands or file reads: 1 connected, 0 offline, -1 not known yet. */
int wifi_connectivity(void);
int wifi_prepare_reload(void);
int wifi_reload_result(void); /* 2 pending, 1 prepared, 0 failed, -1 superseded */
void wifi_reload_cancel(void);
/* Preview-only exclusive worker handoff. 0 waiting, 1 granted, -1 refused. */
#ifdef DISKOS_SERVER_PREVIEW
int wifi_hotspot_begin(void);
int wifi_hotspot_result(void);
void wifi_hotspot_end(void);
void wifi_hotspot_refresh(void);
#endif
#endif
