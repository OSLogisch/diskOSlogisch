# diskOSlogisch V2.57 — integrated beta installer input

This artifact contains the ordinary `mq_ui` executable, not a flashed image,
not a signed OTA release and not a hardware-qualified release. Its native
Queue and Server Mode use the existing stock audio engine. The server and
hotspot helper are built into the UI and require no SSH staging.

## Use the graphical installer

1. Download `diskoslogisch-gui-installer-beta-<commit>` from the integrated
   UI workflow in GitHub Actions. Extract the Actions artifact, check its
   `SHA256SUMS`, and extract `diskoslogisch-installer-beta.tar.gz`.
   This source package already contains the exact built MIPS UI; no manual
   binary replacement is necessary.
2. Back up the microSD card. Read `RECOVERY.txt` and `docs/INSTALL.md` before
   flashing. Use your own official **V2.57** firmware archive and install the
   host prerequisites described in the installation guide.
3. In the extracted installer directory run `./install.sh` if required for
   your host, then `./diskos-installer gui`. Select the official firmware. The
   install screen and flash confirmation identify the integrated UI commit
   and digest. The installer checks the payload before building the image.
4. Alternatively, in a matching Git checkout choose **Choose beta build...**
   and select the extracted `diskoslogisch-v257-beta-<commit>` artifact.
   The old upstream payload is not silently substituted. The normal CLI also
   uses the integrated UI by default in the packaged installer; explicit
   `--ui /path/to/mq_ui` remains a development override.

The artifact is a source GUI package requiring the supported host tools, not
a standalone Windows/macOS executable. SHA-256 detects byte mismatches but
does not confer signing or hardware qualification. Never flash the artifact
directly as a stock firmware update or share a locally generated FiiO image.
Do not bypass flash refusals or disconnect during flashing.

## Features and defaults

- **Queue:** Saved Queue is visible by default, with playback off. For opt-in
  live playback, use Settings → Library → Browsing → Queue Playback (beta) →
  Copy first (recommended for the beta) or Editable. The latter preference
  persists; choose Off to disable live dispatch. No SSH marker is required.
- **Server:** On V2.57, Settings → Network → Server Mode offers Wi-Fi or
  Hotspot and two storage choices: Read Only and Full Access (default for new
  settings). Full Access combines file, metadata and native playlist management
  in one authenticated browser session. Legacy SD Read Only and Temporary RAM
  choices resolve to Read Only; legacy Manage SD and Native Playlists resolve
  to Full Access. Write access remains a hardware-unqualified beta feature.
  Pause local playback before starting Audio Source → Server Mode.
- **Access:** Use the address and access code shown on the Disc. Use only
  a trusted private network. The service uses local unencrypted HTTP.
- **Exit:** Exit Server Mode on the Disc and allow ownership return and any
  library scan to finish before playback or removing the microSD card.

The branch CI builds the exact MIPS32 UI, verifies embedded payloads and tests
the complete installer image round-trip against pinned V2.57 input without
flashing anything. Boot and stock-player protections are unchanged. Actual
Disc operation, card durability, physical controls and battery measurements
still require hardware qualification. Keep backups and use the beta on a test
device; do not mistake an Actions artifact for a signed stable OTA release.
