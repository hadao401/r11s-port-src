# OPPO R11s — Debian 13 (trixie) arm64 发布包（2026-11-22）

把一台 OPPO R11s（OPPO_17011 / SDM660 / 6+128G）刷成可日常使用的 Debian 13：
屏幕、触摸、扬声器、WiFi、GPU 加速、CPU 自适应调频、远程桌面全部可用。
基于社区 sdm660 mainline 移植 + 自编译 7.2.3 内核。

> ⚠️ 会**清空 userdata 分区**（全部数据）。刷机前请自行备份。
> ⚠️ 需要**已解锁 bootloader**，且能进入 fastboot。

---

## 1. 包里有什么

| 文件 | 大小 | 说明 |
|---|---|---|
| `r11s-rootfs-1122.tar.gz` | ~5 GB | 完整 rootfs（压缩包，在手机端解压） |
| `boot.img` | 15 MB | boot 分区镜像（自编译 7.2.3 内核 + DTB + initramfs） |
| `twrp-recovery.img` | 64 MB | TWRP，安装时临时刷进 boot 分区 |
| `flash.py` | 12 KB | **刷写工具（Windows / Linux / macOS 通用）** |
| `r11s-mutter-fix_1.2_arm64.deb` | 327 KB | mutter 补丁（已装进 rootfs，此处留档） |
| `SHA256SUMS` | — | 校验和 |

---

## 2. 准备

**手机**：关机 → 按住「音量下 + 电源」→ 插上 USB（进入 fastboot）。

**电脑**：

| 系统 | 要装的东西 |
|---|---|
| Windows | ① [Python 3](https://www.python.org/downloads/)（安装时勾选 Add to PATH）<br>② [Android Platform-Tools](https://developer.android.com/studio/releases/platform-tools)（解压后把 `adb.exe` / `fastboot.exe` 放到本包目录，或加进 PATH） |
| Linux | `sudo apt install android-tools-adb android-tools-fastboot python3` |
| macOS | `brew install android-platform-tools`（python3 自带） |

---

## 3. 刷机

```bash
cd r11s-release
python flash.py
```

脚本会：刷 TWRP → 进 TWRP → 格式化 userdata → 上传并解压 rootfs → 写回 boot.img → 重启。

可选参数：

```bash
python flash.py --verify       # 刷之前校验 SHA256（建议首次使用）
python flash.py --yes          # 不再二次确认
python flash.py --skip-wipe    # 不格式化（覆盖安装，可能残留旧文件，一般别用）
python flash.py --list         # 只查看当前 adb / fastboot 设备
```

首次启动约 **60~90 秒**。

---

## 4. 默认凭据

| 账号 | 密码 | 说明 |
|---|---|---|
| `r11s` | `123456` | 普通用户，在 `sudo` 组 |
| `root` | `123456` | SSH 允许 root 密码登录 |

**装完请立刻改**：

```bash
passwd r11s
passwd root
grdctl --system rdp set-credentials r11s '<新密码>'   # 远程桌面密码是单独一份
```

---

## 5. 第一次进系统要做的

```bash
# 1) 找 IP：路由器 DHCP 列表里按 MAC 前缀 dc:55:83 找
#    （MAC 由设备序列号派生，重启不变）

# 2) SSH
ssh r11s@<IP>

# 3) 连 WiFi（全新包里没有 WiFi 配置，必须手动连一次）
sudo nmcli device wifi connect "<SSID>" password "<密码>"

# 4) 远程桌面：客户端连 <IP>:3389，用户名 r11s，密码同上
```

> 刚开机 `apt` 若报 `not live until ...`，是因为 RTC 不可用、时间靠 NTP 校准，
> 等几秒或手动 `sudo date -s "<当前时间>"`。

---

## 6. 能用的 / 不能用的

| 功能 | 状态 | 备注 |
|---|---|---|
| 屏幕（1080x2160 cmd-mode 面板） | ✅ | 面板驱动 + DPU 已适配 |
| 触摸（Synaptics s3508，rmi4） | ✅ | 多点触控 / 手势正常 |
| WiFi（WCN3990） | ✅ | modem / TQFTP / RMTFS 开机自启；偶发固件崩溃见 §7 |
| 扬声器 | ✅ | `oppo-r11s` 声卡 |
| 耳机（AK4376） | ⚠️ | probe 有告警，尚未完整验证 |
| GPU（Adreno 512，freedreno） | ✅ | 桌面走 GPU 渲染（`FD_MESA_DEBUG=noblit`）|
| CPU 自适应调频 | ✅ | 307 MHz ↔ 2208/1843 MHz，采样 20ms；空闲自动降频 |
| 电量显示 | ✅ | bq27441 电量计 |
| 硬件看门狗 | ✅ | 系统挂死 20 秒自动重启 |
| 远程桌面（RDP，GNOME 会话） | ✅ | 可 GPU 渲染 |
| USB 网络 / SSH | ✅ | 自带 dropbear/openssh（视镜像）|
| 蓝牙 | ❌ | 缺 `qca/crbtfw21.tlv` 固件 |
| 相机 | ❌ | 已移植驱动/DT/CSIPHY，但传感器模组在 I2C 上始终不应答（判定为硬件层问题）|
| 移动网络 / 电话 | ❌ | 未移植 |

---

## 7. 四条必须知道的

1. **不要 unmask sleep/suspend target**
   ```bash
   systemctl is-enabled sleep.target suspend.target    # 应为 masked
   ```
   原因：GNOME 的 `gsd-power` 默认「交流电空闲 900 秒 → 挂起」，而本移植的
   `s2idle` 唤醒源不完整，睡下去会"假死"（WiFi 消失、按键无响应）。

2. **硬件看门狗 20 秒**
   `/etc/systemd/system.conf.d/watchdog.conf`。系统硬锁死 → 20 秒后自动重启。
   不想要：删掉该文件后 `systemctl daemon-reexec`。

3. **TWRP 只能刷在 boot 分区**
   这台机器的 bootloader 有启动回退机制，刷到 recovery 分区不生效。刷机脚本已按此处理。

4. **WiFi 固件偶发崩溃的自救**
   若 `wlan0` 掉线、扫描失败（`-108`）：
   ```bash
   sudo nmcli radio wifi off
   sudo sh -c 'echo stop  > /sys/class/remoteproc/remoteproc0/state'
   sudo sh -c 'echo start > /sys/class/remoteproc/remoteproc0/state'
   sudo nmcli radio wifi on && sudo nmcli con up <SSID>
   ```

---

## 8. 包里剔除了什么

基于一台实际调试完成的机器打包，已剔除全部个人信息与设备秘密：

- `/home/maoist` 下的个人文件（图片 / 视频 / 文档 / 下载 / 音乐）、旧 rootfs 备份
- WiFi 连接配置（含 PSK）
- SSH 主机密钥、调试者公钥
- RDP 私钥与凭据
- machine-id、systemd journal、shell 历史、apt 缓存
- 调试用的测试脚本与临时文件（`/tmp`、`/data/local/tmp`）

首次启动会自动生成：SSH 主机密钥、RDP TLS 证书、RDP 凭据（`r11s` / `123456`）。

---

## 9. 手动安装（脚本跑不通时）

```bash
# 1) 刷 TWRP 并进入
fastboot flash boot twrp-recovery.img
fastboot reboot
adb wait-for-device

# 2) 格式化并挂载 userdata
adb shell 'mke2fs -t ext4 -F -L userdata /dev/block/bootdevice/by-name/userdata'
adb shell 'mountpoint -q /data || mount -t ext4 /dev/block/bootdevice/by-name/userdata /data'

# 3) 上传并解包 rootfs
adb push r11s-rootfs-1122.tar.gz /data/rootfs.tar.gz
adb shell 'cd /data && gzip -dc rootfs.tar.gz | tar -xpf - && rm -f rootfs.tar.gz && sync'

# 4) 写回 boot 并重启
adb push boot.img /tmp/boot.img
adb shell 'dd if=/tmp/boot.img of=/dev/block/bootdevice/by-name/boot bs=1M conv=fsync; sync'
adb reboot
```

---

## 10. 回滚

刷机前请自行备份原机 boot 分区与 userdata。本包不含原厂固件；
恢复原厂系统请用 OPPO 官方工具或你自己备份的镜像。
