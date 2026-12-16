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
- Implemented first artist page: both grouping modes, All Songs, exact Play
  All/Shuffle, and local portraits. Copy a JPEG/PNG/BMP named after the artist
  (e.g. RIN.jpg) into .diskos/artists/ on the SD card. Initials are used if no
  local picture exists. Online fetching is not yet implemented.
- Implemented compact independent three-card strips stacked vertically:
  Albums, EPs, Singles and Unclassified. Side taps or horizontal gestures
  step a strip; center opens the exact release. Decode nearby covers on
  demand; preserve scroll/selection. Full inertial animation and hardware
  gesture qualification remain open.
- Qualify round-screen touch and rendering on the default theme and the
  alternative themes, exact playback identities, duplicate album names, missing
  tags, SD removal and rescan. Keep the existing queue and stock playback intact.

## Artist carousel and release-index follow-up
The compact strips now have a short event-driven settle animation and a page-local cache of up to six previously decoded size variants (maximum 261 KiB; released on page close or art-cache generation change). No extra timer or decoding per animation frame. This is not full inertial drag. A transiently unreadable release is still shown under the conservative fallback, but explicitly reopening the category retries incomplete reads instead of treating that temporary result as authoritative until the next library scan. Valid untagged files remain cache hits.
