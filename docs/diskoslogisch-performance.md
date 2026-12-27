# UI performance pass

The normal and server-preview UI share these optimizations. No image resolution,
colour format, animation duration, playback/SD ownership gate or physical key
cadence is changed.

- Categorised Cover Flow uses its exact release keys as the source of title and
  artist labels. Removes 324 bytes per listed release (316 KiB for 1,000),
  excluding allocator overhead. Non-categorised albums need no count copy;
  playlist song counts remain intact.
- The album seed allocates no arrays and installs no timer in default
  Covers only mode (which already disallows background album preparation).
  Demand cover loading is unchanged. Enabled modes pause the seed outside its
  idle/charging window and resume on entry. The seed uses the existing
  three-second charging observation, not a new fuel-gauge read per UI pass.
  The worker still independently checks admission.
- Cover Flow waits for the decode mailbox notification instead of waking every
  40 ms for an in-flight decode. Idle/retry/panel-off handling and generation,
  SD lease and library identity checks are retained.
- Hidden poses skip LVGL image/style updates. Unchanged opacity and visibility
  do not invalidate the display. Reflections reuse the already baked dimmed
  RGB rows. Host LVGL regression tests verify unchanged/hidden frames cause
  zero redraws and compare visible output with the previous pose implementation.
- The resource probe now appends UI process count, RSS, peak RSS, and CPU ticks.
  Run it for matched before/after device scenarios: playback with screen off,
  static Now Playing, repeatable Cover Flow swipes, and server idle/transfer/exit.
  Match volume, brightness, theme, media, cache warmth and radio state; compare
  unplugged battery discharge over longer runs. Process tick deltas are valid
  only for the same uninterrupted process lifetime. Probe output is finite
  and read-only; a zero raw battery current is not a calibrated power reading.

Do not remove the 3-second status/fuel-gauge keep-alive or the 250-ms legacy
brightness observation: the device has a documented screen-off I2C freeze
without the former, and the latter has no verified universal event path.
The server SD ownership polling cadence is also preserved. Target CPU/RSS,
actual panel frame timing, and battery gains require a physical Disc; host
pixel parity does not establish device frame rate or battery life.

## Follow-up audit (2026-12-27)

Baseline: `492e8bf225f802d357c3ca8eec28091dc32796f5`.

| Area | Source review and changes |
| --- | --- |
| CPU / idle | `ui/main.c` already waits on input, IPC and controller deadlines. `ui/ui_wake.c` now writes one wake byte per nonempty mailbox rather than per notification. Preserve the legacy brightness and fuel-gauge deadlines. No exposed DVFS interface (HARDWARE.md); no governor, CPU hotplug or undocumented register changes. |
| RAM | Keep bounded cover derivatives, download slots and existing cache quotas. The config index adds 1 KiB (512 16-bit entries) in exchange for fewer hot-path comparisons; no larger image/audio buffers or speculative background caches. Device RSS/peak/long-running leak validation remains open. |
| Polling / logging | Suspend lyrics polling when the view is closed and there is no worker result to drain. Keep 200/500 ms visible/active cadence. Suspend Last.fm polling when disabled/disconnected and no provisioning, auth, config-write retry or worker work remains. Keep scrobbling and active auth cadence unchanged. Preserve transition/error logs and the existing boot log bound. |
| Storage / DB | Config key lookup uses a bounded open-addressed index; insertion order, transaction rollback, compaction and durable fsync/rename are unchanged. The release catalogue already caches typed metadata by file identity; explicit refresh must still re-read tags. Do not weaken SD leases, journal recovery, ownership or durability. |
| WLAN / BT / server | Existing radio monitor, control pipes and server idle listener use descriptor waits; do not modify radio handoff, DHCP, access control, connection recovery or active-download SD ownership cadence. The server uses bounded transfer slots; browser artwork loader is already present. |
| Display | Existing screen-off logic suppresses view draws and stops decorative animation; preserve frame cadence and visible theme/cover quality. |
| Audio / queue | Preserve stock audio pipeline, DAC configuration, buffer sizes, sample rates, play-state inference and queue observation/physical-key ordering. Queue watcher uses fresh report identity with bounded fallback; do not remove its safety deadline. |
| Boot / standby | Preserve launcher checks, boot watchdog, bounded card coldplug, RTC and 3-second fuel-gauge keep-alive (documented hardware freeze if removed). No unverified suspend or process killing. |

Host regression results: config suite **9/9** (including full-table lookup,
remove/compact/reinsert and transactional rollback); wake mailbox stress test
passed (two producers, 20,000 signals -> one queued byte, both topic bits
retained; concurrent producer/consumer rounds). ASan/UBSan enabled; local
LeakSanitizer unavailable under the execution sandbox. CI retains leak
detection. Full LVGL/MIPS and device verification are not established.

Microbenchmark, native host, `cc -O2`, 256 populated synthetic settings,
4,000,000 mixed indexed reads (including missing keys), three interleaved runs:
linear lookup 1129.96 / 1133.46 / 1130.65 ms; indexed 94.07 / 90.24 / 82.54 ms.
Median 1130.65 -> 90.24 ms (~12.5x in this synthetic workload), identical
checksum 507999943. This is **not** a whole-UI speedup or a battery measurement.
At idle while the display is lit, skipping the unused lyrics timer removes
up to two timer callbacks per second, and inactive Last.fm removes one.
Actual independent wakeups can overlap other deadlines.

The existing finite resource probe now also reports system context switches,
SD read/written sectors, and stock player RSS/CPU ticks. Compare the same
device, firmware, music, brightness, radio state and uninterrupted process
lifetimes; context-switch counts are not hardware wakeup counts. Sample
once at each endpoint (to avoid perturbing idle discharge), or collect
short matched diagnostic series. Include boot-to-first-frame, 30 min
screen-off playback, 30 min paused standby, repeatable Cover Flow swipes,
active WLAN/BT playback, idle hotspot and matched server transfers, then
return to normal WLAN. Compare discharges unplugged over hours; confirm
audio/queue behavior and rescan correctness. Report actual current only
with a calibrated measurement; fuel gauge current_now is not a reliable
microamp reading on this firmware.

No firmware or signed OTA is built or published by this audit.
