# 稳定性调查：WiFi 崩溃 / 15 分钟掉线 / 刷机后起不来

记录时间：2026-10-31 21:00 → 21:55

## 1. 观察到的三次「掉线」

| # | 时间 | uptime | WiFi 状态 | 崩溃计数 | 结束方式 |
|---|---|---|---|---|---|
| 1 | 20:51:49 | 918 s | connected（信号 -61） | 0 | 掉网 + 掉 USB，手机离线 |
| 2 | 20:53→21:02 | 932 s（上一次） | 同上 | 0 | 同上 |
| 3 | 21:03:45 | 132 s | connected → 无 | 未及采样 | 用户手动重启（**不是崩溃**） |

结论：前两次都卡在 **15 分 20 秒** 左右、且最后一次采样时崩溃计数仍为 0、WiFi 还连着。
所以不是「先崩 WLFW 再掉线」，而是整机被直接带走。

## 2. 21:01 那次开机里发生了什么（关键证据）

`wifi-port/crash-211443/dmesg.txt`：

```
[566.6] ath10k_snoc 18800000.wifi: firmware crashed!
[566.7] qcom-q6v5-mss 4080000.remoteproc: port failed halt
[566.7] remoteproc remoteproc0: stopped remote processor 4080000.remoteproc
[568.3] remoteproc remoteproc0: remote processor 4080000.remoteproc is now up
[568.3] r11s-sharedmem: WLAN PD msm/modem/wlan_pd state 0x7fffffff
[589.2] qcom-q6v5-mss: fatal error received:
        err_qdi.c:459:EX:wlan_process:1:WLAN RT:1079:PC=b00c56a0
[589.2] remoteproc remoteproc0: handling crash #95 in 4080000.remoteproc
...（每 ~5 秒一轮）
```

要点：

- **modem 崩了 95 次**（`handling crash #95`），每次 `q6v5` 把整个 MSS 停掉重启（~5 s）。
  这和之前 `PC=b00c56a0` 的断言是同一个（RT 号不同：1075/1079/10xx/2077）。
- WiFi 因此一直起不来（`wlan0: disconnected`），但**系统没死**。
- `qrtr` 名字服务器刷屏：`net/qrtr/ns.c:518 failed to send del client cmd`
  + `ns.c:748 failed while handling packet from 0:-2`（modem 每次重启都会这样）。

## 3. 供电 / 充电这条线（重要，但未定论）

- `fastboot getvar battery-voltage` = **4059 mV → 4023 mV**，`battery-soc-ok: yes`
  → **电池不是空的**，之前「没电关机」的判断是错的。
- `pm660-charger`：`status=Charging`，`current_now=442 mA`，`usbin_v=4.88 V`。
- 但 **输入限流只有 475 mA**，而充电头是 5 V/2.4 A、`usb_type` 也已经识别成 `[DCP]`。
- 根因（已定位到代码）：`drivers/power/supply/qcom_smbx.c` 的初始化表里

  ```c
  { .addr = USBIN_ICL_OPTIONS, .mask = USB51_MODE_BIT | USBIN_MODE_CHG_BIT,
    .val = USB51_MODE_BIT },     /* USB 5.1 模式 = 硬顶 500 mA */
  ```

  置了 `USB51_MODE_BIT`，硬件就无视 `USBIN_CURRENT_LIMIT_CFG`（1.5 A）而锁 500 mA。
  驱动里定义了 `ICL_OVERRIDE_AFTER_APSD_BIT`（`USBIN_LOAD_CFG` bit4）**却从没用过**。
- 另外 DTS 里 `&pm660_fg { status = "disabled" }`，真正报数的是 `bq27541`，
  它的驱动没移植好（`voltage_now=1.6 V`、`temp=-22 ℃`、`capacity=1563` 全是垃圾值），
  所以**不能靠 sysfs 判断电量**，只能用 fastboot 的 `battery-voltage`。

### 已打的补丁（`selfbuilt-723-icl-boot.img`）

`smb_relax_usb51_limit()`：APSD 认出 CDP/DCP 之后清掉 `USB51_MODE` 并置
`ICL_OVERRIDE_AFTER_APSD_BIT`，让 DTS 的 1.5 A 生效。启动早期仍保守 500 mA。

```c
static int smb_relax_usb51_limit(struct smb_chip *chip)
{
	regmap_update_bits(chip->regmap, chip->base + USBIN_ICL_OPTIONS, USB51_MODE_BIT, 0);
	return regmap_update_bits(chip->regmap, chip->base + USBIN_LOAD_CFG,
				  ICL_OVERRIDE_AFTER_APSD_BIT, ICL_OVERRIDE_AFTER_APSD_BIT);
}
/* 在 smb_status_change_work() 的 CDP / DCP 分支里调用 */
```

备份：`/tmp/qcom_smbx.c.orig`（宿主侧）。**未验证**——刷进去后设备就没再启动成功过。

## 4. 新问题：21:20 之后设备再也启动不起来

现象（**与刷机无关，最初发生在刷任何东西之前**）：

- fastboot 模式下正常枚举（`18d1:d00d`、`05c6...`），`battery-voltage` 可读。
- 一旦 `fastboot reboot` 让它正常启动 → **USB 上完全没有任何设备**（连 `lsusb` 都没有），
  手机也不再回 fastboot，静默。
- 换成「救援镜像」（initramfs 一启动就无条件拉起 USB ACM 控制台 `18d1:d004`，
  完全不碰根分区）**也一样没有任何枚举** → 说明内核在 USB 初始化之前就停了，
  或者根本没跑起来（不是根分区挂载问题）。

### 两个待区分的嫌疑

- **A. 内核早期 panic/卡死**（`panic=10` 会重启 → 无限重启，USB 永不出现在可见窗口里）
- **B. 手机一启动就掉电**（电池静置 4.02 V，但负载一上就塌）

### 21:20 前后我动过的东西（排除法用）

```
sed -i s/R11S_WIFI_AUTOSTART=1/=0/ /etc/default/r11s-wifi
systemctl stop r11s-wifi NetworkManager wpa_supplicant
ip link set wlan0 down
echo stop > /sys/class/remoteproc/remoteproc0/state     ← 这几条里唯一碰硬件状态的一条
```

都不该跨重启生效；`AUTOSTART=0` 只影响 WiFi 是否自启动。

## 5. 可用的镜像（宿主机 `wifi-port/`）

| 文件 | md5 | 说明 |
|---|---|---|
| `selfbuilt-723-boot.img` | `95038215c01fefd6b354f9f9d2bc58bb` | **21:02 实测能启动、WiFi 正常**（无补丁） |
| `selfbuilt-723-icl-boot.img` | `c98ab69da04d9a2f8e27582e4d910822` | 充电限流补丁版（未验证） |
| `rescue-723-boot.img` | `2b2cbb36b0e1f53c662bd7d2cabfcde2` | 救援：不挂根分区，只拉 USB ACM 控制台 |
| `cur-boot-part.img` | `b533e1a7686944c7348ce32eecdda67b` | 最初的 7.0.14 出厂 boot 分区（最终回退） |
| `hybrid-723-boot.img` | `23619b4c07815c239aabb94bf45aee01` | 作者原版 7.2.3 + 本机 ramdisk |

打包工具：`pack_boot.py`（保留参考镜像的 ramdisk）、`pack_boot2.py`（自定义 ramdisk）、
`rescue` 用的 initramfs 源码在 `/tmp/rescue/`（`init` + `busybox`）。

## 5.5 TWRP 实测结果（22:10，关键突破）

把 `recovery.img`（TWRP，64 MB，含 4.4 内核 + 353 KB DTB `qcom,sdm660-mtp`）
刷进 **boot 分区**后：

```
[22:11:22] adb devices → 38aaca62  unauthorized
（用户在 TWRP 屏幕上点了 Allow 之后）
[22:12:33] adb devices → 38aaca62  recovery    ← 完全可用
```

**结论：eMMC、bootloader、供电、面板/触摸全都正常**——因为 TWRP 不但起来了，
**屏幕还亮了**（用户在实体机上确认）。所以问题只在「我们自己那套 Linux 引导」。

在 TWRP 里拿到的信息：

| 项 | 值 |
|---|---|
| by-name | `userdata` → `/dev/block/mmcblk0p69`，`boot` → `mmcblk0p21`，`recovery` 独立存在 |
| userdata 挂载 | ext4 **挂载成功**（rw,seclabel,nosuid,nodev,noatime,nodiratime,discard,data=ordered）→ 文件系统没坏 |
| `/data/sbin/init` | → `../lib/systemd/systemd` ✓ |
| `/data/lib/modules/` | 4 个版本目录都在 ✓ |
| `/data/root/boot-backup/` | 三个 boot 镜像都在，`selfbuilt-723-boot.img` md5 **与宿主机一致** ✓ |
| `/data/etc/default/r11s-wifi` | `R11S_WIFI_AUTOSTART=0`（我 21:20 改的） |
| 启用的服务 | ModemManager / NetworkManager / adbd / avahi / cron / cups / e2scrub_reap / exim4 / r11s-wifi / remote-fs / rmtfs / ssh / wpa_supplicant |

> ⚠️ **注意分区编号差异**：TWRP 里 userdata 是 `mmcblk0p69`，Linux 下是 `mmcblk1p69`
> （主 SDHCI 编号不同）。我们的 initramfs 用 `PARTNAME=userdata` 查找，所以没影响，
> 但手动 dd / fsck 时别搞错。

> ⚠️ **时间轴陷阱**：Linux 启动时 RTC 是 1970/四月，且 `AUTOSTART=0` 时没有 WiFi → 没有 NTP，
> 所以失败启动期间写入的文件 mtime 是 **1970-01-01**，不是当前时间。
> 用 `find -newermt "<今天>"` 判断「有没有进用户态」会得到错误结论。

## 6. 设备回来后要做的（按顺序）

### 0. 先把救援环境固定下来（重要！）

不要再把 TWRP 刷进 boot 分区了——那样一旦 Linux 镜像起不来就同时失去救援入口。
**改刷到 recovery 分区**，让两者共存：

```sh
# fastboot 里
fastboot flash recovery recovery.img          # TWRP 住进 recovery 分区
fastboot flash boot wifi-port/selfbuilt-723-boot.img
```

之后：正常开机跑 Linux，`电源+音量下`(或相应组合) 进 TWRP 救援，互不干扰。
也可以在 TWRP 里 `dd if=/data/root/boot-backup/<x>.img of=/dev/block/bootdevice/by-name/boot`。

### 1. 重新判断失败启动到底停在哪

进 TWRP 后按 **1970-01-01 / 2026-04-xx** 的 mtime 找证据（不是今天）：

```sh
find /data/var /data/tmp /data/root -newermt "1970-01-02" ! -newermt "1970-12-31" 2>/dev/null | head -30
ls -la --time-style=full-iso /data/var/lib/systemd /data/var/log 2>/dev/null
```

- 有 1970 时间戳的文件 → 内核起来了、用户态也动了，是在用户态卡住（查 systemd 卡在哪个 unit）
- 完全没有 → 内核在 init 之前就没起来（那就得看内核本身）

### 2. 按用户建议，把 WiFi 自启动打开

```sh
sed -i 's/^R11S_WIFI_AUTOSTART=.*/R11S_WIFI_AUTOSTART=1/' /data/etc/default/r11s-wifi
```

这样开机就有 NTP（时钟正常，方便排查），也恢复原来的行为。

### 3. 逐个验证镜像

1. 刷 `selfbuilt-723-boot.img`（21:02 验证过能启动）→ 能不能起来
2. 起不来 → 刷 `cur-boot-part.img`（7.0.14 出厂镜像）
3. 仍起不来 → 说明问题在我们这套 Linux 引导（内核/initramfs），跟硬件无关（TWRP 已证明硬件正常）

## 6.5 ★ 真正的根因（已定位并修复）

### 元凶 1：`qcom_wdt` 从来没绑上 → bootloader 看门狗没人喂 → 约 15 分钟后咬机

开机日志（`/root/boot-capture.log`，第 0 秒开始录）里就有答案：

```
[2.972979] qcom_wdt 0.watchdog: error -EBUSY: can't request region for resource [mem 0x00000000-0x17816fff]
[2.974889] qcom_wdt 0.watchdog: probe with driver qcom_wdt failed with error -16
```

原因：`soc@0` 的 `#address-cells = <1>` / `#size-cells = <1>`，而 DTS 里写的是
2-cell 的 `reg = <0x0 0x17817000 0x0 0x1000>`，被拆成
`(start=0, size=0x17817000)` + `(start=0, size=0x1000)` 两段垃圾资源，
驱动请求 `0..0x17816fff` 直接 `-EBUSY`，于是**看门狗驱动根本没 probe**。

后果：bootloader（lk）武装的 boot-window 看门狗没人喂，约 **930 s（15 分 30 秒）** 咬机。
表现完全对得上：

- 三次"死亡" uptime：**918 / 932 / 930 / 935 s**
- 掉线前 WiFi 一直 connected、`firmware crashed` / `err_qdi` / `wlan_process` **计数全是 0**
- 掉线时手机侧 `dmesg -w` 日志**最后一条停在 24.9 秒**（内核根本没机会记录）
- 之后整机静默，按键无响应，几分钟后才又能进 fastboot（看门狗咬机后的复位过程）

**修复**（`sdm660-oppo-r11s.dts`）：

```dts
watchdog@17817000 {
	compatible = "qcom,kpss-wdt";
	reg = <0x17817000 0x1000>;     /* 原来是 <0x0 0x17817000 0x0 0x1000> */
	interrupts = <0 3 1>;
	clocks = <&sleep_clk>;
};
```

修复后 `watchdog0 -> .../soc@0/17817000.watchdog/watchdog/watchdog0` 出现，
驱动启动时会把超时改写成 30 s，然后由 watchdog core（`CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y`）
持续喂狗。
镜像：`wifi-port/selfbuilt-723-boot-wdtfix.img`（md5 `3aeb790708926bad553331646828f021`）

### ★★ 元凶 1.5（真正让机器"死"的那一个）：GNOME 15 分钟空闲休眠

journal 里崩溃那一刻（boot 的最后一秒）是：

```
01:07:35  systemd-logind[455]: The system will suspend now!
01:07:36  NetworkManager: manager: sleep: sleep requested
01:07:39  systemd[1]: Reached target sleep.target - Sleep.
01:07:39  systemd[1]: Starting systemd-suspend.service - System Suspend...
01:07:39  systemd-sleep: Performing sleep operation 'suspend'...
01:07:39  kernel: PM: suspend entry (s2idle)
```

**系统自己进入了 s2idle 休眠**，而这个移植的唤醒源没配好 → 睡下去就像死了一样
（WiFi 消失、按键无响应、USB 不枚举），按一下电源键才会 resume ——
正好对应"过几分钟按键又能用了"。

触发者不是 logind 的 IdleAction（`/etc/systemd/logind.conf` 里只有 `[Login]`，默认就是 ignore），
而是**上层通过 D-Bus 请求的 Suspend**：`gsd-power`（GNOME 电源管理）默认
"交流电下空闲 900 秒 → 挂起"。日志里正好有 `user@110.service`(Debian-gdm)、
`gdm-wayland-session`、`gsd-sharing` 这些 GNOME 组件在跑，而屏幕永远黑 →
GNOME 认为一直空闲 → **开机 900 秒（+几十秒调度延迟）准时挂起**，
这就是 918/930/932/935 秒这个"魔数"的来源。

**修复**（都在 userdata 上，不用刷机）：

```sh
ln -sf /dev/null /etc/systemd/system/gdm.service
for t in sleep suspend hibernate hybrid-sleep; do
	ln -sf /dev/null /etc/systemd/system/$t.target
done
```

本来也没有可用显示，GDM/GNOME 纯属负担，mask 掉还能省电。

### 元凶 2：logind 把电源键短按当成关机 `Power key pressed short`

历史 journal 里每次启动都有：

```
21:48:58  Started adbd.service
21:49:00  systemd-logind: Power key pressed short.
21:49:00  systemd-logind: Powering off...
21:49:00  systemd-logind: System is powering down.
```

这解释了「重启后连不上 adb」：系统其实起来了、adbd 也启动了，
但 2~11 秒后就被 logind 关机（Debian 默认 `HandlePowerKey=poweroff`）。

**修复**：`/etc/systemd/logind.conf.d/99-r11s.conf`

```ini
[Login]
HandlePowerKey=ignore
HandlePowerKeyLongPress=poweroff
```

（`wifi-port/deploy/etc/systemd/logind.conf.d/99-r11s.conf`，已推到设备）

### 顺带查清的其它点

- **电池完全没问题**：TWRP（厂商内核）读到的真实数据是
  `capacity=84% health=Good temp=32.9℃ status=Charging`。
  Linux 下看到的 `1.6 V` / `-22 ℃` / `capacity=1563` 全是 `bq27541` 驱动没移植好的垃圾值。
- **pstore 可用**：`ramoops@b0000000` 注册成功（`a0000000` 那个 `-EBUSY` 重复，属正常）。
- **`systemd-tmpfiles-clean.timer` 的 900 s 是巧合**：它确实在开机后 900 s 触发，
  但咬机时间点跟着看门狗走，而不是跟着它走。
- **userdata 里的宝贵日志**：`/root/boot-capture.log`（开机全程 dmesg + 定时器/看门狗快照）、
  `/root/phone-monitor.log`（5 s 粒度状态）、`/root/phone-dmesg.log`、
  以及 `/var/log/journal/`（969 MB，可用 `journalctl -D` 在宿主机上读）。

## 7. 待确认的硬件线索

- 手机摸起来是**热的还是凉的**（区分「掉电」和「panic 重启循环」）
- 电池健康度未知；`battery-voltage` 静置 4.0 V，但内阻可能已老化
- 那个 USB HUB 是总线供电，手机大电流时会被关口（`lsusb` 里 hub 自己从 Device 013
  re-enumerate 成 016），所以**进系统后最好直插后面板 USB 口**
