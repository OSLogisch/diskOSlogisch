# Hotspot failure analysis (diskOSlogisch 1.3.8)

Scope: experimental/server-mode at 0522039d2c5f8c491f66837c8fd4e180b6aec8ed.
This document records evidence and a design recommendation, not a released
fix. No changes to the station connection, saved networks or OTA channel.

## Physical reports

- Off via WLAN toggle: H39 after about 30–60 seconds.
- Reboot with WLAN already off: H22 almost immediately.
- WLAN on: H47 after roughly 5 seconds.
- Normal station WLAN currently works well. Preserve its implementation.

## Confirmed reference

Archived Dec 16 SSH transcript: Linux 4.4.94, bcmdhd/BCM43438A1,
wpa_supplicant 2.9; AP capability advertised. Existing supplicant, temporary
WPA2-CCMP network, mode=2, frequency=2437, update_config=0, select_network,
temporary 192.168.4.1/24. Repeated mode=AP/wpa_state=COMPLETED for ~95 seconds;
station and SSH recovered. The transcript contains no completed DHCP client,
HTTP transfer, or cold radio start. Do not treat this as end-to-end hardware
qualification. User recalls successful connection.

## H47: reproduced, strong root-cause evidence

V2.57 factory /etc/init.d/S80dnsmasq starts /usr/sbin/dnsmasq.
Factory /etc/dnsmasq.conf enables a DHCP range 192.168.237.2–25.
The stock AP start script stops dnsmasq before bringing up udhcpd;
the stop script restarts S80dnsmasq. Do not copy its global killall commands.

hotspot-proof.sh dhcp_port_free rejects every existing IPv4 UDP port 67
socket before the new daemon is launched. The original dnsmasq boot config
binds wildcard UDP/67, so it is a real conflict, not just a false-positive
interface check.

Diagnostic Actions run 51717609857: original SHA-pinned V2.57 MIPS binaries,
stock boot config, isolated virtual network and actual DHCP client.
- STOCK_BOOT_CONFIG_REPRODUCES_H47: unmodified production guard exited 47.
- After stopping only the exact test process, hotspot dnsmasq issued
  192.168.4.29/24, server ID 192.168.4.1, no gateway or DNS.
- STOCK_DHCP_HANDOFF_AND_RESTORE_PASS: boot config daemon restarted,
  original station address preserved.
Earlier independent-interface test also passed, but stock ss did not show
interface-binding metadata. Do not infer binding scope from stock ss output.

Proposed implementation: only within the fenced hotspot transaction,
identify the exact factory service (executable, command line, config identity,
PID/start time and all UDP/67 socket inodes). Publish an atomic recovery
intent before TERM. Do not stop if the owner is foreign/ambiguous, never
killall or overwrite the factory config. Wait for port release, start tracked
AP DHCP using its private config, and verify socket ownership. On normal
exit, cancellation, failure and watchdog recovery, restore the original
service exactly once with verified startup and ownership, before releasing
the fence. If the service was not running initially, do not start it on exit.
Test supervisor death at every transition; preserve shutdown and signature
checks.

## H39/H22: confirmed source-level disagreement, physical detail unknown

ui/wifi.c wifi_hotspot_gate cold admission requires wifi_effective()==0
and wifi_dhcp_absent()==1. Its effective state collapses soft and hard
rfkill into one boolean and doesn't check interface flags. It scans only
the first matching rfkill entry in indices 0–11. The helper instead requires
a unique WLAN rfkill entry, soft=1, hard=0, no supplicant/DHCP processes
(via pidof), and wlan0 down or genuinely absent, then verifies unblocked
and up. Different daemon matching scopes are another discrepancy.

Synthetic tests with extracted real C gate and shell conditions:
| State | UI gate | Helper preflight |
|---|---:|---:|
| soft-blocked, link down, no daemons | 0 | 0 |
| hard-blocked, link down | 0 | 22 |
| soft-blocked, link still up | 0 | 22 |
| no rfkill entry | 39 | 22 |
| blocked, leftover DHCP client | 39 | 22 |
| soft-blocked, wlan0 absent | 0 | 0 |

The normal worker's stock wifi_down.sh invocation is bounded to 2s; a
delayed driver operation can leave a partial transition. Its periodic off
repair only checks supplicant and rfkill state, not lingering DHCP. These
are plausible H39 mechanisms, not physical observations.

Proposed architecture: keep normal station logic unchanged. Hotspot gate
only admits an idle worker with settled intent and no pending profile edit;
one dedicated radio supervisor owns the transition, including a shared,
explicit snapshot of desired state, each WLAN rfkill entry, link flags and
identity of each WLAN daemon. Warm uses the proven existing supplicant AP
command sequence. Cold follows stock radio power-up order inside the fence
(rfkill unblock, bring link up, private RAM supplicant); handle partial
shutdown by positively identifying/settling WLAN-owned processes rather than
waiting on a second incompatible predicate. Do not declare hard-blocked
hardware ready. Preserve Off intent, restore radio off on exit, and preserve
the previous normal station state when entered warm. Do not change saved
profiles, driver/firmware files, Bluetooth controls or connection code.

Before choosing an actual cold-state fix, collect non-secret per-stage
diagnostics (rfkill presence/type/soft/hard, interface exists/flags, WLAN
daemon count/identity, launcher completion and exact phase) on the Disc.
Don't increase timeout blindly or disable ownership checks. Test cold,
warm, cancellation, hard block, slow link, leftover DHCP and repeated
switch-back. Require real iPhone association, DHCP, HTTP, and normal WLAN
reconnection including saved-password behavior; the host tests do not
qualify RF or hardware.
