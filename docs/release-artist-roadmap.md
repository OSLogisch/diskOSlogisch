# Release categories and artist page

The stock song catalogue does not expose a reliable primary release type.
The initial native FLAC reader recognises RELEASETYPE and MUSICBRAINZ_ALBUMTYPE
without decoding audio. Conflicts and missing metadata remain distinct from a
known type. The reader now feeds a one-shot, generation-fenced FLAC catalogue.
Albums, EPs, Singles and Unclassified are available as separate native Cover
Flow entries. All Releases retains the original unfiltered browser.

- Implemented: off-UI indexing with short per-file SD leases, exact album-owner
  identity, media/library generation checks, and conflict merging across tracks.
  The current release list is in RAM; a separate persistent SQLite index caches
  per-file tags by path, device/inode, size, mtime and ctime. Unchanged files
  require only stat; malformed/unreadable files are never persisted. Other audio
  formats and optional user overrides remain open.
- Implemented: filtered categories, unknown/conflicting releases, native exact
  album play plans, and exact track lists with existing queue actions. Entries
  without a usable album key remain in the unfiltered Songs/All Releases views.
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
