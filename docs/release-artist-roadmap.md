# Release categories and artist page

The stock song catalogue does not expose a reliable primary release type.
The initial native FLAC reader recognises RELEASETYPE and MUSICBRAINZ_ALBUMTYPE
without decoding audio. Missing, unreadable and conflicting type metadata
remain Unclassified (no audio tags are modified). Explicit overrides remain
separate from detected categories. The reader now feeds a one-shot, generation-fenced FLAC catalogue.
Albums, EPs, Singles and Unclassified are available as separate native Cover
Flow entries. All Releases retains the original unfiltered browser.

- Implemented: off-UI indexing with short per-file SD leases, exact album-owner
  identity, media/library generation checks, and conflict merging across tracks.
  The current release list is in RAM; a separate persistent SQLite index caches
  per-file tags by path, device/inode, size, mtime and ctime. Unchanged files
  require only stat, and malformed or unreadable files are never persisted.
  The index reads MP3 ID3, embedded ID3 chunks in WAV and AIFF/AIFC, APEv2
  text tags in Monkey's Audio, and Vorbis comments in Ogg Vorbis and Opus.
  Additional audio formats remain open.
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
The compact strips now have a short event-driven settle animation and a page-local cache of up to six previously decoded size variants (maximum 261 KiB; released on page close or art-cache generation change). No extra timer or decoding per animation frame. This is not full inertial drag. A transiently unreadable release remains Unclassified; explicitly reopening the category retries incomplete reads. Negative and conflicting cached tag results are reread on a new catalogue generation, but navigation reuses the RAM snapshot.

### Explicit online portrait import (first step)
On a computer with the mounted SD card, run `python tools/artist-portrait.py "Artist name"` to list Wikimedia Commons file candidates. Select the exact file yourself (names may be ambiguous). Run again with `--file "File:Example.jpg"` to inspect attribution and license; after reviewing, add `--sd /path/to/card --accept` to save a bounded JPEG/PNG with its attribution JSON into the existing .diskos/artists directory. Existing portraits are never overwritten. No network calls happen on the Disc. This is a manual online importer, not native automatic artist search or phone-only setup. The API uses the documented Commons imageinfo interface. The user must check identity and license; a missing photo remains initials.

### On-device online portrait search (explicit)
Artist pages now have Find online portrait. Connected Wi-Fi is required. Only a tap sends the artist name to Wikimedia Commons; select a named file and review the attribution before saving. Up to five results, 64 KiB JSON and 512 KiB image, a 15-second request deadline, no automatic lookup, redirects disabled and no certificate-check bypass. A cancellable worker uses the existing bounded process runner. Existing portraits and credit files are never overwritten. Writes use existing SD ownership guards and store only under .diskos/artists; failure removes files created by that attempt. An abrupt power loss during a new portrait write may leave an incomplete new file/credit; no music is modified. No artwork previews before selection yet; results can be ambiguous and require manual identity review. Native HTTPS capability and actual SD behavior are still device tests.


Open an album from a release category or artist page, then choose **Category**
to set Album, EP, Single or Unclassified. **Automatic (from tags)** clears
the override. The Disc stores this preference separately from the disposable
tag cache, keyed by the exact album and album owner. It applies to that key
across library refreshes and SD card changes, without rewriting the music.

## Extended release readers and refresh

Native classification also reads MP4/M4A/ALAC freeform and mdta text tags,
DSF and DFF ID3, ASF/WMA extended string descriptors, AAC/TTA leading ID3,
and WavPack/Musepack APEv2. ALBUMTYPE aliases and NUL-separated values are
recognized. Large unrelated ID3 artwork or custom text does not require a
whole-tag allocation. The same reader dispatcher powers release-probe.
Cache schema 6 rebuilds older classifications. RAM classifications are also
invalidated on SD access generation changes, not only mount/library changes.
Selecting Automatic (from tags) explicitly bypasses cached tag results for
one complete indexing pass; manual overrides remain separate. The original
Souly file was previously parsed as Album; the on-device cause remains to
be confirmed rather than assuming a parser failure.

The supplied reference FLAC has RELEASETYPE=album and is recognised by the production reader. The catalogue regression reproduces a stale negative cache hit with the correct reference file; the catalogue now re-reads such entries. Category shows the detected type (before any override), unreadable paths and untagged paths. The exact cause on the physical Disc remains to be confirmed.

A successfully committed manual Rescan Library requests a complete release-tag pass, even when a matching positive cache entry exists. The release catalogue worker runs after the scan, without blocking the UI or requiring the category to be opened. Automatic scans keep the existing cache policy. A cancelled or unsuccessful scan does not request the full pass; explicit category overrides are preserved.
