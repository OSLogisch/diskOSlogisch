"""Host-only lifecycle regression: no radio, root, SD or actual DHCP changes."""
import json
import hashlib
import os
from pathlib import Path
import subprocess
import time
import tempfile

SOURCE = Path(__file__).with_name("hotspot-proof.sh")
MOCK = r'''#!/usr/bin/env python3
import json, os, pathlib, sys, time, signal
p = pathlib.Path(os.environ["MOCK_STATE"])
a = sys.argv[1:]
name = pathlib.Path(sys.argv[0]).name
# Real sleep/id/daemon launches don't read the supplicant's state storage.
# In particular an independent watchdog sleep must not fail simply because
# another simulated process is publishing a new Wi-Fi state.
s = json.loads(p.read_text()) if name in ("ip","wpa_cli","wpa_supplicant") else {}
case = os.environ["MOCK_CASE"]
cold = case.startswith("cold_")
radio = p.parent/"radio"
netdev = p.parent/"net-wlan0"
flags = netdev/"flags"
child_pid = p.parent/"cold-pid"
def save():
    # Readers must observe one complete simulated supplicant state. Truncating
    # the shared file in place can kill the watchdog's fake sleep with a JSON
    # parse error during an otherwise successful AP transition.
    tmp = p.with_name(p.name+"."+str(os.getpid())+".new")
    tmp.write_text(json.dumps(s))
    if case == "managed_crash_atomic_state":
        # Widen the publication window: concurrent readers still see the
        # old complete snapshot, never a half-written one.
        time.sleep(.08)
    tmp.replace(p)
def reply(msg="OK"):
    save()
    print(msg)
if name == "id":
    print(0)
elif name == "pidof":
    if a == ["dnsmasq"]:
        if (p.parent/"stock-dnsmasq-live").exists(): print(4245); sys.exit(0)
        sys.exit(1)
    if cold:
        if a == ["udhcpc"] and (p.parent/"cold-client-live").exists(): print(4242); sys.exit(0)
        if a == ["udhcpc"] or not child_pid.exists(): sys.exit(1)
        pid = child_pid.read_text()
        if not pathlib.Path("/proc",pid,"stat").exists(): sys.exit(1)
        print(pid)
        sys.exit(0)
    if a == ["udhcpc"] and (case.startswith("offline") and case != "offline_dhcp_running" or case == "warm_no_lease"):
        sys.exit(1)
    print(4243 if a==["wpa_supplicant"] else 4242)
elif name == "sleep":
    if case in ("configured_expiry", "until_exit") and a == ["2"]:
        with (p.parent/"ap-ticks").open("a") as ticks:
            ticks.write("tick\n")
    time.sleep(.3 if a == ["1"] else .025)
elif name == "ip":
    if "route" in a:
        print("192.168.0.0/16 dev wlan0" if case == "overlap" else "192.168.1.0/24 dev wlan0")
    elif "show" in a:
        if cold and not netdev.exists(): sys.exit(1)
        if not cold: print("inet 192.168.1.20/24")
        if s["ip"]: print("inet 192.168.4.1/24")
    elif "link" in a:
        if cold and not netdev.exists(): sys.exit(1)
        if a[-1] == "up" and case == "cold_link_fail": sys.exit(1)
        if a[-1] == "up" and case == "cold_network_link_delay" and not (p.parent/"link-retry").exists():
            (p.parent/"link-retry").touch()
            sys.exit(1)
        flags.write_text("0x1\n" if a[-1] == "up" else "0x0\n")
    elif "add" in a:
        s["ip"] = True
        save()
        if case == "cancel_address_add":
            os.kill(os.getppid(), signal.SIGTERM)
    elif "del" in a:
        s["ip"] = False
        save()
    else: sys.exit(2)
elif name == "wpa_cli":
    if cold:
        if a[0] != "-p" or not child_pid.exists(): sys.exit(2)
        if not pathlib.Path("/proc",child_pid.read_text(),"stat").exists(): sys.exit(2)
        a = a[2:]
    a = a[2:]
    cmd = a[0]
    if cmd == "ping":
        print("PONG")
    elif cmd == "status":
        if s["selected"] is None:
            print("wpa_state=" + s["radio_state"])
            if case == "offline_state_shift" and not (p.parent/"shifted").exists():
                (p.parent/"shifted").touch()
                s["radio_state"]="INACTIVE"; save()
        else:
            mode = "AP" if s["selected"] == 7 else "station"
            if mode == "AP" and case in ("network_ap_no_id", "network_ap_no_id_wrong_current"):
                print("ssid=diskOS-Disc")
            else:
                print("id=%s" % (0 if mode == "AP" and case == "network_ap_wrong_id" else s["selected"]))
            print("mode=%s\nwpa_state=%s\nfreq=2437" % (mode, "ASSOCIATING" if case == "network_ap_timeout" and mode == "AP" else "COMPLETED"))
            if case != "warm_no_lease" or mode == "AP": print("ip_address=192.168.1.20")
    elif cmd == "get_capability":
        print("IBSS AP")
    elif cmd == "get":
        print(s["update"])
    elif cmd == "set":
        if case != "config_saving_ignored" or a[2] != "0": s["update"] = int(a[2])
        reply()
    elif cmd == "list_networks":
        if case == "offline_bad_snapshot":
            print("FAIL")
            sys.exit(0)
        print("network id / ssid / bssid / flags")
        for i in ([0, 1, 2, 7] if s["ap"] else [0, 1, 2]):
            current = 0 if s["selected"] == 7 and case == "network_ap_no_id_wrong_current" else s["selected"]
            print("%s\t%s\tany\t%s" % (i, "diskOS-Disc" if i == 7 else "mock", "[CURRENT]" if i == current else "" if i in s["enabled"] else "[DISABLED]"))
    elif cmd == "add_network":
        assert s["update"] == 0, "attempted AP with config saving enabled"
        s["ap"] = True; reply("FAIL" if case == "add_reply_lost" else "7")
    elif cmd == "set_network":
        reply("FAIL" if case == "config_fail" and a[2] == "frequency" else "OK")
    elif cmd == "select_network":
        n = int(a[1])
        if n == 0 and case in ("config_fail","add_reply_lost","config_saving_ignored"): raise AssertionError("unnecessary station reselection")
        if n == 0 and case == "restore_fail": reply("FAIL")
        else:
            s["selected"] = n; s["enabled"] = [n]
            if n == 0 and case == "router_lost":
                s.update(selected=None, radio_state="SCANNING")
            reply()
    elif cmd in ("disconnect", "reconnect"):
        s["selected"] = None
        if cmd == "disconnect":
            s["radio_state"] = "DISCONNECTED"
        else:
            s["radio_state"] = "SCANNING" if s["enabled"] else "INACTIVE"
        reply()
    elif cmd == "enable_network":
        s["enabled"].append(int(a[1])); reply()
    elif cmd == "remove_network":
        s["ap"] = False
        s["enabled"] = [i for i in s["enabled"] if i != 7]
        reply()
    else: sys.exit(2)
elif name in ("dnsmasq", "udhcpd"):
    parent = p.parent
    with (parent/"dhcp-attempts").open("a") as attempts:
        attempts.write(name+"\n")
    if case.endswith("dhcp_fail"): sys.exit(1)
    if name == "dnsmasq":
        if case in ("network_dhcp_fallback", "cold_network_dhcp_fallback"): sys.exit(1)
        if case == "network_dhcp_no_optional_logging" and any(
                arg in ("--quiet-dhcp", "--log-dhcp") for arg in a):
            sys.exit(1)
        if case == "network_dhcp_no_socket":
            time.sleep(120)
            sys.exit(1)
    else:
        assert a[:3] == ["-f", "-I", "192.168.4.1"]
        config = pathlib.Path(a[3]).read_text().splitlines()
        assert "interface wlan0" in config and "start 192.168.4.20" in config
        assert "end 192.168.4.49" in config and "option subnet 255.255.255.0" in config
        assert not any("router" in l or "dns" in l or "notify_file" in l for l in config)
        assert any(l.startswith("lease_file ") for l in config)
        assert any(l.startswith("pidfile ") for l in config)
    # Emulate this exact foreground child's port and inode, not its PID file.
    udp = parent/"udp"
    inode = str(os.getpid()+100000)
    fd = parent/"dhcp-proc"/str(os.getpid())/"fd"
    fd.mkdir(parents=True)
    (fd/"3").symlink_to("socket:["+inode+"]")
    header = "sl local_address rem_address st tx_queue rx_queue tr tm->when retrnsmt uid timeout inode\n"
    # Linux /proc/net/udp combines queue and timer column values in rows.
    udp.write_text(header+"0: 00000000:0043 00000000:0000 07 0:0 00:0 0 0 0 "+inode+"\n")
    def stop_dhcp(*args):
        if case != "network_dhcp_foreign_socket":
            udp.write_text(header)
        sys.exit(0)
    signal.signal(signal.SIGTERM, stop_dhcp)
    time.sleep(120)
elif name == "rfkill":
    if radio.exists(): (radio/"soft").write_text("1\n" if a[0] == "block" else "0\n")
    if case in ("cold_network_interface_absent", "cold_network_interface_never_appears"):
        if a[0] == "unblock" and case == "cold_network_interface_absent":
            netdev.mkdir(exist_ok=True)
            flags.write_text("0x0\n")
        elif a[0] == "block" and netdev.exists():
            flags.unlink()
            netdev.rmdir()
elif name == "wpa_supplicant":
    if case == "cold_supplicant_fail": sys.exit(1)
    # Each fresh private supplicant starts with an empty volatile config.
    s.update(selected=None,radio_state="INACTIVE",enabled=[],update=0,ap=False)
    save()
    pid = str(os.getpid())
    (p.parent/"proc"/pid).mkdir()
    (p.parent/"proc"/pid/"stat").write_text(pid+" (wpa_supplicant) S "+"1 "*18+"777\n")
    (p.parent/"proc"/pid/"comm").write_text("wpa_supplicant\n")
    child_pid.write_text(pid)
    time.sleep(120)
elif name == "server-preview":
    if "--sd-recover-only" in a:
        assert case in ("sd_write", "sd_crash", "managed_crash", "managed_crash_atomic_state")
        (p.parent/"sd-recovered").touch()
        sys.exit(0)
    assert ("--hotspot-until-exit" in a) == (case == "until_exit" or "managed_" in case)
    if "managed_" in case:
        view = os.environ["DISKOS_MANAGE_VIEW"]
        assert a[-2] == ("--managed-native" if view.startswith("native/") else "--managed-files"), a
        with (p.parent/"worker-views").open("a") as f:
            f.write(view+"\n")
        code = os.environ.get("DISKOS_MANAGE_CODE")
        assert code is None if view=="native/1/1" else code=="A"*6, (view,code)
        signal.signal(signal.SIGTERM, lambda *_: sys.exit(10))
    if case in ("sd_write", "sd_crash"):
        assert a[-1] == "--sd-library-write" and a[-2] == "/tmp/sdcard"
        signal.signal(signal.SIGTERM, lambda *_: sys.exit(10))
    print("URL http://192.168.4.1:8080/", flush=True)
    print("CODE " + ("bad" if case=="bad_ready" else "A"*6), flush=True)
    time.sleep(120)
else:
    sys.exit(2)
'''

def test_station_disconnect():
    """Run the real queue and control path against a local datagram peer."""
    wifi = (SOURCE.parents[2] / "ui/wifi.c").read_text()
    def section(start, end):
        a = wifi.index(start)
        return wifi[a:wifi.index(end, a)]
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp)/"disconnect.c"
        src.write_text(r"""
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#define WNET_MAX 1
struct wnet {int dummy;};
""" + section("enum { WIFI_POWER=", "static int wifi_scan_requested")
    + r"""
static struct wifi_snapshot g_view={.epoch=7,.player=4};
static atomic_uint g_intent_epoch=7;
static atomic_int wifi_reload_freeze;
static int wifi_pipe[2]={-1,-1},wifi_has_request,wifi_capture_handle=1,wifi_desired=1;
static int g_reco_hold,g_conn_active,g_conn_dirty,g_save_pending,g_rolling_back;
static int peer[2],g_edit_fd=-1,ready=1,race;
static unsigned player=4,wifi_worker_player=4,wifi_worker_epoch=7;
static unsigned ipc_generation(void){return player;}
static int wifi_want(void){return wifi_desired;}
static void wifi_init_intent(void){}
static void wifi_poke(void){}
static void proc_cancel(int h){(void)h;assert(0);}
static uint32_t wifi_now(void){return 0;}
static uint32_t wifi_elapsed(uint32_t t){return t;}
static int wifi_edit_open(void){assert(g_edit_fd==-1);return (g_edit_fd=dup(peer[0]))>=0;}
static void wifi_edit_close(void){if(g_edit_fd>=0)close(g_edit_fd);g_edit_fd=-1;}
#ifdef DISKOS_SERVER_PREVIEW
static atomic_int wifi_hotspot_lease;
static int marker;
static int wifi_hotspot_marker(void){
    /* Takeover after the last preflight, before send acquires wifi_mu. */
    if(race==5)wifi_hotspot_lease=1;
    return marker;
}
""" + section("static int wifi_hotspot_blocked(", "#endif")
    + r"""
#endif
static int wifi_lease_ready(const char *s){
    (void)s;
    assert(g_intent_epoch==7);
    if(race==1)player++;
    if(race==2)g_intent_epoch++;
#ifdef DISKOS_SERVER_PREVIEW
    if(race==3)marker=1;
    if(race==4)wifi_hotspot_lease=1;
    if(race==6)race=5;
#endif
    return ready;
}
""" + section("static int wifi_current(void){", "static int wifi_socket_open(void){")
    + section("static int wifi_request_on(int *fd,", "static int wifi_capture(")
    + section("static int wifi_edit_request(const char *cmd,", "static int wifi_dhcp_absent(")
    + section("static int wifi_ssid_decode(", "static int wifi_lease_ready(")
    + section("static int wifi_reply_ok(const char *out){", "/* WPA passphrase")
    + section("static int wifi_disconnect_allowed(", "/* One worker iteration")
    + section("static void wifi_submit(int kind,", "static void wifi_submit_connect(")
    + r"""
#define STATE "wpa_state=COMPLETED\n"
#define HOME "ssid=H\\x6fme\n"
#define GOOD "mode=station\n" HOME STATE
static void check(const char *status,int query,int disconnect,int ok){
    assert(!socketpair(AF_UNIX,SOCK_DGRAM,0,peer));
    assert(send(peer[1],status,strlen(status),0)>0);
    const char *reply=ok?"OK\n":"FAIL\n";
    assert(send(peer[1],reply,strlen(reply),0)>0);
    assert(wifi_disconnect_station(&wifi_queued)==ok && g_edit_fd==-1);
    char buf[64];
    if(query)assert(recv(peer[1],buf,sizeof buf,MSG_DONTWAIT)==6 && !memcmp(buf,"STATUS",6));
    if(disconnect)assert(recv(peer[1],buf,sizeof buf,MSG_DONTWAIT)==10 && !memcmp(buf,"DISCONNECT",10));
    assert(recv(peer[1],buf,sizeof buf,MSG_DONTWAIT)<0 && errno==EAGAIN);
    close(peer[0]);close(peer[1]);
}
static void submit(void){wifi_submit(WIFI_DISCONNECT,"Home",NULL,-1);}
int main(void){
    wifi_reload_freeze=1;submit();assert(!wifi_has_request && wifi_reload_freeze);wifi_reload_freeze=0;
    g_view.epoch--;submit();assert(!wifi_has_request);g_view.epoch++;
    wifi_has_request=1;wifi_queued.kind=WIFI_POWER;submit();assert(wifi_queued.kind==WIFI_POWER);wifi_has_request=0;
#ifdef DISKOS_SERVER_PREVIEW
    marker=1;submit();assert(!wifi_has_request);marker=0;
    wifi_hotspot_lease=1;submit();assert(!wifi_has_request);wifi_hotspot_lease=0;
#endif
    submit();assert(wifi_has_request && wifi_queued.kind==WIFI_DISCONNECT && g_intent_epoch==7);
    wifi_has_request=0;
    check(GOOD,1,1,1);check(GOOD,1,1,0);
    check("mode=AP\n" HOME STATE,1,0,0);
    check(HOME STATE,1,0,0);
    check("mode=station\nssid=Home2\n" STATE,1,0,0);
    check(GOOD HOME,1,0,0);check(GOOD "mode=AP\n",1,0,0);
    check("mode=station\n" HOME "wpa_state=SCANNING\n",1,0,0);
    ready=0;check(GOOD,1,0,0);ready=1;
    int *blocks[]={&g_reco_hold,&g_conn_active,&g_conn_dirty,&g_save_pending};
    for(unsigned i=0;i<4;i++){*blocks[i]=1;check(GOOD,0,0,0);*blocks[i]=0;}
    wifi_desired=0;check(GOOD,0,0,0);wifi_desired=1;
    race=1;check(GOOD,1,0,0);player=4;
    race=2;check(GOOD,1,0,0);g_intent_epoch=7;
#ifdef DISKOS_SERVER_PREVIEW
    for(int i=1;i<=3;i++){wifi_hotspot_lease=i;check(GOOD,0,0,0);}
    wifi_hotspot_lease=0;
    race=3;check(GOOD,1,0,0);marker=0;
    race=4;check(GOOD,1,0,0);wifi_hotspot_lease=0;
    race=6;check(GOOD,1,0,0);
#endif
    return 0;
}
""")
        for flags in ([], ["-DDISKOS_SERVER_PREVIEW"]):
            binary = Path(tmp)/"disconnect"
            subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-pthread",
                            *flags,str(src),"-o",str(binary)], check=True)
            subprocess.run([str(binary)],check=True,timeout=5)
    print("station disconnect and hotspot exclusion passed")


def test_station_boundary():
    import hashlib
    ui = SOURCE.parents[2] / "ui"
    wifi = (ui / "wifi.c").read_text()
    # Pin the station worker including immediate health on boot hold release.
    # Power application and UI mutation retain their 1.3.4 fingerprints.
    for start, end, digest in [
            ('static int wifi_disconnect_allowed(', 'static int wifi_worker_step(struct wifi_worker_state *state){', '049966227678c11cd1e21a65487b10c829ed13c991280b452d90ac6fb372886c'),
            ('static void wifi_power_apply(void){', 'static int wifi_launch_stop(int off){', '4a7e4d5eb8cdb1c554a48e2f12e667eb7a0463d7944dfb0effeb78ffec12971c'), ('static int wifi_worker_step(struct wifi_worker_state *state){', 'static void *wifi_worker(void *unused){', 'fb31bdf463967c7d2500a6af75fa62011c8c03954e4a8df26300ee182d9e31fb'), ('void wifi_power_set(int on){', 'int wifi_toggle(void){', '702aac8bf2e4ad14ad2d636f7ba3422f7d043650369636383f98ea1221de7df6')]:
        a = wifi.index(start)
        assert hashlib.sha256(wifi[a:wifi.index(end,a)].encode()).hexdigest() == digest
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "policy.c"
        source.write_text("""#include <assert.h>
#include "server_preview_connection.h"
int main(void) {
    assert(sp_connection_supported(SP_CONNECTION_WIFI));
    assert(sp_connection_supported(SP_CONNECTION_HOTSPOT));
    assert(!sp_connection_supported(-1));
    assert(!sp_connection_supported(99));
    assert(sp_connection_effective(SP_CONNECTION_WIFI)==SP_CONNECTION_WIFI);
    assert(sp_connection_effective(SP_CONNECTION_HOTSPOT)==SP_CONNECTION_HOTSPOT);
    assert(sp_connection_effective(-1)==SP_CONNECTION_WIFI);
    assert(sp_connection_effective(99)==SP_CONNECTION_WIFI);
    return 0;
}
""")
        for bundled in (False, True):
            args = ["cc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    "-DDISKOS_SERVER_PREVIEW", "-I", str(ui)]
            if bundled:
                args.append("-DDISKOS_SERVER_BUNDLED")
            binary = Path(tmp) / "policy"
            subprocess.run(args + [str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
    controller = (ui / "server_preview_hotspot.h").read_text()
    assert '"until-exit","network"' in controller
    assert "ui_server_sd_begin(" not in controller
    assert "sp_start_session(" not in controller
    assert "if(modes_server_active())return;" in controller
    server = (ui / "server_preview_ui.h").read_text()
    assert "Enable Hotspot in Wi-Fi settings first" in server
    assert "wifi_hotspot_begin(" not in server
    assert "modes_hotspot_toggle(" not in server
    print("station boundary and independent AP policy passed")


def test_saved_wifi_selection():
    """Compile the real protected profile lookup and connection dispatch."""
    wifi = (SOURCE.parents[2] / "ui/wifi.c").read_text()
    def section(start, end):
        a = wifi.index(start)
        return wifi[a:wifi.index(end, a)]
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp)/"saved.c"
        src.write_text(r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
struct wifi_proc { int pid; };
static struct wifi_proc g_conn_owner;
static int g_conn_active,g_conn_dirty,g_sanitize_pending,g_conn_id,g_conn_reused_protected;
static uint32_t g_conn_start;
static char g_conn_ssid[64];
static const char *profiles,*sec0,*sec1;
static int selected,added,applied,prompt,marked,feedback;
static char prompted[64];
static int wifi_edit_request(const char *cmd,char *out,int cap){
    const char *r=NULL;
    if(!strcmp(cmd,"LIST_NETWORKS"))r=profiles;
    else if(!strcmp(cmd,"GET_NETWORK 0 key_mgmt"))r=sec0;
    else if(!strcmp(cmd,"GET_NETWORK 1 key_mgmt"))r=sec1;
    else if(!strcmp(cmd,"ADD_NETWORK")){added++;r="7\n";}
    else assert(!"unexpected request");
    if(!r){out[0]=0;return -1;}
    return snprintf(out,cap,"%s",r);
}
static void wifi_lease_retry_reset(void){}
static int wifi_list_ready(void){return 1;}
static int wifi_discard_attempt(void){return 1;}
static int wifi_initial_reload(void){return 1;}
static int wifi_proc_find(const char *name,struct wifi_proc *p){(void)name;p->pid=1;return 1;}
static int wifi_proc_eq(struct wifi_proc a,struct wifi_proc b){return a.pid==b.pid;}
static int wifi_edit_open(void){return 1;}
static void wifi_edit_close(void){}
static int wifi_attempt_mark(void){marked++;return 1;}
static void wifi_feedback(const char *why){(void)why;feedback++;}
static void wifi_password_prompt(const char *ssid){prompt++;snprintf(prompted,sizeof prompted,"%s",ssid);}
static uint32_t wifi_now(void){return 100;}
static int wifi_step(const char *cmd,const char *step){
    (void)step;assert(sscanf(cmd,"SELECT_NETWORK %d",&selected)==1);return 0;
}
static const char *wifi_apply_net(int id,const char *ssid,const char *key){
    (void)ssid;(void)key;applied++;selected=id;return NULL;
}
""" + section("static int wifi_ssid_decode(", "static int wifi_lease_ready(")
    + section("static int wifi_psk_len_ok(const char *key){", "/* Write the profile")
    + section("static int wifi_saved_key_mgmt(", "static void psk_done(")
    + r"""
#define HEADER "network id / ssid / bssid / flags\n"
#define ROW0 "0\tHome\tany\t\n"
#define ROW1 "1\tHome\tany\t[DISABLED]\n"
static void reset(const char *list,const char *s0,const char *s1){
    profiles=list;sec0=s0;sec1=s1;selected=-1;
    added=applied=prompt=marked=feedback=0;
    g_conn_active=g_conn_dirty=g_conn_reused_protected=0;
}
static void no_edit(void){assert(selected==-1&&!added&&!applied&&!marked);}
int main(void){
    reset(HEADER ROW0,"WPA-PSK\n",NULL);
    wifi_connect("Home","");assert(selected==0&&!applied&&!added&&!prompt&&marked==1&&g_conn_reused_protected);
    reset(HEADER,"WPA-PSK",NULL);
    wifi_connect("Home","");no_edit();assert(prompt==1&&!strcmp(prompted,"Home"));
    reset(HEADER ROW0 ROW1,"NONE","WPA-PSK WPA-PSK-SHA256\n");
    wifi_connect("Home","");assert(selected==1&&!added&&!applied&&!prompt);
    reset(HEADER ROW0,"NONE\n",NULL);
    wifi_connect("Home","");no_edit();assert(prompt==1);
    reset(HEADER ROW0,"FAIL-BUSY\n",NULL);
    wifi_connect("Home","");no_edit();assert(!prompt&&feedback);
    reset(HEADER ROW0,NULL,NULL);
    wifi_connect("Home","");no_edit();assert(!prompt&&feedback);
    reset(HEADER "x\tHome\tany\t\n","WPA-PSK",NULL);
    wifi_connect("Home","");no_edit();assert(!prompt&&feedback);
    reset(HEADER "0\tHome\tany\t","WPA-PSK",NULL);
    wifi_connect("Home","");no_edit();assert(!prompt&&feedback);
    reset(HEADER "0\t Home\tany\t\n" ROW1,"WPA-PSK","SAE");
    wifi_connect("Home","");assert(selected==1&&!prompt);
    reset(HEADER "0\tH\\x6fme\tany\t\n","WPA-PSK",NULL);
    wifi_connect("Home","");assert(selected==0&&!prompt);
    reset(HEADER "0\tHome\tany\t[P2P-PERSISTENT]\n","WPA-PSK",NULL);
    wifi_connect("Home","");no_edit();assert(prompt==1);
    reset(HEADER ROW0,"WPA-PSK",NULL);
    wifi_connect("Home","new-password");assert(selected==0&&applied==1&&!prompt&&!g_conn_reused_protected);
    reset(HEADER,NULL,NULL);
    wifi_connect("Open",NULL);assert(selected==7&&added==1&&applied==1&&!prompt);
    return 0;
}
""")
        binary = Path(tmp)/"saved"
        subprocess.run(["cc","-std=c99","-Wall","-Wextra","-Werror",str(src),"-o",str(binary)],check=True)
        subprocess.run([str(binary)],check=True)
    print("saved Wi-Fi selection: 13 regression scenarios passed")


def test_hotspot_park_boundary():
    """Compile the real admission and starter functions; no radio mutations."""
    wifi = (SOURCE.parents[2] / "ui/wifi.c").read_text()
    start = wifi.index("static int wifi_hotspot_launch_idle(")
    end = wifi.index("#endif", start)
    admission = wifi[start:end]
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp)/"park.c"
        source.write_text(r"""
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>
#include <signal.h>
#include "wifi.h"
#define WIFI_ATTEMPT_MARKER "none"
static int wifi_seed=-1,g_reco_hold,g_conn_active,g_conn_dirty,g_save_pending,
    g_scanning,g_initial_reload,current=1,radio,dhcp,phase;
static pid_t g_wifi_launch;
static int starter_state,starter_stops,owner_change,owner_reads,wpa_exists=1,dhcp_exists=1,ping=1,stop_ok=1,cancel_on_ping;
static pthread_mutex_t wifi_mu=PTHREAD_MUTEX_INITIALIZER;
static atomic_int wifi_hotspot_lease=1,wifi_reload_freeze;
static unsigned wifi_hotspot_serial=1;
static int wifi_has_request,want=1;
static int wifi_want(void){return want;}
struct wifi_proc {int pid; unsigned long long start;};
static int wifi_current(void){return current;}
static pid_t fake_waitpid(pid_t pid,int *status,int options){
    assert(pid==g_wifi_launch && !status && options==WNOHANG);
    if(starter_state==1)return pid;
    if(starter_state==2){errno=ECHILD;return -1;}
    if(starter_state==3){errno=EINTR;return -1;}
    return 0;
}
#define waitpid fake_waitpid
static int wifi_proc_find(const char *name,struct wifi_proc *p){
    int is_wpa=!strcmp(name,"wpa_supplicant");
    p->pid=is_wpa?10:11;
    p->start=100+(owner_change && ++owner_reads>2);
    return is_wpa?wpa_exists:dhcp_exists;
}
static int wifi_proc_eq(struct wifi_proc a,struct wifi_proc b){return a.pid==b.pid && a.start==b.start;}
static int wpa_ready(void){
    if(cancel_on_ping){atomic_store(&wifi_hotspot_lease,0);wifi_hotspot_serial++;}
    return ping;
}
static int fake_kill(pid_t pid,int signal){
    /* Positive owned PID only; no group, supplicant or DHCP termination. */
    assert(pid==g_wifi_launch && pid==44 && signal==SIGKILL);
    starter_stops++;
    if(stop_ok)starter_state=1;
    return stop_ok?0:-1;
}
#define kill fake_kill
""" + admission + r"""
int main(void){
    /* Cold admission only parks the worker; supervisor owns radio preflight. */
    radio=1;dhcp=0;assert(wifi_hotspot_gate(0,wifi_hotspot_serial)==0);
    radio=0;assert(wifi_hotspot_gate(0,wifi_hotspot_serial)==0);
    dhcp=-1;assert(wifi_hotspot_gate(0,wifi_hotspot_serial)==0);
    dhcp=1;radio=-1;assert(wifi_hotspot_gate(0,wifi_hotspot_serial)==0);
    radio=0;assert(wifi_hotspot_gate(0,wifi_hotspot_serial)==0);
    /* Station bookkeeping must not veto an otherwise clean boundary. */
    radio=1;dhcp=0;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0);
    g_initial_reload=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0 && g_initial_reload==1);
    g_scanning=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0 && g_scanning==1);
    phase=2;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0 && phase==2);
    phase=3;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0 && phase==3);
    /* Refuse active edits and an unsaved marker even in warm mode. */
    g_conn_active=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_EDITS);
    g_conn_active=0;g_conn_dirty=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_EDITS);
    g_conn_dirty=0;g_save_pending=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_EDITS);
    g_save_pending=0;
    int fd=open(WIFI_ATTEMPT_MARKER,O_CREAT|O_WRONLY,0600);assert(fd>=0);close(fd);
    assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_EDITS);
    assert(!unlink(WIFI_ATTEMPT_MARKER));
    g_reco_hold=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_INTENT);
    g_reco_hold=0;wifi_seed=0;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_INTENT);
    wifi_seed=-1;current=0;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_INTENT);
    current=1;
    /* The launch PID can be stale even after station is fully operational. */
    g_wifi_launch=44;starter_state=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0 && !g_wifi_launch && !starter_stops);
    g_wifi_launch=44;starter_state=2;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0 && !g_wifi_launch && !starter_stops);
    g_wifi_launch=44;starter_state=3;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    starter_state=0;wpa_exists=0;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    wpa_exists=1;dhcp_exists=0;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    dhcp_exists=1;ping=0;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    ping=1;owner_change=1;assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    owner_change=0;
    /* Cancellation during a probe must not kill the launcher. A rapid new
     * attempt may not inherit the old attempt's authority either. */
    cancel_on_ping=1;unsigned previous=wifi_hotspot_serial;
    assert(wifi_hotspot_gate(1,previous)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    cancel_on_ping=0;atomic_store(&wifi_hotspot_lease,1);
    assert(wifi_hotspot_gate(1,previous)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    wifi_has_request=1;
    assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && !starter_stops);
    wifi_has_request=0;stop_ok=0;
    assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && starter_stops==1);
    stop_ok=1;
    assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && starter_stops==2);
    assert(wifi_hotspot_gate(1,wifi_hotspot_serial)==0 && !g_wifi_launch && starter_stops==2);
    /* No retirement of a live starter in cold mode: normal shutdown owns it. */
    radio=0;dhcp=1;g_wifi_launch=44;starter_state=0;
    assert(wifi_hotspot_gate(0,wifi_hotspot_serial)==WIFI_HOTSPOT_WAIT_START && starter_stops==2);
    starter_state=1;assert(wifi_hotspot_gate(0,wifi_hotspot_serial)==0 && !g_wifi_launch);
    return 0;
}
""")
        binary=Path(tmp)/"park"
        subprocess.run(["cc","-std=gnu99","-Wall","-Wextra","-Werror",
                        "-DDISKOS_SERVER_PREVIEW","-I",str(SOURCE.parents[2] / "ui"),
                        str(source),"-pthread","-o",str(binary)],check=True)
        subprocess.run([str(binary)],cwd=tmp,check=True)
    print("hotspot clean boundary, stale/live starter, unsaved edit guard and cold shutdown passed")


def test_controller_and_ui():
    ui = SOURCE.parents[2] / "ui"
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        binary = folder / "controller"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-DDISKOS_SERVER_PREVIEW", f'-DSH_BASE="{folder}"',
                        str(SOURCE.with_name("hotspot_controller_smoke.c")),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
        # Compile the production reconciliation function with a tiny LVGL-free
        # screen/state substitute; no duplicate copy of the decision logic.
        wifi = (ui / "wifi.c").read_text()
        start = wifi.index("static void wifi_hotspot_reconcile_ui(")
        end = wifi.index("\n}\n", start) + 3
        source = folder / "ui.c"
        source.write_text(r"""#include <assert.h>
#include <stdint.h>
#include <stdio.h>
enum { SCR_WIFI=1, HOTSPOT_OFF=0, HOTSPOT_ACTIVE=2, HOTSPOT_RECOVERY=4 };
static int g_hotspot_drawn, actual, calls, queries;
static uint32_t g_hotspot_refresh_at;
static int modes_hotspot_state(void){queries++;return actual;}
static void wifi_hotspot_refresh(void){calls++;g_hotspot_drawn=actual;}
""" + wifi[start:end] + r"""
int main(void){
    g_hotspot_drawn=HOTSPOT_RECOVERY;
    actual=HOTSPOT_OFF;
    wifi_hotspot_reconcile_ui(SCR_WIFI,SCR_WIFI,1,999);
    assert(!queries&&!calls);
    wifi_hotspot_reconcile_ui(SCR_WIFI,SCR_WIFI,1,1000);
    assert(calls==1&&g_hotspot_drawn==HOTSPOT_OFF);
    /* Normal Wi-Fi page does not poll the filesystem on every UI loop. */
    wifi_hotspot_reconcile_ui(SCR_WIFI,SCR_WIFI,1,2000);
    assert(queries==1&&calls==1);
    /* Returning through screen history must replace an old AP display. */
    g_hotspot_drawn=HOTSPOT_ACTIVE;
    wifi_hotspot_reconcile_ui(SCR_WIFI,0,0,3000);
    assert(calls==1);
    wifi_hotspot_reconcile_ui(SCR_WIFI,0,1,3000);
    assert(calls==2&&g_hotspot_drawn==HOTSPOT_OFF);
    puts("PASS: inherited fence expires while Wi-Fi page stays open");
    return 0;
}
""")
        subprocess.run(["cc","-std=c99","-Wall","-Wextra","-Werror",
                        str(source),"-o",str(folder/"ui")],check=True)
        subprocess.run([str(folder/"ui")],check=True)


def test_server_transport_admission():
    """Compile the production server transport gate, not a duplicate policy."""
    ui = SOURCE.parents[2] / "ui"
    server = (ui / "server_preview_ui.h").read_text()
    start = server.index("static int sp_transport_ip(")
    end = server.index("static int sp_context_valid(", start)
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        source = folder / "transport.c"
        source.write_text(r"""#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include "server_preview_connection.h"
enum { HOTSPOT_OFF, HOTSPOT_STARTING, HOTSPOT_ACTIVE, HOTSPOT_STOPPING, HOTSPOT_RECOVERY };
static int state, ready, station, cfg, sp_connection, station_calls;
static char sp_ip[INET_ADDRSTRLEN], station_ip[INET_ADDRSTRLEN]="192.168.0.83";
static const char *toast;
static int modes_hotspot_ready(void){return state==HOTSPOT_ACTIVE&&ready;}
static int modes_hotspot_state(void){return state;}
static int cfg_get_int(const char *key,int fallback){(void)key;(void)fallback;return cfg;}
static int sp_wifi_ip(char *out){station_calls++;if(!station)return 0;strcpy(out,station_ip);return 1;}
static void ui_toast(const char *message){toast=message;}
""" + server[start:end] + r"""
int main(void){
    char ip[INET_ADDRSTRLEN];
    for(int repeat=0;repeat<3;repeat++){
        cfg=sp_connection=SP_CONNECTION_WIFI;state=HOTSPOT_OFF;station=1;
        assert(sp_transport_admit(cfg,sp_ip)&&!strcmp(sp_ip,station_ip)&&sp_network_valid());
        strcpy(station_ip,"192.168.0.84");
        assert(!sp_network_valid());
        strcpy(station_ip,"192.168.0.83");
        station=0;assert(!sp_network_valid()&&!sp_transport_admit(cfg,ip));
        assert(strstr(toast,"private Wi-Fi"));
        station=1;
        for(state=HOTSPOT_STARTING;state<=HOTSPOT_RECOVERY;state++){
            ready=0;
            int before=station_calls;
            assert(!sp_transport_admit(SP_CONNECTION_WIFI,ip));
            assert(strstr(toast,"Switch to Wi-Fi"));
            assert(!sp_network_valid()&&station_calls==before);
            assert(!sp_transport_admit(SP_CONNECTION_HOTSPOT,ip));
            assert(strstr(toast,"Enable Hotspot"));
        }
        state=HOTSPOT_ACTIVE;ready=1;station=0;
        cfg=sp_connection=SP_CONNECTION_HOTSPOT;
        int before=station_calls;
        assert(sp_transport_admit(cfg,sp_ip)&&!strcmp(sp_ip,"192.168.4.1"));
        assert(sp_network_valid()&&station_calls==before);
        cfg=SP_CONNECTION_WIFI;assert(!sp_network_valid());
        cfg=SP_CONNECTION_HOTSPOT;ready=0;assert(!sp_network_valid());
        ready=1;state=HOTSPOT_STOPPING;assert(!sp_network_valid());
        state=HOTSPOT_OFF;station=1;
        assert(!sp_network_valid()&&!sp_transport_admit(cfg,ip));
        cfg=sp_connection=SP_CONNECTION_WIFI;
        assert(sp_transport_admit(cfg,sp_ip)&&sp_network_valid());
        assert(!sp_transport_ip(99,ip));
    }
    puts("PASS: both server transports, stale/lost links, repeated switching");
    return 0;
}
""")
        for bundled in (False, True):
            binary = folder / "transport"
            args = ["cc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-DDISKOS_SERVER_PREVIEW", "-I", str(ui)]
            if bundled:
                args.append("-DDISKOS_SERVER_BUNDLED")
            subprocess.run(args + [str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
    assert "sp_transport_admit(sp_connection,sp_ip)" in server
    assert "sp_transport_admit(connection,ip)" in server


def test(case, ui=False):
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        base, stage, bins = root/"proof", root/"stage", root/"bin"
        stage.mkdir()
        bins.mkdir()
        (stage/"music").mkdir()
        mock = bins/"mock"
        mock.write_text(MOCK)
        mock.chmod(0o700)
        for n in ("id", "sleep", "ip", "wpa_cli", "dnsmasq", "udhcpd", "pidof", "rfkill", "wpa_supplicant"):
            (bins/n).symlink_to(mock)
        # The real script rejects symlinked server binaries.
        (stage/"server-preview").write_text(MOCK)
        (stage/"server-preview").chmod(0o700)
        state = root/"mock.json"
        initial = dict(selected=0, update=1, enabled=[0,1], ip=False, ap=False)
        cold = case.startswith("cold_")
        offline = case.startswith("offline") or cold
        parks_dhcp = (not offline and case != "warm_no_lease") or case == "offline_dhcp_running"
        early_crash = case in ("fence_start_crash","cold_fence_start_crash")
        crashed = case in ("supervisor_killed", "sd_crash", "managed_crash", "managed_crash_atomic_state", "network_crash") or early_crash or case == "network_stock_dhcp_crash"
        managed = "managed_" in case
        network = "network_" in case
        sd_session = case in ("sd_write", "sd_crash")
        success = case in ("cold_network_partial_off","cold_network_no_rfkill","cold_network_dhcp_leftover","network_stock_dhcp","network_success","network_dhcp_fallback","cold_network_dhcp_fallback","network_dhcp_no_socket","network_dhcp_no_optional_logging","network_ap_no_id","cold_network_success","cold_network_link_delay","cold_network_interface_absent","network_expiry","cancel_address_add","cold_managed_switch", "managed_switch", "sd_write", "success", "configured_expiry", "until_exit", "offline_scan", "offline_disconnected", "offline_inactive", "offline_dhcp_running", "router_lost", "cold_success", "warm_no_lease", "offline_state_shift")
        if offline:
            initial.update(selected=None, radio_state="SCANNING")
            if case == "offline_disconnected":
                initial.update(radio_state="DISCONNECTED")
            if case == "offline_inactive":
                initial.update(radio_state="INACTIVE", enabled=[])
        if cold:
            initial.update(radio_state="INACTIVE", enabled=[], update=0)
            radio = root/"radio"
            radio.mkdir()
            (radio/"type").write_text("wlan\n")
            (radio/"soft").write_text("1\n")
            (radio/"hard").write_text("1\n" if case == "cold_hard_blocked" else "0\n")
            if case == "cold_network_no_rfkill":
                for f in radio.iterdir(): f.unlink()
                radio.rmdir()
            if case == "cold_network_partial_off":
                (radio/"soft").write_text("0\n")
            netdev = root/"net-wlan0"
            if case not in ("cold_network_interface_absent", "cold_network_interface_never_appears"):
                netdev.mkdir()
                if case != "cold_network_interface_unknown_flags":
                    (netdev/"flags").write_text("0x1\n" if case == "cold_network_partial_off" else "0x0\n")
        state.write_text(json.dumps(initial))
        mounts, forwarding = root/"mounts", root/"forward"
        mounts.write_text("tmpfs /tmp tmpfs rw 0 0\ntmpfs %s tmpfs rw 0 0\n" % (stage/"music"))
        forwarding.write_text("0\n")
        forwarding4 = root/"forward4"
        forwarding4.write_text("0\n")
        ipv6 = root/"ipv6"
        forward6_all = ipv6/"conf/all/forwarding"
        forward6_iface = ipv6/"conf/wlan0/forwarding"
        for control in (forward6_all, forward6_iface):
            control.parent.mkdir(parents=True)
            control.write_text("0\n")
        persistent = root/"persistent-password"
        if ui:
            persistent.write_text("0123456789abcdef01234567\n")
            persistent.chmod(0o600)
        source = SOURCE.read_text().replace("/usr/data/diskos-hotspot-password",str(persistent))
        header = "sl local_address rem_address st tx_queue rx_queue tr tm->when retrnsmt uid timeout inode\n"
        udp = root/"udp"
        udp.write_text(header + ("0: 00000000:0043 00000000:0000 07 0:0 00:0 0 0 0 12345\n" if case == "network_dhcp_port_busy" else ""))
        source = source.replace("/proc/net/udp",str(udp)).replace('/proc/$dhcp/fd/',str(root/"dhcp-proc")+'/$dhcp/fd/')
        for old, new in (("/tmp/diskos-hotspot-proof",base),
                         ("/tmp/diskos-server-preview",root/"unused-preview" if ui else stage),
                         ("/proc/mounts",mounts),
                         ("/proc/sys/net/ipv4/ip_forward",forwarding),
                         ("/proc/sys/net/ipv4/conf/$iface/forwarding",forwarding4),
                         ("/proc/sys/net/ipv6/conf/$iface/forwarding",forward6_iface),
                         ("/proc/sys/net/ipv6",ipv6)):
            assert old in source
            source = source.replace(old, str(new))
        ui_base, fence, proc = root/"ui", root/"fence", root/"proc"
        stock = proc/"4242"
        stock.mkdir(parents=True)
        (stock/"comm").write_text("udhcpc\n")
        iface = b"eth0" if case in ("wrong_interface","cold_network_foreign_dhcp") else b"wlan0"
        (stock/"cmdline").write_bytes(b"udhcpc\0-i\0" + iface + b"\0")
        def proc_stat(state):
            return "4242 (udhcpc) " + state + " " + " ".join(["1"]*18) + " 777\n"
        (stock/"stat").write_text(proc_stat("S"))
        if case in ("cold_network_dhcp_leftover","cold_network_foreign_dhcp"):
            (stock/"exe").symlink_to("/bin/busybox")
            (root/"cold-client-live").touch()
        supp=proc/"4243"
        supp.mkdir()
        (supp/"comm").write_text("wpa_supplicant\n")
        (supp/"stat").write_text(proc_stat("S").replace("4242 (udhcpc)","4243 (wpa_supplicant)"))
        stock_dns = case in ("network_stock_dhcp", "network_stock_dhcp_crash", "network_stock_dhcp_foreign")
        if stock_dns:
            factory = root/"factory"
            factory.mkdir()
            exe = factory/"dnsmasq"
            exe.write_text("factory executable")
            conf = factory/"dnsmasq.conf"
            conf.write_text("dhcp-range=192.168.237.2,192.168.237.25,12h\n")
            init = factory/"S80dnsmasq"
            init.write_text("#!/bin/sh\n[ \"$1\" = start ] || exit 1\nprintf restored >> "+str(root/"stock-dnsmasq-restored")+"\ntouch "+str(root/"stock-dnsmasq-live")+"\nprintf '%s' '"+header+"0: 00000000:0043 00000000:0000 07 0:0 00:0 0 0 0 12345\n' > "+str(udp)+"\n")
            init.chmod(0o700)
            dnsproc=proc/"4245";dnsproc.mkdir()
            (dnsproc/"stat").write_text(proc_stat("S").replace("4242 (udhcpc)","4245 (dnsmasq)"))
            (dnsproc/"comm").write_text("dnsmasq\n")
            (dnsproc/"cmdline").write_bytes(str(exe).encode()+b"\0")
            (dnsproc/"exe").symlink_to(exe)
            (dnsproc/"fd").mkdir()
            (dnsproc/"fd/4").symlink_to("socket:[12345]")
            (root/"stock-dnsmasq-live").touch()
            udp.write_text(header+"0: 00000000:0043 00000000:0000 07 0:0 00:0 0 0 0 12345\n"+("1: 00000000:0043 00000000:0000 07 0:0 00:0 0 0 0 67890\n" if case.endswith("foreign") else ""))
            for old,new,pin in (
                ("/usr/sbin/dnsmasq",exe,"1affa4212ce4af51091b6d1e7687e65d03c1b28dd55e682ccaaf8a5d643cc92c"),
                ("/etc/dnsmasq.conf",conf,"5d5e731c407a3bf97f26aa91e40735752bf32b334bc11c0c6336394c3d387c89"),
                ("/etc/init.d/S80dnsmasq",init,"8a994fff289c762dd62dbe4219785ce294aa731c38be7544cb61b52c5a217dad")):
                source=source.replace(old,str(new)).replace(pin,hashlib.sha256(new.read_bytes()).hexdigest())
            source=source.replace('/proc/$stock_pid/',str(proc)+'/$stock_pid/')
        if case == "dhcp_child_running":
            lease_script = proc/"4244"
            lease_script.mkdir()
            (lease_script/"stat").write_text("4244 (lease script) S 4242 "+"1 "*17+"777\n")
        if ui:
            # Crash immediately after the fence is made, before the supervisor
            # records success in memory. No radio commands have run yet.
            if case in ("fence_start_crash","cold_fence_start_crash"):
                source=source.replace('marker_owned=1', 'kill -KILL "$$"\n    marker_owned=1')
            # Redirect only test fixture paths; intercept only the fake stock PID.
            source = source.replace("/tmp/diskos-hotspot-ui", str(ui_base))
            source = source.replace("/tmp/.diskos_hotspot_active", str(fence))
            if sd_session or managed:
                source = source.replace("/tmp/diskos-server-bundled",str(stage))
                handoff = root/"handoff"
                if sd_session: handoff.write_text("S 0\n")
                source = source.replace("/tmp/.diskos_sd_export_intent",str(handoff))
            source = source.replace("/proc/$client/", str(proc)+"/$client/").replace("/proc/$cold_owner/",str(proc)+"/$cold_owner/")
            source = source.replace("/proc/$wpa_pid/", str(proc)+"/$wpa_pid/")
            source = source.replace("/proc/[0-9]*/stat", str(proc)+"/[0-9]*/stat")
            if cold:
                source = source.replace("/sys/class/rfkill/rfkill*",str(radio))
                source = source.replace("/sys/class/net/$iface",str(root/"net-wlan0"))
                source = source.replace("/sys/class/net",str(root))
            source = source.replace("set -eu", """set -eu
kill(){
    if [ "$#" = 2 ] && [ "$2" = 4242 ]; then
        case "$1" in
        -STOP) printf '%s' '${stopped}' > '${statpath}';;
        -CONT) printf '%s' '${running}' > '${statpath}';;
        *) return 1;;
        esac
    elif [ "$#" = 1 ] && [ "$1" = 4242 ]; then
        [ -f '@COLDCLIENT@' ] || return 1
        rm -f '@COLDCLIENT@'
    elif [ "$#" = 1 ] && [ "$1" = 4245 ]; then
        [ -f '@STOCKLIVE@' ] || return 1
        rm -f '@STOCKLIVE@'
        printf '%s' '@UDPHEADER@' > '@UDPFILE@'
        printf stopped >> '@STOCKSTOP@'
    else command kill "$@"; fi
}
""".replace("${stopped}", proc_stat("T")).replace("${running}", proc_stat("S")).replace("${statpath}", str(stock/"stat")).replace("@COLDCLIENT@",str(root/"cold-client-live")).replace("@STOCKLIVE@",str(root/"stock-dnsmasq-live")).replace("@UDPHEADER@",header).replace("@UDPFILE@",str(udp)).replace("@STOCKSTOP@",str(root/"stock-dnsmasq-stopped")),1)
        script = (stage if ui else root)/"proof.sh"
        script.write_text(source)
        env = dict(os.environ, PATH=str(bins)+":"+os.environ["PATH"],
                   MOCK_CASE=case, MOCK_STATE=str(state))
        def run(*args):
            return subprocess.run(["sh",str(script),*args],env=env,
                                  capture_output=True,text=True,timeout=25)
        if ui:
            def session():
                args = ["ui-off" if cold else "ui"]
                if case == "configured_expiry":
                    args.append("120")
                if case == "until_exit":
                    args.append("until-exit")
                if sd_session:
                    args.extend(("600","sd-write"))
                if managed:
                    args.extend(("until-exit","managed"))
                if network:
                    args.extend(("120" if case=="network_expiry" else "until-exit","network"))
                child = subprocess.Popen(["sh",str(script),*args],env=env,
                                         stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
                try:
                    if (success and case != "cancel_address_add") or (crashed and not early_crash) or case in ("restore_fail","owner_lost","fence_release_fail","forward_changed","v6_forward_changed","network_dhcp_socket_lost","cold_network_dhcp_socket_lost","network_dhcp_foreign_socket"):
                        deadline = time.monotonic()+15
                        while time.monotonic()<deadline and child.poll() is None:
                            marker = ui_base/"state"
                            if marker.exists() and marker.read_text().strip()=="AP_ACTIVE":
                                break
                            time.sleep(.03)
                        else:
                            if child.poll() is not None:
                                out, err = child.communicate(timeout=5)
                                raise AssertionError((case,"UI AP exited before readiness",out,err))
                            raise AssertionError((case,"UI AP readiness timed out"))
                        assert fence.is_file()
                        assert (stock/"stat").read_text().split()[2] == ("T" if parks_dhcp else "S")
                        if cold:
                            if case != "cold_network_no_rfkill": assert (radio/"soft").read_text().strip()=="0"
                            assert (netdev/"flags").read_text().strip()=="0x1"
                        password = (ui_base/"password").read_text().strip()
                        assert password=="0123456789abcdef01234567"
                        if managed:
                            def wait_file(name, expected):
                                deadline = time.monotonic()+10
                                path = ui_base/name
                                while time.monotonic()<deadline and child.poll() is None:
                                    if path.exists() and path.read_text()==expected: return
                                    time.sleep(.03)
                                raise AssertionError((case,name,child.poll()))
                            def request(view):
                                tmp=ui_base/"worker.request.ui"
                                tmp.write_text(view);tmp.rename(ui_base/"worker.request")
                                wait_file("http.private","URL http://192.168.4.1:8080/\nCODE "+"A"*6+"\n")
                                assert (ui_base/"password").read_text().strip()==password
                                assert (ui_base/"state").read_text()=="AP_ACTIVE\n" and fence.is_file()
                            def stop_worker():
                                (ui_base/"worker.stop").write_text("stop\n")
                                wait_file("worker.result","10\n")
                                assert not (ui_base/"http.proc").exists()
                                (ui_base/"worker.result").unlink()
                            request("native/1/1");stop_worker()
                            request("native/2/3");stop_worker()
                            handoff.write_text("S 0\n")
                            request("files/1/1")
                            if not crashed:
                                stop_worker();handoff.unlink()
                                request("native/3/2");stop_worker()
                            assert (root/"worker-views").read_text().splitlines()==(["native/1/1","native/2/3","files/1/1"]+(["native/3/2"] if not crashed else []))
                        elif network:
                            assert not (ui_base/"http.private").exists() and not (ui_base/"http.proc").exists()
                            assert not (ui_base/"managed.writer").exists()
                        else:
                            assert (ui_base/"http.private").read_text().startswith("URL http://192.168.4.1:8080/\nCODE ")
                        if case=="owner_lost":
                            (supp/"stat").write_text((supp/"stat").read_text().replace("777","888"))
                        elif case=="forward_changed":
                            forwarding.write_text("1\n")
                        elif case=="v6_forward_changed":
                            forward6_iface.write_text("1\n")
                        elif case in ("network_dhcp_socket_lost","cold_network_dhcp_socket_lost","network_dhcp_foreign_socket"):
                            # Keep the daemon alive, but remove/replace the listener.
                            # AP must stop and restore the exact previous WLAN state.
                            udp.write_text(header + ("0: 00000000:0043 00000000:0000 07 0:0 00:0 0 0 0 12345\n" if case=="network_dhcp_foreign_socket" else ""))
                        elif case not in ("configured_expiry","network_expiry"):
                            if case == "until_exit":
                                ticks = root/"ap-ticks"
                                deadline = time.monotonic()+10
                                while time.monotonic()<deadline and child.poll() is None:
                                    if ticks.exists() and len(ticks.read_text().splitlines())>=3:
                                        break
                                    time.sleep(.03)
                                else:
                                    raise AssertionError("Until Exit did not keep supervising the hotspot")
                            if case == "fence_release_fail":
                                fence.unlink();fence.write_text("foreign owner\n")
                            if crashed:
                                child.kill()
                            else:
                                child.terminate()
                    else:
                        password = None
                    out, err = child.communicate(timeout=25)
                    assert (child.returncode in (0,10))==success, (case,out,err)
                    expected_error={"cold_network_foreign_dhcp":22,"cold_hard_blocked":22,"cold_link_fail":22,"cold_network_interface_never_appears":22,"cold_network_interface_unknown_flags":22,"cold_supplicant_fail":23,
                                    "overlap":24,"config_fail":25,"dhcp_fail":48,"cold_dhcp_fail":48,"network_ap_timeout":46,"network_ap_wrong_id":46,"network_ap_no_id_wrong_current":46,"network_dhcp_fail":48,"cold_network_dhcp_fail":48,"network_dhcp_port_busy":47,"network_stock_dhcp_foreign":47,"network_dhcp_socket_lost":26,"cold_network_dhcp_socket_lost":26,"network_dhcp_foreign_socket":26,
                                    "bad_ready":27,"dhcp_child_running":21,"config_saving_ignored":25,"add_reply_lost":25,"restore_fail":29,"owner_lost":29,"fence_release_fail":29}
                    if case in expected_error:
                        assert child.returncode == expected_error[case], (case,child.returncode,out,err)
                    if case in ("network_ap_timeout","network_ap_wrong_id","network_ap_no_id_wrong_current","network_dhcp_fail","cold_network_dhcp_fail","network_dhcp_port_busy"):
                        assert "AP_ACTIVE" not in out, (case,out,err)
                    if case == "sd_write":
                        assert child.returncode == 10
                    if case in ("network_dhcp_fallback","cold_network_dhcp_fallback","network_dhcp_no_socket","network_dhcp_fail","cold_network_dhcp_fail"):
                        assert (root/"dhcp-attempts").read_text().splitlines() == ["dnsmasq","udhcpd"]
                    if case == "network_dhcp_port_busy":
                        assert not (root/"dhcp-attempts").exists()
                    if case == "network_dhcp_foreign_socket":
                        assert "12345" in udp.read_text()
                    if case in ("network_dhcp_socket_lost","cold_network_dhcp_socket_lost","network_dhcp_foreign_socket"):
                        assert "AP_ACTIVE" in out and "DHCP listener lost" in err
                        assert (root/"dhcp-attempts").read_text().splitlines() == ["dnsmasq"]
                    if crashed:
                        deadline = time.monotonic()+15
                        while time.monotonic()<deadline and (fence.exists() or ui_base.exists()):
                            time.sleep(.03)
                        assert not fence.exists() and not ui_base.exists(), (case,"watchdog recovery failed")
                        if sd_session or managed:
                            assert (root/"sd-recovered").exists()
                    if stock_dns:
                        assert (root/"stock-dnsmasq-live").exists(), (case,"factory service not restored")
                        if case.endswith("foreign"):
                            assert not (root/"stock-dnsmasq-stopped").exists()
                        else:
                            assert (root/"stock-dnsmasq-stopped").read_text()=="stopped"
                            assert (root/"stock-dnsmasq-restored").read_text()=="restored"
                    if password: assert password not in out+err
                    assert (stock/"stat").read_text().split()[2]=="S"
                    assert not (ui_base/"password").exists() and not (ui_base/"http.private").exists()
                    final=json.loads(state.read_text())
                    assert not final["ip"], final
                    if cold:
                        if case != "cold_network_no_rfkill": assert (radio/"soft").read_text().strip()=="1"
                        if case == "cold_network_dhcp_leftover": assert not (root/"cold-client-live").exists()
                        if case == "cold_network_foreign_dhcp": assert (root/"cold-client-live").exists()
                        if case in ("cold_network_interface_absent", "cold_network_interface_never_appears"):
                            assert not netdev.exists()
                        elif case == "cold_network_interface_unknown_flags":
                            assert netdev.is_dir() and not (netdev/"flags").exists()
                        else:
                            assert (netdev/"flags").read_text().strip()=="0x0"
                        # Private supplicant memory disappears with its process.
                        final=initial if (root/"cold-pid").exists() else final
                    if case=="owner_lost":
                        # A stale ID must not be removed from the replacement daemon.
                        assert final["ap"] and final["selected"]==7 and final["update"]==0, final
                    else:
                        assert not final["ap"], final
                    if case in ("restore_fail","owner_lost","fence_release_fail"):
                        assert "Station settings restored" not in out
                        assert fence.exists() and (ui_base/"state").read_text().strip()=="ERROR"
                    else:
                        assert not fence.exists() and not ui_base.exists()
                        expected = dict(initial, selected=None, radio_state="SCANNING") if case=="router_lost" else initial
                        assert final==expected, final
                    return password
                finally:
                    if child.poll() is None:
                        child.terminate()
                        child.communicate(timeout=25)
            if case == "configured_expiry":
                for invalid in ("", "no", "29", "601"):
                    refused = run("ui",invalid)
                    assert refused.returncode != 0 and "duration" in refused.stderr
                    assert not ui_base.exists() and not fence.exists()
            first=session()
            if case == "configured_expiry":
                assert len((root/"ap-ticks").read_text().splitlines()) == 60
            if ui: assert persistent.read_text()=="0123456789abcdef01234567\n"
            if case in ("success","network_success","cold_network_success"):
                assert first == session()  # repeated start, persistent credential
            print("ui",case,"passed")
            return
        prep = run("prepare")
        assert prep.returncode == 0, prep
        password = (base/"password").read_text().strip()
        assert len(password) == 24 and password in prep.stdout
        result = run("run","30")
        final = json.loads(state.read_text())
        expected = case == "success"
        assert (result.returncode == 0) == expected, (case,result,final)
        assert password not in result.stdout+result.stderr
        assert not (base/"password").exists()
        assert not (base/"http.private").exists()
        assert final["ip"] is False and final["ap"] is False, final
        if case == "restore_fail":
            assert (base/"state").read_text().strip() == "ERROR", result
        elif case == "overlap":
            assert final == initial and (base/"state").read_text().strip() == "ERROR", result
        else:
            assert final == initial, (case,final,result)
            assert (base/"state").read_text().strip() == "OFF", result
        if expected:
            assert "AP_ACTIVE" in result.stdout and "Station settings restored" in result.stdout
        if case == "config_fail":
            assert "AP_ACTIVE" not in result.stdout
        assert run("run","30").returncode != 0  # one-shot lock
        print(case, "passed")

if __name__ == "__main__":
    subprocess.run(["sh","-n",str(SOURCE)],check=True)
    test_station_disconnect()
    test_station_boundary()
    test_saved_wifi_selection()
    test_hotspot_park_boundary()
    test_controller_and_ui()
    test_server_transport_admission()
    for case in ("success","config_fail","dhcp_fail","overlap","restore_fail"):
        test(case)
    for case in ("success","configured_expiry","until_exit","managed_switch","managed_crash","managed_crash_atomic_state","sd_write","supervisor_killed","sd_crash","config_fail","dhcp_fail","overlap","restore_fail","bad_ready","owner_lost","fence_release_fail","forward_changed","v6_forward_changed",
                 "offline_scan","offline_disconnected","offline_inactive","offline_dhcp_running",
                 "offline_dhcp_fail","offline_bad_snapshot","router_lost","wrong_interface","dhcp_child_running","cancel_address_add",
                 "warm_no_lease","offline_state_shift","config_saving_ignored","add_reply_lost","fence_start_crash","cold_fence_start_crash",
                 "network_success","cold_network_success","cold_network_partial_off","cold_network_no_rfkill","cold_network_dhcp_leftover","cold_network_foreign_dhcp","cold_network_link_delay","cold_network_interface_absent","cold_network_interface_never_appears","cold_network_interface_unknown_flags","network_expiry","network_crash",
                 "network_ap_timeout","network_ap_no_id","network_ap_wrong_id","network_ap_no_id_wrong_current","network_dhcp_no_optional_logging","network_dhcp_fallback","cold_network_dhcp_fallback","network_dhcp_no_socket","network_dhcp_port_busy","network_stock_dhcp","network_stock_dhcp_crash","network_stock_dhcp_foreign","network_dhcp_socket_lost","cold_network_dhcp_socket_lost","network_dhcp_foreign_socket","network_dhcp_fail","cold_network_dhcp_fail",
                 "cold_managed_switch","cold_success","cold_dhcp_fail","cold_hard_blocked","cold_link_fail","cold_supplicant_fail"):
        test(case, ui=True)
