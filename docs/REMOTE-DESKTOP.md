# 手机远程桌面（RDP）

## 结论

`gnome-remote-desktop` 的**系统级 RDP（无头会话）**已配好，监听 `3389`，
不需要真实屏幕，也不需要修好面板驱动。

## 配置记录

```sh
# 1. TLS 证书（RDP 要求）
mkdir -p /etc/gnome-remote-desktop
openssl req -new -x509 -nodes -newkey rsa:2048 \
  -keyout /etc/gnome-remote-desktop/tls.key \
  -out  /etc/gnome-remote-desktop/tls.crt \
  -days 3650 -subj "/CN=r11s-phone"

grdctl --system rdp set-tls-cert /etc/gnome-remote-desktop/tls.crt
grdctl --system rdp set-tls-key  /etc/gnome-remote-desktop/tls.key
grdctl --system rdp set-credentials <用户名> <密码>
grdctl --system rdp enable
systemctl enable --now gnome-remote-desktop.service
```

### 两个必须注意的坑

1. **TLS 私钥权限**：`gnome-remote-desktop` 服务以 `gnome-remote-desktop` 用户运行，
   `tls.key` 若是 `root:root 600` 它读不到，日志会报
   `RDP TLS certificate and key not yet configured properly`，**端口不会监听**。

   ```sh
   chown root:gnome-remote-desktop /etc/gnome-remote-desktop/tls.key
   chmod 640 /etc/gnome-remote-desktop/tls.key
   ```

2. **GNOME 会自动休眠**：`gsd-power` 默认「交流电空闲 900 秒 → suspend」，
   而这个移植的 s2idle 唤醒源没配好，睡下去就"死"（WiFi 消失、按键无响应）。
   所以必须：

   ```sh
   # 屏蔽所有 sleep target（GNOME 的挂起请求会失败，但不影响远程桌面）
   for t in sleep suspend hibernate hybrid-sleep; do
       ln -sf /dev/null /etc/systemd/system/$t.target
   done
   # 再从 GNOME 侧关掉空闲休眠/息屏（root 会话）
   XDG_RUNTIME_DIR=/run/user/0 \
     gsettings set org.gnome.settings-daemon.plugins.power sleep-inactive-ac-timeout 0
   XDG_RUNTIME_DIR=/run/user/0 \
     gsettings set org.gnome.desktop.session idle-delay 0
   ```

## 连接方式

手机 IP 见 `SSH-ACCESS.md`（默认 DHCP `192.168.1.100`，MAC 固定 `dc:55:83:38:1e:19`）。

- Windows：`mstsc` → `192.168.1.100:3389` → 用户名/密码
- macOS：Microsoft Remote Desktop
- Linux：`remmina` / `xfreerdp /v:192.168.1.100 /u:<用户>`

凭据存在 `/var/lib/gnome-remote-desktop/.local/share/gnome-remote-desktop/credentials.ini`，
修改用 `grdctl --system rdp set-credentials <用户> <密码>`。

## 最终确认可用的配置（2026-11-01 02:20 实测连通）

系统级 RDP（remote login）+ 无头会话，**不要**改成 gdm 自动登录：

| 组件 | 状态 | 说明 |
|---|---|---|
| `gnome-remote-desktop.service` | enabled + active | `grdctl --system rdp enable` |
| 端口 | `*:3389` | |
| 凭据 | `maoist` / （用户自设） | `grdctl --system rdp set-credentials` |
| `gdm` | active，**不要自动登录** | 自动登录会打乱 remote login 流程 |
| sleep/suspend target | **masked** | 否则 GNOME 空闲 900 秒挂起 = 整机假死 |
| `runtime.conf` drop-in | **必须有** | 否则 NLA 认证报 `Could not find user in SAM database` |

### 踩过的三个坑（按顺序）

1. **TLS 私钥权限**：`tls.key` 必须能被 `gnome-remote-desktop` 用户读
   （`chown root:gnome-remote-desktop` + `chmod 640`），否则端口根本不监听。
2. **运行时目录**：服务没有 `XDG_RUNTIME_DIR`，建不出 `/rdp-sam-XXXXXX`
   → freerdp 报 `Could not find user in SAM database` → NLA 失败。
   修法：drop-in 里加 `RuntimeDirectory=gnome-remote-desktop` +
   `Environment=XDG_RUNTIME_DIR=/run/gnome-remote-desktop`。
3. **不能是 root**：`/etc/pam.d/gdm-password` 有 `pam_succeed_if.so user != root`。

### 验证命令

```sh
ss -tln | grep 3389
grdctl --system status
journalctl -u gnome-remote-desktop -n 30 --no-pager -o cat
loginctl list-sessions        # RDP 登录后会看到 maoist 的会话
```

