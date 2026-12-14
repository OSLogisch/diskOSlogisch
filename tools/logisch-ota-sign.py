#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sign exactly the supplied MIPS binary with an authorized leaf key."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[1]
NAMES = ("keyauthz", "keyauthz.sig", "leafpub.pem", "update.manifest",
         "update.manifest.sig", "mq_ui")


def run(*args):
    return subprocess.check_output(args)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def version_epoch(v):
    if not re.fullmatch(r"(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})", v):
        raise ValueError("Expected canonical N.N.N with components 0..999")
    a, b, c = map(int, v.split("."))
    epoch = a * 1000000 + b * 1000 + c
    if epoch < 8:
        raise ValueError("Version below installed minimum epoch")
    return epoch


def sign(ui, keys, leaf, version, out):
    epoch = version_epoch(version)
    header = (REPO / "ui/version.h").read_text()
    versions = re.findall(r'^#define DISKOS_VERSION "([^"]+)"$', header, re.M)
    if versions != [version]:
        raise ValueError("Release version differs from source version.h")
    ui, keys, leaf, out = map(Path, (ui, keys, leaf, out))
    if out.exists():
        raise ValueError("Output already exists")
    if not ui.is_file() or ui.is_symlink() or not 20 <= ui.stat().st_size <= 33554432:
        raise ValueError("Invalid UI binary")
    data = ui.read_bytes()
    if data[:6] != b"\x7fELF\x01\x01" or data[18:20] != b"\x08\x00":
        raise ValueError("Not an ELF32 little-endian MIPS binary")
    root = keys / "root.pub.pem"
    for name in ("root.pub.pem", "keyauthz", "keyauthz.sig", "leafpub.pem"):
        f = keys / name
        if not f.is_file() or f.is_symlink() or f.stat().st_size > 8192:
            raise ValueError("Invalid public trust file: " + name)
    # Compare public DER, independent of PEM formatting.
    if run("openssl", "pkey", "-in", str(leaf), "-pubout", "-outform", "DER") != run(
            "openssl", "pkey", "-pubin", "-in", str(keys / "leafpub.pem"), "-outform", "DER"):
        raise ValueError("Private leaf does not match authorized public key")
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        stage = Path(tmp) / "bundle"
        stage.mkdir()
        for name in NAMES[:3]:
            shutil.copyfile(keys / name, stage / name)
        (stage / "mq_ui").write_bytes(data)
        (stage / "update.manifest").write_bytes(
            (f"diskos-update-v1\ncomponent=mq_ui\nepoch={epoch}\nversion={version}\n"
             f"size={len(data)}\nsha256={digest(data)}\nchannel=stable\n").encode("ascii"))
        run("openssl", "dgst", "-sha256", "-sign", str(leaf),
            "-out", str(stage / "update.manifest.sig"), str(stage / "update.manifest"))
        # Reuse the exact read-only verifier installed on the device.
        result = run("sh", str(REPO / "payload/diskos-verify.sh"), str(root),
                     "1", str(epoch), str(stage), str(stage / "mq_ui"))
        if not result.startswith(b"OK "):
            raise ValueError("Device verifier did not accept bundle")
        release = Path(tmp) / "release"
        release.mkdir()
        for name in NAMES:
            shutil.move(stage / name, release / ("diskos-ota-" + name))
        release.rename(out)
    print("Verified signed OTA version", version, "epoch", epoch)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--ui", type=Path, required=True)
    p.add_argument("--keys", type=Path, required=True)
    p.add_argument("--leaf", type=Path, required=True)
    p.add_argument("--version", required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    sign(a.ui, a.keys, a.leaf, a.version, a.out)


if __name__ == "__main__":
    main()
