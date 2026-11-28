#!/bin/sh
# r11s: keep the Adreno 512 off its 19.2 MHz idle corner.
# simple_ondemand never boosts on this driver (it stays at the minimum), so pin a
# floor of 370 MHz while still allowing the governor to go higher.
D=/sys/class/devfreq/5000000.gpu
i=0
while [ $i -lt 60 ]; do
    if [ -w "$D/min_freq" ]; then
        echo simple_ondemand > "$D/governor" 2>/dev/null
        echo 370000000 > "$D/min_freq" 2>/dev/null
        exit 0
    fi
    i=$((i+1)); sleep 1
done
exit 0
