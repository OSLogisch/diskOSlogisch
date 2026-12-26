/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BT_SHORTCUTS_H
#define BT_SHORTCUTS_H
#include "config.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>

/* Two user-assigned slots; the icon describes the slot, never the device class. */
static inline const char *bt_shortcut_key(int slot){
    return slot == 0 ? "bt_shortcut_left" : slot == 1 ? "bt_shortcut_right" : NULL;
}
static inline const char *bt_shortcut_name_key(int slot){
    return slot == 0 ? "bt_shortcut_l_name" : slot == 1 ? "bt_shortcut_r_name" : NULL;
}
static inline int bt_shortcut_valid(const char *mac){
    if(!mac || strlen(mac)!=17) return 0;
    for(int i=0;i<17;i++) if(i%3==2 ? mac[i]!=':' : !strchr("0123456789ABCDEFabcdef",mac[i])) return 0;
    return 1;
}
static inline const char *bt_shortcut_get(int slot){
    const char *key=bt_shortcut_key(slot), *mac=key?cfg_get_str(key,""):"";
    return bt_shortcut_valid(mac)?mac:"";
}
static inline const char *bt_shortcut_name(int slot){
    const char *key=bt_shortcut_name_key(slot), *name=key?cfg_get_str(key,""):"";
    if(!bt_shortcut_get(slot)[0]) return "";
    return name[0]?name:bt_shortcut_get(slot);
}
/* Store a bounded display hint. Keep UTF-8 boundaries and config line separators safe. */
static inline void bt_shortcut_name_clean(char out[48], const char *name){
    size_t n=0;
    if(name) while(name[n] && n<47 && name[n]!='\r' && name[n]!='\n') n++;
    if(name) while(n>0 && ((unsigned char)name[n]&0xc0)==0x80) n--;
    if(n) memcpy(out,name,n);
    out[n]=0;
}
/* -3 invalid or the other slot already owns this MAC; -1/-2 persistence failure. */
static inline int bt_shortcut_save(int slot,const char *mac,const char *name){
    const char *key=bt_shortcut_key(slot),*nk=bt_shortcut_name_key(slot);
    if(!key || !mac || (*mac && !bt_shortcut_valid(mac))) return -3;
    if(*mac && !strcasecmp(mac,bt_shortcut_get(1-slot))) return -3;
    char m[18], label[48]; snprintf(m,sizeof m,"%s",mac);
    for(int i=0;m[i];i++) if(m[i]>='a' && m[i]<='f') m[i]-=32;
    bt_shortcut_name_clean(label,*m?name:NULL);
    cfg_begin(); cfg_set_str_deferred(key,m); cfg_set_str_deferred(nk,label);
    return cfg_commit();
}
#endif
