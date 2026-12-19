#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host integration with real ota.c and verifier, local-only wget fixture.
Never runs a MIPS binary or accesses a Disc, production keys, or GitHub.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
from unittest.mock import patch

repo = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("signer", repo / "tools/logisch-ota-sign.py")
signer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(signer)

# This is the immutable 1.2.3 WLAN bootstrap already flashed on the Disc.
BOOTSTRAP = "b1c925063d92fb6a32fb36be195b61cb98cb74cc"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--candidate", type=Path, help="exact cross-built candidate UI (never executed)")
args = parser.parse_args()
if args.candidate:
    args.candidate = args.candidate.resolve(strict=True)

def historical(path):
    return subprocess.check_output(["git", "-C", str(repo), "show", BOOTSTRAP + ":" + path])

DRIVER = r'''
#include "ota.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
int main(int argc,char **argv){
    if(argc!=10)return 99;
    ota_paths_t p=OTA_DEV;
    if(strcmp(p.latest_url,"https://api.github.com/repos/OSLogisch/diskOSlogisch/releases/latest") ||
       strcmp(p.dl_base,"https://github.com/OSLogisch/diskOSlogisch/releases/download"))return 98;
    p.updates=argv[1];p.rootpub=argv[2];p.epochs=argv[3];p.verifier=argv[4];
    p.data_root=argv[5];p.latest_url="https://fixture.invalid/latest";
    p.dl_base="https://fixture.invalid/download";
    char tag[40]={0};int bundle=0;
    if(ota_fetch_release(&p,tag,sizeof tag,&bundle)!=0 || !bundle || strcmp(tag,argv[7]))return 97;
    ota_prog_t pg={0};
    if(atoi(argv[9]))ota_request_cancel(&pg);
    int rc=ota_stage(&p,argv[6],tag,&pg);
    printf("stage=%d version=%s\n",rc,pg.version);
    if(rc!=atoi(argv[8]))return 96;
    if(rc==OTA_OK && (!ota_pending(&p,tag,sizeof tag)||strcmp(tag,argv[7]+1)))return 95;
    return 0;
}
'''

def run(*args, **kw):
    return subprocess.run(args, check=True, timeout=60, **kw)

def snapshot(path):
    return {p.name:p.read_bytes() for p in path.iterdir()}

with tempfile.TemporaryDirectory(prefix="logisch-transport-") as td:
    d = Path(td)
    # Use the production signer's normal checks against a private source version
    # fixture, not a modified production header or root key.
    fixture = d / "source"
    (fixture / "ui").mkdir(parents=True)
    (fixture / "payload").mkdir()
    shutil.copyfile(repo / "payload/diskos-verify.sh", fixture / "payload/diskos-verify.sh")
    keys = d / "keys"
    run("sh", str(repo / "tools/logisch-ota-keys.sh"), str(keys))
    source = d / "driver.c"
    source.write_text(DRIVER)
    driver = d / "driver"
    def compile_client(ui_dir, output):
        run("cc", "-std=gnu11", "-D_GNU_SOURCE", "-DSYSTEM_CORE_ONLY", "-O1",
            "-ffunction-sections", "-fdata-sections", "-I"+str(ui_dir),
            str(source), str(ui_dir/"ota.c"), str(ui_dir/"system.c"),
            "-Wl,--gc-sections", "-pthread", "-o", str(output))
    compile_client(repo/"ui", driver)
    mockbin = d / "bin"
    mockbin.mkdir()
    wget = mockbin / "wget"
    wget.write_text("""#!/bin/sh
set -eu
if [ "$1" = "-qO-" ]; then
    [ "$4" = "https://fixture.invalid/latest" ]
    exec cat "$OTA_FIXTURE/latest.json"
fi
[ "$1" = "-q" ] && [ "$6" = "-O" ]
case "$8" in https://fixture.invalid/download/*) ;; *) exit 1;; esac
asset=${8##*/}
[ "$asset" != "${FAIL_ASSET:-}" ] || exit 1
exec cp "$OTA_FIXTURE/$asset" "$7"
""")
    wget.chmod(0o700)
    epochs = d / "epochs"
    epochs.write_text("MIN_KEY_EPOCH=1\nMIN_UI_EPOCH=1002003\n")
    updates = d / "updates"
    def bundle(version, suffix, candidate=None, prefix=''):
        (fixture/"ui/version.h").write_text(f'#define DISKOS_VERSION "{version}"\n')
        ui = d / ("ui-"+prefix+version)
        # Valid ELF structure for signing/staging only. Never executed.
        ident = b"\x7fELF\x01\x01\x01" + bytes(9)
        ui.write_bytes(struct.pack("<16sHHIIIIIHHHHHH", ident,2,8,1,0x400054,52,0,
                       0x70001407,52,32,1,0,0,0) +
                       struct.pack("<8I",1,0,0x400000,0x400000,88,88,5,4096) + suffix)
        if candidate:
            shutil.copyfile(candidate, ui)
        out = d / (prefix+version)
        with patch.object(signer,"REPO",fixture):
            signer.sign(ui,keys/"public",keys/"leaf.private.pem",version,out)
        (out/"latest.json").write_text(json.dumps({"tag_name":"v"+version,
            "assets":[{"name":"diskos-ota-"+n} for n in signer.NAMES]}))
        return out
    first = bundle("1.2.4",b"abcd")
    second = bundle("1.2.5",b"efgh")
    third = bundle("1.2.6",b"ijkl")
    def stage(folder,running,tag,expected=0,cancel=False,fail="",root=None,
              client=driver,state_dir=updates,verifier=repo/"payload/diskos-verify.sh"):
        env=dict(os.environ,PATH=str(mockbin)+os.pathsep+os.environ["PATH"],
                 OTA_FIXTURE=str(folder),FAIL_ASSET=fail)
        run(str(client),str(state_dir),str(root or keys/"root.pub.pem"),str(epochs),
            str(verifier),str(d),running,tag,str(expected),
            str(int(cancel)),env=env)
    stage(first,"1.2.3","v1.2.4")
    pending=updates/"pending"
    first_bytes=snapshot(pending)
    # Old signed release must not install over the running version.
    stage(first,"1.2.4","v1.2.4",6)
    assert snapshot(pending)==first_bytes
    # Simulate successful boot promotion; boot selection itself is tested separately.
    pending.rename(updates/"good")
    (updates/"accepted").write_text("version=1.2.4\nepoch=1002004\n")
    stage(second,"1.2.4","v1.2.5")
    second_bytes=snapshot(pending)
    assert snapshot(updates/"good")==first_bytes
    stage(third,"1.2.4","v1.2.6",2,fail="diskos-ota-mq_ui")
    assert snapshot(pending)==second_bytes
    stage(third,"1.2.4","v1.2.6",1,cancel=True)
    assert snapshot(pending)==second_bytes
    binary=third/"diskos-ota-mq_ui"
    original=binary.read_bytes()
    binary.write_bytes(original[:-1]+bytes([original[-1]^1]))
    stage(third,"1.2.4","v1.2.6",7)
    assert snapshot(pending)==second_bytes
    binary.write_bytes(original)
    other=d/"other"
    run("sh",str(repo/"tools/logisch-ota-keys.sh"),str(other))
    stage(third,"1.2.4","v1.2.6",5,root=other/"root.pub.pem")
    assert snapshot(pending)==second_bytes
    stage(third,"1.2.4","v1.2.6")
    assert snapshot(updates/"good")==first_bytes
    assert not (updates/"incoming").exists() and not (updates/"pending.old").exists()
    assert (pending/"mq_ui").read_bytes()==original

    # Exercise the actual legacy client from the pinned bootstrap commit,
    # rather than assuming the updated client's success proves compatibility.
    # The current MIPS candidate is signed with disposable keys and streamed
    # through the old protocol + boot verifier. It is never run on the host.
    version = re.search(r'^#define DISKOS_VERSION "([^"]+)"$', (repo/"ui/version.h").read_text(), re.M)[1]
    old_version = re.search(rb'^#define DISKOS_VERSION "([^"]+)"$', historical("ui/version.h"), re.M)[1].decode()
    if signer.version_epoch(version) <= signer.version_epoch(old_version):
        raise AssertionError("Release candidate must exceed the installed WLAN bootstrap")
    legacy_dir = d/"legacy-ui"
    legacy_dir.mkdir()
    for name in ("ota.c", "ota.h", "system.c", "system.h", "config.h", "ota_policy.h"):
        (legacy_dir/name).write_bytes(historical("ui/"+name))
    legacy_verifier = d/"legacy-verifier.sh"
    legacy_verifier.write_bytes(historical("payload/diskos-verify.sh"))
    assert legacy_verifier.read_bytes() == (repo/"payload/diskos-verify.sh").read_bytes()
    legacy = d/"legacy-driver"
    compile_client(legacy_dir, legacy)
    released = bundle(version, b"new!", args.candidate, "legacy-direct-")
    boot_updates = d/"bootstrap-updates"
    def legacy_stage(running, expected=0, **kw):
        return stage(released,running,"v"+version,expected,client=legacy,
                     state_dir=boot_updates,verifier=legacy_verifier,**kw)
    legacy_stage(old_version)
    staged = boot_updates/"pending"
    staged_bytes = snapshot(staged)
    assert staged_bytes["mq_ui"] == (released/"diskos-ota-mq_ui").read_bytes()
    if args.candidate:
        assert staged_bytes["mq_ui"] == args.candidate.read_bytes()
    legacy_stage(version, 6)
    assert snapshot(staged) == staged_bytes
    legacy_stage(old_version, 2, fail="diskos-ota-mq_ui")
    assert snapshot(staged) == staged_bytes
    legacy_stage(old_version, 1, cancel=True)
    assert snapshot(staged) == staged_bytes
    print(f"Legacy WLAN bootstrap {old_version} -> {version}: exact staged bytes verified; downgrade/retry safe")
print("Actual OTA client: consecutive releases, wrong key, corrupted data, cancellation, network failure, preserved good/pending passed")
