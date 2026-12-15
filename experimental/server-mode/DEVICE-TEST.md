# V2.57 server preview device qualification (manual; no flashing)

Only use a disposable backed-up microSD with copies. Use a private isolated WLAN. HTTP is not encrypted. This is not production firmware.

1. Verify the artifact SOURCE_COMMIT against the intended commit, then run `sha256sum -c SHA256SUMS` from the extracted bundle (checks both binaries, scripts and instructions). Verify the device is V2.57 running the guarded diskOS boot image. Do not run on stock or a different version. Keep a way to reboot back into the current flashed build.
2. Transfer the two musl binaries and stage-preview.sh through existing Debug Mode SSH. Run stage-preview.sh with the verified server binary and ram first. This creates only a private 16 MiB tmpfs and volatile executable; it never replaces a running UI or flashes. If /tmp is not a separate tmpfs or a prior stage exists, stop.
3. Use the repository's existing manual diskos-deploy.sh procedure for mq_ui.server-preview only after checking the prerequisites in that script. It hot-reloads the UI and can fall back to stock; it does not flash. Do not use while playback, a scan, USB export or a server session is active. Verify reboot restores the flashed UI.
4. Open Source > Server Mode. Check URL/code, upload and download a small copy on RAM, edit a FLAC copy, exit, verify port 8080 closes and Local is usable. Verify no process remains. Repeat with WLAN loss and browser disconnect.
5. Reboot. For SD read test, prepare /tmp/sdcard/diskos-server-test with copies on a disposable card while offline. Stage sd-read. Reselect Local, pause, then enter Server Mode. Verify only that folder is exposed, writes are forbidden, USB/physical transport cannot cause competing ownership, then Exit and verify Local/USB work again. Do not try production-library writes.
6. Reboot and repeat with sd-scan to qualify the return-to-library path. Explicit Exit after a confirmed SD handoff and clean helper stop requests the existing scanner only after confirmed Local ownership; check normal scan result and that copied tracks appear. Failed/uncertain handoffs, RAM sessions, involuntary exits or ongoing playback must not trigger this test scan. On failure or uncertain SD ownership reboot, do not force unlock.
7. Record firmware version, artifact hash, mount type, each action and outcome, battery/RAM, and whether unexpected stock activity occurred. Hardware qualification remains mandatory before enabling SD writes.

No OTA, NAND operation, release, production credentials or permanent server installation is part of this proof.

## Optional direct WLAN capability evidence

On the test Disc, run `sh wifi-capability-probe.sh` and save its output. This only inspects available tools, driver and AP-mode capability; it does not change networking. Report the result before implementing station/AP transitions. AP advertisement is not proof that WPA2 and DHCP function or that normal Wi-Fi can be restored. The iPhone's Personal Hotspot can also be tried as an existing Wi-Fi network (subject to carrier/device support and actual reachability); do not assume client routing works until tested.

8. During RAM and SD tests, try an explicit shutdown and theme change, and cancel immediately during the SD lock/drain stage. Verify no orphan helper, no open port and no theme re-exec while active. Idle poweroff must not interrupt an active server; explicit shutdown must stop it. If Local ownership is ambiguous, the boot-scoped hold must remain and the tester must reboot instead of forcing a release.

9. Record `server-sd:` phase-transition lines from the existing UI diagnostic output when available (do not include access codes). Confirm a positive mount identity at admission. Loss of mount identity or a replacement mount must stop the read-only server and keep uncertain ownership closed. Never intentionally remove a mounted card during a write; this is only a read-only proof on disposable media.
