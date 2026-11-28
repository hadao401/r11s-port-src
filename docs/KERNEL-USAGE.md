# OPPO R11s 主线内核使用文档

**文档编号**：R11S-USER-2026-10  
**适用内核**：`7.2.3-sdm660-Nan5heng+`  
**配套文档**：《OPPO R11s 主线内核移植：修改点说明》（`KERNEL-CHANGES.md`）  
**撰写日期**：2026-10-30

---

## 摘要

本文是 OPPO R11s 主线内核源码树（`R11S-7.2.3-sdm660-Nan5heng`）的使用说明。内容覆盖四个层面：

1. **环境搭建**——交叉编译工具链、构建目录约定、最小构建命令；
2. **产物制作**——`Image.gz` 与 DTB 的生成，以及 `boot.img` 的精确打包格式；
3. **部署与验证**——刷机流程、逐项验收判据；
4. **故障诊断**——按现象分类的排查路径，含若干本移植特有的陷阱。

本文假设读者已有 Linux 内核构建与 `fastboot` 使用经验，因此不解释通用概念，只说明本移植**特有**的部分。

**关键词**：交叉编译；`boot.img`；设备树；fastboot；故障诊断

---

## 1 环境与前置条件

### 1.1 宿主环境

本文的构建环境为一台 Windows 主机上的 **WSL2 / Arch Linux** 发行版（不是 Ubuntu）。若使用其他发行版，包管理器命令需相应调整，其余步骤不变。

需要的工具：

| 工具 | 用途 | 备注 |
|---|---|---|
| `aarch64-linux-gnu-gcc` | 交叉编译器 | Arch 包名 `aarch64-linux-gnu-gcc` |
| `make` / `bc` / `flex` / `bison` | Kbuild | — |
| `dtc` | DTB 反编译（验证用） | 随内核源码 `scripts/dtc` 自带 |
| `python3` | 打包与校验脚本 | 3.8 以上均可 |
| `gzip` | 内核压缩 | 已装 |

**不安装** `zip` 也能使用（见第 2.5 节：源码包由 Python 标准库 `zipfile` 生成）。

### 1.2 磁盘与内存

| 项目 | 需求 |
|---|---|
| 源码树（不含 `.git` / `out`） | 约 1.8 GiB |
| 构建输出 `out/` | 约 5.4 GiB（全量构建） |
| 完整 `.git` 历史 | 约 6.8 GiB |
| 内存 | 2 GiB 可构建，但 `-j` 需降到 2～4；8 GiB 以上可 `-j$(nproc)` |

### 1.3 解压源码树

```bash
unzip R11S-7.2.3-sdm660-Nan5heng.zip
cd R11S-7.2.3-sdm660-Nan5heng
```

压缩包解压后**顶层目录名即为版本标识**，这是刻意设计的：目录名与内核 release 字符串同源，便于日后回溯"这个树对应哪个内核"。

**压缩包不包含**：

| 排除项 | 原因 | 影响 |
|---|---|---|
| `.git`（6.8 GiB） | 完整主线历史，与移植本身无关 | **没有提交历史**，无法 `git log`/`git diff`；需要历史请单独索取补丁 |
| `out/`（5.4 GiB） | 构建产物，随工具链变化 | 首次构建必须全量编译 |
| 散落的 `.o` / `.ko` / `.cmd` 等 | 同上 | 无 |

---

## 2 构建

### 2.1 构建目录约定（重要）

**必须采用 `O=` 外部构建**，即源码树与输出目录分离：

```bash
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- r11s_defconfig
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) Image.gz
```

原因：源码树中若同时存在树内 `.config` / `include/config/`，与 `O=out` 冲突，Kbuild 会直接报错：

```
make[2]: *** [Makefile:709: outputmakefile] Error 1
make[1]: *** [Makefile:186: __sub-make] Error 2
```

> **陷阱 1**：若曾用树内构建（不带 `O=`）编译过，树根会残留 `.config` 与 `include/config/`，之后再 `O=out` 必然失败。清理方式：
> ```bash
> cp .config /tmp/config.bak 2>/dev/null
> rm -f .config
> rm -rf include/config
> ```

### 2.2 配置文件

板级 defconfig 位于：

```
arch/arm64/configs/r11s_defconfig
```

直接作为目标名使用即可（`make O=out ... r11s_defconfig`）。

构建完成后，最终配置在 `out/.config`。若需要基于实机运行配置回写 defconfig：

```bash
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- savedefconfig
cp out/defconfig arch/arm64/configs/r11s_defconfig
```

> `savedefconfig` 只输出与 `arm64_defconfig` 的差异，因此得到的文件通常远小于当前 970 行。这是正常现象。

### 2.3 产物位置

| 产物 | 路径 |
|---|---|
| 压缩内核 | `out/arch/arm64/boot/Image.gz` |
| 未压缩内核 | `out/arch/arm64/boot/Image` |
| 设备树 | `out/arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb` |

> **陷阱 2**：单独编译 DTB 时（`make ... qcom/sdm660-oppo-r11s.dtb`），产物可能落在**源码树内**的 `arch/arm64/boot/dts/qcom/`，而不是 `out/` 下。打包前务必确认时间戳：
> ```bash
> ls -l out/arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb
> ls -l arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb
> ```
> 两者不一致时，`cp` 同步后再打包。

### 2.4 版本号核对（必做）

内核 release 字符串由 `CONFIG_LOCALVERSION` 与内核版本共同决定：

```
7.2.3 + "-sdm660-Nan5heng" = 7.2.3-sdm660-Nan5heng
```

再加 `+`（表示源码树不在 git 干净状态），最终为 `7.2.3-sdm660-Nan5heng+`。

**这个字符串必须与 rootfs 中的 `/lib/modules/<ver>` 目录名逐字符一致。** 否则模块（约 670 个）全部无法加载：

```bash
# 构建侧确认
make -s O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- kernelrelease

# 目标侧确认（设备已启动时）
cat /proc/version
ls /lib/modules/
```

> **陷阱 3**：内建驱动（`=y`）不受版本不匹配影响，因此系统可能"看着能用但缺功能"。**不要以"能进系统"作为模块匹配的证据。**

### 2.5 源码树打包（维护者用）

本交付包的打包脚本为 `source/pack_tree.py`，使用 Python 标准库，无需外部工具：

```bash
python3 pack_tree.py
# 输出 /root/R11S-7.2.3-sdm660-Nan5heng.zip
```

特性：

- 排除 `.git`、`out`，以及散落的 `.o` / `.ko` / `.cmd` 等构建残留；
- **保留符号链接原样**（`external_attr` 设为 `0o120777`，目标路径写入文件内容），这对内核树中的 `include/generated` 软链很重要；
- 每 2 万文件打印一次进度。

---

## 3 boot.img 打包格式

### 3.1 精确布局

本机的 `boot.img` 为 Android Boot Image v0，`page_size = 4096`，实际布局（实测）：

```
偏移 0          header        4096 B      "ANDROID!" magic
偏移 4096       kernel blob   N B         = Image.gz  ||  DTB
                                           ↑ DTB 直接追加在 gzip 流之后
偏移 4096+N     ramdisk       M B         gzip cpio
```

**关键点**：DTB 不是独立段，而是**追加在 `Image.gz` 之后的尾部数据**（即 `image.gz-dtb` 形式）。header 中的 `kernel_size` 字段 = `Image.gz` 长度 + DTB 长度。

现役镜像实测值：

| 字段 | 值 |
|---|---|
| `page_size` | 4096 |
| `kernel_size` | 14,514,005（= 14,448,782 + 65,223） |
| `ramdisk_size` | 933,150 |
| `kernel_addr` | `0x80008000` |
| `ramdisk_addr` | `0x83000000` |
| `tags_addr` | `0x80000100` |
| 文件总长 | 15,454,208 |
| cmdline | `console=tty0 console=ttyMSM0,115200n8 earlycon=msm_serial_dm,0xc170000 loglevel=7 panic=10` |

### 3.2 只改 DTB 时不必重编内核

由于 DTB 是追加段，**修改设备树只需重编 DTB，然后重新拼装 kernel blob**，`Image.gz` 可以复用。参考脚本：`source/rebuild-boot-macv7.py`。

核心逻辑：

```python
new_kernel = gzip_image_bytes + dtb_bytes      # 直接拼接
# 重建 header，更新 kernel_size = len(new_kernel)
# ramdisk 原样拷贝
```

### 3.3 解包时的坑

用 Python 的 `gzip.GzipFile` 读取带尾部 DTB 的 kernel blob 会抛 `BadGzipFile`（原因是 `gzip` 模块把尾部数据当作损坏的多成员流）。正确做法：

```python
import zlib
d = zlib.decompressobj(16 + zlib.MAX_WBITS)
raw = d.decompress(blob)
consumed = len(blob) - len(d.unused_data)   # gzip 流边界
dtb = blob[consumed:]                       # DTB 起点
```

### 3.4 校验（必做）

打包后至少确认四件事：

```python
import gzip
# 1. DTB 段魔数正确
assert dtb[:4] == b"\xd0\x0d\xfe\xed"

# 2. DTB 与编译产物逐字节一致
assert dtb == open(dtb_path, "rb").read()

# 3. ★ 在内核里查找字符串必须"先解压再查"
raw_kernel = gzip.decompress(kernel_blob[:consumed])

# 4. 不该出现的内容确实没出现
```

> **陷阱 4（极重要）**：在**压缩后**的数据上做 `grep` 会同时产生假阳性和假阴性。
> - 假阴性：明文 salt 字符串压缩后不可见；
> - 假阳性：压缩流中的随机字节可能恰好等于某个三字节序列（如 `dc 55 83`）。
>
> 因此"在压缩内核里 grep 到 `dc 55 83`"**不能**作为"DTB 里写了 MAC"的证据。必须先 `gzip.decompress()`。

---

## 4 部署

### 4.1 进入 fastboot

```bash
adb shell "sync; reboot bootloader"
```

> **陷阱 5**：以下两种方式**不可用**：
> - `systemctl reboot bootloader` —— 没有这个 target；
> - `adb reboot bootloader` —— 在 USB gadget 异常时返回 `error: closed`，且**重启并未发生**。
>
> 判断是否真的重启：查 `uptime` 与 `cat /proc/sys/kernel/random/boot_id`。

### 4.2 刷入

```bash
fastboot flash boot r11s-boot-2g.img
fastboot reboot
```

分区对照：

| 分区 | Android 视角 | Linux 内视角 | 大小 |
|---|---|---|---|
| `boot` | `mmcblk0p41` | `mmcblk1p21` | 131,072 扇区 = 64 MiB |
| `userdata` | `mmcblk0p69` | `mmcblk1p69` | 111,198,175 扇区 ≈ 53 GiB |
| `modem` | `mmcblk0p64` | `mmcblk1p64` | vfat 128 MiB |
| `persist` | — | `mmcblk1p5` | ext4 28 MiB |

> `boot.img` 只有 15.45 MiB，而 `boot` 分区有 64 MiB。**分区尾部有 AVB（Android Verified Boot）数据，不要整分区覆盖**，只 `flash` 镜像文件本身。
>
> `bootbak` 分区仅 2 MiB，**装不下 `boot.img`，不能用作备份位置**。

### 4.3 首次开机等待时间

**从 fastboot 重启到 `adb` 出现，需要 60～150 秒以上**（USB gadget 建立 + btrfs 首启扩容）。首次开机建议**至少等 3 分钟**再判断是否失败。

> 曾多次因只等 150 秒而误判"启动崩溃"。

### 4.4 时间同步

设备**无可用 RTC**（`timedatectl` 显示 `RTC time: 1970-01-01`）。开机时间从错误起点累加，未联网时偏差可达数分钟，因此**所有日志时间戳在联网前不可信**。

```bash
# 无网络时手动对时
adb shell "date -s '$(date '+%Y-%m-%d %H:%M:%S')'"

# 有网络时自动同步
adb shell "systemctl restart systemd-timesyncd"
adb shell "timedatectl"        # 应显示 System clock synchronized: yes
```

---

## 5 验证

### 5.1 验证清单

按顺序执行，任一项失败即停止并进入第 6 节对应条目。

| # | 检查项 | 命令 | 期望 |
|---|---|---|---|
| 1 | 内核版本 | `cat /proc/version` | 含 `7.2.3-sdm660-Nan5heng` |
| 2 | 模块目录匹配 | `ls /lib/modules/` | 目录名与 #1 完整一致 |
| 3 | 设备树节点数 | `ls /proc/device-tree/soc@0/ \| wc -l` | 数百项（完整板级） |
| 4 | 看门狗节点 | `ls /proc/device-tree/soc@0/ \| grep 17817000` | 存在 |
| 5 | Wi-Fi 频段限制 | `cat /proc/device-tree/soc@0/wifi@18800000/ieee80211-freq-limit \| od -An -tx1` | `00 24 9f 00 00 26 25 a0` |
| 6 | Wi-Fi MAC | `cat /sys/class/net/wlan0/address` | OUI 为 `dc:55:83` |
| 7 | MAC 每台唯一 | 同上，多台设备对比 | NIC 段不同 |
| 8 | 硬件扫描正常 | `dmesg \| grep -c "hw scan"` | **0** |
| 9 | modem 无 fault | `dmesg \| grep -c "wlan_process"` | **0** |
| 10 | 原生连接 | `nmcli device wifi connect "<SSID>" password "<PW>"` | 成功 |
| 11 | 连通性 | `ping -c3 192.168.x.1` 与 `ping -c3 1.1.1.1` | 0% 丢包 |
| 12 | MAC 重启不变 | 重启后重复 #6 | 与重启前一致 |
| 13 | 服务状态 | `systemctl is-active NetworkManager wpa_supplicant r11s-wifi` | 全部 `active` |

### 5.2 离线复现 MAC（刷机前即可知道结果）

MAC 由内核在 probe 时按 `androidboot.serialno` 派生，因此**可以在刷机前离线算出**：

```bash
python3 source/derive-mac.py dc5a8da
# dc5a8da          -> dc:55:83:00:00:03
```

设备序列号获取：

```bash
adb shell "cat /proc/cmdline | tr ' ' '\n' | grep serialno"
```

若离线结果与设备实际 MAC 不一致，说明：

- 内核补丁未生效（编译时没带上），或
- 设备命令行中没有 `androidboot.serialno`，走了 `eth_random_addr()` 兜底。

### 5.3 硬件扫描健康度

`ath10k` 的传输端点一旦损坏会持续报错。判据：

```bash
dmesg | grep "hw scan"
# 无输出 = 健康
# "failed to start hw scan: -108" = ESHUTDOWN，端点已关闭，只能重启恢复
```

---

## 6 故障诊断

### 6.1 现象分类表

| 现象 | 最可能原因 | 排查入口 |
|---|---|---|
| 完全无反应，PC 显示 `05c6:900e` | 内核早期 init 失败，掉入下载模式 | 6.2 |
| 亮屏后约 60 秒黑屏 + `900e` | 看门狗未喂狗 | 6.2 |
| 能进系统但无显示 | 面板 supply 缺失 | 6.3 |
| `wlan0` 永不出现 | modem/RFSA/QRTR 链路未通 | 6.4 |
| 能扫描但连不上 | MAC 或 NM 配置问题 | 6.5 |
| `adb` 显示 `offline` | adbd 侧 ffs 状态问题 | 6.6 |
| 反复重启 | `/etc/machine-id` 语义错误 | 6.7 |

### 6.2 `05c6:900e`（下载模式）

`900e` 是 Boot ROM 的下载模式 ID，表示内核在早期阶段就挂了，或看门狗咬断。

排查顺序：

1. **DTB 是否用了完整板级？** 检查 DTS 首行 `#include`：
   - 错误：`#include "sdm660.dtsi"`（裸 SoC，约 391 节点）
   - 正确：`#include "sdm660-xiaomi-jason.dts"`（完整板级，约 489 节点）
2. **看门狗节点是否存在？** 反编译 DTB 确认：
   ```bash
   dtc -I dtb -O dts -o /tmp/x.dts out/arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb
   grep -A4 "17817000" /tmp/x.dts
   ```
3. **cmdline 是否正确？** 与已知可用镜像逐字节对比。

> **陷阱 6**：不要自己写 FDT 解析器判断属性是否存在。FDT header 是 **10 个 u32**（易漏 `off_mem_rsvmap` 导致后续字段全部错位），且 property 的 `nameoff` 是 **strings 块内的字节偏移**而非数组下标。用 `dtc -I dtb -O dts` 反编译最可靠。

### 6.3 无显示

面板驱动 `panel-samsung-sofeg01-s.c` 用严格的 `regulator_bulk_get_const()` 一次获取 `{vddio, vdd, oledb}` **三路**电源。缺任一路 probe 直接失败。

```bash
dmesg | grep -i "sofeg01\|panel\|dsi0"
# 关注 "Failed to get supply" 或 "probe failed"
```

7.2.3 树没有 OLEDB 驱动，设备树中以 `regulator-fixed` 模拟。确认：

```bash
grep -A6 "oledb" arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts
```

> **陷阱 7**：`/proc/device-tree` 的节点名与 `/sys/devices/platform` 的**命名形式相反**：
> - `/proc/device-tree/soc@0/wifi@18800000/`（总线地址形式）
> - `/sys/devices/platform/soc@0/18800000.wifi/`（平台设备形式）
>
> 用错一个就 `No such file or directory`。

### 6.4 `wlan0` 不出现

Wi-Fi 在 OPPO SDM660 上**不是独立外设**，而是运行在 modem 的 `wlan_pd` 保护域内。完整链路：

```
MSS 固件 → QRTR → RFSA + RMTFS → PDR → wlan_pd 上电
→ TQFTP 加载 wlanmdsp.mbn → WLFW QMI → ath10k probe → wlan0
```

**任一环断了都不会有 `wlan0`。**

逐步排查：

```bash
# 1. remoteproc 是否起来
for r in /sys/class/remoteproc/remoteproc*/state; do echo "$r: $(cat $r)"; done
# 期望：4080000.remoteproc / adsp / cdsp 均为 running

# 2. RFSA 服务是否存在
lsmod | grep r11s_sharedmem
dmesg | grep -i rfsa

# 3. QRTR 节点
ls /sys/class/qrtr/

# 4. 固件软链是否就位（TQFTP 路径翻译）
ls -l /lib/firmware/wlanmdsp.mbn

# 5. ath10k 是否绑定
ls /sys/bus/platform/drivers/ath10k_snoc/
```

> **陷阱 8（TQFTP 路径翻译）**：modem 请求 `/readonly/firmware/image/wlanmdsp.mbn`，`tqftpserv` **不直接 open** 该路径，而是把 `/readonly/firmware/image/` 与 `/readonly/vendor/firmware/` 都映射到 `/lib/firmware/`。
> **因此必须在 modem 启动前**把固件软链建到 `/lib/firmware/` 下；直接建 `/readonly/...` 软链**无效**，仍报 ENOENT。

> **陷阱 9**：驱动加载成功、DTS 有节点、`remoteproc` 状态 `running`，**都不能证明 Wi-Fi 可用**。唯一的判据是 `/sys/class/net/wlan0` 是否出现。

### 6.5 能扫描但连不上

#### 6.5.1 先确认 MAC

```bash
cat /sys/class/net/wlan0/address
```

期望形如 `dc:55:83:00:00:03`（OUI = `dc:55:83`）。若为 `0a:xx:xx:...` 或 `02:xx:...`，说明是内核随机 MAC，即 `r11s_set_wifi_mac()` 没能派生成功。

#### 6.5.2 绝不能运行时改 MAC

```bash
# ★★★ 以下命令会永久破坏 Wi-Fi，直到重启
ip link set wlan0 address dc:55:83:00:00:01
```

表面现象：命令成功、`ip link up` 成功、`iw scan` 还能列出 AP（读缓存）。实际后果：`dmesg` 出现 `failed to start hw scan: -108`（`ESHUTDOWN`），**HTT/CE 传输端点已关闭，硬件扫描永久失效**。

原因：`ath10k/mac.c` 在 probe 时用 `SET_IEEE80211_PERM_ADDR()` 锁定永久地址，此刻 MAC 已定。**MAC 必须在 probe 前就位。**

若已误操作：`adb shell "sync; reboot"`，重启后恢复。

#### 6.5.3 NM 状态机卡死

若 `nmcli con up` 报 `The Wi-Fi network could not be found`，但扫描列表里明明有该 AP：

```bash
nmcli device disconnect wlan0
nmcli radio wifi off
nmcli radio wifi on
sleep 5                                  # 等扫描出现目标 SSID
nmcli device wifi connect "<SSID>" password "<PW>"
```

> **陷阱 10**：`nmcli dev set wlan0 managed no` 再 `yes` **会永久破坏 supplicant 接口注册**，只能重启设备恢复。调扫描不要动 NM 托管状态。

> **陷阱 11**：`nmcli -f NAME con show` 会报 invalid field。正确写法：
> ```bash
> nmcli -t -f NAME,TYPE con show
> ```

#### 6.5.4 NM 拒绝托管所有设备

判据：

```bash
nmcli -f GENERAL.STATE,GENERAL.STATE-REASON device show wlan0
```

若 STATE-REASON 为 **`(10, 71)`**，即 `NM_DEVICE_STATE_REASON_UNMANAGED_LINK_NOT_INIT`（"link is not initialized by udev"）。

根因：NM 接管 netdev 前会检查 `udev_device_get_is_initialized()`，而 rootfs 只装了 `libudev1`（库）**没有 `udev` 包**。

修复：安装与已装 systemd 版本一致的 `udev` 包。`udev` 是 static unit，`sysinit.target` 自动拉起，无需 `enable`。**重刷 rootfs 后必须重装。**

### 6.6 `adb` 显示 `offline`

`offline` 与 `no device` 含义完全不同：

- **`no device`**：USB 链路或枚举问题；
- **`offline`**：链路通、枚举成功，但**设备侧 adbd 不响应 CNXN**。

排查手段：

```bash
ADB_TRACE=all ./adb -a nodaemon server
# 若 "packet --> CNXN" 之后卡在 "Reading..."
# = 设备枚举成功但 adbd 不响应 → 查 adbd 的 ffs 状态，不是驱动或描述符
```

常见修法：

```bash
adb shell "systemctl status adbd"
adb shell "systemctl restart adbd"
```

若根本起不来，检查 drop-in 是否存在 `Restart=always`——`adbd.service` 是 `Type=notify`，若没有 `Restart=`，拔线后退出即永久停在 `failed`，重插也没人响应。

### 6.7 反复重启

首查 `/etc/machine-id`。

systemd 的两条路径：

| `/etc/machine-id` 内容 | systemd 行为 | 本 rootfs 表现 |
|---|---|---|
| 存在但为空（0 字节） | 不算首启，bind-mount 临时文件覆盖，稍后提交 | **启动失败 / 反复重启** |
| 内容为 `uninitialized` | 判定首启，overmount 临时文件，`first-boot-complete.target` 后落盘 | **正常启动并固化** |

镜像中应写：

```bash
printf 'uninitialized\n' > /etc/machine-id
chmod 0444 /etc/machine-id
```

> **陷阱 12**：不要把 `/etc/machine-id` 打成 0 字节空文件。实测刷入后设备反复重启、黑屏亮灭，连紧急 shell 都进不去。

### 6.8 构建期错误速查

| 报错 | 原因 | 修法 |
|---|---|---|
| `The source tree is not clean` | 树根有 `.config` / `include/config/` | 删掉（见 2.1 陷阱 1） |
| `implicit declaration of function 'drm_panel_init'` | 7.2.3 已移除该 API | 改用 `devm_drm_panel_alloc()` |
| `invalid storage class for function ...`（大量） | 前一函数缺右花括号 | 找**第一个**报错处的函数边界 |
| `expected declaration or statement at end of input` | 文件内某处缺闭合符号 | 从末尾向前回溯 |
| `modpost: ... undefined!` | Kconfig 缺 `select` | 在驱动 Kconfig 补 `select`，不要只改 defconfig |
| `devm_fwnode_gpiod_get` 参数类型错误 | 新签名第 4 参是 `label` 指针 | 删掉多余的 index，传 `NULL` |

---

## 7 维护提示

### 7.1 更换内核版本时的检查表

1. 修改 defconfig 的 `CONFIG_LOCALVERSION`，或接受新版本号；
2. 重建 rootfs 的 `/lib/modules/<新ver>`，**必须与内核 release 逐字符一致**；
3. 重新编译 DTB，确认节点数仍在 400 以上；
4. 重新打包 `boot.img`，核对 `kernel_size` = `Image.gz` 长度 + DTB 长度；
5. 按第 5.1 节清单回归。

### 7.2 需要同步修改的两处关联点

| 改动 | 必须同步 |
|---|---|
| 修改 MAC 派生 salt | `source/derive-mac.py` 中的 `SALT` 常量 |
| 修改 `boot.img` header 参数 | 打包脚本中的 `PAGE` / `kernel_addr` 等常量 |

### 7.3 一个可复用的调试范式：把状态写进文件

当设备**没有可用 TTY**（无串口、无显示）时，常规的交互式排障不可行。有效做法是：

> 让设备侧把状态**持续写入 rootfs 内的文件**，带 `boot_id` 分段、时间戳、开机环境快照与 `dmesg`。用户复现问题、重启、首次插线后，用 `adb pull` 取回。

```bash
adb pull //root/adb-debug.log
```

> **陷阱 13**：在 Git Bash 下 `adb pull` 的远端路径要写 `//root/...`（双斜杠），否则被 MSYS 的路径转换吃掉。本地目标路径要写 **Windows 形式**（`"D:\\path\\file"`），写 `/d/...` 或 `/tmp/...` 会报 `No such file or directory`。

历史教训：曾有一个守护脚本在 `log()` 里用 `printf | systemd-cat`，而 `systemd-cat` 可能阻塞，导致守护在第一条日志就卡死、整个机制静默失效。**调试日志应只写文件，不经过可能阻塞的管道。**

---

## 8 文件清单

| 文件 | 说明 |
|---|---|
| `R11S-7.2.3-sdm660-Nan5heng.zip` | 内核源码树（不含 `.git` / `out`） |
| `KERNEL-CHANGES.md` | 修改点说明（论文风格） |
| `KERNEL-USAGE.md` | 本文 |
| `source/pack_tree.py` | 源码树打包脚本 |
| `source/derive-mac.py` | MAC 离线复现脚本 |
| `source/r11s_mac_func.c` | ath10k MAC 补丁的函数体 |
| `source/r11s-patch-ath10k-mac.py` | 补丁应用脚本（幂等） |
| `source/rebuild-boot-macv7.py` | boot.img 重打包脚本 |
| `source/dump_commits.sh` | 提交历史导出脚本 |
| `source/commits.txt` | 10 个 R11s 提交的完整说明与 diffstat |

---

## 附录 A 常用命令速查

```bash
# ---- 构建 ----
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- r11s_defconfig
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) Image.gz
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- dtbs
make -s O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- kernelrelease

# ---- 刷机 ----
adb shell "sync; reboot bootloader"
fastboot flash boot r11s-boot-2g.img
fastboot reboot

# ---- 验证 ----
adb shell "cat /proc/version"
adb shell "ls /lib/modules/"
adb shell "cat /sys/class/net/wlan0/address"
adb shell "dmesg | grep -c 'hw scan'"
adb shell "nmcli -t -f NAME,TYPE con show"
adb shell "nmcli device wifi list"

# ---- 反编译 DTB ----
dtc -I dtb -O dts -o /tmp/x.dts out/arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb
```

## 附录 B 关键路径

| 用途 | 路径 |
|---|---|
| DT 节点（总线形式） | `/proc/device-tree/soc@0/wifi@18800000/` |
| 平台设备（sysfs） | `/sys/devices/platform/soc@0/18800000.wifi/` |
| Wi-Fi 频段限制 | `/proc/device-tree/soc@0/wifi@18800000/ieee80211-freq-limit` |
| Wi-Fi 服务脚本 | `/usr/lib/r11s/r11s-wifi-up.sh` |
| NM 自愈脚本 | `/usr/lib/r11s/r11s-nm-native.sh` |
| 调试日志 | `/root/adb-debug.log` |
| UDC 状态 | `/sys/class/udc/a800000.usb/state` |
| USB gadget | `/sys/kernel/config/usb_gadget/g1` |
| modem 固件 | `/mnt/modem/image/` |
| persist 分区 | `/mnt/persist/` |
