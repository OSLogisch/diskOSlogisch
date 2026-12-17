#!/bin/sh
# Volatile, manual on-device staging only. Does not launch or replace mq_ui.
# Usage: sh stage-preview.sh /path/to/verified/server-preview [ram|hotspot|sd-read|sd-library-read|sd-write|sd-scan|sd-playlist|sd-playlist-cover|native-sync PID [PID ...]|native-sync-cover PID [PID ...]|native-sync-lifecycle PID-or-0 [PID-or-0 ...]|native-sync-full PID-or-0 [PID-or-0 ...]|native-auto|suite]
set -eu
umask 077
base=/tmp/diskos-server-preview
[ "$#" -ge 1 ] && [ "$#" -le 26 ] || { echo "usage: $0 SERVER_BINARY [ram|hotspot|sd-read|sd-library-read|sd-write|sd-scan|sd-playlist|sd-playlist-cover|native-sync PID [PID ...]|native-sync-cover PID [PID ...]|native-sync-lifecycle PID-or-0 [PID-or-0 ...]|native-sync-full PID-or-0 [PID-or-0 ...]|native-auto|suite]" >&2; exit 2; }
bin=$1
mode=${2:-ram}
case "$mode" in ram|hotspot|sd-read|sd-library-read|sd-write|sd-scan|sd-playlist|sd-playlist-cover|native-sync|native-sync-cover|native-sync-lifecycle|native-sync-full|native-auto|suite) ;; *) exit 2;; esac
if [ "$mode" = native-sync ] || [ "$mode" = native-sync-cover ] || [ "$mode" = native-sync-lifecycle ] || [ "$mode" = native-sync-full ]; then
    [ "$#" -ge 3 ] || { echo "native-sync requires 1-24 disposable native playlist PIDs" >&2; exit 2; }
    shift 2
    for pid do
        case "$pid" in ""|*[!0-9]*) exit 2;; esac
        { [ "$pid" -gt 0 ] || { { [ "$mode" = native-sync-lifecycle ] || [ "$mode" = native-sync-full ]; } && [ "$pid" -eq 0 ]; }; } && [ "$pid" -le 2147483647 ] || exit 2
    done
else
    [ "$#" -le 2 ] || exit 2
fi
[ "$(id -u)" = 0 ] || { echo "Run only on the test Disc as root" >&2; exit 1; }
[ -f "$bin" ] && [ ! -L "$bin" ] || exit 1
# Must be a volatile /tmp, not a normal host disk.
awk '$2=="/tmp" && $3=="tmpfs"{ok=1} END{exit !ok}' /proc/mounts || { echo "/tmp is not a distinct tmpfs" >&2; exit 1; }
# Refuse existing sessions/directories instead of replacing or clearing them.
mkdir "$base" || { echo "Preview staging already exists; reboot before restaging" >&2; exit 1; }
mounted=0
success=0
cleanup(){
    if [ "$success" = 0 ]; then
        if [ "$mounted" = 1 ]; then umount "$base/music" || return; fi
        rm -f "$base/hotspot-proof.sh" "$base/server-preview" "$base/use-sd-test" "$base/sd-write-test" "$base/sd-library-read" "$base/rescan-on-return" "$base/import-on-return" "$base/cover-on-return" "$base/native-playlist-pid" "$base/native-cover-test" "$base/native-lifecycle-test" "$base/native-auto-test" "$base/suite-test"
        rmdir "$base/music" 2>/dev/null || :
        rmdir "$base" 2>/dev/null || :
    fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
cp "$bin" "$base/server-preview"
chmod 700 "$base/server-preview"
cmp "$bin" "$base/server-preview"
if [ "$mode" = hotspot ]; then
    helper=$(dirname "$0")/hotspot-proof.sh
    [ -f "$helper" ] && [ ! -L "$helper" ] || { echo "Missing verified hotspot-proof.sh next to staging script" >&2; exit 1; }
    cp "$helper" "$base/hotspot-proof.sh"
    chmod 700 "$base/hotspot-proof.sh"
    cmp "$helper" "$base/hotspot-proof.sh"
fi
if [ "$mode" = suite ]; then
    [ -d /tmp/sdcard/diskos-server-test ] && [ ! -L /tmp/sdcard/diskos-server-test ] || exit 1
    awk '$2=="/tmp/sdcard"{ok=1} END{exit !ok}' /proc/mounts || exit 1
fi
if [ "$mode" = suite ] || [ "$mode" = ram ] || [ "$mode" = hotspot ] || [ "$mode" = native-sync ] || [ "$mode" = native-sync-cover ] || [ "$mode" = native-sync-lifecycle ] || [ "$mode" = native-sync-full ] || [ "$mode" = native-auto ]; then
    mkdir "$base/music"
    mount -t tmpfs -o size=16m,nosuid,nodev,noexec,mode=0700 tmpfs "$base/music"
    mounted=1
    if [ "$mode" = native-sync ] || [ "$mode" = native-sync-cover ] || [ "$mode" = native-sync-lifecycle ] || [ "$mode" = native-sync-full ]; then printf '%s\n' "$@" > "$base/native-playlist-pid"; fi
    if [ "$mode" = native-sync-cover ] || [ "$mode" = native-sync-full ] || [ "$mode" = native-auto ]; then : > "$base/native-cover-test"; fi
    if [ "$mode" = native-sync-lifecycle ] || [ "$mode" = native-sync-full ] || [ "$mode" = native-auto ]; then : > "$base/native-lifecycle-test"; fi
    if [ "$mode" = native-auto ]; then : > "$base/native-playlist-pid"; : > "$base/native-auto-test"; fi
    if [ "$mode" = suite ]; then : > "$base/suite-test"; fi
else
    # No writes, mkdir or cleanup on the SD. The operator creates a disposable
    # test folder with copies separately while the device is safely offline.
    awk '$2=="/tmp/sdcard"{ok=1} END{exit !ok}' /proc/mounts || { echo "SD mount unavailable" >&2; exit 1; }
    if [ "$mode" = sd-library-read ]; then
        : > "$base/sd-library-read"
    else
        [ -d /tmp/sdcard/diskos-server-test ] && [ ! -L /tmp/sdcard/diskos-server-test ] || { echo "Missing disposable SD test folder" >&2; exit 1; }
    fi
    : > "$base/use-sd-test"
    if [ "$mode" = sd-write ]; then : > "$base/sd-write-test"; fi
    if [ "$mode" = sd-scan ] || [ "$mode" = sd-playlist ] || [ "$mode" = sd-playlist-cover ]; then : > "$base/rescan-on-return"; fi
    if [ "$mode" = sd-playlist ] || [ "$mode" = sd-playlist-cover ]; then : > "$base/import-on-return"; fi
    if [ "$mode" = sd-playlist-cover ]; then : > "$base/cover-on-return"; fi
fi
success=1
printf 'Staged %s; no UI restarted and no SD file changed. Reboot clears staging.\n' "$mode"
