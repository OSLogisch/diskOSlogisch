#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Required V2.57 OTA boot/rollback regression using the pinned stock BusyBox.

The stock files are extracted into a temporary directory, never uploaded.
QEMU runs only the test harness's private-path boot scripts and applets;
no target UI, device, NAND, or production signing key is accessed.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))
from diskos_installer.imagebuild import PINNED_ROOTFS


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock", required=True, type=Path)
    args = parser.parse_args()
    stock = args.stock.resolve(strict=True)
    expected_hash, expected_size = PINNED_ROOTFS["257"]
    if stock.stat().st_size != expected_size:
        raise SystemExit("Unexpected V2.57 root filesystem size")
    h = hashlib.sha256()
    with stock.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    if h.hexdigest() != expected_hash:
        raise SystemExit("V2.57 root filesystem pin mismatch")
    for tool in ("unsquashfs", "qemu-mipsel-static", "openssl"):
        if not shutil.which(tool):
            raise SystemExit("Required OTA boot test dependency missing: " + tool)
    with tempfile.TemporaryDirectory(prefix="ota-stock-") as tmp:
        fw = Path(tmp) / "root"
        subprocess.run(["unsquashfs", "-no-progress", "-no-xattrs", "-d", str(fw),
                        str(stock), "bin/busybox", "lib", "usr/lib"], check=True, timeout=120)
        os.environ["DISKOS_FW_ROOT"] = str(fw)
        os.environ["DISKOS_FW_BASE"] = "257"
        sys.path.insert(0, str(REPO / "tests"))
        import test_boot_select
        bb = fw / "bin/busybox"
        if not test_boot_select._have_fw_ash():
            actual = hashlib.md5(bb.read_bytes()).hexdigest() if bb.is_file() else "missing"
            raise SystemExit("Pinned V2.57 BusyBox or QEMU unavailable; refusing skipped boot checks "
                             f"(BusyBox MD5: {actual})")
        # Report loader or emulator failures distinctly from the boot tests.
        # The firmware is already authenticated by the full rootfs SHA-256.
        probe = subprocess.run([test_boot_select.QEMU, "-L", str(fw), str(bb),
                                "sh", "-c", "printf '%s\n' stock-ash-ok"],
                               capture_output=True, text=True, timeout=20)
        if probe.returncode or probe.stdout.strip() != "stock-ash-ok":
            raise SystemExit(f"V2.57 BusyBox ash startup failed: {probe.returncode}: {probe.stderr}")
        print("Pinned V2.57 BusyBox shell started successfully", flush=True)
        suite = unittest.defaultTestLoader.loadTestsFromName("test_ota_boot")
        if suite.countTestCases() == 0:
            raise SystemExit("No OTA boot tests discovered")
        result = unittest.TextTestRunner(verbosity=2).run(suite)
        if not result.wasSuccessful() or result.skipped or result.testsRun == 0:
            raise SystemExit("OTA boot/rollback qualification failed or skipped")
        print("V2.57 OTA boot/rollback: all", result.testsRun, "tests executed successfully")


if __name__ == "__main__":
    main()
