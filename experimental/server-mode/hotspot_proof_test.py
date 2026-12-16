"""Host-only lifecycle regression: no radio, root, SD or actual DHCP changes."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

SOURCE = Path(__file__).with_name("hotspot-proof.sh")
MOCK = r'''#!/usr/bin/env python3
import json, os, pathlib, sys, time
p = pathlib.Path(os.environ["MOCK_STATE"])
s = json.loads(p.read_text())
a = sys.argv[1:]
name = pathlib.Path(sys.argv[0]).name
case = os.environ["MOCK_CASE"]
def save():
    p.write_text(json.dumps(s))
def reply(msg="OK"):
    save()
    print(msg)
if name == "id":
    print(0)
elif name == "sleep":
    time.sleep(.12 if a == ["1"] else .025)
elif name == "ip":
    if "route" in a:
        print("192.168.0.0/16 dev wlan0" if case == "overlap" else "192.168.1.0/24 dev wlan0")
    elif "show" in a:
        print("inet 192.168.1.20/24")
        if s["ip"]: print("inet 192.168.4.1/24")
    elif "add" in a:
        s["ip"] = True
        save()
    elif "del" in a:
        s["ip"] = False
        save()
    else: sys.exit(2)
elif name == "wpa_cli":
    a = a[2:]
    cmd = a[0]
    if cmd == "status":
        mode = "AP" if s["selected"] == 7 else "station"
        print("id=%s\nmode=%s\nwpa_state=COMPLETED\nfreq=2437\nip_address=192.168.1.20" % (s["selected"], mode))
    elif cmd == "get_capability":
        print("IBSS AP")
    elif cmd == "get":
        print(s["update"])
    elif cmd == "set":
        s["update"] = int(a[2]); reply()
    elif cmd == "list_networks":
        print("network id / ssid / bssid / flags")
        for i in ([0, 1, 2, 7] if s["ap"] else [0, 1, 2]):
            print("%s\tmock\tany\t%s" % (i, "[CURRENT]" if i == s["selected"] else "" if i in s["enabled"] else "[DISABLED]"))
    elif cmd == "add_network":
        s["ap"] = True; reply("7")
    elif cmd == "set_network":
        reply("FAIL" if case == "config_fail" and a[2] == "frequency" else "OK")
    elif cmd == "select_network":
        n = int(a[1])
        if n == 0 and case == "restore_fail": reply("FAIL")
        else:
            s["selected"] = n; s["enabled"] = [n]; reply()
    elif cmd == "enable_network":
        s["enabled"].append(int(a[1])); reply()
    elif cmd == "remove_network":
        s["ap"] = False
        s["enabled"] = [i for i in s["enabled"] if i != 7]
        reply()
    else: sys.exit(2)
elif name == "dnsmasq":
    if case == "dhcp_fail": sys.exit(1)
    time.sleep(120)
elif name == "server-preview":
    print("URL http://192.168.4.1:8080/", flush=True)
    print("CODE " + "a"*32, flush=True)
    time.sleep(120)
else:
    sys.exit(2)
'''

def test(case):
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        base, stage, bins = root/"proof", root/"stage", root/"bin"
        stage.mkdir()
        bins.mkdir()
        (stage/"music").mkdir()
        mock = bins/"mock"
        mock.write_text(MOCK)
        mock.chmod(0o700)
        for n in ("id", "sleep", "ip", "wpa_cli", "dnsmasq"):
            (bins/n).symlink_to(mock)
        # The real script rejects symlinked server binaries.
        (stage/"server-preview").write_text(MOCK)
        (stage/"server-preview").chmod(0o700)
        state = root/"mock.json"
        initial = dict(selected=0, update=1, enabled=[0,1], ip=False, ap=False)
        state.write_text(json.dumps(initial))
        mounts, forwarding = root/"mounts", root/"forward"
        mounts.write_text("tmpfs /tmp tmpfs rw 0 0\ntmpfs %s tmpfs rw 0 0\n" % (stage/"music"))
        forwarding.write_text("0\n")
        source = SOURCE.read_text()
        for old, new in (("/tmp/diskos-hotspot-proof",base),
                         ("/tmp/diskos-server-preview",stage),
                         ("/proc/mounts",mounts),
                         ("/proc/sys/net/ipv4/ip_forward",forwarding)):
            assert old in source
            source = source.replace(old, str(new))
        script = root/"proof.sh"
        script.write_text(source)
        env = dict(os.environ, PATH=str(bins)+":"+os.environ["PATH"],
                   MOCK_CASE=case, MOCK_STATE=str(state))
        def run(*args):
            return subprocess.run(["sh",str(script),*args],env=env,
                                  capture_output=True,text=True,timeout=25)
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
            assert "AP_ACTIVE" in result.stdout and "Station restored" in result.stdout
        if case == "config_fail":
            assert "AP_ACTIVE" not in result.stdout
        assert run("run","30").returncode != 0  # one-shot lock
        print(case, "passed")

if __name__ == "__main__":
    subprocess.run(["sh","-n",str(SOURCE)],check=True)
    for case in ("success","config_fail","dhcp_fail","overlap","restore_fail"):
        test(case)
