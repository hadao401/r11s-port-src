#!/bin/sh
echo "=== daemon-reload ==="
systemctl daemon-reload
echo "=== start udevd sockets ==="
systemctl start systemd-udevd-control.socket systemd-udevd-kernel.socket 2>&1
systemctl start systemd-udevd.service 2>&1
sleep 2
echo "=== udevd running? ==="
pidof systemd-udevd
systemctl is-active systemd-udevd
echo "=== trigger coldplug ==="
udevadm trigger --action=add 2>&1
udevadm settle --timeout=20 2>&1
echo "=== udev data now? ==="
ls /run/udev/data/ 2>&1 | head -5
echo "=== wlan0 ifindex ==="
cat /sys/class/net/wlan0/ifindex
echo "=== udev info wlan0 ==="
udevadm info /sys/class/net/wlan0 2>&1 | head -12
