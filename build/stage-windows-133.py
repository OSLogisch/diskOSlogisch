# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage only the exact CI-verified 1.3.3 MIPS UI and existing fork root.

The calling workflow verifies the immutable Actions archive digest before
extraction and commits these three derived files in its isolated checkout.
The original Windows blob guards then check both the source and frozen copies.
"""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from diskos_installer import imagebuild, ui_payload

SOURCE = "4a9b58f47092e059b8ab438273af8c47680f825a"


def main():
    if len(sys.argv) != 2:
        raise SystemExit("Usage: stage-windows-133.py extracted-artifact-directory")
    git = lambda *args: subprocess.check_output(["git", "-C", str(ROOT), *args])
    # Refuse any candidate other than the exact source already qualified.
    if subprocess.run(["git", "-C", str(ROOT), "merge-base", "--is-ancestor", SOURCE, "HEAD"]).returncode:
        raise SystemExit("Unexpected Windows packaging ancestry")
    permitted = {".github/workflows/windows-133.yml", "build/stage-windows-133.py",
                 "build/verify_git_blobs.py", "diskos_installer/imagebuild.py",
                 "tests/test_ota_option.py", "tests/test_windows_release_inventory.py"}
    changed = set(git("diff", "--name-only", SOURCE, "HEAD").decode().splitlines())
    if not changed <= permitted:
        raise SystemExit("Unexpected changes from qualified MIPS source: " + str(changed - permitted))
    if git("status", "--porcelain", "--untracked-files=all"):
        raise SystemExit("Windows packaging checkout must be clean")
    build = ui_payload.artifact_ui(Path(sys.argv[1]), SOURCE)
    key = git("show", SOURCE + ":release-keys/root.pub.pem")
    imagebuild._check_rootpub_pem(key)
    if key != (ROOT / "release-keys/root.pub.pem").read_bytes():
        raise SystemExit("Fork trust root differs from verified source")
    with tempfile.TemporaryDirectory() as temporary:
        stage = Path(temporary)
        verified = Path(ui_payload.stage_ui(build, stage))
        payload = ROOT / "payload"
        shutil.copyfile(verified, payload / "mq_ui")
        (payload / ui_payload.RECORD).write_text(
            json.dumps(build.record(), sort_keys=True) + "\n", encoding="ascii", newline="\n")
        (payload / "diskoslogisch-root.pub.pem").write_bytes(key)
        # Test the exact bundled layout without a checkout .git directory.
        test_payload = stage / "payload"
        test_payload.mkdir()
        for name in ("mq_ui", ui_payload.RECORD, "diskoslogisch-root.pub.pem"):
            shutil.copyfile(payload / name, test_payload / name)
        checked = ui_payload.bundled_ui(stage)
        if checked.record() != build.record():
            raise SystemExit("Bundled build record mismatch")
        config = imagebuild.resolve_ota_config(test_payload / "diskoslogisch-root.pub.pem")
        if config["rootpub"] != key or config["epochs"] != b"MIN_KEY_EPOCH=1\nMIN_UI_EPOCH=1003003\n":
            raise SystemExit("Wrong OTA trust configuration")
    print(build.label())


if __name__ == "__main__":
    main()
