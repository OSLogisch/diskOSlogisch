# SPDX-License-Identifier: GPL-3.0-or-later
"""Bind the graphical installer's normal UI to the exact integrated beta build.

An artifact manifest provides integrity/source matching, not a signature or
hardware qualification. Raw --ui remains an explicit development override.
"""
import hashlib
import json
import re
import subprocess
import os
import tempfile
from dataclasses import dataclass
from pathlib import Path

from . import bundle, imagebuild

RECORD = "diskoslogisch-build.json"
FIRMWARE = "257"
_SHA = re.compile(r"[0-9a-f]{64}")
_COMMIT = re.compile(r"[0-9a-f]{40}")
_MAX_UI = 32 * 1024 * 1024


def refused(message):
    return imagebuild.BuildError(message, code="E102",
        action="Use the matching diskOSlogisch V2.57 beta installer or select its verified build folder")


@dataclass(frozen=True)
class UiBuild:
    path: Path
    commit: str
    digest: str
    size: int

    def record(self):
        return {"format": 1, "firmware": FIRMWARE, "source_commit": self.commit,
                "sha256": self.digest, "size": self.size}

    def label(self):
        return f"V2.57 beta · {self.commit[:7]} · SHA-256 {self.digest[:12]}"


def _read_text(path, limit):
    if path.is_symlink() or not path.is_file():
        raise refused(f"Missing regular build file: {path.name}")
    with path.open("rb") as f:
        data = f.read(limit + 1)
    if len(data) > limit:
        raise refused(f"Build file too large: {path.name}")
    return data.decode("utf-8")


def _sha(path):
    if path.is_symlink() or not path.is_file():
        raise refused(f"Missing regular UI file: {path.name}")
    h = hashlib.sha256()
    size = 0
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(256 * 1024), b""):
            size += len(chunk)
            if size > _MAX_UI:
                raise refused("UI exceeds the device verifier's 32 MiB limit")
            h.update(chunk)
    return h.hexdigest(), size


def _verified(path, commit, digest, size=None):
    if not isinstance(commit, str) or not _COMMIT.fullmatch(commit):
        raise refused("Invalid build source commit")
    if not isinstance(digest, str) or not _SHA.fullmatch(digest):
        raise refused("Invalid UI SHA-256")
    actual, length = _sha(path)
    if actual != digest or (size is not None and length != size):
        raise refused("UI bytes do not match the integrated build record")
    imagebuild._validate_ui_elf(str(path))
    return UiBuild(path.resolve(), commit, digest, length)


def bundled_ui(root=None):
    """Do not silently install the historical upstream payload from a checkout."""
    folder = Path(root or bundle.resource_root()) / "payload"
    try:
        if not (folder / RECORD).exists():
            raise refused("This installer has no integrated diskOSlogisch build (old UI not selected)")
        record = json.loads(_read_text(folder / RECORD, 4096))
        if (not isinstance(record, dict) or set(record) != {"format", "firmware", "source_commit", "sha256", "size"}
                or record["format"] != 1 or record["firmware"] != FIRMWARE
                or type(record["size"]) is not int or not 0 < record["size"] <= _MAX_UI):
            raise refused("Invalid integrated UI build record")
        ui = _verified(folder / "mq_ui", record["source_commit"], record["sha256"], record["size"])
        if (folder.parent / ".git").exists() and source_commit(folder.parent) != ui.commit:
            raise refused("Bundled UI belongs to a different checkout commit")
        return ui
    except (OSError, UnicodeError, ValueError) as exc:
        raise refused(f"Cannot verify bundled UI: {exc}") from exc


def source_commit(root=None):
    root = Path(root or bundle.resource_root())
    if (root / ".git").exists():
        try:
            commit = subprocess.check_output(["git", "-C", str(root), "rev-parse", "HEAD"],
                                             text=True, stderr=subprocess.DEVNULL, timeout=3).strip()
            if _COMMIT.fullmatch(commit):
                return commit
        except (OSError, subprocess.SubprocessError):
            pass
        raise refused("Cannot identify installer checkout")
    return bundled_ui(root).commit


def artifact_ui(folder, expected_commit):
    """Verify the existing regular-beta Actions artifact, not the diagnostic UI."""
    folder = Path(folder)
    try:
        commit = _read_text(folder / "SOURCE_COMMIT", 128).strip()
        if commit != expected_commit or not _COMMIT.fullmatch(commit):
            raise refused("Build and installer source commits differ")
        hashes = {}
        for line in _read_text(folder / "SHA256SUMS", 8192).splitlines():
            m = re.fullmatch(r"([0-9a-f]{64})  ([A-Za-z0-9][A-Za-z0-9._-]*)", line)
            if not m or m[2] in hashes:
                raise refused("Invalid or duplicate artifact checksum entry")
            hashes[m[2]] = m[1]
        for name in ("SOURCE_COMMIT", "mq_ui.manifest"):
            if name not in hashes or _sha(folder / name)[0] != hashes[name]:
                raise refused(f"Artifact SHA-256 mismatch: {name}")
        return _verified(folder / "mq_ui", commit, hashes.get("mq_ui"))
    except (OSError, UnicodeError, ValueError) as exc:
        raise refused(f"Cannot verify beta artifact: {exc}") from exc


def stage_ui(build, work):
    """Copy the exact verified bytes into the private build directory.
    Recheck the digest after selection so a changed external artifact cannot
    be substituted during image construction or confirmation.
    """
    path = Path(work) / "selected-mq_ui"
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=work, prefix=".ui-", delete=False) as out:
            temporary = Path(out.name)
            size = 0
            with build.path.open("rb") as src:
                for chunk in iter(lambda: src.read(256 * 1024), b""):
                    size += len(chunk)
                    if size > build.size:
                        raise refused("Selected UI changed during staging")
                    out.write(chunk)
        _verified(temporary, build.commit, build.digest, build.size)
        os.replace(temporary, path)
        return str(path)
    except OSError as exc:
        raise refused(f"Cannot stage selected UI: {exc}") from exc
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
