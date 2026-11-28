#!/bin/bash
# Set up wpa_supplicant as a D-Bus-controlled system service so NetworkManager
# can drive wlan0. Runs ON THE DEVICE (pushed via adb / executed via adb shell).
set -x

# ---------- 1. base wpa_supplicant.conf ----------
mkdir -p /etc/wpa_supplicant
cat > /etc/wpa_supplicant/wpa_supplicant.conf <<'EOF'
ctrl_interface=DIR=/run/wpa_supplicant GROUP=netdev
update_config=1
country=CN
EOF
chmod 600 /etc/wpa_supplicant/wpa_supplicant.conf

# ---------- 2. D-Bus policy for fi.w1.wpa_supplicant1 ----------
mkdir -p /etc/dbus-1/system.d
cat > /etc/dbus-1/system.d/wpa_supplicant.conf <<'EOF'
<!DOCTYPE busconfig PUBLIC
 "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <policy user="root">
    <allow own="fi.w1.wpa_supplicant1"/>
    <allow send_destination="fi.w1.wpa_supplicant1"/>
    <allow receive_sender="fi.w1.wpa_supplicant1"/>
  </policy>
  <policy context="default">
    <deny own="fi.w1.wpa_supplicant1"/>
    <allow send_destination="fi.w1.wpa_supplicant1"/>
    <allow receive_sender="fi.w1.wpa_supplicant1"/>
  </policy>
</busconfig>
EOF

# ---------- 3. dbus service activation file ----------
mkdir -p /usr/share/dbus-1/system-services
cat > /usr/share/dbus-1/system-services/fi.w1.wpa_supplicant1.service <<'EOF'
[D-BUS Service]
Name=fi.w1.wpa_supplicant1
Exec=/usr/sbin/wpa_supplicant -u
User=root
EOF

# ---------- 4. systemd unit ----------
cat > /etc/systemd/system/wpa_supplicant.service <<'EOF'
[Unit]
Description=WPA supplicant
Documentation=man:wpa_supplicant(8)
After=dbus.service
Before=NetworkManager.service
Wants=dbus.service
IgnoreOnIsolate=true

[Service]
Type=dbus
BusName=fi.w1.wpa_supplicant1
ExecStart=/usr/sbin/wpa_supplicant -u -s -O /run/wpa_supplicant
Restart=on-failure
RestartSec=3
RuntimeDirectory=wpa_supplicant
RuntimeDirectoryMode=0755
StandardOutput=journal
StandardError=journal

[Install]
WantedBy=multi-user.target
EOF

# ---------- 5. make sure /usr/sbin/wpa_supplicant can find its libs ----------
mkdir -p /etc/ld.so.conf.d
cat > /etc/ld.so.conf.d/r11s-wpa.conf <<'EOF'
/usr/local/lib/r11s-wpa
EOF
ldconfig

# ---------- 6. NETDEV group must exist ----------
getent group netdev >/dev/null || groupadd -r netdev

# ---------- 7. enable + start ----------
systemctl daemon-reload
systemctl enable wpa_supplicant.service
systemctl restart dbus.service || true
systemctl start wpa_supplicant.service || true

echo "=== STATUS wpa_supplicant ==="
systemctl status wpa_supplicant.service --no-pager 2>&1 | head -20
echo "=== dbus name ==="
busctl --system list 2>&1 | grep -i wpa
