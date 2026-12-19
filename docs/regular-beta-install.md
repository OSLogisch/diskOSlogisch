# diskOSlogisch V2.57 — integrated beta installer input

This artifact contains the ordinary `mq_ui` executable, not a flashed image,
not a signed OTA release and not a hardware-qualified release. Its native
Queue and Server Mode use the existing stock audio engine. The server and
hotspot helper are built into the UI and require no SSH staging.

## Use the normal build

1. Use the artifact named `diskoslogisch-v257-beta-<commit>` from the integrated
   UI build in GitHub Actions. Check `SOURCE_COMMIT`; it must match the exact
   source checkout. Verify the extracted files with `sha256sum -c SHA256SUMS`
   (or an equivalent SHA-256 tool on your platform).
2. Back up the microSD card. Read `RECOVERY.txt` and `docs/INSTALL.md` in the source checkout before flashing. Use
   your own matching official **V2.57** firmware archive and the installer
   from that same source checkout. Never flash an artifact directly as a stock
   firmware update or share the locally generated FiiO-derived image.
3. On a supported installer host with the prerequisites installed, the normal
   CLI can select the extracted binary explicitly:
   ```sh
   ./diskos-installer install --firmware /path/to/official-v257.zip --ui /path/to/mq_ui
   ```
   The installer performs its own firmware, image and USB checks, and asks for
   confirmation. Do not bypass refusals or disconnect the device during flash.
   On an existing diskOS install, the supplied `diskos-deploy.sh` is an
   optional **temporary developer** UI deployment, not a persistent installer.
   Do not manually kill the stock player.

## Features and defaults

- **Queue:** Saved Queue is visible by default, with playback off. For opt-in
  live playback, use Settings → Library → Browsing → Queue Playback (beta) →
  Copy first (recommended for the beta) or Editable. The latter preference
  persists; choose Off to disable live dispatch. No SSH marker is required.
- **Server:** On V2.57, the initial storage choice is SD Read Only. Existing
  explicitly saved choices are retained. Settings → Network → Server Mode
  allows Wi-Fi or Hotspot and the storage choices:
  SD Read Only, Manage SD, Native Playlists or Temporary RAM. Manage SD and
  Native Playlists are explicit write-capable beta options. Temporary RAM
  is not permanent storage. Start from Audio Source → Server Mode after
  pausing Local Playback and connecting Wi-Fi or selecting Hotspot.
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
