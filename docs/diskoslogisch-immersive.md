# diskOSlogisch – Immersive milestone 1

Base: original b0hemia/diskOS, commit 30d36f99d70480d5211bda49fab3c497d93fc21e. No Disco code was copied in this milestone. The Disco behavior is a design reference, not a replacement UI.

## Implemented prototype
- Options > Immersive opens the existing full-screen art overlay in an independent rotating mode for local music.
- Existing Full-screen Art remains static; existing themes, navigation, and tap-to-close behavior are retained.
- Native or small RAM cover rotates once per nine seconds, with a stationary center spindle; file-only artwork stays static to avoid the upstream LVGL rotation limitation.
- Rotation stops when paused, screen is dark, overlay is closed, or RAM artwork is unavailable. Uses the existing playback status and art lifecycle.

## Acceptance checks (not yet run on a Disc)
1. Open Full-screen Art and verify the original static view.
2. Open Immersive with a local track; verify cover rotation and stationary spindle. Pause, resume and close; ensure rotation freezes and resumes without jumping on pause.
3. Switch tracks (with/without art); check stale cover never appears and no crash occurs when sharp artwork is replaced.
4. Verify screen-off stops animation, wake resumes, and no animation runs under a closed overlay.
5. Change theme and repeat; check unchanged normal Now Playing and Options controls, books, AirPlay and Cast.
6. Build target mq_ui using ui/README.md and measure frame rate, CPU, and touch responsiveness on hardware. Do not flash/install until build and device checks are ready.

## Next
CD and richer vinyl rendering; circular scrub with identity-checked seek; lyrics; queue; listening stats; playlist covers. Do not modify stock firmware, boot or update trust infrastructure for this UI prototype. Resolve fork OTA signing separately before releasing firmware.
