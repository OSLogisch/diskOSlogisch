"""Host-only lifecycle regression: no radio, root, SD or actual DHCP changes."""
import json
import os
from pathlib import Path
import subprocess
import time
import tempfile

SOURCE = Path(__file__).with_name("hotspot-proof.sh")
MOCK = r'''#!/usr/bin/env python3
import json, os, pathlib, sys, time, signal
p = pathlib.Path(os.environ["MOCK_STATE"])
s = json.loads(p.read_text())
a = sys.argv[1:]
name = pathlib.Path(sys.argv[0]).name
case = os.environ["MOCK_CASE"]
cold = case.startswith("cold_")
radio = p.parent/"radio"
flags = p.parent/"flags"
child_pid = p.parent/"cold-pid"
def save():
    p.write_text(json.dumps(s))
def reply(msg="OK"):
    save()
    print(msg)
if name == "id":
    print(0)
elif name == "pidof":
    if cold:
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
        if not cold: print("inet 192.168.1.20/24")
        if s["ip"]: print("inet 192.168.4.1/24")
    elif "link" in a:
        if a[-1] == "up" and case == "cold_link_fail": sys.exit(1)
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
            print("id=%s\nmode=%s\nwpa_state=COMPLETED\nfreq=2437" % (s["selected"], mode))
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
            print("%s\tmock\tany\t%s" % (i, "[CURRENT]" if i == s["selected"] else "" if i in s["enabled"] else "[DISABLED]"))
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
elif name == "dnsmasq":
    if case.endswith("dhcp_fail"): sys.exit(1)
    time.sleep(120)
elif name == "rfkill":
    (radio/"soft").write_text("1\n" if a[0] == "block" else "0\n")
elif name == "wpa_supplicant":
    if case == "cold_supplicant_fail": sys.exit(1)
    pid = str(os.getpid())
    (p.parent/"proc"/pid).mkdir()
    (p.parent/"proc"/pid/"stat").write_text(pid+" (wpa_supplicant) S "+"1 "*18+"777\n")
    (p.parent/"proc"/pid/"comm").write_text("wpa_supplicant\n")
    child_pid.write_text(pid)
    time.sleep(120)
elif name == "server-preview":
    if "--sd-recover-only" in a:
        assert case in ("sd_write", "sd_crash", "managed_crash")
        (p.parent/"sd-recovered").touch()
        sys.exit(0)
    assert ("--hotspot-until-exit" in a) == (case == "until_exit" or "managed_" in case)
    if "managed_" in case:
        view = os.environ["DISKOS_MANAGE_VIEW"]
        assert a[-2] == ("--managed-native" if view.startswith("native/") else "--managed-files"), a
        with (p.parent/"worker-views").open("a") as f:
            f.write(view+"\n")
        code = os.environ.get("DISKOS_MANAGE_CODE")
        assert code is None if view=="native/1/1" else code=="a"*32, (view,code)
        signal.signal(signal.SIGTERM, lambda *_: sys.exit(10))
    if case in ("sd_write", "sd_crash"):
        assert a[-1] == "--sd-library-write" and a[-2] == "/tmp/sdcard"
        signal.signal(signal.SIGTERM, lambda *_: sys.exit(10))
    print("URL http://192.168.4.1:8080/", flush=True)
    print("CODE " + ("bad" if case=="bad_ready" else "a"*32), flush=True)
    time.sleep(120)
else:
    sys.exit(2)
'''

def test_cold_worker_admission():
    # Exercise the actual worker eligibility predicate with hardware probes
    # replaced by deterministic observations, not a duplicate predicate.
    wifi = SOURCE.parents[2] / "ui" / "wifi.c"
    source = wifi.read_text()
    start = source.index("static int wifi_hotspot_gate(void){")
    end = source.index("\nstatic void wifi_hotspot_try_grant", start)
    gate = source[start:end]
    grant_start = end + 1
    grant_end = source.index("\n#endif", grant_start)
    grant = source[grant_start:grant_end]
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        code = root / "admission.c"
        code.write_text(r'''#include <assert.h>
#include <errno.h>
#include <sys/stat.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/wait.h>
#define WIFI_ATTEMPT_MARKER "unsaved"
static int wifi_seed=-1,g_reco_hold,g_conn_active,g_conn_dirty,g_save_pending,g_scanning,g_wifi_launch;
static int want,ready,current=1,blocked,absent=1,g_initial_reload,g_sanitize_pending;
static int wifi_rfkill_blocked(void){return blocked;}
static int wifi_proc_absent(const char *name,int require_iface){(void)name;assert(!require_iface);return absent;}
static int wifi_attempt_clear(void){return unlink(WIFI_ATTEMPT_MARKER)==0||errno==ENOENT;}
static pthread_mutex_t wifi_mu=PTHREAD_MUTEX_INITIALIZER;
static atomic_int wifi_hotspot_lease,wifi_hotspot_reason,wifi_reload_freeze;
static int wifi_has_request;
static unsigned wifi_hotspot_serial;
static int wifi_current(void){return current;}
static int cancel_during_probe;
static int wifi_hotspot_marker(void){
    if(cancel_during_probe){wifi_hotspot_serial+=2;cancel_during_probe=0;}
    return 0;
}
static int wifi_want(void){return want;}
static int wpa_ready(void){return ready;}
''' + gate + "\n" + grant + r'''
int main(void){
    assert(wifi_hotspot_gate()==0); /* boot off, no unsaved configuration */
    FILE *f=fopen(WIFI_ATTEMPT_MARKER,"w");assert(f);fclose(f);
    assert(wifi_hotspot_gate()==41); /* unsaved configuration still blocks */
    blocked=1;absent=-1;assert(wifi_hotspot_gate()==41); /* unknown owner */
    absent=0;assert(wifi_hotspot_gate()==41); /* daemon still exists */
    absent=1;g_conn_dirty=g_save_pending=1;
    assert(wifi_hotspot_gate()==0); /* verified off: discard obsolete RAM marker */
    assert(access(WIFI_ATTEMPT_MARKER,F_OK)<0 && !g_conn_dirty && !g_save_pending && g_initial_reload && g_sanitize_pending);
    blocked=0;
    ready=1;assert(wifi_hotspot_gate()==39);ready=0;
    g_conn_dirty=1;assert(wifi_hotspot_gate()==42);g_conn_dirty=0;
    want=1;assert(wifi_hotspot_gate()==43);
    ready=1;assert(wifi_hotspot_gate()==0); /* no DHCP/rfkill dependency */
    f=fopen(WIFI_ATTEMPT_MARKER,"w");assert(f);fclose(f);
    assert(wifi_hotspot_gate()==41);assert(!unlink(WIFI_ATTEMPT_MARKER));
    want=0;ready=0;
    /* A single stale observation must not kill the entire request. */
    atomic_store(&wifi_hotspot_lease,1);
    g_reco_hold=1;wifi_hotspot_try_grant();assert(wifi_hotspot_lease==1 && wifi_hotspot_reason==37);
    g_reco_hold=0;g_scanning=1;wifi_hotspot_try_grant();assert(wifi_hotspot_lease==1 && wifi_hotspot_reason==37);
    g_scanning=0;current=0;wifi_hotspot_try_grant();assert(wifi_hotspot_lease==1 && wifi_hotspot_reason==37);
    current=1;wifi_hotspot_try_grant();assert(wifi_hotspot_lease==3 && wifi_hotspot_reason==0);
    atomic_store(&wifi_hotspot_lease,0);wifi_hotspot_try_grant();assert(wifi_hotspot_lease==0);
    atomic_store(&wifi_hotspot_lease,1);wifi_has_request=1;wifi_hotspot_try_grant();assert(wifi_hotspot_lease==1);
    wifi_has_request=0;atomic_store(&wifi_reload_freeze,1);wifi_hotspot_try_grant();assert(wifi_hotspot_lease==1);
    atomic_store(&wifi_reload_freeze,0);
    cancel_during_probe=1;wifi_hotspot_try_grant();assert(wifi_hotspot_lease==1);
    wifi_hotspot_try_grant();assert(wifi_hotspot_lease==3);
    puts("PASS: cold worker admission, bounded retry and fail-closed ownership");
}
''')
        subprocess.run(["cc","-std=c11","-D_DEFAULT_SOURCE","-Wall","-Wextra","-Werror",str(code),"-o",str(root/"admission")],check=True)
        subprocess.run([str(root/"admission")],cwd=root,check=True)

def test_station_rfkill_regression():
    # The ordinary WLAN list accepts unknown radio state, but the lease
    # refuses it. A valid first WLAN rfkill node must not be invalidated
    # by an unrelated disappearing device. Use the real station observer.
    source=(SOURCE.parents[2]/"ui"/"wifi.c").read_text()
    start=source.find("static int wifi_rfkill_value(")
    if start<0:start=source.index("static int wifi_rfkill_blocked(")
    radio=source[start:source.index("/* Effective Wi-Fi")].replace("/sys/class/rfkill","rfkill")
    obs=source[source.index("static void wifi_lease_observe("):source.index("static int wifi_lease_matches(")]
    with tempfile.TemporaryDirectory() as td:
        root=Path(td)
        code=root/"station.c"
        code.write_text(r'''#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct wifi_proc {int pid;};
struct wifi_obs {struct wifi_proc wpa,dhcp; int id,ip,idle,sockets,allowed; char ssid[64];};
static int g_reco_hold;
static int wifi_want(void){return 1;}
static int wifi_ipv4(void){return 1;}
static int wifi_proc_find(const char *name,struct wifi_proc *p){p->pid=!strcmp(name,"udhcpc")?22:21;return 1;}
static int wifi_dhcp_idle(struct wifi_proc p,int *s){(void)p;*s=0;return 1;}
static int wifi_ssid_decode(const char *s,size_t n,char *out,size_t cap){
    if(n>=cap)return -1;
    memcpy(out,s,n);out[n]=0;return (int)n;
}
''' +radio+obs+r'''
int main(void){
    struct wifi_obs o;
    wifi_lease_observe(&o,"wpa_state=COMPLETED\nid=1\nssid=Test\n");
    assert(o.allowed && o.wpa.pid && o.dhcp.pid);
    FILE *f=fopen("rfkill/rfkill0/soft","w");assert(f);fputs("1\n",f);fclose(f);
    wifi_lease_observe(&o,"wpa_state=COMPLETED\nid=1\nssid=Test\n");
    assert(!o.allowed);
    assert(!rename("rfkill/rfkill0","rfkill/rfkill42"));
    f=fopen("rfkill/rfkill42/soft","w");assert(f);fputs("0\n",f);fclose(f);
    wifi_lease_observe(&o,"wpa_state=COMPLETED\nid=1\nssid=Test\n");
    assert(o.allowed); /* kernel may allocate a new rfkill index */
    f=fopen("rfkill/rfkill1/type","w");assert(f);fputs("wlan\n",f);fclose(f);
    assert(wifi_rfkill_blocked()==-1); /* second WLAN is ambiguous, do not acquire */
    puts("PASS: dynamic rfkill accepts valid WLAN, rejects blocked or ambiguous");
}
''')
        d=root/"rfkill"/"rfkill0"
        d.mkdir(parents=True)
        (d/"type").write_text("wlan\n")
        (d/"soft").write_text("0\n")
        (d/"hard").write_text("0\n")
        (root/"rfkill"/"rfkill1").mkdir() # unrelated incomplete node
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-Wno-sign-compare",str(code),"-o",str(root/"station")],check=True)
        subprocess.run([str(root/"station")],cwd=root,check=True)

def test_station_process_probe():
    source=(SOURCE.parents[2]/"ui"/"wifi.c").read_text()
    start=source.index("static int wifi_proc_match_ex(")
    match=source[start:source.index("static int wifi_proc_find(",start)].replace("/proc/","proc/")
    with tempfile.TemporaryDirectory() as td:
        root=Path(td)
        code=root/"process.c"
        code.write_text(r'''#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
''' +match+r'''
int main(void){
    assert(wifi_proc_match(101,"wpa_supplicant")==0); /* unrelated long argv */
    assert(wifi_proc_match(101,"udhcpc")==0);
    assert(wifi_proc_match(102,"udhcpc")==1);
    assert(wifi_proc_match(103,"wpa_supplicant")==1);
    assert(wifi_proc_match(104,"udhcpc")==0);
    assert(wifi_proc_match_ex(104,"udhcpc",0)==1); /* any iface disproves shutdown */
    assert(wifi_proc_match(105,"udhcpc")==-1); /* truncated candidate */
    assert(wifi_proc_match(106,"udhcpc")==0); /* vanished */
    puts("PASS: unrelated long argv cannot suppress real station owners");
}
''')
        for pid,argv in {
            101:b"unrelated\0"+b"x"*5000+b"\0",
            102:b"/bin/busybox\0udhcpc\0-i\0wlan0\0",
            103:b"/usr/sbin/wpa_supplicant\0-iwlan0\0",
            104:b"udhcpc\0-i\0eth0\0",
            105:b"udhcpc\0-i\0wlan0\0"+b"x"*5000+b"\0",
        }.items():
            d=root/"proc"/str(pid);d.mkdir(parents=True);(d/"cmdline").write_bytes(argv)
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",str(code),"-o",str(root/"process")],check=True)
        subprocess.run([str(root/"process")],cwd=root,check=True)

def test_station_idle_dhcp():
    source=(SOURCE.parents[2]/"ui"/"wifi.c").read_text()
    start=source.index("static void wifi_lease_advance(")
    lease=source[start:source.index("static int wifi_lease_ready(",start)]
    with tempfile.TemporaryDirectory() as td:
        root=Path(td)
        code=root/"lease.c"
        code.write_text(r'''#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
struct wifi_proc {int pid;};
struct wifi_obs {struct wifi_proc wpa,dhcp; int id,ip,idle,sockets,allowed;char ssid[64];};
static struct {
    struct wifi_obs net;unsigned epoch,intent,player;uint32_t since;
    int phase,seen_empty,release_evidence,released,resume;
} g_lease;
enum {LEASE_NONE,LEASE_RELEASE,LEASE_ACQUIRE,LEASE_READY,LEASE_FAILED};
static unsigned g_intent_epoch=1;
static unsigned ipc_generation(void){return 1;}
static int wifi_proc_eq(struct wifi_proc a,struct wifi_proc b){return a.pid&&a.pid==b.pid;}
static int wifi_lease_matches(const struct wifi_obs *o){
    return wifi_proc_eq(o->wpa,g_lease.net.wpa)&&wifi_proc_eq(o->dhcp,g_lease.net.dhcp)&&o->id==g_lease.net.id;
}
static int signal_seen,signals,signal_ok=1;
static int wifi_dhcp_signal(struct wifi_proc p,int sig){assert(p.pid==22);signal_seen=sig;signals++;return signal_ok;}
''' +lease+r'''
int main(void){
    struct wifi_obs o={.wpa={21},.dhcp={22},.id=1,.ip=0,.idle=1,.allowed=1};
    /* Same path as returning from a Hotspot with no address and idle DHCP. */
    wifi_lease_advance(&o,100);
    assert(g_lease.phase==LEASE_ACQUIRE && signal_seen==SIGUSR1 && g_lease.seen_empty);
    o.ip=1;wifi_lease_advance(&o,200);assert(g_lease.phase==LEASE_READY);
    /* Never certify a stale IP: release and observe a genuinely empty lease. */
    memset(&g_lease,0,sizeof g_lease);signals=0;
    wifi_lease_advance(&o,300);assert(g_lease.phase==LEASE_RELEASE && signal_seen==SIGUSR2);
    o.ip=0;wifi_lease_advance(&o,400);assert(g_lease.phase==LEASE_ACQUIRE && signal_seen==SIGUSR1);
    o.ip=1;wifi_lease_advance(&o,500);assert(g_lease.phase==LEASE_READY);
    /* In-flight client with no IP must not be signalled as idle. */
    memset(&g_lease,0,sizeof g_lease);o.ip=0;o.sockets=1;o.idle=0;signals=0;
    wifi_lease_advance(&o,600);assert(signal_seen==SIGUSR2);
    /* Refused ownership must not be presented as a connection. */
    memset(&g_lease,0,sizeof g_lease);o.sockets=0;o.idle=1;signal_ok=0;
    wifi_lease_advance(&o,700);assert(g_lease.phase==LEASE_FAILED);
    puts("PASS: idle DHCP acquires fresh lease; stale IP and failed signal rejected");
}
''')
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",str(code),"-o",str(root/"lease")],check=True)
        subprocess.run([str(root/"lease")],cwd=root,check=True)

def test_hotspot_admission_deadline():
    source=(SOURCE.parents[2]/"ui"/"server_preview_hotspot.h").read_text()
    start=source.index("    /* Admission must time out")
    check=source[start:source.index("    if(sh_sd&&!sp_exiting)",start)]
    with tempfile.TemporaryDirectory() as td:
        root=Path(td);code=root/"deadline.c"
        code.write_text(r'''#include <assert.h>
#include <stdint.h>
static int sh_pid,sp_exiting,sh_error,result,finished;
static uint32_t sh_since;
static int wifi_hotspot_result(void){return result;}
static int wifi_hotspot_wait_reason(void){return 43;}
static void sh_finish(int failed){assert(failed);finished=1;}
static void admit(uint32_t now){
''' +check+r'''
}
int main(void){
    result=0;admit(45001);assert(finished&&sh_error==43);
    finished=sh_error=0;result=1;
    admit(44999);assert(!finished);
    admit(45001);assert(finished&&sh_error==34); /* lease acquired, SD hung */
    finished=0;sh_pid=1;admit(45002);assert(!finished);
}
''')
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror",str(code),"-o",str(root/"deadline")],check=True)
        subprocess.run([str(root/"deadline")],cwd=root,check=True)
        print("PASS: even a granted WLAN lease expires if SD handoff never completes")

def test_bundled_hotspot_admission():
    source=(SOURCE.parents[2]/"ui"/"wifi.c").read_text()
    begin=source[source.index("int wifi_hotspot_begin(void){"):source.index("int wifi_hotspot_result(void){")]
    header=SOURCE.parents[2]/"ui"/"server_preview_connection.h"
    with tempfile.TemporaryDirectory() as td:
        root=Path(td);code=root/"bundled_admission.c"
        code.write_text(r'''#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include "server_preview_connection.h"
static pthread_mutex_t wifi_mu=PTHREAD_MUTEX_INITIALIZER;
static int wifi_started=1,wifi_has_request;
static atomic_int wifi_reload_freeze,wifi_hotspot_lease,wifi_hotspot_reason;
static unsigned wifi_hotspot_serial;
static int wifi_hotspot_blocked(void){return 0;}
static int pokes;
static void wifi_poke(void){++pokes;}
''' +begin+r'''
int main(void){
    assert(sp_connection_supported(SP_CONNECTION_WIFI));
    assert(sp_connection_supported(SP_CONNECTION_HOTSPOT));
    assert(!sp_connection_supported(99));
    wifi_has_request=1;assert(!wifi_hotspot_begin());assert(!wifi_hotspot_lease);
    wifi_has_request=0;assert(wifi_hotspot_begin());
    assert(wifi_hotspot_lease==1 && pokes==1);
}
''')
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-pthread","-DDISKOS_SERVER_BUNDLED","-I",str(header.parent),str(code),"-o",str(root/"bundled_admission")],check=True)
        subprocess.run([str(root/"bundled_admission")],cwd=root,check=True)
        print("PASS: bundled Hotspot obeys worker lease")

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
        for n in ("id", "sleep", "ip", "wpa_cli", "dnsmasq", "pidof", "rfkill", "wpa_supplicant"):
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
        crashed = case in ("supervisor_killed", "sd_crash", "managed_crash") or early_crash
        managed = "managed_" in case
        sd_session = case in ("sd_write", "sd_crash")
        success = case in ("cancel_address_add","cold_managed_switch", "managed_switch", "sd_write", "success", "configured_expiry", "until_exit", "offline_scan", "offline_disconnected", "offline_inactive", "offline_dhcp_running", "router_lost", "cold_success", "warm_no_lease", "offline_state_shift")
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
            (root/"flags").write_text("0x0\n")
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
        source = SOURCE.read_text()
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
        iface = b"eth0" if case == "wrong_interface" else b"wlan0"
        (stock/"cmdline").write_bytes(b"udhcpc\0-i\0" + iface + b"\0")
        def proc_stat(state):
            return "4242 (udhcpc) " + state + " " + " ".join(["1"]*18) + " 777\n"
        (stock/"stat").write_text(proc_stat("S"))
        supp=proc/"4243"
        supp.mkdir()
        (supp/"comm").write_text("wpa_supplicant\n")
        (supp/"stat").write_text(proc_stat("S").replace("4242 (udhcpc)","4243 (wpa_supplicant)"))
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
            source = source.replace("/proc/$client/", str(proc)+"/$client/")
            source = source.replace("/proc/$wpa_pid/", str(proc)+"/$wpa_pid/")
            source = source.replace("/proc/[0-9]*/stat", str(proc)+"/[0-9]*/stat")
            if cold:
                source = source.replace("/sys/class/rfkill/rfkill*",str(radio))
                source = source.replace("/sys/class/net/$iface/flags",str(root/"flags"))
            source = source.replace("set -eu", """set -eu
kill(){
    if [ "$#" = 2 ] && [ "$2" = 4242 ]; then
        case "$1" in
        -STOP) printf '%s' '${stopped}' > '${statpath}';;
        -CONT) printf '%s' '${running}' > '${statpath}';;
        *) return 1;;
        esac
    else command kill "$@"; fi
}
""".replace("${stopped}", proc_stat("T")).replace("${running}", proc_stat("S")).replace("${statpath}", str(stock/"stat")),1)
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
                child = subprocess.Popen(["sh",str(script),*args],env=env,
                                         stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
                try:
                    if (success and case != "cancel_address_add") or (crashed and not early_crash) or case in ("restore_fail","owner_lost","fence_release_fail","forward_changed","v6_forward_changed"):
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
                            assert (radio/"soft").read_text().strip()=="0"
                            assert (root/"flags").read_text().strip()=="0x1"
                        password = (ui_base/"password").read_text().strip()
                        assert len(password)==24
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
                                wait_file("http.private","URL http://192.168.4.1:8080/\nCODE "+"a"*32+"\n")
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
                        else:
                            assert (ui_base/"http.private").read_text().startswith("URL http://192.168.4.1:8080/\nCODE ")
                        if case=="owner_lost":
                            (supp/"stat").write_text((supp/"stat").read_text().replace("777","888"))
                        elif case=="forward_changed":
                            forwarding.write_text("1\n")
                        elif case=="v6_forward_changed":
                            forward6_iface.write_text("1\n")
                        elif case != "configured_expiry":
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
                    expected_error={"cold_hard_blocked":22,"cold_link_fail":22,"cold_supplicant_fail":23,
                                    "overlap":24,"config_fail":25,"dhcp_fail":26,"cold_dhcp_fail":26,
                                    "bad_ready":27,"dhcp_child_running":21,"config_saving_ignored":25,"add_reply_lost":25,"restore_fail":29,"owner_lost":29,"fence_release_fail":29}
                    if case in expected_error:
                        assert child.returncode == expected_error[case], (case,child.returncode,out,err)
                    if case == "sd_write":
                        assert child.returncode == 10
                    if crashed:
                        deadline = time.monotonic()+15
                        while time.monotonic()<deadline and (fence.exists() or ui_base.exists()):
                            time.sleep(.03)
                        assert not fence.exists() and not ui_base.exists(), (case,"watchdog recovery failed")
                        if sd_session or managed:
                            assert (root/"sd-recovered").exists()
                    if password: assert password not in out+err
                    assert (stock/"stat").read_text().split()[2]=="S"
                    assert not (ui_base/"password").exists() and not (ui_base/"http.private").exists()
                    final=json.loads(state.read_text())
                    assert not final["ip"], final
                    if cold:
                        assert (radio/"soft").read_text().strip()=="1"
                        assert (root/"flags").read_text().strip()=="0x0"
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
            if case=="success":
                assert first != session()  # repeated start, new random credential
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
    test_cold_worker_admission()
    test_station_rfkill_regression()
    test_station_process_probe()
    test_station_idle_dhcp()
    test_hotspot_admission_deadline()
    test_bundled_hotspot_admission()
    for case in ("success","config_fail","dhcp_fail","overlap","restore_fail"):
        test(case)
    for case in ("success","configured_expiry","until_exit","managed_switch","managed_crash","sd_write","supervisor_killed","sd_crash","config_fail","dhcp_fail","overlap","restore_fail","bad_ready","owner_lost","fence_release_fail","forward_changed","v6_forward_changed",
                 "offline_scan","offline_disconnected","offline_inactive","offline_dhcp_running",
                 "offline_dhcp_fail","offline_bad_snapshot","router_lost","wrong_interface","dhcp_child_running","cancel_address_add",
                 "warm_no_lease","offline_state_shift","config_saving_ignored","add_reply_lost","fence_start_crash","cold_fence_start_crash",
                 "cold_managed_switch","cold_success","cold_dhcp_fail","cold_hard_blocked","cold_link_fail","cold_supplicant_fail"):
        test(case, ui=True)
