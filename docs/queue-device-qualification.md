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
