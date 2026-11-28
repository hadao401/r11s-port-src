#!/bin/sh
# r11s software-rendering performance profile.
#
# The R11s has no usable Adreno acceleration (see KERNEL-BUILD-723.md §15), so
# GNOME runs on llvmpipe.  Measurements on this device:
#   * compositing a full-screen client : ~5.6 ms CPU per 1080x2160 frame
#   * moving the cursor 400 times       : ~90 ms CPU in total (hardware cursor plane)
#   * idle shell                        : ~0 % CPU
# so the compositor is not the bottleneck - what remains is background noise
# (indexers, package/firmware daemons, session services) plus the sheer cost of
# rasterising a 2.3 MP screen at scale 2.
#
# This script trims the background noise and pins the sane llvmpipe defaults.
# Usage:  r11s-swrender-tune.sh apply|revert|status
#
# Nothing here touches WiFi, the modem, RDP, SSH or the GPU guard.

set -e

MARK=/var/lib/r11s/swrender-tune
AUTOSTART_TRIM="localsearch-3.desktop org.gnome.Evolution-alarm-notify.desktop org.gnome.Software.desktop orca-autostart.desktop geoclue-demo-agent.desktop"
SERVICES="bluetooth.service cups.service cups-browsed.service exim4.service fwupd.service packagekit.service switcheroo-control.service"
TIMERS="fwupd-refresh.timer"

log() { printf '%s\n' "$*"; }

apply() {
	mkdir -p "$MARK"

	log "-- stopping/ masking unneeded services"
	for s in $SERVICES; do
		if systemctl list-unit-files "$s" >/dev/null 2>&1; then
			systemctl disable --now "$s" >/dev/null 2>&1 || true
			log "   $s disabled"
		fi
	done
	for t in $TIMERS; do
		systemctl disable --now "$t" >/dev/null 2>&1 || true
	done

	log "-- trimming session autostart"
	for f in $AUTOSTART_TRIM; do
		p="/etc/xdg/autostart/$f"
		[ -e "$p" ] || continue
		if ! grep -q '^Hidden=true' "$p"; then
			printf 'Hidden=true\nX-GNOME-Autostart-enabled=false\n' >>"$p"
			echo "$f" >>"$MARK/autostart.edited"
			log "   $f hidden"
		fi
	done

	log "-- llvmpipe defaults in /etc/environment"
	if ! grep -q '^LP_NUM_THREADS=' /etc/environment 2>/dev/null; then
		printf 'LP_NUM_THREADS=8\nGALLIUM_DRIVER=llvmpipe\nGSK_RENDERER=cairo\n' >>/etc/environment
		log "   LP_NUM_THREADS=8, GALLIUM_DRIVER=llvmpipe, GSK_RENDERER=cairo"
	fi

	log "-- GNOME settings (animations off, no hot corners) for every human user"
	for u in $(awk -F: '$3>=1000 && $3<65534 {print $1}' /etc/passwd); do
		runuser -u "$u" -- env XDG_RUNTIME_DIR="/run/user/$(id -u "$u")" \
			gsettings set org.gnome.desktop.interface enable-animations false 2>/dev/null || true
		runuser -u "$u" -- env XDG_RUNTIME_DIR="/run/user/$(id -u "$u")" \
			gsettings set org.gnome.desktop.interface enable-hot-corners false 2>/dev/null || true
		log "   $u"
	done
	# same defaults for the greeter, through dconf
	mkdir -p /etc/dconf/db/local.d
	cat >/etc/dconf/db/local.d/60-r11s-swrender <<'EOS'
# r11s software rendering: keep the shell cheap
[org/gnome/desktop/interface]
enable-animations=false
enable-hot-corners=false
EOS
	dconf update

	log "-- done. A logout/login (or reboot) is needed for the env change."
}

revert() {
	log "-- re-enabling services"
	for s in $SERVICES $TIMERS; do
		systemctl enable --now "$s" >/dev/null 2>&1 || true
	done
	for f in $AUTOSTART_TRIM; do
		p="/etc/xdg/autostart/$f"
		[ -e "$p" ] || continue
		sed -i '/^Hidden=true$/d; /^X-GNOME-Autostart-enabled=false$/d' "$p" 2>/dev/null || true
	done
	sed -i '/^LP_NUM_THREADS=/d; /^GALLIUM_DRIVER=llvmpipe$/d; /^GSK_RENDERER=cairo$/d' /etc/environment 2>/dev/null || true
	rm -f /etc/dconf/db/local.d/60-r11s-swrender
	dconf update
	rm -rf "$MARK"
	log "-- reverted"
}

status() {
	printf 'services running: '
	for s in $SERVICES; do systemctl is-active "$s" 2>/dev/null | tr '\n' ' '; done
	echo
	printf 'autostart hidden: '
	grep -l '^Hidden=true' /etc/xdg/autostart/*.desktop 2>/dev/null | xargs -r -n1 basename | tr '\n' ' '
	echo
	printf '/etc/environment: '; grep -E '^(LP_NUM_THREADS|GALLIUM_DRIVER|GSK_RENDERER)=' /etc/environment 2>/dev/null | tr '\n' ' '
	echo
	printf 'zram: '; zramctl --noheadings 2>/dev/null | head -2 | tr '\n' ' '
	echo
}

case "${1:-apply}" in
apply) apply ;;
revert) revert ;;
status) status ;;
*) echo "usage: $0 apply|revert|status" >&2; exit 2 ;;
esac
