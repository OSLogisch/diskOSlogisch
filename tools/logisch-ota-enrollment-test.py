#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test real installer enrollment without a device, production keys or network."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo))
from diskos_installer import imagebuild, bundle
from diskos_installer.errors import BuildError

def reject(call):
    try:
        call()
    except BuildError:
        return
    raise AssertionError("Invalid OTA enrollment accepted")

# Check Git's actual exclusion rules, including the exact documented git add paths.
def ignored(path):
    result = subprocess.run(["git", "check-ignore", "--no-index", "-q", path], cwd=repo)
    assert result.returncode in (0, 1)
    return result.returncode == 0

for name in ("root.pub.pem", "leafpub.pem", "keyauthz", "keyauthz.sig"):
    assert not ignored("release-keys/" + name), name
for name in ("root.private.pem", "leaf.private.pem", "unknown.pem"):
    assert ignored("release-keys/" + name), name
assert ignored("diskoslogisch-ota/public/root.pub.pem")
assert not ignored("payload/diskoslogisch-root.pub.pem")

with tempfile.TemporaryDirectory() as d:
    keys = Path(d) / "keys"
    cmd = ["sh", str(repo / "tools/logisch-ota-keys.sh"), str(keys)]
    subprocess.run(cmd, check=True)
    root = keys / "root.pub.pem"
    original = root.read_bytes()
    assert subprocess.run(cmd, capture_output=True).returncode != 0
    assert root.read_bytes() == original
    assert (keys / "root.private.pem").stat().st_mode & 0o077 == 0
    assert (keys / "leaf.private.pem").stat().st_mode & 0o077 == 0
    # Simulate a packaged installer containing ONLY the upstream key.
    def upstream_only(name, required=False):
        return str(root) if name == "diskos-root.pub.pem" else None
    with patch.dict(os.environ, {}, clear=True), patch.object(bundle, "data", upstream_only):
        assert imagebuild.resolve_ota_config() is None
        cfg = imagebuild.resolve_ota_config(rootpub=str(root))
        assert cfg["rootpub"] == original
        assert cfg["epochs"] == b"MIN_KEY_EPOCH=1\nMIN_UI_EPOCH=1002003\n"
        assert imagebuild.resolve_ota_config(no_ota=True) is None
        reject(lambda: imagebuild.resolve_ota_config(rootpub=str(root), no_ota=True))
        reject(lambda: imagebuild.resolve_ota_config(rootpub=str(keys / "root.private.pem")))
        for bad in ("1000000000", "１２", "-1", "1.2"):
            reject(lambda: imagebuild.resolve_ota_config(rootpub=str(root), min_ui_epoch=bad))
        cfg = imagebuild.resolve_ota_config(rootpub=str(root), min_ui_epoch=2000000)
        assert cfg["epochs"] == b"MIN_KEY_EPOCH=1\nMIN_UI_EPOCH=2000000\n"
    with patch.dict(os.environ, {}, clear=True), patch.object(bundle, "data",
            side_effect=lambda name, required=False: str(root) if name == "diskoslogisch-root.pub.pem" else None):
        assert imagebuild.resolve_ota_config()["rootpub"] == original
print("Fork public/private Git rules, key retention, installer trust separation and epoch limits passed")
