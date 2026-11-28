# r11s GPU 渲染伪影——结案报告（双调查合并裁决）

> 2026-11-11 凌晨。本文是两轮独立调查的合并结论：
> - §20 调查（flash 模型，2026-11-10 凌晨–11-11 凌晨）：仪器与排除矩阵，见 `KERNEL-BUILD-723.md` §20
> - §21 调查（tesrc 模型，2026-11-10 晚）：根因定量取证与修复落地，见 `KERNEL-BUILD-723.md` §21
>
> 详细过程分别看上述两节；本文只保留最终机制链、对账与遗留项。

## 症状

GPU 模式（freedreno a5xx / Adreno 512）下 GNOME/mutter Wayland 会话：窗口内容旧帧、
部分区域缺失、内容叠加、闪烁。软件渲染（llvmpipe）下完全正常；KWin、phoc 在同机同栈上正常。

## 最终机制链（双根因叠加 + 放大器）

**根因 A（§21.1 定量证实）**：更换面板的 TE（tearing/vsync）信号（gpio59）未到达 DPU
（三路 GPIO 均不通）。内核 fallback 用 `vtotal*2` 超时 → **有效 vsync = 30Hz，且每次
kickoff 阻塞 31.5ms（≈2 帧）** → 帧边界错乱，GPU 渲染与扫描输出的时序脱节。

**根因 B**：devfreq 让 GPU 空闲时降到 19.2MHz，帧渲染赶不上呈现节拍 →
**呈现的缓冲里混有未完成的帧**（新鲜区域=已写入，旧区域=未写入）。
用户的关键观察——"按按钮时，按钮和按压动画在其真实位置正确显示出来，周围是旧内容"——
就是 GPU 写入进度的实况直播。

**放大器（§21.6 定位）**：clutter 对 culled-out actor 的提前 return——被跳过的区域不刷新。
R11S_MODE 逐档验证（模式 0/1/2/5/9=坏，3/8/10=好）证明：**关键不是关裁剪/关剔除，
而是每个 actor 必须真的发出一次绘制调用**（no-op 也行：透明色 + 加法混合）。精确机制仍开放
（推测：额外提交改变 GPU 忙碌时序/频率行为，与频率下限同向）。

## 三连修复（另一 agent 落地，备份在 `/home/maoist/r11s/backups/2026-11-10-gpu-fix/`）

| 修复 | 治什么 |
|---|---|
| DTS `&mdss_dsi0_out { qcom,te-source = "timer0"; }`（内核 `selfbuilt-723-tesrc60-boot.img`）| 根因 A：稳定合成时序源（dmesg 实证 59Hz，kickoff 等 1 帧）|
| `/usr/local/bin/r11s-gpu-freq.sh` + `r11s-gpu-freq.service`（GPU ≥370MHz）| 根因 B：渲染在翻转前完成 |
| `r11s-mutter-fix_1.1_arm64.deb`（clutter 所有 actor 每帧发 no-op 轮廓绘制）| 放大器兜底 |

## 与排除矩阵的对账（为什么每个单变量实验都"无效"）

- 全屏重绘（NOAGE）、direct-scanout 禁用、内核 fence 等待、XR24、nobit/sysmem 等单变量
  实验都"无效"的原因：**根因 A+B 叠加**，单变量无法消除双 bug 的叠加症状。
  §21.4 在 tesrc60 内核上重测 CLUTTER_PAINT=redraws（强制整帧）得到"完全正常"——
  两 bug 同修才可见效。
- llvmpipe 干净的机制：CPU 渲染在 swap 调用内同步完成 → 无竞争。
- KWin/phoc 正常：渲染节奏与时序不同，未踏入竞争窗口（§21.5 建议在新内核重测）。
- mutter 走标准 EGL swap 路径（`eglGetProcAddress` 包装抓到 1076 次为证）；
  direct-scanout 理论经干净 A/B 否决（`META_DEBUG_PAINT_DISABLE_DIRECT_SCANOUT=1` 后依旧）。
- 内核 fence 等待补丁（`drm_atomic_helper_wait_for_fences`）：方向正确（渲染-翻转同步），
  但治标且把提交率拖到 1.3fps，已撤销；频率下限是同类病的正确药方。

## 遗留开放项

1. 面板 TE GPIO 三路不通的物理层原因（面板无 TE 输出？硬件断线？）
2. mode-10 no-op 绘制起效的精确机制（与 GPU 频率下限的必要性 A/B：卸 mutter 补丁只留 freq 服务看是否复发）
3. KWin/phoc 在新内核（TE=timer0 + 59Hz）上的对照重测
4. 白块问题（mesa a5xx 纹理状态，MR 45465 类）：独立存在，补丁版 libgallium 未装回；
   TE 修复后表现待观察

## 相关产物

| 内容 | 位置 |
|---|---|
| 排除矩阵与仪器记录 | `KERNEL-BUILD-723.md` §20（flash 版调查）、§21（tesrc 版调查）|
| 注入工具与复现器 | `investigation-20261110/`（glshim、repro2/4/7、churner、trace 数据）|
| 修复快照与恢复步骤 | `/home/maoist/r11s/backups/2026-11-10-gpu-fix/` |
| 内核镜像 | `selfbuilt-723-tesrc60-boot.img`（现行）、`selfbuilt-723-a5xxfix-boot.img`（软件渲染档对应）|
