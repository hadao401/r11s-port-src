# 系统层配置与脚本

把 `system/` 下的文件按相同路径复制进 rootfs 即可（Debian 13 / arm64）：

```bash
sudo cp -a system/etc/.   /etc/
sudo cp -a system/usr/.   /usr/
```

## 内容说明

### systemd 单元（`etc/systemd/system/`）

| 单元 | 作用 |
|---|---|
| `r11s-wifi.service` | 开机拉起 WCN3990（modem MSS + ath10k），调用 `/usr/lib/r11s/r11s-wifi-up.sh` |
| `r11s-wifi-powersave.service` | WiFi 省电策略 |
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
- `debian/r11s-mutter-fix/`：mutter 补丁 deb 包的 maintainer 脚本（参考）

### GPU 热重载（`usr/local/sbin/r11s-gpu-reload.sh`）

`r11s-gpu-fault-guard` 检测到 GPU fault 时会把 Adreno 固件挪到
`/var/lib/r11s/gpu-fault-guard/`，保证下一次启动用软件渲染。本脚本用于**不重启**
恢复硬件渲染：

```bash
sudo r11s-gpu-reload.sh          # 恢复固件 → 结束残留会话 → 触发 DRM 重试 → 重启 gdm
sudo r11s-gpu-reload.sh --hard   # 仍失败时 unbind/rebind adreno + msm_dpu
```

原理：`msm_drv.c` 的 `load_gpu()` 带指数退避重试，固件恢复后打开一次
`/dev/dri/card0` 即可让 `adreno_load_gpu()` 重新加载固件。默认会话用户为
`maoist`，可用 `R11S_GPU_USER=<user>` 覆盖。

