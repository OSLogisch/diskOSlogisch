#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Wrap the six unchanged signed OTA assets in a single offline update file."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[1]
MAGIC = b"DLOCAL1\n"
NAMES = ("keyauthz", "keyauthz.sig", "leafpub.pem", "update.manifest",
         "update.manifest.sig", "mq_ui")
CAPS = (8192, 4096, 4096, 8192, 4096, 32 * 1024 * 1024)


def pack(assets, root, out):
    assets, root, out = map(Path, (assets, root, out))
    if out.exists() or out.is_symlink():
        raise ValueError("Output already exists")
    # Verify the exact bytes that will be packed, not mutable input paths.
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        parts = []
        for name, cap in zip(NAMES, CAPS):
            src = assets / ("diskos-ota-" + name)
            if src.is_symlink() or not src.is_file():
                raise ValueError("Missing or nonregular asset: " + name)
            with src.open("rb") as f:
                data = f.read(cap + 1)
            if not 0 < len(data) <= cap:
                raise ValueError("Invalid asset size: " + name)
            (d / name).write_bytes(data)
            parts.append(data)
        result = subprocess.check_output(["sh", str(REPO / "payload/diskos-verify.sh"),
            str(root.resolve(strict=True)), "1", "1", str(d), str(d / "mq_ui")])
        if not result.startswith(b"OK "):
            raise ValueError("Device verifier did not accept bundle")
        # Exclusive creation; remove only our incomplete file if writing fails.
        f = out.open("xb")
        try:
            with f:
                f.write(MAGIC + struct.pack("<6I", *map(len, parts)))
                for data in parts:
                    f.write(data)
                f.flush()
                os.fsync(f.fileno())
        except BaseException:
            out.unlink()
            raise
    print("Verified local OTA package:", out)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--assets", type=Path, required=True)
    p.add_argument("--root", type=Path, default=REPO / "release-keys/root.pub.pem")
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    pack(a.assets, a.root, a.out)
