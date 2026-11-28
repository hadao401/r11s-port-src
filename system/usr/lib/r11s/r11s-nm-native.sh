#!/bin/sh
# ============================================================================
#  r11s-nm-native.sh -- NetworkManager 原生化自愈（v6.2）
# ============================================================================
#  背景：在 R11s 上，即使 wlan0 已有真实 MAC（DTB local-mac-address）、
#        modem 也不再崩溃，NetworkManager 在【开机早期】仍可能连不上：
#
#   根因（本轮实测定位）：
#        ath10k_snoc + wpa_supplicant 初始化较慢。开机 ~150s 内，
#        wpa_supplicant 尚未完成首次扫描，NM 的 AP 缓存是空的。
#        此时 NM 的 autoconnect 会立刻发起激活 ->
#        "association took too long, failing activation"
#        "The Wi-Fi network could not be found"
#        于是陷入「失败 -> 重试 -> 再失败」循环，最多 60s 一次。
#
#   实测有效的恢复动作（顺序很重要）：
#        1) nmcli dev disconnect wlan0        # 踢掉卡死的激活
#        2) nmcli radio wifi off ; sleep 3
#           nmcli radio wifi on ; sleep 5     # ★ 关键：重置 supplicant 绑定
#        3) 反复 rescan，直到扫描列表里出现目标 SSID
#        4) nmcli con up <name>
#
#  v6.2 相对 v6.1 的变化：
#        - 不再「扫一次就 up」，而是【轮询等待目标 SSID 出现在缓存里】再连
#        - 失败后自动做 radio 复位 + 再等 + 再连，最多 N 轮
#        - 连上后校验 IP，真正连通才退出（否则继续重试）
#        - 全部轮次失败则退出，交由 NM autoconnect 继续（不会互相打架）
# ============================================================================
set -u

log() { echo "[nm-native] $*"; }

MAX_ROUNDS=6          # 总轮次
WAIT_AP_MAX=40        # 每轮等待目标 AP 出现的最长秒数

# ---------- 工具函数 ----------
wlan_state() {
    nmcli -t -f DEVICE,STATE device status 2>/dev/null | sed -n 's/^wlan0://p'
}

wpa_ready() {
    # wpa_supplicant 是否已可用（能拿到 status 即视为就绪）
    wpa_cli -i wlan0 status 2>/dev/null | grep -q '^wpa_state='
}

has_ip4() {
    ip -4 addr show wlan0 2>/dev/null | grep -q 'inet '
}

saved_con() {
    nmcli -t -f NAME,TYPE con show 2>/dev/null | sed -n 's/^\(.*\):802-11-wireless$/\1/p' | head -1
}

ap_visible() {
    # $1 = SSID，返回 0 表示扫描缓存里可见
    nmcli -t -f SSID dev wifi list 2>/dev/null | sed 's/:.*//' | grep -qxF "$1"
}

reset_radio() {
    log "  -> radio 复位"
    nmcli dev disconnect wlan0 2>/dev/null || true
    sleep 2
    nmcli radio wifi off 2>/dev/null || true
    sleep 3
    nmcli radio wifi on  2>/dev/null || true
    sleep 6
}

# ---------- 1. 等 NM 起来 ----------
for i in $(seq 1 60); do
    nmcli -t -f RUNNING general status 2>/dev/null | grep -q running && break
    sleep 2
done
log "NetworkManager running: $(nmcli -t -f RUNNING general status 2>/dev/null)"

# ---------- 2. 等 wlan0 被 NM 接管 ----------
for i in $(seq 1 90); do
    ST=$(wlan_state)
    [ -n "$ST" ] && [ "$ST" != "unavailable" ] && break
    sleep 2
done
log "wlan0 state: ${ST:-unknown}"

# ---------- 3. 等 wpa_supplicant 就绪（关键：不要抢跑）----------
for i in $(seq 1 60); do
    wpa_ready && break
    sleep 2
done
if wpa_ready; then
    log "wpa_supplicant 就绪"
else
    log "wpa_supplicant 尚未就绪，仍继续（后面会重试）"
fi

# ---------- 4. 若卡在 connecting/activating，先复位 ----------
case "${ST:-}" in
    connecting*|activating*|configuring*)
        log "检测到卡死状态 ($ST)，执行 radio 复位"
        reset_radio
        ST=$(wlan_state)
        log "复位后 wlan0 state: ${ST:-unknown}"
        ;;
    *)
        log "状态正常（${ST:-unknown}），无需复位"
        ;;
esac

# ---------- 5. 填充 AP 缓存 ----------
log "触发首次扫描"
nmcli dev wifi rescan 2>/dev/null || true
for i in $(seq 1 15); do
    CNT=$(nmcli -t -f SSID dev wifi list 2>/dev/null | grep -c . || true)
    case "$CNT" in ''|*[!0-9]*) CNT=0 ;; esac
    [ "$CNT" -gt 0 ] 2>/dev/null && { log "扫描到 $CNT 个 AP"; break; }
    sleep 2
done

# ---------- 6. 拉起已保存连接（鲁棒轮询）----------
SAVED=$(saved_con)
if [ -z "$SAVED" ]; then
    log "无已保存的 WiFi 连接（首次开机正常，用户可以自由 nmcli/nmtui 连接）"
    log "完成"
    exit 0
fi

log "已保存连接: $SAVED —— 开始鲁棒重连"

round=1
while [ "$round" -le "$MAX_ROUNDS" ]; do
    if has_ip4; then
        log "第 $round 轮: 已有 IP，跳过"
        break
    fi

    st=$(wlan_state)
    case "${st:-}" in
        connecting*|activating*|configuring*)
            log "第 $round 轮: 检测到卡死 ($st)，复位"
            reset_radio
            ;;
    esac

    # 等目标 AP 出现在扫描缓存（最多 WAIT_AP_MAX 秒）
    log "第 $round 轮: 等待 '$SAVED' 出现在扫描缓存..."
    found=0
    waited=0
    while [ "$waited" -lt "$WAIT_AP_MAX" ]; do
        nmcli dev wifi rescan 2>/dev/null || true
        sleep 3
        waited=$((waited + 3))
        if ap_visible "$SAVED"; then
            found=1
            log "  已看到 '$SAVED'（等待 ${waited}s）"
            break
        fi
        # 等太久还没出现，中途做一次 radio 复位（wpa 可能没起来）
        if [ "$waited" -ge 18 ] && [ $((waited % 18)) -eq 0 ]; then
            reset_radio
            nmcli dev wifi rescan 2>/dev/null || true
        fi
    done

    if [ "$found" -eq 0 ]; then
        log "  本轮未看到 '$SAVED'，复位后进入下一轮"
        reset_radio
        round=$((round + 1))
        continue
    fi

    log "  执行 nmcli con up '$SAVED'"
    if nmcli con up "$SAVED" 2>/dev/null; then
        log "  con up 返回成功"
    else
        log "  con up 返回失败"
    fi

    # 等 IP / 连通（最多 30s）
    for i in $(seq 1 15); do
        sleep 2
        if has_ip4; then
            log "  ✓ 已获得 IP: $(ip -4 addr show wlan0 2>/dev/null | sed -n 's/.*inet \([^ ]*\).*/\1/p')"
            break
        fi
    done

    if has_ip4; then
        break
    fi

    log "  本轮未拿到 IP，复位重试"
    reset_radio
    round=$((round + 1))
done

if has_ip4; then
    log "✓ 连接成功: $SAVED"
else
    log "✗ 未能自动连上（已尝试 $MAX_ROUNDS 轮），交由 NetworkManager autoconnect 继续"
fi
log "完成"
