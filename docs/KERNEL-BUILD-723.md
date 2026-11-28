# 自行编译 7.2.3 内核（作者源码树）记录

源码：`r11s/k72/R11S-7.2.3-sdm660-Nan5heng/`（来自 `r11s/7.2/R11S-7.2.3-sdm660-Nan5heng.zip`）

## 1. 一次性修补：zip 解压丢了符号链接

`scripts/dtc/include-prefixes/` 在 git 里是一堆符号链接，zip 解压后变成空目录，导致

```
sdm630.dtsi:7:10: fatal error: dt-bindings/clock/qcom,dsi-phy-28nm.h: 没有那个文件或目录
```

从 7.0.14 树（`wifi-port/src/r11s/linux-sdm660-oppor11_s`）把同样的链接复制过来即可：

```sh
SRC=/home/maoist/r11s/r11s/wifi-port/src/r11s/linux-sdm660-oppor11_s/scripts/dtc/include-prefixes
DST=/home/maoist/r11s/r11s/k72/R11S-7.2.3-sdm660-Nan5heng/scripts/dtc/include-prefixes
cd "$SRC" && for l in *; do ln -sfn "$(readlink "$l")" "$DST/$l"; done
```

## 2. 编译环境

```sh
cd /home/maoist/r11s/r11s/k72/R11S-7.2.3-sdm660-Nan5heng
export LD_LIBRARY_PATH=/home/maoist/r11s/toolchain/usr/lib/x86_64-linux-gnu   # binutils 的 libopcodes/libbfd
export PATH=/home/maoist/r11s/toolchain/usr/bin:$PATH
export BISON_PKGDATADIR=/home/maoist/r11s/r11s/wifi-port/tools/root/usr/share/bison
export M4=/home/maoist/r11s/r11s/wifi-port/tools/root/usr/bin/m4
export PATH=/home/maoist/r11s/r11s/wifi-port/tools/root/usr/bin:$PATH          # m4/bison/flex/pahole

make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- r11s_defconfig
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) Image.gz qcom/sdm660-oppo-r11s.dtb
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) modules
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- INSTALL_MOD_PATH=../wifi-port/k72-modules \
     INSTALL_MOD_STRIP=1 modules_install
```

工具链：`aarch64-linux-gnu-gcc (Debian 14.2.0-19) 14.2.0` / binutils 2.44
（作者用 `GCC 16.1.0` + binutils 2.47，所以产物大小略小 ~64 KB，功能一致）

## 3. 产物

| 文件 | 大小 | 说明 |
|---|---|---|
| `arch/arm64/boot/Image.gz` | 14382984 | 内核 |
| `arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb` | 65223 | **与参考镜像里的 DTB 字节级完全相同** |
| `drivers/soc/qcom/qcom_pd_mapper.ko` | 409160 | =m，WiFi 需要 |
| `drivers/soc/qcom/r11s-sharedmem/r11s-sharedmem.ko` | 545688 | =m，WiFi 需要 |
| `wifi-port/k72-modules/lib/modules/7.2.3-sdm660-Nan5heng/` | 11 MB | modules_install 暂存目录（含 modules.dep*） |
| `wifi-port/selfbuilt-723-boot.img` | 15118336 | 自编译内核 + DT B + 本机 ext4 ramdisk |

DTB 与作者产物完全一致 → 说明源码树、dts、配置、工具链行为都对得上。

## 4. 版本串差异（重要）

```
作者镜像 : 7.2.3-sdm660-Nan5heng+   (Nan5heng@Homo, GCC 16.1.0)
自编译   : 7.2.3-sdm660-Nan5heng    (maoist@debian, GCC 14.2.0)
单元上的现有模块在 /lib/modules/7.2.3-sdm660-Nan5heng+/ 下，带 '+'
```

`CONFIG_MODVERSIONS` 未开、`CONFIG_MODULE_SIG_FORCE` 未开，但 **vermagic 必须完全一致**，
所以刷自编译内核时**必须同时**安装 `k72-modules/.../7.2.3-sdm660-Nan5heng/`，
不能沿用设备上带 `+` 的那一套。新的两个关键模块 vermagic：

```
vermagic=7.2.3-sdm660-Nan5heng SMP preempt mod_unload aarch64
```

`CONFIG_MODULE_COMPRESS_ZSTD=y` + `CONFIG_MODULE_DECOMPRESS=y`，设备内核自己解压 `.ko.zst`。

## 5. 打包 boot 镜像

沿用 `pack_boot.py`：以**当前能工作的混合镜像**为参考（保留 ramdisk 和 cmdline，只换 kernel blob）：

```sh
cat arch/arm64/boot/Image.gz arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb > /tmp/Image.gz-dtb.new
python3 /home/maoist/r11s/r11s/pack_boot.py \
	--reference /home/maoist/r11s/r11s/wifi-port/hybrid-723-boot.img \
	--kernel /tmp/Image.gz-dtb.new \
	--out /home/maoist/r11s/r11s/wifi-port/selfbuilt-723-boot.img
```

## 6. 实测：已刷入自编译内核（2026-10-31 19:30）

刷入方式（**同时**装模块，否则版本串不匹配、WiFi 起不来）：

```sh
adb push wifi-port/k72-modules/lib/modules/7.2.3-sdm660-Nan5heng /lib/modules/
adb push wifi-port/selfbuilt-723-boot.img /tmp/sb.img
adb shell 'md5sum /tmp/sb.img'            # 95038215c01fefd6b354f9f9d2bc58bb
adb shell 'dd if=/tmp/sb.img of=/dev/mmcblk1p21 bs=1M conv=fsync; sync; reboot'
```

结果：开机 30 s 内 `wlan0:connected` 到 `yong`，`192.168.1.100/24`，`ping 223.5.5.5` 0% 丢包，
`apt-get update` 走 WiFi 1.5 MB/s 正常。

作者 `KERNEL-USAGE.md` 的验收清单全过：

| # | 检查项 | 实测 |
|---|---|---|
| 1 | 内核版本 | `7.2.3-sdm660-Nan5heng` ✅ |
| 2 | 模块目录一致 | `/lib/modules/7.2.3-sdm660-Nan5heng` ✅ |
| 3 | 设备树节点数 | soc@0 下 284 个 ✅ |
| 4 | 看门狗节点 | `17817000` 存在 ✅ |
| 5 | 频段限制 | `00 24 9f 00 00 26 25 a0` ✅ |
| 6 | WiFi MAC | `dc:55:83:38:1e:19` ✅ |
| 7 | MAC 每台唯一 | serial `38aaca62` 离线哈希 == 实测 ✅（算法已按 `core.c` 复刻验证） |
| 8 | hw scan fault | 0 ✅ |
| 9 | wlan_process fault | 0 ✅ |
| 11 | 连通性 | 0% 丢包 ✅ |
| 13 | 服务 | NetworkManager / wpa_supplicant / r11s-wifi 全 active ✅ |

**回滚**：

```sh
adb shell 'dd if=/tmp/hybrid.img of=/dev/mmcblk1p21 bs=1M conv=fsync; sync; reboot'   # 推 wifi-port/hybrid-723-boot.img
adb shell 'rm -rf /lib/modules/7.2.3-sdm660-Nan5heng'
```

## 7. 关于那个 WLFW 崩溃：暂时没复现，怀疑是供电

自编译内核连跑 15 分钟以上（超过上一轮 782 s 的崩溃点）**0 次崩溃**。
而上一轮（作者原版内核）在 782 s 崩溃时，手机的供电状况是：

```
battery current_now = -638 mA   (放电 638 mA)
pm660-charger online=1  current_max=500000  usb_type=SDP   (USB 口只给 500 mA)
```

即「插着 USB HUB 的口，但净放电 638 mA」——modem/Q6 掉压是 `err_qdi` 类 fatal 的经典诱因。
建议换成真正的 5 V/2 A 充电头再跑长测；这比改内核更可能解决问题。

## 8. 仍未根除的风险：WLFW 会崩（崩溃后无法自愈）

2026-10-31 观测到（设备跑的是**作者原版** 7.2.3 内核 + 本机 rootfs，WiFi 已正常联网约 13 分钟）：

```
[ 782.479] ath10k_snoc 18800000.wifi: firmware crashed! (guid ...)
[ 790.746] qcom-q6v5-mss 4080000.remoteproc: fatal error received:
           err_qdi.c:459:EX:wlan_process:1:WLAN RT:1079:PC=b00c56a0
...每 3~6 秒一轮，共 27 次 device successfully recovered
```

- 崩溃 PC 与 7.0.14 内核下观察到的一模一样（`PC=b00c56a0`），是 **modem 侧 WLFW 固件断言**，不是 Linux 内核代码路径。
- ath10k 的 recovery 只能重启主机侧，救不回来 modem 侧的 `wlan_process`，于是死循环，`wlan0` 一直 DOWN。
- 同一时刻 AP（192.168.1.1）在线、主机的 WiFi 正常 → 不是 AP 掉线导致的，也不像掉电（掉电会更早断 USB）。
- 这台机器之前也出现过「同一镜像先稳 13 分钟再崩」，说明作者补丁只是**降低概率**，没根除。

因此：自编译 7.2.3 内核**不解决**这个崩溃（内核源码与作者一致）。要根除得从这几条线走：

1. 找出触发条件（崩溃前的最后一条 ath10k/wpa 动作：扫描？省电切换？P2P？）；
2. 关掉 `r11s-wifi-powersave.service`，并给 `ath10k` 加 `no_p2p`/禁 scan-offload 之类的规避；
3. 崩溃后**重启 modem PD（`msm/modem/wlan_pd`）**而不是只让 ath10k recovery —— 需要 PDR 客户端做 full PD restart；
4. 换 WLFW 固件版本（`/lib/firmware/ath10k/WCN3990/hw1.0/` 下的 `wlanmdsp.mbn`）。

## 9. 电量计修复（2026-11-01）

**症状**：`/sys/class/power_supply/bq27541-0/` 下 `voltage_now=1.775 V`、
`temp=-208 ℃`、`charge_full=65534 mAh`、`capacity=1333` —— 全是垃圾值。

**根因**：DTS 里把芯片声明成了 `ti,bq27541`，但用 i2c 读 `Control(0x0001)`
得到 **DeviceType = 0x0421**，即 **BQ27441**（bq27541 应该是 0x0541）。
型号不对 → `bq27xxx_battery` 用了错误的寄存器映射：

| 寄存器 | 实测值 | bq27541 映射（错） | bq27421/27441 映射（对） |
|---|---|---|---|
| 0x02 | 3097 | Temp → -208 ℃ | 温度 **36.2 ℃** |
| 0x04 | 4233 | Flags | 电压 **4.233 V** |
| 0x08 | 1775 | Volt → 1.775 V | 标称可用容量 1775 mAh |
| 0x0c | 1509 | NAC | 剩余容量 1509 mAh |
| 0x0e | 1513 | FCC | 满充容量 1513 mAh |
| 0x1c | 100 | 未用 | SOC **100 %** |
| 0x3c | 3150 | 设计容量（碰巧对） | 设计容量 3150 mAh |

**修复**（`sdm660-oppo-r11s.dts`）：

```dts
fuel-gauge@55 {
	compatible = "ti,bq27441";   /* 原来是 ti,bq27541 */
	reg = <0x55>;
};
```

镜像：`wifi-port/selfbuilt-723-battfix-boot.img`
md5 `26b3e31683dc3dbe8ceac6ff62281a79`（内核不变，只改 DTB）

**修复后**：`bq27441-0` 提供 voltage 4.233 V、temp 36.2 ℃、capacity 100 %、
design 3150 mAh；UPower 正确识别（`battery_bq27441_0`，vendor=Texas Instruments）。

**遗留**：`charge_full`（FCC）= 1513 mAh 是芯片上次学习到的值，远小于设计
3150 mAh，所以 UPower 的 `energy-full` 显示 7.51 Wh / 设计 13.33 Wh。
做一次完整充放电循环芯片会重新学习（不影响 SOC% 与电压/温度）。
另外 `pm660_charger` 的 `monitored-battery` 仍指向被 disable 的 `pm660_fg`，
所以充电限流走的是驱动默认 1.5 A；要接过来可以把 profile 移到电量计节点。

## 10. GPU（Adreno 512）修复（2026-11-01）

**症状**：开机日志刷屏

```
msm_dpu c901000.display-controller: [drm:adreno_request_fw] *ERROR* failed to load a530_pm4.fw
msm_dpu c901000.display-controller: Direct firmware load for qcom/a530_pm4.fw failed with error -2
```

GPU 完全没起来（只有空的 `/dev/dri`），GNOME 只能软件渲染。

### 缺失的固件（两个来源都缺）

`/lib/firmware/qcom/` 下只有一个 modem.*，没有任何 Adreno 固件。需要：

| 文件 | 作用 |
|---|---|
| `qcom/a530_pm4.fw` | PM4 微码 |
| `qcom/a530_pfp.fw` | PFP 微码 |
| `qcom/a512_zap.mdt` + `.b00/.b01/.b02`（+`.elf`） | ZAP shader（Adreno 512 的签名 shader） |

来源：工作区里的 `r11s/pmos-firmware.tar.gz`（就在 `pmos-firmware/lib/firmware/qcom/` 下）。

```sh
tar xzf pmos-firmware.tar.gz -C /tmp
scp /tmp/pmos-firmware/lib/firmware/qcom/{a530_pm4.fw,a530_pfp.fw,a512_zap.*} \
    root@<ip>:/lib/firmware/qcom/
```

### ZAP shader 的格式坑

底座 `sdm660-xiaomi-jason.dts` 里 zap-shader 节点写的是

```dts
firmware-name = "a512_zap.mbn";   /* Android /vendor/firmware 的单文件签名镜像 */
```

而 mainline 固件包是 `.mdt` + 分段格式。驱动走 `request_firmware_direct(fwname)`，
所以会去找 `/lib/firmware/a512_zap.mbn` → `Unable to load a512_zap.mbn`
→ `gpu hw init failed: -2`（`/dev/dri` 里能看到 card0 但 GPU 不可用）。

**修复**（`sdm660-oppo-r11s.dts` 新增覆盖）：

```dts
&adreno_gpu_zap {
	firmware-name = "qcom/a512_zap.mdt";
};
```

### 修复后

```
/dev/dri/card0, /dev/dri/renderD128
OpenGL renderer: FD512 (freedreno),  GL 3.1 Core / GLES 3.1, Mesa 25.0.7
devfreq 5000000.gpu: 19200000 160000000 266000000 370000000 465000000 588000000
trans_stat: 21 次频率切换（GNOME Shell 在用）
```

镜像：`wifi-port/selfbuilt-723-gpufix-boot.img`
md5 `0df0ff873dc47e1088b4e4c9879e7421`（内核不变，只改 DTB + 加固件文件）

### 注意

- **Vulkan 用不了**：Turnip 只支持 a6xx+，日志里的
  `Turnip Adreno (TM) 512 is unsupported (VK_ERROR_INITIALIZATION_FAILED)` 是**预期的**，
  不影响 OpenGL/GLES。
- **屏幕仍然不亮**：那是 DPU/面板驱动的事（MDP5 + DSI panel），和 GPU 是两条独立链路。
  但 GPU 起来后，远程桌面/软件渲染的性能会好很多（mutter 能拿到硬件 EGL 上下文）。

### GPU 实测结论（2026-11-01 下午）：**会 hang，已禁用**

装上固件、GPU 初始化成功之后，**gnome-shell 一用 GPU 就把整机拖死**：

```
09:13:19  gnome-shell: Integrated GPU /dev/dri/renderD128 selected as primary
09:16:03  [drm:adreno_idle] *ERROR* 05010200: timeout waiting to drain ringbuffer 0 rptr/wptr = 80/9
09:16:03  msm_dpu: CP | opcode error | possible opcode=0x00000000
09:16:03  [drm:a5xx_irq] *ERROR* gpu fault ring 0 fence 612 status 800001C1 rb 0080/003e
09:16:03  [drm:recover_worker] *ERROR* 05010200: hangcheck recover!
09:16:03  [drm:recover_worker] *ERROR* offending task: gnome-shell
09:16:54  watchdog: Watchdog detected hard LOCKUP on cpu 3
```

即 **Adreno 512 真的 GPU hang**（Hangcheck 报 fault、CP opcode 错误），
hangcheck 恢复失败 → 50 秒后一个 CPU 被拖成硬锁死 → 全靠硬件看门狗复位救回来。

注意：这次是 **gdm greeter（Debian-gdm 用户）**用的 GPU —— logind 会给"坐在座位上"的
会话自动下发 DRM 设备 ACL，所以"把普通用户移出 render 组"挡不住它。

**处置**：把 GPU 固件移除（备份在 `wifi-port/gpu-firmware/gpu-fw.tar.gz`），
驱动加载失败 → 没人用得了 GPU → 回到之前实测稳定 6.3 小时的状态。

```sh
# 恢复 GPU（会重新引入 hang 风险）
tar xzf wifi-port/gpu-firmware/gpu-fw.tar.gz -C /lib/firmware/qcom/ && reboot
```

**结论**：`eglinfo` 能跑只能说明"离屏 GL 可用"，不代表桌面可用。
（上面第 2 条假设后来被推翻了 —— 见 §11、§12：换屏后 DSI 输出完全正常，
GPU 也能正常扫描输出，问题被定位在 **mutter/GNOME Shell 这一层**。）

---

## 11. 屏幕方向：180° 倒装面板（2026-11-01 晚）

换掉坏面板后屏幕能亮了，但**整屏上下颠倒**（面板物理倒装，r11s 就是这种）。两层都要治：

| 层 | 修法 |
|---|---|
| 内核 framebuffer console（开机刷屏） | 内核 cmdline 加 `fbcon=rotate:2`（需 `CONFIG_FRAMEBUFFER_CONSOLE_ROTATION=y`） |
| GNOME / gdm 桌面 | 两个用户各写一份 `monitors.xml`，内容 `<rotation>upside_down</rotation>` |

```sh
# 桌面（普通用户 + greeter 都要，缺一个就会在登录界面↔桌面之间来回翻转）
/home/maoist/.config/monitors.xml
/var/lib/gdm3/.config/monitors.xml
```

坑：

- `xrandr` / `wlr-randr` 在 GNOME Wayland 下都改不动（mutter 自己管）。
- mutter **不会**自动应用 `drm_connector` 的 `panel orientation` 属性（DTB 里设了
  `Upside Down`，mutter 48 仍按 normal 合成），所以必须显式写 `monitors.xml`。
- `monitors.xml` 里写 `normal` 会让桌面变成颠倒的 —— 这正是"控制台对、桌面错"的典型表现。
- 改完要 `systemctl restart gdm`（或重新登录）才生效。

镜像：`wifi-port/current-boot-fbcon.img`
md5 `a868a42bbe0b5d16f3b15d5f06e6de83`（cmdline 里带 `fbcon=rotate:2`）

---

## 12. GPU 结论定稿 + postmarketOS 官方口径（2026-11-01 深夜）

### 12.1 决定性实验：weston 用 GPU 是好的

在装回 Adreno 固件、屏幕已正常的前提下，绕过 GNOME 直接跑：

```sh
weston --backend=drm-backend.so
# → GL ES 3.1 - Using GL renderer
# → Output 'DSI-1' enabled
# → 背景和终端窗口都正常渲染，无撕裂、无 fault
```

**即 a5xx 驱动 + freedreno + DRM 扫描输出这条链路是通的。**
hang 只发生在 **GNOME Shell / mutter 的合成路径**上。结论是"mutter 太挑"，不是"这台机器的 GPU 不能用"。

### 12.2 postmarketOS wiki 怎么说（SDM660 页面）

wiki 上**没有 OPPO R11s 的设备页**（SDM660 分类 29 台设备，没有 OPPO R11/R11s/R11t），
即这台机器在 pmOS 官方属于"未支持"，只有社区 fork。SoC 页面
[Qualcomm Snapdragon 660/630/636](https://wiki.postmarketos.org/wiki/Qualcomm_Snapdragon_660/630/636_(SDM660/SDM630/SDM636))
的 SDM660 状态表：

| 项 | 状态 | 说明 |
|---|---|---|
| display | **Y** | 660/630/636 全部机器都能用 DRM/MSM 出图（command/video mode 都行），MDSS/MDP/DPU 在 mainline |
| gpu | **P** | mainline adreno 驱动支持 A508/509/512；**mesa freedreno 侧更差**：A508 有渲染花屏（mesa#8442），A509/A512 花屏少很多 |
| — | — | **A5xx 在 mesa 里没有 Vulkan**（mesa#5491）→ 我们日志里的 Turnip 初始化失败是预期行为 |
| — | — | GPU 调频"部分修好"，在 sdm660-mainline fork 里，官方说法是随 6.14.x 进 pmaports |
| suspend | **N** | 与实测一致：SDM660 mainline **不支持 suspend** → mask 掉 sleep/suspend 是正确做法，不是权宜之计 |
| wifi | Y | `ath10k_snoc`，**前提是 modem 活着**；固件 `wlanmdsp.mbn` **按机型/供应商签名** |
| modem | P | 多数机型能用但会崩；**modem 崩 → WiFi 一起断**（= 我们的 WLFW 崩溃）；反复重启会把机器烤热 → 崩了就停 `rmtfs` |
| cpu | P | 没有 CPU 调频；**缺 cluster interconnect 调压，8 核反而比 4 核慢** → 官方建议先用 4 核 |
| camera / gps | P / N | camera 部分可用，gps 全无 |

wiki 还点名了和我们一模一样的 WiFi 已知问题：
[sdm660-mainline/linux#75](https://github.com/sdm660-mainline/linux/issues/75) ——
手动断开 WiFi 或走出 AP 覆盖范围后会坏到重启为止。

### 12.3 我们这棵树缺的正是社区后来补的 GPU 补丁

sdm660-mainline 在 2026-10 收了一批 a5xx 修复（issue #201 / #226 / #238，均已 closed）：

| 补丁 | 作用 |
|---|---|
| `drm/msm/a5xx: Update RB w-pointer under a lock` | 把 `REG_A5XX_CP_RB_WPTR` 写入挪进 `preempt_lock`，防止 submit 与 preempt 竞争时写回旧 wptr → **CP opcode error / ringbuffer 排不空** |
| `a5xx-no-gpmu`（Dmitry "no GPMU registers"） | GPU 挂掉后做 fault dump 时不再碰 GPMU 寄存器 → **避免 "GPU fault 之后连锁 hard lockup"**（正是我们看到的 50 秒后 CPU 硬锁死） |
| `msm-fix-export`（替换作者 fork 里的 `11eceeb`） | 修 iommu fault / 导出问题，能正常登录、开关窗口 |
| `a5xx-gpu-pm-v2` 系列 | 修挂起/恢复后的 GPU stall（对我们没用，我们不用 suspend） |
| mesa [MR 45465](https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/45465) | freedreno 侧的花屏/文本缺失修复 |

**核对过我们的 7.2.3 树**：`drivers/gpu/drm/msm/adreno/a5xx_gpu.c` 第 63 行
`gpu_write(gpu, REG_A5XX_CP_RB_WPTR, wptr);` **仍在 `spin_unlock_irqrestore` 之后**，
即 wptr 锁补丁**没进**这棵树 —— 这正是我们 hang 现场
（`timeout waiting to drain ringbuffer 0 rptr/wptr = 80/9` + `CP | opcode error`）最可疑的竞争点。

**因此**：以后想再赌一次 GPU，正确顺序是先挑上面 1/2/3 三个内核补丁（可选再升 mesa），
而不是像之前那样装了固件就上 mutter。当前保持软件渲染。

### 12.4 现在这版（软件渲染）验收状态

- 内核 `7.2.3-sdm660-Nan5heng`，cmdline 带 `fbcon=rotate:2`
- `/lib/firmware/qcom/` 里 **没有任何 Adreno 固件**（`dmesg | grep -c 'qcom/a530'` = 0）→ GPU 永不被用
- weston 已卸载，`/etc/environment` 已删除（不再有全局 `FD_MESA_DEBUG` 之类强制项）
- `gbm renderer for '/dev/dri/card0'`，DSI-1 connected
- gdm / NetworkManager / r11s-wifi / ssh / gnome-remote-desktop 全部 active，0 次崩溃

---

## 13. 打上社区那批 a5xx 补丁（2026-11-06）

按 §12.3 的清单，从 `sdm660-mainline/linux`（分支 `qcom-sdm660-7.2.y`，
和我们同为 7.2 底座）取 5 个提交，全部 `patch -p1` 干净应用（只有行号偏移，无 fuzz 冲突）：

| 提交 | 标题 | 改的文件 |
|---|---|---|
| `45b54a7c4c87` | `drm/msm/a5xx: Write CP_RB_WPTR under the ring's preempt_lock` | `a5xx_gpu.c` `a5xx_preempt.c` |
| `65ad6c39bed6` | `drm/msm/a5xx: Add hangcheck progress detection` | `a5xx_gpu.c` `a5xx_gpu.h` |
| `102afe5122a1` | `drm/msm/a5xx: don't read the GPMU registers on GPUs without a GPMU` | `a5xx_gpu.c` |
| `be8062b9b02a` | `drm/msm/a5xx: Reset the GPU when resuming it` | `a5xx_gpu.c` `msm_gpu.h` `msm_gpu_devfreq.c` |
| `b63149ee8311` | `drm/msm/a5xx: Hold a CPU latency request while the GPU is powered` | `a5xx_catalog.c` `a5xx_gpu.c` `a5xx_gpu.h` `adreno_gpu.h` |

每个补丁针对我们哪一个症状：

1. **wptr 锁**：`a5xx_flush()` 与 `update_wptr()` 都在锁内读 wptr、锁外写 `CP_RB_WPTR`，
   竞争时后写的可能是旧值 → CP 认为 ring 快满了 → 执行上一轮的残留命令
   → 我们看到的 `CP | opcode error | possible opcode=0x00000000`。
2. **GPMU 寄存器**：A512 没有 GPMU（只有 a530/a540 有），crashdump 去读 0xa800-0xac60
   这段会**复位整个 SoC** —— 正是"GPU fault → 50 秒后 CPU 硬锁死 → 看门狗重启"。
3. **resume 时软复位 GPU**：SDM660 的 GX 电源域挂在 SMMU 上，GPU 运行时挂起后 GX 可能没断电，
   CP 还留着旧的 rptr，`hw_init()` 却把 ring 倒回开头 → CP 从旧位置继续执行 → hang。
   补丁里的现象串就是我们日志里的那句
   `timeout waiting to drain ringbuffer 0 rptr/wptr = 23/C`（我们是 `80/9`）。
   顺带补 `msm_devfreq_resample_busy()`，否则复位把忙计数清零会让 devfreq 算出回绕、把频率钉在最高。
4. **hangcheck 进度检测**：A5xx 没有 progress 回调，长 dispatch 会被误判成 hung 而复位；
   现在改用 CP IB1/IB2 状态 + SP0 的 `PERF_SP_ALU_WORKING_CYCLES` 计数判断是否还在动。
5. **CPU latency QoS**：GPU 上电期间向 PM QoS 申请 518 µs（a512 的下游值），
   防止 CPU idle governor 把 SoC 拖进 cluster/system 级掉电（GPU 中断没有 MPM 唤醒路由，
   掉电期间提交会 stall 到 hangcheck 触发）。

编译/打包（工具链同 §2）：

```sh
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) Image.gz qcom/sdm660-oppo-r11s.dtb
cat arch/arm64/boot/Image.gz arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb > /tmp/Image.gz-dtb.a5xx
python3 /home/maoist/r11s/r11s/pack_boot.py \
	--reference /home/maoist/r11s/r11s/wifi-port/current-boot-fbcon.img \
	--kernel /tmp/Image.gz-dtb.a5xx \
	--out /home/maoist/r11s/r11s/wifi-port/selfbuilt-723-a5xxfix-boot.img
```

- 版本串**不变**（`7.2.3-sdm660-Nan5heng`）→ 现有 `.ko` 继续可用
- 镜像 `wifi-port/selfbuilt-723-a5xxfix-boot.img`，md5 `5b4a511c2a529236235a817042759df3`
  15 118 336 字节，cmdline 保留 `fbcon=rotate:2`
- 符号核对：`System.map` 里有 `a5xx_progress` 和 `msm_devfreq_resample_busy`

### 13.1 配套的"GPU 保险丝"：`r11s-gpu-fault-guard.service`

远程机器上赌 GPU 需要一条退路，所以加了 `deploy/usr/lib/r11s/gpu-fault-guard.sh`
（`deploy/etc/systemd/system/r11s-gpu-fault-guard.service`，`WantedBy=multi-user.target`）：

- `dmesg -w` 盯着 `gpu fault` / `hangcheck recover` / `drain ringbuffer` / `opcode error`
- 命中后立刻 `systemctl stop gdm`（让 mutter 松开 GPU，给 hangcheck 一次复位机会）
  **并把 Adreno 固件挪到 `/var/lib/r11s/gpu-fault-guard/`** → 即使这次直接硬锁死被看门狗复位，
  **下次开机一定是软件渲染**，不会卡在 hang/重启循环里
- 另外记一个开机计数：连着第 4 次带固件启动（说明前几次都没活到 guard 反应）就主动收工
- 启动后 10 分钟没出事就把计数清零
- 日志：`/var/log/r11s-gpu-guard.log`

自测过：往 `/dev/kmsg` 写一行假的 `a5xx_irq gpu fault`，8 秒内完成
"停 gdm + 挪固件"，随后手动还原固件、`systemctl start gdm`，一切复原。

---

## 14. GPU 实测结论：hang 修好了，只剩壁纸画不出来（2026-11-06 02:20）

刷入 `selfbuilt-723-a5xxfix-boot.img` + 装回 Adreno 固件后：

| 项 | 结果 |
|---|---|
| GPU hang | **没了**。之前开机 3 分钟内必出 `CP opcode error` + hard lockup，现在累计 >30 分钟、重启 2 次，`gpu fault / hangcheck / opcode error / drain ringbuffer` 计数 **0** |
| 合成器 | `gnome-shell: GPU /dev/dri/card0 selected primary from builtin panel presence`，`Created gbm renderer for '/dev/dri/card0'` |
| 调频 | `5000000.gpu` 在 588/465/370/266/192 MHz 之间正常切换，空闲 19.2 MHz |
| **负载** | 软件渲染时 load average ≈ 3.0；GPU 合成后 **≈ 0.31**（相差一个数量级），温度 35–46 ℃ |
| 窗口渲染 | **正常**。打开 `gnome-calculator` 后截图，窗口是一整块亮色、按键文字清晰 |
| 顶栏/图标 | 正常 |
| **壁纸** | **画不出来**（见下） |

### 14.1 壁纸这条路是坏的（本机确认的唯一缺陷）

用 `gnome-screenshot` + 逐像素分析（把 PNG 解码成亮度/颜色网格）做的对照实验：

| 实验 | 结果 |
|---|---|
| 壁纸换成自造 1080×2160 纯绿 PNG | 桌面区域**没有一个绿色像素**，仍是 (31,31,35) |
| `picture-options` 依次 scaled / stretched / centered / zoom | 四张截图**逐字节相同** → 这条路径根本没绘制 |
| 换成 `/usr/share/backgrounds/gnome/adwaita-l.jpg` | 同样不显示 |
| `picture-uri` 清空 + `primary-color '#ff0000'` + `shading solid` | **整屏变红** (158,22,23) → 背景 actor 和纯色填充是好的 |
| `picture-uri` 清空 + `shading vertical` 双色渐变 | 黑屏 → 渐变着色器也不可用 |

结论：**mutter 的"图片/渐变背景"在 a5xx 上产出黑**，纯色填充正常。
大概率是背景那条大纹理（mipmap + 自定义 GLSL snippet，或 `MetaBackgroundCache` 的离屏缓存）
在 freedreno a5xx 上失效；属于 mesa 侧问题，不是内核 hang 的残留。
**处置**：整机默认改用纯色背景，写进 dconf 系统默认（对 maoist 和 gdm greeter 都生效）：

```sh
# /etc/dconf/profile/user   → user-db:user / system-db:local
# /etc/dconf/profile/gdm    → user-db:user / system-db:gdm / system-db:local
# /etc/dconf/db/local.d/50-r11s-background
[org/gnome/desktop/background]
picture-uri=""
picture-uri-dark=""
primary-color="#1e1e24"
secondary-color="#1e1e24"
color-shading-type="solid"
```

### 14.2 两个测量上的坑（别被它们骗了）

1. **mutter 的截图接口不稳定**：同一时刻连拍两张，可能返回 **14074 字节的纯黑 PNG**
   （解码后 1080×2160 全 0）。所以"截图是黑的"不等于"屏幕是黑的"，
   必须连拍多张、看文件大小（有内容的 20–130 KB）并且至少隔几秒。
2. **普通进程读不到合成器正在扫描的 framebuffer**：
   写了 `wifi-port/tools/drmdump.py`（DRM ioctl 直读 CRTC 的 fb + mmap dma-buf），
   但 `GETFB2` 对"别的进程创建的 fb"返回 ENOENT（内核按 `fb->filp` 做归属校验），
   只有 compositor 自己或 master 能读。所以扫描输出取证只能靠 compositor 自己的截图接口。

另外 `modetest -c -p` 可以确认有没有在扫描输出：用户会话里曾出现
`CRTC 68 fb=0`（没有扫描输出、面板保持旧帧）的情况，那是 mutter 掉 master 后的假象，
重启 gdm 即恢复；**不要把它当成渲染 bug**。

### 14.3 GPU 阶段的配置（**已于 02:21 撤回，见 §15**）

- 内核 `7.2.3-sdm660-Nan5heng`（含 §13 的 5 个 a5xx 补丁），cmdline 带 `fbcon=rotate:2`
- `/lib/firmware/qcom/` 有 A512 固件（`a530_pm4.fw` / `a530_pfp.fw` / `a512_zap.mdt|b00|b01|b02|elf`）
- GNOME 走 GPU 合成，壁纸=纯色 `#1e1e24`
- `idle-delay=0`、`sleep-inactive-*-type=nothing`（测试期不自动熄屏）
- `r11s-gpu-fault-guard.service` 待命（真出 fault 会自动停 gdm + 挪走固件）
- 回软件渲染：`mv /lib/firmware/qcom/a530_p*.fw /lib/firmware/qcom/a512_zap.* /var/lib/r11s/gpu-fault-guard/` + 重启，
  或 `dd if=/root/boot-backup/current-boot-fbcon.img of=/dev/mmcblk1p21 bs=1M conv=fsync`

### 14.4 还没做的

- **发布包里的 `boot.img` 还是旧内核**（不含这 5 个 GPU 补丁）。
  要出带 GPU 的新镜像，得重跑 §13 的打包并把 `release/boot.img`、`release/SHA256SUMS` 一起换掉。
- mesa 侧那条壁纸 bug 可以盯着 `sdm660-mainline/linux` 和 mesa 的 a5xx 修复（MR 45465 方向）。


---

## 15. 结论：GPU 阶段结束，回到软件渲染（2026-11-06 02:21）

即使把壁纸降级成纯色，实际用起来仍然不稳（用户观感：纯色桌面也不可靠），
所以撤回到"软件渲染 + 正常壁纸"这套已知稳定的状态。

撤回动作（**内核没换，还是带 §13 补丁的版本**；没固件时 GPU 根本不会 hw init，
补丁等于不生效，因此不需要重新刷 boot 分区）：

```sh
# 1) Adreno 固件挪到保险丝目录（想再试 GPU 就 mv 回来 + 重启）
for f in a530_pm4.fw a530_pfp.fw a512_zap.mdt a512_zap.b00 a512_zap.b01 a512_zap.b02 a512_zap.elf; do
	mv -f /lib/firmware/qcom/$f /var/lib/r11s/gpu-fault-guard/
done
# 2) 壁纸恢复（dconf 系统默认 + 用户 gsettings 都改回来）
#    /etc/dconf/db/local.d/50-r11s-background → picture-uri=ceratopsian gnome-background.xml
#    primary-color #ffffff / shading solid / picture-options zoom
dconf update
# 3) 用户侧 gsettings reset（picture-uri、picture-options、idle-delay、sleep-inactive-*）
# 4) systemctl reboot
```

重启后核对：

| 检查 | 结果 |
|---|---|
| `/lib/firmware/qcom` 里 `a530|a512` 文件数 | **0** |
| 内核日志里 `a530_pm4` 相关 | 48 条（全是加载失败 → GPU 不初始化，符合预期） |
| `gnome-shell: Created gbm renderer` + Turnip `could not get GPU ID` | 软件渲染路径 |
| 截图（351 KB，颜色随壁纸变化） | **壁纸回来了**（软件渲染下 (36,63,79)/(37,79,104) 这类蓝绿渐变） |
| 服务 | gdm / NetworkManager / r11s-wifi / ssh / RDP / guard 全 active |

代价与现状：load average 3.1（GPU 时 0.34），温度正常；`idle-delay` 回到 300 s 默认。

**想再试 GPU**（一句话）：`mv /var/lib/r11s/gpu-fault-guard/a5*.{fw,mdt} ... /lib/firmware/qcom/` + 重启，
`r11s-gpu-fault-guard.service` 仍会在出 fault 时自动停 gdm 并再次挪走固件。

---

## 16. GPU 复活：真凶是 a5xx 的硬件 blitter（2026-11-06 20:10）

### 16.1 结论

**Adreno 512 的 GPU 渲染本来就能用**（`glxinfo -B` = `FD512`、`gpu-irq` 数千次、
devfreq 上千次切换、ringbuffer 的 `last-fence == retired-fence`、`gpu fault` 计数 0）。
之前"黑桌面"的真正原因不是驱动 hang，也不是 mutter、更不是 GTK 的 ngl 渲染器：

> **freedreno 在 a5xx 上的硬件 2D blitter 引擎有 bug。** mutter 用它做局部拷贝/更新时，
> 那些"不是每帧都重绘"的区域内容会丢失 —— 顶栏（时钟每秒重绘）和窗口（有自己的脏区）正常，
> **只画一次的壁纸就黑掉、截图（同样走拷贝路径）变纯黑**。

修复只要一行环境变量：

```sh
# /etc/environment
FD_MESA_DEBUG=noblit      # 禁用硬件 blitter，Mesa 回退到 3D 引擎
```

### 16.2 怎么定位到的（这次是完整证据链）

| 步骤 | 证据 |
|---|---|
| 1. 建立软件渲染基线 | `wifi-port/tools/gpu-diag.sh` 采集：renderer=`llvmpipe`、`gpu-irq` 计数 **0**、devfreq 切换 **0**、debugfs `gpu` 为空、截图 56 KB 正常壁纸 |
| 2. 装回固件重启后再采集 | renderer=`FD512`、`Accelerated: yes`、`gpu-irq`=3269、devfreq 249 次切换、`revision: 512 (05010200)`、fence 全部 retire、fault 0 |
| 3. 排除"离屏渲染坏" | 自己写 `tools/fbotest.py`：EGL/GBM surfaceless 上下文里往 FBO（renderbuffer 和 texture 两种附着）画红色再 `glReadPixels` → 两次都精确返回 `(255,0,0,255)`，**离屏渲染没问题** |
| 4. 排除"GTK 渲染器" | `libgtk-4-1` = **4.18.6**，旧 `gl` 渲染器已被上游删除（只剩 `ngl`/`vulkan`/`cairo`），且桌面背景是 mutter 用 Cogl 画的，不经过 GSK |
| 5. 发现"只画一次的内容会消失" | 改壁纸设置（强制整屏重绘）后截图瞬间变成 494 KB 正常壁纸，**几秒后又变回 14074 字节纯黑** → 不是渲染错，是内容没被保留 |
| 6. 排除 buffer-age 与 modifier | `MUTTER_DEBUG=use-shadowfb` / `disable-client-modifiers` / `disable-modifiers` / `damage` 全部无效；`FD_MESA_DEBUG=noubwc`、`notile` 也无效 |
| 7. 命中 | **`FD_MESA_DEBUG=noblit`**：截图立刻 429 KB、桌面采样 (36,61,76) 蓝绿渐变 = 壁纸回来了 |

### 16.3 现在的 GPU 模式配置

```sh
# /etc/environment  —— 只有这一行
FD_MESA_DEBUG=noblit
```

- 内核仍是带 §13 那 5 个 a5xx 补丁的 `7.2.3-sdm660-Nan5heng`
- `/lib/firmware/qcom/` 放 A512 固件（7 个文件）；`r11s-gpu-fault-guard.service` 继续待命
- 软件渲染模式则是：删掉这一行、换成 `GSK_RENDERER=cairo`（软件渲染实测省一半 CPU）
- 已固化到仓库：`wifi-port/deploy/etc/environment`

### 16.4 边界

- 这个 blitter bug 是 **mesa/freedreno 侧**的，`noblit` 只是绕开；上游修好后可以去掉这一行换回更快的路径
- 与 mesa issue 一致：有人早就报告过 a5xx 上 `FD_MESA_DEBUG=noblit` 能改善文字/渲染异常
- Turnip（Vulkan）仍然不支持 a5xx，那条报错是预期的

### 16.5 最终裁定（2026-11-06 20:50）：GPU 仍不可用，回到软件渲染

把 GPU 这轮的问题拆开看，三件事里修好了两件：

| 问题 | 状态 |
|---|---|
| a5xx GPU hang（`CP opcode error` → 硬锁死 → 看门狗重启） | **已修**：§13 的 5 个内核补丁，fault 计数长期 0 |
| 壁纸"只在头几帧存在、随后消失" | **已修**：`FD_MESA_DEBUG=noblit`（绕开 a5xx 的坏 2D blitter） |
| **客户端窗口合成**（白屏 / 乱闪 / 叠出旧帧） | **未解决**：mutter 在 a5xx 上导入/采样客户端缓冲（dmabuf 与 shm 纹理）会产出白块或旧帧 |

第三项试过且无效的开关：`GSK_RENDERER=cairo`（应用改软件渲染，窗口仍白）、
`FD_MESA_DEBUG=noubwc` / `notile` / `nolrz`、`MUTTER_DEBUG=use-shadowfb` /
`disable-modifiers` / `disable-client-modifiers` / `damage`、`MUTTER_DEBUG_KMS_THREAD_TYPE=simple`、
禁用硬件光标。内核侧 `dpu error` / `frame done timeout` / SMMU fault 计数全为 0。

结论：这是 mesa/freedreno 侧更深的问题，需要打 mesa 补丁（类似上游 MR 45465 那类），
Debian 13 的 mesa 25.0.7 没有这些修复。**因此整机回到软件渲染**。

回到软件渲染的动作（已执行）：

```sh
# 1) 固件挪到保险丝目录（想再试 GPU 时 mv 回来 + 重启）
for f in a530_pm4.fw a530_pfp.fw a512_zap.mdt a512_zap.b00 a512_zap.b01 a512_zap.b02 a512_zap.elf; do
	mv -f /lib/firmware/qcom/$f /var/lib/r11s/gpu-fault-guard/
done
# 2) /etc/environment 换回软件渲染调优档
printf 'LP_NUM_THREADS=8\nGALLIUM_DRIVER=llvmpipe\nGSK_RENDERER=cairo\n' > /etc/environment
# 3) 重启
```

重启后核对：renderer=`llvmpipe`、`/lib/firmware/qcom` 无 a5xx 固件（内核日志里 72 条加载失败=预期）、
壁纸正常（截图 100–500 KB）、显示配置 scale 2.0 + upside_down + 逻辑布局、
gdm/NetworkManager/r11s-wifi/ssh/RDP/zram/guard 全 active。

**另外**：实验期间开了 gdm 自动登录（`/etc/gdm3/daemon.conf` 里 `AutomaticLoginEnable=true`、
`AutomaticLogin=maoist`），方便无人在场时迭代；不想要就删掉这两行（或改成 `false`）。

### 16.6 踩过的坑：`/etc/environment` 不是随时生效

`gdm` 进程的环境是**开机时**从 `/etc/environment` 抓取的，`systemctl restart gdm` 不会刷新；
改完 `/etc/environment` 后会话里可能还是旧值（我们就遇到 `GSK_RENDERER=cairo`、
`MUTTER_DEBUG=damage` 这些已删除的变量继续存在，导致白排查了很久）。
**要么重启，要么显式覆盖成想要的值**，不要假设改文件就立刻生效。

### 16.7 GL 版本降级也无效（2026-11-06 21:00）

用户提出"强制 OpenGL ES（`COGL_DRIVER=gles2`）"的设想，核实结果：

- `COGL_DRIVER` 是 Cogl 1.x 的环境变量，mutter 46+ 把 Cogl 内联后**已删除**：
  `libmutter-16.so.0` 里搜不到 `COGL_DRIVER` / `gles2` / 驱动名字符串，设置会被静默忽略。
- GTK4 也没有 `GDK_GL`（只有 `GDK_DEBUG` 的 `gl-debug` / `gl-prefer-gl` / `software`），
  GSK 可用渲染器只有 `ngl`（GL，默认）/ `vulkan` / `cairo`。
- 运行时切 GL/GLES 需要**重新编译 mutter/GTK**，配置层做不到。

退一步测了"等价思路"——把驱动降到更保守的 GL 路径：

```
MESA_GL_VERSION_OVERRIDE=3.0
```

结果：**窗口问题照旧**（设置窗口仍白屏），因此也排除。已回滚。

### 16.8 顺带修掉的坑：GPU 保险丝误杀桌面

回滚过程中出现过一次"关机后 gdm 起不来"：`r11s-gpu-fault-guard.service` 的
"连续第 4 次带固件启动就收工"逻辑把 `boots` 计数器（我们反复重启期间涨上去了）
当成"GPU hang 循环"，于是无条件 `stop gdm` —— 但那时固件早已挪走，根本没有 GPU。
已修：**只有 `$FW/a530_pm4.fw` 真的存在时才停桌面**，否则把计数清零继续。
脚本同步更新到 `wifi-port/deploy/usr/lib/r11s/gpu-fault-guard.sh`。

### 16.9 最终状态（软件渲染，21:00 核对）

| 项 | 值 |
|---|---|
| renderer | `llvmpipe (LLVM 19.1.7, 128 bits)`，`Accelerated: no` |
| 固件 | `/lib/firmware/qcom` 0 个；`/var/lib/r11s/gpu-fault-guard` 7 个（随时可装回） |
| 环境 | `LP_NUM_THREADS=8`、`GALLIUM_DRIVER=llvmpipe`、`GSK_RENDERER=cairo` |
| 显示 | scale 2.0、transform=2（upside_down）、logical 布局 |
| 壁纸 | 正常（截图 350 KB） |
| 服务 | gdm / NetworkManager / r11s-wifi / ssh / **gnome-remote-desktop(3389 在听)** / zramswap / guard 全 active |
| GPU | 未使用（内核日志里 `a530_pm4` 加载失败为预期） |

---

## 17. 移植 mesa 的 a5xx 修复（MR 45465）——把白窗修好，但旧帧问题仍在（2026-11-08）

### 17.1 这个修复是什么

[mesa MR 45465](https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/45465)
"freedreno/a5xx: Reload textures, SSBOs and images after the program"（作者 fakio，2026-10-26 merged）：

> 带 binning 时，**GTK4 和 Firefox 里的文字会被画成实心块**；`fd5_program_emit()` 写
> `HLSQ_UPDATE_CNTL` 会丢弃此前加载但还没被 draw 用到的 texture/SSBO/image 状态，
> 而旧代码只在"绑定变化"时才重载 → **换程序后的那次 draw 会采样到过期状态**。

补丁只有 5 行：在 `fd5_emit_state()` 里 `bool reload = dirty & FD_DIRTY_PROG;`，
把 4 处 `dirty_shader[...] & FD_DIRTY_SHADER_*` 条件改成 `reload || (...)`。

**落版情况（逐个 tag 核对 `fd5_emit.c`）**：25.0.7（trixie）❌、26.1.6（trixie-backports）❌、
**26.2.6（sid / 26.2 稳定分支）✅**、26.3.0-rc3（main）✅。

### 17.2 在手机上自己编带补丁的 mesa（成功）

选择"本地编译"而不是"装 sid 的 26.2.6"，因为后者硬依赖 **glibc 2.43 + libllvm22**（会连带升 27 个包）。

```sh
# 1) 源码（trixie 的 25.0.7 + debian/）
tar xf mesa_25.0.7.orig.tar.xz && cd mesa-25.0.7 && tar xf ../mesa_25.0.7-2+deb13u1.debian.tar.xz
# 2) 打补丁（脚本 tools/apply_a5xx_fix.py，适配 25.0.7 的 PIPE_SHADER_* 命名）
python3 apply_a5xx_fix.py src/gallium/drivers/freedreno/a5xx/fd5_emit.c
# 3) 版本号必须对齐 Debian（loader 会校验接口版本串！）
printf '25.0.7-2+deb13u1\n' > VERSION
# 4) 只编 freedreno+softpipe，不要 llvm/vulkan（省掉 1GB+ 依赖和几小时）
meson setup build --wrap-mode=nodownload --buildtype=release --prefix=/usr \
  -Dplatforms=x11,wayland -Dgallium-drivers=freedreno,softpipe -Dvulkan-drivers= \
  -Dllvm=disabled -Dglx=dri -Degl=enabled -Dgles1=disabled -Dgles2=enabled -Dgbm=enabled \
  -Dgallium-va=disabled -Dgallium-vdpau=disabled -Dgallium-xa=disabled -Dvideo-codecs=
ninja -C build -j6        # 1313 步，SDM660 上约 15 分钟
# 5) 替换（原文件已备份）
cp build/src/gallium/targets/dri/libgallium-25.0.7-2+deb13u1.so \
   /usr/lib/aarch64-linux-gnu/libgallium-25.0.7-2+deb13u1.so
```

- 依赖：`meson ninja-build build-essential dpkg-dev bison flex python3-mako libdrm-dev
  libwayland-dev wayland-protocols libwayland-egl-backend-dev libx11-dev libx11-xcb-dev
  libxext-dev libxshmfence-dev libxcb*-dev libxkbcommon-dev zlib1g-dev libzstd-dev
  libelf-dev libsensors-dev libudev-dev`
- 产物：`libgallium-25.0.7-2+deb13u1.so`（20 MB；系统的 35 MB 因为含全部驱动+llvmpipe）
- 备份：`/root/mesa-rollback/libgallium-orig.so`
- **补丁版留档**：`/root/mesa-rollback/libgallium-a5xxfix-MR45465.so`（20 MB，可随时再装上）

### 17.3 结果

| 项 | 结果 |
|---|---|
| GPU 是否在用 | ✅ `glxinfo -B` = `FD512`，`Accelerated: yes`，0 fault |
| **设置窗口白块** | ✅ **修好了**：文字/列表/图标都能渲染（用户确认） |
| 壁纸 | ✅ 正常（还需 `FD_MESA_DEBUG=noblit` 绕开 2D blitter 的坑） |
| **旧帧/闪烁** | ❌ **仍在**：`noblit` / `inorder` / `use-shadowfb` / `simple KMS 线程` 都无效 |
| weston 对照实验 | ⚠️ 不确定：weston 在这套环境里始终不翻页，没法当有效对照 |

### 17.4 显示配置的几个坑（这次踩到的）

1. **`/var/lib/AccountsService/users/maoist` 里的 `Session=`** 决定自动登录进哪个会话。
   被写成 `gnome-xorg` 时 gdm 会起 **Xorg** 会话 —— 而 mutter 的 X11 后端
   （`meta-monitor-manager-xrandr.c`）**固定返回 `layout-mode = PHYSICAL`**，
   并且**不读 `monitors.xml`**、缩放走 RandR 逻辑 → 表现就是"缩放比乱了、方向也不对"。
   正确值：`Session=gnome-wayland`。
2. mutter 48 native 后端在 `meta_monitor_manager_update_logical_state_derived()` 里
   会直接把 `layout_mode` 设为 `PHYSICAL`，所以 D-Bus 上看到 `layout-mode: 2` 是正常的，
   **不要再试图改它**（`ApplyMonitorsConfig` 会回 `Can't set layout mode`）。
3. 整数缩放最可靠的方式是 **`org.gnome.desktop.interface scaling-factor = 2`**（mutter 优先采用），
   而不是指望 `monitors.xml` 里的 `<scale>`。
4. 旋转用 `ApplyMonitorsConfig`（transform=2）应用，再写 `monitors.xml`（逻辑布局 + scale 2 +
   upside_down）给 maoist 和 `Debian-gdm` 各一份，之后 Wayland 会话重启能保持。

### 17.5 最终回滚（软件渲染）

```sh
cp /root/mesa-rollback/libgallium-orig.so /usr/lib/aarch64-linux-gnu/libgallium-25.0.7-2+deb13u1.so
for f in a530_pm4.fw a530_pfp.fw a512_zap.{mdt,b00,b01,b02,elf}; do
	mv -f /lib/firmware/qcom/$f /var/lib/r11s/gpu-fault-guard/
done
printf 'LP_NUM_THREADS=8\nGALLIUM_DRIVER=llvmpipe\nGSK_RENDERER=cairo\n' > /etc/environment
```

核对：renderer=`llvmpipe`、`scaling-factor=2`、`monitors.xml` scale 2 + upside_down、
`Session=gnome-wayland`、RDP/SSH/WiFi/zram 全 active。

### 17.6 清理（2026-11-08 收尾）

实验结束后清掉的东西（用户要求）：

- **卸载**：meson/ninja/bison/flex/build-essential/dpkg-dev 及所有 `-dev` 依赖（含 libdrm-dev、
  libwayland-*、libxcb*-dev、libxkbcommon-dev、zlib1g-dev、libzstd-dev、libelf-dev、libsensors-dev 等）；
  测试工具 mesa-utils、xdotool、gnome-screenshot、weston
- **删除**：`/root/mesa-src`（源码+构建 523 MB）、apt 缓存（1 GB）、设备上 20+ 个临时脚本/诊断目录、日志
- **移除**：临时 apt 源（sid、backports）、`deb-src`、pinning
- **删掉补丁产物**：`/var/lib/r11s/mesa-a5xxfix/`（20 MB；重建方法见 §17.2）
- **精简 boot 备份**：`/root/boot-backup/` 只留 `current-boot-fbcon.img`（151 MB → 15 MB）
- **关掉 gdm 自动登录**（恢复原始 `/etc/gdm3/daemon.conf`，现在停在登录界面 tty1）
- **保留**：`zram-tools`+zram 1.8 GB、软件渲染性能档（`/etc/environment`、dconf、两份 `monitors.xml`、
  `scaling-factor=2`、`Session=gnome-wayland`）、`r11s-gpu-fault-guard` 及其固件备份（60 KB）、
  `gcc/cpp/libc6-dev`（镜像自带，非本次安装）

磁盘：8.7 GB → **6.7 GB**（释放 ~2 GB），39 GB 可用。桌面仍为软件渲染 + Wayland + scale 2 + upside_down。

---

## 18. 决定性对照实验：KDE/KWin 用 GPU 完全正常（2026-11-08 晚）

用户装了 KDE Plasma 6.3.6 后，在 **同一个内核 + 同一套 mesa 25.0.7 + 同一块 a5xx** 上跑 **KWin**：

> **"之前那些问题全部不存在，可以正常渲染"** —— 没有白块、没有文字缺失、没有旧帧/闪烁。

这条把责任彻底钉死了：

| 层 | 结论 |
|---|---|
| 内核 a5xx 驱动 | ✅ 正常（§13 的 5 个补丁把 hang 修掉后，fault 长期 0） |
| mesa/freedreno（25.0.7，未打 MR 45465） | 在 KWin 下够用（白块是 GTK4 客户端侧的表现，KWin 自己的合成不受影响） |
| **mutter / GNOME Shell** | ❌ **问题就在这里**：GPU 合成路径会出白块/旧帧 |
| KWin | ✅ 用 GPU 正常渲染（同一台机器、同一套驱动） |

**这也修正了此前的判断**：不是"a5xx 上不能用 GPU"，而是"**GNOME 的合成器在 a5xx 上不能用 GPU**"。
所以现在有三条路：
1. 保持**软件渲染 + GNOME**（当前状态，稳定）
2. 换 **KDE/KWin + GPU**（渲染正常，但用户认为不适配手机、且屏幕旋转要另配）
3. 等 mutter 侧修（或换非 mutter 的移动合成器，如 phosh? —— phosh 也用 mutter，同样受阻）

### 18.1 同时暴露的问题：GPU 模式下 WiFi 崩溃循环

在 KDE + GPU 模式下，modem 出现 **5 分钟内 40 次**的
`err_qdi.c:459:EX:wlan_process:1:WLAN RT:1079:PC=b00c56a0` 崩溃循环
（modem offline、wlan0 DOWN、温度升到 52℃、load 4+）。

处置（已验证有效）：
```sh
systemctl stop r11s-wifi NetworkManager wpa_supplicant
kill $(pgrep -x diag-router)
systemctl stop rmtfs tqftpserv
# → 崩溃立刻停止（12 秒内 0 次），modem 回到 running
```
回到软件渲染后 WiFi 一次就起来（首次 association 失败，`systemctl restart r11s-wifi` 后正常），0 崩溃。

**判断**：WLFW 崩溃仍是未根除的老风险（§8）；GPU 全速运行时的功耗/电压波动很可能是加剧因素、
但不是唯一原因（KDE 下 QML 全 GPU 合成，负载比 GNOME+llvmpipe 更偏向 GPU）。
排查经验：崩溃循环中**先把 WiFi 用户态停掉**，让 modem 停下来，再决定是重启栈还是回退。

### 18.2 当前状态（20:07 核对）

- 渲染：`llvmpipe`（软件），`GALLIUM_DRIVER=llvmpipe` / `GSK_RENDERER=cairo`，Adreno 固件已挪回保险丝目录
- 会话：GNOME Wayland；显示 scale 2.0 + `uint32 2`（upside_down）
- WiFi：`wlan0 192.168.1.101/24`，NM 连 `yong`，modem 崩溃 0 次
- 服务：gdm / NetworkManager / r11s-wifi / ssh / RDP / zram 全 active
- KDE Plasma 6.3.6 仍安装（约 2.7 GB），`Session=` 已改回 `gnome-wayland`

---

## 19. Phosh（phoc/wlroots）在 GPU 下同样正常 + 卸载 KDE（2026-11-08 晚）

### 19.1 KDE 的定位价值（然后卸载）

用户装 KDE 只为定位问题：**KWin 用 GPU 渲染完全正常（无白块、无旧帧）** —— 见 §18。
确认后按要求卸载：

- 第一轮 `apt purge kde-standard kde-plasma-desktop plasma-desktop plasma-workspace kwin-x11
  kwin-wayland sddm kde-config-sddm kde-baseapps kde-spectacle` + `autoremove --purge`
- 第二轮按模式清掉残留的 KDE 应用/框架（dolphin、konsole、kdepim、kio6、libkf6*、kwallet、
  breeze、kscreen、kirigami…共 185 个）
- 结果：磁盘 9.4 GB → **7.9 GB**
- ⚠️ **副作用（重要）**：卸载 sddm 时把 `/etc/systemd/system/display-manager.service` 符号链接
  一起删了 → 之后开机**没有任何显示管理器启动**（gdm inactive）。
  修复：
  ```sh
  rm -f /etc/systemd/system/display-manager.service
  ln -sf /lib/systemd/system/gdm.service /etc/systemd/system/display-manager.service
  systemctl daemon-reload
  ```
  （`dpkg-reconfigure gdm3` 反而会把链接指到不存在的 `gdm3.service`，别用）

### 19.2 Phosh：第二个"非 mutter 合成器"验证

- 包：`phosh 0.46.0` + `phoc 0.46.0`（wlroots 0.18）+ `squeekboard`；
  会话文件 `/usr/share/wayland-sessions/phosh.desktop` → `Exec=phosh-session`，
  而 `phosh-session` 里 `COMPOSITOR=/usr/bin/phoc` —— **不是 mutter**。
- GPU 模式（固件 + `FD_MESA_DEBUG=noblit`）下启动后：`phoc` 在跑、Xwayland 在跑、
  `gpu-irq` 620+、devfreq 173 次切换、**0 fault**、会话 `wayland`。
- **用户确认：渲染正常，没有白块/旧帧**（第三次独立验证，前两次是 KWin 和纯 GL 测试）。

### 19.3 Phosh 的屏幕方向（面板倒装）

phoc 没有 transform 配置项（`phoc --help` 只有 `-C/-E/-S/-X/-v`，`phoc.ini` 只认 `mode`/`scale`），
而 `wlr-randr` 显示 wlroots 自动把 DSI-1 设成了 **Transform: 180、Scale: 3.0** —— 屏幕是颠倒的。
用 `wlr-randr` 改成 `normal` 后方向正确（用户确认）。

注意两个坑：
- `wlr-randr --transform 0` 报 `invalid transform: 0`，要用 `normal` / `90` / `180` / `270`
- 单独跑 `--transform normal` 会把输出**关掉**（`Enabled: no`），必须跟 `--on` 一起用

持久化（phoc 没有配置项，用会话 autostart）：
`/usr/lib/r11s/phosh-rotate.sh` + `/etc/xdg/autostart/r11s-phosh-rotate.desktop`，
启动后循环尝试 `wlr-randr --output DSI-1 --on --transform normal` 直到 `Transform: normal`。

### 19.4 现在的建议

| 方案 | 渲染 | 适合手机 | 备注 |
|---|---|---|---|
| **GNOME + 软件渲染** | llvmpipe，稳 | 中（桌面版） | 当前/长期可选，CPU 占用高 |
| GNOME + GPU | ❌ 白块/旧帧 | — | mutter 的问题，等上游 |
| KDE/KWin + GPU | ✅ | ❌（桌面版 UI，旋转另配） | 已验证，用户不采用 |
| **Phosh(phoc) + GPU** | ✅ | ✅（移动 UI，带虚拟键盘） | 值得继续用；旋转已解决 |

---

## 20. 闪烁机制实验：概览 vs 主桌面调用对比（2026-11-10 凌晨）

目标：分析 GNOME 在任务概览（不闪）与主桌面（闪）两种状态下调用的差异，定位 mutter GPU 合成的"旧帧/叠加/缺块"伪影。全程 adb/USB 操作（WiFi 按 §18.1 parking 规避崩溃循环）。

### 20.1 实测排除的假设（每条都有直接证据）

| # | 假设 | 实验 | 结果 |
|---|---|---|---|
| 1 | 客户端新缓冲流入/隐式 fence 竞争 | SIGSTOP 冻结全部客户端（含 Xwayland），mutter 自绘（点对话框/拖动）| **仍闪** → 排除 |
| 2 | buffer-age/局部重绘（damage 记账依赖 EGL_BUFFER_AGE）| shim 强制 `eglQuerySurface(BUFFER_AGE)` 返回 0（275 次生效）| **仍闪** → 排除（与 §16.5 旧结论互证）|
| 3 | 内核翻页不等渲染 fence | 给 `msm_atomic_commit_tail` 加 `drm_atomic_helper_wait_for_fences()`，刷 `selfbuilt-723-fencefix-boot.img` | **仍闪** → 排除。**副作用**：提交率 7.8fps→1.3fps（渲染→翻转被串行化），补丁已撤销；内核确实缺这一步（msm/dpu1 全目录零引用 plane fence），上游同类问题值得单独报告 |
| 4 | GMEM/binning 路径 | `FD_MESA_DEBUG=nobin`、`noblit,sysmem` | **仍闪** → 排除 |
| 5 | XR30 10-bit 渲染目标 | 内核 `dpu_hw_catalog.c` 删 2101010 格式条目，mutter 被迫 XR24（debugfs 实证 `format=XR24`），刷 `selfbuilt-723-xr24nofence-boot.img` | **仍闪** → 排除；XR24 补丁保留（无害）|
| 6 | scale=2 + 180° 倒装投影的几何错位 | monitors.xml 改 scale=1 + 无 transform | 该次会话后来发现是 X11 会话，**测试无效待重做** |
| 7 | GL 管线本身（隔离复现器）| 5 个复现器：双纹理蒙版×预乘混合、程序轮换、图集 TexSubImage 搅动、scissor 局部重绘、FBO/blit、VBO+索引、1080×2160 尺寸 | **全部逐像素正确且 150 帧确定性一致** → GL 层洗清 |

### 20.2 mutter 原生呈现路径（新知识，解释了全部钩子扑空）

用户会话的 mutter 48 **不走** `eglSwapBuffers` 也不走 `gbm_surface_lock_front_buffer`——它自管 GBM BO 池：每帧 `drmModeAddFB2`（每帧新 fb id + CLOSEFB）+ `drmModeAtomicCommit` + 每帧 CREATEPROPBLOB（FB_DAMAGE_CLIPS）/DESTROYPROPBLOB + WAIT_VBLANK。greeter 会话反而走 EGL swap 路径（探针在 greeter 能采样、用户会话静默的原因）。Xorg 不参与 Wayland 会话。

### 20.3 重大干扰源：X11 会话混入

02:1x 之后的多次"沉默会话"实为 **X11 会话**（`XDG_SESSION_TYPE=x11`，真 `/usr/lib/xorg/Xorg vt2` 在跑，debugfs fb "allocated by = Xorg"）。AccountsService 虽写 `Session=gnome-wayland`，但登录界面会话选择被记住/回退。X11 后端不读 monitors.xml（§17.4 老坑）。**识别手段：查 `/proc/<shell>/environ` 的 XDG_SESSION_TYPE，别信界面。** 已临时移走 `/usr/share/xsessions` 强制 Wayland（后恢复）。若 Wayland 会话起不来 gdm 会静默回落 X11——排查时务必先验会话类型。

### 20.4 得到的最硬的一条正向证据

shim v3（eglGetProcAddress 包装，绕过 epoxy/glvnd 直连）在 00:4x 的 Wayland 会话抓到 288 帧采样网格：**点 74（674,1154）的像素内容以周期 3 在三个旧值间循环**（(67,69,77)→(34,34,38)→(78,88,103)→…）——与三缓冲轮转深度一致，即：**每个后备缓冲未被当前帧 damage 覆盖的区域，保留着它上次被使用时的旧内容，翻到哪个缓冲就露哪份** → 完美解释"叠加=该位置的上一次旧内容、部分缺失、动画时闪、概览静止时稳、顶栏（每秒全重绘）稳、壁纸画一次就消失"。该数据采于现象确认存活的会话，但当时未同步验证会话健康度，**需要在一个确认 Wayland+master 正常的会话里用 AddFB2 层探针复测**。

### 20.5 仪器与坑（后来者必读）

- `wifi-port/tools/glshim.c`（v3 存档于宿主机 /tmp/r11s-glshim/）：LD_PRELOAD + `eglGetProcAddress` 包装表（epoxy 全部 GL 函数经此获取，PLT 钩不到）+ `glshim_real()` 用 gpa 返回的真指针（dlsym(RTLD_NEXT) 拿不到 glvnd vendor 符号）。注入靠 `/usr/bin/gnome-shell` 包装壳（真身改名 `.real`）。
- `gridprobe.c`：钩 `drmModeAddFB2`（libdrm PLT）+ `drmPrimeHandleToFD` + mmap dmabuf 直读 BO 像素。**坑**：`AddFB2WithModifiers` 路径拿不到真实 pitch，越界 mmap 会把 greeter 搞崩（已改为该路径跳过采样）；探针活跃期间 gdm 偶发不稳，重启 gdm 可复。
- 会话一旦自行重启（shell 崩溃后 systemd 拉起），会绕过 `/usr/bin/gnome-shell` 包装壳 → 注入静默失效，别误判成"驱动没调用"。
- mutter 截图 D-Bus 在 GNOME 48 被 `Error.AccessDenied` 拒绝；grm 截屏不可用时，像素级取证只能走注入采样。
- `FB h=23 p=4320` 验证：AddFB2 钩子能拿到 1080×2160 XR24 线性帧 ✓。

### 20.6 内核产物变更

| 文件 | 内容 | 状态 |
|---|---|---|
| `selfbuilt-723-fencefix-boot.img` | 5 补丁 + wait_for_fences | **弃用**（不修伪影且提交率掉到 1.3fps）|
| `selfbuilt-723-xr24-boot.img` | 5 补丁 + XR24 + wait_for_fences | 弃用 |
| `selfbuilt-723-xr24nofence-boot.img` | 5 补丁 + XR24（**当前刷机**）| **现行**，XR24 补丁保留原因：无害且规避 10-bit 隐患 |
| `dpu_hw_catalog.c` diff | 删 `plane_formats[]`/`plane_formats_yuv[]` 的 2101010 | 已在源码树 |
| `msm_atomic.c` diff | wait_for_fences | **已从源码树撤销** |

### 20.7 设备遗留状态与本节结束时的快照

- 渲染：`/etc/environment` 已恢复软件渲染档（llvmpipe + GSK cairo）；Adreno 固件仍在 `/lib/firmware/qcom/`（GPU 未用即无害）
- 显示：monitors.xml 已恢复 scale=2 + upside_down（maoist + gdm 两份）；xsessions 已恢复
- 注入：`/usr/bin/gnome-shell` 包装壳已清为直通 exec；`/usr/local/lib/{glshim,gridprobe}.so` 留存备用
- WiFi：parked 后重启栈未关联（WLAN PD 死透），**下次重启自动恢复**
- 会话：用户在 Wayland 会话确认"闪烁还在"（scale=1 时）；scale=1 的排除结论作废待重测

### 20.8 下一步（按性价比排序）

1. 重启 → 确认 `XDG_SESSION_TYPE=wayland` → 复测 scale=1（这次是真的 Wayland）→ 若干净：病灶=倒装/缩放几何，若仍闪：几何也排除
2. 修稳 gridprobe（greeter 崩溃已定位到 modifiers 路径，已改跳过）后，在**确认健康的 Wayland 会话**做 FB 层采集：帧内容脏 → mutter damage 记账 bug（把 §20.4 的周期-3 证据报上游）；帧内容净 → dpu1 扫描层
3. 实用路线（§19.4）：Phosh + GPU 已验证可用，可作为 mutter 修复前的日常方案

### 20.9 RDP 镜像观测通道（04:1x 补充）

- 用法：会话内 `grdctl rdp set-credentials/enable`（用户级镜像模式）→ 宿主机 `xfreerdp3 /v:192.168.1.101 /sec:nla`（**必须 NLA**，/sec:tls 会被拒；WiFi 直连即可，无需 USB 隧道）。**镜像会话在锁屏/息屏时被禁止**（"Session creation inhibited"）——采集前解锁 + idle-delay=0 + lock-enabled=false。
- 观测：RDP 视图 = mutter 自己的 screencast 输出（合成后、扫描输出前）。TCP 传输可靠（重传），**不存在丢包伪影**——WiFi 上的 RDP 采集是有效裁判。
- **233 帧 @7.8fps 采集（用户拖动窗口触发闪烁期间）**：149 次旧内容回弹——同一点在"内容色 ↔ 纯黑 (0,0,0)"之间以 3~8 帧周期反复翻转。黑帧 = 用户描述的"部分区域缺失"；翻转 = "叠加/闪烁"。
- **裁决**：两条独立可靠通道（进程内探针直读 + RDP/screencast）都测到呈现缓冲内容本身的旧值循环 → **伪影位于 mutter/mesa 的呈现缓冲内容层，KMS 扫描输出层无辜**。
- 待细分：mutter damage 记账 vs mesa 缓冲内容（需修稳 AddFB2 探针——greeter 崩溃根因已定位：WithModifiers 路径 pitch 不可信 + gbm 钩子未做 uid 门控，均已修，但 greeter 仍偶发不稳）。
- 工程坑备份：`pkill -f xfreerdp` 会匹配到包含该串的复合命令自身（自杀）；adb forward 断开后 `--list` 仍显示；X11 通道截屏用 `xwd -id <win>` + 自写 XWD→PNG 解析（宿主机无 ImageMagick）；`xprop -root _NET_CLIENT_LIST` 找窗口 id。

### 20.10 复审与修正（2026-11-10 05:00，换模型重析）

**证据可信度修正**（三条例外）：
1. §20.4 的"周期-3 循环"检测器无法区分旧内容回弹与**合法三态动画**（A→B→C→A 同样命中），不作定罪依据；
2. §20.9 的 RDP 149 次回弹混入了**拖动混叠**（7.8fps 采样窗口边缘来回）与 H.264 块效应，同样不作定罪依据；
3. **§20.2 的"mutter 不走 eglSwapBuffers/gbm_surface"结论是错的**——mutter 走标准 EGL+GBM 路径，但 epoxy 经 `eglGetProcAddress` 拿指针绕过 PLT（glshim 包装 GetProcAddress 后抓到 1076 次 swap、gbm PLT 钩子抓到 212+ LK 帧为证）。钩子扑空是注入层问题。另：scale=1 几何测试从未在真 Wayland 会话完成（落在 X11），该假设回到"未测"状态。

**被漏掉的关键既有数据**（A1 strace，桌面闪烁段 626 帧）：每帧 1 次 `MODE_ADDFB2`+`MODE_CLOSEFB`、每帧 CREATEPROPBLOB（FB_DAMAGE_CLIPS）、381 次对客户端 dmabuf fd 的 `DMA_BUF_EXPORT_SYNC_FILE`。mutter 自己的合成 BO 只有 3 个且 fb 会缓存复用——**每帧新建 fb 的最合理解释是客户端缓冲在逐帧变化**，即 mutter 在逐帧把某个客户端窗口的缓冲交给 KMS。

**新头号假设：mutter 48 的 direct scanout / 窗口级 KMS 平面直通在这台 DPU 上的问题。**
解释力：llvmpipe 下 mutter 自动禁用 scanout（全合成→干净✓）；概览全合成（干净✓）；对话框盖上→scanout↔合成来回切换（冻结测试仍闪✓）；被 scanout 窗口遮挡的主平面区域合成器不维护，窗口移开后露旧内容（拖动越多缺得越多✓）；一切合成路径开关无效（fence/binning/格式/age/sysmem）因为 scanout 绕过合成✓；phoc/wlroots 不做 per-window planes、KWin/weston 场景未触发✓。
张力：计算器边缘固定缺失更像合成裁剪问题；不排除与 mesa a5xx 纹理状态 bug 共存（**注意：MR 45465 补丁版 libgallium 已在 §17.6 被删，现跑 stock 25.0.7，白块问题也仍在**）。

**定案实验（下次开机，均极便宜）**：
1. 闪烁进行时连续 `cat /sys/kernel/debug/dri/0/state`：非 primary plane 是否激活、`allocated by` 是否出现客户端进程名（如 gnome-calculato）→ 一眼定案。此前所有 debugfs 采样都在空闲时做，从没在闪烁时看过。
2. 连 RDP 镜像（screencast 会抑制 mutter 的 direct scanout）后用肉眼对物理屏幕做 A/B：闪烁消失/减轻 → 定案。RDP 视频流自身的异常不能作证据。
3. 修复方向（若定案）：内核 `dpu_plane.c` 只注册 primary plane（几行，代价=失去硬件光标回退软件光标），或 patch mutter 禁 scanout；并重建 MR45465 补丁版 mesa（§17.2 流程）。

### 20.11 过夜压力实验（05:0x–06:0x）

repro7（部分 alpha 边缘 + 预乘混合 + 程序搅动 + scissor，400 帧/轮逐像素校验）连跑 **15 轮**，
同时 churner.c（EGL 上下文创建/销毁 + 纹理/缓冲分配风暴）跑了 **600 个周期**，外加应用开合。
**结果：15/15 全部 ALL PASS，零像素偏差。**

→ 多进程共享 GPU 状态（BO 缓存复用/上下文切换）在压力下同样无法复现伪影。
隔离排除清单至此覆盖：全部 GL 管线特性 + 多进程并发 + 所有合成器开关。
**伪影只存在于真实 mutter 会话的场景中**（真实客户端 dmabuf、真实纹理集合、真实渲染序列）。

下一步（新会话）：① 修稳 AddFB2 探针后对 mutter 呈现流做内容级分类（哪些元素变旧）；② 用 RDP 通道
做已知场景 diff（启动/关闭已知应用，标记哪些区域回旧内容 → 定位所属纹理/对象）；③ 带完整排除
档案向 freedreno/mutter 上游报告（档案已足够专业）。

---

## 21. 2026-11-10 晚：30Hz 真因（TE 未进 DPU）+ 合成/上屏分离取证 + mutter 侧试验

### 21.1 30Hz 的机制（已定量证实）

内核在 `dpu_encoder_phys_cmd_tearcheck_config()` 里设 `sync_cfg_height = vtotal*2`，
注释即"丢失 TE 时不要立刻卡死"。实测：

| vsync 源（`dpu_kms_dsi_set_te_source`） | 实测 |
|---|---|
| `mdp_vsync_p`（默认，=DPU_VSYNC_SOURCE_GPIO_0） | **30 Hz**，每次 kickoff 等 **31.5 ms ≈ 2 帧** |
| `mdp_vsync_s` / `mdp_vsync_e` | 26–30 Hz |
| `timer0`（DPU 看门狗定时器） | **59 Hz**，kickoff 等 1 帧 |

→ 面板 TE（gpio59，功能 `mdp_vsync`，pinctrl 已 mux、原厂 DTB 也确认是 gpio59）**没有到达 DPU**，
fallback 的 2×vtotal 超时正好给出半速。链路细节：sdm660 的 DPU 是 3.2，`core_major_ver < 5`
→ `has_intf_te=false`，TE 走 **PINGPONG tear-check**（不是 INTF），vsync 源由 `MDP_VSYNC_SEL` 决定。

**修复候选（纯 DTS 一行）**：`&mdss_dsi0_out { qcom,te-source = "timer0"; };`
（= downstream 的 `te-using-wd`），已实测 59Hz。TE 三路 GPIO 都不通，需继续查面板是否有 TE 输出。

### 21.2 新增的内核调试参数（已刷入，`/sys/module/msm/parameters/`）

| 参数 | 作用 |
|---|---|
| `te_source_override` | 0=p 1=s 2=e 3..6=intf0..3 11..15=timer4..0；4294967295=跟随 DT。**每次 modeset 重新读取**（`dpu_encoder.c`），改完用一次 DPMS 循环即可生效（见下） |
| `sync_cfg_height_x` | `PP_SYNC_CONFIG_HEIGHT = vtotal × 该值`（默认 2） |
| `trace_pace` | 打印 >20ms 的 kickoff 等待 |

**强制一次 modeset（不用重启）**：以 maoist 身份调用
`org.gnome.ScreenSaver.SetActive true` → 等 3s → `false`（注意可能留在息屏态，需注入输入唤醒）。
`chvt 2/1`、停/启 gdm 都**不会**重新编程 encoder。

### 21.3 合成 vs 上屏：分离取证方法（关键工具）

`xdg-desktop-portal` 截图通道（**mutter 自己的合成结果**，1080x2160 PNG）：

```sh
# 以 maoist 身份、带会话环境执行
setpriv --reuid=1000 --regid=1000 --init-groups sh -c "$EV; python3 /tmp/shot.py"
# 返回 uri，形如 file:///home/maoist/%E5%9B%BE%E7%89%87/Screenshot.png
```

实测（GPU 模式、scale2+倒装）：

- 新开窗口后 **约 10 秒** 才出现在合成帧里（之前一直"没有窗口"是采样太早）；
- 出现后合成帧**完全稳定**（连续 10 帧字节级一致）；
- 但**用户屏幕上仍然闪烁/旧帧** → 问题在**合成之后的上屏环节**，不是 mutter 合成结果。

### 21.4 mutter/clutter 侧试验（源码 `/root/mutter-48.7`，原库备份 `/root/mutter-libs-backup/`）

- `CLUTTER_PAINT=redraws` 时用户报告"完全正常（但有绿框、卡）"；源码语义：给
  `CLUTTER_DEBUG_DISABLE_CLIPPED_REDRAWS` + **被 culled-out 的 actor 不再提前 return**（改画调试框）。
- 逐项排除（都实测无效）：`disable-clipped-redraws`、`disable-culling`、
  `disable-clipped-redraws,disable-culling`、`continuous-redraw`、`disable-triple-buffering`、
  scale=1+无旋转、force full damage（age=0 补丁）。
- 驱动报告的 `EGL_BUFFER_AGE_EXT` = **3**（有效值）；默认模式下 swap damage 是
  `964x1476+58+382`（局部），`redraws`/age0 补丁下变成 `0x0+0+0`（整帧）。
  即：mutter 的局部更新假设"后备缓冲保留上一帧内容"，该假设在此驱动上不成立。
- 结论：**age 不是（唯一）根因**——强制整帧重绘后用户看到的仍是"窗口内容是旧的/缺块"。

### 21.5 待办（按性价比）

1. 用本机**当前内核**重跑 phoc/KWin 对照（曾记录它们正常，但那是旧内核/旧状态）；
   若它们也异常 → 病灶在驱动上屏侧；若仍正常 → 回到 mutter 客户端纹理取样路径。
2. 面板 TE 是否真的在跳：需在内核里加 TE 计数或把 gpio59 临时切成 GPIO 读电平（要改 DT 重刷）。
3. 客户端 dmabuf 取样的隐式 fence：mutter 是否在 GL 采样前等客户端 fence（对应 §20.1-3 的内核
   `wait_for_fences` 试验，当时只测了 KMS 侧等待）。
4. 设备当前状态：**已还原系统原版 mutter 库**、无调试环境变量、gdm 正常；内核仍是
   `7.2.3-sdm660-Nan5heng`（含 21.2 的三个调试参数）。

### 21.6 **修复落地：mutter/clutter 的"不可见 paint-volume 轮廓"补丁（2026-11-10 22:35，用户确认有效）**

#### 结论一句话

在 mutter 48.7 的 clutter 里，让 **每个 actor 每帧都发一次"paint volume 轮廓"绘制调用**（但颜色置 0 + 加法混合，视觉上完全不可见），
窗口渲染就恢复正常：新开窗口立刻可见、可拖动/点按、无旧帧、无绿框、damage 仍是局部（性能正常）。

#### 怎么找到的（一步步剥 `CLUTTER_PAINT=redraws`）

用户实测 `redraws` 能让窗口"完全正常且能操作"（不是被绿框盖住）。源码显示 `redraws` =
①置 `CLUTTER_DEBUG_DISABLE_CLIPPED_REDRAWS` ②把 `clutter-actor.c` 里"被 cull 掉的 actor 提前 return"
改成调用 `_clutter_actor_paint_cull_result()`（画绿/蓝/青/白框）。

用运行时开关 `R11S_MODE` 逐档验证（每档都让用户实机确认）：

| 模式 | 行为 | 结果 |
|---|---|---|
| 0 | 原状 | 坏 |
| 1 | 仅 CLIP 标志 | 坏 |
| 2 | CLIP + 不跳过 culled actor | 坏 |
| 3 | = `redraws`（CLIP + 不跳过 + 画可见框） | **好**（有绿框） |
| 5 | CLIP + 不跳过 + 强制算 paint volume，不画 | 坏 |
| 9 | CLIP + 不跳过 + `_clutter_paint_volume_complete()`，不画 | 坏 |
| 8 | 同 3，但框颜色 (0,0,0,0)+加法混合（不可见） | **好**（无框） |
| 10 | 同 8，但**不**强制 CLIP | **好**（无框，damage 仍局部）→ 最终方案 |

→ 关键不是"切裁剪/不剔除"，而是**必须真的发出这次绘制调用**；只把它的颜色和混合调成 no-op 即可。

#### 最终补丁（3 个文件，都在 `clutter/`；cogl 无改动）

- `clutter/clutter/clutter-actor.c`
  - 新增 `r11s_mode()`（默认 10，可用 `R11S_MODE` 覆盖，仅调试用）
  - `_clutter_actor_draw_paint_volume_full()`：模式 8/10 时给共享 pipeline 设
    `"RGBA = ADD (SRC_COLOR, DST_COLOR)"`（SRC_COLOR 为 0 → 不改变目标像素）
  - `_clutter_actor_paint_cull_result()`：模式 8/10 时把颜色置 `(0,0,0,0)`
  - `clutter_actor_paint()` 的 cull 分支：模式 8/10 时对**所有** actor（含 culled-out）调用
    `_clutter_actor_paint_cull_result()`，不再提前 return
- `clutter/clutter/clutter-context.c`：保留 `R11S_MODE` 开关（模式 1/2/3/5/8/9 才置 CLIP 标志；10 不置）
- 补丁文件：`wifi-port/patches/mutter-48.7-invisible-outline/0001-*.patch`、`0002-*.patch`

#### 构建与安装（在设备上）

```sh
cd /root/mutter-48.7            # mutter 48.7 源码（apt-get source mutter）
meson setup build --wrap-mode=nodownload --buildtype=release --prefix=/usr \
  -Dtests=disabled -Ddocs=false -Dintrospection=false -Dprofiler=false \
  -Dx11=true -Dnative_backend=true -Dudev=true -Dwayland=true
ninja -C build -j6
# 只替换这三个库（其余保持发行版原样）
cp build/clutter/clutter/libmutter-clutter-16.so.0.0.0 /usr/lib/aarch64-linux-gnu/mutter-16/
cp build/cogl/cogl/libmutter-cogl-16.so.0.0.0           /usr/lib/aarch64-linux-gnu/mutter-16/
cp build/src/libmutter-16.so.0.0.0                      /usr/lib/aarch64-linux-gnu/
systemctl restart gdm
```

- 原版库备份：`/root/mutter-libs-backup/`
- 补丁版库备份：`/root/r11s-mutter-fix/`
- **注意**：`apt upgrade mutter` 会覆盖这三个库 → 升级后需重装补丁版库（或重新编译）
- 依赖（已装在设备上）：`meson ninja-build build-essential dpkg-dev` + `apt-get build-dep mutter`

#### 尚未解释的疑问（留给上游/后续）

- 为什么"发一次不可见的绘制"就能修好？最可能是 freedreno/a5xx 在**没有任何实际写入的帧**里
  对 damage/缓冲处理出错；这与之前 `EGL_BUFFER_AGE_EXT=3` 但用户仍看到旧帧的现象一致。
- 上屏侧（TE 未进 DPU，见 §21.1）仍未修；`qcom,te-source = "timer0"`（60Hz）是独立的 DTS 一行改动，
  尚未刷入。

### 21.7 收尾状态（2026-11-10 22:45，用户验收通过）

**三处改动已全部落地并验收：**

| # | 改动 | 位置 | 验证 |
|---|---|---|---|
| 1 | **显示链路 60Hz**：`qcom,te-source = "timer0"` | DTS `&mdss_dsi0_out`（内核 `selfbuilt-723-tesrc60-boot.img`，md5 `edb3c46d73d9b9a8d100a4b38a9c95e8`） | dmesg：`TE/vsync source = 15 (timer0), DT says timer0`；有动画时 vsync ≈ **60Hz**（之前 30Hz） |
| 2 | **mutter 渲染修复**：不可见 paint-volume 轮廓（§21.6） | 设备上 `libmutter-16/libmutter-clutter-16/libmutter-cogl-16`（补丁见 `patches/mutter-48.7-invisible-outline/`） | 新窗口立刻渲染、可拖动/点按、无旧帧、无绿框 |
| 3 | **GPU 频率**：`performance` 策略开机自启 | `/usr/local/bin/r11s-gpu-perf.sh` + `r11s-gpu-perf.service`（`deploy/` 里有副本） | `cur_freq=588000000 governor=performance` |

**已知遗留**

- 打开窗口仍有"略有延迟"（用户认为可接受）；合成帧里窗口约 10 秒才首次出现（早期采样时容易误判成"窗口不存在"）。
- 面板 TE（gpio59）为何进不到 DPU 仍未查明；`timer0` 是"无 TE 同步的自由运行 60Hz"，
  理论上可能有轻微撕裂，实际观感正常。
- `apt upgrade mutter` 会覆盖补丁版三个库 → 需重装（备份在设备 `/root/r11s-mutter-fix/`，
  原版在 `/root/mutter-libs-backup/`）。
- 内核里保留的调试参数（`te_source_override`/`sync_cfg_height_x`/`trace_pace`）默认跟随 DT，可留作后续排查。

### 21.8 打包与省电策略（2026-11-10 22:55）

#### mutter 补丁打成 deb：`r11s-mutter-fix`

- 产物：`wifi-port/release/r11s-mutter-fix_1.1_arm64.deb`（源码树：`wifi-port/release/r11s-mutter-fix/`）
- 只装 **一个**文件：`/usr/lib/aarch64-linux-gnu/mutter-16/libmutter-clutter-16.so.0.0.0`
  （cb 补丁实际只在 clutter；cogl 改动已清空，libmutter-16 无需替换）
- 用 **dpkg-divert** 接管该文件：原版改名成 `*.distrib`，本包的文件放在原路径。
  `apt upgrade mutter` 不会覆盖它（dpkg 会把新版解到 `.distrib`）。
- `Depends: mutter (= 48.7-0+deb13u1)`：一旦 mutter 升级，本包会被移除
  （prerm→postrm 会撤销 divert、恢复原版库），避免新旧 ABI 混用。
- `postinst`/`postrm` 会自动重启 gdm 让新库生效。
- 安装/卸载/查询：

```sh
dpkg -i r11s-mutter-fix_1.1_arm64.deb     # 安装（自动重启 gdm）
dpkg -r r11s-mutter-fix                   # 卸载（恢复发行版原版库）
dpkg -s r11s-mutter-fix                   # 状态
dpkg-divert --list r11s-mutter-fix        # 查看转移
```

实测：安装→卸载→再安装 循环正常；`dpkg -V libmutter-16-0` 全程无差异；
运行中日志出现 `[r11s] cull/paint mode = 10` 即表示补丁库已加载。

> 之前用 `/usr/local/lib/aarch64-linux-gnu/` 放补丁库的方案**不行**：
> `libmutter-16` 自带 RUNPATH 指向 `/usr/lib/aarch64-linux-gnu/mutter-16`，
> 会抢先解析 clutter/cogl，导致只替换了 libmutter-16、clutter 仍是原版。

#### GPU 频率：从"全程 performance"改成"下限 370MHz"

- 实测 `simple_ondemand` 在这颗 A512 上**从不升频**（负载时仍停在 19.2MHz），
  所以直接抬 `min_freq` 更省电也不卡：
  `/usr/local/bin/r11s-gpu-freq.sh` + `r11s-gpu-freq.service`（已 enable）
  → `governor=simple_ondemand`、`min_freq=370000000`（最高仍可到 588MHz）
- 对比：266MHz 下限明显卡；370MHz 手感可接受；`performance`(588) 最流畅但最费电。
  调整方式：改脚本里的数字，或临时 `echo 465000000 > /sys/class/devfreq/5000000.gpu/min_freq`
- 旧的 `r11s-gpu-perf.service` 已停用并删除。



### 21.9 进一步定位：修好它的真正条件是"每帧的 draw 调用数"，1 像素就够（2026-11-11 01:40）

在 §21.6 基础上继续做排除实验（都用"关掉补丁 + 打开某个开关"的方式，逐条实机验证）：

| 假设 | 实验 | 结果 |
|---|---|---|
| GPU 没写完就上屏 | `COGL_DEBUG=sync-frame`（swap 后 `glFinish`） | ✗ 无效 |
| 整屏一次混合空绘制就够 | mode 11：全屏透明+ADD 四边形 | ✗ 无效 |
| 全场景重绘就够 | `CLUTTER_PAINT=disable-culling`（每帧 634 quads） | ✗ 无效 |
| 大命令流 / ring 绕回 | 内核 ring 32K→**512K** + 提交量打印 | ✗ 无效（坏/好两态的 submit 都是 ~692 vs ~656 dwords） |
| GPU 空闲后首帧坏 | `power/control=on`（GPU 永不挂起） | ✗ 无效 |
| damage/裁剪/三缓冲/帧率 | §21.6 已测 | ✗ 无效 |
| **每个 actor 一次哑绘制** | mode 10（轮廓）/**mode 12（放在内容之后）** | ✅ **都有效** |
| **哑绘制只留 1 个像素** | mode 13 | ✅ **有效** |

**结论**：起作用的是「**每帧发出足够多的 draw 调用**」，与绘制面积、位置（内容前/后）、覆盖范围、同步、提交粒度、GPU 电源状态都无关。
一像素的不可见绘制（`color=(0,0,0,0)` + `RGBA=ADD(SRC_COLOR,DST_COLOR)`）即可。

推断方向：驱动/合成器在"**draw 调用数极少的帧**"上会产出错误内容（很可能是 binning/快速路径的选择差异），
mutter 空闲时每帧只有 1 个 draw（光标），正好踩中；wlroots/KWin 每次都是大量 draw，故不受影响。

**落地**：`r11s-mutter-fix` 1.2 版默认改用 1 像素实现（比 1.1 的包围盒轮廓便宜得多）：

- 设备内源码 `/root/mutter-48.7`，`R11S_MODE` 可选值：
  `0`=原状 `3`=redraws 等价 `8`=轮廓+强制裁剪 `10`=轮廓（1.1 默认）`11`=全屏四边形
  `12`=轮廓放在内容之后 `13`=**1 像素（1.2 默认）**
- 包：`wifi-port/release/r11s-mutter-fix_1.2_arm64.deb`（md5 `bf64fde131e433cd8244abded4db5a1a`）
- 内核侧本轮新增：`MSM_GPU_RINGBUFFER_SZ` 32K→512K、每次 GPU submit 打印（`[r11s] gpu submit ...`，每 32 次一条）

### 21.10 事故记录：会话卡住（2026-11-11 01:35）与恢复脚本

**现象**：屏幕停在"顶栏 + 空白"，无法进桌面。

**原因**：调试期间短时间内多次 `systemctl restart gdm`，导致 seat0 上出现**两个 GNOME 会话**
（session 10 在 tty2、session 11 在 tty3），且前台 VT 与活动会话不一致；另外我还 `kill -9` 过 shell。
合成帧里只剩壁纸+顶栏，窗口全无。

**恢复**（任一即可）：
1. `systemctl reboot`（最干净，实测一次恢复）
2. 新装脚本 `/usr/local/bin/r11s-session-reset`：停 gdm → 终止 seat0 全部会话 → 杀掉残留
   gnome-shell/gnome-session → 起 gdm → 校验 `fgconsole` 与 shell 进程

**避免**：调试会话级改动时不要连续快速 restart gdm；改完等 30 秒再操作；必要时直接重启整机。

**顺带修掉的**：`~/.config/gtk-3.0/gtk.css` 里 `@import 'colors.css'` 因我移走 colors.css 而报错
（GTK3 应用主题解析失败）——已把 colors.css 放回，只把 KDE 的 `window_decorations.css` 移走。

**当前状态核对**：`r11s-mutter-fix 1.2`、`cull/paint mode = 13`、ring 512K、GPU 370MHz floor、
`TE/vsync source = 15 (timer0)`、单会话 tty2。

---

## §22 扬声器打通（2026-11-12，audioG3 #34）

详见 `SPEAKER-BRINGUP.md` 尾部"G3 突破"章节。要点：

- 机器驱动删 INT0 内部 codec BE（AFE 0x102e 启动即 ADSP watchdog 崩溃源），
  FE 改回 `COMP_DUMMY()` 标准 DPCM；扬声器 = SEC_MI2S_RX → TFA9890（厂商
  sdm660-internal.c:2852 实证，前夜"内部 codec 路径"结论已推翻）。
- INT0..6 MI2S 端口 ID 反汇编实证 = 0x102e..0x103b（与 mainline 一致）。
- 用户态路由：`amixer cset name="SEC_MI2S_RX Audio Mixer MultiMedia1" 1`，
  alsactl store 已固化。
- 镜像 `selfbuilt-723-audioG3-boot.img`（md5 cc4e458f4485593e45c98c91d2ec2dbd，
  参考 audioF7 打包），已刷入运行（#34）。

---

## §23 cpufreq 移植完成（2026-11-14，cpufreq7 #53）

OSM CPU 时钟驱动（clk-osm-sdm660.c，vendor clk-cpu-osm.c 移植）+ DTS（OSM 节点/
OPP 表/&soc 块）+ cpufreq-dt 挂接。**Gold 614→1401.6MHz（后续可放开至 2208），
Silver 300-1536MHz，schedutil 动态调频**。细节/坑位/13 阶段 bring-up 记录见
`CPUFREQ-PORTING.md`。镜像 `selfbuilt-723-cpufreq7-boot.img`。

### §23.1 全档解锁 + 启动慢诊断（2026-11-14 补录）

- **频率全解锁**（DTB-only，分两步实测）：Gold 300M-**2208MHz**、Silver 300M-**1843.2MHz**，
  满载 8 核压满 16s 温度 53.6°C 无崩溃。相比修复前 Gold 卡 614MHz = **3.6 倍**。
- **应用启动慢诊断**：strace 实证 GTK 应用启动后以 ~68fps 持续自旋重绘
  （msm/dpu plane fence 缺失的应用侧表现，同 mutter 闪烁根因族）。
  详细数据 + 候选方案见 `CPUFREQ-PORTING.md` 尾部。
- 当前运行：`selfbuilt-723-cpufreq9-boot.img`（#53）。

> **§23 更正（2026-11-14 晚）**：本节的 OSM/cpufreq 结论已被 PMU 实测推翻——
> 真实频率从未改变（scaling_cur_freq/寄存器读数均为回声）。现行方案 = 直接
> APCS PLL 编程（r11s_cpuclk.ko + r11s-adfreq，Gold 2208/Silver 1843/空闲 307），
> 详见 `CPUFREQ-FIX.md`；电压通路固件锁死见 `CPRH-PORTING.md`；启动延迟实测见
> `DESKTOP-LATENCY.md`。本节保留 OSM 寄存器地图与 LUT 表作参考。
