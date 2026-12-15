# Server Mode — isolated proof 01

This directory is deliberately not included in the firmware, installer, OTA or boot scripts.
It is a manually launched, read-only HTTP proof, not a finished Server Mode.

Build on Linux: `cc -std=c11 -Os -Wall -Wextra -Werror server.c -o server-preview`.
Test: `python3 smoke.py ./server-preview`.
For an initial device test, use a separate disposable directory with copied tracks,
never the real music root. Build with the existing diskOS musl cross compiler using
the same flags plus `-static`. The CI MIPS glibc binary is an ABI experiment only;
it is not qualified for the Disc.

Run explicitly: `./server-preview 192.168.1.24 8080 /path/to/test-music`.
Replace the address with the actual private interface address. Open the printed
URL in Safari and paste the temporary random code. Ctrl-C or SIGTERM stops it;
it also exits after a maximum of 15 minutes. There is no background service,
persistent credential, file write, metadata edit, database access, upload,
recursive navigation or integration with Working Mode yet.
The current HTTP protocol is unencrypted, including the temporary code:
use only loopback or an isolated trusted test network, never shared/public Wi-Fi.
No public or wildcard bind, no CORS, exact Host check, bounded headers and
connections, fixed read-only routes, bounded top-level listing and no symlink
listing. This is not a complete security audit.

Next: device ABI and resource checks, proper Working Mode lifecycle (alongside
USB Storage, preserve every other mode), playback/USB interlocks, private
transport/pairing, authenticated directory browsing, streaming transfers with
transactional writes and recovery, tag editing, then stock library refresh.
Do not create release tags or publish OTA. Merge only after approval.
