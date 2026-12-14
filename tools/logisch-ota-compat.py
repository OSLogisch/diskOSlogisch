#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Conservative release gate for the initial 1.2.3 V2.57 bootstrap."""
from pathlib import Path
import re
import subprocess

REPO = Path(__file__).resolve().parents[1]
BASE = "b1c925063d92fb6a32fb36be195b61cb98cb74cc"
# These are installed in the read-only image, not shipped by mq_ui OTA.
# Conservatively include all payload and native boot sources. A changed
# installer may be compatible but must be reviewed explicitly, not silently
# published as if the read-only image were changed by an OTA.
FROZEN = ("payload", "src", "diskos_installer/imagebuild.py",
          "release-keys/root.pub.pem")


def git(*args):
    return subprocess.check_output(["git", *args], cwd=REPO, text=True).strip()


def main():
    changed = git("diff", "--name-only", BASE, "HEAD", "--", *FROZEN)
    if changed:
        raise SystemExit("Read-only bootstrap compatibility requires review; OTA blocked:\n" + changed)
    header = (REPO / "ui/version.h").read_text()
    match = re.search(r'^#define DISKOS_VERSION "([0-9]+\.[0-9]+\.[0-9]+)"$', header, re.M)
    if not match or tuple(map(int, match[1].split("."))) <= (1, 2, 3):
        raise SystemExit("OTA release must be newer than the initial flashed 1.2.3")
    print("Read-only bootstrap files and enrolled root unchanged; version newer than bootstrap")


if __name__ == "__main__":
    main()
