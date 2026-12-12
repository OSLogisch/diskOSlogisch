# diskOSlogisch — Immersive interaction prototype

Base: original b0hemia/diskOS. No additional Options row: the original **Full-screen Art** entry opens Immersive during local music playback. Books and remote sources retain their original static view.

- Tap the artwork: alternate between rotating vinyl (groove band and spindle) and plain rotating cover.
- Swipe from the left edge toward the right: close the overlay, returning to Now Playing; same distance/direction as the original Now Playing Back gesture, no time limit.
- Rotate the artwork with a finger: clockwise advances, counterclockwise rewinds. One revolution covers one song; preview target time and seek once on release. Start outside the reserved left edge and outside the centre dead zone. Cancel on track/source change or modal interruption.
- Rotation freezes on pause, while scrubbing and when the display is off. Missing or file-only artwork stays static.
- Visual style defaults to Vinyl and is retained in memory across openings, not persisted across restarts.
- Normal UI, boot, update and audio engine are unchanged.

## Checks
Standalone math test: from ui/, run `cc -std=c11 -Wall -Wextra -Werror tests/immersive_scrub_test.c -lm -o /tmp/immersive_scrub_test && /tmp/immersive_scrub_test`.

Device acceptance (not yet verified): use the existing Options entry, tap twice, swipe back, scrub both directions including across 0 degrees, check pause/resume, start/end clamping, track change during drag, dialog interruption, no artwork, and screen sleep. Compare original themes and test playback after seeking. Build mq_ui per ui/README.md; measure CPU and frame rate before any installation. CD rendering and synced lyrics are outside this change. No flash/update compatibility is established.
