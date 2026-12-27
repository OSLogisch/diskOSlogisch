#!/bin/sh
# Finite, read-only resource samples. No credentials, command lines or music paths.
# Run once before a session, and again during/after transfer. Output is TSV.
set -eu
export LC_ALL=C
interval=${1:-2}
samples=${2:-1}
case "$interval" in ''|*[!0-9]*) exit 2;; esac
case "$samples" in ''|*[!0-9]*) exit 2;; esac
[ "$interval" -ge 1 ] && [ "$interval" -le 60 ] &&
[ "$samples" -ge 1 ] && [ "$samples" -le 120 ] || exit 2
value(){
    if [ -r "$1" ]; then
        v=$(cat "$1" 2>/dev/null) || v=NA
        case "$v" in ''|*[!0-9-]*) v=NA;; esac
        printf '%s' "$v"
    else printf NA; fi
}
# Do not assume every kernel exposes the same battery directory.
battery=
for d in /sys/class/power_supply/*; do
    [ -r "$d/type" ] || continue
    [ "$(cat "$d/type" 2>/dev/null)" = Battery ] || continue
    battery=$d; break
done
# Older stock firmware may omit type but expose this exact fuel gauge.
if [ -z "$battery" ] && [ -d /sys/class/power_supply/cw221X-bat ]; then
    battery=/sys/class/power_supply/cw221X-bat
fi
printf 'uptime_s\tmem_available_kib\tmem_free_kib\tcpu_total_ticks\tcpu_idle_ticks\tserver_count\tserver_rss_kib\tserver_cpu_ticks\twlan_rx_bytes\twlan_tx_bytes\tbattery_pct\tbattery_uv\tbattery_ua_raw\tui_count\tui_rss_kib\tui_peak_rss_kib\tui_cpu_ticks\tcontext_switches\tsd_read_sectors\tsd_written_sectors\tplayer_count\tplayer_rss_kib\tplayer_cpu_ticks\n'
i=0
while [ "$i" -lt "$samples" ]; do
    uptime=$(awk '{print $1;exit}' /proc/uptime)
    mem=$(awk '/^MemAvailable:/{a=$2}/^MemFree:/{f=$2} END{printf "%s\t%s",a==""?"NA":a,f==""?"NA":f}' /proc/meminfo)
    cpu=$(awk '/^cpu /{t=0;for(i=2;i<=9&&i<=NF;i++)t+=$i;printf "%.0f\t%.0f",t,$5+$6;exit}' /proc/stat)
    # Aggregate counters only: context switches are not hardware wakeups.
    ctxt=$(awk '/^ctxt /{print $2;exit}' /proc/stat)
    ctxt=${ctxt:-NA}
    sd=$(awk '$3=="mmcblk0" && NF>=10 {printf "%s\t%s",$6,$10;found=1;exit} END{if(!found)printf "NA\tNA"}' /proc/diskstats)
    # Match exact process names, never print process arguments (which may hold paths).
    count=0; rss=0; ticks=0; known=1
    player_count=0; player_rss=0; player_ticks=0; player_known=1
    ui_count=0; ui_rss=0; ui_peak=0; ui_ticks=0; ui_known=1; peak_known=1
    for p in /proc/[0-9]*; do
        [ -r "$p/comm" ] || continue
        name=$(cat "$p/comm" 2>/dev/null) || continue
        case "$name" in
            server-preview) group=server;;
            mq_player) group=player;;
            mq_ui|mq_ui.server-pr) group=ui;; # Linux TASK_COMM_LEN truncates preview name to 15 bytes
            *) continue;;
        esac
        r=$(awk '/^VmRSS:/{print $2;exit}' "$p/status" 2>/dev/null) || r=
        t=$(awk '{sub(/^.*\) /,"");if(NF>=13)printf "%.0f",$12+$13}' "$p/stat" 2>/dev/null) || t=
        if [ "$group" = server ]; then
            count=$((count+1))
            if [ -n "$r" ] && [ -n "$t" ]; then rss=$((rss+r));ticks=$((ticks+t));else known=0;fi
        elif [ "$group" = player ]; then
            player_count=$((player_count+1))
            if [ -n "$r" ] && [ -n "$t" ]; then player_rss=$((player_rss+r));player_ticks=$((player_ticks+t));else player_known=0;fi
        else
            ui_count=$((ui_count+1))
            h=$(awk '/^VmHWM:/{print $2;exit}' "$p/status" 2>/dev/null) || h=
            if [ -n "$r" ] && [ -n "$t" ]; then ui_rss=$((ui_rss+r));ui_ticks=$((ui_ticks+t));else ui_known=0;fi
            if [ -n "$h" ]; then ui_peak=$((ui_peak+h));else peak_known=0;fi
        fi
    done
    if [ "$player_known" = 0 ]; then player_rss=NA;player_ticks=NA;fi
    if [ "$known" = 0 ]; then rss=NA;ticks=NA;fi
    if [ "$ui_known" = 0 ]; then ui_rss=NA;ui_ticks=NA;fi
    if [ "$peak_known" = 0 ]; then ui_peak=NA;fi
    rx=$(value /sys/class/net/wlan0/statistics/rx_bytes)
    tx=$(value /sys/class/net/wlan0/statistics/tx_bytes)
    pct=NA;uv=NA;ua=NA
    if [ -n "$battery" ]; then
        pct=$(value "$battery/capacity")
        uv=$(value "$battery/voltage_now")
        ua=$(value "$battery/current_now")
    fi
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$uptime" "$mem" "$cpu" "$count" "$rss" "$ticks" "$rx" "$tx" "$pct" "$uv" "$ua" "$ui_count" "$ui_rss" "$ui_peak" "$ui_ticks" "$ctxt" "$sd" "$player_count" "$player_rss" "$player_ticks"
    i=$((i+1))
    [ "$i" -ge "$samples" ] || sleep "$interval"
done
