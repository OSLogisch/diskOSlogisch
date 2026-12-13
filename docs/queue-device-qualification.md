# V2.57 queue qualification on a real Disc

Status: **preview only**. Do not flash or replace the player just to run this diagnostic. The standalone tool is read-only and does not start playback, send IPC, modify firmware, or change the reserved playlist. A matching list is not a safe-write oracle. Use an expendable test music selection, keep a recovery backup, and stop if normal playback behaves unexpectedly.

## Get the diagnostic

1. Open the successful **V2.57 target qualification** Actions run for the exact commit under test. Download the artifact named `v257-queue-preview-<commit>`.
2. Extract it and verify the two binaries against `SHA256SUMS` (WSL/Linux: `sha256sum -c SHA256SUMS`). Only `queue-slot-trace` is needed. Do not install `mq_ui` as an update.
3. On the Disc enable temporary SSH using **Settings > Device > Debug Mode**. Use the SSH address/login shown on the device. Never include the password or Wi-Fi credentials in a report.
4. From the directory containing the extracted binary, copy it to a temporary directory using the displayed SSH login (replace `USER@DISC_IP`):

```sh
scp -O queue-slot-trace USER@DISC_IP:/tmp/queue-slot-trace
ssh USER@DISC_IP
chmod 700 /tmp/queue-slot-trace
/tmp/queue-slot-trace /usr/data/fiio/db/song.db 120 250
```

The command captures 120 snapshots, approximately 30 seconds plus sampling time. It prints counts, sequence hashes, row-ID hashes, reserved-registry state and the independent shuffle permutation, not music paths or playlist names. The `equal` field uses the exact existing stage-verifier query shape; `slot_id_order=0` means the separate ID projection did not align and its identity hash must not be interpreted as the same order. `shuffle=valid` only means that all base row IDs occur exactly once in the stored shuffle list, not that shuffle is currently enabled. You can redirect the local SSH output into a text file instead of copying device logs. If your current firmware lacks Debug Mode or the tool cannot run, stop; do not force an install.

## Easier capture from a preview artifact

The artifact also includes `queue-device-check.sh` and this checklist. On Linux/WSL, from the extracted artifact:

```sh
bash queue-device-check.sh root@DISC_IP B
```

Replace the IP with the one displayed in Debug Mode (use the displayed login if different). This checks the local binary SHA-256, confirms the exact pinned stock V2.57 player executable, uploads a temporary diagnostic through SSH, verifies it on the Disc, captures scenario B to a new text file, and removes its temporary directory. It never deploys the UI. Use scenario A–F as needed. The device must have `sha256sum` and `mktemp`; otherwise the helper refuses. An interrupted SSH session may leave its private temporary directory behind; remove only the named diagnostic if necessary. Disable Debug Mode after testing.

The new `saved_mode` and `folder_jump` fields are read-only values from sysconfig.db, sampled separately from song.db. Minus one means unavailable or invalid. They describe persisted configuration, not an atomic player-state or playback-end proof.

## Capture scenarios separately

Use short test tracks where possible. Start each trace just before the indicated action. Note approximately which sample corresponds to your action; retain all samples, including database-busy reports.

| Run | Normal UI action | Evidence sought |
|---|---|---|
| A | Play a normal album or Songs list; allow an automatic transition | Baseline stock rows and row IDs |
| B | Play a regular user playlist (existing diskOS type-5 path), let it advance | Reserved-slot copy vs active list |
| C | Pause/resume, Next, Previous and seek, separately | Distinguish transport actions from natural boundaries |
| D | Let the last track in sequential playback finish naturally | Natural stop and retained row behavior |
| E | Start another playlist normally, then an album | Slot rewrite and source/list replacement |
| F | Enable shuffle and start a small playlist | Original order vs active/shuffled list behavior |

Do not manually change the stock database or repeatedly force slot rewrites during an active copy. Do not interpret an equal hash as proof that every stock reader is done. These runs establish observable copy behavior only. The missing evidence is whether the stock player or its independent readers can access the reserved playlist after copying, and whether completion can be correlated to a qualified end and safe new dispatch. Independent static/control-flow or runtime evidence is required before the production gate can be opened.

When finished, remove only the temporary diagnostic with `rm /tmp/queue-slot-trace`, then disable Debug Mode. Submit the commit SHA, V2.57 confirmation, scenario labels, and the trace text. No credentials, music files or full databases are needed.

## Static stock-copy progress (V2.57)

The stock-evidence run for commit 8615fec331ff confirmed a candidate type-5 copy routine starting at 0x439410. It formats the LIST_SONG insertion SQL, calls sqlite3_prepare_v2 at 0x4394c4, binds constant 5 and a second argument at 0x439504/0x439514, steps at 0x43951c, and finalizes at 0x439524. A separate routine at 0x4391e8 has the analogous prepare/step/finalize pattern with constant 6. Registry lookup near 0x492784 also finalizes its statement. These are materially stronger copy-path findings than a matching snapshot, but do not prove when all independent stock readers are done. Other registry/content consumers remain, notably near 0x4959bc and 0x4963c8. The new pinned-only evidence option resolves the actual format-string fragments and lists direct callers of both copy routines to narrow that investigation. No lifetime gate is inferred from a completed SQLite statement.

### Correction: actual V2.57 type-5 sort shape

The completed pinned evidence job identified the full SELECT fragment at 0x006ba90c and the ORDER BY fragment at 0x006ad010. The direct caller at 0x450e5c passes a decimal parsed integer to the copy routine. The routine binds SONG_TYPE=5 and that value as PLAYLIST_ID, and appends an ORDER BY with title/name code collation. This corrects the earlier assumption that an unordered four-column projection fully represents the stock copy. It does not by itself establish the public IPC name/sequence mapping or stock reader lifetime. The trace now also emits `copy_order=binary-candidate copy_equal=0|1` (or unavailable/-1) for the full sorted projection under BINARY collation. For arbitrary existing text codes the stock collation may differ; the equality is a hash-based diagnostic, not admission evidence. The original `equal` remains the older unordered comparison. No code columns or files are written by the diagnostic.

### Source-ID verification: start here for the latest strict adapter

The V2.57 strict adapter now requires the copied `LIST_SONG_0.POS_ID` to equal the actual staged `CUSTOM_PLAYLIST.ID` and `SONG_TYPE=5`. The updated standalone trace emits `copy_source_equal` alongside `copy_equal`: 1 means the exact ordered source IDs and song types match the sorted reserved-slot projection; 0 means they differ; -1 means unavailable. Use scenario B first with a two- or three-track regular playlist, then scenario E, then D with a short last track. These normal UI actions are sufficient to check the source projection and observe list replacement without installing the preview UI. No music paths or IDs are printed by the trace. A match does NOT prove IPC token changes, a natural EOF report, reader lifetime or an exclusive reader lease. Those remain separate release requirements.

## Real IPC and physical-key evidence (optional developer hot-deploy)

The standalone database trace above cannot see raw A2 stop/unload reports or physical gestures. For that evidence the preview `mq_ui` now has an opt-in bounded IPC recorder. This is a **separate developer test**, not necessary for the standalone read-only database check. It temporarily hot-reloads the UI via the existing `diskos-deploy.sh`, leaves `mq_player` running, and reverts to the flashed UI on reboot. Back up important data, pause playback before deployment, use only the matching successful V2.57 artifact, and do not proceed if normal playback or recovery is unreliable.

1. Verify `SHA256SUMS` locally and confirm the stock player SHA256 using the standalone helper. Enable Debug Mode. With the displayed login, check that `/tmp/diskos-queue-ipc.log` does not exist (copy any previous trace first), then `touch /tmp/diskos-queue-ipc.enable` over SSH.
2. From the extracted artifact in Linux/WSL, use the bundled existing developer deploy helper: `DISKOS_IP=<device-ip> DISKOS_PW=<temporary-password> bash diskos-deploy.sh mq_ui`. Provide credentials locally only; never paste them into an issue or chat. The helper requires sshpass. Do not manually kill mq_player.
3. After the UI returns, play short ordinary tracks. Run scenarios C and D: physical play/pause, configured physical track gestures, touchscreen Next/Previous, seek, and an untouched natural last-track end, noting which action occurred in which order. Optionally run the standalone B trace concurrently for stock copy evidence.
4. Copy `/tmp/diskos-queue-ipc.log` to your PC via SSH/SCP. The file contains at most 2048 events: monotonic receipt/send timestamps, complete A2 state and loaded/unloaded flags, A103 positions, numeric database IDs, identity epochs, command tags and key codes. No song paths, titles, full IPC payloads or credentials. A log gap/truncation is not a negative observation. The debug append itself can affect timing; do not use it to benchmark gapless playback.
5. Remove the enable marker and reboot to return to the flashed UI. Disable Debug Mode. Share the trace and the exact commit, not the password.

The recorder does not enable live queue dispatch, alter stock DBs or prove that independent stock readers are idle. It captures the real evidence needed to separate EOF from pause/explicit skip and check raw source-ID/token mapping. Normal UI launches without the marker do not open a trace file or schedule extra work.

## Opt-in live playback experiment (V2.57 only)

After comparing Disco's `ui/queue.c` (`play_copy`, `queue_tick`) and `ui/musicdb.c` (`mdb_queue_slot_set`), the developer build now exposes an actual live adapter. **This is not a production release.** It adopts Disco's device-tested copy assumption rather than claiming independently proven reader lifetime. Use short expendable ordinary FLACs, back up the device, and start with sequential playback. Do not use a valuable unsaved playlist as the test context.

With the preview UI artifact verified as above, use SSH to create the volatile marker **before** hot-deploying its `mq_ui` (or restarting that UI):

```sh
printf 'copy\n' > /tmp/diskos-queue-live.enable
```

Enable Settings > Library > Browsing > Queue Preview. Start A from a normal album with B/C after it, add a distinct X and Y, then tap touchscreen Next. Expected order: X, Y, B, C. Repeat from A without tapping Next: the stock player may briefly start B before X, as in Disco. Check the durable queue after actual playback starts, not just a successful send. The full copy path does not support repeated occurrences in the same stock list or editing while that batch is active. Its existing native controller rejects unsupported order instead of silently deduplicating. Shuffle preference is restored on a deliberately new list or explicit mode selection; the copied tail stays in captured order.

A second explicit experiment uses `printf 'editable\n' > /tmp/diskos-queue-live.enable` before restarting the UI. This enables the already tested dynamic one-row controller (duplicates, edits, history, explicit Next/Previous). It requires a retained complete raw stopped A2 near EOF and the exact staged source-ID projection; if stock unloads the identity, continuation may stop. It is not gapless and physical Next/Previous still belong to stock. Try copy first; collect the optional IPC log if either fails. An ambiguous failed dispatch may quarantine the reserved slot until a new confirmed identity or player generation; a UI restart also clears the experimental process claim. Never kill mq_player or manually edit its DB to recover.

To disable either experiment, remove the marker and reboot. The marker is in /tmp, not persistent settings; no normal launch automatically enables live playback. The existing developer hot-deploy helper does not flash firmware. Do not report successful firmware operation until these steps are actually exercised on the device.

In copy mode, touchscreen Next while a manual batch is already playing now sends one guarded native Next within the existing stock copy. It keeps following the next occurrence instead of cancelling the controller. Test X -> Y by tapping Next during X as well as by allowing natural advance. Previous and physical gestures still have the limitations stated above.

Update: copy now automatically falls back to editable windows on structural batch refusal and supports retained last-track EOF. An ordinary full batch remains read-only during its manual portion. Use editable for live editing tests. Unloaded EOF is still an unresolved hardware case.

### Easier activation from the UI

A developer build can now enable playback directly: Settings > Library > Browsing > Queue Playback (test) > Copy first (test) or Editable (test). No SSH marker and no separate Queue Preview switch is needed for this selection. This is only an in-memory session choice, not a saved preference. It is refused while a queue worker/session or reserved-slot claim is active. Switching off disables the live adapter; the independent Queue Preview setting controls saved-only editing. The original optional /tmp marker still selects a mode on launch for diagnostic workflows. With no marker, UI restart returns to Off.

Update: Copy first accepts edits during an acknowledged batch and replans at explicit Next, an early stock transition or retained final EOF. It becomes editable for the remainder of that session. Clear with no remaining logical tracks requests a guarded pause if stock already started an old row; that row may briefly be audible and remains loaded in stock. This is not a hardware-verified stop/unload operation. Until the copy is updated, Previous is refused rather than replaying removed queue entries. Test prepend, reorder, clear, natural advance and Next separately.

Update: Previous is available on acknowledged native copies even after an edit. Under three seconds it replays the previous acknowledged history entry and switches to editable following; after three seconds it restarts the current track. Forward playback returns through history before applying the current saved queue. Test both edited and unedited native batches.

Update: In a clean native copy, physical Previous to an already acknowledged copied row can now be tracked as native history, with forward replay before the saved queue. Test from the second manual song, including an edit made while replaying the first. The first copied row has no preceding native row for the original anchor; physical Previous there remains dependent on stock. No hardware result is implied.

Update: change Shuffle during an accepted queue session. The selected preference should be saved, but the captured order should stay sequential until verified EOF or a deliberately new list. The UI says when the mode is deferred. Test Shuffle -> Sequential and Sequential -> Shuffle, including a UI restart and a new album selection. A failed durable preference write must not trigger a stock mode frame.

### Editable physical retained-stop experiment

In Editable (including Copy-first fallback), a hardware track gesture in the acknowledged single-row window no longer automatically invalidates the queue. If all three volume-key actions are set to Switch track, a classified press can arm a short observation of a fresh, matching raw A2 STOP. On that evidence the existing staged continuation loads the next logical entry or the Previous history entry (restart current at/after three seconds). No native Next/Previous is injected. A paused report, volume-only event, lost identity, unobserved hard epoch, or already-stopped pre-key report cannot authorize this path. Mixed assignments only retain the current queue checkpoint; they do not arm a skip. This is conditional on actual V2.57 key/STOP behavior and is not hardware-validated. Test both directions with all three gestures set to Switch track, then restore your preferred key configuration. The stock player still owns physical keys; same-row restart, unloaded STOP and a report arriving before the observer can arm are not covered by this experiment.
