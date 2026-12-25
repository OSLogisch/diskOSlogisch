/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Server process ownership is identical for station WLAN and AP transport. */
static int sp_worker_live(void){return sp.pid>0;}
static int sp_worker_start(const char *root,uint32_t now,enum sp_access access,const char *code,unsigned lp,unsigned tp){
    return sp_start_session_lifetime(&sp,SP_BINARY,root,sp_ip,now,access,code,lp,tp,sp_connection==SP_CONNECTION_HOTSPOT);
}
static void sp_worker_stop(uint32_t now){sp_stop(&sp,now);}
static void sp_worker_tick(uint32_t now){sp_tick(&sp,now,sp_ip);}
