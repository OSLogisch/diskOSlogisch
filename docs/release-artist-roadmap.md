# Release categories and artist page

The stock song catalogue does not expose a reliable primary release type.
The initial native FLAC reader recognises RELEASETYPE and MUSICBRAINZ_ALBUMTYPE
without decoding audio. Conflicts and missing metadata remain distinct from a
known type. This reader is not yet wired into the library.

- Index release metadata off the UI thread under the existing SD lease.
  Cache by raw album-owner/album identity and media generation, not just
  album title. Verify conflicting tags across tracks; never split a multi-disc
  release. Other audio formats and optional user overrides need explicit support.
- Add Albums, EPs and Singles categories using the filtered, keyed catalogue.
  Unknown or conflicting releases remain visible, not silently classified or lost.
  Reuse the stock exact-album play plans for playback and queue actions.
- The artist page should preserve existing artist/album-artist grouping and
  offer All Songs, Play All, Shuffle and an artist image. Use a real local
  artist image or an opt-in cached online image; use initials when unavailable.
  Do not use an unrelated album cover as an artist portrait.
- Reuse the existing Cover Flow sprite/cache design in compact, independent
  horizontally browsable strips stacked vertically: Albums, EPs, Singles.
  A single shared renderer must not conflate the three selections. Decode only
  visible/nearby covers and preserve scroll/selection on Back.
- Qualify round-screen touch and rendering on the default theme and the
  alternative themes, exact playback identities, duplicate album names, missing
  tags, SD removal and rescan. Keep the existing queue and stock playback intact.
