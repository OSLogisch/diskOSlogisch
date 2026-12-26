# Server Mode — isolated proof 09

Standalone HTTP proof, read-only by default, deliberately not included in firmware, installer, OTA or boot scripts.

Build on Linux: `cc -std=c11 -Os -Wall -Wextra -Werror server.c -o server-preview`.
Test: `python3 smoke.py ./server-preview`, `python3 write_smoke.py ./server-preview`, `python3 tag_smoke.py ./server-preview` (requires reference `flac`), and `node album_browser_test.js` (embedded JavaScript syntax and album-scope logic, not actual Safari interaction).
For device experiments, use only a separate disposable directory of copied tracks.
The CI MIPS glibc binary is an ABI experiment, not qualified for the Disc. Prefer the existing diskOS musl cross compiler with `-static`.

Run: `./server-preview 192.168.1.24 8080 /path/to/test-music`.
Replace the address with the actual private interface address. Open the printed URL in Safari and paste the temporary random code.
Navigate directories, refresh and download regular files directly with the browser. Downloads stream in 16 KiB blocks; no full-file browser blob or server allocation.
Lock clears the browser cookie; stop the process to revoke the startup code and all copied cookies. Ctrl-C/SIGTERM stops it; maximum process lifetime 15 minutes. Individual downloads are limited to 120 seconds or remaining lifetime; no range/resume or parallel transfers yet. Directory lists are bounded, not paginated.

HTTP is unencrypted, including access code and session cookie: use only loopback or an isolated trusted test network, never shared/public Wi-Fi.
No wildcard bind, no CORS, exact Host check, bounded headers and connection times. Cookie HttpOnly/SameSite=Strict (not Secure because this is HTTP). Path components are individually opened relative to a held directory fd; reject hidden components, traversal, symlinks, other mounts, special files and hardlinked files. Only use a root that is not concurrently modified. This is not a complete security audit.

Explicit `--write-test` enables folder creation and sequential multi-file upload in a disposable, exclusively owned test directory. The server streams raw bodies in 16 KiB blocks (max 1 GiB/file, 10 minutes/file or remaining session lifetime); it syncs the temporary file, then uses Linux renameat2(RENAME_NOREPLACE). Unsupported kernels/filesystems fail closed; no overwrite fallback. Directory sync failure after publication is reported as created with a durability warning in the response and log. Disconnect or ordinary termination before publication removes the temporary file; a power loss/SIGKILL can leave a hidden `.diskos-upload-*` file requiring manual cleanup. No automatic recovery yet. Write test also supports no-replace rename and move of files/folders, streaming no-replace copy of regular files (up to 1 GiB), and permanent deletion of individual files or empty directories after browser confirmation. No recursive copy or delete; no trash or undo yet. Move uses the same Linux no-replace syscall; copy is staged and synced before publication. FLAC metadata is edited through two explicit browser actions: Edit song or Edit album (a chosen folder, or the currently open non-root folder). Album scope defaults to direct tracks; nested folders can be explicitly included for multi-disc albums. Before writing, the browser enumerates the complete bounded scope (max 256 FLACs, 64 folders, 8 nested levels), refuses truncated listings, lists the affected paths, reports unsupported audio files, and reads every target's tags. Shared values are prefilled, differing values are marked Mixed. Album mode exposes only ARTIST, ALBUMARTIST, ALBUM, DATE, GENRE and RELEASETYPE plus front covers, protecting individual titles, track/disc numbers and lyrics. Writes remain sequential per-file, not all-or-nothing. Arbitrary multi-selection was replaced with these two actions. Supported fields: title, artist (including repeated values), album artist, album, date, genre, track/disc numbers and both common total spellings, release type, comment and composer. Only explicitly checked keys change; unchecked comments, unknown tags, vendor, other metadata blocks (including pictures) and encoded audio are preserved. Clearing a field removes its entries. Existing multiline values are preserved by the single-file browser editor. The bounded parser rejects duplicate/malformed comments, oversized metadata (256 KiB comment / 32 MiB total) and unsupported formats. The edit streams a new file, syncs and atomically replaces the original after checking its identity/stat. Requires exclusive ownership; this is not a compare-and-swap against external writers. Power loss can leave hidden `.diskos-tag-*` temporary files; full-file rewrite needs free space. Batch is per-file, not all-or-nothing. Embedded LYRICS, UNSYNCEDLYRICS and SYNCEDLYRICS (including line breaks) can be patched. Front-cover count, replacement and removal are supported for FLAC, including sequential batch operations. Browser converts JPEG/PNG to bounded RGB/RGBA PNG (max 1000 px browser output, server accepts up to 1200 px and 2 MiB); server checks container and CRCs, not compressed pixel data. Only picture type 3 is removed/replaced; other pictures and encoded audio are preserved. No actual cover image preview yet, no external LRC editor, MP3, stock database access, persistent service or Working Mode integration yet. Next: device ABI/resource checks, trusted transport and pairing, Working Mode lifecycle (alongside USB Storage with every existing mode preserved), playback/USB interlocks, transactional writes, tags and stock library refresh. No release tags or OTA; merge only after approval.


## Isolated Working Mode UI proof

`make -C ui server-preview-ui` with the normal diskOS cross-toolchain/dependencies builds `ui/out/server-preview/mq_ui.server-preview` and `server-preview`, not an installer. No OTA/release packaging consumes these outputs. The row appears only in this UI binary, alongside USB Storage, and opens the native themed dialog. A supervised child reports its actual URL and access code; exit, leaving Working Mode, playback/source change or WLAN address loss stops it. Parent-death SIGKILL is a further best-effort safeguard; abrupt exit can leave hidden staging files in the volatile test root. No idle child or polling timer when stopped. The actual source mode is still Local; this is a sandbox UI proof, not a production source handoff. Only an explicitly prepared, owner-controlled tmpfs mount `/tmp/diskos-server-preview/music` (separate filesystem, maximum 32 MiB, recommended 16 MiB) and executable `/tmp/diskos-server-preview/server-preview` are accepted. The capacity limit prevents an upload filling the general system tmpfs. The scratch mount must be prepared by a device tester, not the UI. Never bind-mount music or use the real SD library. No hardware installation or full UI link verified yet. Production integration must prove physical player interlock and SD ownership, stop before USB export, and refresh the library safely; no automatic scan at this stage.


## V2.57 SD ownership proof (read-only, not qualified on hardware)

By default the bounded RAM scratch server is unchanged. A device tester can explicitly opt in by preparing a secure regular marker `/tmp/diskos-server-preview/use-sd-test` and an ordinary directory `/tmp/sdcard/diskos-server-test` containing copies of tracks. No write flag is passed in this mode. The experimental UI requires guarded V2.57, fresh confirmed Local mode evidence, idle playback, no receiver/beam/scan, locally mounted SD. It records a boot-scoped handoff marker, closes local admission and waits for leases/writers, then requests the existing NO_WORK_MODE interlock and requires a newer mode-2 report, exactly one observed mode change, plus closed PCM for 300 ms. Loss of generation, media, mode, quiet, WLAN, shutdown or navigation stops the helper. The gate is restored only after reaping the helper and a newer Local mode-8 report with exactly one observed mode change; uncertainty holds SD admission until reboot. USB/source changes and theme re-exec are refused while the gate is held. No stock player ownership proof across all physical actions exists yet: no real library writes enabled, no automatic scan because SD access is read-only. The test folder must never contain irreplaceable music. The current UI build target replaces both modes.o and main.o with isolated objects.

## Native UI captures and full cross-link

Preview-only mode rows now size themselves from font line heights and leave a four-pixel separation between title and subtitle. The dialog uses a separate heading and increased line spacing; Exit keeps the modal visible while the server/player handoff is finishing. The screenshot fixture renders the production layout with a simulated default-theme header and device state, not real hardware. The separate Server Preview full MIPS build workflow cross-links the two preview binaries with the existing pinned V2.57 inputs and musl toolchain. It uploads only an unqualified Actions artifact, never an installer, release or OTA. Triggered once on workflow addition, then manually on the experimental branch to avoid rebuilding toolchains on every small change. Do not use these binaries on a production library without hardware qualification.

## Manual staging and library-return test

The full MIPS artifact workflow now includes stage-preview.sh and DEVICE-TEST.md. Staging is volatile and never starts the UI, flashes, or writes the SD. The optional `sd-scan` marker is solely for a device tester to exercise the existing scanner after an explicitly closed, clean read-only SD session and confirmed Local restoration. RAM, failed handoffs, non-explicit exits, busy scans and shutdown do not initiate a scan. It is not yet automatic detection of changed music; SD writes remain disabled. The full build must be rerun on this commit to obtain the new package.

## Preview 12: cover previews, sidecar LRC and mutation evidence

The browser now displays bounded embedded JPEG/PNG front covers (first track in album mode, not an assertion of identical artwork). It can read and create/update a sibling lowercase `.lrc` file for a single FLAC track. Only valid UTF-8 up to 128 KiB is supported, existing non-UTF-8 files and symlinks are refused; no automatic deletion of lyrics, and album mode cannot edit individual LRCs. Writes use staging and fsync, with exclusive test-root assumptions unchanged. Cover decoding remains browser-side. The helper reports successful mutations through exit status 10 (0 means no committed changes), including sync-warning cases; supervisor distinguishes clean changed exits from failures. The explicit SD scan test also requires the supervisor to have requested a stop. SD writes remain disabled and the scan remains an opt-in read-only qualification exercise; mutation evidence is preparation for future write-enabled sessions, not production auto-scan. A killed helper cannot reliably report changes.

## Preview 13: MP3 text tags and on-demand music library

Single-song MP3 editing supports simple ID3v2.3 and v2.4 text fields (title, artist, album artist, album, date/year, genre, track/disc including totals, composer). Writes preserve unedited frames and bytes after ID3v2, use the same staged replacement, and retain tag version. UTF-16LE with BOM is emitted for v2.3; UTF-8 for v2.4. Untagged plausible MPEG audio can receive a v2.4 header. One value per edited field; v2.3 date is year only. Extended/unsynchronised/flagged tags, unsupported or repeated edited text, ID3v1 on write and legacy date/time combinations are refused. No MP3 cover/lyrics editor or MP3 album batch yet. The new browser Music Library scans the selected folder on demand, recursively and sequentially, up to 512 FLAC/MP3 tracks and 128 folders, with no persistent index or stock DB access. Search/group by artist, album or songs; album groups distinguish physical parent folders, including multi-disc folders. Unreadable tags fall back to filenames and incomplete scans are marked partial. Existing FLAC album editing remains separate. Browser tests cover grouping and bounds; actual Safari and hardware tests remain outstanding.

MP3 tests include a real libmp3lame-encoded fixture (ffmpeg required on the CI host only), comparing encoded audio bytes and decoded PCM before/after tag edits. The Disc has no new codec dependency.

## Preview 14: MP3 parity and mixed album editing

MP3 release type uses TXXX RELEASETYPE (also reads MUSICBRAINZ_ALBUMTYPE); normal lyrics use USLT and synchronized lyrics use millisecond SYLT with line-level LRC input ([mm:ss.xx] or [mm:ss.xxx], one timestamp per line, monotonic). Existing readable language bytes are retained on lyric replacement; descriptors are normalized to empty on explicitly edited lyrics. Multiple same-key frames, unsupported timestamp formats and complex ID3 layouts are refused rather than silently collapsed. External UTF-8 LRC editing now works for MP3 too. APIC type 3 front covers can be previewed, replaced with the phone-generated PNG, or removed; other APIC frames remain untouched. Combined ID3 tag maximum is 2 MiB. Album folders can contain FLAC and MP3, optional nested disc folders included; only shared fields and front covers are modified, individual lyrics/title/track/disc remain protected. If MP3 is present, shared text edits accept one value per field. Album writes are sequential, not atomic across tracks. The library view links directly to the folder album editor. No real SD write permission, no new runtime library.

The experimental player now reads MP3 TXXX release type tags in its release catalogue too, with the same primary-type/conflict rules as FLAC. The new catalogue object is built only for the isolated UI target and uses a temporary preview cache, never the production cache. ID3 parser and preview-catalogue tests cover UTF-16/v2.3, UTF-8/v2.4, aliases/conflicts, malformed input and actual MP3 catalogue classification. Unsupported ID3 structures remain unclassified. The existing firmware branch and normal UI catalogue behavior are unchanged.

## Preview 14 bug-fix pass

ID3 writers now reject frame-count overflow and SYLT input whose canonical readback would exceed the text limit; short empty timestamp lines are supported. FLAC edits cannot grow beyond the scanner metadata/block limits. Folder enumeration marks read/stat errors as incomplete, so an album edit cannot silently skip entries on an I/O error. Mixed MP3 album edits validate year format before writing any file, malformed Unicode is rejected, and clearing mixed fields requires an explicit confirmation. Failed capability checks stay on login; failed helper exits remain visible. These are conservative fixes; real SD write access stays disabled.

## Preview 15: progressive library and WLAN capability qualification

The browser now reads FLAC/MP3 summary fields through a read-only authenticated endpoint, excluding lyrics, comments and irrelevant text decoding. The index yields 64-track batches; search and navigation work during the scan, and pause/resume or close cancels between batches (closing aborts the active HTTP request). A depth-first traversal replaces the 256-entry pending-folder queue. The safety limits are now 20,000 tracks, 4,096 folders, depth 24, and existing per-folder response/path limits; incomplete traversal is marked partial. Search/index state exists only in the phone's browser. Conventional Disc/CD subfolders are grouped by explicit album metadata, with numeric disc/track ordering in album detail. No stock DB access. A new read-only WLAN capability probe reports driver/tool/AP-mode evidence without enabling a hotspot, changing network config or reading saved credentials. The existing Wi-Fi stack manages wlan0, supplicant and DHCP with a reconciliation worker; a real AP transition requires device qualification and coordination with that worker. Do not run hostapd or kill stock Wi-Fi processes until qualified. Existing private LAN connection remains unchanged.

## Preview 16: album folder and ZIP import

The browser can upload a folder selection with relative paths (where the browser supports webkitdirectory), or a ZIP from the phone's Files picker. ZIP central/local headers, file sizes, path components, duplicates, overlapping regions, special Unix file types and CRC-32 are checked; only stored and raw-DEFLATE entries, UTF-8 names and single-disk non-ZIP64 archives are supported. The browser extracts one bounded entry at a time, never the Disc. Limits: 1,024 entries/folders, 128 MiB per ZIP entry, 2 GiB archive/expanded total, 1 GiB ordinary file, existing path limits. Unsupported browser DEFLATE support is reported; use Files to unpack or a stored archive. Existing folders may be reused after verifying directory access; upload endpoint refuses overwrite. Cancellation stops after the current mkdir or aborts active upload; completed files and directories remain and uncertain final results must be checked. No all-album atomic rollback. New functionality uses existing authenticated endpoints and stays RAM-test-only until real SD ownership qualification. Native browser helper tests cover import planning, ZIP formats and invalid entries; actual iOS folder chooser and Safari DEFLATE remain device tests.

## Preview 17: playlist draft and mobile browser layout

From the file manager or progressive music library, add individual FLAC/MP3 tracks or the currently indexed tracks of an album to a browser-only draft. Reorder with up/down buttons, remove tracks, name and save a new UTF-8 M3U8 at the exposed root. Relative paths prefer the importer's exact joined lookup (./ only for leading ambiguous characters), and the header uses #PLAYLIST: as the existing diskOS importer expects. Duplicate paths are skipped to match native playlist import behavior. Drafts are limited to 1,024 tracks/1 MiB and clear on lock/reset; saving refuses overwrite using the existing upload endpoint. This does not edit existing native playlists or guarantee native playback order; the user imports the file through the existing diskOS M3U import after Local restoration. In read-only SD mode creation remains unavailable. Mobile layout adds light/dark system colors, larger tap targets, safe-area margins, grouped controls and bounded playlist rendering, without external resources. Actual Safari rendering and on-device M3U import are still unqualified.

Before saving, the browser verifies every draft track still exists in a complete folder listing, once per distinct parent, refusing stale paths after rename/delete. The importer can still fall back to suffix matching if a file is moved later, so verify membership on device after import.

## Preview 18: complete session lifecycle barriers

RAM and SD sessions now participate in the shutdown drain, stop immediately on explicit quiesce and block source changes/theme re-exec until reaped and ownership restoration completes. Active sessions hold diskOS idle poweroff only, not explicit shutdown or battery protection. Starting is refused during pending theme reload or shutdown. Cancelling before the stock lock request waits for outstanding leases while requiring unchanged mode evidence; cancelling after the request waits for fresh mode-2 evidence and the same 300 ms quiet interval before restoring. Timeouts and ambiguous evidence remain fail-closed. The return path clears the boot-scoped handoff marker only after Local proof and before resuming admission. Invalid readiness output and startup timeouts are classified as failures even if the child exits zero after TERM. No real SD write permission was added. UI lifecycle calls are on the owner thread; hardware validation still needed.

## Preview 19: reference-inspired Safari dashboard

The signed-in default view is now an OLED-black library dashboard, with muted sage accent, compact track/album cards, actual filesystem capacity via an authenticated fstatvfs endpoint (RAM test vs SD explicitly labeled), search, album rows, and fixed Library / Upload / Tags / Settings tabs. Counts reflect the progressive browser index, not an invented total. Albums use color placeholders until bounded sequential artwork requests can load real covers; artwork is requested only after scanning and cleared when leaving the library. Existing file management, import, tag and playlist workflows remain reachable. The Tags tab includes file browsing, Upload respects the chosen destination, and Settings offers dark (default), light or system appearance and session lock. No remote assets or additional server processes. Actual mobile-browser rendering must be checked; no real SD write permission is enabled.

Completed browser indexes are reused across tabs within one session; any write attempt or refresh invalidates the index. The new independent browser workflow starts the actual C server with generated MP3 fixture albums and exercises the mobile viewport, live statistics, search, playlist draft, upload navigation, light theme and lock. Screenshots are Chromium mobile-viewport renders (not iPhone Safari or real device storage). The test fixture's counts/capacity are not hardcoded in the production UI.

## Preview 20: small refresh icon and mount proof

The library's Refresh text button is replaced by a muted 22px circular-arrow icon with a 44px target, accessible name and busy attribute; the rest of the approved layout is unchanged. Browser tests exercise the actual refresh action. SD handoff now obtains mount identity and media generation atomically under the existing SD admission mutex, rejects missing mount identity at entry, and requires the same nonzero mount ID throughout lock/return evidence. Transition diagnostics are emitted only on phase changes, without access codes or music paths. Ordinary SD admission semantics are unchanged; real SD writes are still disabled. Hardware qualification remains necessary.

## Preview 21: native playlist handoff proof

An opt-in `sd-playlist` stage extends the existing read-only SD scan test. Following explicit clean Exit, confirmed Local ownership, a committed scan with no unreadable files and the same positive mount identity, the UI imports exactly `diskos-server-test/server-test.m3u8`. A new bounded strict parser accepts the browser's canonical M3U8 format (1–64 ordinary FLAC/MP3 entries for initial hardware proof), no arbitrary paths, symlinks, duplicate names or members. The native importer uses the existing playlist registry/create/add functions within one transaction; exact SONG path matches, single ordinary row per entry and ordered membership verification are required. Any failed lookup or insertion rolls back. The test is one-shot; no background retries, no broad import and no native DB access from the server. Browser draft creation remains unchanged and real SD file writes remain disabled. Existing native importer remains unchanged. Hardware validation is mandatory.

## Preview 22: custom playlist covers

The playlist draft accepts an optional JPEG/PNG, previews a phone-converted bounded PNG, and allows replacing/removing the draft selection before saving. A new playlist saves as `<name>.m3u8` plus `<name>.m3u8.png` (no overwrite, checks both names first). The two files are sequential; an artwork failure is reported separately and never deletes the successfully saved playlist. For the explicit `sd-playlist-cover` hardware proof only, the Local player validates the fixed `server-test.m3u8.png` sibling before creating the playlist, retrieves the actual committed PID's monotone cover UID, and publishes to `PlaylistCovers/<UID>.png` with staged fsync and no-replace rename. No existing JPG/JPEG/PNG UID file is replaced; missing or invalid sidecar refuses this test import. Playlist DB and cover file cannot be committed as one atomic transaction, so the UI reports cover publication failures separately. No web-server access to native playlist DB or real SD file writes during Server Mode. The Local test explicitly writes one native cover after ownership restoration, not during the read-only server session. Existing native playlist editing remains outside scope.

The cover test uses a generated, valid one-pixel RGB PNG; host filesystem smoke tests exercise byte-for-byte UID publication, collision with an existing JPG/PNG, malformed PNG rejection and symlink refusal. The browser test uses the same valid image and verifies preview, removal, reselection and both saved files.

## Preview 23: reopen and edit saved playlists

The playlist dialog lists saved root M3U8 drafts and can reopen canonical browser-generated playlists with their validated PNG sidecar. A strict authenticated GET endpoint bounds file size and rejects unsupported M3U variants. Track-only changes can be saved back to the same filename through a guarded update endpoint: the browser sends the exact old bytes and proposed new bytes, the server validates both canonical forms and exact song paths, compares the original snapshot, stages and syncs the new content and checks source identity before replacement. No in-place name or cover changes; save a new copy for those, leaving the original untouched. Only the writable RAM test session permits changes. Native DB playlists are not edited. Real SD write permission remains disabled. Tests cover stale snapshots, missing paths, malformed input and actual browser reopen/update with unchanged cover. The exclusive-root assumption still applies; this is not a general filesystem compare-and-swap against external writers.

## Preview 24: saved playlist cover updates

Fix the Preview 23 compiler truncation warning by constructing the bounded sidecar name explicitly. Saved draft cover changes now have a separate save button: the authenticated server compares the exact opened playlist and previous cover bytes (or confirmed absence), validates PNG and stages/syncs replacement or removes the verified sidecar. No track file or M3U8 content is changed by cover edits. Stale snapshots and unsafe sidecars are refused. Song changes and cover changes are separately committed; rename remains save-as-copy. Only the RAM write-test mode supports these mutations; no native playlist DB changes or SD write authorization. Regression tests exercise create, replace, remove, conflict and symlink cases, including browser re-open and save. Hardware tests remain required.

## Preview 25: direct native playlist roundtrip (explicit test)

`stage-preview.sh SERVER_BINARY native-sync PID` stages a private RAM-only mode for one existing, nonempty native playlist with an assigned lifetime UID and up to 64 ordinary FLAC/MP3 tracks inside the disposable `diskos-server-test` folder. The UI initializes/reads its existing export lifetime token, snapshots PID/UID/token/name and ordered occurrence IDs/paths while Local is confirmed, then writes a bounded canonical RAM draft. The dedicated browser page supports removing tracks and reordering, saving only the draft. All unrelated file routes are denied. On explicit clean Exit after the helper is reaped, the UI rechecks Local, mount, IPC generation/mode-change sequence, library epoch, idle playback and shutdown/scan guards. A SQLite transaction checks the exact original identity and ordered membership, only accepts a nonempty subset of those tracks and rebuilds membership via the existing native add API, verifying order before commit. Playlist name, UID and cover are preserved; occurrence row IDs may change, and the current playback queue is not rebuilt. Forced exits discard. No SD file writes or direct DB access by the web helper. This is not general native playlist sync: adding new tracks, renaming, choosing a playlist from the browser, cover changes and production deployment remain unqualified. Requires disposable library/backup and hardware testing. Fixed prior browser harness variable collision.

Native RAM staging only cleans up files that it created; unexpected existing files fail closed. A native RAM directory-sync failure makes the helper exit non-clean and forbids the final database commit. Mount/Local evidence is checked on the normal one-second probe plus immediately before apply. A real browser test now also exercises the dedicated native editor, reorder, removal, saved draft bytes and screenshot.

## Preview 26: multi-playlist native editing

Explicit `native-sync PID [PID ...]` stages 1–4 existing eligible native playlists and a read-only snapshot of up to 512 ordinary indexed songs from the disposable test folder. The browser chooses among the staged playlists, searches the catalog, adds/removes/reorders songs (1–64 per playlist), renames and saves each RAM draft independently. On clean explicit Exit, all staged drafts are validated against the private original identity/membership snapshots and catalog; the native UI commits them in one outer SQLite transaction with per-playlist savepoints. A conflict or failed edit rolls back the entire batch. Renames use the existing stock registry adapter; name collisions refuse. UID/token and cover files remain unchanged. No direct DB access by server, no real SD writes, no live queue edits. Selection is still explicitly staged, not unrestricted device library access. Browser and SQLite fixtures exercise selection, rename, add, rollback and identity preservation. Hardware qualification remains required.

Case-only renames are allowed when no other playlist has the same case-insensitive name. Rename-only edits verify occurrence IDs remain unchanged. Before native commit the player also opens every proposed track relative to the disposable SD root with no-follow and same-device checks, refusing missing, special or linked files even when a stale SONG row exists. Full isolated MIPS build requested for this candidate.

## Preview 27: larger native drafts and explicit catalog coverage

Native sync now accepts 1–256 tracks per existing playlist and stages up to 2,048 catalog candidates. The browser, HTTP draft validator and native parser enforce the same track bound. A 2,049th candidate sets an explicit partial-catalog marker, so the browser never presents a truncated snapshot as the full library. Native draft bytes are capped at 128 KiB and catalog responses at 1 MiB. The previous single-file SD import proof remains capped at 64 tracks. Four playlists per session and disposable-root restrictions remain; no native artwork mutations, production SD writes or hardware qualification are enabled. Added parser, catalog overflow, HTTP boundary and browser partial-coverage regression cases.

## Preview 28: sixteen native playlists, empty playlists and catalog navigation

Explicit native-sync staging accepts 1–16 distinct PIDs. Ownership bits remain disjoint from the index/catalog and only exact fixed slot URLs are routed. Existing empty playlists are eligible and can be populated or emptied, retaining their UID/token and cover; the ordinary M3U import remains nonempty. The phone can page through all matching staged catalog entries, 40 at a time, instead of seeing only the first 40. Fourfold batch growth is still bounded; peak RAM and full-device behavior require measurement. Production SD writes and native artwork changes remain disabled. The experimental toolchain build now tries the pinned musl archive from alternate mirrors when the original server is unreachable, verifying the existing upstream checksum before use.

## Preview 29: native cover snapshots and opt-in new cover publication

Native sessions stage existing supported PNG artwork read-only (4 MiB total preview budget). JPEG, ambiguous or unsafe artwork stays locked. Explicit `native-sync-cover PID ...` enables new artwork only for UID slots confirmed absent at start. Safari converts JPEG/PNG to bounded PNG, saves or discards the RAM draft, and shows its preview. The helper accepts only fixed slot routes and private owner-created eligibility markers; no direct SD access. On clean explicit Exit, the player validates all drafts and commits the playlist batch, then uses the existing no-replace UID cover publisher. Existing cover files are never replaced or removed. Cover publication is separate from SQLite commit; partial or uncertain publication is reported distinctly. Ordinary `native-sync` does not enable SD cover writes. No production SD write authorization; hardware qualification remains necessary.

## Preview 30: existing native PNG artwork editing

Explicit `native-sync-cover` now permits replacing or removing a single supported existing PNG, in addition to adding missing art. The UI retains an exact private original (4 MiB aggregate original budget), stages the new value in RAM, validates the live UID and original bytes before DB commit, then rechecks before file publication. New images use an fsynced temporary file and atomic rename; removal targets only that verified PNG. Competing JPEGs, multiple extensions, oversized/invalid or externally modified files are refused. Exclusive Local writer assumption still needs device testing; no cross-filesystem atomicity claim. Existing JPEGs remain locked. Ordinary native-sync remains read-only for art. Browser test synchronization respects CSP (no unsafe-eval).

## Preview 31: native playlist lifecycle test

`native-sync-lifecycle PID-or-0 ...` stages up to sixteen entries; each zero is an unused create slot and each positive PID is an existing eligible playlist that may be deleted. Safari creates empty or populated playlists and marks deletions with an undo option before Disc Exit. Owner-created slot markers gate lifecycle draft syntax; ordinary import/native modes cannot use it. The UI-owned outer SQLite transaction allocates a fresh UID/token using the stock-aware create adapter, checks exact catalog membership and validates the original lifetime and ordered rows before deletion. All database operations roll back together on refusal. Deletion does not remove song files or old UID cover sidecars. Lifecycle and SD artwork editing remain separate test modes. No production writes or hardware qualification implied.

### Preview 31 follow-up: mount identity and local view refresh

Native sessions pin the SD mount device/inode plus SD I/O generation and the dedicated tmpfs device/inode. A replaced/revoked mount refuses finish; a replaced scratch directory is not cleaned as if it were owned. Native commits trigger generation invalidation for stale background artwork and an explicit forced view refresh through the normal library polling/read-lease path, including when SQLite data_version does not change for a write on the same connection. Deferred refresh survives a busy library until it becomes available. No claim of physical hot-unplug safety beyond these guards.

## Preview 32: combined native session and automatic discovery

`native-sync-full PID-or-0 ...` combines lifecycle and cover staging. A new playlist can receive artwork after saving its draft; the committed fresh UID is used for publication, never a slot index or recycled PID. Canceling a creation discards its staged artwork. Deleting an existing playlist retains its original sidecar and ignores staged art changes. `native-auto` requires no PIDs: it discovers up to 14 identified nonempty eligible playlists wholly in the disposable test folder, reserves two creation slots, and reports truncated/unsupported candidates. Existing empty or unidentified playlists are excluded from automatic discovery for safety, but explicit eligible PID selection remains available. The session remains limited to sixteen slots, 256 tracks per playlist, and the staged catalog. The regular native-sync modes retain their separate restrictions. Existing JPEG artwork and production SD writes remain unqualified/locked.

### Preview 32 follow-up: existing JPEG artwork

Single, bounded, structurally supported baseline/progressive JPEG covers are now staged and editable in the combined native modes. Their original `.jpg`/`.jpeg` suffix is retained; Safari converts replacement images to JPEG for those slots. Existing PNGs and new covers retain PNG. Owner-created format markers choose the fixed RAM file and validation. Multiple extensions, unsafe files, unsupported JPEG framing, dimensions above 1200, and files above 2 MiB remain locked. Structural validation is not full pixel decoding; device decoder compatibility still needs hardware testing. Format-preserving atomic replacement/removal checks the original bytes and all competing extensions.

## Preview 33: opt-in disposable SD write proof and automatic refresh

`sd-write` is a new manual qualification mode, not production enablement. Only after the existing V2.57 guarded stock-player drain/lock/quiet evidence is confirmed may the UI launch the helper with `--sd-write-test` for exactly `/tmp/sdcard/diskos-server-test`. The helper independently verifies the handoff marker and actual mounted root at startup, before each request and at exit; arbitrary host or music roots are refused. No production library path is exposed. A clean explicit Exit with durable changes automatically requests a scan after confirmed Local ownership is restored. Read-only/no-change sessions do not gain write permission or trigger a new scan. Loss of proof, forced stop, or directory-sync uncertainty suppresses the automatic scan and reports that manual inspection is needed. The device-specific ownership and FAT durability contracts are still unqualified: run read-only tests first and use copied disposable files plus a backup only. Do not use the mode on a production library.

## Preview 34: one staged suite and persistent test playlist identity

`stage-preview.sh SERVER_BINARY suite` prepares a single volatile qualification suite. On Disc, Server Mode offers separate Music files (disposable SD write), Playlists (native automatic drafts and covers), and Read only sessions. No restaging or PID entry between phases. Each session must end and restore its ownership before another starts. The two writers never run concurrently. Newly created disposable playlists and eligible playlists emptied by this server retain a test provenance row keyed by UID/PID/token, so empty test playlists can be rediscovered safely in later sessions; other empty lists and recycled identities remain excluded. The regular modes and production firmware are unchanged.

## Preview 35 regression pass

Native browser: unsaved warning and lock confirmation, preserve selected draft on reload, cover read failures isolated from playlist editing, password field, responsive action grid and narrow screen overflow checks. Browser CI exercises Chromium and WebKit; WebKit on Linux is not physical iPhone Safari. Native screenshot fixture also renders suite chooser. Exit rechecks current network/source and ownership evidence before authorizing native commit or automatic scan.

Visual review of Preview 34 artifacts: cover picker had too little horizontal space and upload ZIP label shared a line with the previous button; use stacked cover layout, explicit import groups, tighter native dialog spacing. The SD-write dashboard now reports actual SD-test capability instead of describing the writable card as RAM. Host suite fixture uses the production menu geometry with Latin font/theme shims and checks row label bounds.

## Preview 36: existing private Wi-Fi only

Server Mode uses the normal, already connected WLAN in station mode. Connect the Disc and phone to the same trusted private LAN, wait for diskOS to report a connected lease, pause and return to Local, then open Source > Server Mode in the staged preview. Open the displayed URL in Safari and enter the session code. No hotspot, new radio process, saved-network edit, kernel, driver or Wi-Fi firmware change is introduced. The UI now requires a confirmed diskOS connectivity snapshot, an up/running non-loopback wlan0 and a private IPv4 address; a stale address alone is not accepted. Loss of confirmed connectivity or a changed IP stops the child and invalidates clean commit/scan eligibility under existing ownership rules. Reconnect and reopen for a fresh session; no automatic resume. A private address does not prove that a network is trusted: HTTP remains unencrypted and peer isolation can block Safari. Hardware verification of the stock driver's flags and connectivity reporting is still required. Existing disposable SD and staging restrictions remain unchanged.

## Preview 37: Server Connection setting

Settings > Network > Server Mode > Server Connection uses the ordinary themed choice list. Wi-Fi (existing station network) is selected by default. Hotspot is visibly unavailable and cannot be selected or saved. The preview uses a dedicated diskOS preference, `server_connection` (0 = Wi-Fi, 1 reserved for Hotspot); no stock preferences are changed. The same availability gate protects opening and starting a session, and invalid/unsupported stored values refuse service until Wi-Fi is selected. No hotspot backend, radio transition or extra daemon is introduced. The settings object is built separately only for the experimental UI; normal firmware builds do not expose this row. No new SD permissions.

## Preview 38: bounded native capacity and build recovery

Native playlist limits are now 24 slots (22 existing + two create slots in automatic mode), 512 tracks per playlist, and 4,096 eligible catalog tracks. Native drafts allow 256 KiB and the catalog response allows 2 MiB; ordinary SD import stays at 64 tracks. C-side limits share one header; browser/HTTP boundary tests verify the matching client behavior. The catalog uses binary search in its existing BINARY-sorted path order to avoid full scans for each added track. The volatile 16 MiB scratch mount, exact slot allowlist, cover budget, ownership bits and disposable SD restrictions remain. Unsupported/mixed/recycled lists still fail closed; the new limits are not a claim that all production playlists can be edited. Measure actual peak RAM and exit latency before raising further. The full MIPS build now bypasses automatic GNU mirror selection using the official GNU host, retaining TLS validation and the pinned source checksums.

## Preview 39: device resource qualification

The bundled read-only `resource-probe.sh [interval_seconds] [sample_count]` emits finite TSV samples of system RAM/CPU, exact server-preview process count/RSS/CPU ticks, diskOS UI count/RSS/peak RSS/CPU ticks (appended columns), WLAN byte counters, and available battery gauge readings. No Wi-Fi credentials, command arguments, or song paths are printed; no permanent service is started. Sample before, during and after a controlled transfer. Derive throughput from counter deltas divided by uptime delta, CPU usage from tick deltas, and memory from peak RSS and minimum MemAvailable. WLAN counters include unrelated interface traffic. Battery current is raw and may be unavailable or always zero on stock; do not treat it as a calibrated power measurement. Host CI checks the sampler format and bounds only. A physical device and sufficiently long controlled runs are required for actual resource conclusions.

## Preview 40: bounded hotspot qualification

`hotspot-proof.sh` is a separate, manually invoked V2.57 RAM-only proof using the installed supplicant and dnsmasq. It snapshots the currently selected station and enabled IDs, disables config writes, creates a temporary WPA2/CCMP AP with a fresh 96-bit random passphrase, adds only its own IPv4 address, starts DHCP without DNS/gateway advertisement, and binds the existing HTTP server to 192.168.4.1:8080. It monitors AP mode, address and child liveness and attempts rollback on expiry, normal signals or failure. It verifies restored station and enabled IDs, reports ERROR on uncertainty, and refuses overlapping routes or enabled IPv4 forwarding. No permanent service, stock process termination, config-file write or SD access. The one-shot test is not a production network backend: stock Wi-Fi worker coordination, shutdown/re-exec handling, device credential display, authenticated Safari transfer, hardware performance and long-term reconnect are still unqualified. Hotspot remains disabled in the UI until the device proof and coordination are implemented. See DEVICE-TEST.md step 29. Host regression tests mock supplicant, IP and daemon processes; they do not establish real RF or DHCP compatibility.

## Preview 41: native Hotspot (test) connection

The isolated preview UI now offers Settings > Network > Server Mode > Server Connection > Hotspot (test). Explicit staging with `sh stage-preview.sh /path/to/server-preview hotspot` copies the verified helper beside the existing bounded RAM scratch mount. The UI requests an exclusive Wi-Fi worker lease; the worker parks at a clean iteration boundary only with a settled station lease and idle stock DHCP client, and refuses concurrent connect/forget/power/reload requests. The helper fences a replacement preview UI with a boot-scoped marker, temporarily parks the identified stock DHCP client, and restores it after the temporary AP and own children are removed. Uncertain rollback leaves the worker fenced until reboot. The native modal displays the randomized WPA2 password, Safari URL, random access code and scrollable Wi-Fi QR code using existing LVGL support. The QR contains only Wi-Fi credentials, not the HTTP token. Exit, source/playback change, UI deletion, parent death or shutdown request stops the helper gracefully; no forced supervisor kill during restoration. Session expiry remains bounded to ten minutes. No production firmware integration or SD writes; the stock worker binary is unchanged in non-preview builds.

This historical preview required a confirmed station connection. The current start and restore paths are described below.

## Release classification and visual refinement
The normal catalogue now reads explicit MP3 release types as well as FLAC (previously MP3 indexing was preview-only). Explicit RELEASETYPE and MusicBrainz Album Type spelling variants are accepted, case-insensitively; missing/unknown or conflicting primary tags remain Unclassified. The disposable classification cache schema is advanced so old entries are reread once. No guessing by track count. Coverflow uses reserved round-display bands and a compact one-line header without the shared title's downward body translation. The mobile UI retains its existing navigation and functionality, with quieter section surfaces, consistent controls, and light/dark styling.

## Preview 42: Hotspot without an associated router

With Wi-Fi enabled and the V2.57 supplicant already running, the preview UI can
request a Hotspot while the station is disconnected, inactive, or scanning.
The helper requires no station IPv4 address, no current station network ID,
and no stock DHCP client in this path. The extracted V2.57 stock
`wifi_up.sh` starts `udhcpc` alongside the supplicant, so a normal disconnected
boot can still be refused while that client is running. It restores the saved enabled-network
set and returns the supplicant to its previous disconnected or auto-connect
behavior. A station that acquires an address during admission is refused.
An unexpected stock DHCP client during the session ends the Hotspot. This
path keeps the RAM-only staging and the existing process and radio fences.

Host tests simulate a station scanning for an unavailable router, an explicitly
disconnected station, and DHCP startup failure during offline AP startup.
Starting with Wi-Fi disabled, verified recovery from forced supervisor death,
and production SD and firmware integration remain open. See
[DEVICE-TEST.md](DEVICE-TEST.md) for the V2.57 routerless check.

## Preview 43: partial downloads

Authenticated downloads accept a single HTTP byte range, including open-ended
and suffix ranges. A satisfiable range streams the requested bytes with HTTP
206 and `Content-Range`. Unsatisfiable ranges return HTTP 416 with the current
file size. Unsupported multi-range requests and `If-Range` fall back to a full
response. The preview has no strong file validator, so clients must only
combine ranges from an unchanged file. Transfer deadlines, storage ownership
checks and the fixed streaming buffer still apply. Upload resume is separate.

For a Hotspot started from a connected station, rollback verifies the original
supplicant and network configuration, then releases the stock DHCP client.
The worker can reacquire the lease when the router returns. Router loss alone
does not retain the boot-scoped fence. The mock suite covers that transition.

The AP helper checks IPv4 and, when available, IPv6 forwarding both globally
and on `wlan0`. It refuses startup or stops the preview if a forwarding
control is enabled or unreadable. It does not modify these controls.

## Bundled RAM sessions and recovery

The regular `mq_ui` includes the server and AP helper in its signed UI image.
Opening Server Mode provisions a private, bounded RAM file tree. Existing
Wi-Fi and Hotspot expose that same tree and the same browser capabilities.
The isolated build still supports staged SD and native-playlist qualification.

On V2.57, starting with Wi-Fi off requires an administratively down and
soft-blocked WLAN device and no station daemon. The temporary supplicant
uses a private control socket and no saved station configuration. On exit
the helper verifies radio rollback before releasing the WLAN worker.

Folder and Trash views page directory entries. Moving a folder to Trash
renames its complete tree on the same filesystem. Restore uses the original
path and refuses a name conflict. Uploads checkpoint up to 4 MiB at a time.
To recover an interrupted browser upload, select the same source file and
confirm the saved offset. Check the destination if the final response was
lost. On RAM sessions, reboot clears saved transfers and Trash. On-card
durability and radio behavior require the [device tests](DEVICE-TEST.md).


Folder, Trash and incomplete-upload cursors preserve the full Linux directory
position on 32-bit builds. The browser library displays 24 rows per page
and refreshes its index after tag or cover edits. After a lost connection,
the browser retries upload recovery with bounded backoff and verifies saved
bytes against the source before resuming. Cancel interrupts the retry delay
and retains the server checkpoint.

Settings > Network > Server Mode > Hotspot Duration offers 2, 5 and 10 minutes
or Until Exit (the default). The selected duration is an idle AP timeout,
starting when the hotspot becomes ready and restarting after Server Mode
closes. It never runs down during an active Server Mode session. The AP is
independent of player IPC generations; the HTTP worker on AP transport lives
until the user exits or a session safety check requires shutdown. Station
WLAN retains its existing HTTP lifetime and connection handling. Exiting still
runs the WLAN restoration checks. The UI creates a device-local random WPA2
password once in a root-owned mode-0600 file, then reuses it across starts and
reboots. The WebUI access code is separate: 6 random Base32 characters per
server session (30 bits), retained across managed view switches. Five failed
credential attempts within 30 seconds block credential-bearing requests for
30 seconds, including direct API and cookie authentication. Use a trusted
private network only.
The RAM-only hotspot allows existing local playback to continue, including an
already connected Bluetooth audio output. Radio coexistence still requires an
on-device playback and transfer test.

Large downloads use Linux `sendfile` where supported. The final block stays
buffered for the existing file-identity check, and filesystems that refuse
`sendfile` use buffered streaming. Full and ranged downloads continue as
long as data is moving and the session stays active, with a 30-second idle
timeout. Raw uploads accept lengths up to the filesystem offset range
subject to storage capacity and the existing request deadline.

In the playlist draft, Use cover on any track selects its embedded front
cover. The phone converts it like a picked image and shows a preview before
saving.

`stage-preview.sh SERVER_BINARY sd-library-read` serves the mounted card's
library over station Wi-Fi in read-only mode. It requires the V2.57 player
handoff and checks the mounted root before serving requests. The browser index
scans the whole card without a fixed track or folder count. It still reports
unreadable or excessively deep trees as partial.

Bundled V2.57 builds also offer **Full Access** under **Server Storage**.
This uses the player handoff before exposing the card. A clean helper exit
after a change requests a library scan after returning ownership to Local.
Album edits use a synced journal and reserved backup names so they can recover
on filesystems that support no-replace rename without requiring exchange.
The playlist editor in this session writes M3U8 files and artwork sidecars.

An authenticated HEAD request to the download URL returns the full file size,
current ETag and range support without streaming the file. To resume a partial
local copy, use its original ETag in If-Range with the next byte offset.
Append only a matching 206 response. If the server returns 200, restart the
local copy with that response.

Upload reconnects also handle temporary 502, 503 and 504 responses. Before
sending more data, the browser reads the saved checkpoint and checks its bytes
against the selected file, including zero-byte files. The reconnect attempt
limit still applies.


Verification returns the file identity as an ETag and identifies the target
as a partial checkpoint or a final file. The browser uses If-Match for each
subsequent slice. If the destination is replaced during verification, the
server returns 412 instead of accepting slices from different files.

Album tag and front-cover edits stage every selected FLAC/MP3 before
publishing. A failed edit rolls back the album. On the next writable session
the server rolls back an interrupted publication or finishes cleaning up a
committed edit. Text tags and front covers are separate transactions. The
filesystem must support atomic file exchange and directory sync. The server
refuses the batch if exchange is unavailable. Keep disposable SD tests
separate from production music until the target filesystem is qualified.

### Unified Wi-Fi management navigation

In bundled Full Access, the authenticated phone can switch
between music/files and native playlists without changing Disc settings or
entering a new access code. The UI reaps the HTTP worker before transferring
storage ownership, applies saved native drafts before changing pages or modes,
and waits for any post-write library scan before staging new native drafts.
Each worker has a fresh download validator. Playlist and music-catalog pages
can be selected on the phone with previous/next controls or direct page numbers.
Apply saved changes refreshes the current native page without leaving the browser;
each batch retains bounded memory and the
existing per-playlist track limit. Unsaved browser edits are not applied.
The card and native database are never exposed as simultaneous writers.
This is software integration; physical V2.57 handoff remains unqualified.

### Hotspot SD management

The native dialog reports non-secret H-codes for Hotspot failures: H20
(required tool/setup), H21/H35 (WLAN ownership/readiness), H22 (radio),
H23 (supplicant), H24 (network safety), H25 (AP setup), H26 (DHCP),
H27 (HTTP), H28 (connection lost), H29 (uncertain restoration; reboot
before retry), H31 (AP capability), H32 (configuration snapshot), H33
(SD handoff), H34 (timeout), H36 (helper launch), or H01 (unexpected).
During the bounded (45 second) WLAN admission wait the dialog shows the
last blocking observation: H37 (worker or radio transition busy), H39
(station still running), H41 (unsaved configuration marker), H42 (pending
WLAN edit), or H43 (station control socket not ready). The 1.3.3 recovery
candidate restores the 1.3.1 station path and fixes independently reproduced
radio discovery, process identity and idle-DHCP acquisition defects.
The normal WLAN worker never needs to qualify a Hotspot; its AP-specific
gate only hands off at a clean iteration boundary, blocks in-progress or
unsaved network edits, and checks the existing supplicant control socket.
The AP supervisor independently validates actual daemon identities, DHCP
child ownership, station configuration and cold radio state before
mutating anything. Association without a DHCP lease and idle/scanning
stations are eligible; DHCP success on a router is not required.
Cold startup checks the discovered WLAN rfkill node and interface, and
waits briefly for stock shutdown. It never guesses an index or changes
the driver/firmware; if off-state ownership cannot be proved, enable
ordinary Wi-Fi, then retry Hotspot without connecting to a router.

The AP transaction follows the Dec 16 on-device SSH proof: a temporary
WPA2 network in the same station supplicant, select AP, remove it and
restore the saved station candidates. Verify config saving is disabled
before allocating the AP. A partial or lost ADD reply can be recovered
using the exact pre-session set of network IDs, and a failed AP setup
before selection does not unnecessarily reselect the station. Re-enable
config saving only after the AP is absent and the station IDs, enabled
set and non-AP mode are verified. Release the stock DHCP client and
resume the unchanged station worker; reset only pre-AP lease evidence.
The radio fence is an atomically linked owner record rather than a
directory plus a later flag; a supervisor death immediately after acquiring
it is recoverable by the independent watchdog. Admission also times out if
the radio lease was granted but SD handoff stalls. A stale station-edit
marker can be cleared on cold admission only with independently confirmed
blocked radio and no possible supplicant or DHCP owner. Uncertain
restoration still retains the fence and requests a reboot.
The historical SSH evidence confirms AP mode and reconnect, not this
integrated supervisor or the current cold-start behavior.
Hotspot is exposed as a beta candidate, not as hardware-qualified.
Report the H-code without sharing access credentials.

Bundled V2.57 Hotspot uses the selected Server Storage setting. Read Only
and Full Access require paused playback
and the same exclusive player handoff as station Wi-Fi. The AP supervisor
passes the guarded SD capability to the HTTP worker, drains SD writes before
radio restoration, and recovers interrupted album journals before returning
Local. A write session requests a scan on return (also on uncertain exit when
ownership and the journal are clean).

Full Access starts a unified managed browser session on the Hotspot. Switch between files, native playlists and playlist/track pages
without restarting the AP, DHCP service or browser authentication. Each switch
reaps the current HTTP worker, returns SD ownership (and waits for any scan),
then stages native playlist drafts or reacquires the exclusive file handoff.
Native create, rename, delete, track add/remove/reorder and cover edits use the
same UI-owned SQLite transactions as station Wi-Fi. A clean apply/switch or
explicit Disc Exit commits confirmed drafts; radio loss or forced termination
discards unconfirmed drafts. The AP duration covers the whole session, not
each child. The supervisor tracks only one HTTP worker at a time; the watchdog
drains writers and recovers album journals before releasing its fence.
Physical SD and radio acceptance remains outstanding.

The UI Hotspot supervisor launches an independent volatile watchdog before
radio changes. HTTP, DHCP and the temporary supplicant cannot exec until
recorded with exact PID and start time. If the supervisor dies abruptly,
the watchdog stops those recorded processes, repairs the SD album journal
under the handoff, restores station configuration and the original DHCP
client (or the WLAN-off state), and removes the radio fence only on verified
success. The UI waits for recovery before returning storage ownership.
An ambiguous process/radio identity or failed rollback retains the relevant
fence rather than permitting another writer. Reboot remains the last-resort
recovery for simultaneous watchdog/UI loss or unresolved stock ownership.

### Artist portraits from the phone

Full Access includes Artist portraits and an artist-row action. Enter the exact
artist key, view, upload/replace or remove a portrait. The phone downsizes
JPEG/PNG and can explicitly search Wikimedia Commons, preview eligible
images and preserve author, license and source in the Disc's DPA1 record.
Commons needs internet on the phone; local upload and deletion do not.
The API uses the existing authenticated SD write handoff. A deletion writes
a tombstone to suppress legacy portraits without deleting unrelated files.

### Local playlist cover picker

The playlist menu offers Choose Cover. Copy JPEG/PNG images (up to 2 MiB,
1200 px per side) into `PlaylistCoverImages` on the card, including from
the phone. The Disc scans incrementally and pages the list; selecting a
file validates it under a card lease and publishes a UID-keyed cover.
Known retired playlist UIDs are cleaned after a committed deletion or
registry sync, including recycled PID retirement. Unknown files are kept.

### Automatic browser download recovery

Download opens a progress dialog with authenticated HEAD, Range and If-Range
requests. Validated 4 MiB ranges are retained on the phone, with bounded
exponential retries and a Resume button after repeated connection failures.
A changed ETag/session or unexpected range is rejected; no partial file is
presented as complete. A final explicit Save file link supports mobile
browsers. To bound phone memory, the managed recovery path accepts files up
to 128 MiB; Standard download remains available for files of any size and
uses the browser's native download manager. Resume state is held only in the
open page; no cross-session or reload persistence is claimed. The Disc uses
its existing streaming sender without additional whole-file buffering.

### SD return and native sync hardening

On a confirmed SD return, a one-shot post-write scan is tied to the original
card mount, media and player generation. Transient idle/worker admission failures
retry once per second for up to one minute; a card change, shutdown or expired
request cancels it. A managed view switch waits for the scan's result rather
than staging native playlist drafts against a stale catalogue. An interrupted
station writer with an album journal is drained and repaired by a recovery-only
child under the original confirmed SD lock, never a second HTTP listener.
Native playlist drafts hold the reserved-slot writer ticket for their lifetime;
track validation reuses a single prepared lookup and still rejects ambiguous
paths and CUE/ISO. Firmware and stock ownership gates remain unchanged. These
are software safeguards, not physical V2.57 release qualification.

### Bounded concurrent downloads, persistent browser checkpoints and larger native playlists

The same single HTTP process now multiplexes up to two authenticated GET file
streams, with a bounded 16 KiB buffer per stream and a nonblocking sendfile
fast path. HEAD, listing and session queries can run while downloads wait
for network availability. A third download receives 503. Authenticated
mutations/lock/suite changes cancel streams before SD writes or handoff;
uploads and metadata writes remain serialized. No new process, SD lease,
timer thread or file-size-proportional server memory is introduced.

The browser stores one pending download per origin in IndexedDB (metadata
and completed 4 MiB binary chunks atomically (ArrayBuffer for WebKit compatibility)). Reopen the same file after
browser restart/login; a fresh HEAD must match its exact ETag and size.
Invalidated data, cancellation, explicit lock and completed-dialog close
discard checkpoints. Reopening a valid checkpoint transfers its ownership to
the new browser document, preventing a stale cancellation from deleting it.
Browser quota/private-mode refusal keeps same-page
resume functional. The 128 MiB client-side bound remains; bigger files use
the standard browser download manager. The validator deliberately changes on
server restart or admitted writes, so those events cannot splice versions.

Native drafts now accept 1,024 ordinary songs and up to 512 KiB each.
The existing slot count, 4,096-track catalog window and 64-track ordinary
import limit are unchanged. Original snapshots retain only populated path
rows (aggregate retained snapshot budget 8 MiB); larger batches refuse
rather than overcommit. Managed pages now include at most 14 existing playlists
plus two creation slots, ensuring the maximum-size snapshots fit the budget.
Existing SD and stock ownership gates remain.
Release-type aliases are shared by the classifier and both tag editors.
The FLAC writer/cover reader and writer preserve valid bounded leading ID3
tags rather than refusing such FLAC files. Original Souly files and
physical Safari/Disc behavior still require verification.

The idle listener atomically handles termination signals in both WLAN and
hotspot mode; unexpected listener and polling faults report failure instead
of a successful exit. No periodic wake-up is added while idle.

### Integrated normal build

The ordinary `mq_ui` embeds the server and hotspot helper, verifies both at
link time, and uses the saved storage/connection settings instead of manual
proof markers. On V2.57 a new installation defaults to Full Access. Existing
SD Read Only and Temporary RAM preferences resolve to Read Only; Manage SD and
Native Playlists preferences resolve to Full Access. Writes remain a beta
feature; all card and player-admission checks still apply. RAM-only sessions
remain available in the diagnostic preview build. The isolated `server-preview-ui` build remains available for
the diagnostic staging instructions above. See
[the regular beta installation guide](../../docs/regular-beta-install.md).


### 1.3.5 transport separation (hardware validation pending)

In Settings > Network > Wi-Fi, tap **Switch to Hotspot**. The ordinary
station intent and saved credentials are not changed. The station worker
waits for an idle transaction boundary, then pauses. The same temporary AP
selection and DHCP parking used by the SSH proof takes over the existing
supplicant when WLAN is enabled; if WLAN is already off, the isolated cold
helper first verifies shutdown and starts its temporary supplicant. No
driver reload or persistent configuration edits are introduced.

The network-only supervisor verifies AP/DHCP, exposes a fresh WPA2 password
and QR on the Wi-Fi screen, and starts **no HTTP process or SD operation**.
Hotspot is independent of Source; select Hotspot in Server Connection and
open Server Mode only after the network is active. The ordinary server
process owns SD access and recovery in either transport. Closing Server
Mode leaves the AP active. Switch to Wi-Fi drains any server session before
the supervisor restores station configuration and resumes the normal worker.
Until Exit is the new default; an explicitly saved shorter duration still
expires automatically. The previous WLAN on/off preference is preserved.

Host simulations cannot qualify the physical radio, phone association,
DHCP exchange or restored station connection. Verify those on the Disc
before publishing a signed update.

### Hotspot admission simplification after the physical H35 report

H35 is the UI worker-admission deadline, before the SSH-derived AP helper
has even started. The handoff now waits only for a clean worker iteration
boundary, known WLAN intent, no in-progress/unsaved configuration edit, and
a settled stock launcher. A pending scan result, cached DHCP release/acquire
phase or an unconsumed initial-reload housekeeping flag (with the unsaved
marker proven absent) no longer prevents a clean warm handoff. Actual
DHCP ownership, child-script quiescence, station identity, configuration
snapshots and recovery are still independently checked by the same
supervisor before it mutates the station. Cold starts still require positive
radio-off and DHCP-absent evidence.

A stale launcher PID is reaped at the boundary. A live launcher can be
retired using the same wrapper-only policy as theme reload **only** after
the exact station supplicant and stock DHCP processes are observed, the
supplicant answers, and both daemon identities are revalidated. The final
signal requires the original pending request under the cancellation lock;
reaping is nonblocking so cancellation cannot race a stale authorization. The process
group and station daemons are not terminated. This does not call normal
WLAN up/down scripts, alter the saved WLAN setting or edit saved networks.

Admission timeouts now distinguish H37 (pending WLAN edit), H38 (launcher),
H39 (cold shutdown), H40 (intent/reconciliation) and H35 (unresponsive
worker). Host tests reproduce the previous false refusals and check
the preserved edit/ownership guards. The Dec 16 SSH AP and reconnect
evidence does not qualify the integrated hardware path; RF, DHCP and
repeated switch/reconnect still need testing on the Disc.

## Companion library refresh and navigation

The library uses a continuous, incrementally rendered list, with a primary release-type filter (album, EP, single, unclassified) and independent artist/song browsing. Artist pages group individual artist names from repeated fields, semicolons, commas, and common explicit separators; ambiguous names containing punctuation may need corrected tags. Artist pages show complete matching releases. Album details show indexed shared metadata and an explicit album edit action using exact indexed track paths, capped at 256; per-track editing continues to use the existing guarded editor. Unsupported tag layouts are not silently rewritten.

Artwork is fetched only near the visible viewport, sequentially, and cached in browser memory across navigation (48 MiB / 1024 entries, least recently used). Refresh clears that cache; known artwork changes invalidate affected entries, and locking clears session data. The authenticated HTTP endpoints remain no-store; images are not persisted to disk or anonymously exposed. The on-device Server Mode heading reads the existing battery gauge every ten seconds while open. Neither WLAN/hotspot handoff nor SD ownership/signature checks are changed.
