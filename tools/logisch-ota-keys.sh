#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run locally on a trusted machine, never in CI. Do not pass private keys to chat.
set -eu
umask 077
[ "$#" = 1 ] || { echo "Usage: sh tools/logisch-ota-keys.sh NEW_PRIVATE_DIRECTORY" >&2; exit 1; }
# mkdir must fail if the directory exists, to prevent accidental root rotation.
mkdir -m 700 -- "$1"
cd "$1"
openssl ecparam -name prime256v1 -genkey -noout -out root.private.pem
openssl ec -in root.private.pem -pubout -out root.pub.pem
openssl ecparam -name prime256v1 -genkey -noout -out leaf.private.pem
openssl ec -in leaf.private.pem -pubout -out leafpub.pem
python3 - <<'PY'
from pathlib import Path
import hashlib
pub = Path("leafpub.pem").read_bytes()
digest = hashlib.sha256(pub).hexdigest()
Path("keyauthz").write_bytes(
    ("diskos-keyauthz-v1\nkeyid=logisch-release-1\nkeyepoch=1\n"
     "role=tier-a\npubkey_sha256=" + digest + "\n").encode("ascii"))
PY
openssl dgst -sha256 -sign root.private.pem -out keyauthz.sig keyauthz
openssl dgst -sha256 -verify root.pub.pem -signature keyauthz.sig keyauthz
mkdir -m 700 public
cp root.pub.pem leafpub.pem keyauthz keyauthz.sig public/
echo "Created root + leaf keys. Back up root.private.pem OFFLINE."
echo "Only public/ may be copied to the repo. Never commit either private PEM."
echo "If using the GitHub release workflow, upload leaf.private.pem via gh secret set."
echo "Root fingerprint (SHA-256 of public PEM):"
sha256sum root.pub.pem
