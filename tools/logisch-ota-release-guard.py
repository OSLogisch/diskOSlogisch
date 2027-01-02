#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only release identity check, usable without signing keys or network."""
import os
from pathlib import Path
import re
import sys

SHA = re.compile(r"[0-9a-f]{40}")
TAG = re.compile(r"v(?:0|[1-9][0-9]{0,2})\.(?:0|[1-9][0-9]{0,2})\.(?:0|[1-9][0-9]{0,2})")

def validate(env, artifact):
    sha = env.get("GITHUB_SHA", "")
    tag = env.get("GITHUB_REF_NAME", "")
    if env.get("GITHUB_REPOSITORY") != "OSLogisch/diskOSlogisch":
        raise ValueError("Wrong repository")
    # 1.3.0/1.3.1 were authorized previously; 1.3.2, 1.3.11, 1.3.12, 1.3.13, 1.3.14, 1.3.15, 1.3.16 and 1.3.17, 1.3.18 and 1.3.19 and 1.3.20 and 1.3.21 and 1.3.22 and 1.3.23 and 1.3.24 and 1.3.25 require a positive
    # review by the owner on this run (checked by the release job).
    # Workflow gate verifies each pinned parent and release-only diff.
    # All other versions require exact physical qualification.
    event = env.get("GITHUB_EVENT_NAME")
    test_release = (event == "workflow_dispatch" and (tag in ("v1.3.0", "v1.3.1") or
                         (tag in ("v1.3.2", "v1.3.11", "v1.3.12", "v1.3.13", "v1.3.14", "v1.3.15", "v1.3.16", "v1.3.17", "v1.3.18", "v1.3.19", "v1.3.20", "v1.3.21", "v1.3.22", "v1.3.23", "v1.3.24", "v1.3.25") and env.get("OWNER_TEST_APPROVED") == "true"))
                    and env.get("SOFTWARE_TEST_RELEASE") == "true")
    if ((event != "push" and not test_release) or
            env.get("GITHUB_REF_TYPE") != "tag" or
            not TAG.fullmatch(tag) or env.get("GITHUB_REF") != "refs/tags/" + tag):
        raise ValueError("Release requires a canonical pushed version tag")
    if tuple(map(int, tag[1:].split("."))) <= (1, 2, 3):
        raise ValueError("Release must exceed initial bootstrap")
    if not SHA.fullmatch(sha) or (not test_release and env.get("QUALIFIED_SHA") != sha):
        raise ValueError("Exact commit has not been authorized for release")
    if artifact != sha + "\n":
        raise ValueError("Artifact source commit does not match release")

def main():
    if len(sys.argv) != 2:
        raise SystemExit("Usage: logisch-ota-release-guard.py SOURCE_COMMIT")
    try:
        validate(os.environ, Path(sys.argv[1]).read_text(encoding="ascii"))
    except (OSError, UnicodeError, ValueError) as exc:
        raise SystemExit(str(exc)) from None
    print("Release identity and explicit qualification match")

if __name__ == "__main__":
    main()
