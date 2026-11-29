#!/bin/sh
# r11s: hot-reload the Adreno 512 GPU without rebooting.
#
# When r11s-gpu-fault-guard detects a GPU fault it parks the Adreno firmware
# into /var/lib/r11s/gpu-fault-guard so the next boot comes up with software
# rendering.  This script reverses that: it restores the parked firmware,
# ends the stale Plasma session that still holds the DRM device, opens the DRM
# node once (msm_open() -> load_gpu() retries adreno_load_gpu()), verifies that
# the firmware actually loaded, and starts gdm again.
#
# Usage: r11s-gpu-reload.sh [--hard]
#   --hard   additionally unbind/rebind the adreno GPU and the msm display
#            controller (fallback when the DRM-open retry does not help).
#
# Requires root.  Safe to run from an SSH session; the display may flicker
# while gdm and the user session are restarted.

set -u

LOG=/var/log/r11s-gpu-reload.log
FW=/lib/firmware/qcom
GUARD=/var/lib/r11s/gpu-fault-guard
SESSION_USER=${R11S_GPU_USER:-maoist}
FW_FILES="a530_pm4.fw a530_pfp.fw a512_zap.mdt a512_zap.b00 a512_zap.b01 a512_zap.b02 a512_zap.elf"

log() { printf '%s %s\n' "$(date '+%F %T')" "$*" | tee -a "$LOG"; }
fails() { dmesg 2>/dev/null | grep -c 'failed to load a530_pm4.fw'; }

restore_firmware() {
	mkdir -p "$GUARD"
	for f in $FW_FILES; do
		[ -e "$GUARD/$f" ] || continue
		mv -f "$GUARD/$f" "$FW/$f" && log "restored firmware: $f"
	done
	# reset the guard boot-loop counter
	echo 0 > "$GUARD/boots"
}

stop_graphics() {
	systemctl stop gdm.service 2>/dev/null && log "stopped gdm"
	systemctl stop waydroid-container 2>/dev/null || true
	# A fault leaves the user session (kwin/plasmashell) alive and holding
	# the DRM device; stopping gdm alone does not remove it.
	loginctl terminate-user "$SESSION_USER" 2>/dev/null && log "terminated session of $SESSION_USER"
	sleep 1
}

open_drm() {
	python3 - <<'PY' 2>/dev/null || true
import os, time
for path in ("/dev/dri/card0", "/dev/dri/renderD128"):
    try:
        fd = os.open(path, os.O_RDWR)
    except OSError:
        continue
    time.sleep(0.3)
    os.close(fd)
PY
}

hard_rebind() {
	log "hard rebind: adreno + msm_dpu"
	echo 5000000.gpu > /sys/bus/platform/drivers/adreno/unbind 2>/dev/null || true
	echo c901000.display-controller > /sys/bus/platform/drivers/msm_dpu/unbind 2>/dev/null || true
	sleep 1
	echo 5000000.gpu > /sys/bus/platform/drivers/adreno/bind 2>/dev/null || true
	echo c901000.display-controller > /sys/bus/platform/drivers/msm_dpu/bind 2>/dev/null || true
	sleep 2
}

restore_firmware
before=$(fails)
stop_graphics
open_drm
sleep 4
after=$(fails)

if [ "${1:-}" = "--hard" ] || [ "$after" -gt "$before" ]; then
	hard_rebind
	open_drm
	sleep 3
	after=$(fails)
fi

if [ "$after" -gt "$before" ]; then
	log "GPU firmware still failing ($before -> $after); see dmesg"
	log "fallback: reboot, or check /lib/firmware/qcom"
	rc=1
else
	log "GPU reload OK (firmware errors $before -> $after)"
	rc=0
fi

systemctl start gdm.service 2>/dev/null && log "started gdm"
exit $rc
