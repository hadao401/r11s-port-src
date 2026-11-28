# rootfs（userdata）内改动汇总

> 采集时间：2026-11-01 02:30，直接从设备上 `apt-mark` / `systemctl` / `ls` 抓的实际状态，
> 不是凭记忆写的。
>
> 分区位置：Debian 根分区 = userdata。
> Linux 下是 `/dev/mmcblk1p69`，TWRP 里是 `/dev/block/mmcblk0p69`（编号不同，别搞错）。
> 下面所有路径都是**在 Debian 系统内看到的路径**（TWRP 里要加 `/data` 前缀）。

---

## 0. 总览

| 类别 | 数量 | 说明 |
|---|---|---|
| apt 手工安装的包 | 见 §1 | WiFi 用户态 + SSH + 调试工具 |
| 新增 systemd 单元 | 7 | r11s-wifi、rmtfs、tqftpserv、boot-capture 等 |
| 新增 systemd 链接（启用） | 4 | 见 §3 |
| **mask 掉的单元** | 8 | 4 个 sleep target + 4 个无关服务 |
| 新增/修改的配置文件 | 10 | 见 §4 |
| 脚本 | 7 | `/usr/lib/r11s/*` + `/usr/local/bin/*` |
| 内核模块目录 | 4 套 | 见 §6 |
| 数据/日志文件 | 6 | 见 §7 |
| 用户 | 1（maoist） | §8 |

改动分两个阶段：
- **阶段 A（早期 WiFi 移植）**：apt 包、`/usr/lib/r11s/*`、r11s-wifi/rmtfs/tqftpserv 服务、NM 配置
- **阶段 B（2026-10-31 晚 ~ 11-01 凌晨）**：openssh-server、自编译内核模块、开机捕获、logind 补丁、sleep 屏蔽、GNOME 远程桌面

---

## 1. apt 手工安装的包（`apt-mark showmanual`）

基础系统自带的（systemd、coreutils、gnome 全家桶等）不列。**与本次移植/调试相关**的：

### 阶段 A：WiFi 用户态

```
network-manager  libnm0  wpasupplicant  iw  udev
libnl-3-200  libnl-genl-3-200  libnl-route-3-200
libndp0  libpsl5t64  libpcsclite1  libmm-glib0  libteamdctl0
libbluetooth3  libcurl3t64-gnutls  libnghttp2-14  libnghttp3-9  libngtcp2-16
libngtcp2-crypto-gnutls8  libssh2-1t64  librtmp1  libaudit1  libcap-ng0
```

### 阶段 B：接入 / 调试

```
openssh-server        # SSH 免 USB 访问
pamtester             # 验证 PAM 认证（排查 RDP 登录用）
```

### 删除过

```
rfkill                # 与 util-linux 2.41 的 libsmartcols1 版本冲突，apt 报 broken，已移除
```

> 基础镜像里已有的 GNOME 组件（`gnome`、`gnome-remote-desktop`、gdm3、cups、exim4、avahi）没动过。

---

## 2. 新增的 systemd 单元（`/etc/systemd/system/`）

| 文件 | 用途 | 来源 |
|---|---|---|
| `r11s-wifi.service` | WiFi 开机引导：加载模块 → 启 rmtfs/tqftpserv → ath10k 重绑 → 起 MSS → 等 wlan0 → 启 NM | 阶段 A |
| `r11s-wifi-powersave.service` | 关掉 wlan0 省电（WCN3990 在省电模式下收不到 auth response）| 阶段 A |
| `rmtfs.service` | `rmtfs -v -r -P`（modem 的远程文件系统服务，EFS 必需）| 阶段 A |
| `tqftpserv.service` | tqftpserv（给 modem 提供 `wlanmdsp.mbn`）| 阶段 A |
| `r11s-boot-capture.service` | 开机即把 cmdline / 定时器 / 看门狗 / pstore 快照 + `dmesg -w` 写入 `/root/boot-capture.log` | 阶段 B |
| `gnome-remote-desktop.service.d/runtime.conf` | 给 RDP 守护进程补 `RuntimeDirectory`，否则 SAM 建不出来 | 阶段 B |
| `logind.conf.d/99-r11s.conf` | 让 logind 忽略电源键（幽灵短按/长按会关机）| 阶段 B |

### `/etc/systemd/system/gnome-remote-desktop.service.d/runtime.conf`

```ini
[Service]
RuntimeDirectory=gnome-remote-desktop
RuntimeDirectoryMode=0700
Environment=XDG_RUNTIME_DIR=/run/gnome-remote-desktop
```

### `/etc/systemd/logind.conf.d/99-r11s.conf`

```ini
[Login]
HandlePowerKey=ignore
HandlePowerKeyLongPress=ignore
```

> ⚠️ 第一阶段版本里 `HandlePowerKeyLongPress=poweroff` 仍然生效过一次（长按导致干净关机）。
> 现在两个都是 ignore；关机请用 `ssh ... poweroff` 或长按到 PMIC 硬件复位。

---

## 3. systemd 启用/屏蔽状态

### 被启用（`multi-user.target.wants/` 里的链接）

```
adbd.service  NetworkManager.service  r11s-wifi.service  r11s-boot-capture.service
rmtfs.service  ssh.service  cron.service  cups.*  exim4.service
avahi-daemon.service  ModemManager.service  e2scrub_reap.service  wpa_supplicant.service
```

`graphical.target.wants/`：`gnome-remote-desktop.service`、`accounts-daemon`、`power-profiles-daemon`、`switcheroo-control`、`udisks2`

### ⚠️ 被 mask（`-> /dev/null`）——**这是防"15 分钟假死"的关键，别解开**

```
sleep.target  suspend.target  hibernate.target  hybrid-sleep.target
```

（另外还有基础镜像本来就 mask 的：`hwclock.service`、`saned.service`、`sudo.service`、`x11-common.service`）

> 原因：GNOME 的 `gsd-power` 默认「交流电空闲 900 秒 → 挂起」，
> 而这个移植的 `s2idle` 唤醒源没配好，睡下去就醒不过来 →
> 表现成整机静默、WiFi 消失、按键无响应。mask 掉这些 target 后，
> GNOME 的挂起请求会失败但不影响桌面。
> 验证：长测跑到 2150 秒（36 分钟）0 掉线。

### gdm

- `gdm.service` 一开始被我 mask 过，**后来已 unmask**（因为需要 GNOME 做远程桌面）
- `/etc/gdm3/daemon.conf` 已**还原成原始内容**（不要开 AutomaticLogin，会打乱
  gnome-remote-desktop 的 remote login 流程），原文件备份在 `daemon.conf.bak`

---

## 4. 配置文件

| 路径 | 内容/作用 |
|---|---|
| `/etc/default/r11s-wifi` | `R11S_WIFI_AUTOSTART=1`（改成 0 则不自动开 WiFi） |
| `/etc/modules-load.d/r11s-wifi.conf` | `qcom_pd_mapper` + `r11s-sharedmem`（新版模块名，7.2.3 用） |
| `/etc/NetworkManager/conf.d/99-r11s-wifi.conf` | `wifi.scan-rand-mac-address=no`、`wifi.powersave=2`、`cloned-mac-address=preserve` |
| `/etc/systemd/logind.conf.d/99-r11s.conf` | 见 §2 |
| `/etc/systemd/system/gnome-remote-desktop.service.d/runtime.conf` | 见 §2 |
| `/etc/gnome-remote-desktop/grd.conf` | `[RDP] tls-cert=… tls-key=… enabled=true` |
| `/etc/gnome-remote-desktop/tls.{crt,key}` | RDP 自签证书（key 需 `root:gnome-remote-desktop 640`） |
| `/etc/gnome-remote-desktop/tls-user.{crt,key}` | 给 maoist 用户用的副本（`maoist:maoist`，key 600） |
| `/etc/gdm3/daemon.conf` | 已还原原始；`.bak` 是备份 |
| `/lib/systemd/system/wpa_supplicant.service` 等 | 未改 |
| `/home/maoist/.config/monitors.xml` | **面板 180° 倒装**：`<rotation>upside_down</rotation>`（详见 `KERNEL-BUILD-723.md` §11） |
| `/var/lib/gdm3/.config/monitors.xml` | 同上，给登录界面（用户 `Debian-gdm`）用；缺这份会在 greeter↔桌面之间来回翻转 |
| `/etc/environment` | **已删除**（曾放 `FD_MESA_DEBUG=noubwc,notile` 之类的 GPU 调试项，软件渲染不需要） |
| masked units | `sleep/suspend/hibernate/hybrid-sleep.target → /dev/null`（SDM660 mainline 本身没有 suspend 支持，mask 是正解） |
| `/lib/firmware/qcom/a530_pm4.fw`、`a530_pfp.fw`、`a512_zap.{mdt,b00,b01,b02,elf}` | **Adreno 512 固件（2026-11-06 重新装回）**，配合带 a5xx 补丁的内核走 GPU 合成；挪走即回软件渲染 |
| `/etc/systemd/system/r11s-gpu-fault-guard.service` + `/usr/lib/r11s/gpu-fault-guard.sh` | GPU 保险丝：盯 `dmesg` 的 `gpu fault / hangcheck / drain ringbuffer / opcode error`，命中就停 gdm 并把 A512 固件挪到 `/var/lib/r11s/gpu-fault-guard/`（防止 hang/重启循环）；日志 `/var/log/r11s-gpu-guard.log` |
| `/etc/dconf/db/local.d/50-r11s-background` + `/etc/dconf/profile/{user,gdm}` | **壁纸只能纯色**：`picture-uri=''`、`primary-color='#1e1e24'`、`shading solid`，对所有用户（含 greeter）生效。原因见 `KERNEL-BUILD-723.md` §14.1 |
| dconf（maoist）`idle-delay=0`、`sleep-inactive-{ac,battery}-type=nothing` | 测试/演示时不自动熄屏（配合 §2 的 masked sleep targets） |

---

## 5. 脚本

### `/usr/lib/r11s/`（阶段 A，`deploy.sh` 部署）

| 脚本 | 作用 |
|---|---|
| `r11s-wifi-up.sh` | **WiFi 引导主脚本**：自动启动开关、partlabel 别名、固件链接、modprobe、rmtfs/tqftpserv、diag-router、ath10k 重绑、起 MSS、等 wlan0、启 NM |
| `r11s-wifi-on` / `r11s-wifi-off` | 手动开关 |
| `r11s-wifi-status` | 状态查看 |
| `r11s-wifi-connect` | 连网 |
| `rmtfs` / `tqftpserv` | 两个用户态守护进程二进制 |
| `diag-router` | modem diag 服务（不跑它 modem diag 任务会饿死） |
| `r11s-nm-native.sh` | NM 原生配置辅助脚本 |
| `wifi-mac` | MAC 相关（现在不写 MAC，只报告） |
| `udevup.sh`、`wpa-setup.sh`、`Init` | 辅助脚本 |
| `r11s_sharedmem.ko` | 旧版共享内存模块（7.0.14 用） |

### `/usr/local/bin/`

| 脚本 | 作用 |
|---|---|
| `r11s-boot-capture.sh` | 开机快照 + 全程 `dmesg -w` → `/root/boot-capture.log` |

---

## 6. `/lib/modules/`（四套并存）

| 目录 | 来源 | 给谁用 |
|---|---|---|
| `7.2.3-sdm660-Nan5heng` | **自编译**（GCC 14.2） | 当前内核（`selfbuilt-723-boot.img`） |
| `7.2.3-sdm660-Nan5heng+` | 作者原版（GCC 16.1，带 `+`） | `hybrid-723-boot.img`（作者内核） |
| `7.0.14-sdm660+` | 原 7.0.14 树 | 出厂内核（WiFi 不可用） |
| `7.0.14-sdm660+.tar.gz` | 上述的压缩备份 | — |

> 关键：`CONFIG_MODVERSIONS` 未开，但 **vermagic 必须完全一致**。
> 换内核就要换对应版本目录，否则 `modprobe` 报 "version magic … should be"。

---

## 7. `/root/` 下的数据

| 文件 | 大小 | 说明 |
|---|---|---|
| `boot-backup/cur-boot-part.img` | 64 MB | 最初的 7.0.14 出厂 boot 分区（最终回滚） |
| `boot-backup/hybrid-723-boot.img` | 14.5 MB | 作者原版 7.2.3 + 本机 ramdisk |
| `boot-backup/selfbuilt-723-boot.img` | 14.4 MB | 自编译内核（验证可用那版） |
| `boot-capture.log` | 动态 | 开机快照 + 全程内核日志（排障主力） |
| `phone-monitor.sh` / `phone-monitor.log` | — | 5 秒粒度的状态记录（阶段 B 加的） |
| `phone-dmesg.log` | — | `dmesg -w` 全程记录 |

### 其它占空间的东西

- `/var/log/journal/` = **967 MB**（journal 持久化，含所有历史启动记录；
  `journalctl -D` 在宿主机上能直接读，很值钱。嫌大可以 `journalctl --vacuum-size=100M`）
- `/var/lib/gnome-remote-desktop/` = 40 KB（RDP 凭据 + 配置）
- `/refroot.raw` = **2.0 GB**（参考系统 btrfs rootfs，目前用不到，删了能省 2 GB）
- 根分区 46 G 用了 9.6 G（22%），空间不紧张

---

## 8. 用户

| 用户 | uid | 说明 |
|---|---|---|
| `maoist` | 1000 | 你自己建的，密码你自己设；RDP 用它登录（**不能用 root**，见下） |

- `gnome-remote-desktop`（uid 987）是系统服务用户，装包时建的
- `Debian-gdm`（uid 110）是 gdm 的 greeter 用户

> ⚠️ RDP 不能是 root：`/etc/pam.d/gdm-password` 里有
> `pam_succeed_if.so user != root`，root 永远起不了图形会话。

---

## 9. 回滚清单（按需）

```sh
# 只回滚远程桌面
grdctl --system rdp disable && systemctl disable --now gnome-remote-desktop
rm -rf /etc/gnome-remote-desktop /etc/systemd/system/gnome-remote-desktop.service.d

# 只回滚 SSH
systemctl disable --now ssh && apt-get remove -y openssh-server

# 只回滚电源键补丁
rm /etc/systemd/logind.conf.d/99-r11s.conf && systemctl restart systemd-logind

# ⚠️ 千万不要做：解开 sleep 屏蔽（会立刻回到"15 分钟假死"）
# systemctl unmask sleep.target suspend.target hibernate.target hybrid-sleep.target

# 回滚内核（boot 分区）
dd if=/root/boot-backup/selfbuilt-723-boot.img of=/dev/block/bootdevice/by-name/boot bs=1M conv=fsync
# 本机是 Debian，分区名要用 /dev/mmcblk1p21；TWRP 里是 /dev/block/bootdevice/by-name/boot
```

---

## 10. 附：本次调查中确认的"看起来有坑但其实不用动"的项

| 项 | 结论 |
|---|---|
| `/var/log/pstore` 空 | 正常（ramoops 注册在 `b0000000`，没有 panic 就为空） |
| `ramoops@a0000000` probe `-EBUSY` | 重复注册，第一个已成功，不影响 |
| `a530_pm4.fw` 加载失败 | GPU 固件缺失 → GNOME 走软件渲染（llvmpipe）也能跑，屏幕本身是另一个问题 |
| `bq27541` 电量计读数乱码 | 驱动没移植好；**真实电量要用 TWRP（厂商内核）或 fastboot `getvar battery-voltage` 看** |
| `pm660_fg` 被 disable | 上游 DTS 就是这么写的，不是我们改的 |
| `systemd-tmpfiles-clean.timer` 900 秒 | 只是巧合，和"15 分钟假死"无关 |

---

## 11. 软件渲染性能档（2026-11-06）

GPU 撤回之后（见 `KERNEL-BUILD-723.md` §15），桌面跑在 llvmpipe 上。实测先把瓶颈量出来：

| 测量 | 数字 | 结论 |
|---|---|---|
| 全屏客户端合成（glxgears 1070×2150） | ~5.6 ms CPU/帧 | 合成器**不是**瓶颈 |
| 光标移动 400 次 | 90 ms CPU 总计 | 硬件光标平面正常工作 |
| 空闲时 gnome-shell | ~0%（12 线程里只有 llvmpipe-0..7 偶尔动） | 没有空转重绘 |
| GNOME Shell 打开/关闭概览 3 次 | ~1.0 s CPU | 可接受 |

所以优化方向不是改合成器，而是**砍后台噪声 + 降低每帧光栅化成本**。
`/usr/lib/r11s/r11s-swrender-tune.sh apply|revert|status` 一次性落地：

| 项 | 内容 |
|---|---|
| 关掉无用服务 | `bluetooth`（本机无 BT 固件）、`cups`/`cups-browsed`、`exim4`、`fwupd`(+refresh.timer)、`packagekit`、`switcheroo-control` |
| 精简会话自启 | `/etc/xdg/autostart/` 里给 `localsearch-3`（文件索引器）、`org.gnome.Evolution-alarm-notify`、`org.gnome.Software`、`orca-autostart`、`geoclue-demo-agent` 加 `Hidden=true` |
| llvmpipe 默认 | `/etc/environment`：`LP_NUM_THREADS=8`、`GALLIUM_DRIVER=llvmpipe` |
| **GTK4 渲染器** | `/etc/environment`：`GSK_RENDERER=cairo` —— 实测 gnome-calculator 冷启动 CPU **3880 ms → 2050 ms**（ngl/llvmpipe → cairo），约减半 |
| GNOME 设置 | `enable-animations=false`、`enable-hot-corners=false`（dconf 系统默认 + 每个真人用户） |
| zram | `zram-tools`，`ALGO=lz4`、`PERCENT=50`（3.6 GB 内存 → 1.8 GB 压缩交换） |

基准脚本：`wifi-port/tools/bench-swrender.sh`（拷到手机 `/home/maoist/bench_all.sh` 后以 maoist 运行），
输出空闲 CPU、三种尺寸的 glxgears FPS + 合成 CPU、光标开销、GTK4 启动 CPU、内存。

注意：`/etc/environment` 的改动**需要重新登录**（或重启）才生效。

### 11.1 改前/改后实测（2026-11-06 02:45，同一套 `tools/bench-swrender.sh`）

| 指标 | 改前 | 改后 | 说明 |
|---|---|---|---|
| gnome-calculator 冷启动 CPU（ngl/llvmpipe） | 3880 ms | — | 对照基准 |
| gnome-calculator 冷启动 CPU（**cairo**） | 2050 ms | **1870 ms** | `GSK_RENDERER=cairo` 稳定省 ~48% |
| glxgears 500×900 | 132 FPS / shell 14% | 123 FPS / shell 少量 | 客户端受限 |
| glxgears 900×1700 | 62 FPS / shell **1%** | 58 FPS / shell **130 ms/7 s** | 大小窗口走 unredirect（direct scanout），合成几乎免费 |
| glxgears 1070×2150（全屏） | 50 FPS / shell 28% | 49 FPS / shell **~5 ms/帧** | 合成器天花板：2.3 MP ≈ 5–6 ms CPU/帧 |
| 内存占用 | 1410 MB | **1107 MB** | 关索引器/软件中心等 |
| 空闲 gnome-shell | ~0% | ~0–3%（开着“设置”面板时常驻重绘会到 30%+） | |

顺带验证了壁纸那条路：**切换壁纸的瞬间** shell 会飙到 55%（XML）/135%（JPG）/515%（1080×2160 PNG），
因为要重建背景缓存；**稳定后回到 0–1%**，即壁纸本身不拖累日常使用
（想要再省几毫秒可以换纯色，代价是背景没有图）。

### 11.2 剩下的硬限制（不是配置能解决的）

- **没有 cpufreq**：SDM660 mainline 这套树没有 CPU 调频驱动，频率锁死；
  wiki 的 SoC 状态里 CPU 也只是 `P`。
- **1080×2160 @ scale 2 = 2.3 MP/帧**，llvmpipe 全屏合成 5–6 ms 是硬成本，
  即理论上限 ~160 fps 的纯合成本领，但应用自己画的内容还要叠加。
- GNOME Shell 的概览/窗口动画本身就是全屏重绘，软件渲染下能到 30–50 fps 已经接近极限。

### 11.3 手机上为此安装的调试/基准工具（可随时删）

`mesa-utils`（glxinfo/glxgears）、`xdotool`（光标/输入脚本化）、`gnome-screenshot`（截图取证）、
`zram-tools`（压缩交换，保留）。

### 11.5 GPU 取证脚本（为了下次别再靠推断）

`wifi-port/tools/gpu-diag.sh`（root 运行，走 USB adb）一次收齐当时**漏掉**的东西：
adreno debugfs（`state`/`hangcheck_period_ms`/`fault_count`/`fault_info`/`mm`）、DRM 主控与
CRTC/plane 的 fb、**真实 EGL/GL renderer 字符串**（`glxinfo -B`）、devfreq、`/proc/interrupts`
里的 adreno/SMMU 行、SMMU context fault、GPU devcoredump、完整内核 + gnome-shell + gdm 日志、
以及三张截图（mutter 截图接口偶尔返回 14074 字节纯黑图，多拍几张）。

配套观察：**软件渲染下也会打印**
`libEGL warning: egl: failed to create dri2 screen` → `Created gbm renderer for '/dev/dri/card0'`
→ `GPU /dev/dri/card0 selected primary`，这几行**无法区分 GPU 还是 llvmpipe**，
所以 2026-11-06 那次"GPU 在用"只是根据 devfreq 活动和窗口能渲染的推断，不是直接读数。
软件模式的 `glxinfo -B` 基线是 `llvmpipe (LLVM 19.1.7, 128 bits) / Mesa 25.0.7`。

### 11.4 GTK 渲染器事实（2026-11-06 晚核对）

- 本机 `libgtk-4-1` = **4.18.6+ds-2**
- `strings libgtk-4.so.1 | grep -xE 'ngl|gl|vulkan|cairo'` 只返回 **cairo / vulkan**
  → 旧的 `gl` 渲染器在 GTK 4.17/4.18 已被上游删除（"The old GL renderer has been removed"，
  <https://blog.gtk.org/2025/02/01/whats-new-in-gtk-winter-2025-edition/>，MR !8127），
  所以 `GSK_RENDERER=gl` 在这套系统上**不是可选项**，能选的只有 ngl（默认）/ vulkan / cairo。
- pmOS 官方对 Adreno A305/A306/A330/A506、PineTab 这类"怪驱动"设备也放弃旧渲染器，
  统一降到 cairo 软件渲染（pmaports 4a7588d0，MR 6178）——与本机用的 `GSK_RENDERER=cairo` 一致。
- 注意分清三层：应用绘制（GTK/GSK）≠ 桌面合成（mutter/Clutter+Cogl）≠ 内核 DRM/DSI。
  我们 GPU 那轮的"黑壁纸"出在 mutter 的背景路径，换 GTK 渲染器影响不到它；
  a5xx 的 GPU hang 是内核驱动问题（已由 §13 的 5 个补丁修掉）。

## 2026-11-10 晚：GPU 合成渲染修复 + GPU 频率策略

1. **mutter/clutter 补丁**（修复 GPU 模式下窗口不渲染/旧帧）：
   - 现在以 **deb 包**安装：`r11s-mutter-fix`（只替换 `mutter-16/libmutter-clutter-16.so.0.0.0`，
     用 `dpkg-divert` 接管，apt 升级 mutter 不会覆盖；`Depends` 钉在 mutter 48.7 上）
   - 安装：`dpkg -i wifi-port/release/r11s-mutter-fix_1.2_arm64.deb`；卸载：`dpkg -r r11s-mutter-fix`
   - 1.2 起实现改为"每个 actor 每帧发出一次 1 像素的不可见绘制"（比 1.1 的包围盒轮廓便宜得多，
     机制见 `KERNEL-BUILD-723.md` §21.9）
   - 补丁源码与重建步骤：`wifi-port/patches/mutter-48.7-invisible-outline/` + `KERNEL-BUILD-723.md` §21.6/§21.8
   - 备份：补丁版 `/root/r11s-mutter-fix/`、原版 `/root/mutter-libs-backup/`
2. **GPU 频率下限 370MHz**（`simple_ondemand` 不会自动升频，故抬 `min_freq`）：
   `/usr/local/bin/r11s-gpu-freq.sh` + `r11s-gpu-freq.service`（已 enable，`deploy/` 有副本）。
   想要更流畅可把下限调到 465/588MHz；想更省电可降到 266MHz 或直接
   `systemctl disable --now r11s-gpu-freq`（回到 19.2MHz，会明显卡）。

## 2026-11-11 00:40：图标显示为空白的修复（KDE 残留偏好）

**现象**：部分 GNOME 应用的图标显示为空白/占位方框。

**根因**：会话的图标主题是 **`breeze`**（之前装过 KDE，卸载后设置残留），而 breeze 的图标集不完整
（570 个图标，缺 `folder`、`edit-copy`、`go-previous`、`view-refresh` 等常见名）→ GTK 找不到就画占位框。

**修复**（都是用户级 dconf/配置文件）：

```sh
gsettings set org.gnome.desktop.interface icon-theme 'Adwaita'
gsettings set org.gnome.desktop.interface cursor-theme 'Adwaita'
# ~/.config/gtk-3.0/settings.ini：gtk-icon-theme-name / gtk-theme-name / gtk-cursor-theme-name → Adwaita
# ~/.config/xsettingsd/xsettingsd.conf：Net/ThemeName、Net/IconThemeName → Adwaita，SoundTheme → freedesktop
# KDE 残留（kdedefaults/、kconf_updaterc、gtk-3.0/colors.css）移到 ~/.config/.kde-leftovers/
```

验证：GTK 图标主题可用图标数 570 → **1170**；`gtk-update-icon-cache -f` 重建了 Adwaita/hicolor 缓存。

> 新版 `adwaita-icon-theme 48.1` 只提供 symbolic + scalable，**没有**旧式全彩名（`edit-copy`、
> `document-open` 等），这类查询返回缺失属正常现象，只影响仍在用旧名字的应用。

## 2026-11-11 00:45：应用启动慢的测量结论

- `gnome-calculator` / `nautilus`（GTK4）首帧约 **3.3 s**，其中客户端自身 CPU 约 3–4 s；
  `es2gears`（EGL）只需 0.9 s。
- 用依赖链基准测出 CPU **大小核都锁在 ~1.1 GHz**（Kryo 260 大核本应 2.2 GHz）——
  与 §"没有 cpufreq" 的既有记录一致，这是启动慢的主因。
- 环境变量对照（首帧耗时）：默认 3292 ms；`GSK_RENDERER=cairo` 2435 ms；
  `GTK_A11Y=none` 3198 ms；两者同时 2317 ms。
