# diskOSlogisch WLAN releases

The app now checks this fork's public GitHub Releases. Never use the official
diskOS private keys, never share a private key in chat, and never publish a
private key in Git. The release process is disabled by default.

## One-time enrollment (trusted local computer, Linux/WSL)

Use a checkout of `experimental/server-mode`, with openssl, python3, git and the
authenticated GitHub CLI (`gh auth login`). Create a GitHub Actions environment
named `diskoslogisch-release` in repository Settings > Environments. Restrict
deployment to reviewed version tags, and require an independent approval where
the GitHub plan supports that. Restrict write access to the repository and tags.

Run from the repository root. The key-generation command intentionally refuses an existing directory. If you already generated the keys, skip that command and reuse the same public/ directory.

```sh
sh tools/logisch-ota-keys.sh "$HOME/diskoslogisch-ota"
mkdir -p release-keys
for file in root.pub.pem leafpub.pem keyauthz keyauthz.sig; do
  cp "$HOME/diskoslogisch-ota/public/$file" release-keys/
done
git add release-keys/root.pub.pem release-keys/leafpub.pem \
  release-keys/keyauthz release-keys/keyauthz.sig
git commit -m "Enroll diskOSlogisch public OTA trust"
git push origin experimental/server-mode
gh secret set DISKOS_OTA_LEAF_PRIVATE --repo OSLogisch/diskOSlogisch \
  --env diskoslogisch-release < "$HOME/diskoslogisch-ota/leaf.private.pem"
gh variable set DISKOS_OTA_ROOT_SHA256 --repo OSLogisch/diskOSlogisch \
  --env diskoslogisch-release --body "$(sha256sum release-keys/root.pub.pem | cut -d' ' -f1)"
```

Keep the root private key backed up offline (prefer encrypted storage).
The root private key must NEVER enter GitHub Actions. Only the leaf private
key is placed in an environment secret. Do not run the signing job on
unreviewed commits; the job has access to that leaf key. Keep a secure backup
of the leaf for recovery, and do not routinely regenerate either key.

**Existing signing environment:** reuse the original `diskoslogisch-release`
environment and its enrolled leaf secret and root fingerprint. Keep the old repository
variable `DISKOS_OTA_RELEASE_ENABLED` disabled and prevent unqualified historical
workflows from accessing signing credentials. The current release pipeline keeps
its separate V2 enable flag and exact-source checks.
Restrict version-tag creation and deletion with repository rules. These are
administrative actions, not effects of committing this document.

Set the **repository-level** Actions variable DISKOS_OTA_RELEASE_V2_ENABLED to
`true` only when ready to authorize signed release publication. Until then, the
publish job is skipped even if a tag is pushed.

## First installation

A UI compiled from this fork and the matching installer are required. After
normal device qualification, use the official unmodified firmware archive
matching the installed stock base (currently V2.57) and explicitly bake the
public root key from this enrollment. Use the source revision corresponding to the qualified binary. The default floor is 1002003 for version 1.2.3. For any newer bootstrap, explicitly set DISKOS_MIN_UI_EPOCH to its version-derived epoch (e.g. 2000000 for 2.0.0) before invoking the installer. The fork no longer implicitly trusts the original bundled diskOS key:

```sh
./diskos-installer install --firmware SNOWSKY_DISC_update_*.zip \
  --ui /path/to/qualified/mq_ui --ota-key release-keys/root.pub.pem
```

Follow INSTALL.md's prerequisites, backup and recovery guidance. Do not flash
an unqualified preview. The installed UI version is read from ui/version.h.
Until the first flash and real-device verification are complete, no WLAN
update is claimed to be device-qualified. The root fingerprint must match the
release environment variable. The stock firmware and original project OTA
trust are distinct from this fork.

## Publish an update

1. Integrate and review the source changes, keep the fork's repository URL
   and version independent of upstream.
2. Bump DISKOS_VERSION in ui/version.h to a strictly newer canonical N.N.N
   (components 0..999); the signed anti-rollback epoch is
   major * 1000000 + minor * 1000 + patch. Start above the installed version.
3. Commit and push to the integration branch with the draft PR open; inspect the native and target tests. After hardware qualification, merge the reviewed integration history into `main` (preserve ancestry; no squash). Only tag that reviewed main commit. The exact release commit (including any merge commit) must itself be hardware-qualified; a tested PR head is not interchangeable with a different main SHA.
   The initial bootstrap is 1.2.3; the first OTA must be strictly newer.
   The release gate compares read-only payloads, boot sources, image builder
   and enrolled root key with the qualified bootstrap commit. Any difference
   blocks publication for explicit compatibility review. This is conservative,
   not a complete proof that all future app changes are backward-compatible.
   Complete hardware qualification, including playback and OTA rollback.
4. Only after authorizing publication, create a matching version tag on that
   reviewed commit and push it. E.g. if ui/version.h is 2.0.0:

```sh
git tag v2.0.0
git push origin v2.0.0
```

The tag workflow re-runs the full native/theme and V2.57 target builds, server proof, Chromium/WebKit tests and native server screenshots for the exact tagged source.
The MIPS build also exercises the **actual 1.2.3 bootstrap WLAN client**, built
from its pinned historical source, and stages the exact candidate binary through
the historical read-only verifier using disposable signing keys. It verifies the
retained binary, equal-version refusal, failed transfer and cancellation. This
checks protocol compatibility without running the target binary on a real Disc.
The required V2.57 boot test additionally runs the stock BusyBox under QEMU
with private test paths and exercises first-update acceptance, anti-rollback,
explicit Go back, and retained-bundle failures; missing emulation dependencies
fail the qualification instead of silently skipping it.
The native release gate also runs the full installer suite with Tk and its host
USB/SquashFS test dependencies.

Set the protected release environment's `DISKOS_OTA_QUALIFIED_SHA` to the exact full commit SHA only after physical device acceptance. Publication fails closed if it is missing or differs from the tag. Keep signing credentials environment-scoped and prevent unqualified historical workflows from using that environment. Its gated publish job checks the public root fingerprint,
the build artifact checksums and version monotonicity, signs the six OTA assets
using the authorized leaf, and verifies them with payload/diskos-verify.sh.
It packages the offline asset from the same verified bytes, uploads a draft release, downloads every asset to compare exact bytes, then
makes it the latest release. An existing release is never overwritten. If a
draft upload fails, inspect it manually; never bypass verification. Ordinary
pushes and pull requests do not publish.

On the Disc: Settings > Device > Update diskOS, install the verified update,
then use Keep or Go back. An app update does not change the stock firmware,
baked root key, boot scripts, or image-level dependencies. Those changes may
require a full flash. The embedded public root key is permanent for this image;
keep its private counterpart backed up offline. A replacement leaf can be
root-authorized, but the baked minimum key epoch cannot revoke the previous
leaf through an ordinary app update. Loss of the root, a compromised trust
anchor, new incompatible stock firmware or changes to the boot verifier may
require recovery/reinstallation. Test the first OTA on a real Disc before
relying on the channel. This is not a replacement for hardware testing.

## Offline app update (SD card)

Starting with a build containing the **Local diskOS Update** menu, download
`diskos-update.dos` from a signed fork release and copy it to the root of the
microSD card (no ZIP extraction). Return the Disc to Local source, pause
playback, and open Settings > Device > Local diskOS Update. Confirm the
import; only the verified version is staged. Restart when prompted, test
playback and connectivity, then Keep or Go back. Cancellation before commit
leaves an earlier pending bundle intact. After staging, the SD file is no
longer needed. Remove it after installation to avoid accidentally trying
an equal-version update. The **Stock Update Guide** is unrelated.

A released bundle includes the same six signed assets as before, plus the
optional offline container. Existing six-asset releases can be repacked on
any trusted computer without a private key:

```sh
python3 tools/logisch-ota-pack-local.py --assets path/to/six-assets --out diskos-update.dos
```

The packer verifies against the enrolled public root. The installed read-only
verifier independently validates the captured bytes when importing and again
at boot, including anti-rollback floors and rejected hashes. The fixed
container has `DLOCAL1` followed by LF, six little-endian uint32 lengths and
six byte streams in OTA asset order; no filenames, scripts or archive paths.
Each entry is bounded, no network is needed, and only internal staging is
written. The SD I/O lease prevents a competing USB/server storage handoff
while the import file is open. A card removal/read failure refuses staging;
valid bytes already fully copied can be verified independently of the card.
No change to the read-only boot hook, key or firmware updater is required.

**Existing installations without the Local diskOS Update row cannot import
this package.** Install the first compatible build through verified WLAN OTA
or the matching USB installer. The current SD-import implementation has
software qualification only, not real-device validation.

## Upstream merges

Use a separate upstream integration branch and preserve the fork-specific OTA
URL, public trust, version scheme and release workflow. Merge only after
reviewing conflicts, especially IPC, playback/queue, UI and installer changes.
Re-run native, target, signature and physical-device tests.

### One-time 1.3.0 WLAN test (owner-authorized)

The 1.3.0 software-qualified test is explicitly authorized without physical
Disc acceptance. Its parent
must be the previously tested commit f675a15f0fea9159e6186811b4d7b3b2dd06ad91.
Only release orchestration/checks/documentation may differ. The regular native,
MIPS, installer, OTA and server qualification jobs still run for the tagged
commit; the enable flag, protected signing environment, enrolled root hash,
private leaf matching, byte verification and no-overwrite checks remain required.
The release notes and title identify it as hardware-unvalidated. It must be
GitHub latest (not a prerelease), because the installed 1.2.3 client reads only
the latest release endpoint. Other releases retain physical qualification, except the separately authorized 1.3.1 test below.


For v1.3.0 only, the signing-only recovery workflow can reuse the already
qualified artifact from run 50543600312 (attempt 2), without recompiling. The unpublished tag is corrected once to the release-only
workflow commit so the original tag-only protected environment can be used. It verifies the exact source diff, all prerequisite jobs, the artifact identity and
digest, the enrolled key and signed bytes, and uses the original protected
environment. Hardware acceptance remains outstanding.

### One-time 1.3.1 WLAN test (owner-authorized)

The owner explicitly authorized a hardware-unvalidated 1.3.1 test on 20 December
2026 (Sydney time). The tag must be a direct child of candidate
`65004e8f828d8e6d21178359b0541c73b700e073` with changes limited to the
reviewed release orchestration, its guard/tests and this documentation. The
new one-time workflow creates the 1.3.1 tag without replacing any existing tag
and dispatches the full release qualification. All native, installer, MIPS,
emulated boot, browser and server proof jobs must succeed for that exact tag.
Existing root fingerprint, leaf authorization, signature verification and
protected signing environment remain mandatory. Release notes explicitly
identify the missing physical hotspot and SD-write acceptance. No future
version inherits this exception.


### One-time 1.3.2 WLAN test (pending owner approval)

The 1.3.2 test candidate is `64c9966a9f05ed3b7a1600c2b3cfef1bb1d23fc9`. Its
direct release-only child must pass the entire existing native, installer,
MIPS, emulated boot, browser and server-proof qualification. The version
tag is created only once and must never overwrite an existing version.
Physical hotspot and SD write acceptance remain outstanding. The protected
`diskoslogisch-release` environment must be approved by OSLogisch for this
exact run; before signing, the publish job independently checks the GitHub
review history for an approved owner review of that environment. A missing
or failed review check blocks signing and publication. The root fingerprint,
leaf authorization, signed byte verification, version monotonicity and
ordinary exact-physical-qualification policy remain unchanged. No later
version inherits this test-only route.


### One-time 1.3.11 WLAN test (pending owner approval)

The integrated candidate is `54e6bfa6788c93ab5b021140bd18587834132eb1` (development source
`1970996d21848dd88590e6a5a2f114cda03f6af9`). Its direct release-only child
must complete the full existing native, installer, MIPS, emulated boot/rollback,
browser and server-proof qualification. Physical device acceptance remains outstanding.
The owner must positively approve the protected `diskoslogisch-release` environment
for this exact workflow run, independently checked against the GitHub approval record
before signing. The existing root fingerprint, leaf authorization, signature checks,
artifact provenance, monotonic version, and draft download checks remain mandatory.
The WLAN release is explicitly labeled hardware-unvalidated and marked latest only
for compatibility with the installed device updater. No later version inherits this
one-time test-only route, and ordinary pushed tags still require exact physical qualification.

### One-time 1.3.12 WLAN test (owner-authorized; signing review required)

The owner explicitly requested publication of 1.3.12 as a WLAN test despite
outstanding physical device acceptance. The release-only child of
`8fc8fd88470cf7d304ebba27ea69e8ed11140f5e` must pass all existing qualification jobs and obtain an
approved review of the protected signing environment by OSLogisch on this
exact run. The release is labeled hardware-unvalidated and made latest only
for compatibility with the installed updater. No ordinary release gate is relaxed.


### One-time 1.3.13 WLAN test (pending owner approval)

The owner requested a WLAN update on 28 December 2026 (Sydney time). The direct
release-only child of `b39e24647e03d87c830500b6401791c5dac3a847` must pass all existing qualification jobs and obtain an approved review of the
protected signing environment by OSLogisch on this exact run. Physical device
acceptance remains outstanding. The release is labeled hardware-unvalidated and
made latest only for compatibility with the installed updater. The enrolled key,
artifact provenance, signatures, version monotonicity and ordinary release gates
remain mandatory. No later version inherits this one-time route.


### One-time 1.3.14 WLAN test (pending owner approval)

The owner requested a WLAN update on 28 December 2026 (Sydney time). The direct
release-only child of `c9ea3b1464babdb99e98ae34b38909d56be7cc0a` must pass all existing qualification
jobs and obtain an approved review of the protected signing environment by
OSLogisch on this exact run. Physical device acceptance remains outstanding.
The release is labeled hardware-unvalidated and made latest only for compatibility
with the installed updater. Existing enrolled-key, artifact provenance, signature,
version monotonicity and ordinary release gates remain mandatory. This one-time
route does not authorize future versions.


### One-time 1.3.15 WLAN test (pending owner approval)

The owner requested that 1.3.15 include the library progress polling optimization
on 29 December 2026 (Sydney time). The direct release-only child of
`7ee753f1c45cd124a306e53d73bb9f25e7c5c556` must pass all existing qualification jobs and obtain the approved
OSLogisch review of the protected signing environment for that exact run. The
orchestrator retires only the superseded, still-waiting 1.3.14 review (run
52279779715), retaining the original tag and all artifacts. Prior completed
releases are unchanged. Physical device acceptance is outstanding. All enrolled-key,
artifact, signature, anti-rollback and publication checks remain required. This
one-time route does not authorize later versions.

### One-time 1.3.16 WLAN test (pending owner approval)

Supersedes the failed 1.3.15 qualification (WebKit artwork loading). Pinned
source `697e9a4f7df3165a80a0ee7b4e16c3b643be80c8` retains the previous optimizations and fixes the
artwork request lifecycle. All automated release gates and protected signing
review remain mandatory; physical Disc acceptance remains unvalidated.

### One-time 1.3.17 WLAN test (pending owner approval)

Supersedes 1.3.16, which passed both real-browser tests but failed the
Node artwork-cache smoke harness (missing browser globals). Source `71e1f7bf7236d0d4f00b174017588c55dad5387a`
updates that harness and preserves all checks, including cancellation, cache
invalidation, missing artwork and same-origin validation. Physical acceptance
remains unvalidated; protected signing approval is still required.

### One-time 1.3.18 WLAN test (pending owner approval)

Supersedes the failed 1.3.17 WebKit run. Source `67397af6809826e55e14d21a52bdcff0e9df85c3`
finishes the active artwork transfer across view changes and checks cache
completion before reload. Protected signing review and all software gates
remain required. Physical Disc acceptance is outstanding.

### One-time 1.3.19 WLAN test (pending owner approval)

Pinned source `10a81e191ded967e94a50ced6462947610d1ac38` includes the native FLAC scanner and release-type
fix from `7856a2261159c15fc9716b22a6cf4555fd7683ef`, plus the full-library rebuild regression test.
All automated qualification and protected signing checks remain mandatory.
Physical Disc acceptance remains outstanding.

### One-time 1.3.20 WLAN test (pending owner approval)

Pinned candidate `df0d2a26aa709501a15229a96431151d534bd417` includes the Blackjack redesign and performance
changes through `f8be3cd07f0eb7273207cfaa4747094a39aa0d6e`.
Its direct release-only child must pass all existing software qualification,
key, signature, artifact and publication checks and the owner review of the
protected signing environment on the exact run. Physical Disc acceptance,
including WLAN/hotspot behavior and battery/runtime gains, remains outstanding.
Ordinary production qualification is unchanged.

### One-time 1.3.21 WLAN test (pending owner approval)

Pinned candidate `312850a0c733918f03f412f755e14ad2aa4dc5f3` includes saved WLAN management and persistent release identities, including same-title album/single separation in native and web libraries, through `02e4242daacd4238a8b5a5deafa4c5234ad71be5`.
Its direct release-only child must pass every existing software qualification, key, signature, artifact and publication check, and the independent owner review of the protected signing environment on the exact run. Physical Disc acceptance remains outstanding. All ordinary production requirements are unchanged.

### One-time 1.3.22 WLAN test (pending owner approval)

Run 53083119412 failed server proof before publication of 1.3.21. Leave that tag intact.
Candidate `d4c588c49fa9a3b30a04da074b311d4173979a7e` preserves the station lease during disconnect and checks the live SSID, station mode and hotspot ownership.
After fast-forward integration, manually dispatch `logisch-test-release-1322.yml` on main only with owner authorization.
The direct release-only child must pass all qualification, provenance, signature and publication checks, including owner review of the exact signing run.
Physical Disc acceptance is outstanding. Verify disconnect and reconnect, saved profiles, and warm and cold hotspot return on hardware.


### One-time 1.3.23 WLAN test (pending owner approval)

Pinned candidate `c082fb158092f6b95c1737848d9e5d8d8e7e0055` includes the player gesture improvements, volume key mapping, artwork, release browsing and Home/menu visual changes from `f6abe9ae0aabe41b9d929c36d7d02fa4b0258743`, plus the release version bump.
The direct release-only child must pass every existing software qualification, provenance, key, signature, artifact and publication check, and the owner must approve the exact protected signing run. Manually dispatch `logisch-test-release-1323.yml` on main with owner authorization. Physical Disc acceptance remains outstanding, especially real touch gestures, album art, Bluetooth codec selection, WLAN and hotspot. Ordinary production requirements remain unchanged.


### One-time 1.3.24 WLAN test (pending owner approval)

Pinned candidate `f836a2ed7c9c51ae85babea5eb13e49ae880eca5` includes the five software commits through `938ff28ab7b13d23517d6625ab80ef6ca3fc81ec`: guarded Queue transitions and original suffix restoration, Leon's native waveform icon, centered A–Z and opaque settings rows, rounded release artwork with Halo-only cached backdrops, and queue restart evidence and cache/IPC optimizations. Candidate Native/MIPS and emulated stock OTA boot checks passed. Real Disc queue transitions, battery, memory and WLAN/hotspot acceptance remain outstanding.

The direct release-only child must pass every existing software qualification, provenance, key, signature, artifact and publication check, and the owner must approve the exact protected signing run. Manually dispatch `logisch-test-release-1324.yml` on main with owner authorization. Ordinary production requirements remain unchanged.

### One-time 1.3.25 WLAN test (pending owner approval)

Pinned candidate `ae705d04dd7c160ed767489109031b3477f6c35f` includes the four software commits through `bcef0f43249b4eea854a7bb6515d5108c9e3e45b`: round menu clipping and German header fixes, removal of stray player separator, podcast release classification and custom category order, Halo Home-relative menu dimming, unified queue beta with abort diagnosis and native-copy preference, and reduced hidden Song Info/control center work and adaptive weather polling. Native regression tests, LVGL touch/feature screenshots and preview MIPS build passed on the software head; real Disc queue behavior, responsiveness and battery effect remain unverified. No storage compression or library string-pool changes are included.

The direct release-only child must pass every existing software qualification, provenance, key, signature, artifact and publication check, and the owner must approve the exact protected signing run. Manually dispatch `logisch-test-release-1325.yml` on main with owner authorization. Ordinary production requirements remain unchanged.
