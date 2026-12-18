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
