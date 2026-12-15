#!/bin/sh
# Read-only hotspot capability evidence, never changes WLAN or starts daemons.
set -u
export LC_ALL=C
echo '=== diskOS server preview: WLAN capability probe ==='
echo 'Only capability output; no saved SSIDs, keys or IP addresses requested.'
echo '--- kernel ---'
uname -sr
echo '--- tools ---'
for tool in iw iwconfig iwpriv hostapd dnsmasq udhcpd wpa_cli wpa_supplicant ip ifconfig; do
    found=$(command -v "$tool" 2>/dev/null) || found=
    printf '%s: %s\n' "$tool" "${found:-missing}"
done
echo '--- driver ---'
if [ -e /sys/class/net/wlan0/device/driver ]; then readlink /sys/class/net/wlan0/device/driver || :; else echo 'driver link unavailable'; fi
echo '--- nl80211 interface modes ---'
if command -v iw >/dev/null 2>&1; then
    # Filter to supported modes; avoid showing networks or MAC addresses.
    iw list 2>/dev/null | awk '/Supported interface modes:/{show=1;print;next} show && /^[[:space:]]*\*/{print;next} show{show=0}'
else echo 'iw missing; AP mode not established'; fi
echo '--- supplicant advertised modes ---'
if command -v wpa_cli >/dev/null 2>&1; then wpa_cli -i wlan0 get_capability modes 2>/dev/null || :; else echo 'wpa_cli missing'; fi
echo '--- DHCP and AP backend ---'
echo 'An AP capability alone does not prove usable WPA2, DHCP or safe station restoration.'
echo 'No network settings were modified.'
