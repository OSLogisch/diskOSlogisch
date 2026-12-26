# V2.57 server preview device qualification (manual; no flashing)

Only use a disposable backed-up microSD with copies. Use a private isolated WLAN. HTTP is not encrypted. This is not production firmware.

1. Verify the artifact SOURCE_COMMIT against the intended commit, then run `sha256sum -c SHA256SUMS` from the extracted bundle (checks both binaries, scripts and instructions). Verify the device is V2.57 running the guarded diskOS boot image. Do not run on stock or a different version. Keep a way to reboot back into the current flashed build.
2. Transfer the two musl binaries and stage-preview.sh through existing Debug Mode SSH. Run stage-preview.sh with the verified server binary and ram first. This creates only a private 16 MiB tmpfs and volatile executable; it never replaces a running UI or flashes. If /tmp is not a separate tmpfs or a prior stage exists, stop.
3. Use the repository's existing manual diskos-deploy.sh procedure for mq_ui.server-preview only after checking the prerequisites in that script. It hot-reloads the UI and can fall back to stock; it does not flash. Do not use while playback, a scan, USB export or a server session is active. Verify reboot restores the flashed UI.
4. Open Source > Server Mode. Check URL/code, upload and download a small copy on RAM, edit a FLAC copy, exit, verify port 8080 closes and Local is usable. Verify no process remains. Repeat with WLAN loss and browser disconnect.
5. Reboot. For SD read test, prepare /tmp/sdcard/diskos-server-test with copies on a disposable card while offline. Stage sd-read. Reselect Local, pause, then enter Server Mode. Verify only that folder is exposed, writes are forbidden, USB/physical transport cannot cause competing ownership, then Exit and verify Local/USB work again. Do not try production-library writes.
6. Reboot and repeat with sd-scan to qualify the return-to-library path. Explicit Exit after a confirmed SD handoff and clean helper stop requests the existing scanner only after confirmed Local ownership; check normal scan result and that copied tracks appear. Failed/uncertain handoffs, RAM sessions, involuntary exits or ongoing playback must not trigger this test scan. On failure or uncertain SD ownership reboot, do not force unlock.
7. Record firmware version, artifact hash, mount type, each action and outcome, battery/RAM, and whether unexpected stock activity occurred. Hardware qualification remains mandatory before enabling SD writes.

Repeat step 5 with `sd-library-read` to check the entire mounted card. In Safari,
browse and download tracks directly from several folders outside the disposable
test folder. Confirm that editing is unavailable, then exit and verify Local
and USB operation. Repeat with a disconnected iPhone and verify recovery.

No OTA, NAND operation, release, production credentials or permanent server installation is part of this proof.

## Optional direct WLAN capability evidence

On the test Disc, run `sh wifi-capability-probe.sh` and save its output. This only inspects available tools, driver and AP-mode capability; it does not change networking. Report the result before implementing station/AP transitions. AP advertisement is not proof that WPA2 and DHCP function or that normal Wi-Fi can be restored. The iPhone's Personal Hotspot can also be tried as an existing Wi-Fi network (subject to carrier/device support and actual reachability); do not assume client routing works until tested.

8. During RAM and SD tests, try an explicit shutdown and theme change, and cancel immediately during the SD lock/drain stage. Verify no orphan helper, no open port and no theme re-exec while active. Idle poweroff must not interrupt an active server; explicit shutdown must stop it. If Local ownership is ambiguous, the boot-scoped hold must remain and the tester must reboot instead of forcing a release.

9. Record `server-sd:` phase-transition lines from the existing UI diagnostic output when available (do not include access codes). Confirm a positive mount identity at admission. Loss of mount identity or a replacement mount must stop the read-only server and keep uncertain ownership closed. Never intentionally remove a mounted card during a write; this is only a read-only proof on disposable media.

10. Optional native playlist proof, only on disposable SD: prepare `diskos-server-test/server-test.m3u8` offline with `#EXTM3U`, `#PLAYLIST:Server Test Unique`, then exact relative FLAC/MP3 paths (one per LF-terminated line, 1–64 tracks). Stage `sd-playlist`. On explicit clean Exit the library scan runs, then only that one playlist is imported if the scan committed and mount/Local proof remains valid. Check exact order in native Playlists. Repeating the same name must refuse; missing/ambiguous/CUE tracks must leave no partial playlist. This modifies the native playlist DB only in the explicit test, not the SD files. Use a disposable library/backup; no automatic import of other files.

11. Optional `sd-playlist-cover` test on disposable SD only: prepare `diskos-server-test/server-test.m3u8` as in step 10 and its exact sibling `server-test.m3u8.png` (valid RGB/RGBA PNG, <=2 MiB, <=1200px). Stage `sd-playlist-cover`. Explicit Exit must restore Local, finish scan and import the playlist before writing a single native `PlaylistCovers/<cover UID>.png`. Verify the cover in Cover Flow and after renaming. The staging script and server remain read-only on SD; this opt-in Local step writes the cover after release. Existing UID images are never overwritten. If publication fails, the playlist remains and the toast reports the cover failure. Do not retry under the same name expecting overwrite.

12. Optional native roundtrip proof: use a disposable native playlist with an existing assigned UID and 1–64 ordinary tracks from the disposable SD folder. Pause, return Local, stage `native-sync PID`, open Server Mode and use the dedicated browser page. Reorder/remove, save RAM draft, then press Exit on Disc. Check native list order, unchanged name/cover UID and other playlists. Existing current queue is not rebuilt. Try closing without saving, forced network disconnect and a conflicting native membership change; no stale/forced apply. This test changes the disposable native playlist DB only after explicit clean return; no SD files are written.

13. Extend step 12 by staging 1–4 distinct disposable PIDs (`native-sync PID PID ...`). Choose each in Safari, rename/add/reorder/remove, save each draft, then explicit Exit. Only indexed ordinary tracks within the disposable test folder are available; 512 catalog entries and 64 tracks per playlist. Verify all native changes, unchanged cover UID and stock registry names. Intentionally create a name/membership conflict in a separate disposable run and verify the entire batch rolls back. No SD files are written by this mode.

14. Preview 27: in native-sync only, test 256 distinct ordinary tracks per playlist, and verify that a 257th is refused without changing the saved draft. Prepare more than 2,048 eligible indexed paths and confirm the Safari editor visibly marks the catalog partial. The separate sd-playlist import proof remains limited to 64. Record free RAM before, during and after the maximum-size session; no production SD writes.

15. Preview 28: stage 16 distinct disposable PIDs including an empty native playlist. Verify first/last slot routing, empty-to-populated and populated-to-empty edits, unchanged UID and cover, catalog paging and complete batch rollback on conflict. Measure free RAM and exit time at the new maximum. The ordinary SD playlist import must still reject empty files.

16. Optional `native-sync-cover PID ...` on disposable library: choose an existing coverless UID, select a PNG/JPEG in Safari, verify staged preview, and use Exit on Disc. Check native Cover Flow and exact UID file; try discarding the staged new cover and forced exit separately (no publication). A pre-existing JPEG/PNG is locked, and a newly introduced conflicting UID cover must never be overwritten. Verify ordinary native-sync remains read-only for covers. A failed filesystem publication may follow a committed playlist batch; the UI must report this distinctly.

17. Preview 30: in explicit native-sync-cover on disposable data, replace a supported existing PNG and remove a different existing PNG, then clean Exit. Verify same UID and tracks, new image or absent PNG, automatic fallback artwork, and UI cache refresh. Try external alteration before Exit, alternate JPEG extension, malformed PNG, and forced Exit; existing files must be preserved or operation refused. Confirm failed post-commit file operation is reported. Test ordinary native-sync does not edit art.

18. Lifecycle: stage `native-sync-lifecycle 0 PID 0` with disposable data. Create a populated playlist and an empty one; stage/undo deletion, then stage deletion again and Exit. Verify stock and diskOS registries, new UID/token, exact membership, untouched music and sidecars. Repeat with duplicate name, stale lifetime or forced Exit; ensure no partial DB edits. Ordinary native-sync must reject lifecycle syntax. Test refresh when returning to Library and Playlist Cover Flow.

19. Mount identity and refresh: force an SD I/O generation change or replace the scratch mount during a disposable native session; clean Exit must refuse rather than commit on the changed mount, and must not delete the replacement scratch files. With a normal successful commit, reopen Library and playlist Cover Flow without a full scan or reboot; verify names, membership, and cover pixels, including when the DB's data_version is unchanged. Verify refresh retries when the normal library read lease is busy.

20. Stage `native-auto` with only disposable playlists containing copied test tracks. Verify automatic eligibility, partial notice, two create slots and no unrelated empty playlists. Create a new playlist, stage a cover, then Exit and verify fresh UID artwork. Cancel a second creation with art and verify neither DB row nor sidecar is created. Delete an existing playlist after staging a new cover and verify original sidecar remains unchanged. Exercise explicit `native-sync-full PID 0` and verify old modes retain their restrictions. Test real MIPS binaries and mounted media only with backups.

21. Existing JPEG: test `.jpg` and `.jpeg` separately, including progressive input, replacement from PNG, removal, and re-addition within the same session. Verify original extension and UID preserved, no alternate cover created, correct Cover Flow pixels, refusal on stale/ambiguous/unsupported artwork and forced Exit. Browser and native tests use a real small JPEG fixture; hardware testing remains mandatory.

22. **SD write proof (after read-only lock/return passes on actual hardware):** back up the card and prepare only copied test audio in the disposable directory. Stage `sd-write`; confirm player lock and write capability; test a small upload, rename, tag/cover/LRC edit, and delete a disposable copy. Clean Exit must restore Local then request the library scan only if a durable mutation occurred. Repeat no-change, lock-loss, missing marker, and interrupted transfer; ensure no automatic scan after uncertain ownership or directory durability, no writes outside the test root, and no player restart assumptions. Check actual file hashes, playback and scan output before any production qualification.

23. Stage `suite` once after the read-only ownership qualification. From the Disc select Read only, Exit, then Music files, upload copied test tracks, Exit and confirm scan. Reopen Playlists, create one empty and one populated playlist with art, Exit and reopen to verify both reappear. Delete/empty and recreate a test playlist; verify no unrelated empty list or reused PID is discovered. Test cancel, Wi-Fi loss, failed Local return and busy scanner. Never run two helpers concurrently or use non-disposable files.

24. Regression: cancel lock/switch with unsaved name, verify selection and draft are retained. Test missing/corrupt cover separately from playlist editing. Check chooser and running dialog on actual round display and Safari portrait at narrow width, keyboard open, Wi-Fi loss immediately before Exit, shutdown while stopping. A host screenshot is not a hardware screenshot.

25. Existing WLAN (Preview 36): with the staged RAM preview and both devices on a trusted private WLAN, confirm the Disc reports connected, start Server Mode and open the displayed URL on the iPhone. Check upload/download of copied data. Repeat with a normal WLAN disconnected but a stale IPv4 address, then a DHCP address change and a reconnection; no admission without a confirmed lease and active wlan0, no automatic session restart, fresh access code on reopening. During SD/native tests confirm that loss of connectivity does not authorize an automatic scan or native commit. Check the port closes and Wi-Fi/Local continue functioning normally. If the stock driver does not report IFF_RUNNING while connected, record that as a qualification blocker rather than weakening the guard blindly. Do not try AP mode or modify radio configuration as part of this test.

26. Preview 37: Settings > Network > Server Mode > Server Connection shows Wi-Fi checked by default and Hotspot (not available) disabled. Verify tapping Hotspot neither selects it nor changes radio settings. Return to Source > Server Mode over existing WLAN; repeat after UI restart and verify unchanged behavior. A test-only unsupported stored value must refuse session startup; selecting Wi-Fi again restores admission. Check both themes and normal non-preview UI (row absent). Do not perform AP-mode tests.

27. Preview 38: stage up to 24 eligible disposable playlists, including the last slot and two create slots in auto mode; exercise 512 distinct tracks, reject a 513th and inspect a 4,096-entry partial catalog. Record free RAM, scratch mount usage, start/exit latency and playback after clean return. Test cancellation and an oversized cover/draft on the bounded tmpfs; failure must not alter unrelated files or playlists. Production SD access and all hardware gates remain unchanged.

28. Resource qualification (Preview 39): run `sh resource-probe.sh 2 30` on the test Disc over the existing debug channel before opening Server Mode, during a copied-file transfer or maximum native session, and after clean Exit. Keep the same screen/volume/radio conditions for baseline and test. Verify server_count returns to zero and compare memory, CPU and WLAN deltas. For battery compare longer matched unplugged runs, not a single current sample (the stock gauge may return zero). Note actual file size and elapsed time. The probe is finite and read-only; remove no system files and do not change the radio. Save the TSV without session access codes.

29. **Preview 40: bounded WPA2 + DHCP + HTTP qualification (manual, not the UI).** First use the existing verified MIPS server binary and stage the RAM mode only. Stop any previous preview session and pause playback; use a trusted private station WLAN with a subnet other than 192.168.4.0/24, and keep physical access to the Disc. Do not open Wi-Fi settings, change source mode or start the native Server Mode during the proof. Copy `hotspot-proof.sh` into volatile /tmp using the debug channel. Run:
```sh
sh /tmp/hotspot-proof.sh prepare
nohup sh /tmp/hotspot-proof.sh run 180 </dev/null >/tmp/diskos-hotspot-run.log 2>&1 &
```
Record the generated password privately before SSH drops. On iPhone, select diskOS-Disc, enter the generated WPA2 password, accept the no-internet warning, and check that the phone receives 192.168.4.20–49 with mask 255.255.255.0. In Safari open http://192.168.4.1:8080/ and confirm the actual server login page renders. This step qualifies HTTP reachability, not an authenticated library transfer (the private access code is not displayed on the Disc in this manual proof). Do not enter or share saved WLAN credentials. When the bounded run ends, reconnect to the original WLAN and check SSH and normal playback. Inspect:
```sh
cat /tmp/diskos-hotspot-run.log
cat /tmp/diskos-hotspot-proof/state
grep -c DHCPACK /tmp/diskos-hotspot-proof/dhcp.log
```
Report only the state transitions, count of DHCP acknowledgements and phone/Safari outcome; DHCP logs and leases may contain client identifiers. Expected clean final state OFF with Station settings restored. ERROR, lack of SSH recovery, or any surviving service is a blocker; reboot physically if needed. The proof is single-use per boot; reboot before another run. Do not force-kill the supervising shell (SIGKILL cannot execute rollback). Normal TERM/INT triggers rollback. The script does not kill or reload stock WLAN processes, does not save supplicant configuration, does not modify kernel/driver/firmware, and does not write SD. Only its own DHCP/HTTP children and its added address are removed. The stock reconciliation worker is not coordinated yet; if it interferes, stop qualification rather than weakening safeguards. Original saved networks and enabled-state checks are required, but station lease/address recovery and long-term coexistence still need device evidence.

30. **Preview 41 native hotspot test (after step 29):** install only the matching isolated preview UI using the existing verified debug deployment process. Place stage-preview.sh, hotspot-proof.sh and verified server-preview together; stage `sh stage-preview.sh /path/to/server-preview hotspot`. Pause playback, return Local and connect to the existing trusted station WLAN; choose Settings > Network > Server Mode > Server Connection > Hotspot (test), then Source > Server Mode. Wait for the credentials; on iPhone scan the Wi-Fi QR or enter the two password lines concatenated, join without Internet, open the URL and enter the concatenated access-code lines. Upload/download a small copied file into RAM, then Exit and confirm station Wi-Fi, DHCP and normal playback return. Test two clean consecutive sessions (fresh password/token), cancel during worker acquisition, exit during AP startup, timeout, and a controlled UI restart only with physical recovery available. Check that the QR is entirely visible when scrolled and scans on the round screen. The boot-scoped fence must be absent after clean restore; if it remains, reboot rather than deleting it. Do not test the actual SD library or routerless start with this build. Capture resource-probe data before/during/after without credentials. No device result is implied by a successful host test.

31. **Diagnose a wrongly classified release:** with the card mounted locally and no active scan, server session or USB storage session, copy only the matching `release-probe` executable to /tmp and run `chmod 700 /tmp/release-probe; /tmp/release-probe 'Matt Mendo Interlude.flac'`. This one-shot diagnostic opens song.db and both release caches read-only, checks the exact stored path, reads classification directly from the file using the production parser, and prints cache schema, kind and identity match. No tag writes, cache deletion or firmware installation. Kind 1 is Album; a parser result of 1 with stale/missing/different cache or unexpected database rows narrows the failure to catalogue/index handling. A host test reproduces the supplied FLAC block sequence without including the user's audio or artwork.

32. The release-probe now expands a matching track filename to all distinct indexed paths sharing its exact album and owner key. Use the same command for the affected album; compare each parser result, cache row and stored path. This checks conflicts and missing files as well as the supplied track. Limit 100 paths; a limit hit is not a complete album result.

33. **Routerless Hotspot preview (V2.57):** Complete step 30 once on a trusted
    station, then exit Server Mode. Keep Wi-Fi enabled and power off the
    saved access point. Wait for the Disc to lose its station IPv4 address.
    Start Hotspot (test) from the same
    menu with only the bounded RAM stage in place. On iPhone, accept the
    no-internet network, scan the Wi-Fi QR, confirm a DHCP address in
    `192.168.4.20–49`, and upload and download a small copied file. Compare its
    checksum. Confirm the Disc offers neither a default gateway nor DNS.
    For rollback after router loss, start a second test while connected,
    turn off the access point after Hotspot starts, then exit while the
    router is still off. The fence should clear with the station settings
    restored even though the router is unavailable.
    Power the access point back on, and check the Disc reconnects
    and playback resumes normally. Repeat while cancelling during startup
    and once at session expiry. Verify the AP address and helper children
    disappear and the boot-scoped fence clears. If a stock DHCP client is
    still running, verify the same PID resumes after Exit. An active lease
    script must prevent startup. Record the commit,
    firmware, station state before/after and each result without credentials.

### Evidence required before enabling production storage access

Record the firmware version, source commit, and exact build hash for each
run. Test with a disposable SD card and a test playlist whose file and
playlist order are known in advance. For both station Wi-Fi and Hotspot,
record the file hashes and native playlist order before and after each
operation. Exercise the physical transport keys, USB storage selection,
and source switch while the server holds its ownership gate. Repeat for
card removal, client disconnect, shutdown and a UI restart while a transfer
is active. Check that the next local scan sees committed changes, that an
interrupted transfer leaves the original file intact, and that a refused SD
handoff leaves Local playback and USB export usable after normal recovery.

For Wi-Fi-off startup qualification, record the WLAN rfkill state, link state,
and number of supplicant and DHCP processes before entry and after Exit.
The pinned V2.57 stock start script unblocks the WLAN radio, sets `wlan0`
up and starts both a supplicant and a DHCP client. Its stop script kills
both processes globally. Select Hotspot with Wi-Fi explicitly disabled and
the router off. Verify the private AP comes up, then check that Exit,
startup cancellation, UI termination and shutdown restore a down interface
and soft-blocked WLAN with no remaining supplicant or DHCP server. Verify
the Wi-Fi preference still reads Off, saved profiles are intact and the
next manual Wi-Fi enable reconnects normally. Repeat with Bluetooth on.

Select Until Exit and start local playback through a paired Bluetooth output
before opening the hotspot. After 20 minutes, verify that the original iPhone
session can still browse and transfer music while playback continues. Compare
audio interruptions and transfer times with a run using wired output. After
Exit, verify the original WLAN state and continued Bluetooth playback.

For Queue qualification, use the
[V2.57 device checklist](../../docs/queue-device-qualification.md). A copy
into `LIST_SONG_*` can be identified in the pinned player, but separate
stock consumers still reference the custom playlist tables. A matching
copy hash is insufficient to establish when those consumers release the slot.

### 1.3.6 independent Hotspot follow-up

The archived V2.57 SSH test recorded `freq=2437`, `mode=AP`,
`wpa_state=COMPLETED` for 18 successive polls and requested station
restoration. Its output was filtered: it establishes AP state, but not
whether the status reply included an ID, nor iPhone DHCP success.
The UI helper now also accepts an omitted status ID only when the SSID and
a unique CURRENT profile in LIST_NETWORKS match its own temporary profile.
An explicit wrong ID is still rejected. The cold Hotspot lease now lets
the ordinary station worker finish shutdown before it parks.

Re-test the warm and cold paths on V2.57. If startup fails, record the H-code
shown after rollback (H46 is AP readiness, H26 is DHCP, H22 is cold radio
readiness). The host regressions simulate both failures; they cannot establish
which failure occurred on the physical Disc or qualify DHCP or RF operation.
No station settings, driver files, or signature checks are changed by this
follow-up.

Cold-start compatibility follow-up: the fenced supervisor may now admit
a confirmed soft-blocked radio with no stock daemons when the SDIO netdev
is genuinely absent, rather than requiring `wlan0` before unblocking.
An existing netdev with unknown flags, a hard block or an active WLAN
owner still fails closed. Verify the AP and DHCP only after the interface
appears, then verify rfkill is blocked and the interface is down or absent
on exit. Cold helper startup is capped at 45 seconds; warm remains 30.
UI dnsmasq no longer requires optional logging flags; indefinite sessions
discard daemon logs to avoid unbounded tmpfs growth. Finite manual SSH
proof retains its DHCP logs. These compatibility cases are host-mode
regressions, not evidence that the physical Disc had these failures.

### H26 DHCP recovery

The original V2.57 dnsmasq 2.80 binary accepted the SSH arguments and
bound UDP/67 in warm and cold MIPS-emulated interfaces (diagnostic run
51547447943). This does not identify the cause of H26 on the actual Disc.
The UI now requires the tracked DHCP child to own the real IPv4 UDP/67
socket before publishing AP_ACTIVE. If dnsmasq exits or fails to bind
within five polls, drain only that child, recheck the AP and forwarding
fence, and try the stock BusyBox udhcpd in foreground mode on wlan0.
The fallback uses the same address, subnet and lease pool, with no DNS
or default gateway, and its configuration and leases reside only in RAM.
A foreign UDP/67 listener is never stopped (H47); failed fallback is H48;
unreadable socket state is H49. Startup deadlines are now 40 seconds
warm and 55 seconds cold. Manual SSH proof remains dnsmasq-only.

Hardware qualification: connect a phone in each path, verify an address
192.168.4.20–49/24, access the authenticated server at 192.168.4.1:8080,
switch back to WLAN and verify a known saved network, DHCP and internet.
Repeat after a cold start and after ending a server session. Do not
interpret a successful host or emulation check as an RF/hardware pass.

The fallback was subsequently qualified against the extracted original
V2.57 MIPS BusyBox 1.31.1 in isolated network namespaces (GitHub Actions
run 51549924878). Both cold and warm veth cases completed real
DHCP discovery/offer/request/ack with a 300-second lease in the
192.168.4.20–49 pool, correct subnet and server identifier, and empty
router/DNS options. This qualifies the fallback protocol and configuration,
not the physical radio or actual H26 cause.

For 1.3.8, DHCP ownership is checked again immediately before AP_ACTIVE
and while the session runs. Two consecutive missing/foreign listener
observations cause safe rollback, instead of advertising a nonfunctional
hotspot indefinitely. The station worker, saved-profile selection and
stock Wi-Fi driver paths are unchanged from the preceding fixes.
