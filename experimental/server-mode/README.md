# Server Mode — isolated proof 02

Standalone read-only HTTP proof, deliberately not included in firmware, installer, OTA or boot scripts.

Build on Linux: `cc -std=c11 -Os -Wall -Wextra -Werror server.c -o server-preview`.
Test: `python3 smoke.py ./server-preview`.
For device experiments, use only a separate disposable directory of copied tracks.
The CI MIPS glibc binary is an ABI experiment, not qualified for the Disc. Prefer the existing diskOS musl cross compiler with `-static`.

Run: `./server-preview 192.168.1.24 8080 /path/to/test-music`.
Replace the address with the actual private interface address. Open the printed URL in Safari and paste the temporary random code.
Navigate directories, refresh and download regular files directly with the browser. Downloads stream in 16 KiB blocks; no full-file browser blob or server allocation.
Lock clears the browser cookie; stop the process to revoke the startup code and all copied cookies. Ctrl-C/SIGTERM stops it; maximum process lifetime 15 minutes. Individual downloads are limited to 120 seconds or remaining lifetime; no range/resume or parallel transfers yet. Directory lists are bounded, not paginated.

HTTP is unencrypted, including access code and session cookie: use only loopback or an isolated trusted test network, never shared/public Wi-Fi.
No wildcard bind, no CORS, exact Host check, bounded headers and connection times. Cookie HttpOnly/SameSite=Strict (not Secure because this is HTTP). Path components are individually opened relative to a held directory fd; reject hidden components, traversal, symlinks, other mounts, special files and hardlinked files. Only use a root that is not concurrently modified. This is not a complete security audit.

No writes to music, no uploads, tags, stock database access, persistent service or Working Mode integration yet. Next: device ABI/resource checks, trusted transport and pairing, Working Mode lifecycle (alongside USB Storage with every existing mode preserved), playback/USB interlocks, transactional writes, tags and stock library refresh. No release tags or OTA; merge only after approval.
