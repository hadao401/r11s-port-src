#!/bin/sh
# One-shot GPU forensics for the r11s.
#
# Run as ROOT on the phone (USB adb: `adb push gpu-diag.sh /root/ && adb shell sh /root/gpu-diag.sh`).
# Collects everything that the 2026-11-06 GPU run did NOT collect, so a retry can
# answer "is mutter really rendering with the GPU, and where does it break"
# instead of inferring it:
#
#   * DRM nodes + debugfs (adreno state, hangcheck period, fault counters, mm)
#   * who owns DRM master, current CRTC/plane framebuffers
#   * the *actual* EGL/GL renderer string of the user session (Xwayland + Wayland)
#   * per-process DRM usage and GPU devcoredump state
#   * interrupt counters for adreno / arm-smmu context faults
#   * full kernel + gnome-shell + gdm journals
#   * a screenshot (note: mutter's screenshot API sometimes returns an all-black
#     14074-byte PNG - take several and keep them all)
#
# Usage: gpu-diag.sh [output-dir]      (default /root/gpu-diag-<timestamp>)

set -u

OUT=${1:-/root/gpu-diag-$(date +%Y%m%d-%H%M%S)}
mkdir -p "$OUT"

say() { printf '%s\n' "$*"; }
save() { # save <name> <command...>
	name=$1
	shift
	{
		echo "# $*"
		"$@" 2>&1
	} >"$OUT/$name" 2>/dev/null || true
}

say "collecting into $OUT"

# --- 1. identity -------------------------------------------------------------
{
	uname -a
	echo "--- cmdline"
	cat /proc/cmdline
	echo "--- uptime"
	uptime
	echo "--- boot"
	cat /proc/stat | head -1
} >"$OUT/01-identity.txt" 2>&1

# --- 2. DRM nodes ------------------------------------------------------------
{
	echo "--- /dev/dri"
	ls -l /dev/dri
	echo "--- by-path"
	ls -l /dev/dri/by-path 2>/dev/null
	echo "--- dev links"
	for n in /sys/class/drm/*; do
		printf '%s -> %s\n' "$n" "$(readlink "$n")"
	done
	echo "--- driver"
	cat /sys/class/drm/card0/device/uevent 2>/dev/null
	echo "--- enabled connectors"
	cat /sys/class/drm/card0-DSI-1/status 2>/dev/null
	cat /sys/class/drm/card0-DSI-1/modes 2>/dev/null
} >"$OUT/02-drm-nodes.txt" 2>&1

# --- 3. adreno debugfs (this is what was skipped last time) -------------------
{
	echo "--- listing"
	ls -l /sys/kernel/debug/dri/0/ 2>/dev/null
	for f in gpu state hangcheck_period_ms fault_count fault_info fault mm reset \
		stall_reenable_time_us speedbin name kms clients internal_clients fb framebuffer \
		gem gem_names hangrd rd; do
		[ -r "/sys/kernel/debug/dri/0/$f" ] || continue
		echo "===== $f"
		head -c 200000 "/sys/kernel/debug/dri/0/$f" 2>/dev/null
		echo
	done
} >"$OUT/03-adreno-debugfs.txt" 2>&1

# --- 4. KMS state ------------------------------------------------------------
save 04-modetest.txt modetest -c -p
save 04b-modetest-all.txt modetest

# --- 5. renderer strings (the big gap last time) -----------------------------
{
	echo "=== environment of gnome-shell"
	P=$(pgrep -f '^/usr/bin/gnome-shell' | head -1)
	echo "shell pid=$P"
	[ -n "$P" ] && tr '\0' '\n' <"/proc/$P/environ" 2>/dev/null |
		grep -E '^(GSK_RENDERER|LP_NUM_THREADS|GALLIUM_DRIVER|MESA|FD_MESA|EGL|WAYLAND_DISPLAY|XDG_SESSION_TYPE|XDG_RUNTIME_DIR)='
	echo
	echo "=== Xwayland / GL renderer seen by the session"
	XAUTH=$(ls /run/user/1000/.mutter-Xwaylandauth.* 2>/dev/null | head -1)
	for u in maoist; do
		runuser -u "$u" -- env DISPLAY=:0 XAUTHORITY="$XAUTH" XDG_RUNTIME_DIR=/run/user/1000 \
			glxinfo -B 2>&1 | grep -iE 'renderer|version|device|Accelerated'
	done
	echo
	echo "=== glxgears FPS with the live renderer (6 s)"
	runuser -u maoist -- env DISPLAY=:0 XAUTHORITY="$XAUTH" XDG_RUNTIME_DIR=/run/user/1000 \
		sh -c 'vblank_mode=0 timeout 6 glxgears -geometry 900x1700 2>&1 | tail -2'
	echo
	echo "=== what gnome-shell logged about renderers"
	journalctl -b _COMM=gnome-shell --no-pager 2>/dev/null |
		grep -iE 'renderer|gbm|egl|primary|freedreno|FD512|llvmpipe|swrast|vulkan|Turnip' | tail -40
} >"$OUT/05-renderers.txt" 2>&1

# --- 6. GPU firmware + driver state -----------------------------------------
{
	echo "--- firmware present"
	ls -l /lib/firmware/qcom/ 2>/dev/null | grep -iE 'a5[0-9]{2}|zap' 
	echo "--- devfreq"
	for f in cur_freq trans_stat governor available_frequencies available_governors; do
		[ -r "/sys/class/devfreq/5000000.gpu/$f" ] && {
			echo "== $f"
			cat "/sys/class/devfreq/5000000.gpu/$f"
		}
	done
	echo "--- devcoredump entries"
	ls -l /sys/class/devcoredump/ 2>/dev/null
	for d in /sys/class/devcoredump/devcd*; do
		[ -e "$d/data" ] && {
			echo "== $d"
			head -c 65536 "$d/data"
		}
	done
} >"$OUT/06-gpu-firmware-devfreq.txt" 2>&1

# --- 7. interrupts / smmu ----------------------------------------------------
{
	echo "--- adreno + smmu interrupt lines"
	grep -iE 'adreno|a5xx|gpu|arm-smmu|dsi|dpu' /proc/interrupts
	echo
	echo "--- smmu / iommu faults in this boot"
	journalctl -k -b --no-pager 2>/dev/null |
		grep -iE 'arm-smmu|context fault|iommu|unhandled context|gpu fault|a5xx_irq|hangcheck|drain ringbuffer|opcode error' |
		tail -200
} >"$OUT/07-irqs-smmu-faults.txt" 2>&1

# --- 8. journals -------------------------------------------------------------
save 08-journal-kernel.txt sh -c 'journalctl -k -b --no-pager'
save 08b-journal-shell.txt sh -c 'journalctl -b _COMM=gnome-shell --no-pager'
save 08c-journal-gdm.txt sh -c 'journalctl -b -u gdm --no-pager'
save 08d-journal-grd.txt sh -c 'journalctl -b --no-pager | grep -iE "gnome-remote-desktop|screencast" | tail -100'

# --- 9. screenshots (several: mutter's shot API can return a black frame) ----
# the user cannot write into $OUT when it lives under /root, so shoot into /tmp first
for i in 1 2 3; do
	runuser -u maoist -- env XDG_RUNTIME_DIR=/run/user/1000 \
		DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus \
		gnome-screenshot -f "/tmp/gpu-diag-screen-$i.png" >>"$OUT/09-screenshots.txt" 2>&1
	sleep 3
done
for i in 1 2 3; do
	[ -e "/tmp/gpu-diag-screen-$i.png" ] && mv -f "/tmp/gpu-diag-screen-$i.png" "$OUT/09-screen-$i.png"
done
ls -l "$OUT"/09-screen-*.png >>"$OUT/09-screenshots.txt" 2>&1

say "done: $OUT"
say "pull it with:  adb pull $OUT ./$(basename "$OUT")"
