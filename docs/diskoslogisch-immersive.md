# diskOSlogisch — Immersive interaction prototype

Base: original b0hemia/diskOS. No additional Options row: the original **Full-screen Art** entry opens Immersive during local music playback. Books and remote sources retain their original static view.

- Tap the artwork: alternate between rotating vinyl (groove band and spindle) and plain rotating cover.
- Swipe from the left edge toward the right: close the overlay, returning to Now Playing; same distance/direction as the original Now Playing Back gesture, no time limit.
- Rotate the artwork with a finger: clockwise advances, counterclockwise rewinds. One revolution covers one song; preview target time and seek once on release. Start outside the reserved left edge and outside the centre dead zone. Cancel on track/source change or modal interruption.
- Rotation freezes on pause, while scrubbing and when the display is off. Missing or file-only artwork stays static.
- Visual style defaults to Vinyl; the existing atomic configuration stores Vinyl, spinning cover or static cover across restarts.
- Normal UI, boot, update and audio engine are unchanged.

## Checks
Standalone math test: from ui/, run `cc -std=c11 -Wall -Wextra -Werror tests/immersive_scrub_test.c -lm -o /tmp/immersive_scrub_test && /tmp/immersive_scrub_test`.

Device acceptance (not yet verified): use the existing Options entry, tap twice, swipe back, scrub both directions including across 0 degrees, check pause/resume, start/end clamping, track change during drag, dialog interruption, no artwork, and screen sleep. Compare original themes and test playback after seeking. Build mq_ui per ui/README.md; measure CPU and frame rate before any installation. CD rendering and synced lyrics are outside this change. No flash/update compatibility is established.

## Vinyl appearance revision
The vinyl mode uses a precomputed 360px ARGB texture: a dark pressed record, fine concentric grooves, subtle opposing reflections, a narrow rim and small spindle opening. The entire album artwork is scaled to the circular 184px label rather than using a large cover crop. The black record uses high-contrast white metadata in every theme. Texture memory is about 506 KiB while open and released after closing; cover mode does not require it on first open. The texture is never regenerated per frame. Allocation failure falls back to plain cover. Run `cc -std=c11 -Wall -Wextra -Werror -O2 tests/immersive_vinyl_test.c -lm -o /tmp/immersive_vinyl_test && /tmp/immersive_vinyl_test` from ui/. Standalone texture rendering is checked separately from LVGL and the target firmware build.

## Metadata tap toggle
Tap the lower text zone (x=60–299, y=280–359) to hide or restore the title, artist and background scrim. Taps elsewhere still switch vinyl/cover. A circular drag temporarily shows the seek-time preview even with metadata hidden, and release/cancellation restores the chosen visibility. Metadata starts visible on a new installation; a deliberate visibility toggle is saved in the existing atomic configuration and restored on reopen/restart. Static remote/book views are unchanged. Device acceptance: toggle twice in both styles, scrub with text hidden, change tracks with text hidden, and verify back swipe and reopen.

## Integration review
The overlay now receives LVGL PRESSED/PRESSING/RELEASED/PRESS_LOST directly, so a tap coalesced into a single main-loop read is not lost; the main loop swallows the visible overlay's gesture. Existing Now Playing Back geometry is retained. Automatic screensaver may cover Immersive temporarily, while other navigation closes it; gesture state is cancelled on transitions, modal interruption and screen-off. Borrowed artwork is detached on close/invalidation. Vinyl text uses dedicated fixed theme roles in all built-in palettes, avoiding the upstream check-theme violation. Both native tests are part of ui/tests/Makefile's run target. Full target compilation and physical gesture/frame-rate validation remain required.

Profile builds report completed framebuffer updates and the longest interval
between them while the cover spins. The count uses the last flush of each
LVGL refresh. During a backspin, the position preview is formatted only when
the displayed second changes. The overlay keeps the pointer until release,
ignores repeated coordinates and uses the latest confirmed position when the
circular motion starts. The centre dead zone cannot initiate a seek. The Disc
still needs frame-rate and gesture measurements.
