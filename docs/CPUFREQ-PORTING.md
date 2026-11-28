# R11s (SDM660) cpufreq 移植工程

> **⚠ 2026-11-14 晚间重要更正（另一 agent 用 PMU 周期计数器实测后）**：
> 本文的 OSM/cpufreq 路线**实际无效**——TZ 编程的 OSM 序列器从不执行，
> `DCVS_PERF_STATE_DESIRED` 是"没人拆的信"，perf_state 回读只是自己写的回声，
> `scaling_cur_freq`/寄存器值都不代表真实频率。真实频率修正走的是
> **直接编程 APCS PLL**（`r11s_cpuclk.ko` + `r11s-adfreq`，见 `CPUFREQ-FIX.md`）：
> Gold 600→2208、Silver 1382→1843、空闲 307，省 ~9°C。电压通路被固件锁死
> （CPRh/SAW/SPMI 全部不可达，见 `CPRH-PORTING.md`）。本文保留作为
> 寄存器地图/频率表/端口语料的参考，以及"OSM 路线为何走不通"的完整证据链
> （附录 B）。**当前设备运行的是直接 PLL 方案，cpufreq 框架镜像不要再刷。**


> 开工：2026-11-13。**调研完成，未动设备**（按约定：实施前先研究 835/660 先例 +
> 对齐频率表）。
> 关联：`STATUS-2026-11-13.md`（剩余 20% 里性价比最高的一项）、`KERNEL-BUILD-723.md`。

## 0. 现状与收益

- 无 cpufreq：cpu0-3 卡 ~1.379GHz，cpu4-7 卡 ~598MHz（调度器派活给慢核）
- 目标：Gold（cpu0-3，A73 系）→ 2.2GHz（+60%），Silver（cpu4-7，A53 系）→ 1.8GHz
- 设备访问注意：adb 2026-11-13 曾偶发失联（非线材故障）；备选 ssh
  `maoist@192.168.1.101`（key `~/.ssh/id_r11s`）

## 1. 硬件架构（厂商源码核实完毕）

SDM660 的 CPU DVFS = **OSM（Operating State Manager）+ CPRh + RPM corner**，
与 MSM8998（835）同代同 IP：

| 部件 | 地址 | 作用 |
|---|---|---|
| OSM 状态机 | `0x179c0000` (0x4000) | 硬件自动变频状态机：LUT 查表 → 切 PLL/复用器 → 触发电压 corner |
| PWRCL PLL | `0x17916000` | Silver 集群 PLL（vendor 直接 MMIO 编程，无 SCM 调用） |
| PERFCL PLL | `0x17816000` | Gold 集群 PLL |
| CPRh apc0 | `0x179c8000` | Silver 轨闭环调压（CPR-Hardened） |
| CPRh apc1 | `0x179c4000` | Gold 轨闭环调压 |
| speedbin 熔丝 | `0x00784130` | pte_efuse，两集群各自 bits 29-31（0-7） |
| ACD | （ACD_BASE） | 自适应时钟分配（droop 控制），vendor 驱动配置 |

- **集群↔CPU 映射**（vendor `logical_cpu_to_clk` + cpu_reg_mask 0x3/0x103 实证）：
  - **PWRCL = cpu4-7**（Silver，A53，max 1843.2MHz）
  - **PERFCL = cpu0-3**（Gold，A73，max 2208MHz 标准档 / 2457.6 高 bin）
  - MPIDR：CPU0-3 = aff1=1（cluster1），CPU4-7 = aff1=0（cluster0）
- OSM LUT 行格式（vendor DTS 5 元组，与 sdm845 主线 LUT 寄存器位域一致）：
  `<频率 FREQ_DATA PLL_OVERRIDES SPARE_DATA VIRTUAL_CORNER>`
  - FREQ_DATA: bits27-26=pll_src, 25-24=pll_div, L_VAL=bits7-0, core_count=18-16
  - VIRTUAL_CORNER **1 基** → RPM `apc0`/`apc1` corner regulator 序号
- 电压链：OSM corner → RPM 投票（glink-smd-rpm，key=RPM_KEY_LEVEL）→ PM660 轨；
  CPRh 在此之上做闭环微调。**RPM 传输本机已验证可用**（rpmcc-sdm660 在跑，
  `qcom_rpm_smd_write()` 就在 `include/linux/soc/qcom/smd-rpm.h`）

## 2. 厂商频率表（对齐完毕，`sdm660.dtsi:1259` OSM 节点）

PWRCL（Silver，cpu4-7）speedbin0/1/4 相同，speedbin3 少 2 档：

| MHz | VC(1基) |
|---|---|
| 300 | 1 |
| 633.6 | 2 |
| 902.4 | 3 |
| 1113.6 | 4 |
| 1401.6 | 5 |
| 1536 | 6 |
| 1747.2 | 7 |
| 1843.2 | 8 |

PERFCL（Gold，cpu0-3）按 speedbin 分档：

| MHz | VC | bin0 | bin1 | bin3 | bin4 |
|---|---|---|---|---|---|
| 300 | 1 | ✓ | ✓ | ✓ | ✓ |
| 1113.6 | 2 | ✓ | ✓ | ✓ | ✓ |
| 1401.6 | 3 | ✓ | ✓ | ✓ | ✓ |
| 1747.2 | 4 | ✓ | ✓ | ✓ | ✓ |
| 1958.4 | 5 | ✓ | ✓ | — | ✓ |
| 2150.4 | 6 | ✓ | ✓ | — | — |
| 2208 | 7 | — | ✓ | — | — |
| 2457.6 | 7 | ✓ | — | — | — |
| 1804.8 | 5 | — | — | ✓ | — |

- **SDM660 标准零售件（R11s 宣传 2.2GHz）= speedbin1 的 2208MHz 档**；
  speedbin0 的 2457.6 是高 bin（636/660 升频件），bin4 cap 1958.4 = "660 lite"
  （vendor 驱动里有 `CPUFREQ_660LITE_MAX_FREQ` 佐证）
- speedbin 由 efuse bits 29-31 运行时读出，**必须运行时选表**（猜错 bin = 高频下崩）
- 注意：speedbin **2** 在两张表里都不存在（efuse 编码跳过？）——驱动需容错

## 3. 主线先例调研结论（835/660/845/820）

| SoC | 主线方案 | 状态 | 对我们的意义 |
|---|---|---|---|
| msm8996（820/821） | `clk-cbf-8996.c` CCF 时钟 + `qcom-cpufreq-nvmem`（speedbin）+ `cpufreq-dt` + DT OPP | **已合并，能用** | **最近的可借鉴架构**（我们树里 cbf 驱动就在 `drivers/clk/qcom/`） |
| msm8998（835） | CPRh v14 系列（AngeloGioacchino/Konrad，含 `genpd/qcom/cpr3.c` 2855 行 + msm8998 CPRh DTS） | **未合并**（v14, 2023-08 后无下文） | 电压闭环可参考，不能照抄合并件 |
| sdm845 | `qcom-cpufreq-hw`（**bootloader 预编程 OSM LUT，驱动只读**） | 已合并，能用 | 寄存器位域同族；但 **sdm660 的 LUT 是否已由 SBL 预编程 = 未知**（vendor 驱动是自己在 Linux 里编程的 → 大概率要自己写） |
| sdm660 | 无。`cpufreq-dt-platdev.c:158` 预列了 msm8998 但无 OPP/clk；sdm660-mainline 社区、pmos lavender 均未做 | 无 | 我们是第一个 |

**结论**：没有现成代码可捡，但三层积木都有先例——CCF 时钟化（cbf-8996）、
LUT/寄存器格式（sdm845 驱动 + vendor 驱动逐行可抄）、RPM corner 投票
（`qcom_rpm_smd_write` + RPM_KEY_LEVEL，vendor rpm-smd-regulator "corner" 类型）。

## 4. 方案（分阶段）

### 阶段 0（上设备第一个实验，零风险）：查 OSM LUT 是否已被 bootloader 编程
devmem 读 `0x179c0000+0x110/0x114`（sdm845 布局）附近——若 LUT 非空且含多档频率，
主线 `qcom-cpufreq-hw` 改 soc_data 偏移即可用（最小工程）；若空 → 走阶段 1。
顺带读 `0x00784130` 确认本机 speedbin。

### 阶段 1：自研紧凑驱动 `clk-osm-sdm660.c`（主路线）
1. 读 speedbin efuse → 选 DTS 中对应 LUT 表（只带 R11s 实际 bin，防呆）
2. 编程 OSM LUT（freq_lut/volt_lut，vendor `clk-cpu-osm.c` 逐行移植，纯 MMIO）
3. 初始化两颗 PLL（vendor 1515-1536 序列）+ aux 时钟（GCC GPLL0 + RPM XO，都有）
4. ACD 配置序列一并移植（FSM 依赖未证实，保守带上）
5. `set_rate` = RPM corner 投票（升频先升压/降频后降压，vendor 同序）+ 写 OSM perf_state
6. 暴露 CCF clk → `cpufreq-dt` 接管；`cpufreq-dt-platdev` 加 `qcom,sdm660`
7. **跳过 CPRh 闭环**：电压用 corner 静态表（先取 vendor DTS 的
   ceiling 值=保守偏高压，稳定后再收紧）；CPRh 后续作为阶段 3

### 阶段 2：电压收紧 + performance fixup
- 从 CPRh floor/ceiling 表推合理每档电压（或复活 Konrad 的 cprh 补丁）

### 阶段 3（可选）：CPRh 闭环（照 v14 系列思路加 `genpd/qcom/cpr3.c` CPRh 部分）

## 5. 风险清单

- **osm 性质是黑盒状态机**：enable 后与手写 PLL 冲突可能挂死集群 → 阶段 1 初期
  只在非引导集群（PERFCL 之外那个）先试，崩溃也不影响串口日志路径（ Actually
  两集群都跑着系统，只能小步试 + panic=10 自动重启兜底，刷机回滚机制照旧）
- **电压静态表偏保守 = 发热**：先用 ceiling，观察温度，再逐档收紧
- 7.2.3 树无 cpr 遗留依赖（干净）
- LLM/thermal（LMH DCVS）节点 vendor 里有 `lmh_dcvs`——主线 sdm845 有 LMH 驱动，
  660 是否需要待查（boot 无它也活着，应可后置）

## 6. 实施记录

### 阶段 0（2026-11-13，devmem 只读探测，已完成）

| 读点 | 值 | 结论 |
|---|---|---|
| efuse `0x00784130` | `0x3020008C` | bits31-29 = **1** → speedbin1（Gold max 2208，Silver 1843.2，标准 R11s bin）|
| OSM ENABLE `0x179c1004` | 0 | **OSM 未启用** |
| OSM LUT `0x179c1150+`（idx/freq/volt） | 全 0 | **bootloader 未编程 LUT** → `qcom-cpufreq-hw` 只读捷径排除，必须自己编程 |
| DCVS perf_state `0x179c1f10` | 0 | 未运行 |
| PWRCL PLL `0x17916000/04` | MODE=7, L=0x48 | 72×19.2 = **1382MHz**（Silver，cpu4-7）|
| PERFCL PLL `0x17816000/04` | MODE=7, L=0x20 | 32×19.2 = **614MHz**（Gold，cpu0-3）|

**惊喜**：现状比快照文档写的更糟——**Gold 大核跑在 614MHz**（快照里 cpu 归属写反了，
PLL 读数是硬证据：pwrcl(=cpu4-7/Silver)@1382、perfcl(=cpu0-3/Gold)@614）。
修好后 Gold 提升 3.6 倍。

**寄存器地图**（vendor `clk-cpu-osm.c` 实证，与 sdm845 完全不同）：
ENABLE=0x1004；LUT 为索引式：INDEX=0x1150 / FREQ=0x1154 / VOLT=0x1158 /
OVERRIDE=0x115C / SPARE=0x1164，行步进 0x20（OSM_REG_SIZE=32）；
DCVS_PERF_STATE_DESIRED=0x1F10；volt_val = BVAL(21,16,corner) | BVAL(11,0,µV)。

### 架构修正（阶段 0 的关键发现）

**apc0/apc1 电压轨 = CPRh + SAW 直控 PMIC**（`qcom,cprh-sdm630-kbss-regulator`、
`qcom,cpr-saw-use-unit-mV`、panic 寄存器 `APCLUS0_L2_SAW4_PMIC_STS`）：

- corner regulator 的 min/max = **corner 序号（1-8）**，不是 µV；实际电压由 CPRh
  运行时按熔丝算出并经 SAW 写 PMIC
- **没有 CPRh = 没有电压控制** → "RPM corner 投票"方案作废（§4 阶段 1 第 5 步重写）
- 电压来源二选一：
  a. **移植 CPRh open-loop**（vendor `cpr3-regulator.c` 的 set_voltage_corner 路径，
     或参考未合并的 v14 系列 `genpd/qcom/cpr3.c`（2855 行，lore 上有全文）写
     sdm630/660 CPRh 定义）——工作量中等，电压精确
  b. 先跑 freq-only：Silver 可从 1382 降频省电、升到 ~1.4GHz（boot 电压够 corner5）；
     Gold 614→1.4GHz 或更高**必须**先有电压控制
- 结论：**CPRh 是必做项**，工程定位从"晚上hack"升级为"正式移植项目"
  （OSM clk 驱动 + CPRh open-loop 电压两块，参考代码齐全）

### 下一步（待执行）

1. 写 `drivers/clk/qcom/clk-osm-sdm660.c` 核心：LUT 编程（speedbin1 表）+ PLL 检查
   + OSM enable + perf_state 切换接口（CCF clk）
2. 写 CPRh open-loop 电压：`corner → SAW` 路径移植（vendor
   `drivers/regulator/cpr3-regulator.c` 的 `cpr3_regulator_set_voltage_corner`）
3. DTS：OSM 节点（speedbin1 两表 + l-val-base 等 vendor 属性）+ CPRh 节点 +
   cpu OPP + `cpufreq-dt-platdev` 加 `qcom,sdm660`
4. 首测策略：先只切 PWRCL（Silver），稳了再动 Gold；panic=10 兜底照旧

---

# 实施完成（2026-11-14 凌晨，cpufreq7 / 内核 #53）

## 最终状态：**cpufreq 完整工作** ✓

- 调频策略：schedutil，双策略（按 OPP 表 opp-shared 分簇）
- Silver（逻辑 cpu0-3，DT cpu@0-3）：300M-1536MHz
- Gold（逻辑 cpu4-7，DT cpu@100-103）：300M-1401.6MHz（保守首刷，1747.2+ 待下次放开）
- 满载顶满、空闲回落，负载测试 + 分阶段挂死定位全程无崩溃
- 内核 #53 = `selfbuilt-723-cpufreq7-boot.img`（md5 见 sha256 9cc8e972…）
- DTS：OSM 节点 + OPP 表在 `&soc {}` 覆盖块内（root 下的裸节点会被
  2-cell 地址解析弄坏；&override 后不能再放裸节点——这两个坑都踩过）

## 实现要点（drivers/clk/qcom/clk-osm-sdm660.c，vendor 移植）

- TZ 模式（DTS 无 osm-no-tz）：OSM 微码时序器由 TrustZone 提供，Linux 只写
  LUT（INDEX/FREQ/VOLT/OVERRIDE/SPARE @0x1150+，步进 0x20）+ ENABLE(0x1004)
  + DCVS_PERF_STATE_DESIRED(0x1F10)——set_rate 就是一个索引写
- 电压：volt_lut 每档带 mV（OSM 经 SAW 直写 PMIC），静态 corner 表
  （CPRh ceiling 保守值），**CPRh 闭环未移植（可后置）**
- speedbin：0x00784130 bits29-31，本机 =1（Gold 2208 档）
- bring-up 分 13 阶段（trigger 参数可手动步进）——挂死定位靠它：
  cf2/cf3 挂死根因 = ① `cpus_read_unlock()` 无配对锁（我删锁时漏了）
  ② `set_cc_policy(NULL)` 空指针——都不是 OSM 硬件问题
- cpufreq-dt 挂接：platdev 的 core_initcall 早于本驱动 probe → go_live
  成功后手动 `platform_device_register_data("cpufreq-dt")`
- 母时钟名：rpmcc 注册名是 **bi_tcxo_a**（不是 branch_bi_tcxo_a）——
  孤儿时钟 clk_get_rate 恒 0 → cpufreq get 失败 -19，这个坑排了很久

## 逻辑 CPU 编号修正（重要）

内核按 DT reg 排序编号：**逻辑 cpu0-3 = DT cpu@0-3 = Silver；逻辑 cpu4-7 =
DT cpu@100-103 = Gold**。此前 STATUS-2026-11-13.md 写的"cpu0-3 卡 1379"实际
是 Gold 卡 614MHz（PERFCL L=0x20）——修复收益：Gold 614→1401.6（2.3 倍，且
上限可继续放开到 2208）。

## 后续任务

1. 放开 Gold 上限：1747.2（VC4 788mV）→ 1958.4 → 2150.4 → 2208（每档一次
   刷机验证；DTB-only 改动）
2. Silver 上限 1536 → 1747.2/1843.2
3. CPRh 闭环（可选）：收紧电压 = 降温省电；参考 v14 系列 cpr3.c
4. 清理：go_live 的 trigger 参数保留（诊断入口）

## 全档解锁（2026-11-14，cpufreq9 #53，DTB-only）

分两步放开并实测通过（满载 8 核压满 16s，温度 53.6°C，无崩溃）：
- 第一步（cpufreq8）：Gold +1747.2/1958.4/2150.4（788/868/868mV），Silver +1747.2/1843.2（同 corner 1068mV）
- 第二步（cpufreq9）：Gold +2208（VC7，988mV）

**最终频率范围**：Gold（逻辑 cpu4-7）300M-**2208MHz**；Silver（逻辑 cpu0-3）300M-**1843.2MHz**——
与原厂 speedbin1 完整频率表一致。相比修复前（Gold 卡 614MHz）提升 **3.6 倍**。

注意：CPU 无 LMH/热节流绑定（vendor lmh-dcvs 未移植），持续满负载依赖发热自然
平衡——日常使用没问题，重负载场景留意温度。

---

# 应用启动慢分析（2026-11-14 附加诊断）

背景：cpufreq 解锁后用户反馈"启动桌面应用仍然缓慢"。strace 实测分解（gnome-calculator 热启动）：

| 阶段 | 耗时 | 说明 |
|---|---|---|
| 动态链接 + GTK 初始化 | ~2-3s | 纯 CPU（cpufreq 已受益） |
| Wayland/GL 上下文 + 首帧 | ~1s | 首帧 = execve 后 ~3.9s |
| **启动后持续自旋** | ~16s 渐息 | **~68fps 不停重绘**（1500 次 DRM ioctl + getpid 风暴） |

**根因归属**：GTK 帧时钟永远收不到"帧完成"信号 → 以 ~60fps 永续重绘——与 mutter
闪烁同族（msm/dpu1 缺 plane fence 完成支持，§21.9 已确认）。合成器侧已被 1 像素
补丁绕过，**每个应用自己的 GL 上下文仍在自旋**——窗口越多系统越挤。

排除项：eMMC = HS400e 满速（非瓶颈）；汇率下载 = calculator 特有噪音。

后续候选：① GPU 上限 588→647MHz（厂商满频，mainline OPP 少一档，DTB-only）；
② 内核 msm/dpu 补 plane fence（根治，研究性）；③ 缓解 GSK_RENDERER=cairo。

---

# 复核结论（2026-11-14，独立实测——**频率并未真正生效**）

## 结论先行

`cpufreq` 框架（OSM 驱动 / OPP / schedutil / 频率表）确实建起来了，寄存器写入也生效，
但**真实 CPU 频率完全没有跟着变**：所有核恒定在 ~736 MHz。
相比调频前的镜像，这反而是**退步**（原本 4 个核跑 1376 MHz）。

实测（同一基准 `short.c`：5M 次迭代 × 8 条依赖 add，取 Msays/s）：

| 镜像 | cpu0 | cpu1 | cpu4 | cpu7 |
| --- | --- | --- | --- | --- |
| `selfbuilt-723-s16-boot.img`（无 cpufreq，#35） | **1376** | 596 | 596 | **1376** |
| cpufreq 版（#53 / #55 / #56） | 594 | 597 | 597 | 594 |

## 证据链（新增的硬件读数接口）

内核里加了 `drivers/clk/qcom/clk-osm-sdm660.c` 的 debugfs：
`/sys/kernel/debug/osm/{pwrcl,perfcl}/state` → 打印
`ccount`（OSM 周期计数器）、`perf_desired`、`enable`、`llm_disable`。

| 场景 | perf_desired | 吞吐量 |
| --- | --- | --- |
| `powersave`（请求 300 MHz） | **0x0** | 595 Msays/s |
| `performance`（请求 2208 MHz） | **0x7** | 598 Msays/s |
| `schedutil` 任意 | 0x1–0x6 | 596 Msays/s |

* 我们的请求**确实写进 OSM 了**（`perf_desired` 随 governor 变化）；
* `scaling_cur_freq` 读的是 `DCVS_PERF_STATE_DESIRED` 寄存器（`clk_osm_recalc_rate`），
  是"我要求的"而不是实测值 —— 所以它报 2208 MHz 是**回显**；
* 持续负载（0.27 s）与 2.7 ms 突发负载吞吐完全一致 → 没有"升频突发"效应；
* 两个 cluster 的 `perf_desired` 不同（6 vs 0）时吞吐也一样 → 与实际时钟无关；
* 周期计数器 `ccount` 始终读到 0（OSM 计数器没跑起来，`clk_osm_setup_cycle_counters`
  写入的 ctrl 未生效或需要 XO edge 使能）。

## 已排除的两条假设

1. **LLM（Limits Manager）压制** ✗
   去掉 `qcom,enable-llm-freq-vote` / `qcom,enable-llm-volt-vote`（驱动会把
   `LLM_INTF_DCVS_DISABLE` 置 1，实测 `llm_disable=0x3` 确认）→ 吞吐量不变。

2. **TZ 时序器未编程** ✗
   给驱动加了运行时开关 `r11s_notz`（写 1 → 强制 `secure_init=true` 并重跑
   `osm_go_live()`，即 `qcom,osm-no-tz` 那条"自己编程时序器"的路径，
   日志见 `r11s: notz: bring-up done rc=0`）→ 吞吐量仍不变。
   （做成运行时参数而不是 DT 属性，是为了卡死时重启即可恢复。）

## 观察到但未解释的一条线索

实测 ~736 MHz 恰好 ≈ 2208 MHz / 3（另一簇 614 ≈ 1843/3）。也就是说 OSM 似乎把
PLL 设成了"请求值"，但 CPU 核心拿到的时钟是 1/3。方向猜测：

* LUT 里 `freq_data`（APCS PLL 的 L 值）与这颗 PLL 的实际几何不匹配（除以 3 的分频）
* 或者 APCS 的 CML/divider（`qcom,apcs-pll-user-ctl` / `apcs-cfg-rcgr`）配置有误
* 需要写 `qcom,osm-no-tz` 时对照 vendor 的 `clk-cpu-osm.c` 逐项核对 `SEQ_REG` 写值，
  尤其是 PLL LVAL / MIN_LVAL / APM crossover corner 相关项

## 现状

设备已回退到 `selfbuilt-723-s16-boot.img`（md5 `8e037667091af6904c53d3e8ff09c02f`，
内核 #35）：音频正常、4 核 1376 MHz / 4 核 596 MHz。

代码保留（未删）：`drivers/clk/qcom/clk-osm-sdm660.c` 的改动（含 debugfs 读数接口与
`r11s_notz` 运行时参数）都在当前内核树里，只是没刷到设备上——想继续调时重新打包即可。

---

# 附录 B：为什么写 perf_state 改不动真实频率（2026-11-14 定案）

## B.1 用 PMU 硬件周期计数器测"真实频率"

`/sys/.../scaling_cur_freq` 和 `clk_summary` 只是**请求值的回声**，不能当证据。改用
`perf_event_open(PERF_COUNT_HW_CPU_CYCLES)` + `sched_setaffinity` 绑核，得到
`cycles / wall_time` = 该核真实频率（源码 `freqtest.c`，static aarch64 交叉编译，
推到 `/data/local/tmp/freqtest`）。

## B.2 决定性 A/B（cpufreq 镜像 `selfbuilt-723-st3rd-boot.img`）

| cpufreq 请求 | `scaling_cur_freq` | **实测真实频率**（cpu0 / cpu4） |
|---|---|---|
| powersave | 300000 / 300000 | **599.9 / 599.9 MHz** |
| performance | 1843200 / 2208000 | **599.9 / 599.9 MHz** |
| performance + 8 核满载 | 同上 | **599.7 / 599.9 MHz** |

请求值跨 7 倍，真实频率**一点没变**，恒等于 **600.0 MHz**（= 19.2 MHz × 31.25，
即某个固定 GPLL 源，不是 APCS PLL 的整数 L）。

## B.3 寄存器取证（新增 `/sys/kernel/debug/osm/{pwrcl,perfcl}/state`）

同一镜像，powersave → performance 前后：

```
pll_mode=0x7  pll_l=0x48/0x20   ← 完全不变（0x48=72 → 1382.4 MHz，开机遗留值）
pll_user_ctl=0xf
cfg_rcgr=0x00000400            ← src_sel=4, cml=0, divider=1（不是 CPU PLL 源）
ccount=0x0                     ← OSM 周期计数器不计数
dev_stat/metric_stat/dev_en=0  ← DCVS 偏差中断从未触发
wdog_pc=0->0  pstate=0x0       ← 序列器程序计数器恒 0（该区大概率是 TZ 保护区，读回 0）
version=0x0  seq0..3=全 0      ← 同上
volt_reg=0x2d4                 ← LUT 确实写进硬件了（724 mV = DTB 里 vc1）
```

结论：`DCVS_PERF_STATE_DESIRED` 是个**没人处理的信箱**；LUT 写入成功，但负责真正改写
APCS PLL L 值 / RCGR / mem-acc / APM 电压握手的 OSM 状态机从未执行。

## B.4 代码层面的原因

`drivers/clk/qcom/clk-osm-sdm660.c:2302 clk_osm_do_additional_setup()`：

```c
if (!c->secure_init)
    return;          /* ← 有 TZ 时直接返回 */
```

而 `secure_init` 只由 DT `qcom,osm-no-tz` 决定（第 1269 行）。我们的 DTS **没有**这个属性，
所以「真正编程硅片」的那一段（PLL LVAL / post-div / APM / GFMUX / 序列器微码
`seq_instr[]`）一行都没执行。厂商设计里这部分由 **TrustZone** 完成；OPPO 自己的 DTB
同样没有 `qcom,osm-no-tz`，也就是说厂商完全依赖 TZ 的 OSM 服务。

之前 `r11s_notz` 运行时开关"没效果"的原因也在这里：它是在 probe **之后**翻转
`secure_init`，而 `qcom,l-val-base` / `qcom,apcs-cfg-rcgr` / `qcom,apcs-cmd-rcgr` /
`qcom,apcs-pll-user-ctl` / `qcom,apm-threshold-voltage` / `qcom,*-apcs-mem-acc-cfg`
这些属性只在 probe 时（且 `secure_init==true` 时）解析，于是那趟运行用的是**全 0 参数**。

厂商 DTB（从 bootbak 提取）里的完整参数（no-TZ 路径需要照抄）：

```
qcom,l-val-base        = <0x17916004 0x17816004>
qcom,apcs-itm-present  = <0x179d143c 0x179d143c>
qcom,apcs-pll-user-ctl = <0x1791600c 0x1781600c>
qcom,apcs-cfg-rcgr     = <0x17911054 0x17811054>
qcom,apcs-cmd-rcgr     = <0x17911050 0x17811050>
qcom,apm-mode-ctl      = <0x179d0004 0x179d0010>
qcom,apm-ctrl-status   = <0x179d000c 0x179d0018>
qcom,apm-threshold-voltage = <872000>
```

唯一缺的是 `qcom,{pwrcl,perfcl}-apcs-mem-acc-cfg` / `-val`（mem-acc 电压余量表）——
**厂商自己的 DTB 里也没有**，因为厂商路径根本不用它。

## B.5 另一件事：大核本来就卡在 600 MHz

按 MPIDR / `cpu_capacity` 核对（`dmesg` + `/proc/cpuinfo` + `topology/*`）：

| 逻辑 CPU | MPIDR | 簇 | capacity | 镜像 s16 实测 | 镜像 cpufreq 实测 |
|---|---|---|---|---|---|
| cpu0, 5, 6, 7 | 0x000-0x003 | 小核 Kryo Silver (A53) | 640 | **1382 MHz** | 600 MHz |
| cpu1, 2, 3, 4 | 0x100-0x103 | 大核 Kryo Gold (A73) | 1024 | **600 MHz** | 600 MHz |

（注意：`CPU part` 0x801 = Silver、0x800 = Gold；内核 cluster/capacity 拓扑本身是对的，
之前的"拓扑映射错"猜测不成立。）

所以：

1. **大核从 s16 起就一直被钉在 600 MHz**（GPLL 源，没选 APCS PLL），这才是手机"慢"的
   主因——和 cpufreq 无关；
2. cpufreq 镜像额外把小核从 1382 拖到 600，所以**当前 cpufreq 移植不是优化而是退步**；
3. 由此也解释了历史数据里莫名其妙的"4 核 1376 / 4 核 596"——那其实就是小核 1382 /
   大核 600 两个簇，跟 benchmark 无关。

## B.6 下一步选项（未执行）

| 方案 | 做法 | 预期 |
|---|---|---|
| A. 保持 s16 | 已刷在设备上 | 小核 1382、大核 600 |
| B. 走 no-TZ 自编程 | DTS 加 `qcom,osm-no-tz` + B.4 全部参数，让驱动自己写 PLL/RCGR/APM/序列器 | 有机会真正跑起 OSM；但 `mem-acc-cfg` 无参考值，高风险（PLL 写错可能死机，需 adb/按钮恢复） |
| C. 只救大核 | 绕开 OSM，直接把 perfcl 的 APCS RCGR 切到 APCS PLL 并写固定 L（如 1747.2 MHz），不启用 DVFS | 收益最大、风险最小，但需要新增一个最小驱动/补丁 |

镜像：`selfbuilt-723-{st2rd,st3rd,divrd,pllrd}-boot.img` 都是取证用，可弃。
