#!/bin/sh
# r11s: bring the ADSP remoteproc up (its firmware load at built-in-driver
# time fails with -ENOENT because /lib/firmware is not mounted yet) and then
# re-trigger the deferred probes of the WCD digital codec and the ASoC
# machine driver so the sound card instantiates without user action.
set -u

SYS=/sys/class/remoteproc/remoteproc1

i=0
while [ $i -lt 100 ]; do
	[ -e "$SYS/state" ] && break
	i=$((i + 1))
	sleep 0.2
done

if [ ! -e "$SYS/state" ]; then
	echo "r11s-adsp: no remoteproc1" >&2
	exit 0
fi

if [ "$(cat "$SYS/state")" != "running" ]; then
	i=0
	while [ $i -lt 50 ]; do
		echo start > "$SYS/state" 2>/dev/null
		sleep 0.2
		[ "$(cat "$SYS/state")" = "running" ] && break
		i=$((i + 1))
	done
fi

echo "r11s-adsp: adsp state = $(cat "$SYS/state")"

for d in 152c0000.audio-codec sound; do
	if [ -e "/sys/bus/platform/devices/$d" ]; then
		echo "$d" > /sys/bus/platform/drivers_probe 2>/dev/null
	fi
done
