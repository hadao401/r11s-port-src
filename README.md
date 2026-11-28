# OPPO R11s (SDM660) — Debian 移植源码

把 OPPO R11s（内部型号 **OPPO_17011**，Qualcomm **SDM660** / arm64，Adreno 512，
6+128G）移植到 Linux 主线（`qcom-sdm660-7.2.y` 分支）并跑起 Debian 13 的全部
**构建源代码**。

> 目标设备：OPPO R11s（17011）。其他 SDM660 机型仅设备树不同，原理可参考。

---

## 仓库结构

```
kernel/files/        对内核源码的全部修改（按内核原路径镜像，可直接覆盖对应文件）
  arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts   板级设备树（核心）
  arch/arm64/boot/dts/qcom/sdm630.dtsi            SoC dtsi 补充
  drivers/clk/qcom/clk-osm-sdm660.c               CPU OSM 时钟（调频用）
  drivers/cpufreq/*                               调频适配
  drivers/gpu/drm/msm/**                          DPU/DSI/GPU 修复
  drivers/media/platform/qcom/camss/**            CSIPHY 3PH 时钟 mux 修复
  sound/soc/**                                    音频（max98927 / WCD / q6dsp）
modules/r11s-cpuclk/  CPU 自适应调频与调试模块（17 个 .c）
modules/sharedmem/    RFSA 共享内存服务（QRTR 适配）
userspace/mutter-patch/  mutter 48.7 桌面延迟/OSK 补丁源码
userspace/scripts/    构建与调试脚本（打包 boot.img、GPU/DRM 诊断、压力测试等）
system/               系统层配置与脚本（systemd 单元、WiFi 脚本、udev、sysctl、桌面环境）
boot/                 刷机工具（flash.py）、发布打包工具（mkrelease.py）、defconfig
docs/                 全部移植文档（WiFi / 相机 / 调频 / 面板 / 桌面延迟 / 内核说明）
LICENSE               GPL-2.0（内核及派生模块）
```

---

## 一、内核

### 基线

- 分支：`qcom-sdm660-7.2.y`（社区 SDM660 主线移植树）
- release：`7.2.3-sdm660-Nan5heng`
- 配置：`boot/r11s_defconfig`

### 应用修改

1. 取一份干净的 `qcom-sdm660-7.2.y` 源码树；
2. 把 `kernel/files/` 下的文件按相同路径覆盖进去：

```bash
cp -a kernel/files/. <内核树>/
```

3. 编译：

```bash
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
make r11s_defconfig
make -j$(nproc) Image.gz dtbs
```

产物：`arch/arm64/boot/Image.gz` + `arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb`

### 打包 boot.img

```bash
# 把 Kernel + DTB 合成 boot.img（使用参考 boot 镜像的头部参数）
python3 boot/../userspace/scripts/../boot/mkrelease.py --help   # 见脚本说明
# 或直接用：
python3 <repo>/boot/mkrelease.py ...
```

（`boot/mkrelease.py` 为发布打包脚本；`pack_boot.py` / `pack_boot2.py` 在
`userspace/scripts/` 下，是早期打包脚本。）

---

## 二、内核模块

```bash
cd modules/r11s-cpuclk
make -C <内核树> M=$PWD ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- modules
```

- `r11s_cpuclk.ko`：静态时钟配置（OSM/APM 寄存器直写）
- `r11s_adfreq.ko`：自适应调频（307 MHz ↔ 2208/1843 MHz，20 ms 采样）
- `r11s_imx398.ko`：相机 IMX398 v4l2 subdev（寄存器表来自 vendor 库，14 张）
- 其余 `r11s_cpr*` / `r11s_saw*` / `r11s_pmic*` 为调试/实验模块

---

## 三、用户态

### mutter 补丁（`userspace/mutter-patch/`）

修复 GNOME 48.7 在 30 Hz 类面板上的桌面延迟与屏幕键盘（OSK）问题。
构建方式见目录内说明；成品 `.deb` 见发布包。

### 调试脚本（`userspace/scripts/`）

| 脚本 | 用途 |
|---|---|
| `drmdump.py` | DRM/KMS 状态导出 |
| `apply_a5xx_fix.py` | Adreno A5xx GPU 修复 |
| `gpu-diag.sh` | GPU 故障诊断 |
| `bench-swrender.sh` | 软件渲染基准 |
| `buffertest.py` / `fbotest.py` | 缓冲/帧缓冲测试 |
| `freqtest.c` / `stresscheck.c` | 调频与稳定性测试 |
| `usb-apt-proxy.py` | USB 网络 apt 代理 |

---

## 三点五、系统层（`system/`）

开机服务、WiFi bring-up、GPU 调频、udev 规则、sysctl、桌面环境等全部系统层
配置与脚本，按设备上的原始路径镜像：

```
system/etc/...         systemd 单元 / modprobe / modules-load / NM / udev / gdm3 / sysctl
system/usr/lib/r11s/   WiFi 与 GPU 脚本（r11s-wifi-up.sh 等 10 个）
system/usr/local/bin/  亮度、会话重置、GPU 调频
system/debian/         mutter 补丁 deb 的 maintainer 脚本
```

安装方式：

```bash
sudo cp -a system/etc/. /etc/
sudo cp -a system/usr/. /usr/
```

详见 `system/README.md`。

---

## 四、文档（`docs/`）

| 文件 | 内容 |
|---|---|
| `KERNEL-CHANGES.md` | 内核移植全部修改点的详细说明（论文式） |
| `KERNEL-USAGE.md` | 内核使用/编译说明 |
| `CAMERA-PORTING.md` | 相机移植全过程（CSIPHY 修复、寄存器表提取、vendor 库逆向、qemu 动态分析） |
| `CPUFREQ-PORTING.md` / `CPUFREQ-FIX.md` / `CPRH-PORTING.md` | 调频与电压/CPRh |
| `DESKTOP-LATENCY.md` | 桌面延迟分析（DPU 30 ms/帧） |
| `PANEL_BRINGUP.md` | 面板点亮 |
| `BACKUP.md` 等 | 其他记录 |

---

## 五、已知状态

| 功能 | 状态 |
|---|---|
| 显示（1080x2160 cmd-mode 面板 + DPU） | ✅ |
| 触摸（Synaptics s3508 / rmi4） | ✅ |
| WiFi（WCN3990） | ✅ |
| 扬声器（max98927） | ✅ |
| GPU（Adreno 512，freedreno） | ✅ |
| CPU 自适应调频 | ✅ |
| 电量计 / 看门狗 / RDP | ✅ |
| 蓝牙 | ❌ 缺固件 |
| 相机 | ❌ 驱动/DT 齐全，但模组 I2C 不应答（判定硬件层问题，见 CAMERA-PORTING.md）|
| 移动网络 | ❌ |

---

## 六、许可

- 内核代码、内核模块、设备树：**GPL-2.0**（见 `LICENSE`，与 Linux 内核一致）
- 用户态脚本与文档：`GPL-2.0`（如希望宽松许可可自行改为 MIT）

---

## 七、致谢

- 社区 SDM660 主线移植（`qcom-sdm660-7.2.y`）
- 既有 R11s 7.0.14 树（`lxjuyn/r11s-mainline-kernel`）作为移植来源
- 本移植的相机 vendor 库逆向与 qemu 动态分析工作
