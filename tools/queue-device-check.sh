#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host-only helper. No flash, player IPC, config change or playback control.
set -euo pipefail
usage(){
    echo "Usage: bash queue-device-check.sh USER@DISC_IP A|B|C|D|E|F [output.txt]" >&2
    echo "Run from the extracted V2.57 preview artifact (Linux/WSL)." >&2
}
[[ $# -ge 2 && $# -le 3 ]] || { usage; exit 2; }
host=$1
scenario=$2
# Reject SSH options, shell metacharacters, and arbitrary remote arguments.
[[ $host =~ ^[a-zA-Z0-9_]+@[a-zA-Z0-9.:-]+$ ]] || { usage; exit 2; }
case "$scenario" in
    A) instruction="Play a normal album; allow a natural transition." ;;
    B) instruction="Start a small normal user playlist and let it advance. This captures the exact stock source-ID projection." ;;
    C) instruction="Use pause/resume, Next, Previous and seek separately." ;;
    D) instruction="Allow the last track to end in sequential mode." ;;
    E) instruction="Start another playlist normally, then an album." ;;
    F) instruction="Enable shuffle and start a small playlist." ;;
    *) usage; exit 2 ;;
esac
dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
bin="$dir/queue-slot-trace"
[[ -f $bin && -f "$dir/SHA256SUMS" ]] || { echo "Extract the preview artifact first." >&2; exit 1; }
expected=$(awk '$2=="queue-slot-trace" {print $1}' "$dir/SHA256SUMS")
[[ $expected =~ ^[0-9a-f]{64}$ ]] || { echo "Invalid diagnostic manifest." >&2; exit 1; }
actual=$(sha256sum "$bin" | awk '{print $1}')
[[ $actual == "$expected" ]] || { echo "Local binary checksum mismatch." >&2; exit 1; }
out=${3:-queue-trace-$scenario-$(date +%Y%m%d-%H%M%S).txt}
# Avoid overwriting a previous capture, including symlinks.
(set -C; : > "$out") || { echo "Output already exists: $out" >&2; exit 1; }
printf 'Scenario %s: %s\nUse the existing UI only. Begin after TRACE START.\n' "$scenario" "$instruction" >&2
# One SSH login, verified temporary upload, cleanup even on command failure.
# No password is written to the trace or supplied in command-line arguments.
{
    printf 'scenario=%s diagnostic_sha256=%s\n' "$scenario" "$expected"
    ssh -o StrictHostKeyChecking=accept-new -o ConnectTimeout=8 "$host" "
        set -eu
        umask 077
        stock=\$(sha256sum /usr/bin/mq_player)
        stock=\${stock%% *}
        printf 'stock_sha256=%s\\n' \"\$stock\"
        [ \"\$stock\" = a5a6740435758bb3f3d008a4306c93a463c6634318957bbf32086bd7b00fabbc ] ||
            { echo 'Unsupported stock player; stopping before upload.' >&2; exit 1; }
        tmp=\$(mktemp -d /tmp/diskos-queue.XXXXXX)
        trap 'rm -f \"\$tmp/queue-slot-trace\"; rmdir \"\$tmp\"' EXIT
        trap 'exit 130' HUP INT TERM
        cat > \"\$tmp/queue-slot-trace\"
        digest=\$(sha256sum \"\$tmp/queue-slot-trace\")
        [ \"\${digest%% *}\" = '$expected' ] || { echo 'Upload checksum mismatch' >&2; exit 1; }
        chmod 700 \"\$tmp/queue-slot-trace\"
        echo 'TRACE START (read-only)'
        \"\$tmp/queue-slot-trace\" /usr/data/fiio/db/song.db 120 250
    " < "$bin"
} | tee "$out"
printf 'Saved %s. No player/firmware changes.\n' "$out" >&2
