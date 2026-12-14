#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""No production secrets; use a synthetic ELF header only for verifier tests."""
from pathlib import Path
import importlib.util
import re
import shutil
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("signer", repo / "tools/logisch-ota-sign.py")
signer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(signer)
version = re.search(r'^#define DISKOS_VERSION "([^"]+)"$', (repo / "ui/version.h").read_text(), re.M)[1]

with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    keys = d / "keys"
    subprocess.run(["sh", str(repo / "tools/logisch-ota-keys.sh"), str(keys)], check=True)
    ui = d / "test-only-not-executable"
    if len(sys.argv) == 2:
        shutil.copyfile(sys.argv[1], ui)
    elif len(sys.argv) == 1:
        ui.write_bytes(b"\x7fELF\x01\x01" + bytes(12) + b"\x08\x00" + bytes(44))
    else:
        raise SystemExit("Usage: logisch-ota-test.py [qualified-mq_ui]")
    out = d / "assets"
    signer.sign(ui, keys / "public", keys / "leaf.private.pem", version, out)
    assert sorted(p.name for p in out.iterdir()) == sorted("diskos-ota-" + n for n in signer.NAMES)
    bundle = d / "bundle"
    bundle.mkdir()
    for name in signer.NAMES:
        shutil.copyfile(out / ("diskos-ota-" + name), bundle / name)
    epoch = signer.version_epoch(version)
    def verify(key_floor=1, ui_floor=epoch):
        return subprocess.run(["sh", str(repo / "payload/diskos-verify.sh"),
            str(keys / "root.pub.pem"), str(key_floor), str(ui_floor),
            str(bundle), str(bundle / "mq_ui")], capture_output=True).returncode
    assert verify() == 0
    assert verify(ui_floor=epoch + 1) != 0
    assert verify(key_floor=2) != 0
    original = (bundle / "mq_ui").read_bytes()
    (bundle / "mq_ui").write_bytes(original[:-1] + bytes([original[-1] ^ 1]))
    assert verify() != 0
    (bundle / "mq_ui").write_bytes(original)
    assert verify() == 0
    try:
        signer.sign(ui, keys / "public", keys / "root.private.pem", version, d / "bad")
        raise AssertionError("wrong leaf accepted")
    except ValueError:
        assert not (d / "bad").exists()
    try:
        signer.sign(ui, keys / "public", keys / "leaf.private.pem", version, out)
        raise AssertionError("overwrite accepted")
    except ValueError:
        pass
print("OTA signature, wrong leaf, epoch floors, corruption and overwrite checks passed")
