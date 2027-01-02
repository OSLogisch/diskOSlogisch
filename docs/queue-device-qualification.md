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

## Opt-in live playback on V2.57

### Recovery and on-device evidence

After a failed session, automatic queue starts pause in this UI process.
Open Queue > Options with saved entries to read the last failure. Photograph
the message and note the key or edit, play mode and song type. A timeout
reports the last missing acknowledgement evidence. For example,
`POS_ID/type 8/1 expected 41/5` identifies the first conflicting source.
The schema in RE_CATALOGUE documents the columns. It does not guarantee
that every V2.57 type-5 load projects slot IDs or when the reader releases
the slot. Do not compensate by accepting path equality alone.

Stock may still be playing a copied list. Select the original context and
track again before using Play Queue. This starts a new capture. The old
in-memory shuffle permutation cannot be reconstructed after teardown.
Clearing the saved queue also resets the automatic start block.

Select **Settings > Library > Browsing > Queue Playback (beta) > On**.
For a developer hot-deploy, writing `copy` to `/tmp/diskos-queue-live.enable`
before the UI starts selects the adapter only when no preference has been
saved. Legacy Editable and Copy first settings now both mean On. The
selection is saved when changed in Settings; an explicit Off takes precedence
over any stale marker. Saved Queue is available by default without dispatch.

Playback follows the approach in
[Disco's `play_copy` and `queue_tick`](https://github.com/zmd22/diskos-disco/blob/464b343a16dab9cb44ee2bef92d2c0736d5af016/ui/queue.c).
It hands the queue and captured stock suffix to the stock player together.
DiskOSlogisch verifies the ordered source IDs, active ordinal and playback
progress before removing a saved occurrence. On an edit, it applies the
latest order at the next checkpoint and uses another native copy when the
entire suffix fits. A repeated occurrence that the playlist schema cannot
represent uses identified single-row playback. Those windows require a new
player load at each transition. CUE and ISO playback
requires a positive `song_track` in stock IPC that agrees with the exact
SQLite row. Absent or inconsistent evidence cannot consume a queue entry.

V2.57's dispatch tables at `0x6db9b0` and `0x6dba00` and setters at
`0x4f1a9c`, `0x4f1b30` and `0x4f1bc4` identify the configured action
for each gesture. The UI observes the input and checks the resulting report.
The stock player handles the physical gesture. A retained STOP can
continue the queue at the end of the original list or a single-row window.

Both modes request stock Single on a confirmed near-end position before
the first automatic takeover and before a dirty copy plays an obsolete
successor. Only a retained raw STOP on the confirmed occurrence authorizes
the isolated transition. The saved order remains the input to the suffix
capture. If stock advances first, the adjacency check still preserves
that successor in the suffix. Verify the Single command takes effect before
stock preloads audio on V2.57, especially with late edits and physical keys.

Single applies to one-row loads. After a split, the next boundary retries
the entire remaining manual and original order as one copy. Unsupported
ordering keeps one-row playback. For repeated identical IDs check that a
new loaded A2 follows the play frame, then fresh A103 progress and a changed
type-5 source projection. Test Order and Shuffle with a playlist containing the
same song twice, including a queued copy of the current song.

### Tests requiring a Disc

| Exercise | Verify on V2.57 |
|---|---|
| Physical transport | With short ordinary tracks, exercise press, double press and long press in both directions in mixed configurations. Include the original list's final row, the first native copied row, an editable duplicate, and a press during a queue edit. Check volume-only gestures at the volume limits. Capture A2 and A103 around STOP, same-row restart or unload. |
| Audio transitions | Play consecutive tracks from a continuous recording in a native batch, across the first automatic takeover and after reordering. Listen for the original successor, measure audible gaps, and compare copy-first and single-row windows. |
| Shuffle and player lifetime | Start in Shuffle, queue tracks, change the mode during the copy and let the final track finish. Repeat with a UI restart and with deliberately selecting a new album or audiobook. Verify the captured suffix, the restored preference, audiobook Single mode, the type-5 source projection and whether stock readers revisit the slot after copying. |

Live playback remains opt-in until the V2.57 copy assumptions and actual
EOF/key reports are qualified on the device. The IPC recorder above is
useful for checking ordering and identity. Measure audio transitions with
the recorder disabled.

An unconfirmed physical track key must not turn into a natural EOF: if the retained STOP cannot be attributed to the key, the live session is cancelled rather than treating Previous as an automatic Next. This is intentionally conservative and does not intercept the stock handler.
