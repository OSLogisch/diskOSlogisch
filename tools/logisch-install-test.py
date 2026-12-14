#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-only boot/installer regression; never opens USB or publishes firmware."""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo))
from diskos_installer import imagebuild


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def run(*args, env=None):
    return subprocess.run(args, env=env, check=True, capture_output=True, timeout=120)


def selected(record, helper):
    env = dict(os.environ, DISKOS_BOOT_SELECT=str(record))
    return subprocess.run(["sh", str(helper)], env=env, timeout=3).returncode == 0


def boot_matrix(work, selector, helper):
    # Test the real shell scripts with private paths and a synthetic probe
    # result. No /dev/mem, real boot script, NAND or actual player is run.
    probe = work / "probe"
    probe.write_text('#!/bin/sh\nprintf "%s\\n" "$TEST_PROBE"\nexit "$TEST_RC"\n')
    probe.chmod(0o700)
    cases = [
        ("0 0 0x00002000", "0", False, True),
        ("0 0 0x00000000", "0", False, False),
        ("1 0 0x00002000", "0", True, False),
        ("1 0 0x00000000", "0", True, True),
        ("T 0 0x00002000", "0", False, False),
        ("E 0 0x00002000", "0", False, False),
        ("0 1 0x00002000", "0", False, False),
        ("0 0 0xBAD", "0", False, False),
        ("0 0 0x00002000", "1", False, False),
        ("", "0", False, False),
    ]
    for i, (result, rc, default_stock, want_diskos) in enumerate(cases):
        root = work / str(i)
        root.mkdir()
        record, pref = root / "record", root / "default"
        if default_stock:
            pref.touch()
        env = dict(os.environ, DISKOS_BOOT_SELECT=str(record),
                   DISKOS_PREF_FILE=str(pref), DISKOS_DATA_MOUNT=str(root),
                   DISKOS_BOOTPROBE=str(probe), TEST_PROBE=result, TEST_RC=rc)
        run("sh", str(selector), "start", env=env)
        expected = b"diskos\n" if want_diskos else b"stock\n"
        check(record.read_bytes() == expected, f"Boot selector case {i}")
        check(selected(record, helper) == want_diskos, f"Shared reader case {i}")
        # A second invocation cannot change this boot's decision.
        env["TEST_PROBE"] = "0 0 0x00002000" if not want_diskos else "1 0 0x00002000"
        env["TEST_RC"] = "0"
        run("sh", str(selector), "start", env=env)
        check(record.read_bytes() == expected, "Boot decision was resampled")
    record = work / "malformed"
    check(not selected(record, helper), "Missing selector must choose stock")
    for data in (b"", b"diskos", b"diskos\n\n", b"stock\n", b"dis\0os\n"):
        record.write_bytes(data)
        check(not selected(record, helper), "Invalid selector must choose stock")
    record.unlink()
    target = work / "target"
    target.write_bytes(b"diskos\n")
    record.symlink_to(target)
    check(not selected(record, helper), "Symlink selector must choose stock")
    record.unlink()
    os.mkfifo(record)
    check(not selected(record, helper), "FIFO selector must choose stock without blocking")
    record.unlink()
    print("Boot matrix passed: default XOR Vol-Up, failed probe, invalid records, one decision per boot")


def elf_validation(work):
    # Minimal structural fixture (not a runnable program), plus mutations.
    # Real production ELF is checked again in image_roundtrip.
    ident = b"\x7fELF\x01\x01\x01" + bytes(9)
    header = struct.pack("<16sHHIIIIIHHHHHH", ident, 2, 8, 1, 0x400054,
                         52, 0, 0x70001407, 52, 32, 1, 0, 0, 0)
    ph = struct.pack("<8I", 1, 0, 0x400000, 0x400000, 88, 88, 5, 4096)
    valid = header + ph + bytes(4)
    path = work / "ui-fixture"
    path.write_bytes(valid)
    imagebuild._validate_ui_elf(str(path))
    def changed(offset, value, fmt="<I"):
        buf = bytearray(valid)
        struct.pack_into(fmt, buf, offset, value)
        return bytes(buf)
    invalid = [
        valid[:20], valid[:-1], changed(16, 1, "<H"), changed(18, 62, "<H"),
        changed(24, 0x500000), changed(28, 0), changed(44, 0, "<H"),
        changed(52, 3), changed(68, 0xffffffff), changed(72, 4),
        changed(76, 4), changed(80, 3), changed(32, 0xffffff00),
    ]
    for i, payload in enumerate(invalid):
        path.write_bytes(payload)
        try:
            imagebuild._validate_ui_elf(str(path))
        except imagebuild.BuildError as exc:
            check(exc.code == "E222", f"Unexpected error for ELF fixture {i}")
        else:
            raise RuntimeError(f"Malformed ELF fixture {i} was accepted")
    print("Installer ELF validation passed: complete header, load bounds, static entry, 13 malformed fixtures")


def extract(unsq, image, rel):
    return run(unsq, "-cat", str(image), rel).stdout


def image_roundtrip(stock, ui, work, root_key):
    # This is the same image builder the CLI calls before its USB flash.
    # A temporary directory holds the FiiO-derived image, never an artifact.
    out = work / "diskos.bin"
    expected_ota = imagebuild.resolve_ota_config(rootpub=str(root_key))
    check(expected_ota is not None, "OTA root missing")
    imagebuild.build_image(str(stock), str(ui), "public", str(out), str(work),
                           ota_rootpub=str(root_key))
    check(out.stat().st_size == imagebuild.IMG_SIZE, "Wrong final image size")
    _, unsq = imagebuild._squashfs_tools()
    for rel in ("usr/bin/mq_ui", "usr/bin/mq_player", "bin/busybox"):
        before = extract(unsq, stock, rel)
        after = extract(unsq, out, rel)
        check(bool(before) and before == after, f"Stock program changed: {rel}")
        print(f"Stock {rel}: byte-identical ({hashlib.sha256(after).hexdigest()})")
    patched = extract(unsq, out, "usr/project/fiio_init.sh")
    check(patched == imagebuild._patched_boot_bytes(
        extract(unsq, stock, "usr/project/fiio_init.sh")), "Boot hook differs from pinned patch")
    boot = work / "patched-boot.sh"
    boot.write_bytes(patched)
    run("sh", "-n", str(boot))
    for rel, name in imagebuild._BOOT_DECISION_FILES:
        check(extract(unsq, out, rel) == (repo / "payload" / name).read_bytes(),
              f"Boot payload changed: {name}")
    check(extract(unsq, out, "opt/diskos/mq_ui") == ui.read_bytes(), "Embedded UI mismatch")
    check(extract(unsq, out, "etc/diskos-ota/root.pub.pem") == root_key.read_bytes(),
          "Wrong root key in image")
    check(extract(unsq, out, "etc/diskos-ota/epochs") == expected_ota["epochs"],
          "Wrong epoch floor in image")
    check(extract(unsq, out, "etc/diskos-ota/diskos-verify.sh") ==
          (repo / "payload/diskos-verify.sh").read_bytes(), "Verifier mismatch")
    # Actual extracted selector bytes, not a separate implementation.
    selector, helper = work / "selector", work / "selected"
    selector.write_bytes(extract(unsq, out, "etc/init.d/S96diskos_select"))
    helper.write_bytes(extract(unsq, out, "opt/diskos/bin/diskos-selected"))
    matrix = work / "image-boot-matrix"
    matrix.mkdir()
    boot_matrix(matrix, selector, helper)
    print("Complete V2.57 image build + extraction verified; no USB operation performed")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--stock", type=Path)
    p.add_argument("--ui", type=Path)
    args = p.parse_args()
    if bool(args.stock) != bool(args.ui):
        p.error("--stock and --ui must be supplied together")
    with tempfile.TemporaryDirectory(prefix="logisch-install-") as td:
        work = Path(td)
        elf_validation(work)
        matrix = work / "source-boot-matrix"
        matrix.mkdir()
        boot_matrix(matrix, repo / "payload/S96diskos_select", repo / "payload/diskos-selected")
        if args.stock:
            key = repo / "release-keys/root.pub.pem"
            if not key.is_file():
                # Only before enrollment; never use a production private key in CI.
                keys = work / "test-keys"
                run("sh", str(repo / "tools/logisch-ota-keys.sh"), str(keys))
                key = keys / "root.pub.pem"
            build = work / "build"
            build.mkdir()
            image_roundtrip(args.stock.resolve(), args.ui.resolve(), build, key)


if __name__ == "__main__":
    main()
