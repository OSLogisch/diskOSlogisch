# Server Mode — isolated proof 04

Standalone HTTP proof, read-only by default, deliberately not included in firmware, installer, OTA or boot scripts.

Build on Linux: `cc -std=c11 -Os -Wall -Wextra -Werror server.c -o server-preview`.
Test: `python3 smoke.py ./server-preview` and `python3 write_smoke.py ./server-preview`.
For device experiments, use only a separate disposable directory of copied tracks.
The CI MIPS glibc binary is an ABI experiment, not qualified for the Disc. Prefer the existing diskOS musl cross compiler with `-static`.

Run: `./server-preview 192.168.1.24 8080 /path/to/test-music`.
Replace the address with the actual private interface address. Open the printed URL in Safari and paste the temporary random code.
Navigate directories, refresh and download regular files directly with the browser. Downloads stream in 16 KiB blocks; no full-file browser blob or server allocation.
Lock clears the browser cookie; stop the process to revoke the startup code and all copied cookies. Ctrl-C/SIGTERM stops it; maximum process lifetime 15 minutes. Individual downloads are limited to 120 seconds or remaining lifetime; no range/resume or parallel transfers yet. Directory lists are bounded, not paginated.

HTTP is unencrypted, including access code and session cookie: use only loopback or an isolated trusted test network, never shared/public Wi-Fi.
No wildcard bind, no CORS, exact Host check, bounded headers and connection times. Cookie HttpOnly/SameSite=Strict (not Secure because this is HTTP). Path components are individually opened relative to a held directory fd; reject hidden components, traversal, symlinks, other mounts, special files and hardlinked files. Only use a root that is not concurrently modified. This is not a complete security audit.

Explicit `--write-test` enables folder creation and sequential multi-file upload in a disposable, exclusively owned test directory. The server streams raw bodies in 16 KiB blocks (max 1 GiB/file, 10 minutes/file or remaining session lifetime); it syncs the temporary file, then uses Linux renameat2(RENAME_NOREPLACE). Unsupported kernels/filesystems fail closed; no overwrite fallback. Directory sync failure after publication is reported as created with a durability warning in the response and log. Disconnect or ordinary termination before publication removes the temporary file; a power loss/SIGKILL can leave a hidden `.diskos-upload-*` file requiring manual cleanup. No automatic recovery yet. Write test also supports no-replace rename and move of files/folders, streaming no-replace copy of regular files (up to 1 GiB), and permanent deletion of individual files or empty directories after browser confirmation. No recursive copy or delete; no trash or undo yet. Move uses the same Linux no-replace syscall; copy is staged and synced before publication. There is no file content inspection or tag engine yet, no stock database access, persistent service or Working Mode integration. Next: device ABI/resource checks, trusted transport and pairing, Working Mode lifecycle (alongside USB Storage with every existing mode preserved), playback/USB interlocks, transactional writes, tags and stock library refresh. No release tags or OTA; merge only after approval.
