# 修改点摘要

本移植在 `qcom-sdm660-7.2.y` 基线上做了以下修改（对应 `kernel/files/` 与
`modules/`）。完整的技术说明见 `docs/KERNEL-CHANGES.md` 与各专题文档。

---

## 1. 设备树（`arch/arm64/boot/dts/qcom/`）

- **`sdm660-oppo-r11s.dts`**（新增，核心）：OPPO R11s 板级定义
  - 面板：1080x2160 cmd-mode（DSI 0，双 DSI 同步）
  - 触摸：Synaptics s3508（i2c，GPIO 中断/复位）
  - WiFi：WCN3990（slimbus + remoteproc + QRTR）
  - 音频：max98927 智能功放、WCD 编解码、q6dsp 路由
  - CPU：`qcom,osm-*` 节点、`r11s,osm-readonly` 只读 OSM
  - 相机：CAMSS(660) + CCI，`imx398` 传感器节点（4-lane、1.34V/3.3V/1.8V 供电）
  - 电量计 bq27441、按键、USB
- **`sdm630.dtsi`**：SoC 侧补充（OSM 时钟、VFE power-domain、CAMSS 等）

## 2. CPU 调频

- **`drivers/clk/qcom/clk-osm-sdm660.c`**：OSM（Operating State Manager）时钟驱动，
  直接操作 OSM/APM 寄存器实现 CPU/L3 频率切换
- **`drivers/cpufreq/cpufreq-dt-platdev.c`**：注册 qcom-cpufreq 到 sdm660
- **`drivers/cpufreq/cpufreq.c`**：调频核心小修（policy 更新路径）
- 模块 `r11s_cpuclk.ko`（静态配置）、`r11s_adfreq.ko`（自适应，307↔2208/1843 MHz）

## 3. 显示（DPU / DSI）

- `drivers/gpu/drm/msm/disp/dpu1/`：
  - `dpu_encoder.c` / `dpu_encoder_phys_cmd.c` / `dpu_encoder_phys.h`：cmd-mode 编码器、
    kickoff 等待与状态机修复（降低帧延迟）
  - `dpu_hw_catalog.c`：SM660 DPU 3.2 资源描述修正
  - `dpu_hw_pingpong.c/.h`：pingpong 拆分/合并
  - `dpu_kms.c`：提交路径
- `drivers/gpu/drm/msm/dsi/dsi_host.c`：DSI host 时序/命令模式
- `drivers/gpu/drm/msm/msm_atomic.c`：原子提交路径

## 4. GPU（Adreno 512）

- `drivers/gpu/drm/msm/adreno/a5xx_gpu.c`、`msm_gpu.h`：A5xx 固件加载/初始化修复
- 用户态：`apply_a5xx_fix.py`、`FD_MESA_DEBUG=noblit`

## 5. 音频

- `sound/soc/codecs/max98927.c/.h`：智能功放驱动适配
- `sound/soc/codecs/msm8916-wcd-digital.c`：WCD 数字部分
- `sound/soc/qcom/sdm660-oppo-r11s.c`（新增）：板级声卡（`oppo-r11s`）
- `sound/soc/qcom/qdsp6/`：q6afe / q6asm-dai / q6routing 路由适配
- `sound/soc/soc-core.c`：核心小修

## 6. 相机（CAMSS）

- `drivers/media/platform/qcom/camss/camss-csiphy.c`：
  **修复主线 bug**——`CAMSS_660` 未包含在 `base_clk_mux` ioremap 条件里，
  导致 CSIPHY 时钟 mux 无法访问
- `camss-csiphy-3ph-1-0.c`：lane 使能调试输出、3PH 配置
- `camss.c`：CAMSS_660 支持
- 模块 `r11s_imx398.ko`：IMX398 v4l2 subdev（含 14 张 vendor 寄存器表）

## 7. 内核模块（`modules/`）

| 模块 | 说明 |
|---|---|
| `r11s_cpuclk` | OSM/APM 静态频率配置 |
| `r11s_adfreq` | 自适应调频 |
| `r11s_imx398` | 相机传感器 subdev |
| `r11s_cpr*` / `r11s_saw*` / `r11s_pmic*` | 调频底层调试（CPRh/SAW/PMIC 直读直写）|
| `sharedmem/` | RFSA 共享内存服务与 QRTR 重放 |

## 8. 用户态

- **mutter 48.7 补丁**：桌面延迟与屏幕键盘（OSK）问题修复
- **flash.py / mkrelease.py**：刷机与发布打包
- 调试脚本：DRM/GPU/调频/缓冲测试

## 9. 系统层配置与脚本（`system/`）

- **systemd 单元**：`r11s-wifi`（WCN3990 bring-up）、`r11s-wifi-powersave`、`r11s-adsp`、
  `r11s-bl-bridge`、`r11s-gpu-freq`、`r11s-gpu-fault-guard`、`r11s-wifi-watchdog`（WiFi 自愈），
  外加看门狗与 logind 配置
- **WiFi 脚本**（`/usr/lib/r11s/`）：`r11s-wifi-up.sh`（固件/rmtfs/tqftpserv/MAC 派生）、
  `r11s-wifi-on|off|status|connect`、`r11s-nm-native.sh`、`wpa-setup.sh`、`udevup.sh`
- **其它**：`r11s-cpuclk.conf`/`modules-load.d`（调频模块）、`90-r11s-perf.conf`（sysctl）、
  `60-r11s-io.rules`（udev）、`etc/environment`、`gdm3` 配置、
  `usr/local/bin/{brightness,r11s-gpu-freq.sh,r11s-session-reset}`、
  `usr/local/sbin/r11s-adsp-boot.sh`
- **打包脚本**：mutter 补丁 deb 的 preinst/postinst

---

## 验证

- 显示/触摸/WiFi/音频/GPU/调频 已在真机长期验证
- 相机：驱动与 DT 完整，传感器因硬件层原因未应答（详见 `docs/CAMERA-PORTING.md`）
