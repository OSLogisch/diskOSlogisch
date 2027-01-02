#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual publish guard without tags, secrets or GitHub writes."""
import runpy
from pathlib import Path
import subprocess
import sys
import tempfile

guard = Path(__file__).with_name("logisch-ota-release-guard.py")
validate = runpy.run_path(str(guard))["validate"]
sha = "a" * 40
env = {
    "GITHUB_REPOSITORY": "OSLogisch/diskOSlogisch",
    "GITHUB_EVENT_NAME": "push", "GITHUB_REF_TYPE": "tag",
    "GITHUB_REF_NAME": "v1.2.4", "GITHUB_REF": "refs/tags/v1.2.4",
    "GITHUB_SHA": sha, "QUALIFIED_SHA": sha,
}
validate(env, sha + "\n")
for changes in (
    {"GITHUB_REPOSITORY": "other/fork"},
    {"GITHUB_EVENT_NAME": "pull_request"},
    {"GITHUB_EVENT_NAME": "workflow_dispatch"},
    {"GITHUB_REF_TYPE": "branch"},
    {"GITHUB_REF": "refs/heads/main"},
    {"GITHUB_REF_NAME": "v01.2.4", "GITHUB_REF": "refs/tags/v01.2.4"},
    {"GITHUB_REF_NAME": "v1.2.3", "GITHUB_REF": "refs/tags/v1.2.3"},
    {"QUALIFIED_SHA": ""},
    {"QUALIFIED_SHA": "b" * 40},
    {"GITHUB_SHA": "a" * 7, "QUALIFIED_SHA": "a" * 7},
):
    try:
        validate({**env, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
test_env = {**env, "GITHUB_EVENT_NAME": "workflow_dispatch",
            "GITHUB_REF_NAME": "v1.3.0", "GITHUB_REF": "refs/tags/v1.3.0",
            "QUALIFIED_SHA": "", "SOFTWARE_TEST_RELEASE": "true"}
# A test release is explicitly authorized only for the two named versions.
# A normal pushed 1.3.1 tag still requires exact physical qualification.
for tag in ("v1.3.0", "v1.3.1"):
    approved = {**test_env, "GITHUB_REF_NAME": tag, "GITHUB_REF": "refs/tags/" + tag}
    validate(approved, sha + "\n")
    for changes in ({"SOFTWARE_TEST_RELEASE": "false"}, {"GITHUB_EVENT_NAME": "push"},
                    {"GITHUB_REF_NAME": "v1.3.2", "GITHUB_REF": "refs/tags/v1.3.2"},
                    {"GITHUB_REF_TYPE": "branch"}, {"GITHUB_SHA": "b" * 40}):
        try:
            validate({**approved, **changes}, sha + "\n")
        except ValueError:
            pass
        else:
            raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.2", "GITHUB_REF": "refs/tags/v1.3.2"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.3", "GITHUB_REF": "refs/tags/v1.3.3"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.11", "GITHUB_REF": "refs/tags/v1.3.11"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.12", "GITHUB_REF": "refs/tags/v1.3.12"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.13", "GITHUB_REF": "refs/tags/v1.3.13"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.14", "GITHUB_REF": "refs/tags/v1.3.14"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.15", "GITHUB_REF": "refs/tags/v1.3.15"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.16", "GITHUB_REF": "refs/tags/v1.3.16"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.17", "GITHUB_REF": "refs/tags/v1.3.17"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.18", "GITHUB_REF": "refs/tags/v1.3.18"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.19", "GITHUB_REF": "refs/tags/v1.3.19"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.20", "GITHUB_REF": "refs/tags/v1.3.20"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.21", "GITHUB_REF": "refs/tags/v1.3.21"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.22", "GITHUB_REF": "refs/tags/v1.3.22"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.23", "GITHUB_REF": "refs/tags/v1.3.23"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.24", "GITHUB_REF": "refs/tags/v1.3.24"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
pending = {**test_env, "GITHUB_REF_NAME": "v1.3.25", "GITHUB_REF": "refs/tags/v1.3.25"}
validate({**pending, "OWNER_TEST_APPROVED": "true"}, sha + "\n")
for changes in ({}, {"OWNER_TEST_APPROVED": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"},
                {"OWNER_TEST_APPROVED": "true", "SOFTWARE_TEST_RELEASE": "false"},
                {"OWNER_TEST_APPROVED": "true", "GITHUB_REF_NAME": "v1.3.26", "GITHUB_REF": "refs/tags/v1.3.26"}):
    try:
        validate({**pending, **changes}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError(changes)
for tag in ("v1.3.2", "v1.3.11", "v1.3.12", "v1.3.13", "v1.3.14", "v1.3.15", "v1.3.16", "v1.3.17", "v1.3.18", "v1.3.19", "v1.3.20", "v1.3.21", "v1.3.22", "v1.3.23", "v1.3.24", "v1.3.25"):
    try:
        validate({**test_env, "GITHUB_REF_NAME": tag, "GITHUB_REF": "refs/tags/" + tag,
                  "OWNER_TEST_APPROVED": "true", "GITHUB_EVENT_NAME": "push"}, sha + "\n")
    except ValueError:
        pass
    else:
        raise AssertionError("test approval cannot authorize an ordinary tag push")
for artifact in ("", sha, "b" * 40 + "\n", sha + "\nextra\n"):
    try:
        validate(env, artifact)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted invalid artifact identity")
with tempfile.TemporaryDirectory() as tmp:
    p = Path(tmp) / "SOURCE_COMMIT"
    p.write_text(sha + "\n", encoding="ascii")
    subprocess.run([sys.executable, str(guard), str(p)], env=env, check=True)
    p.unlink()
    assert subprocess.run([sys.executable, str(guard), str(p)], env=env).returncode != 0
    p.write_text("b" * 40 + "\n", encoding="ascii")
    assert subprocess.run([sys.executable, str(guard), str(p)], env=env).returncode != 0
print("PASS: release authorization, tag identity and artifact provenance; no publishing")
