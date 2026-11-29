#!/bin/sh
# r11s WiFi watchdog — recover the WCN3990/ath10k link without rebooting.
#
# Symptom this addresses: after a while (or after adding a new network) wlan0
# can end up "half dead": `iw scan` returns nothing, NetworkManager can no
# longer associate, and only a reboot brings WiFi back.  Power cycling the
# bring-up chain (`r11s-wifi-off` / `r11s-wifi-on`) reliably recovers it, so
# this script runs that cycle when the interface looks broken.
#
# Triggered by r11s-wifi-watchdog.timer every 2 minutes.
# Manual run: /usr/local/sbin/r11s-wifi-watchdog.sh
#
# Tunables (environment):
#   R11S_WIFI_WATCHDOG_COOLDOWN  seconds between two recovery attempts (300)
#   R11S_WIFI_WATCHDOG_LOG       log file (/var/log/r11s-wifi-watchdog.log)
set -u

LOG="${R11S_WIFI_WATCHDOG_LOG:-/var/log/r11s-wifi-watchdog.log}"
STAMP=/run/r11s-wifi-watchdog.last
COOLDOWN="${R11S_WIFI_WATCHDOG_COOLDOWN:-300}"

log() {
	printf '%s %s\n' "$(date '+%F %T')" "$*" >>"$LOG"
}

# Don't fight the user: honour the persistent WiFi off switch.
if [ -r /etc/default/r11s-wifi ] && grep -q '^R11S_WIFI_AUTOSTART=0' /etc/default/r11s-wifi; then
	exit 0
fi

[ -d /sys/class/net/wlan0 ] || exit 0
command -v nmcli >/dev/null 2>&1 || exit 0

state=$(nmcli -t -f DEVICE,STATE device 2>/dev/null | grep '^wlan0:' | head -1 | cut -d: -f2)
[ -z "$state" ] && exit 0

# "unmanaged"/"unavailable" usually means the user or NM disabled the radio;
# recovery does more harm than good there.
case "$state" in
	unmanaged|unavailable) exit 0 ;;
esac

ssids=0
if command -v iw >/dev/null 2>&1; then
	ssids=$(iw dev wlan0 scan 2>/dev/null | grep -c 'SSID:')
fi

if [ "$state" = "connected" ] && [ "$ssids" -ge 1 ]; then
	exit 0
fi
# If we cannot scan at all (no iw), only trust a definitely disconnected state.
if [ "$state" = "connected" ] && ! command -v iw >/dev/null 2>&1; then
	exit 0
fi

now=$(date +%s)
last=$(cat "$STAMP" 2>/dev/null || echo 0)
case "$last" in ''|*[!0-9]*) last=0 ;; esac
if [ $((now - last)) -lt "$COOLDOWN" ]; then
	exit 0
fi

log "degraded: state=$state ssids=$ssids -> power cycling WiFi"
printf '%s\n' "$now" >"$STAMP"

/usr/lib/r11s/r11s-wifi-off >/dev/null 2>&1
sleep 5
/usr/lib/r11s/r11s-wifi-on >>"$LOG" 2>&1
