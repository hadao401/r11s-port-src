#!/bin/sh
# r11s-wifi-up.sh - OPPO R11s (SDM660) WiFi bring-up for the current 7.0.14 Debian rootfs
# ============================================================================
# Ported from the reference Debian 13 image (r11s-debian13-rootfs6) by adapting
# its bring-up sequence to this kernel/rootfs.  Sequence:
#   partlabel links -> persist (ro) -> firmware links -> mdtime guard
#   -> rmtfs + tqftpserv -> qcom_pd_mapper / pdr_interface / qrtr-smd / r11s_sharedmem
#   -> MSS remoteproc -> ath10k_snoc -> wlan0
# ============================================================================
set -u

# locate the modem (MSS) remoteproc; with udev the adsp/cdsp get registered too,
# so remoteproc0 is not necessarily the modem
find_mss() {
	for r in /sys/class/remoteproc/remoteproc*; do
		[ "$(cat "$r/name" 2>/dev/null)" = "4080000.remoteproc" ] && {
			echo "$r"
			return 0
		}
	done
	return 1
}

# ---------- 0a. autostart switch ----------
if [ -r /etc/default/r11s-wifi ]; then
	. /etc/default/r11s-wifi
fi
if [ "${R11S_WIFI_AUTOSTART:-1}" != "1" ]; then
	echo "[r11s-wifi] R11S_WIFI_AUTOSTART=0, keeping the modem powered down"
	# udev auto-loads qcom_q6v5_mss, whose remoteproc auto-boots the modem.
	# Just stop it (never rmmod the remoteproc drivers while it is running).
	MSS_OFF=$(find_mss) || MSS_OFF=""
	if [ -n "$MSS_OFF" ] && [ "$(cat "$MSS_OFF/state" 2>/dev/null)" = "running" ]; then
		echo stop > "$MSS_OFF/state" 2>/dev/null
		for i in $(seq 1 20); do
			[ "$(cat "$MSS_OFF/state" 2>/dev/null)" = "offline" ] && break
			sleep 0.5
		done
	fi
	log "modem state: $( [ -n "$MSS_OFF" ] && cat "$MSS_OFF/state" 2>/dev/null )"
	exit 0
fi

FW=/usr/lib/firmware/modem
IMG=$FW/image
LOG_TAG=r11s-wifi

log() { echo "[$LOG_TAG] $*"; }



# locate the modem (MSS) remoteproc; with udev the adsp/cdsp get registered too,
# so remoteproc0 is not necessarily the modem
find_mss() {
	for r in /sys/class/remoteproc/remoteproc*; do
		[ "$(cat "$r/name" 2>/dev/null)" = "4080000.remoteproc" ] && {
			echo "$r"
			return 0
		}
	done
	return 1
}


# ---------- 0. sanity ----------
if [ ! -d "$IMG" ]; then
	log "FATAL: modem firmware missing: $IMG"
	exit 1
fi
if [ ! -f "$IMG/wlanmdsp.mbn" ]; then
	log "FATAL: $IMG/wlanmdsp.mbn missing"
	exit 1
fi
log "firmware: $(ls "$IMG" | wc -l) files, wlanmdsp.mbn md5=$(md5sum "$IMG/wlanmdsp.mbn" | cut -d' ' -f1)"

# ---------- 1. /dev/disk/by-partlabel ----------
mkdir -p /dev/disk/by-partlabel
for block in /sys/class/block/mmcblk*p*; do
	[ -r "$block/uevent" ] || continue
	name=$(sed -n 's/^PARTNAME=//p' "$block/uevent")
	[ -n "$name" ] || continue
	ln -sfn "/dev/${block##*/}" "/dev/disk/by-partlabel/$name"
done
# the modem asks rmtfs for the OPPO OEM NV partitions under the upstream names
for pair in oem_stanvbk:oppostanvbk oem_dycnvbk:oppodycnvbk; do
	dest=${pair%%:*}; src=${pair##*:}
	[ -e "/dev/disk/by-partlabel/$src" ] || continue
	ln -sfn "$(readlink -f "/dev/disk/by-partlabel/$src")" "/dev/disk/by-partlabel/$dest"
done

# ---------- 2. persist (read-only, non fatal) ----------
if ! mountpoint -q /mnt/persist; then
	mkdir -p /mnt/persist
	mount -t ext4 -o ro /dev/disk/by-partlabel/persist /mnt/persist 2>/dev/null \
		&& log "mounted persist (ro)" \
		|| log "WARN: persist mount failed (non-fatal)"
fi

# ---------- 3. firmware paths ----------
ln -sfn "$IMG" "$IMG/../image" 2>/dev/null || true
mkdir -p /lib/firmware /readonly/firmware
ln -sfn "$IMG" /lib/firmware/image
ln -sfn "$IMG/modem_pr" /lib/firmware/modem_pr
ln -sfn "$IMG" /readonly/firmware/image
ln -sfn "$IMG/modem_pr" /readonly/firmware/modem_pr
for name in mba.mbn modem.mdt wlanmdsp.mbn adsp.mdt; do
	[ -f "$IMG/$name" ] && ln -sfn "$IMG/$name" "/lib/firmware/$name"
done
for image in modem adsp; do
	for f in "$IMG/$image".b*; do
		[ -f "$f" ] || continue
		ln -sfn "$f" "/lib/firmware/${f##*/}"
	done
done

# ---------- 4. mdtime.txt must be >= 20 bytes ----------
MD=$IMG/modem_pr/mcfg/configs/mcfg_sw/mdtime.txt
if [ -f "$MD" ]; then
	SZ=$(wc -c < "$MD" 2>/dev/null || echo 0)
	if [ "$SZ" -lt 20 ]; then
		log "WARN: mdtime.txt is $SZ bytes, padding to 32"
		chmod 644 "$MD" 2>/dev/null || true
		printf '200522-1859\n' > "$MD"
		dd if=/dev/zero bs=1 count=20 >> "$MD" 2>/dev/null
		sync
	fi
	log "mdtime.txt = $(wc -c < "$MD") bytes"
else
	log "WARN: mdtime.txt not found: $MD"
fi

# ---------- 5. kernel modules ----------
# qrtr-smd is what carries QMI over the modem's glink edge; without it the
# modem has no way to reach rmtfs/RFSA and resets itself every ~40s.
# rmtfs_mem creates /dev/qcom_rmtfs_memN, qcom_q6v5_mss creates remoteproc0.
for m in qcom_pd_mapper pdr_interface qrtr-smd r11s_sharedmem rmtfs_mem qcom_q6v5_mss; do
	if ! modprobe "$m" 2>/dev/null; then
		log "WARN: modprobe $m failed"
	fi
done

# ---------- 6. userspace services ----------
# rmtfs.service / tqftpserv.service are supervised by systemd; they must start
# after the firmware symlinks and the modules above exist.
if ! systemctl is-active --quiet rmtfs.service; then
	systemctl reset-failed rmtfs.service 2>/dev/null || true
	systemctl start --no-block rmtfs.service 2>/dev/null || true
fi
if ! systemctl is-active --quiet tqftpserv.service; then
	systemctl reset-failed tqftpserv.service 2>/dev/null || true
	systemctl start --no-block tqftpserv.service 2>/dev/null || true
fi
sleep 1
log "rmtfs=$(pgrep -x rmtfs | head -1) tqftpserv=$(pgrep -x tqftpserv | head -1)"

# diag-router must run as well: the reference port needs it so the modem's
# diag task does not starve (it only warns about the missing /dev/ffs-diag,
# the modem connection itself works).
pkill -x diag-router 2>/dev/null || true
if [ -x /usr/lib/r11s/diag-router ]; then
	nohup /usr/lib/r11s/diag-router >/tmp/diag.log 2>&1 &
	sleep 1
	log "diag-router pid=$(pgrep -x diag-router | head -1)"
fi

# ---------- 6b. ath10k FIRST: its probe assigns the WLAN MSA carveout
# (0x85700000) to {HLOS, MSS_MSA}.  If the modem's wlan_pd is already up it
# owns that region and the assignment fails with -EINVAL, which leaves the
# firmware without MSA and the WCN3990 firmware crashes on HTT bring-up.
if [ ! -d /sys/bus/platform/drivers/ath10k_snoc ]; then
	modprobe ath10k_core 2>/dev/null
	modprobe ath10k_snoc 2>/dev/null
fi
if [ -e /sys/bus/platform/drivers/ath10k_snoc/bind ]; then
	echo 18800000.wifi > /sys/bus/platform/drivers/ath10k_snoc/unbind 2>/dev/null
	echo 18800000.wifi > /sys/bus/platform/drivers/ath10k_snoc/bind 2>/dev/null
fi
log "ath10k bound (msa assigned)"

# ---------- 7. MSS remoteproc ----------
MSS=""
for i in $(seq 1 50); do
	MSS=$(find_mss) && break
	sleep 0.2
done
[ -n "$MSS" ] || MSS=/sys/class/remoteproc/remoteproc0
if [ -d "$MSS" ]; then
	if [ "$(cat "$MSS/state" 2>/dev/null)" != "running" ]; then
		echo start > "$MSS/state" 2>/dev/null || log "WARN: MSS start failed"
	fi
	for i in $(seq 1 60); do
		[ "$(cat "$MSS/state" 2>/dev/null)" = "running" ] && break
		sleep 0.5
	done
	log "MSS state: $(cat "$MSS/state" 2>/dev/null)"
else
	log "WARN: $MSS not present (modprobe qcom_q6v5_mss?)"
fi

# ---------- 8. wait for wlan0 (WLFW completes once wlan_pd is up) ----------
if [ -e /sys/class/net/wlan0 ]; then
	log "wlan0 already present"
else
	for try in 1 2 3; do
		for i in $(seq 1 45); do
			[ -e /sys/class/net/wlan0 ] && break 2
			sleep 1
		done
		log "wlan0 still missing (try $try), re-binding ath10k"
		echo 18800000.wifi > /sys/bus/platform/drivers/ath10k_snoc/unbind 2>/dev/null
		sleep 1
		echo 18800000.wifi > /sys/bus/platform/drivers/ath10k_snoc/bind 2>/dev/null
	done
fi

if [ -e /sys/class/net/wlan0 ]; then
	# IMPORTANT: never rewrite the interface MAC.  The WCN3990 firmware / the
	# modem's wlan_pd faults (err_qdi ... wlan_process PC=b00c56a0) as soon as
	# the AP-side MAC differs from the address the firmware itself reports, and
	# the reference Debian 13 port leaves it alone for exactly that reason.
	# Only report the mismatch with the modem DMS MAC.
	ADDR=$(cat /sys/class/net/wlan0/address 2>/dev/null)
	DMS_MAC=$(/usr/lib/r11s/wifi-mac 2>/dev/null | head -1)
	log "wlan0 UP, address=$ADDR"
	if [ -n "${DMS_MAC:-}" ] && [ "$ADDR" != "$DMS_MAC" ]; then
		log "note: firmware MAC $ADDR != modem DMS $DMS_MAC (normal, do not override)"
	fi
	ip link set wlan0 up 2>/dev/null || true
	# WCN3990 cannot complete auth with power save enabled
	iw dev wlan0 set power_save off 2>/dev/null || true
	# wpa_supplicant/networkd may have given up while wlan0 did not exist yet
	if [ -f /usr/lib/systemd/system/NetworkManager.service ] || [ -f /etc/systemd/system/NetworkManager.service ]; then
		# NetworkManager drives wpa_supplicant through D-Bus and does DHCP itself
		if ! systemctl is-active --quiet NetworkManager.service; then
			systemctl reset-failed NetworkManager.service 2>/dev/null || true
			systemctl start --no-block NetworkManager.service 2>/dev/null || true
		fi
	else
		if ! systemctl is-active --quiet wpa_supplicant.service; then
			systemctl reset-failed wpa_supplicant.service 2>/dev/null || true
			systemctl start --no-block wpa_supplicant.service 2>/dev/null || true
		fi
		if ! systemctl is-active --quiet systemd-networkd.service; then
			systemctl reset-failed systemd-networkd.service 2>/dev/null || true
			systemctl start --no-block systemd-networkd.service 2>/dev/null || true
		fi
	fi
	exit 0
fi

log "wlan0 did NOT appear"
dmesg | grep -iE "WLAN PD|wlan/fw|r11s|RFSA|WLFW|ath10k" | tail -20
exit 1
