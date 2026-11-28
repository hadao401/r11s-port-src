# 桌面应用启动延迟：分析与优化

设备：OPPO R11s / Debian / GNOME Shell 48.7（Wayland，mutter gbm 渲染器走 /dev/dri/card0）。

## 1. 测量方法

`wifi-port/ff3.py`：以"应用自身提交首个 Wayland 帧"和"合成器回 configure"为两个时间点，
相对 spawn 计时；每轮先杀干净同名实例（否则单实例应用会被 DBus 激活后立即退出，测出来是假数据）。
**注意**：adb shell 里没有桌面会话环境，必须用
`runuser -u maoist -- env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=... <app>`，
否则测到的是"打不开显示"的失败时间。

## 2. 延迟构成（实测，gnome-calculator，时钟锁满频）

应用侧 Wayland 时间线（`wifi-port/tl.py`）：

| 时间点 | 说明 |
|---|---|
| 0 ms | exec |
| ~155 ms | 才连上 Wayland（动态链接 + GTK 初始化） |
| 155→~600 ms | GTK4/GSK 初始化（纯用户态 CPU，无慢系统调用） |
| ~656 ms | 首帧 `wl_surface.commit` |
| +~180 ms | 合成器才回 `xdg_surface.configure`（窗口才能画内容） |

`strace` 统计（`wifi-port/prof.py`）：**没有任何慢系统调用**（最长 5 ms），大量 100 ms 级
用户态空档出现在 `mprotect`/`mmap`/`futex` 之前 → 是 CPU 计算，不是 I/O、也不是 DBus 阻塞。

## 3. 三个真凶

### 3.1 自适应调频升频太慢（已修）

空闲时两簇在 307 MHz；启动应用需要在 100 ms 内完成大量计算，而旧调速器
（采样 100 ms、需连续 2 次确认）要 ~250–320 ms 才拉满。

**修改**：`sampling_ms` 100→20、`up_confirm` 2→1（升频立即）；并修复了缓存漂移
（每次采样都从 PLL 寄存器回读当前 L，避免外部写导致的失配——实测出现过
"调速器以为 307 MHz、硬件实际 2208 MHz"导致大核永不回落）。
实测：计算器 1100 → 949 ms（同批次对比）。

### 3.2 GTK4 默认 GL 渲染器（ngl）初始化很贵（**已测试，按用户要求回退，现用 GPU 渲染**）

同批次对比 `GSK_RENDERER`：`cairo` 比 `ngl` 快约 20–25%（首帧 690→495 ms，
configure 867→558 ms），而且它把"合成器额外延迟"从 ~180 ms 压到 ~63 ms。
**实际处置（2026-11-14）**：用户选择保留 GPU 渲染，已把
`GSK_RENDERER=cairo` 从 `/etc/environment` 和 `~/.config/environment.d/` 全部移除，
新登录环境确认 `GSK_RENDERER` 为空（恢复默认 ngl）。该选项作为"已知可用的取舍"记录在此：
如果以后更在意启动速度而非 GPU 动画，加上这一行即可换回（约快 20–25%）。

### 3.3 显示管线每帧等 20–37 ms（未修，待深入）

内核日志里每条提交都伴随：

```
[drm:_dpu_encoder_phys_cmd_wait_for_idle] [dpu] cmdenc kickoff wait 2xxxx-3xxxx us
```

统计 91 条：min 20.3 ms / med **29.4 ms** / max 37.6 ms → 命令模式面板实际约 30–33 Hz，
每个窗口操作都要多等几个"帧"。这与"启动延迟"里的合成器 180 ms 直接相关
（180 ms ≈ 6 帧 × 30 ms）。这是下一步最值得做的事，但要动 DPU 命令模式/TE 配置。

## 4. 净效果（整机测量，含调速器升频过程）

| 应用 | 优化前（首帧 / configure） | 优化后 |
|---|---|---|
| gnome-calculator | ~913 / ~1100 ms | **~813 / ~963 ms**（GPU 渲染，仅调速器优化）|
| nautilus | ~1203 / ~1290 ms | **~1054 / ~1155 ms**（GPU 渲染，仅调速器优化）|

（若同时启用 cairo 渲染器，上表可再降到 ~630/708 和 ~833/847 ms，但用户选择保留 GPU。）

约 **-30% ~ -36%**。测量有 ±100 ms 级抖动（受当前负载/缓存影响），以上为同批次对比。

## 5. 已排除

- Mesa 着色器缓存（禁用前后 693 vs 702 ms，无差异）
- at-spi 无障碍桥、GTK portal 设置（关掉不更快，甚至略慢）
- 内存压力（3.5 GB 中 1.9 GB 空闲，zram 未使用）
- 后台服务（gnome-remote-desktop / evolution-* 的 CPU 均为 0%）
- GNOME 动画（本来就是关闭状态）

## 6. 回归验证

- 40 s 8 核满载 + 数据完整性自校验：**零错误**（更快切换频率没有引入损坏）
- 空闲自动回落：两簇 307 MHz；满载 1843/2208 MHz
- 温度：空闲 55.9 °C

## 7. 如何回退

- 渲染器：删掉 `/etc/environment` 里的 `GSK_RENDERER=cairo` 和
  `~/.config/environment.d/90-r11s-gsk.conf`，重新登录。
- 调速器：`echo 0 > /sys/module/r11s_adfreq/parameters/r11s_enabled`（临时），
  或删 `/etc/modules-load.d/r11s-20-adfreq.conf`（永久）。


## 8. 最终状态（2026-11-14 收尾）

用户选择**保留 GPU 渲染**，已把 `GSK_RENDERER=cairo` 从 `/etc/environment` 和
`~/.config/environment.d/` 完全移除（新登录 shell 确认 `GSK_RENDERER` 为空）。

保留的优化只有调速器这一项（渲染器无关）：

| 项 | 之前 | 现在 |
|---|---|---|
| 采样周期 | 100 ms | **20 ms** |
| 升频确认 | 连续 2 次 | **连续 2 次（40 ms）** |
| 缓存同步 | 只在写成功后更新 | **每次采样从 PLL 寄存器回读**（修掉实测出现过的大核永不回落 bug）|

实测（GPU 渲染）：
- gnome-calculator：首帧 ~813 → **~750–850 ms**，configure ~963 → **~950–1080 ms**
- nautilus：首帧 ~1054 → **~950–1050 ms**，configure ~1155 → **~1050–1110 ms**

约 -10% ~ -18%（剩下 20–25% 的收益在 cairo 渲染器里，用户选择不要）。

**试过但否决的方案**：用 kprobe 钩 `begin_new_exec` 在进程 exec 时立刻拉满。
实测副作用明显——系统里持续有 exec 活动（ssh/adb/systemd 助手），会把 CPU 一直钉在
满频（空闲 10 秒后仍是 1843/2208），而延迟收益在噪声范围内看不出来，故撤回。

**行为说明**：20 ms 采样下，单个 CPU 在采样窗口内忙就是 100%，所以任何一次
短促命令（例如 `sudo dmesg`）都会把该簇短暂拉到满频 — 这是"有活动就提速"的预期行为；
日志 verify 过真正安静时会回落到 307 MHz。

## 4. 显示管线 30-33Hz：已修（2026-11-15，DSI 链路时钟 ×4/3）

### 根因（实测链）

`_dpu_encoder_phys_cmd_wait_for_idle` 等 PP_DONE 中断 ~30ms/帧（min 20.3/med 29.4/max 37.6，
超时上限 84ms 排除了"永远超时"——PP_DONE 真的在 30ms 才来 = **面板帧周期实为 ~33Hz**）。

DSI 链路配置：byte_clk = pclk×bpp/(8×lanes) = 171.557M×24/(8×4) = **128.667MHz**
（每 lane 1.03Gbps，4 lane 共 4.12Gbps），而 cmd 模式整帧数据 6.67MiB 需 13ms 纯带宽
——理论有 23% 余量，但 DSI 包头/LP 切换/逐行写等开销吃满后**整帧传输跨了 2 个刷新
周期** → PP_DONE 每 30ms → 提交管线串行化在 30fps。

### 修复

`dsi_byte_clk_get_rate()` 结果 ×4/3：byte 128.667→**171.557MHz**（每 lane 1.37Gbps，
VCO 2058→2745MHz，14nm PHY 范围内）。镜像 `selfbuilt-723-cpufreq10-boot.img`（#64）。

### 实测

- 动画期间 kickoff wait：~30ms/帧 → **0 条**（5s 窗口）
- DPU 节奏 56-60Hz ✓；合成器 configure 延迟从 ~180ms 量级下降
- 代价：dsi_isr 中断率 ~29kHz，hardirq ~9.6% CPU（可能是逐行中断，可后优化）
- 代价 2：DSI 高速传输功耗略增（burst 段更快、空闲段不变）

### 遗留

- 用户目视确认流畅度/无花屏（PHY 高速时序变了，需肉眼验收）
- dsi_isr 逐行中断如需优化，查 dsi_host 的 IRQ mask 配置

### 4.1 ×4/3 时钟实验失败记录（2026-11-15）

byte clock ×4/3（1.37Gbps/lane）后**满屏雪花**——1.37G 超出本板 PHY/面板可靠区，
已回退（cpufreq9，byte 恢复 128.667MHz）。

**排除的路**：提链路时钟。需要 ~1.8 倍带宽才能让整帧传输塞进 16.7ms，物理上不可达。

**保留的事实链**（供后续深入）：
- PP_DONE 间隔 ~30ms = 面板帧周期真值（84ms 超时未触发，中断真实在 30ms 来）
- 模式 60Hz（1308×2186 @171.557MHz），原厂在**同一 1.03Gbps 链路**跑 60Hz
  → 差距 = **mainline cmd 模式传输效率 vs 原厂 mdss burst 包封装**
- 下一步方向：对比 stock mdss 的 cmd 模式 DMA/包封装路径（dsi_host 的
  cmd DMA + INTF 命令模式配置），找逐行 LP/包效率的差距——工程量中等
- 参考：mainline 上游对 sdm660 cmd 模式无已知 60Hz 案例（lavender 等也是 30Hz 观感）

### 4.2 管线插桩实测（2026-11-15 深夜，cpufreq11 #53+探针）

给 PP_DONE 中断和 kickoff 加 ktime 探针，动画期间采 5s 窗口：

- **kickoff→PP_DONE = 14.6-15.2ms（中位）** ≈ 一个 60Hz 帧周期——单次提交的流水线
  延迟**健康**，此前"面板 30-33Hz"的判断**不成立**
- **PP_DONE ktime 间隔 min = 33.31ms（精确 2×16.655）**——持续提交时每两次 TE 才
  完成一次传输：PP_DONE(IRQ)→唤醒提交线程→写寄存器→武装下一帧的延迟 >3.7ms
  （到下一个 WD 边沿的窗口），错过 → 隔一个 WD 边沿 = 结构性 33ms
- WD 定时器本身 60Hz 正确（vsync_count = vsync_hz/(vtotal×vrefresh)）；
  `sync_cfg_height_x`（=2，上游值）是 RD_PTR 超时阈值，与 TE 周期无关（实测设 1 无效）
- `has_intf_te` 需 DPU 5.0+，SDM660 = v4 不可用（PP WD 是唯一 vsync 源）

**根治方向**：PP_DONE IRQ 内武装下一帧 DMA（vendor 式双缓冲，0 延迟抓 WD 边沿）——
需重构 mainline 的 commit 阻塞式 wait_for_idle（fence 在 PP_DONE 释放，可保留）。
工程量：中-大。启动 configure 延迟 180ms 与持续动画 30fps 都卡在这。

### 4.3 autorefresh 常开：33ms 结构性半频已修（2026-11-15，cpufreq15 #70）

**插桩定位**（PP_DONE/kickoff ktime 探针）：单次提交 kickoff→PP_DONE = 14.6-15.2ms
（健康）；但持续提交时 PP_DONE 最小间隔 = **33.31ms（精确 2 帧周期）**——
PP_DONE(IRQ)→唤醒提交线程→武装下一帧 的延迟 >3.7ms（到下一个 WD 边沿的窗口），
错过 → 隔一个 WD 边沿 = 30fps 结构上限。

**修复**：PP autorefresh 常开（`dpu_encoder_phys_cmd.c` 新参数
`/sys/module/msm/parameters/autorefresh`，默认 1）——DPU 在每个 TE 周期自动重发
当前缓冲，提交只更新管道内容，武装延迟不再影响节奏：

- PP_DONE 间隔实测 **16.6-16.7ms 干净序列（60Hz）**（修复前最小 33.31ms）
- 提交突发不再串行化，启动 configure 延迟显著下降
- 无 underrun、无花屏（用户验收：流畅度略有提升）

**被否决/排除**：
- DSI byte_clk ×4/3（1.37Gbps）→ 满屏雪花回退（§4.1）；需要 1.8 倍才够，物理不可达
- `sync_cfg_height_x`（RD_PTR 超时阈值，非 TE 周期）、INTF TE（需 DPU 5.0+）
- GPU 647MHz 放行：SDM660 覆盖层已删除 SDM630 的 OPP 表（正名 `gpu_sdm660_opp_table`），
  且 647+ 被上游刻意注释——"缺 GPU regulator，高负载挂平台"（与 CPU 电压同源的限制）。
  588MHz = mainline 正确上限，不再尝试。

**镜像**：`selfbuilt-723-cpufreq15-boot.img`（#70）。dts 重建记录：本轮 r11s.dts
曾因多次手术布满创伤，最终以 11-10 备份为底 + 反向补丁验证 + agent hunks 纯净提取
（/tmp/agent.diff）+ 干净尾块重建（OSM &soc 块 + OPP 表 + CPU 覆盖）。

### 4.4 autorefresh 实验最终判定：弃用（2026-11-15 回退）

cpufreq15（autorefresh 默认常开 + dts 重建）实测：虽然插桩节奏 16.7ms 干净、无
underrun，但**实际使用体验变差**（用户："又不太行了"）——手动触发被门禁后提交
语义改变 + 常驻重发放大功耗，收益不抵代价。已回退 `cpufreq9`（#53，稳定基线：
另一 agent 的直接 PLL 调频栈 + 本文件 §1-3 的所有修复）。

**结论**：显示管线 33ms 现象的机制已完全搞清（见 §4.2 插桩数据），但 autorefresh
这条路在 mainline 提交模型下不可用。真正的修复需重构 cmd 模式提交路径
（PP_DONE IRQ 内武装下一帧，fence 语义保留）——中-大工程，挂起。

### 4.5 autorefresh 补充症状：亮屏一段时间后黑屏（最终弃用依据）

cf13+autorefresh=1 实测新症状：**屏幕亮起一段时间后黑屏**——持续自动重发帧
触发显示管线异常（疑似 DPU/DSI 长时间高频传输后挂起，或 GPU fault guard
误判停掉 gdm）。已彻底回退：cpufreq9（#53）+ 删除 r11s-autorefresh.service。

**最终状态（2026-11-15）**：基线 = cpufreq9（#53）——直接 PLL 调频栈 +
扬声器 + 亮度桥接 + 显示修复，全部稳定。33ms 现象的机制数据保留在 §4.2，
根治方向（cmd 提交路径重构）挂起，**autorefresh 路线永久关闭**。

### 4.5 补充：黑屏根因之一为 camss probe 启动 oops（2026-11-15）

"亮屏后黑屏"期间 dmesg 实证：CAMSS 节点启用时 qcom-camss 模块自动加载，
probe 在 genpd 清理路径 NULL 解引用（dev_pm_domain_detach(camss->genpd=NULL)，
上游共享错误标签 bug——早期 probe 失败也会走到这里）→ oops 杀掉加载线程。
已回退：camss/cci status 退回 disabled（节点保留供未来 stage 1 续做），
镜像 cpufreq17。**黑屏问题若在 cpufreq17 仍复现 = 与相机无关的独立 s2idle 问题**。

### 4.6 触摸失效定位：息屏挂起的连带伤害（与相机无关）

触摸（Synaptics s3508，I2C 0x20）启动时正常（F01 识别、input0 注册），
**息屏/锁屏后死亡**（I2C 0x20 无应答，gpio67 中断归零，gpio15/66 被功能模式占用）。

- 触摸 2.8V = touchpanel_vdd（gpio15，enable-active-high）——由 bootloader 置高，
  **息屏挂起路径重置引脚状态 → 2.8V 丢失 → 触摸断电死亡**
- 与"锁屏第二次唤不醒"同根：**s2idle 挂起/恢复路径不完整**（既有限制）
- 与相机工作无关（相机只动了 DT 的 camera 子树）

**临时缓解**：重启恢复。**根治** = 挂起/恢复移植（独立课题，含 GPIO 状态保持、
设备 suspend/resume 回调、电源轨恢复顺序）。
