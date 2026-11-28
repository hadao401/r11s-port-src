#!/bin/bash
# r11s software-rendering benchmark suite (run as maoist inside the GNOME session)
export XDG_RUNTIME_DIR=/run/user/1000
export DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus
export DISPLAY=:0
export XAUTHORITY=$(ls /run/user/1000/.mutter-Xwaylandauth.* 2>/dev/null | head -1)
P=$(pgrep -f "^/usr/bin/gnome-shell" | head -1)
sum_all() { cat /proc/$P/task/*/stat 2>/dev/null | awk '{t+=$14+$15} END {print t+0}'; }
echo "== environment =="
echo "LP_NUM_THREADS=${LP_NUM_THREADS:-unset} GALLIUM_DRIVER=${GALLIUM_DRIVER:-unset} GSK_RENDERER=${GSK_RENDERER:-unset}"
echo "== idle shell CPU over 5 s =="
a=$(sum_all); sleep 5; b=$(sum_all); echo "   $(( (b-a)*10 ))ms => $(( (b-a)*10/50 ))% of a core"
echo "== compositing: glxgears =="
for geo in 500x900 900x1700 1070x2150; do
  a=$(sum_all)
  vblank_mode=0 timeout 7 glxgears -geometry "$geo" >/tmp/g.$$ 2>&1
  b=$(sum_all)
  fps=$(grep -oE "= [0-9.]+ FPS" /tmp/g.$$ | tail -1)
  echo "   $geo $fps | shell_cpu=$(( (b-a)*10 ))ms"
done
rm -f /tmp/g.$$
echo "== cursor motion (400 moves) =="
a=$(sum_all); i=0
while [ $i -lt 400 ]; do xdotool mousemove $(( (i*7)%1000+20 )) $(( (i*13)%2000+20 )) 2>/dev/null; i=$((i+1)); done
b=$(sum_all); echo "   shell_cpu=$(( (b-a)*10 ))ms"
echo "== GTK4 app startup cost (gsK renderer from env) =="
gnome-calculator >/dev/null 2>&1 & pid=$!
sleep 4
cpu=$(awk '{print $14+$15}' /proc/$pid/stat 2>/dev/null || echo 0)
kill $pid 2>/dev/null
echo "   gnome-calculator startup_cpu=$(( cpu*10 ))ms (GSK_RENDERER=${GSK_RENDERER:-default})"
echo "== memory =="
free -m | sed -n '1,3p'
