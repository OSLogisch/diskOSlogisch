# Development status

[← Project home](../README.md)

**Snapshot: 19 December 2026.** This is a source-development overview, not a release announcement. Host tests, screenshot fixtures, cross-compilation and real hardware acceptance are different milestones.

| Area | Current state | Remaining qualification |
| --- | --- | --- |
| Upstream diskOS 1.2.3 | Base on `main` | Follow upstream installation and compatibility guidance |
| Immersive listening | Vinyl/cover rotation, touch scrubbing, metadata visibility implemented in active integration branch | Physical gestures, frame rate and battery |
| Playlist Cover Flow | Native cover browser, List alternative and custom artwork implemented | Touch, rendering, playback identity |
| Editable Up Next | Persistent duplicate-aware queue, Copy-first/editable navigation, bounded 128-occurrence history, verified native-copy key bursts, CUE/ISO subtrack acknowledgement | Physical stock-player ownership, edge gestures, gap/latency and device acceptance |
| Artist & release browsing | Artist pages, local and online portraits, FLAC/MP3 release classification and category strips implemented | Original Souly files, additional formats, device rendering |
| Server Mode | Bundled RAM, guarded SD management, native playlist sync (1,024 tracks), two bounded concurrent downloads with browser checkpoints, deferred post-write scan and journal recovery | Physical V2.57 handoff and durability, actual iPhone DHCP/Safari and resource tests |
| Wi-Fi updates | Fork-specific signing and release workflow prepared | Qualified bootstrap, explicit release authorization and hardware rollback |

## Branches

| Branch | Purpose |
| --- | --- |
| [main](https://github.com/OSLogisch/diskOSlogisch/tree/main) | Upstream base and public project overview |
| [feature/immersive-mode](https://github.com/OSLogisch/diskOSlogisch/tree/feature/immersive-mode) | Historical native UI and queue branch; preserved |
| [experimental/server-mode](https://github.com/OSLogisch/diskOSlogisch/tree/experimental/server-mode) | Active integration branch and qualification |

The recovery branch `backup/server-mode-7265f84` preserves the recovered history; never reset or force-push over it. [Active draft PR #2](https://github.com/OSLogisch/diskOSlogisch/pull/2) tracks integration. All software CI checks for `dd7e14f`, including the regular and preview MIPS build, passed; this is not hardware qualification.

## What to test next

1. Validate the exact target binaries and intended commit on a V2.57 test Disc, with recovery prepared.
2. Qualify queue playback and stock ownership, physical controls, duplicates, shuffle restoration and end-of-list handling.
3. Qualify Server Mode read-only handoff before any disposable-card write test; measure memory, exit latency and recovery behavior.
4. Validate native rendering and gestures, plus the browser UI on an actual iPhone.
5. Review installation and update trust before any public fork release.

## Detailed engineering notes

- [Immersive interaction](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/diskoslogisch-immersive.md)
- [Playlist Cover Flow](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/diskoslogisch-playlists.md)
- [Queue implementation](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/diskoslogisch-queue.md) and [device qualification](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/queue-device-qualification.md)
- [Artist and release categories](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/release-artist-roadmap.md)
- [Server preview](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/experimental/server-mode/README.md) and [device checklist](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/experimental/server-mode/DEVICE-TEST.md)
- [Fork OTA trust and release procedure](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/logisch-ota-release.md)

Preview artifacts are not installable production releases. A passing software test does not establish safe player or SD-card behavior on the Disc. See [Actions](https://github.com/OSLogisch/diskOSlogisch/actions) for individual runs and commit-specific evidence.
