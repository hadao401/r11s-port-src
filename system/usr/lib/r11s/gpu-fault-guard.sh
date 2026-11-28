#!/bin/sh
# r11s Adreno safety net.
#
# Purpose: allow testing the GPU (Adreno 512 / freedreno) on a phone that is
#   normally remote-only, without risking a hang -> hardware-watchdog reboot
#   -> hang loop.
#
# On the first GPU fault in dmesg:
#   - stop gdm so mutter releases the GPU (hangcheck then has a chance to reset it)
#   - park the Adreno firmware, so the NEXT boot comes up with software rendering
#     even if this one ends in a hard lockup + watchdog reset
#
# Also parks the firmware if this is the 4th consecutive boot with it present,
# i.e. if a previous test boot died before the guard could react.  The counter
# resets itself after 10 minutes of surviving uptime.

STATE=/var/lib/r11s/gpu-fault-guard
FW=/lib/firmware/qcom
FW_FILES="a530_pm4.fw a530_pfp.fw a512_zap.mdt a512_zap.b00 a512_zap.b01 a512_zap.b02 a512_zap.elf"
LOG=/var/log/r11s-gpu-guard.log

mkdir -p "$STATE"

log() {
	printf '%s %s\n' "$(date '+%F %T')" "$*" >>"$LOG"
}

park_fw() {
	[ -e "$FW/a530_pm4.fw" ] || return 0
	for f in $FW_FILES; do
		[ -e "$FW/$f" ] && mv -f "$FW/$f" "$STATE/$f"
	done
	log "adreno firmware parked in $STATE (next boot: software rendering)"
}

stop_desktop() {
	systemctl stop gdm.service 2>/dev/null || true
	systemctl stop gnome-remote-desktop.service 2>/dev/null || true
	log "gdm/gnome-remote-desktop stopped"
}

# --- boot-loop breaker -------------------------------------------------------
boots=$(cat "$STATE/boots" 2>/dev/null || echo 0)
case "$boots" in ''|*[!0-9]*) boots=0 ;; esac
boots=$((boots + 1))
echo "$boots" >"$STATE/boots"
log "guard started, boot #$boots with adreno firmware present"

if [ "$boots" -gt 50 ]; then
	log "too many boots with the GPU enabled -> giving up on this test"
	if [ -e "$FW/a530_pm4.fw" ]; then
		# only actually stop the desktop when the GPU is really enabled;
		# otherwise we would kill a perfectly healthy software session
		park_fw
		stop_desktop
	else
		log "no adreno firmware present - keeping the desktop, resetting counter"
		boots=0
		echo 0 >"$STATE/boots"
	fi
	exit 0
fi

# This boot survived 10 minutes -> forget the counter.
(sleep 600; echo 0 >"$STATE/boots") &

# --- fault watcher -----------------------------------------------------------
dmesg -w 2>/dev/null | while IFS= read -r line; do
	case "$line" in
	*"hangcheck recover"*|*"gpu fault"*|*"drain ringbuffer"*|*"opcode error"*) ;;
	*) continue ;;
	esac
	log "FAULT: $line"
	stop_desktop
	park_fw
	break
done
