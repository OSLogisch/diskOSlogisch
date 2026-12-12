#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare pinned V2.57 build inputs on a disposable build host, not the Disc.

No stock firmware or library is published. Existing official ZIPs may be
supplied instead of fetching. The installer verifies the whole package and
the extracted rootfs against its checked-in independent pins.
"""
import argparse
import hashlib
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from diskos_installer import firmware_catalogue, firmware_download, imagebuild

HEADER_URL = "https://ffmpeg.org/releases/ffmpeg-4.2.2.tar.xz"
HEADER_SHA = "cb754255ab0ee2ea5f66f8850e1bd6ad5cac1cd855d0a2f4990fb8c668b0d29c"


def sha256(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def prepare(out, supplied_zip=None, headers=False):
    out.mkdir(parents=True, exist_ok=True)
    if (out / "stock-v257").exists():
        raise RuntimeError("Use a fresh output directory (do not reuse an unverified sysroot)")
    fw = supplied_zip or pathlib.Path(firmware_download.download("257", deadline=240))
    firmware_catalogue.verify(fw, "257")
    print("Official V2.57 ZIP verified", flush=True)
    rootfs = out / "rootfs.squashfs"
    work = out / "extract"
    work.mkdir(exist_ok=False)
    imagebuild.extract_stock_rootfs(str(fw), str(rootfs), str(work))
    expected, size = imagebuild.PINNED_ROOTFS["257"]
    if rootfs.stat().st_size != size or sha256(rootfs) != expected:
        raise RuntimeError("V2.57 rootfs pin mismatch")
    print("V2.57 rootfs verified", flush=True)
    sysroot = out / "stock-v257"
    # Extract just the complete library directories and player; no device
    # nodes, services or writable stock data are needed for the host build.
    subprocess.run(["unsquashfs", "-no-progress", "-no-xattrs", "-d", str(sysroot),
                    str(rootfs), "lib", "usr/lib", "usr/bin/mq_player"], check=True)
    for rel in ("usr/bin/mq_player", "lib/ld-linux-mipsn8.so.1", "lib/libc.so.6",
                "usr/lib/libavformat.so.58", "usr/lib/libavcodec.so.58", "usr/lib/libavutil.so.56"):
        if not (sysroot / rel).is_file():
            raise RuntimeError("Missing stock input: " + rel)
    print("mq_player SHA256:", sha256(sysroot / "usr/bin/mq_player"), flush=True)
    if headers:
        archive = out / "ffmpeg-4.2.2.tar.xz"
        subprocess.run(["curl", "--fail", "--location", "--proto", "=https",
                        "--proto-redir", "=https", "--max-time", "180", "--max-filesize",
                        "50000000", "--output", str(archive), HEADER_URL], check=True)
        if sha256(archive) != HEADER_SHA:
            raise RuntimeError("FFmpeg header archive pin mismatch")
        print("FFmpeg 4.2.2 header archive verified", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--zip", type=pathlib.Path)
    parser.add_argument("--headers", action="store_true")
    args = parser.parse_args()
    prepare(args.output.resolve(), args.zip, args.headers)
