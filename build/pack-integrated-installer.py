#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a source graphical installer with the matching verified MIPS UI."""
import argparse
import io
import json
import os
from pathlib import Path, PurePosixPath
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from diskos_installer import ui_payload

PREFIX = "diskoslogisch-beta/"
UI = PREFIX + "payload/mq_ui"
RECORD = PREFIX + "payload/" + ui_payload.RECORD


def pack(repo, artifact, output):
    repo, output = Path(repo).resolve(), Path(output).resolve()
    build = ui_payload.artifact_ui(artifact, ui_payload.source_commit(repo))
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=".installer-") as temp:
        work = Path(temp)
        ui = Path(ui_payload.stage_ui(build, work))
        source = work / "source.tar"
        target = work / "installer.tar.gz"
        with source.open("wb") as f:
            subprocess.run(["git", "-C", str(repo), "archive", "--format=tar",
                            "--prefix=" + PREFIX, build.commit], stdout=f, check=True)
        seen = set()
        with tarfile.open(source, "r") as original, tarfile.open(target, "w:gz", compresslevel=6) as out:
            for member in original:
                name = member.name
                parts = PurePosixPath(name).parts
                if (not parts or parts[0] != PREFIX.rstrip("/") or ".." in parts
                        or name in seen or not (member.isfile() or member.isdir())):
                    raise ValueError("Unexpected archive member: " + name)
                seen.add(name)
                if (name == RECORD or name.endswith((".key", ".sqfs", ".squashfs", ".zip"))
                        or any(p in ("signing", ".git") for p in parts)
                        or (name.endswith(".pem") and not name.endswith(("root.pub.pem", "leafpub.pem")))):
                    raise ValueError("Unexpected firmware, key or generated record: " + name)
                if name == UI:
                    member.size = build.size
                    member.mode = 0o755
                    with ui.open("rb") as f:
                        out.addfile(member, f)
                else:
                    out.addfile(member, original.extractfile(member) if member.isfile() else None)
            required = {UI, PREFIX + "install.sh", PREFIX + "diskos_installer/gui.py"}
            if not required <= seen:
                raise ValueError("Incomplete installer source archive")
            data = (json.dumps(build.record(), sort_keys=True, indent=2) + "\n").encode()
            record = tarfile.TarInfo(RECORD)
            record.size = len(data)
            record.mode = 0o644
            out.addfile(record, io.BytesIO(data))
        os.replace(target, output)
    print("Packaged graphical installer:", build.label(), output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifact", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--repo", type=Path, default=ROOT)
    args = parser.parse_args()
    pack(args.repo, args.artifact, args.out)
