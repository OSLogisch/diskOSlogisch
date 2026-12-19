# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest

from diskos_installer import imagebuild, ui_payload

ROOT = Path(__file__).resolve().parents[1]
COMMIT = "a" * 40


def elf(marker=b"NEW!"):
    ident = b"\x7fELF\x01\x01\x01" + bytes(9)
    header = struct.pack("<16sHHIIIIIHHHHHH", ident, 2, 8, 1, 0x400054, 52, 0,
                         0x70001407, 52, 32, 1, 0, 0, 0)
    ph = struct.pack("<8I", 1, 0, 0x400000, 0x400000, 88, 88, 5, 4096)
    return header + ph + marker


def artifact(folder, commit=COMMIT):
    folder.mkdir()
    for name, content in {"mq_ui": elf(), "SOURCE_COMMIT": (commit + "\n").encode(),
                          "mq_ui.manifest": b"fixture manifest\n"}.items():
        (folder / name).write_bytes(content)
    (folder / "SHA256SUMS").write_text("".join(
        hashlib.sha256(p.read_bytes()).hexdigest() + "  " + p.name + "\n"
        for p in sorted(folder.iterdir())), encoding="ascii")
    return ui_payload.artifact_ui(folder, commit)


class IntegratedUiTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.payload = self.root / "payload"
        self.payload.mkdir()
        (self.payload / "mq_ui").write_bytes(elf(b"OLD!"))

    def test_legacy_is_never_default(self):
        with self.assertRaisesRegex(imagebuild.BuildError, "old UI not selected"):
            ui_payload.bundled_ui(self.root)

    def test_integrated_exact_bytes_and_stage(self):
        build = artifact(self.root / "artifact")
        (self.payload / "mq_ui").write_bytes(build.path.read_bytes())
        (self.payload / ui_payload.RECORD).write_text(json.dumps(build.record()))
        self.assertEqual(ui_payload.bundled_ui(self.root).digest, build.digest)
        work = self.root / "work"
        work.mkdir()
        staged = Path(ui_payload.stage_ui(build, work))
        self.assertEqual(staged.read_bytes(), elf())
        build.path.write_bytes(elf(b"OLD!"))
        with self.assertRaises(imagebuild.BuildError):
            ui_payload.stage_ui(build, work)
        self.assertEqual(staged.read_bytes(), elf())
        (self.payload / "mq_ui").write_bytes(elf(b"OLD!"))
        with self.assertRaisesRegex(imagebuild.BuildError, "do not match"):
            ui_payload.bundled_ui(self.root)

    def test_artifact_rejects_wrong_commit_duplicate_and_tampering(self):
        build = artifact(self.root / "artifact")
        with self.assertRaisesRegex(imagebuild.BuildError, "commits differ"):
            ui_payload.artifact_ui(build.path.parent, "b" * 40)
        sums = build.path.parent / "SHA256SUMS"
        original = sums.read_text()
        sums.write_text(original + original)
        with self.assertRaisesRegex(imagebuild.BuildError, "duplicate"):
            ui_payload.artifact_ui(build.path.parent, COMMIT)
        sums.write_text(original)
        (build.path.parent / "mq_ui.manifest").write_text("changed")
        with self.assertRaisesRegex(imagebuild.BuildError, "SHA-256 mismatch"):
            ui_payload.artifact_ui(build.path.parent, COMMIT)

    def test_package_replaces_old_ui_without_untracked_files(self):
        (self.root / "install.sh").write_text("#!/bin/sh\n")
        (self.root / "diskos_installer").mkdir()
        (self.root / "diskos_installer/gui.py").write_text("# fixture\n")
        def git(*args):
            return subprocess.check_output(["git", "-C", str(self.root), *args], stderr=subprocess.DEVNULL)
        git("init", "-q")
        git("add", "payload", "install.sh", "diskos_installer")
        git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "fixture")
        commit = git("rev-parse", "HEAD").decode().strip()
        build = artifact(self.root / "artifact", commit)
        (self.root / "private.key").write_text("untracked")
        out = self.root / "installer.tar.gz"
        subprocess.run([sys.executable, str(ROOT / "build/pack-integrated-installer.py"),
                        str(build.path.parent), str(out), "--repo", str(self.root)], check=True)
        with tarfile.open(out) as tar:
            prefix = "diskoslogisch-beta/"
            self.assertEqual(tar.extractfile(prefix+"payload/mq_ui").read(), elf())
            self.assertEqual(json.load(tar.extractfile(prefix+"payload/"+ui_payload.RECORD)), build.record())
            self.assertNotIn(prefix+"private.key", tar.getnames())
            extracted = self.root / "extracted"
            extracted.mkdir()
            # The packer's public output contains only known regular paths.
            for name in ("payload/mq_ui", "payload/"+ui_payload.RECORD):
                dst = extracted / name
                dst.parent.mkdir(exist_ok=True)
                dst.write_bytes(tar.extractfile(prefix+name).read())
        self.assertEqual(ui_payload.bundled_ui(extracted).commit, commit)


if __name__ == "__main__":
    unittest.main()
