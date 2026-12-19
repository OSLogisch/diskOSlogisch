<p align="center"><img src="docs/assets/logisch-banner.svg" alt="diskOSlogisch — Your music. Your Disc." width="100%"></p>

<p align="center">
  <a href="https://github.com/OSLogisch/diskOSlogisch"><img src="https://img.shields.io/badge/device-FiiO%20Snowsky%20Disc-354840?style=flat-square" alt="FiiO Snowsky Disc"></a>
  <a href="docs/PROJECT_STATUS.md"><img src="https://img.shields.io/badge/status-in%20development-C5A66B?style=flat-square" alt="In development"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-A8D8A9?style=flat-square" alt="GPL-3.0-or-later"></a>
  <a href="https://github.com/OSLogisch/diskOSlogisch/actions"><img src="https://img.shields.io/badge/builds-GitHub%20Actions-354840?style=flat-square&logo=github" alt="GitHub Actions"></a>
</p>
<p align="center">
  <a href="#the-experience">Features</a> · <a href="#a-look-at-diskos">Gallery</a> · <a href="#server-mode">Server Mode</a> · <a href="#development">Development</a> · <a href="#installation">Installation</a> · <a href="docs/README.md">Docs</a>
</p>

**diskOSlogisch** is an independent fork of [diskOS](https://github.com/b0hemia/diskOS) for the FiiO Snowsky Disc. It builds on the original round-screen interface and stock audio engine, with a focus on immersive listening, a more flexible music library and managing your own music without a computer.

> [!IMPORTANT]
> This fork is under active development. The default branch contains the upstream diskOS 1.2.3 base; the extensions below live in the active integration branch `experimental/server-mode`. They are not a hardware-qualified fork release. Do not flash experimental artifacts onto a daily-use Disc.

## The experience

<table>
<tr>
<td width="50%" valign="top">
<h3>Immersive listening</h3>
Turn Full-screen Art into a rotating vinyl record or cover. Tap to switch styles, rotate to seek and hide metadata for a cleaner view.<br><br>
<a href="https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/diskoslogisch-immersive.md">Explore Immersive Mode</a>
</td>
<td width="50%" valign="top">
<h3>Make Up Next yours</h3>
Play Next, Add to Queue, reorder and remove individual tracks, albums and playlists. Persistent, duplicate-aware queue editing with experimental live playback adapters.<br><br>
<a href="https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/diskoslogisch-queue.md">Explore the queue</a>
</td>
</tr>
<tr>
<td valign="top">
<h3>Playlists as albums</h3>
Browse playlists with the familiar Cover Flow, switch back to a list, and give each playlist its own artwork.<br><br>
<a href="https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/diskoslogisch-playlists.md">Explore playlist browsing</a>
</td>
<td valign="top">
<h3>Discover your library</h3>
Artist pages, local artist portraits and separate Albums, EPs, Singles and Unclassified categories based on supported FLAC and MP3 release tags.<br><br>
<a href="https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/docs/release-artist-roadmap.md">Explore release browsing</a>
</td>
</tr>
</table>

These are development-branch features, not claims of production readiness.

## A look at diskOS

The original diskOS interface is the visual foundation: eight themes, a circular display and a local-first library.

<p align="center"><img src="docs/assets/themes-home.png" alt="Eight original diskOS home-screen themes" width="100%"></p>

<table>
<tr>
<td align="center" width="33%"><img src="docs/tour/cover-flow.png" width="230" alt="Original album Cover Flow"><br><b>Cover Flow</b><br><sub>Browse by artwork</sub></td>
<td align="center" width="33%"><img src="docs/tour/lyrics-timed.png" width="230" alt="Original timed lyrics screen"><br><b>Lyrics</b><br><sub>Follow the music</sub></td>
<td align="center" width="33%"><img src="docs/tour/keyboard.png" width="230" alt="Original search keyboard"><br><b>Search</b><br><sub>Find your next track</sub></td>
</tr>
<tr>
<td align="center"><img src="docs/tour/beam-picker.png" width="230" alt="Original Beam receiver picker"><br><b>Beam</b><br><sub>Cast and AirPlay output</sub></td>
<td align="center"><img src="docs/tour/beam-now-playing.png" width="230" alt="Original Beam Now Playing screen"><br><b>Now Playing</b><br><sub>Playback controls</sub></td>
<td align="center"><img src="docs/tour/airplay-receiving.png" width="230" alt="Original AirPlay Receiving screen"><br><b>AirPlay Receiving</b><br><sub>On supported firmware</sub></td>
</tr>
</table>

*Gallery: existing upstream diskOS screenshots, not captures of the new fork features.* [Full interface tour →](docs/TOUR.md)

## Server Mode

**Your phone becomes the music manager.** Server Mode is built into the regular V2.57 beta UI and lets a browser on the same Wi-Fi network or the Disc's own hotspot manage music and playlists through a temporary on-device web service.

| Music library | Playlist management |
| --- | --- |
| Browse and search local tracks | Create, rename and delete staged playlists |
| Upload, download and manage files (opt-in SD writes) | Add, remove and reorder tracks |
| Edit FLAC and supported MP3 tags | Edit playlist artwork |
| Edit album metadata, covers and lyrics | Save drafts and synchronize on clean exit |

The native and web UI use explicit ownership checks, bounded staging and separate read-only, file and playlist sessions. V2.57 offers Read Only and Full Access (the default for new settings). Existing read-only preferences stay read-only. Real-library writes are a beta feature, **not yet hardware-qualified for production use**. Actual device and iPhone Safari acceptance, SD durability and resource measurements remain outstanding; the preview uses unencrypted local HTTP.

[Server Mode documentation](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/experimental/server-mode/README.md) · [Device qualification checklist](https://github.com/OSLogisch/diskOSlogisch/blob/experimental/server-mode/experimental/server-mode/DEVICE-TEST.md)

## Development

| Workstream | Status |
| --- | --- |
| Immersive Mode and rounded covers | Implemented in development |
| Playlist Cover Flow and artwork | Implemented in development |
| Artist pages and release categories | Implemented in development |
| Editable playback queue | Saved queue enabled by default, opt-in beta live playback; hardware gates remain |
| Server Mode | Bundled SD read-only, opt-in SD management, native playlists, hotspot and resumable transfers; device qualification pending |
| Independent Wi-Fi update pipeline | Prepared; release qualification pending |

See the [development status & roadmap](docs/PROJECT_STATUS.md) for the remaining work and qualification boundaries.

| Branch | What you will find |
| --- | --- |
| [main](https://github.com/OSLogisch/diskOSlogisch/tree/main) | Upstream base and project documentation |
| [feature/immersive-mode](https://github.com/OSLogisch/diskOSlogisch/tree/feature/immersive-mode) | Historical native UI, library and queue branch (retained) |
| [experimental/server-mode](https://github.com/OSLogisch/diskOSlogisch/tree/experimental/server-mode) | Active integration: native UI, queue, library and Server Mode |

[Open development PR](https://github.com/OSLogisch/diskOSlogisch/pull/2) · [Actions](https://github.com/OSLogisch/diskOSlogisch/actions) · [Issues](https://github.com/OSLogisch/diskOSlogisch/issues)

## Installation

> [!WARNING]
> Installing replaces the Disc's system software. Keep a separate stock firmware backup, back up the SD card, and read the recovery instructions before flashing. Do not disconnect during a flash.

For **diskOSlogisch V2.57 beta**, see the [integrated build and installation instructions](docs/regular-beta-install.md). The branch CI produces a normal installer-input artifact separately from the diagnostic build.

For the **original diskOS 1.2.3**, the upstream installer supports stock firmware V2.09, V2.28, V2.40 and V2.57, with host packages for Linux, macOS and Windows. The installer requires the matching official firmware archive and builds the image locally.

- [Original diskOS releases](https://github.com/b0hemia/diskOS/releases) — upstream software, without the new fork features.
- [Installation, update and recovery guide](docs/INSTALL.md) — requirements, USB setup, flashing and restore.
- [Emergency recovery instructions](RECOVERY.txt) — what to do if flashing fails or its outcome is uncertain.
- [Fork releases](https://github.com/OSLogisch/diskOSlogisch/releases) — check release notes and qualification before installing anything.

The fork's current device qualification focuses on **V2.57**. Upstream release signing and the fork's independent update trust are distinct. A CI artifact, experimental branch, or passing host test is not a supported installation.

Never redistribute generated `diskos_*.bin` images: they contain FiiO's root filesystem. Share source and installer tooling instead.

## Documentation

| Start here | Technical references |
| --- | --- |
| [Documentation index](docs/README.md) | [Hardware notes](docs/HARDWARE.md) |
| [Interface tour](docs/TOUR.md) | [UI development](docs/DEV_WORKFLOW.md) |
| [Development status](docs/PROJECT_STATUS.md) | [Design system](docs/DESIGN_SYSTEM.md) |
| [Installation & recovery](docs/INSTALL.md) | [Privacy & network behavior](docs/PRIVACY.md) |

## Credits & license

diskOSlogisch builds on the original [diskOS by b0hemia](https://github.com/b0hemia/diskOS) and its contributors. The upstream project deserves credit for the interface, installer, reverse engineering and the screenshots used here. [diskos-disco](https://github.com/zmd22/diskos-disco) is a separate community fork and a reference for queue research.

If you enjoy the original diskOS, you can [support its maintainer on Ko-fi](https://ko-fi.com/b0hemia).

Free software under the [GNU GPL v3.0 or later](LICENSE), with separate third-party licenses and notices in [NOTICE.md](NOTICE.md) and [licenses/](licenses/). For historical licensing and corresponding source, see [SPL_SOURCE.md](SPL_SOURCE.md). Neither project is affiliated with or endorsed by FiiO, Snowsky or Ingenic.

[Contribute](CONTRIBUTING.md) · [Report a security issue privately](SECURITY.md) · [Upstream README preserved at the original base revision](https://github.com/OSLogisch/diskOSlogisch/blob/30d36f99d70480d5211bda49fab3c497d93fc21e/README.md)
