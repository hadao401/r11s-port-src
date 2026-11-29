# 系统层配置与脚本

把 `system/` 下的文件按相同路径复制进 rootfs 即可（Debian 13 / arm64）：

```bash
sudo cp -a system/etc/.   /etc/
sudo cp -a system/usr/.   /usr/
sudo systemctl daemon-reload
sudo systemctl enable --now r11s-wifi-watchdog.timer
```

## 内容说明

### systemd 单元（`etc/systemd/system/`）

| 单元 | 作用 |
|---|---|
| `r11s-wifi.service` | 开机拉起 WCN3990（modem MSS + ath10k），调用 `/usr/lib/r11s/r11s-wifi-up.sh` |
| `r11s-wifi-powersave.service` | WiFi 省电策略 |
| `r11s-wifi-watchdog.timer` | 每 2 分钟检查 wlan0 连接与扫描结果，异常时自动 `r11s-wifi-off` + `r11s-wifi-on` 自愈（避免重启手机） |
| `r11s-adsp.service` | ADSP 固件加载（音频 DSP） |
| `r11s-bl-bridge.service` | 屏幕背光桥接 |
| `r11s-gpu-freq.service` | GPU 频率策略（`/usr/local/bin/r11s-gpu-freq.sh`） |
| `r11s-gpu-fault-guard.service` | GPU 故障保护（检测挂死后重启相关服务） |

外加 `system.conf.d/watchdog.conf`（20 秒硬件看门狗）、`logind.conf.d/99-r11s.conf`。

### WiFi 脚本（`usr/lib/r11s/`）

| 脚本 | 作用 |
|---|---|
| `r11s-wifi-up.sh` | 完整 bring-up：rmtfs/tqftpserv 依赖、固件、MAC 派生 |
| `r11s-wifi-on/off/status/connect` | 手动开关/状态/连接 |
| `r11s-nm-native.sh` | 让 NetworkManager 接管 wlan0 |
| `wpa-setup.sh` / `udevup.sh` | wpa_supplicant 与 udev 辅助 |

> `rmtfs` / `tqftpserv` / `diag-router` / `wifi-mac` 为第三方程序（上游见各项目仓库），
> 未包含二进制。

### 其它

- `etc/modprobe.d/r11s-cpuclk.conf`、`etc/modules-load.d/r11s-*.conf`：调频模块加载
- `etc/sysctl.d/90-r11s-perf.conf`：性能调优
- `etc/udev/rules.d/60-r11s-io.rules`：设备节点权限
- `etc/environment`、`etc/gdm3/*`：桌面/显示相关环境
- `usr/local/bin/*`：亮度、会话重置、GPU 调频脚本
- `usr/local/sbin/r11s-wifi-watchdog.sh`：WiFi 自愈看门狗（timer 每 2 分钟触发；手动执行可立即自检）
- `debian/r11s-mutter-fix/`：mutter 补丁 deb 包的 maintainer 脚本（参考）
