#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit, time-limited V2.57 AP qualification; UI mode uses a parked preview worker.
# prepare prints the per-run password before SSH disconnects; run is supervised
# by the shell and must be launched with nohup. Bundled UI SD sessions require the player handoff.
set -eu
umask 077
export LC_ALL=C
# The boot-launched UI may not inherit the SSH login shell's sbin entries.
# Keep the existing PATH first (including the host proof's isolated tools).
export PATH="${PATH:-/bin:/usr/bin}:/usr/sbin:/sbin:/usr/bin:/bin"
base=/tmp/diskos-hotspot-proof
stage=/tmp/diskos-server-preview
iface=wlan0
addr=192.168.4.1
ssid=diskOS-Disc
# Stable, non-secret exit codes are part of the native UI contract. Raw
# daemon output (which can contain network details) never reaches the screen.
phase=20
die(){
    echo "ERROR: $*" >&2
    case "$*" in
        "missing dnsmasq"|*"DHCP startup failed"|"DHCP exited"|"DHCP listener lost") exit 26;;
        "DHCP port busy") exit 47;;
        "DHCP fallback failed") exit 48;;
        "DHCP socket inspection unavailable") exit 49;;
        "AP not advertised") exit 31;;
        "AP did not become active") exit 46;;
        "cannot snapshot update_config") exit 32;;
        "SD handoff missing"|"SD handoff lost"|"SD handoff still active"|"managed SD writer failed") exit 33;;
        "previous UI proof exists; reboot"|"hotspot ownership already held") exit 29;;
    esac
    exit "$phase"
}
[ "$(id -u)" = 0 ] || die "root on test Disc required"
awk '$2=="/tmp" && $3=="tmpfs"{ok=1} END{exit !ok}' /proc/mounts || die "volatile /tmp required"
for tool in wpa_cli ip od tr awk pidof cmp ln readlink; do command -v "$tool" >/dev/null || die "missing $tool"; done
wpa_pid= wpa_start=
wpa_dir=
wpa_owner(){
    [ -n "$wpa_pid" ] && [ "$(pidof wpa_supplicant)" = "$wpa_pid" ] &&
    [ "$(awk '{print $22}' "/proc/$wpa_pid/stat" 2>/dev/null)" = "$wpa_start" ] &&
    [ "$(cat "/proc/$wpa_pid/comm" 2>/dev/null)" = wpa_supplicant ]
}
wpa(){
    # Network IDs are scoped to a particular supplicant lifetime. Never
    # issue rollback commands against a replacement daemon.
    if [ -n "$wpa_pid" ]; then wpa_owner || return 1; fi
    if [ -n "$wpa_dir" ]; then wpa_cli -p "$wpa_dir" -i "$iface" "$@"
    else wpa_cli -i "$iface" "$@"; fi
}
# wpa_cli may exit zero even when the daemon replies FAIL.
ok(){ [ "$(wpa "$@")" = OK ]; }
field(){ printf '%s\n' "$1" | awk -F= -v k="$2" '$1==k{print substr($0,length(k)+2);exit}'; }
state(){ printf '%s\n' "$1" > "$base/state.new" && mv -f "$base/state.new" "$base/state"; printf '%s\n' "$1"; }
check_duration(){
    case "$1" in ''|*[!0-9]*) die "invalid duration";; esac
    [ "$1" -ge 30 ] && [ "$1" -le 600 ] || die "duration must be 30-600 seconds"
}
ui=0 cold=0 storage=ram
marker=/tmp/.diskos_hotspot_active
case "${1:-}" in
ui|ui-off)
    [ "$#" -le 3 ] || die "usage: $0 ui|ui-off [seconds|until-exit] [ram|sd-read|sd-write|managed|network]"
    ui_duration=${2-600}
    storage=${3-ram}
    case "$storage" in ram|sd-read|sd-write|managed|network) ;; *) die "invalid storage";; esac
    [ "$ui_duration" = until-exit ] || check_duration "$ui_duration"
    [ "$1" = ui ] || cold=1
    ui=1
    # The UI starts its verified helper from either the bundled or staged RAM tree.
    case "$0" in /*/*) stage=${0%/*};; *) die "absolute helper path required";; esac
    { [ "$storage" = ram ] || [ "$storage" = network ]; } || [ "$stage" = /tmp/diskos-server-bundled ] || die "SD requires bundled UI"
    base=/tmp/diskos-hotspot-ui
    mkdir "$base" || die "previous UI proof exists; reboot"
    trap 'rm -rf "$base"' EXIT
    # The root-owned UI controller persists this private credential before
    # obtaining the AP lease. Diagnostic non-network UI invocations without the file
    # retain the historical ephemeral credential.
    saved_password=/usr/data/diskos-hotspot-password
    if [ -e "$saved_password" ] || [ -L "$saved_password" ]; then
        [ -f "$saved_password" ] && [ ! -L "$saved_password" ] || die "invalid hotspot password file"
        password=$(cat "$saved_password") || die "cannot read hotspot password"
    else
        [ "$storage" != network ] || die "persistent hotspot password missing"
        password=$(od -An -N12 -tx1 /dev/urandom | tr -d ' \n')
    fi
    case "$password" in *[!0-9a-f]*) die "invalid hotspot password";; esac
    [ "${#password}" = 24 ] || die "invalid hotspot password"
    printf '%s\n' "$password" > "$base/password"
    state OFF
    set -- run "$ui_duration"
    ;;
esac
case "${1:-}" in
prepare)
    [ "$#" = 1 ] || die "usage: $0 prepare"
    mkdir "$base" || die "previous proof exists; inspect or reboot before another test"
    password=$(od -An -N12 -tx1 /dev/urandom | tr -d ' \n')
    [ "${#password}" = 24 ] || die "random generation failed"
    printf '%s\n' "$password" > "$base/password"
    state OFF
    printf 'SSID: %s\nWPA2 password: %s\nSafari: http://%s:8080/\n' "$ssid" "$password" "$addr"
    exit 0;;
run) ;;
*) die "usage: $0 prepare | run [seconds]" ;;
esac
[ "$#" -le 2 ] || die "too many arguments"
duration=${2:-180}
[ "$ui:$duration" = 1:until-exit ] || check_duration "$duration"
[ -d "$base" ] && [ ! -L "$base" ] && [ -f "$base/password" ] && [ ! -L "$base/password" ] || die "prepare first"
[ "$(cat "$base/state")" = OFF ] || die "proof already used"
mkdir "$base/run.lock" || die "proof already running"
cold_pid= cold_stamp= radio_touched=0 marker_owned=0
child_stamp(){
    awk -v owner="$$" '{sub(/^.*\) /, ""); if($2==owner && $1!="Z") print $20}' "/proc/$1/stat" 2>/dev/null
}
child_alive(){
    [ -n "$1" ] && [ -n "$2" ] && [ "$(child_stamp "$1")" = "$2" ]
}
# Independent watchdog identities must survive reparenting. Never signal a
# PID just because a saved numeric value happens to match.
proc_stamp(){
    awk '{sub(/^.*\) /, ""); if($1!="Z") print $20}' "/proc/$1/stat" 2>/dev/null
}
owner_pid=$$
owner_stamp=$(proc_stamp "$owner_pid")
[ -n "$owner_stamp" ] || die "cannot identify Hotspot supervisor"
owner_alive(){ [ "$(proc_stamp "$owner_pid")" = "$owner_stamp" ]; }
# The radio fence is installed atomically as a hard link to a complete
# owner record on /tmp. Even death immediately after ln leaves a verifiable
# owner; a stale/foreign fence must never be removed by this supervisor.
fence_owned(){
    [ -f "$marker" ] && [ ! -L "$marker" ] &&
    [ "$(cat "$marker" 2>/dev/null)" = "$owner_pid $owner_stamp" ] &&
    [ "$(cat "$base/fence-owner" 2>/dev/null)" = "$owner_pid $owner_stamp" ]
}
acquire_fence(){
    [ ! -e "$marker" ] && [ ! -L "$marker" ] || return 1
    printf '%s %s\n' "$owner_pid" "$owner_stamp" > "$base/fence-owner" || return 1
    # All legitimate supervisors share the exclusive base directory.
    ln "$base/fence-owner" "$marker" || return 1
    fence_owned || return 1
    marker_owned=1
}
release_fence(){ fence_owned && rm -f "$marker"; }
# A child waits until its exact PID/starttime is published before exec.
# If the supervisor dies before publishing it, it never starts the daemon.
start_tracked(){
    name=$1; shift
    (
        trap - HUP INT TERM
        while [ ! -f "$base/$name.proc" ]; do
            owner_alive || exit 1
            sleep 1
        done
        owner_alive || exit 1
        exec "$@"
    ) &
    launched=$!
    launched_stamp=$(child_stamp "$launched" || :)
    [ -n "$launched_stamp" ] || return 1
    printf '%s %s\n' "$launched" "$launched_stamp" > "$base/$name.proc.new" &&
        mv "$base/$name.proc.new" "$base/$name.proc"
}
stop_orphan(){
    # A missing record means the gated child was never allowed to exec.
    [ -f "$base/$1.proc" ] || return 0
    read -r pid stamp rest < "$base/$1.proc" || return 1
    case "$pid:$stamp" in *[!0-9:]*|:*|*:) return 1;; esac
    [ -z "$rest" ] && [ "$pid" -gt 1 ] || return 1
    [ "$(proc_stamp "$pid")" = "$stamp" ] || return 0
    kill "$pid" 2>/dev/null || :
    # Give an SD writer time to finish rollback; keep ownership fenced if
    # it cannot drain. Other daemons have no writable SD handles.
    i=0
    while [ "$i" -lt 120 ]; do
        i=$((i+1))
        [ "$(proc_stamp "$pid")" = "$stamp" ] || return 0
        if [ "$1:$storage" != http:sd-write ] && [ "$1:$storage" != http:managed ] && [ "$i" -ge 4 ]; then
            kill -KILL "$pid" 2>/dev/null || :
        fi
        sleep 1
    done
    [ "$(proc_stamp "$pid")" != "$stamp" ]
}
network_ids(){
    wpa list_networks | awk -F '\t' '
        NR==1 {if($0!="network id / ssid / bssid / flags")exit 1;next}
        NF!=4 || $1 !~ /^[0-9]+$/ {exit 1}
        {print $1}
        END {if(NR==0)exit 1}'
}
recover_station(){
    wpa_owner || return 1
    # The parked station worker cannot allocate IDs. Only the single
    # additional temporary network may be removed, even if death occurred
    # between add_network and recording its returned ID.
    network_ids > "$base/ids.live" || return 1
    extra=$(awk 'NR==FNR{a[$1]=1;next}!($1 in a){print $1}' "$base/ids.before" "$base/ids.live")
    # A zero-network station is valid; handle the empty first input too.
    if [ ! -s "$base/ids.before" ]; then extra=$(cat "$base/ids.live"); fi
    while IFS= read -r id; do grep -qx "$id" "$base/ids.live" || return 1; done < "$base/ids.before"
    case "$extra" in ''|*[!0-9]*) [ -z "$extra" ] || return 1;; esac
    # An unrelated new profile is not ours unless ADD_NETWORK was attempted.
    [ -z "$extra" ] || [ -f "$base/station.add" ] || return 1
    if [ -f "$base/ap.id" ] && [ -n "$extra" ]; then
        [ "$(cat "$base/ap.id")" = "$extra" ] || return 1
    fi
    [ -z "$extra" ] || ok remove_network "$extra" || return 1
    # A failed SET_NETWORK before SELECT_NETWORK never left the station.
    # Do not cause a needless disconnect/reselect merely to undo a disabled AP.
    if [ -f "$base/station.select" ]; then
        if [ -n "$old" ]; then ok select_network "$old" || return 1
        else ok disconnect || return 1
        fi
    fi
    enabled_networks > "$base/enabled.live" || return 1
    while IFS= read -r id; do
        grep -qx "$id" "$base/enabled" || ok disable_network "$id" || return 1
    done < "$base/enabled.live"
    while IFS= read -r id; do
        grep -qx "$id" "$base/enabled.live" || ok enable_network "$id" || return 1
    done < "$base/enabled"
    if [ -f "$base/station.select" ] && [ -z "$old" ] && [ "$old_state" != DISCONNECTED ]; then ok reconnect || return 1; fi
    network_ids > "$base/ids.after" || return 1
    cmp -s "$base/ids.before" "$base/ids.after" || return 1
    enabled_networks > "$base/enabled.after" || return 1
    cmp -s "$base/enabled" "$base/enabled.after" || return 1
    s=$(wpa status) || return 1
    case "$(field "$s" wpa_state)" in
        DISCONNECTED|INACTIVE|SCANNING|ASSOCIATING|ASSOCIATED|4WAY_HANDSHAKE|GROUP_HANDSHAKE|COMPLETED) ;;
        *) return 1;;
    esac
    [ "$(field "$s" mode)" != AP ] || return 1
    # Keep persistent saving disabled until exact IDs, enabled set and
    # non-AP mode have been verified.
    ok set update_config "$update" || return 1
    [ "$(wpa get update_config)" = "$update" ]
}
recover_client(){
    [ -f "$base/client.proc" ] || return 0
    read -r client client_start rest < "$base/client.proc" || return 1
    case "$client:$client_start" in *[!0-9:]*|:*|*:) return 1;; esac
    [ -z "$rest" ] || return 1
    client_identity || return 1
    kill -CONT "$client"
}
# The UI retains exclusive SD ownership until the tracked worker exits.
managed_writer_locked(){
    [ "$storage" = managed ] && [ -f /tmp/.diskos_sd_export_intent ] &&
        [ "$(cat /tmp/.diskos_sd_export_intent)" = "S 0" ]
}
managed_writer_recorded(){
    [ "$storage" = managed ] && [ -f "$base/managed.writer" ]
}
managed_recovery_needed(){
    managed_writer_recorded && managed_writer_locked
}
# The address addition is a shell command; TERM or a supervisor crash may
# occur after the kernel applied it but before the shell saw success.
# Write the intent before the call, and restore only our exact address.
restore_ap_address(){
    [ -f "$base/address.intent" ] || return 0
    # A removed cold-path device cannot retain our kernel IPv4 address.
    # Missing/unreadable state on warm station ownership still fails closed.
    if [ "$cold" = 1 ] && radio_absent; then return 0; fi
    ip -4 addr show dev "$iface" > "$base/recovery-addresses" || return 1
    if grep -Fq "$addr/24" "$base/recovery-addresses"; then
        ip addr del "$addr/24" dev "$iface" || return 1
    fi
    return 0
}
dhcp_port_inodes(){
    awk 'NR==1 {if($2!="local_address")exit 1;next}
         $2 ~ /:0043$/ {if($10!~/^[0-9]+$/ || $10=="0")exit 1;print $10}
         END {if(!NR)exit 1}' /proc/net/udp
}
dhcp_port_free(){
    dhcp_ports=$(dhcp_port_inodes) || die "DHCP socket inspection unavailable"
    [ -z "$dhcp_ports" ] || die "DHCP port busy"
}
# The factory V2.57 boot service binds wildcard UDP/67. Its own AP
# script stops it, but we must never killall or stop an unknown listener.
stock_dnsmasq_config_ok(){
    command -v sha256sum >/dev/null || return 1
    [ "$(sha256sum /usr/sbin/dnsmasq | awk '{print $1}')" = 1affa4212ce4af51091b6d1e7687e65d03c1b28dd55e682ccaaf8a5d643cc92c ] &&
    [ "$(sha256sum /etc/dnsmasq.conf | awk '{print $1}')" = 5d5e731c407a3bf97f26aa91e40735752bf32b334bc11c0c6336394c3d387c89 ] &&
    [ "$(sha256sum /etc/init.d/S80dnsmasq | awk '{print $1}')" = 8a994fff289c762dd62dbe4219785ce294aa731c38be7544cb61b52c5a217dad ]
}
stock_dnsmasq_stamp(){
    awk '{if(sub(/^.*\) /,"") && $1!="Z" && $20~/^[0-9]+$/)print $20}' "/proc/$stock_pid/stat" 2>/dev/null
}
stock_dnsmasq_identity(){
    case "$stock_pid" in ''|*[!0-9]*) return 1;; esac
    [ "$stock_pid" -gt 1 ] && [ "$(pidof dnsmasq || :)" = "$stock_pid" ] &&
    [ -n "$stock_stamp" ] && [ "$(stock_dnsmasq_stamp)" = "$stock_stamp" ] &&
    [ "$(readlink "/proc/$stock_pid/exe")" = /usr/sbin/dnsmasq ] &&
    [ "$(cat "/proc/$stock_pid/comm")" = dnsmasq ] &&
    tr '\000' '\n' < "/proc/$stock_pid/cmdline" | awk '
        NR==1 && ($0=="/usr/sbin/dnsmasq" || $0=="dnsmasq"){good=1}
        END{exit !(NR==1 && good)}'
}
stock_dnsmasq_owns_ports(){
    stock_ports=$(dhcp_port_inodes) || return 1
    [ -n "$stock_ports" ] || return 1
    for stock_inode in $stock_ports; do
        stock_found=0
        for stock_fd in "/proc/$stock_pid/fd/"*; do
            if [ "$(readlink "$stock_fd" 2>/dev/null || :)" = "socket:[$stock_inode]" ]; then
                stock_found=1;break
            fi
        done
        [ "$stock_found" = 1 ] || return 1
    done
    stock_dnsmasq_identity
}
stock_dnsmasq_current(){
    stock_pid=$(pidof dnsmasq || :)
    case "$stock_pid" in ''|*[!0-9]*) return 1;; esac
    stock_stamp=$(stock_dnsmasq_stamp) || return 1
    stock_dnsmasq_identity && stock_dnsmasq_owns_ports
}
stock_dnsmasq_handoff(){
    stock_ports=$(dhcp_port_inodes) || die "DHCP socket inspection unavailable"
    [ -n "$stock_ports" ] || return 0
    # Only the UI has an independent recovery watchdog and radio fence.
    [ "$ui" = 1 ] && fence_owned && stock_dnsmasq_config_ok &&
        stock_dnsmasq_current || die "DHCP port busy"
    printf '%s %s\n' "$stock_pid" "$stock_stamp" > "$base/stock-dhcp.intent.new" &&
        mv "$base/stock-dhcp.intent.new" "$base/stock-dhcp.intent" || die "DHCP port busy"
    # Recheck the exact process and every port inode immediately before TERM.
    stock_dnsmasq_identity && stock_dnsmasq_owns_ports || die "DHCP port busy"
    kill "$stock_pid" || die "DHCP port busy"
    for stock_wait in 1 2 3 4 5; do
        stock_ports=$(dhcp_port_inodes) || die "DHCP socket inspection unavailable"
        if [ -z "$stock_ports" ] && [ -z "$(pidof dnsmasq || :)" ]; then return 0; fi
        sleep 1
    done
    die "DHCP port busy"
}
restore_stock_dnsmasq(){
    [ -f "$base/stock-dhcp.intent" ] || return 0
    stock_dnsmasq_config_ok || return 1
    # A supervisor may die just before or after sending TERM. Allow it to
    # settle before deciding whether the original service survived.
    read -r stock_original stock_original_stamp stock_rest < "$base/stock-dhcp.intent" || return 1
    case "$stock_original:$stock_original_stamp" in *[!0-9:]*|:*|*:) return 1;; esac
    [ -z "$stock_rest" ] || return 1
    for stock_wait in 1 2 3; do
        [ "$(pidof dnsmasq || :)" = "$stock_original" ] || break
        sleep 1
    done
    if stock_dnsmasq_current; then return 0; fi
    # Never start over a different daemon or another port owner.
    # The watchdog waits for any already-published restoration launcher;
    # it must not launch a second copy in parallel.
    if [ -f "$base/stock_restore.proc" ]; then
        read -r stock_launcher stock_launcher_stamp stock_rest < "$base/stock_restore.proc" || return 1
        case "$stock_launcher:$stock_launcher_stamp" in *[!0-9:]*|:*|*:) return 1;; esac
        [ -z "$stock_rest" ] || return 1
        for stock_wait in 1 2 3 4 5; do
            stock_dnsmasq_current && return 0
            [ "$(proc_stamp "$stock_launcher")" = "$stock_launcher_stamp" ] || break
            sleep 1
        done
        stock_dnsmasq_current && return 0
        return 1
    fi
    stock_ports=$(dhcp_port_inodes) || return 1
    [ -z "$stock_ports" ] && [ -z "$(pidof dnsmasq || :)" ] || return 1
    if owner_alive; then
        start_tracked stock_restore /etc/init.d/S80dnsmasq start >/dev/null 2>&1 || return 1
        wait "$launched" || return 1
    else
        /etc/init.d/S80dnsmasq start >/dev/null 2>&1 || return 1
    fi
    for stock_wait in 1 2 3 4 5; do
        stock_dnsmasq_current && return 0
        sleep 1
    done
    return 1
}
recover_radio(){
    # A valid private owner record prevents a stale watchdog from touching
    # a later session. No WLAN changes occur before the atomic fence is installed.
    [ "$(cat "$base/recovery-owner" 2>/dev/null)" = "$owner_pid $owner_stamp" ] || return 1
    if [ ! -e "$marker" ] && [ ! -L "$marker" ]; then rm -rf "$base";return 0;fi
    fence_owned || return 1
    set +e
    state RESTORING >/dev/null
    failed=0
    stop_orphan http || failed=1
    stop_orphan dhcp || failed=1
    if managed_writer_recorded && ! managed_writer_locked; then failed=1; fi
    if [ "$failed" = 0 ] && { [ "$storage" = sd-write ] || managed_recovery_needed; }; then
        "$stage/server-preview" "$addr" 8080 /tmp/sdcard --sd-recover-only >/dev/null 2>&1 || failed=1
    fi
    restore_ap_address || failed=1
    if [ "$cold" = 1 ]; then
        stop_orphan cold || failed=1
        restore_radio_off || failed=1
    else
        if [ -f "$base/station.mutate" ]; then recover_station || failed=1; fi
        recover_client || failed=1
    fi
    restore_stock_dnsmasq || failed=1
    rm -f "$base/password" "$base/http.private"
    if [ "$failed" = 0 ]; then release_fence || failed=1; fi
    if [ "$failed" = 0 ]; then state OFF >/dev/null;rm -rf "$base";return 0;fi
    state ERROR >/dev/null
    return 1
}
start_watchdog(){
    [ "$ui" = 1 ] || return 0
    printf '%s %s\n' "$owner_pid" "$owner_stamp" > "$base/recovery-owner"
    (
        trap '' HUP INT TERM
        while owner_alive; do sleep 1; done
        [ "$(cat "$base/recovery-owner" 2>/dev/null)" = "$owner_pid $owner_stamp" ] || exit 0
        # OFF is also the initial state. An atomic owner record is sufficient
        # for recovery even before STARTING or the supervisor's local flag.
        [ "$(cat "$base/state" 2>/dev/null)" != ERROR ] || exit 0
        recover_radio
    ) </dev/null >/dev/null 2>&1 &
    watchdog=$!
    [ -n "$(child_stamp "$watchdog" || :)" ]
}
radio_flags(){
    flags=$(cat "/sys/class/net/$iface/flags") || return 1
    case "$flags" in 0x[0-9a-fA-F]*) ;; *) return 1;; esac
    case "${flags#0x}" in *[!0-9a-fA-F]*) return 1;; esac
    printf '%s\n' "$((flags & 1))"
}
# On SDIO drivers the netdev can disappear entirely when powered off.
# A missing device is distinct from an existing device with unreadable flags.
radio_absent(){
    [ -d /sys/class/net ] && [ ! -e "/sys/class/net/$iface" ] && [ ! -L "/sys/class/net/$iface" ]
}
radio_down_or_absent(){
    radio_absent || [ "$(radio_flags 2>/dev/null || :)" = 0 ]
}
# Query the WLAN switch afresh: rfkill indices and SDIO devices may be
# recreated during power transitions. Missing is distinct from invalid or
# ambiguous. An actual hard block is never treated as a software Off state.
radio_probe(){
    radio= radio_soft= radio_hard=
    for entry in /sys/class/rfkill/rfkill*; do
        [ -e "$entry" ] || continue
        kind=$(cat "$entry/type" 2>/dev/null) || return 1
        [ "$kind" = wlan ] || continue
        [ -z "$radio" ] || return 1
        radio=$entry
        radio_soft=$(cat "$entry/soft" 2>/dev/null) || return 1
        radio_hard=$(cat "$entry/hard" 2>/dev/null) || return 1
        case "$radio_soft:$radio_hard" in 0:0|0:1|1:0|1:1) ;; *) return 1;; esac
    done
}
cold_owner_stamp(){
    awk '{if(sub(/^.*\) /,"") && $1!="Z" && $20~/^[0-9]+$/)print $20}' "/proc/$cold_owner/stat" 2>/dev/null
}
cold_owner_identity(){
    case "$cold_owner" in ''|*[!0-9]*) return 1;; esac
    [ "$cold_owner" -gt 1 ] && [ "$(pidof "$cold_name" || :)" = "$cold_owner" ] &&
        [ -n "$cold_owner_start" ] && [ "$(cold_owner_stamp)" = "$cold_owner_start" ] || return 1
    cold_exe=$(readlink "/proc/$cold_owner/exe") || return 1
    case "$cold_name:$cold_exe" in
        udhcpc:/bin/busybox|udhcpc:/sbin/udhcpc|wpa_supplicant:/usr/sbin/wpa_supplicant) ;;
        *) return 1;;
    esac
    [ "$(cat "/proc/$cold_owner/comm")" = "$cold_name" ] || return 1
    tr '\000' '\n' < "/proc/$cold_owner/cmdline" | awk -v name="$cold_name" -v iface="$iface" '
        NR==1 {first=$0;sub(/^.*\//,"",first);if(first==name) app=1}
        NR==2 && first=="busybox" && $0==name {app=1}
        $0=="-i"iface || (prev=="-i" && $0==iface){matches++}
        /^-i/ && $0!="-i"iface && $0!="-i"{bad=1}
        prev=="-i" && $0!=iface{bad=1}
        $0=="-c/usr/data/wpa_supplicant.conf" || (prev=="-c" && $0=="/usr/data/wpa_supplicant.conf"){config++}
        {prev=$0}
        END{exit !(app && matches==1 && !bad && (name!="wpa_supplicant" || config==1))}'
}
cold_owner_idle(){
    for procstat in /proc/[0-9]*/stat; do
        [ -e "$procstat" ] || continue
        parent=$(awk '{if(!sub(/^.*\) /,"") || $2!~/^[0-9]+$/)exit 1;print $2}' "$procstat" 2>/dev/null) ||
            { [ ! -e "$procstat" ] && continue; return 1; }
        [ "$parent" != "$cold_owner" ] || return 1
    done
}
cold_preflight_owner(){
    cold_name=$1
    cold_owner=$(pidof "$cold_name" || :)
    [ -n "$cold_owner" ] || return 0
    case "$cold_owner" in *[!0-9]*) return 1;; esac
    cold_owner_start=$(cold_owner_stamp) || return 1
    cold_owner_identity
}
cold_settle_owner(){
    cold_name=$1
    cold_owner=$(pidof "$cold_name" || :)
    [ -n "$cold_owner" ] || return 0
    case "$cold_owner" in *[!0-9]*) return 1;; esac
    cold_owner_start=$(cold_owner_stamp) || return 1
    # User chose WLAN Off, and its worker is fenced. Retire only the exact
    # WLAN daemon if the previous stock shutdown left it behind. Never kill
    # a USB client, an unknown binary, or a daemon with an active lease script.
    cold_owner_identity || return 1
    for cold_wait in 1 2 3 4 5; do
        [ -n "$(pidof "$cold_name" || :)" ] || return 0
        cold_owner_identity || return 1
        if cold_owner_idle; then break; fi
        sleep 1
    done
    cold_owner_identity && cold_owner_idle || return 1
    kill "$cold_owner" || return 1
    for cold_wait in 1 2 3 4 5; do
        [ -n "$(pidof "$cold_name" || :)" ] || return 0
        cold_owner_identity || return 1
        sleep 1
    done
    return 1
}
restore_radio_off(){
    [ -z "$(pidof wpa_supplicant || :)$(pidof udhcpc || :)" ] || return 1
    radio_probe || return 1
    if ! radio_absent; then
        ip link set dev "$iface" down || radio_absent || return 1
    fi
    rfkill block wifi || { radio_probe && [ -z "$radio" ]; } || return 1
    for restore_wait in 1 2 3 4 5; do
        if radio_probe && radio_down_or_absent &&
           { [ -z "$radio" ] || [ "$radio_soft" = 1 ]; }; then return 0; fi
        sleep 1
    done
    return 1
}
restore_cold(){
    [ "$radio_touched" = 1 ] || return 0
    if [ -n "$cold_pid" ]; then
        [ -n "$cold_stamp" ] || cold_stamp=$(child_stamp "$cold_pid" || :)
        if child_alive "$cold_pid" "$cold_stamp"; then kill "$cold_pid" 2>/dev/null || :; fi
        for i in 1 2 3; do
            child_alive "$cold_pid" "$cold_stamp" || break
            sleep 1
        done
        if child_alive "$cold_pid" "$cold_stamp"; then kill -KILL "$cold_pid" 2>/dev/null || :; fi
        wait "$cold_pid" 2>/dev/null || :
    fi
    restore_radio_off
}
early_cleanup(){
    rc=$?
    trap - EXIT
    trap '' HUP INT TERM
    rm -f "$base/password"
    state RESTORING
    if [ "$cold" = 1 ]; then
        if [ -z "$cold_pid" ]; then stop_orphan cold || { state ERROR;exit 29; }; fi
        restore_cold || { state ERROR;exit 29; }
        if [ "$marker_owned" = 1 ] || fence_owned; then release_fence || { state ERROR;exit 29; }; fi
    fi
    state ERROR
    if [ "$ui" = 1 ]; then rm -rf "$base"; fi
    [ "$rc" -ne 0 ] || rc=1
    exit "$rc"
}
trap early_cleanup EXIT
trap 'exit 1' HUP INT TERM
password=$(cat "$base/password")
case "$password" in *[!0-9a-f]*) die "invalid prepared password";; esac
[ "${#password}" = 24 ] || die "invalid prepared password"
[ -x "$stage/server-preview" ] && [ ! -L "$stage/server-preview" ] && [ ! -L "$stage/music" ] || die "stage RAM server first"
awk -v p="$stage/music" '$2==p && $3=="tmpfs"{ok=1} END{exit !ok}' /proc/mounts || die "RAM scratch mount required"
[ ! -e "$stage/use-sd-test" ] && [ ! -e "$stage/suite-test" ] && [ ! -e "$stage/native-playlist-pid" ] || die "unrelated stage markers"
if [ "$storage" != ram ] && [ "$storage" != managed ] && [ "$storage" != network ]; then
    [ "$ui" = 1 ] && [ -f /tmp/.diskos_sd_export_intent ] &&
        [ "$(cat /tmp/.diskos_sd_export_intent)" = "S 0" ] || die "SD handoff missing"
fi
if [ "$cold" = 1 ]; then
    phase=22
    command -v rfkill >/dev/null && command -v wpa_supplicant >/dev/null || die "missing radio tools"
    # The station worker is already parked at a clean iteration boundary.
    # Its saved Off intent is authoritative; the actual radio may still be
    # partly up. Take ownership before any repair, not after two different
    # predicates have timed out. Reject true hard blocks and unknown flags.
    radio_probe || die "ambiguous WLAN rfkill"
    [ "$radio_hard" != 1 ] || die "WLAN hardware blocked"
    if ! radio_absent; then
        radio_flags >/dev/null || die "WLAN link flags unavailable"
    fi
    cold_preflight_owner udhcpc && cold_preflight_owner wpa_supplicant ||
        die "foreign WLAN shutdown owner"
    wpa_dir=$base/wpa
    printf 'ctrl_interface=%s\nupdate_config=0\n' "$wpa_dir" > "$base/ap.conf"
    start_watchdog || die "cannot supervise Hotspot recovery"
    acquire_fence || die "hotspot ownership already held"
    radio_touched=1
    cold_settle_owner udhcpc && cold_settle_owner wpa_supplicant ||
        die "WLAN shutdown owner not settled"
    [ -z "$(pidof wpa_supplicant || :)$(pidof udhcpc || :)" ] || die "stock radio started during Hotspot"
    # Match the stock power-up order, but use a private supplicant/config
    # instead of touching the saved network list. Off-state orphan addresses
    # belong only to wlan0; never flush any address in the warm path.
    if ! radio_absent; then
        ip -4 addr show dev "$iface" > "$base/cold-addresses" || die "inspect WLAN addresses"
        if grep -qw inet "$base/cold-addresses"; then
            ip -4 addr flush dev "$iface" || die "cannot settle disabled WLAN address"
            ip -4 addr show dev "$iface" > "$base/cold-addresses" || die "inspect WLAN addresses"
            if grep -qw inet "$base/cold-addresses"; then die "disabled WLAN address remains"; fi
        fi
    fi
    rfkill unblock wifi || { radio_probe && [ -z "$radio" ] && ! radio_absent; } ||
        die "cannot enable WLAN for Hotspot"
    radio_up=0
    for tries in 1 2 3 4 5; do
        fence_owned || die "hotspot ownership already held"
        [ -z "$(pidof wpa_supplicant || :)$(pidof udhcpc || :)" ] || die "stock radio started during Hotspot"
        radio_probe || die "ambiguous WLAN rfkill"
        [ "$radio_hard" != 1 ] || die "WLAN hardware blocked"
        if { [ -z "$radio" ] || [ "$radio_soft" = 0 ]; } &&
           ip link set dev "$iface" up && [ "$(radio_flags 2>/dev/null || :)" = 1 ]; then
            radio_up=1
            break
        fi
        sleep 1
    done
    [ "$radio_up" = 1 ] || die "WLAN did not come up"
    phase=23
    launched= launched_stamp=
    started=0
    start_tracked cold wpa_supplicant -i "$iface" -c "$base/ap.conf" > "$base/wpa.log" 2>&1 && started=1
    cold_pid=$launched
    cold_stamp=$launched_stamp
    [ "$started" = 1 ] || die "Hotspot supplicant startup failed"
    for i in 1 2 3 4 5; do
        [ "$(pidof wpa_supplicant || :)" = "$cold_pid" ] && [ "$(wpa ping 2>/dev/null || :)" = PONG ] && break
        child_alive "$cold_pid" "$cold_stamp" || die "Hotspot supplicant exited"
        sleep 1
    done
    [ "$(pidof wpa_supplicant || :)" = "$cold_pid" ] && [ "$(wpa ping 2>/dev/null || :)" = PONG ] || die "Hotspot supplicant not ready"
fi
phase=21
if [ "$ui" = 1 ]; then
    wpa_pid=$(pidof wpa_supplicant)
    case "$wpa_pid" in ''|*[!0-9]*) die "exactly one supplicant required";; esac
    [ "$cold" = 0 ] || [ "$wpa_pid" = "$cold_pid" ] || die "Hotspot supplicant replaced"
    wpa_start=$(awk '{print $22}' "/proc/$wpa_pid/stat")
    [ -n "$wpa_start" ] && wpa_owner || die "supplicant identity"
fi
status=$(wpa status)
old=$(field "$status" id)
old_state=$(field "$status" wpa_state)
case "$old_state" in
COMPLETED)
    case "$old" in ''|*[!0-9]*) die "invalid station network ID";; esac
    [ "$(field "$status" mode)" = station ] || die "station mode required"
    # AP setup does not depend on a successful station DHCP transaction.
    # The exclusive stock-client check below protects the transition.
    ;;
DISCONNECTED|INACTIVE|SCANNING)
    [ "$ui" = 1 ] && [ -z "$old" ] && [ -z "$(field "$status" ip_address)" ] ||
        die "no settled station state"
    ;;
*) die "no settled station state";;
esac
phase=24
# Fail closed on an overlapping subnet or a pre-existing proof address.
ip -4 route show > "$base/routes.before"
if awk '
function num(ip, a){split(ip,a,".");return ((a[1]*256+a[2])*256+a[3])*256+a[4]}
$1 ~ /^[0-9]+\./ {
    split($1,p,"/"); bits=(p[2]==""?32:p[2]+0)
    size=2^(32-bits); first=int(num(p[1])/size)*size
    target=num("192.168.4.0")
    if(first<=target+255 && first+size-1>=target) overlap=1
}
END{exit !overlap}' "$base/routes.before"; then die "hotspot subnet overlaps existing route"; fi
local_only(){
    [ "$(cat /proc/sys/net/ipv4/ip_forward)" = 0 ] &&
    [ "$(cat "/proc/sys/net/ipv4/conf/$iface/forwarding")" = 0 ] || return 1
    # IPv6 can be absent from the kernel. When present, check both controls.
    [ ! -d /proc/sys/net/ipv6 ] ||
        { [ "$(cat /proc/sys/net/ipv6/conf/all/forwarding)" = 0 ] &&
          [ "$(cat "/proc/sys/net/ipv6/conf/$iface/forwarding")" = 0 ]; }
}
local_only || die "IP forwarding active or unknown"
ip -4 addr show dev "$iface" > "$base/addresses.before"
if grep -Fq "$addr/" "$base/addresses.before"; then die "hotspot address exists"; fi
wpa get_capability modes strict | grep -qw AP || die "AP not advertised"
update=$(wpa get update_config)
case "$update" in 0|1) ;; *) die "cannot snapshot update_config";; esac
# An empty list is valid offline, but an empty or failed daemon reply is not.
enabled_networks(){
    networks=$(wpa list_networks) || return 1
    printf '%s\n' "$networks" | awk -F '\t' '
        NR==1 { if($0!="network id / ssid / bssid / flags") exit 1; next }
        NF!=4 || $1 !~ /^[0-9]+$/ { exit 1 }
        $4 !~ /DISABLED|P2P-PERSISTENT/ { print $1 }
        END { if(NR==0) exit 1 }'
}
# Store only numeric IDs; never copy SSIDs, BSSIDs, or passwords.
enabled_networks > "$base/enabled" || die "cannot snapshot station networks"
[ -z "$old" ] || grep -qx "$old" "$base/enabled" || die "cannot snapshot enabled station networks"
ap= dhcp= http= dhcp_stamp= http_stamp= changed_update=0 selected=0 ap_unknown=0
client= client_start= client_stopped=0
client_identity(){
    [ -n "$client" ] && [ "$(pidof udhcpc)" = "$client" ] && [ -r "/proc/$client/stat" ] &&
    [ "$(awk '{print $22}' "/proc/$client/stat")" = "$client_start" ] &&
    [ "$(cat "/proc/$client/comm")" = udhcpc ] &&
    tr '\000' '\n' < "/proc/$client/cmdline" | awk -v iface="$iface" '
        $0=="-i"iface || (prev=="-i" && $0==iface) { found=1 }
        { prev=$0 }
        END { exit !found }'
}
cleanup(){
    rc=$?
    trap - EXIT
    trap '' HUP INT TERM
    set +e
    state STOPPING
    if [ -n "$http" ] && [ -z "$http_stamp" ]; then http_stamp=$(child_stamp "$http"); fi
    if [ -n "$dhcp" ] && [ -z "$dhcp_stamp" ]; then dhcp_stamp=$(child_stamp "$dhcp"); fi
    if child_alive "$http" "$http_stamp"; then kill "$http" 2>/dev/null; fi
    if child_alive "$dhcp" "$dhcp_stamp"; then kill "$dhcp" 2>/dev/null; fi
    # SD publication/rollback must drain. Never forcibly kill a card writer.
    [ -z "$http$dhcp" ] || sleep 1
    if [ "$storage" != sd-write ] && [ "$storage" != managed ] && child_alive "$http" "$http_stamp"; then kill -KILL "$http" 2>/dev/null; fi
    if child_alive "$dhcp" "$dhcp_stamp"; then kill -KILL "$dhcp" 2>/dev/null; fi
    http_result=0
    if [ -n "$http" ]; then wait "$http" 2>/dev/null; http_result=$?; fi
    if [ -n "$dhcp" ]; then wait "$dhcp" 2>/dev/null; fi
    state RESTORING
    failed=0
    # TERM can arrive between publishing a child record and copying its
    # PID into the caller's local lifecycle variables.
    if [ -z "$http" ]; then
        stop_orphan http || failed=1
        if [ -f "$base/http.proc" ]; then http_result=1; fi
    fi
    if [ -z "$dhcp" ]; then stop_orphan dhcp || failed=1; fi
    if [ "$failed" = 0 ] && [ "$storage" = sd-write ]; then
        case "$http_result" in 0|10) ;; *)
            # The server may have died during album publication. Recover the
            # journal under the same storage handoff before returning Local.
            "$stage/server-preview" "$addr" 8080 /tmp/sdcard --sd-recover-only >/dev/null 2>&1 || failed=1
            ;;
        esac
    fi
    if managed_writer_recorded; then
        # The UI still holds the card: never recover after it has returned Local.
        if [ "$failed" = 0 ] && managed_recovery_needed; then
            # Track recovery as well. A supervisor death here must not permit
            # the watchdog to start a second concurrent recovery process.
            rm -f "$base/http.proc"
            launched= launched_stamp=
            if start_tracked http "$stage/server-preview" "$addr" 8080 /tmp/sdcard --sd-recover-only >/dev/null 2>&1; then
                wait "$launched" || failed=1
            else failed=1; fi
        else failed=1; fi
    fi
    restore_ap_address || failed=1
    if [ "$cold" = 1 ]; then
        if [ -z "$cold_pid" ]; then stop_orphan cold || failed=1; fi
        restore_cold || failed=1
    elif [ "$ui" = 1 ]; then
        if [ "$changed_update" = 1 ]; then recover_station || failed=1; fi
    else
    removed=1
    if [ "$ap_unknown" = 1 ]; then removed=0; failed=1; fi
    if [ -n "$ap" ]; then
        ok remove_network "$ap" || { failed=1; removed=0; }
    fi
    if [ "$selected" = 1 ]; then
        if [ -n "$old" ]; then
            ok select_network "$old" || failed=1
        else
            ok disconnect || failed=1
        fi
        while IFS= read -r id; do
            [ "$id" = "$old" ] || ok enable_network "$id" || failed=1
        done < "$base/enabled"
        if [ -z "$old" ] && [ "$old_state" != DISCONNECTED ]; then ok reconnect || failed=1; fi
    fi
    # Do not re-enable persistent saves while a temporary AP may remain.
    if [ "$changed_update" = 1 ] && [ "$removed" = 1 ]; then
        ok set update_config "$update" || failed=1
    fi
    # A vanished router must not leave the worker fenced. Verify radio
    # ownership and configuration; the station worker will reacquire DHCP.
    s=$(wpa status) || failed=1
    case "$(field "$s" wpa_state)" in
        DISCONNECTED|INACTIVE|SCANNING|ASSOCIATING|ASSOCIATED|4WAY_HANDSHAKE|GROUP_HANDSHAKE|COMPLETED) ;;
        *) failed=1;;
    esac
    [ "$(field "$s" mode)" != AP ] || failed=1
    [ "$(wpa get update_config)" = "$update" ] || failed=1
    enabled_networks > "$base/enabled.after" || failed=1
    cmp -s "$base/enabled" "$base/enabled.after" || failed=1
    fi
    if [ "$client_stopped" = 1 ]; then
        if client_identity; then kill -CONT "$client" || failed=1; else failed=1; fi
    fi
    restore_stock_dnsmasq || failed=1
    rm -f "$base/password" "$base/http.private"
    if [ "$failed" = 0 ] && { [ "$marker_owned" = 1 ] || fence_owned; }; then
        release_fence || failed=1
    fi
    if [ "$failed" = 0 ]; then
        state OFF; echo "Station settings restored"
    fi
    if [ "$failed" != 0 ]; then state ERROR; echo "Restoration uncertain; reboot the Disc before further tests"; rc=29; fi
    if [ "$ui" = 1 ] && [ "$failed" = 0 ]; then rm -rf "$base"; fi
    if [ "$failed" = 0 ] && [ "$rc" = 0 ] && [ "$storage" = sd-write ] && [ "$http_result" = 10 ]; then rc=10; fi
    exit "$rc"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
phase=21
if [ "$ui" = 1 ]; then
    trap 'exit 0' TERM
    # The preview worker has parked its own station operations.
    # Fence any replacement UI before touching the stock client or AP.
    if [ "$marker_owned" = 0 ]; then
        network_ids > "$base/ids.before" || die "cannot snapshot station IDs"
        start_watchdog || die "cannot supervise Hotspot recovery"
        acquire_fence || die "hotspot ownership already held"
    fi
    client=$(pidof udhcpc || :)
    if [ "$cold" = 1 ]; then [ -z "$client" ] || die "stock DHCP started"; fi
    if [ -n "$client" ]; then
        case "$client" in ''|*[!0-9]*) die "exactly one stock DHCP client required";; esac
        client_start=$(awk '{print $22}' "/proc/$client/stat")
        [ -n "$client_start" ] && client_identity || die "stock DHCP identity"
        [ "$(awk '{print $3}' "/proc/$client/stat")" != T ] || die "stock DHCP already stopped"
        printf '%s %s\n' "$client" "$client_start" > "$base/client.proc.new"
        mv "$base/client.proc.new" "$base/client.proc"
        client_stopped=1
        kill -STOP "$client" || die "cannot park stock DHCP"
        # SIGSTOP is asynchronous: require a stopped client and no running lease script.
        for i in 1 2 3 4 5; do
            [ "$(awk '{print $3}' "/proc/$client/stat")" = T ] && break
            sleep 1
        done
        client_identity && [ "$(awk '{print $3}' "/proc/$client/stat")" = T ] || die "stock DHCP not parked"
        for procstat in /proc/[0-9]*/stat; do
            [ -e "$procstat" ] || continue
            parent=$(awk '{if(!sub(/^.*\) /,"") || $2!~/^[0-9]+$/)exit 1;print $2}' "$procstat" 2>/dev/null) || {
                [ -e "$procstat" ] || continue
                die "cannot inspect stock DHCP children"
            }
            [ -n "$parent" ] || { [ ! -e "$procstat" ] && continue; die "cannot inspect stock DHCP children"; }
            [ "$parent" != "$client" ] || die "stock DHCP lease script still running"
        done
    fi
    # Recheck after fencing and DHCP inspection, before touching the network list.
    current=$(wpa status)
    current_state=$(field "$current" wpa_state)
    [ "$(field "$current" id)" = "$old" ] &&
        [ "$(field "$current" ip_address)" = "$(field "$status" ip_address)" ] ||
        die "station identity or address changed"
    case "$old_state:$current_state" in
        SCANNING:INACTIVE|INACTIVE:SCANNING)
            # The idle supplicant may naturally alternate these two states.
            [ -z "$old" ] || die "station state changed";;
        *)
            [ "$current_state" = "$old_state" ] || die "station state changed";;
    esac
    [ "$(field "$current" mode)" = "$(field "$status" mode)" ] || die "station mode changed"
    [ "$(pidof udhcpc || :)" = "$client" ] || die "stock DHCP ownership changed"
    if [ "$cold" = 0 ]; then
        network_ids > "$base/ids.check" && cmp -s "$base/ids.before" "$base/ids.check" ||
            die "station network IDs changed"
        enabled_networks > "$base/enabled.check" && cmp -s "$base/enabled" "$base/enabled.check" ||
            die "enabled station networks changed"
        [ "$(wpa get update_config)" = "$update" ] || die "station config-save state changed"
    fi
fi
phase=25
state STARTING
# This is written before the first potentially mutating request, so the
# independent crash watchdog knows whether station rollback is necessary.
if [ "$ui" = 1 ] && [ "$cold" = 0 ]; then : > "$base/station.mutate"; fi
changed_update=1
ok set update_config 0 || die "could not disable config saving"
[ "$(wpa get update_config)" = 0 ] || die "config saving not disabled"
if [ "$ui" = 1 ] && [ "$cold" = 0 ]; then : > "$base/station.add"; fi
ap_unknown=1
ap=$(wpa add_network)
case "$ap" in ''|*[!0-9]*) ap=; die "add_network failed";; esac
printf '%s\n' "$ap" > "$base/ap.id.new"
mv "$base/ap.id.new" "$base/ap.id"
ap_unknown=0
ok set_network "$ap" ssid "\"$ssid\"" || die "SSID"
ok set_network "$ap" mode 2 || die "AP mode"
ok set_network "$ap" frequency 2437 || die "channel"
ok set_network "$ap" key_mgmt WPA-PSK || die "WPA"
ok set_network "$ap" proto RSN || die "RSN"
ok set_network "$ap" pairwise CCMP || die "CCMP"
ok set_network "$ap" group CCMP || die "group CCMP"
ok set_network "$ap" psk "\"$password\"" || die "PSK"
unset password
if [ "$ui" = 1 ] && [ "$cold" = 0 ]; then : > "$base/station.select"; fi
selected=1
ok select_network "$ap" || die "select AP"
ap_ready(){
    s=$(wpa status) || return 1
    # These three fields were observed together on the actual V2.57 device
    # during the successful SSH AP test. Still require the exact temporary
    # network identity; some AP status replies may omit the profile ID.
    if printf '%s\n' "$s" | awk -F= -v id="$ap" -v ssid="$ssid" '
        $1=="mode" { mode++; if($0!="mode=AP") bad=1 }
        $1=="wpa_state" { ready++; if($0!="wpa_state=COMPLETED") bad=1 }
        $1=="freq" { channel++; if($0!="freq=2437") bad=1 }
        $1=="id" { ids++; if($0!="id="id) bad=1 }
        $1=="ssid" { names++; if($0!="ssid="ssid) bad=1 }
        END {
            if(bad || mode!=1 || ready!=1 || channel!=1 || ids>1 || names>1) exit 1
            if(ids==1) exit 0
            if(names==1) exit 2
            exit 1
        }'; then return 0
    else
        # An explicit, conflicting ID must never use the fallback.
        [ "$?" = 2 ] || return 1
    fi
    # If STATUS omitted id, independently establish the selected network
    # using the strict LIST_NETWORKS table. No change to the RF/security gate.
    list=$(wpa list_networks) || return 1
    printf '%s\n' "$list" | awk -F '\t' -v id="$ap" -v ssid="$ssid" '
        NR==1 { if($0!="network id / ssid / bssid / flags") bad=1; next }
        NF!=4 || $1 !~ /^[0-9]+$/ { bad=1; next }
        $4 ~ /\[CURRENT\]/ { current++; if($1==id && $2==ssid) match_ap++ }
        END { exit !(NR>1 && !bad && current==1 && match_ap==1) }'
}
ready=0
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
    if ap_ready; then ready=1; break; fi
    sleep 1
done
[ "$ready" = 1 ] || die "AP did not become active"
local_only || die "IP forwarding changed during startup"
# Add only our secondary address, never flush stock IP or routes.
# Recheck immediately before recording intent, not just before AP setup.
ip -4 addr show dev "$iface" > "$base/addresses.add"
if grep -Fq "$addr/" "$base/addresses.add"; then die "hotspot address exists"; fi
: > "$base/address.intent"
ip addr add "$addr/24" dev "$iface" || die "AP address"
phase=26
# The archived V2.57 dnsmasq 2.80 invocation passed both warm and cold
# MIPS-emulated startup; actual device H26 can still mean the foreground
# child died or never acquired the DHCP socket. Never advertise readiness
# merely because its gated launcher (or the daemon itself) is alive.
dhcp_owns_port(){
    child_alive "$dhcp" "$dhcp_stamp" || return 1
    dhcp_ports=$(dhcp_port_inodes) || return 1
    [ -n "$dhcp_ports" ] || return 1
    # All visible IPv4 UDP/67 sockets must belong to our tracked foreground
    # child. Never accept somebody else's listener or kill a foreign daemon.
    for dhcp_inode in $dhcp_ports; do
        dhcp_found=0
        for dhcp_fd in "/proc/$dhcp/fd/"*; do
            if [ "$(readlink "$dhcp_fd" 2>/dev/null || :)" = "socket:[$dhcp_inode]" ]; then
                dhcp_found=1;break
            fi
        done
        [ "$dhcp_found" = 1 ] || return 1
    done
    child_alive "$dhcp" "$dhcp_stamp"
}
dhcp_wait_socket(){
    for dhcp_poll in 1 2 3 4 5; do
        # Give the gated child its first scheduling turn before checking.
        sleep 1
        child_alive "$dhcp" "$dhcp_stamp" || return 1
        if dhcp_owns_port; then return 0; fi
    done
    return 1
}
dhcp_retire_attempt(){
    # Only retire our own foreground child, including a hung launch.
    # The existing watchdog record remains valid until it is fully drained.
    if child_alive "$dhcp" "$dhcp_stamp"; then kill "$dhcp" 2>/dev/null || :; fi
    for dhcp_poll in 1 2 3; do
        child_alive "$dhcp" "$dhcp_stamp" || break
        sleep 1
    done
    if child_alive "$dhcp" "$dhcp_stamp"; then kill -KILL "$dhcp" 2>/dev/null || :; fi
    wait "$dhcp" 2>/dev/null || :
    child_alive "$dhcp" "$dhcp_stamp" && return 1
    rm -f "$base/dhcp.proc" "$base/dhcp.proc.new" || return 1
    dhcp= dhcp_stamp=
}
stock_dnsmasq_handoff
dhcp_port_free
dhcp_log=$base/dhcp.log
set --
if [ "$ui" = 0 ]; then set -- --log-dhcp; fi
if [ "$duration" = until-exit ]; then dhcp_log=/dev/null; fi
dhcp_ready=0
if command -v dnsmasq >/dev/null; then
    # Keep the verified SSH options and no DNS/gateway advertisement.
    launched= launched_stamp=;started=0
    start_tracked dhcp dnsmasq --no-daemon --conf-file=/dev/null --port=0 --interface="$iface" \
        --bind-interfaces --listen-address="$addr" --dhcp-range=192.168.4.20,192.168.4.49,255.255.255.0,5m \
        --dhcp-option=3 --dhcp-option=6 --dhcp-leasefile="$base/leases" \
        --pid-file="$base/dnsmasq.pid" "$@" > "$dhcp_log" 2>&1 && started=1
    dhcp=$launched
    dhcp_stamp=$launched_stamp
    [ "$started" = 1 ] || die "DHCP startup failed"
    if dhcp_wait_socket; then dhcp_ready=1; fi
fi
if [ "$dhcp_ready" = 0 ]; then
    # Manual SSH proof remains dnsmasq-only. The UI can safely fall back to
    # V2.57's stock BusyBox udhcpd (-f, -I were verified in MIPS emulation).
    [ "$ui" = 1 ] || die "DHCP startup failed"
    if [ -n "$dhcp" ]; then dhcp_retire_attempt || die "DHCP startup failed"; fi
    # A conflicting port is not a reason to stop a foreign service.
    dhcp_port_free
    ap_ready && local_only && ip -4 addr show dev "$iface" | grep -Fq "$addr/24" || die "DHCP startup failed"
    command -v udhcpd >/dev/null || die "DHCP fallback failed"
    # Private RAM config, explicit AP address and interface. No router,
    # DNS, lease notification script or global configuration file.
    cat > "$base/udhcpd.conf" <<EOF
start 192.168.4.20
end 192.168.4.49
interface $iface
max_leases 30
auto_time 0
lease_file $base/udhcpd.leases
pidfile $base/udhcpd.pid
option subnet 255.255.255.0
option lease 300
EOF
    : > "$base/udhcpd.leases"
    launched= launched_stamp=;started=0
    start_tracked dhcp udhcpd -f -I "$addr" "$base/udhcpd.conf" > /dev/null 2>&1 && started=1
    dhcp=$launched
    dhcp_stamp=$launched_stamp
    [ "$started" = 1 ] && dhcp_wait_socket || die "DHCP fallback failed"
fi
phase=27
if [ "$storage" != managed ] && [ "$storage" != network ]; then
case "$storage" in
    sd-read) http_root=/tmp/sdcard; set -- --sd-library-read;;
    sd-write) http_root=/tmp/sdcard; set -- --sd-library-write;;
    ram) http_root=$stage/music; set --; [ "$ui" = 0 ] || set -- --write-test;;
esac
[ "$duration" != until-exit ] || set -- "$@" --hotspot-until-exit
launched= launched_stamp=;started=0
start_tracked http "$stage/server-preview" "$addr" 8080 "$http_root" "$@" > "$base/http.private" 2>"$base/http.log" && started=1
http=$launched
http_stamp=$launched_stamp
[ "$started" = 1 ] || die "HTTP startup failed"
fi
http_ready(){
    awk -v url="URL http://$addr:8080/" '
    NR==1 { if($0!=url) bad=1 }
    NR==2 { if($1!="CODE" || length($2)!=12 || $2~/[^0123456789ABCDEFGHJKMNPQRSTVWXYZ]/ || NF!=2) bad=1 }
    END { exit (bad || NR!=2) }' "$base/http.private"
}
if [ "$storage" != managed ] && [ "$storage" != network ]; then
ready=0
i=0
# SD album recovery may have to finish before the listener is ready.
startup_limit=10
[ "$storage" != sd-write ] || startup_limit=120
while [ "$i" -lt "$startup_limit" ]; do
    child_alive "$dhcp" "$dhcp_stamp" || die "DHCP startup failed"
    child_alive "$http" "$http_stamp" || die "HTTP startup failed"
    if http_ready; then ready=1;break;fi
    i=$((i+1));sleep 1
done
[ "$ready" = 1 ] || die "HTTP readiness missing or malformed"
else
    child_alive "$dhcp" "$dhcp_stamp" && dhcp_owns_port || die "DHCP startup failed"
fi
# Managed mode keeps the AP/DHCP alive while the UI alternates exclusive
# SD-file access and RAM-staged native playlist access. Only this supervisor
# launches/reaps workers, so the independent watchdog can always drain them.
managed_code=
managed_published=0
managed_tick(){
    if [ -n "$http" ]; then
        # Capture readiness even if the browser switched before our next poll.
        if [ "$managed_published" = 0 ] && http_ready; then
            code=$(awk 'NR==2{print $2}' "$base/http.private")
            [ -z "$managed_code" ] || [ "$code" = "$managed_code" ] || die "worker code changed"
            managed_code=$code;managed_published=1
        fi
        if [ -f "$base/worker.stop" ]; then
            rm -f "$base/worker.stop"
            if child_alive "$http" "$http_stamp"; then kill "$http" 2>/dev/null || :; fi
        fi
        if child_alive "$http" "$http_stamp"; then return 0; fi
        result=0
        wait "$http" 2>/dev/null || result=$?
        http= http_stamp=
        rm -f "$base/http.proc" "$base/http.private" "$base/worker.stop"
        if [ "$managed_published" = 0 ]; then result=1; fi
        if managed_writer_recorded; then
            managed_writer_locked || die "SD handoff lost"
            # A failed writer ends the AP session. Cleanup repairs the journal
            # under the existing lock and the watchdog guards that recovery.
            case "$result" in 0|10) ;; *) die "managed SD writer failed";; esac
        fi
        rm -f "$base/managed.writer"
        printf '%s\n' "$result" > "$base/worker.result.new"
        mv "$base/worker.result.new" "$base/worker.result"
        return 0
    fi
    [ -f "$base/worker.request" ] || return 0
    [ ! -e "$base/worker.result" ] || die "previous worker result not consumed"
    view=$(cat "$base/worker.request")
    rm -f "$base/worker.request"
    case "$view" in
        files/1/1)
            managed_writer_locked || die "SD handoff missing"
            : > "$base/managed.writer"
            http_root=/tmp/sdcard; flag=--managed-files;;
        native/*)
            printf '%s\n' "$view" | awk -F/ 'NF==3 && $1=="native" && $2~/^[1-9][0-9]*$/ && $3~/^[1-9][0-9]*$/ && $2<=4294967295 && $3<=4294967295 {ok=1} END{exit !ok}' || die "invalid native view"
            [ ! -e /tmp/.diskos_sd_export_intent ] || die "SD handoff still active"
            http_root=$stage/music/.native; flag=--managed-native;;
        *) die "invalid management view";;
    esac
    managed_published=0
    launched= launched_stamp=;started=0
    if [ -n "$managed_code" ]; then
        DISKOS_MANAGE_CODE=$managed_code DISKOS_MANAGE_VIEW=$view start_tracked http "$stage/server-preview" "$addr" 8080 "$http_root" "$flag" --hotspot-until-exit > "$base/http.private" 2>"$base/http.log" && started=1
    else
        DISKOS_MANAGE_VIEW=$view start_tracked http "$stage/server-preview" "$addr" 8080 "$http_root" "$flag" --hotspot-until-exit > "$base/http.private" 2>"$base/http.log" && started=1
    fi
    http=$launched;http_stamp=$launched_stamp
    [ "$started" = 1 ] || die "managed HTTP startup failed"
}
# HTTP/SD startup can take time after the original DHCP check. Do not
# publish credentials if the DHCP listener has disappeared in the meantime.
dhcp_owns_port || die "DHCP listener lost"
phase=28
state AP_ACTIVE
[ "$ui" = 1 ] || rm -f "$base/password"
if [ "$storage" = network ]; then echo "Connect to diskOS-Disc"; else echo "Connect iPhone to diskOS-Disc; open http://192.168.4.1:8080/"; fi
# Both modes are supervised and use the same restoration path.
dhcp_misses=0
while [ "$duration" = until-exit ] || [ "$duration" -gt 0 ]; do
    if [ "$ui" = 1 ]; then
        if [ -n "$client" ]; then
            client_identity && [ "$(awk '{print $3}' "/proc/$client/stat")" = T ] || die "stock DHCP ownership lost"
        else
            [ -z "$(pidof udhcpc || :)" ] || die "stock DHCP started during hotspot"
        fi
    fi
    local_only || die "IP forwarding changed"
    ap_ready || die "AP mode lost"
    ip -4 addr show dev "$iface" | grep -Fq "$addr/24" || die "AP address lost"
    child_alive "$dhcp" "$dhcp_stamp" || die "DHCP exited"
    # A live but non-listening DHCP server is not a working hotspot. Allow
    # one transient procfs observation; never leave AP_ACTIVE indefinitely
    # without a listener, or accept a foreign process that took over UDP/67.
    if dhcp_owns_port; then dhcp_misses=0
    else
        dhcp_misses=$((dhcp_misses+1))
        [ "$dhcp_misses" -lt 2 ] || die "DHCP listener lost"
    fi
    if [ "$storage" = managed ]; then managed_tick
    elif [ "$storage" != network ]; then child_alive "$http" "$http_stamp" || die "HTTP exited"; fi
    sleep 2
    [ "$duration" = until-exit ] || duration=$((duration-2))
done
